#include "Sampler.h"
#include "../core/Effects.h"
#include "../core/Pads.h"
#include <rubberband/RubberBandStretcher.h>

namespace nd
{
namespace
{
constexpr double longest = 300;             // seconds of a file
constexpr double cutTime = 0.004, edge = 0.002;
constexpr double silent = 0.0004;           // -68 dB
}

/** A little more on both sides, so that an edge can be moved without reading again. */
static juce::Range<juce::int64> partToRead (juce::int64 length, double rate, double start, double end)
{
    const auto most = (juce::int64) (rate * longest), more = (juce::int64) (rate * 10);
    if (length <= most)
        return { 0, length };
    const auto from = juce::jlimit ((juce::int64) 0, length, (juce::int64) (start * (double) length) - more);
    return { from, juce::jlimit (from, juce::jmin (length, from + most), (juce::int64) (end * (double) length) + more) };
}

bool Sampler::Sound::holds (double start, double end) const
{
    const auto n = audio.getNumSamples();
    if (first == 0 && n >= length)
        return true;
    const auto from = (juce::int64) (start * (double) length), to = (juce::int64) (end * (double) length);
    return from >= first && from < first + n && (to <= first + n || n >= (juce::int64) (rate * (longest - 15)));
}

std::shared_ptr<const Sampler::Sound> Sampler::Sound::read (const juce::File& file, double start, double end)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (file));
    if (r == nullptr || r->lengthInSamples <= 0 || r->sampleRate <= 0)
        return {};
    auto s = std::make_shared<Sound>();
    s->rate = r->sampleRate;
    const auto part = partToRead (r->lengthInSamples, r->sampleRate, start, end);
    const auto n = (int) part.getLength();
    s->first = part.getStart();
    s->length = r->lengthInSamples;
    s->audio.setSize (juce::jlimit (1, 2, (int) r->numChannels), n);
    if (n <= 0 || ! r->read (&s->audio, 0, n, s->first, true, true))
        return {};
    return s;
}

/** How fast a sound that follows the song goes at each place, in the order in which it is played: backwards the marks count as they lie in the sound. */
struct Sampler::Pace
{
    const Layer& layer;
    double whole, before;               ///< samples of the file, and the one with which the memory begins
    double first, last;
    double song, rates;                 ///< its tempo; what is played per second by what the sound has

    double placeOf (double at) const    { return layer.reverse ? first + last - 1 - at : at; }
    double markAt (int i) const         { return layer.marks[(size_t) i].at * whole - before; }
    /** Samples out for each one in, from "at" on. */
    double ratio (double at) const
    {
        auto tempo = layer.tempo;
        const auto place = placeOf (at);
        for (int i = 0; i < layer.numMarks && markAt (i) <= place; ++i)
            tempo = layer.marks[(size_t) i].tempo;
        return tempo / song * rates;
    }
    /** So many samples from there on it stays like that. */
    double stays (double at) const
    {
        const auto place = placeOf (at);
        auto most = 1.0e12;
        for (int i = 0; i < layer.numMarks; ++i)
            if (const auto m = markAt (i); layer.reverse ? m <= place : m > place)
                most = juce::jmin (most, layer.reverse ? std::floor (place - m) + 1 : m - place);
        return most;
    }
};

/** Plays a sound faster or slower without changing its pitch. All its memory is there before it is used. */
struct Sampler::Stretcher
{
    using R = RubberBand::RubberBandStretcher;
    static constexpr int piece = 1024;
    Stretcher (double soundRate, int numChannels)
        : rate (soundRate), channels (numChannels),
          rubber ((size_t) soundRate, (size_t) numChannels, R::OptionProcessRealTime | R::OptionTransientsCrisp | R::OptionPitchHighConsistency | R::OptionChannelsTogether)
    {
        rubber.setDebugLevel (0);
        rubber.setMaxProcessSize (piece);
        in.setSize (channels, piece);
        out.setSize (2, piece);
    }
    /** "next" gives the samples of the sound one after the other. */
    template <typename Next>
    void begin (const Pace& pace, double pitch, Next&& next)
    {
        rubber.reset();
        rubber.setTimeRatio (pace.ratio (read));
        rubber.setPitchScale (pitch);
        in.clear();
        for (auto pad = (int) rubber.getPreferredStartPad(); pad > 0; pad -= piece)
            rubber.process (in.getArrayOfReadPointers(), (size_t) juce::jmin (pad, piece), false);
        late = (int) rubber.getStartDelay();
        while (late > 0)
            late -= fetch (juce::jmin (late, piece), pace, next);
    }
    /** Up to a piece into "out". */
    template <typename Next>
    int fetch (int wanted, const Pace& pace, Next&& next)
    {
        wanted = juce::jmin (wanted, piece);
        for (int tries = 0; rubber.available() < wanted && tries < 64; ++tries)
        {
            // it ends where the tempo changes, so that the next piece begins with the new one
            const auto n = juce::jlimit (1, piece, (int) juce::jmin ((double) rubber.getSamplesRequired(), std::ceil (pace.stays (read))));
            if (const auto r = pace.ratio (read); std::abs (rubber.getTimeRatio() - r) > 1.0e-9)
                rubber.setTimeRatio (r);
            next (in, n);
            rubber.process (in.getArrayOfReadPointers(), (size_t) n, false);
        }
        const auto got = juce::jmin (wanted, juce::jmax (0, rubber.available()));
        if (got > 0)
            rubber.retrieve (out.getArrayOfWritePointers(), (size_t) got);
        if (got < wanted)
            out.clear (got, wanted - got);
        return wanted;
    }
    const double rate;
    const int channels;
    R rubber;
    juce::AudioBuffer<float> in, out;
    int late = 0;
    double read = 0;                    ///< the next sample of the sound
};

Sampler::Sampler()
{
    for (auto& p : places)
        p = -1.0f;
    scratch.setSize (2, 1024);
}
Sampler::~Sampler() = default;

static std::function<double (int)> valuesOf (const std::function<double (int)>& knob)
{
    return [&knob] (int i) { return Effect::find (pads::sampler)->knobs[(size_t) i].toValue (knob (i)); };
}

Sampler::Layer Sampler::Layer::fromKnobs (const std::function<double (int)>& knob)
{
    const auto value = valuesOf (knob);
    Layer s;
    s.gain = juce::Decibels::decibelsToGain (value (SamplerKnob::gain));
    s.semitones = std::round (value (SamplerKnob::pitch)) + value (SamplerKnob::fine) / 100;
    s.start = value (SamplerKnob::start) / 100;
    s.end = value (SamplerKnob::end) / 100;
    s.pan = value (SamplerKnob::pan) / 100;
    s.reverse = value (SamplerKnob::reverse) >= 0.5;
    s.warp = value (SamplerKnob::warp) >= 0.5;
    return s;
}

Sampler::Settings Sampler::Settings::fromKnobs (const std::function<double (int)>& knob)
{
    const auto value = valuesOf (knob);
    Settings s;
    static_cast<Layer&> (s) = Layer::fromKnobs (knob);
    s.attack = value (SamplerKnob::attack) / 1000;
    s.decay = value (SamplerKnob::decay) / 1000;
    s.sustain = value (SamplerKnob::sustain) / 100;
    s.release = value (SamplerKnob::release) / 1000;
    s.fadeOut = value (SamplerKnob::fadeOut) / 1000;
    s.velocity = value (SamplerKnob::velocity) / 100;
    s.gate = value (SamplerKnob::gate) >= 0.5;
    s.mono = value (SamplerKnob::mono) >= 0.5;
    s.filter = value (SamplerKnob::filter) / 100;
    return s;
}

void Sampler::setSound (std::shared_ptr<const Sound> s, int layer)
{
    auto& mine = sounds[(size_t) layer];
    if (s == mine)
        return;
    {
        const juce::SpinLock::ScopedLockType l (lock);
        playing[(size_t) layer] = s.get();
        for (auto& v : voices)
            if (v.layer == layer)
                v.stage = Stage::off;
        places[(size_t) layer] = -1.0f;
    }
    mine = std::move (s);
    makeStretchers();
}

void Sampler::set (const Settings& s)
{
    {
        const juce::SpinLock::ScopedLockType l (lock);
        if (wanted == s)
            return;
        wanted = s;
    }
    makeStretchers();
}

void Sampler::setHere (const Settings& s)
{
    const juce::SpinLock::ScopedTryLockType l (lock);
    if (l.isLocked())
        wanted = s;
}

/** Each layer that follows the tempo has two, so that a hit can end while the next one begins. */
void Sampler::makeStretchers()
{
    for (int i = 0; i < mostLayers; ++i)
    {
        auto& there = stretchers[(size_t) i];
        const auto* s = sounds[(size_t) i].get();
        const bool needed = s != nullptr && i < wanted.layers && wanted.layer (i).warp && wanted.layer (i).tempo > 0;
        if (! needed || (there[0] != nullptr && there[0]->rate == s->rate && there[0]->channels == s->audio.getNumChannels()))
            continue;                   // one that is not needed at the moment may stay
        std::array<std::unique_ptr<Stretcher>, 2> next;
        for (auto& n : next)
            n = std::make_unique<Stretcher> (s->rate, s->audio.getNumChannels());
        const juce::SpinLock::ScopedLockType l (lock);
        for (auto& v : voices)
            if (v.layer == i && v.stretcher != nullptr)
                v.stage = Stage::off;
        std::swap (there, next);
    }
}

void Sampler::prepare (double r)
{
    rate = r > 0 ? r : 44100;
    for (auto& v : voices)
        v.stage = Stage::off;
    filtered = 0;
    filterState[0] = filterState[1] = {};
}

void Sampler::setTempo (double bpm, bool constant)
{
    tempo = bpm > 0 ? bpm : 120;
    constantTempo = constant;
}

int Sampler::getNumVoices() const
{
    return (int) std::count_if (voices.begin(), voices.end(), [] (auto& v) { return v.stage != Stage::off; });
}

void Sampler::cut()
{
    for (auto& v : voices)
        if (v.stage != Stage::off)
            v.stage = Stage::cut;
}

void Sampler::start (int layer, int note, double gain)
{
    // one that is free, or else the one that has nearly faded away
    Voice* v = nullptr;
    for (auto& x : voices)
    {
        if (x.stage == Stage::off)
        {
            v = &x;
            break;
        }
        if (x.stage == Stage::cut && (v == nullptr || x.level < v->level))
            v = &x;
    }
    if (v == nullptr)
        return;
    *v = {};
    v->stage = Stage::attack;
    v->note = note;
    v->layer = layer;
    v->age = count;
    v->at = -1;                         // where it begins, and how fast, is known when it sounds
    v->gain = gain;
}

void Sampler::handle (const juce::MidiMessage& m)
{
    if (m.isNoteOn())
    {
        // only so many at once: the oldest fades out. With MONO all of them do
        std::array<juce::uint32, mostHits> ages {};
        int hits = 0;
        auto oldest = count + 1;
        for (auto& x : voices)
            if (x.stage != Stage::off && x.stage != Stage::cut)
            {
                if (hits < mostHits && std::find (ages.begin(), ages.begin() + hits, x.age) == ages.begin() + hits)
                    ages[(size_t) hits++] = x.age;
                oldest = juce::jmin (oldest, x.age);
            }
        for (auto& x : voices)
            if (x.stage != Stage::off && (settings.mono || (hits >= mostHits && x.age == oldest)))
                x.stage = Stage::cut;

        ++count;
        const auto loud = m.getFloatVelocity();
        const auto gain = 1 - settings.velocity + settings.velocity * loud * loud;
        std::array<int, mostLayers> heard {};
        int n = 0;
        for (int i = 0; i < settings.layers; ++i)
            if (settings.layer (i).on)
                heard[(size_t) n++] = i;
        if (n == 0)
            return;
        if (settings.play == byStrength)
            start (heard[(size_t) juce::jlimit (0, n - 1, (m.getVelocity() - 1) * n / 127)], m.getNoteNumber(), gain);
        else if (settings.play == inTurn)
            start (heard[(size_t) (turn++ % n)], m.getNoteNumber(), gain);
        else
            for (int i = 0; i < n; ++i)
                start (heard[(size_t) i], m.getNoteNumber(), gain);
    }
    else if (m.isNoteOff())
    {
        if (settings.gate)
            for (auto& v : voices)
                if (v.note == m.getNoteNumber() && (v.stage == Stage::attack || v.stage == Stage::decay))
                    v.stage = Stage::release;
    }
    else if (m.isAllSoundOff())
        cut();
    else if (m.isAllNotesOff())
        for (auto& v : voices)
            if (v.stage == Stage::attack || v.stage == Stage::decay)
                v.stage = Stage::release;
}

/** What comes next of a sound, forwards or backwards, and silence behind it. */
static auto reader (const Sampler::Sound& sound, double& at, double first, double last, bool reverse)
{
    return [&sound, &at, first, last, reverse] (juce::AudioBuffer<float>& b, int n)
    {
        const auto length = sound.audio.getNumSamples();
        for (int c = 0; c < b.getNumChannels(); ++c)
        {
            const auto* s = sound.audio.getReadPointer (juce::jmin (c, sound.audio.getNumChannels() - 1));
            auto* d = b.getWritePointer (c);
            for (int i = 0; i < n; ++i)
            {
                const auto p = at + i;
                const auto k = (int) (reverse ? first + last - 1 - p : p);
                d[i] = p < last && juce::isPositiveAndBelow (k, length) ? s[k] : 0.0f;
            }
        }
        at += n;
    };
}

void Sampler::begin (Voice& v, const Sound& sound, double first, double last)
{
    const auto& layer = settings.layer (v.layer);
    v.at = first;
    if (! layer.warp || layer.tempo <= 0 || (constantTempo && layer.numMarks == 0 && std::abs (layer.tempo / tempo - 1) < 1.0e-6 && std::abs (v.note - 60 + layer.semitones) < 1.0e-6))
        return;
    auto& mine = stretchers[(size_t) v.layer];
    if (mine[0] == nullptr)
        return;                         // it is being made
    const auto user = [&] (Stretcher* s) { return std::find_if (voices.begin(), voices.end(), [&] (auto& x) { return &x != &v && x.stage != Stage::off && x.stretcher == s; }); };
    auto* one = mine[0].get();
    if (const auto a = user (one); a != voices.end())
    {
        const auto b = user (mine[1].get());
        if (b == voices.end() || b->age < a->age)
            one = mine[1].get();
        if (b != voices.end())
            (b->age < a->age ? b : a)->stage = Stage::off;
        // the one that goes on is the hit before, which ends now
        for (auto& x : voices)
            if (&x != &v && x.stage != Stage::off && x.stretcher != nullptr && x.layer == v.layer)
                x.stage = Stage::cut;
    }
    v.stretcher = one;
    one->read = first;
    one->begin ({ layer, (double) sound.length, (double) sound.first, first, last, tempo, rate / sound.rate }, std::pow (2.0, (v.note - 60 + layer.semitones) / 12) * sound.rate / rate, reader (sound, one->read, first, last, layer.reverse));
}

void Sampler::renderVoice (Voice& v, juce::AudioBuffer<float>& out, int start, int n)
{
    const auto* sound = playing[(size_t) v.layer];
    if (sound == nullptr || v.layer >= settings.layers)
    {
        v.stage = Stage::off;
        return;
    }
    const auto& layer = settings.layer (v.layer);
    const auto& from = sound->audio;
    const int length = from.getNumSamples(), channels = juce::jmin (2, out.getNumChannels());
    const auto whole = (double) sound->length, before = (double) sound->first;
    const auto first = std::floor (layer.start * whole + 1.0e-6) - before, last = juce::jmax (first + 1, std::ceil (layer.end * whole - 1.0e-6) - before);
    if (first < 0)
        return;                         // that part is still being read
    const auto slower = [this] (double seconds) { return seconds > 0 ? std::exp (-5.0 / (seconds * rate)) : 0.0; };
    const auto decay = slower (settings.decay), release = slower (settings.release);
    const auto rises = settings.attack > 0 ? 1 / (settings.attack * rate) : 1.0, falls = 1 / (cutTime * rate);
    const auto pitch = std::pow (2.0, (v.note - 60 + layer.semitones) / 12);

    const bool fresh = v.at < 0;
    if (fresh)
        begin (v, *sound, first, last);
    auto* stretcher = v.stretcher;
    const Pace pace { layer, whole, before, first, last, tempo, rate / sound->rate };
    auto change = 1.0e12;               // there the step is another one
    if (stretcher != nullptr)
    {
        if (const auto p = pitch * sound->rate / rate; std::abs (stretcher->rubber.getPitchScale() - p) > 1.0e-9)
            stretcher->rubber.setPitchScale (p);
        v.step = layer.tempo > 0 ? 1 / pace.ratio (v.at) : 1 / stretcher->rubber.getTimeRatio();
        change = v.at + pace.stays (v.at);
    }
    else
        v.step = sound->rate / rate * pitch;

    const auto left = layer.gain * (layer.pan > 0 ? 1 - layer.pan : 1.0), right = layer.gain * (layer.pan < 0 ? 1 + layer.pan : 1.0);
    if (fresh)
    {
        v.left = left;
        v.right = right;
    }
    const auto towards = 1 - std::exp (-1 / (0.005 * rate));
    // it does not click where it is cut off
    const auto fade = juce::jmax (settings.fadeOut, last + before < whole || layer.reverse ? edge : 0.0) * rate * (stretcher != nullptr && layer.tempo > 0 ? 1 / pace.ratio (last - 1) : v.step);
    for (int done = 0; done < n && v.stage != Stage::off;)
    {
        const auto now = juce::jmin (n - done, Stretcher::piece);
        if (stretcher != nullptr)
            stretcher->fetch (now, pace, reader (*sound, stretcher->read, first, last, layer.reverse));
        for (int i = 0; i < now; ++i)
        {
            switch (v.stage)
            {
                case Stage::attack:     v.level += rises;   if (v.level >= 1)   { v.level = 1; v.stage = Stage::decay; }    break;
                case Stage::decay:      v.level = settings.sustain + (v.level - settings.sustain) * decay;                  break;
                case Stage::release:    v.level *= release;                                                                 break;
                case Stage::cut:        v.level -= falls;                                                                   break;
                case Stage::off:        break;
            }
            if (v.level < silent && v.stage != Stage::attack)
            {
                v.stage = Stage::off;
                break;
            }
            v.left += (left - v.left) * towards;
            v.right += (right - v.right) * towards;
            auto g = v.level * v.gain;
            if (v.at > last - fade)
                g *= juce::jmax (0.0, (last - v.at) / fade);
            const auto place = layer.reverse ? first + last - 1 - v.at : v.at;
            const int at = (int) std::floor (place);
            const auto t = (float) (place - at);
            for (int c = 0; c < channels; ++c)
            {
                float value;
                if (stretcher != nullptr)
                    value = stretcher->out.getSample (juce::jmin (c, stretcher->channels - 1), i);
                else
                {
                    const auto* s = from.getReadPointer (juce::jmin (c, from.getNumChannels() - 1));
                    const auto sample = [&] (int k) { return juce::isPositiveAndBelow (k, length) ? s[k] : 0.0f; };
                    // a curve through four neighbours
                    const float a = sample (at - 1), b = sample (at), d = sample (at + 1), e = sample (at + 2);
                    value = b + 0.5f * t * (d - a + t * (2 * a - 5 * b + 4 * d - e + t * (3 * (b - d) + e - a)));
                }
                out.addSample (c, start + done + i, (float) (value * g * (channels == 1 ? layer.gain : c == 0 ? v.left : v.right)));
            }
            v.at += v.step;
            if (v.at >= change)
            {
                v.step = 1 / pace.ratio (v.at);
                change = v.at + pace.stays (v.at);
            }
            if (v.at >= last)
            {
                v.stage = Stage::off;
                break;
            }
        }
        done += now;
    }
}

/** One knob for two filters of 12 dB per octave: to the left the heights go, to the right the lows. */
void Sampler::filter (juce::AudioBuffer<float>& b, int n)
{
    double g = 0, k = 1.2, norm = 1;
    const auto towards = 1 - std::exp (-16 / (0.01 * rate));
    for (int i = 0; i < n; ++i)
    {
        if (i % 16 == 0)
        {
            filtered += (settings.filter - filtered) * towards;
            if (std::abs (settings.filter - filtered) < 1.0e-4)
                filtered = settings.filter;
            const auto hz = filtered < 0 ? 20000 * std::pow (60.0 / 20000, -filtered) : 20 * std::pow (8000.0 / 20, filtered);
            g = std::tan (juce::MathConstants<double>::pi * juce::jmin (0.45, hz / rate));
            norm = 1 / (1 + g * (g + k));
        }
        const auto wet = juce::jmin (1.0, std::abs (filtered) * 50);
        for (int c = 0; c < 2; ++c)
        {
            auto& s = filterState[c];
            const double x = b.getSample (c, i);
            const auto high = (x - (g + k) * s.a - s.b) * norm, band = high * g + s.a, low = band * g + s.b;
            s.a = band + high * g;
            s.b = low + band * g;
            b.setSample (c, i, (float) (x + wet * ((filtered < 0 ? low : high) - x)));
        }
    }
}

void Sampler::render (juce::AudioBuffer<float>& out, int start, int n)
{
    const juce::SpinLock::ScopedTryLockType l (lock);
    if (! l.isLocked())
        return;
    settings = wanted;
    if (settings.filter == 0 && filtered == 0)
    {
        for (auto& v : voices)
            if (v.stage != Stage::off)
                renderVoice (v, out, start, n);
    }
    else
        for (int done = 0; done < n;)
        {
            const auto now = juce::jmin (n - done, scratch.getNumSamples());
            scratch.clear();
            for (auto& v : voices)
                if (v.stage != Stage::off)
                    renderVoice (v, scratch, 0, now);
            filter (scratch, now);
            const auto channels = juce::jmin (2, out.getNumChannels());
            for (int c = 0; c < channels; ++c)
                out.addFrom (c, start + done, scratch, c, 0, now);
            done += now;
        }
    for (int i = 0; i < settings.layers; ++i)
    {
        const Voice* newest = nullptr;
        for (auto& v : voices)
            if (v.layer == i && v.stage != Stage::off && v.stage != Stage::cut && v.at >= 0 && (newest == nullptr || v.age > newest->age))
                newest = &v;
        const auto* s = playing[(size_t) i];
        auto at = -1.0;
        if (newest != nullptr && s != nullptr && s->length > 0)
        {
            const auto& layer = settings.layer (i);
            at = (newest->at + (double) s->first) / (double) s->length;
            if (layer.reverse)
                at = layer.start + layer.end - at;
        }
        places[(size_t) i] = (float) at;
    }
}
} // namespace nd
