#include "Sampler.h"
#include "../core/Effects.h"
#include "../core/Pads.h"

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

Sampler::Settings Sampler::Settings::fromKnobs (const std::function<double (int)>& knob)
{
    const auto& knobs = Effect::find (pads::sampler)->knobs;
    const auto value = [&] (int i) { return knobs[(size_t) i].toValue (knob (i)); };
    using namespace SamplerKnob;
    Settings s;
    s.gain = juce::Decibels::decibelsToGain (value (SamplerKnob::gain));
    s.semitones = std::round (value (pitch)) + value (fine) / 100;
    s.start = value (SamplerKnob::start) / 100;
    s.end = value (SamplerKnob::end) / 100;
    s.attack = value (SamplerKnob::attack) / 1000;
    s.decay = value (SamplerKnob::decay) / 1000;
    s.sustain = value (SamplerKnob::sustain) / 100;
    s.release = value (SamplerKnob::release) / 1000;
    s.velocity = value (SamplerKnob::velocity) / 100;
    s.gate = value (SamplerKnob::gate) >= 0.5;
    return s;
}

void Sampler::setSound (std::shared_ptr<const Sound> s)
{
    if (s == sound)
        return;
    {
        const juce::SpinLock::ScopedLockType l (lock);
        playing = s.get();
        for (auto& v : voices)
            v.stage = Stage::off;
    }
    sound = std::move (s);
}

void Sampler::set (const Settings& s)
{
    const juce::SpinLock::ScopedLockType l (lock);
    wanted = s;
}

void Sampler::prepare (double r)
{
    rate = r > 0 ? r : 44100;
    for (auto& v : voices)
        v.stage = Stage::off;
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

void Sampler::handle (const juce::MidiMessage& m)
{
    if (m.isNoteOn())
    {
        // one that is free, or else the oldest
        auto* v = &voices[0];
        for (auto& x : voices)
        {
            if (x.stage == Stage::off)
            {
                v = &x;
                break;
            }
            if (x.age < v->age)
                v = &x;
        }
        *v = {};
        v->stage = Stage::attack;
        v->note = m.getNoteNumber();
        v->age = ++count;
        v->at = -1;                         // where it begins, and how fast, is known when it sounds
        const auto loud = m.getFloatVelocity();
        v->gain = 1 - settings.velocity + settings.velocity * loud * loud;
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

void Sampler::render (juce::AudioBuffer<float>& out, int start, int n)
{
    const juce::SpinLock::ScopedTryLockType l (lock);
    if (! l.isLocked())
        return;
    settings = wanted;
    if (playing == nullptr)
        return;
    const auto& from = playing->audio;
    const int length = from.getNumSamples(), channels = juce::jmin (2, out.getNumChannels());
    const auto whole = (double) playing->length, before = (double) playing->first;
    const auto first = std::floor (settings.start * whole + 1.0e-6) - before, last = juce::jmax (first + 1, std::ceil (settings.end * whole - 1.0e-6) - before);
    if (first < 0)
        return;                         // that part is still being read
    const auto slower = [this] (double seconds) { return seconds > 0 ? std::exp (-5.0 / (seconds * rate)) : 0.0; };
    const auto decay = slower (settings.decay), release = slower (settings.release);
    const auto rises = settings.attack > 0 ? 1 / (settings.attack * rate) : 1.0, falls = 1 / (cutTime * rate);

    for (auto& v : voices)
    {
        if (v.stage == Stage::off)
            continue;
        v.step = playing->rate / rate * std::pow (2.0, (v.note - 60 + settings.semitones) / 12);
        if (v.at < 0)
            v.at = first;
        const auto fadeAt = last - edge * rate * v.step;            // it does not click where it is cut off
        for (int i = 0; i < n && v.stage != Stage::off; ++i)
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
            auto g = v.level * v.gain * settings.gain;
            if (v.at > fadeAt && last + before < whole)
                g *= juce::jmax (0.0, (last - v.at) / (last - fadeAt));
            const int at = (int) v.at;
            const auto t = (float) (v.at - at);
            for (int c = 0; c < channels; ++c)
            {
                const auto* s = from.getReadPointer (juce::jmin (c, from.getNumChannels() - 1));
                const auto sample = [&] (int k) { return juce::isPositiveAndBelow (k, length) ? s[k] : 0.0f; };
                // a curve through four neighbours
                const float a = sample (at - 1), b = sample (at), d = sample (at + 1), e = sample (at + 2);
                const auto value = b + 0.5f * t * (d - a + t * (2 * a - 5 * b + 4 * d - e + t * (3 * (b - d) + e - a)));
                out.addSample (c, start + i, (float) (value * g));
            }
            v.at += v.step;
            if (v.at >= last)
                v.stage = Stage::off;
        }
    }
}
} // namespace nd
