#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

namespace nd
{
/** The RMS level of a stream of sound, over about 300 ms as usual for meters. Written in the audio callback, read anywhere.
    A sine at full scale is -3 dBFS. */
class Loudness
{
public:
    void add (const float* const* channels, int numChannels, int start, int numSamples, double rate)
    {
        if (numSamples <= 0 || rate <= 0)
            return;
        const auto part = 1 - std::exp (-numSamples / (0.3 * rate));
        double most = 0;
        for (int c = 0; c < 2; ++c)
        {
            double sum = 0;
            if (c < numChannels && channels[c] != nullptr)
                for (int i = start; i < start + numSamples; ++i)
                    sum += (double) channels[c][i] * channels[c][i];
            power[c] += (sum / numSamples - power[c]) * part;
            // a plugin that goes wrong must not stay in here for good
            if (! std::isfinite (power[c]) || power[c] < 1.0e-12)
                power[c] = 0;
            most = juce::jmax (most, power[c]);
        }
        loudest = (float) most;
    }
    void reset()            { power[0] = power[1] = 0; loudest = 0; }
    float dB() const        { return juce::Decibels::gainToDecibels (std::sqrt (loudest.load()), -100.0f); }

private:
    double power[2] {};
    std::atomic<float> loudest { 0 };
};
} // namespace nd
