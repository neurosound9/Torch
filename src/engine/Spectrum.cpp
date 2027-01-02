#include "Spectrum.h"
#include <juce_dsp/juce_dsp.h>

namespace nd
{
using juce::String;

Spectrum spectrumOf (juce::AudioFormatReader& r)
{
    constexpr int order = 13, size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> window ((size_t) size), work ((size_t) size * 2);
    double weight = 0;
    for (int i = 0; i < size; ++i)
    {
        window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / size));
        weight += window[(size_t) i] * window[(size_t) i];
    }
    const int channels = juce::jlimit (1, 2, (int) r.numChannels);
    juce::AudioBuffer<float> block (channels, size);
    std::vector<double> power ((size_t) size / 2 + 1);
    // of a very long sound a part is enough
    const auto step = juce::jmax ((juce::int64) size / 2, r.lengthInSamples / 4000);
    double ll = 0, rr = 0, lr = 0;
    int blocks = 0;
    for (juce::int64 at = 0; at == 0 || at + size <= r.lengthInSamples; at += step, ++blocks)
    {
        block.clear();
        r.read (&block, 0, (int) juce::jmin ((juce::int64) size, r.lengthInSamples - at), at, true, channels > 1);
        for (int c = 0; c < channels; ++c)
        {
            std::fill (work.begin(), work.end(), 0.0f);
            for (int i = 0; i < size; ++i)
                work[(size_t) i] = block.getSample (c, i) * window[(size_t) i];
            fft.performFrequencyOnlyForwardTransform (work.data());
            for (size_t k = 0; k < power.size(); ++k)
                power[k] += (double) work[k] * work[k];
        }
        if (channels > 1)
            for (int i = 0; i < size; ++i)
            {
                const double a = block.getSample (0, i), b = block.getSample (1, i);
                ll += a * a;
                rr += b * b;
                lr += a * b;
            }
    }
    Spectrum s;
    if (ll > 0 && rr > 0)
        s.together = lr / std::sqrt (ll * rr);
    for (auto& p : power)
        p *= 4.0 / (size * weight * juce::jmax (1, blocks) * channels);
    const auto level = [&] (double from, double to)
    {
        double sum = 0;
        for (auto k = (size_t) juce::jmax (1.0, std::ceil (from * size / r.sampleRate)); k < power.size() && (double) k * r.sampleRate / size < to; ++k)
            sum += power[k];
        return juce::jmax (-150.0, 10 * std::log10 (sum + 1.0e-15));
    };
    for (const auto& [from, to] : { std::pair (20.0, 40.0), std::pair (40.0, 80.0), std::pair (80.0, 160.0), std::pair (160.0, 315.0), std::pair (315.0, 630.0), std::pair (630.0, 1250.0),
                                    std::pair (1250.0, 2500.0), std::pair (2500.0, 5000.0), std::pair (5000.0, 10000.0), std::pair (10000.0, 20000.0) })
        s.bands.push_back ({ from, to, level (from, to) });

    // the strongest places, each at least a third of an octave from the others
    auto rest = power;
    for (int n = 0; n < 4; ++n)
    {
        size_t best = 0;
        for (size_t k = 3; k < rest.size(); ++k)
            if (best == 0 || rest[k] > rest[best])
                best = k;
        const auto hz = (double) best * r.sampleRate / size;
        if (best == 0 || rest[best] < 1.0e-9 || (n > 0 && rest[best] < power[(size_t) std::llround (s.peaks.front().first * size / r.sampleRate)] * 1.0e-3))
            break;
        s.peaks.push_back ({ hz, juce::jmax (level (hz / 1.03, hz * 1.03), 10 * std::log10 (rest[best])) });
        for (size_t k = 0; k < rest.size(); ++k)
            if (const auto f = (double) k * r.sampleRate / size; f > hz / 1.26 && f < hz * 1.26)
                rest[k] = 0;
    }
    return s;
}

String Spectrum::text() const
{
    const auto hz = [] (double f) { return f < 1000 ? String (juce::roundToInt (f)) : String (f / 1000, f < 10000 ? 2 : 1).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + "k"; };
    juce::StringArray b, p;
    for (auto& x : bands)
        b.add (hz (x.from) + "-" + hz (x.to) + ": " + String (x.level, 1));
    for (auto& [f, level] : peaks)
        p.add (hz (f) + " Hz " + String (level, 1));
    return "spectrum in dB by Hz: " + b.joinIntoString (", ") + (p.isEmpty() ? String() : "; strongest at " + p.joinIntoString (", ")) + "; left and right alike: " + String (together, 2) + " (1 mono, 0 wide, below 0 out of phase)";
}
} // namespace nd
