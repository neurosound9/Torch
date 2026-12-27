#include "Metronome.h"
#include <cmath>

namespace nd
{
int ClickSettings::kindOf (int n) const
{
    if (n < pattern.length())
        return juce::jlimit (0, 2, pattern.substring (n, n + 1).getIntValue());
    return n == 0 ? 2 : 1;
}

juce::var ClickSettings::toVar() const
{
    auto* o = new juce::DynamicObject();
    const juce::var v (o);
    o->setProperty ("sound", sound);        o->setProperty ("accentSound", accentSound);
    o->setProperty ("volume", volume);      o->setProperty ("beats", beats);        o->setProperty ("unit", unit);
    o->setProperty ("division", division);  o->setProperty ("accent", accent);
    o->setProperty ("beat", beat);          o->setProperty ("between", between);
    o->setProperty ("pattern", pattern);
    return v;
}

ClickSettings ClickSettings::fromVar (const juce::var& v)
{
    ClickSettings s;
    if (! v.isObject())
        return s;
    const auto db = [&] (const char* key, double initial) { return v.hasProperty (key) ? juce::jlimit (-60.0, 12.0, (double) v[key]) : initial; };
    if (v["sound"].toString().isNotEmpty())
        s.sound = v["sound"].toString();
    s.accentSound = v["accentSound"].toString();
    s.volume = db ("volume", s.volume);
    s.accent = db ("accent", s.accent);
    s.beat = db ("beat", s.beat);
    s.between = db ("between", s.between);
    s.beats = juce::jlimit (0, 32, (int) v["beats"]);
    if (const int u = v["unit"]; u == 2 || u == 8 || u == 16)
        s.unit = u;
    s.division = juce::jlimit (1, 8, (int) v["division"]);
    s.pattern = v["pattern"].toString().retainCharacters ("012").substring (0, 32);
    return s;
}

//==============================================================================
namespace
{
/** A struck sound: a few partials that fade away, and a little noise at the start. */
struct Recipe
{
    const char* name;
    struct Partial { double hz, level, fade; };     ///< fade: seconds to 1/e
    std::vector<Partial> partials;
    double noise, noiseFade, higher;                ///< higher: how far up the accent is
};

const std::vector<Recipe>& recipes()
{
    static const std::vector<Recipe> all {
        { "Classic",  { { 1000, 0.8, 0.012 }, { 2000, 0.15, 0.006 } },                                   0.0,  0.001, 1.6 },
        { "Digital",  { { 2000, 0.7, 0.007 }, { 4000, 0.2, 0.004 } },                                    0.0,  0.001, 1.5 },
        { "Wood",     { { 820, 0.7, 0.016 }, { 1390, 0.4, 0.010 }, { 2650, 0.15, 0.005 } },              0.12, 0.002, 1.35 },
        { "Claves",   { { 2450, 0.85, 0.020 }, { 5100, 0.12, 0.006 } },                                  0.05, 0.001, 1.2 },
        { "Sticks",   { { 1650, 0.35, 0.006 }, { 3300, 0.3, 0.004 } },                                   0.5,  0.004, 1.25 },
        { "Rimshot",  { { 480, 0.45, 0.010 }, { 1720, 0.45, 0.008 } },                                   0.45, 0.006, 1.2 },
        { "Cowbell",  { { 562, 0.5, 0.060 }, { 845, 0.5, 0.050 }, { 1690, 0.15, 0.020 } },               0.05, 0.002, 1.3 },
        { "Hi-hat",   { { 7600, 0.1, 0.010 } },                                                          0.8,  0.014, 1.0 },
        { "Kick",     { { 62, 0.9, 0.060 }, { 130, 0.4, 0.015 } },                                       0.10, 0.002, 1.35 },
        { "Beep",     { { 880, 0.6, 0.045 } },                                                           0.0,  0.001, 2.0 }
    };
    return all;
}
}

juce::StringArray ClickSounds::names()
{
    juce::StringArray s;
    for (auto& r : recipes())
        s.add (r.name);
    return s;
}

juce::AudioBuffer<float> ClickSounds::make (const String& sound, bool high, double rate)
{
    for (auto& r : recipes())
    {
        if (sound != r.name)
            continue;
        const auto up = high ? r.higher : 1.0;
        double longest = r.noiseFade;
        for (auto& p : r.partials)
            longest = juce::jmax (longest, p.fade);
        juce::AudioBuffer<float> b (1, juce::jmax (1, (int) (rate * longest * 8)));
        juce::Random random (1);
        double last = 0;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const auto t = i / rate;
            double v = 0;
            for (auto& p : r.partials)
                if (p.hz * up < rate * 0.45)
                    v += p.level * std::sin (juce::MathConstants<double>::twoPi * p.hz * up * t) * std::exp (-t / p.fade);
            const auto white = random.nextDouble() * 2 - 1;
            v += r.noise * (white - last) * 0.5 * std::exp (-t / r.noiseFade);
            last = white;
            b.setSample (0, i, (float) (v * juce::jmin (1.0, t / 0.0004)));
        }
        b.applyGain (0.7f / juce::jmax (0.001f, b.getMagnitude (0, b.getNumSamples())));
        b.applyGainRamp (b.getNumSamples() * 9 / 10, b.getNumSamples() - b.getNumSamples() * 9 / 10, 1, 0);
        return b;
    }

    if (! juce::File::isAbsolutePath (sound))
        return {};
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File (sound)));
    if (reader == nullptr || reader->sampleRate <= 0)
        return {};
    // a click, not a song
    const auto count = (int) juce::jmin (reader->lengthInSamples, (juce::int64) (reader->sampleRate * 2));
    juce::AudioBuffer<float> read ((int) juce::jlimit (1u, 2u, reader->numChannels), count);
    if (count < 1 || ! reader->read (&read, 0, count, 0, true, true))
        return {};
    if (read.getNumChannels() > 1)
    {
        read.applyGain (0.5f);
        read.addFrom (0, 0, read, 1, 0, count);
    }
    const auto speed = reader->sampleRate / rate * (high ? 1.19 : 1.0);        // the accent is three semitones higher
    juce::AudioBuffer<float> out (1, juce::jmax (1, (int) (count / speed)));
    out.clear();
    juce::LagrangeInterpolator resampler;
    resampler.process (speed, read.getReadPointer (0), out.getWritePointer (0), out.getNumSamples(), count, 0);
    return out;
}

//==============================================================================
void Metronome::set (const ClickSettings& s, double bar, double unit, bool on)
{
    const juce::ScopedLock sl (building);
    if (setup != nullptr && s == wanted && juce::exactlyEqual (bar, wantedBar) && juce::exactlyEqual (unit, wantedUnit) && on == wantedOn)
        return;
    wanted = s;
    wantedBar = bar;
    wantedUnit = unit;
    wantedOn = on;
    rebuild();
}

void Metronome::prepare (double sampleRate)
{
    const juce::ScopedLock sl (building);
    if (juce::exactlyEqual (rate, sampleRate))
        return;
    rate = sampleRate;
    rebuild();
}

void Metronome::rebuild()
{
    if (rate <= 0)
        return;
    auto next = std::make_shared<Setup>();
    next->settings = wanted;
    next->beatsInBar = wanted.beats > 0 ? wanted.beats : juce::jmax (1.0, wantedBar);
    next->unit = juce::jmax (1.0, wanted.beats > 0 ? (double) wanted.unit : wantedUnit);
    next->on = wantedOn;
    next->sounds[0] = ClickSounds::make (wanted.sound, false, rate);
    if (next->sounds[0].getNumSamples() == 0)       // a file that has gone
        next->sounds[0] = ClickSounds::make ("Classic", false, rate);
    next->sounds[1] = wanted.accentSound.isEmpty() ? ClickSounds::make (wanted.sound, true, rate) : ClickSounds::make (wanted.accentSound, false, rate);
    if (next->sounds[1].getNumSamples() == 0)
        next->sounds[1] = ClickSounds::make ("Classic", true, rate);

    std::shared_ptr<const Setup> old = next;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        std::swap (setup, old);
    }
    kept.push_back (std::move (old));
    if (kept.size() > 8)
        kept.erase (kept.begin());
}

void Metronome::process (juce::AudioBuffer<float>& b, int start, int count, double beat, double perSample, bool playing, CountIn counting)
{
    std::shared_ptr<const Setup> s;
    {
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (sl.isLocked())
            s = setup;
    }

    if (s != nullptr)           // from here on a beat is what the metre counts
    {
        beat *= s->unit / 4;
        perSample *= s->unit / 4;
        counting.from *= s->unit / 4;
        counting.to *= s->unit / 4;
    }
    if (playing && s != nullptr && (s->on || beat < counting.to) && perSample > 0)
    {
        const auto perBeat = juce::jmax (1, s->settings.division);
        const auto step = 1.0 / perBeat;
        if (! wasPlaying || beat < lastTick - step || beat > lastTick + 2 * step + count * perSample)
            lastTick = -1.0e9;          // started, or jumped
        const auto end = beat + count * perSample;
        for (auto n = (juce::int64) std::ceil (beat / step - 1.0e-6); (double) n * step < end - 1.0e-9; ++n)
        {
            const auto at = (double) n * step;
            if (at <= lastTick + step * 0.5)
                continue;               // already played at the end of the last piece
            lastTick = at;
            if (at < counting.from - 1.0e-6 || (! s->on && at > counting.to - 1.0e-6))
                continue;

            const auto whole = (juce::int64) std::floor ((double) n / perBeat);
            const bool onBeat = n % perBeat == 0;
            const auto bar = (juce::int64) juce::jmax (1, juce::roundToInt (s->beatsInBar));
            const auto kind = s->settings.kindOf ((int) (((whole % bar) + bar) % bar));
            if (kind == 0)
                continue;               // a silent beat, with what lies between
            const auto db = (onBeat ? (kind == 2 ? s->settings.accent : s->settings.beat) : s->settings.between);
            if (db <= -60 || s->settings.volume <= -60)
                continue;

            auto* v = &voices[0];
            for (auto& other : voices)
                if (other.from == nullptr || other.position > v->position)
                    v = &other;
            v->from = s;
            v->sound = onBeat && kind == 2 ? 1 : 0;
            v->position = -juce::jlimit (0, count - 1, juce::roundToInt ((at - beat) / perSample));
            v->gain = juce::Decibels::decibelsToGain ((float) (db + s->settings.volume), -60.0f);
        }
    }
    wasPlaying = playing;

    for (auto& v : voices)
    {
        if (v.from == nullptr)
            continue;
        auto& sound = v.from->sounds[(size_t) v.sound];
        const auto offset = juce::jmax (0, -v.position);
        const auto from = juce::jmax (0, v.position);
        const auto n = juce::jmin (count - offset, sound.getNumSamples() - from);
        if (n > 0)
            for (int c = 0; c < juce::jmin (2, b.getNumChannels()); ++c)
                b.addFrom (c, start + offset, sound, 0, from, n, v.gain);
        v.position += count;
        if (v.position >= sound.getNumSamples())
            v.position = 1 << 30;       // free
    }
}
} // namespace nd
