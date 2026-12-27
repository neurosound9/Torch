#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

namespace nd
{
/** Changes the sample rate of a sound that arrives in pieces, without losing anything between them. */
class RateChanger
{
public:
    /** Not on the audio thread. The capacity is in samples at the first rate. */
    void prepare (double from, double to, int capacity)
    {
        ratio = from / to;
        waiting.assign ((size_t) capacity, 0.0f);
        count = 0;
        filter.reset();
    }

    /** How many more samples must be pushed before n can be pulled. */
    int missingFor (int n) const        { return juce::jmax (0, needed (n) - count); }
    /** How many samples can be pulled now. */
    int ready() const                   { return juce::jmax (0, (int) ((count - 2) / ratio)); }

    /** Takes every step-th value. */
    void push (const float* in, int n, int step = 1)
    {
        n = juce::jmin (n, (int) waiting.size() - count);
        for (int i = 0; i < n; ++i)
            waiting[(size_t) (count + i)] = in[i * step];
        count += juce::jmax (0, n);
    }

    void pull (float* out, int n)
    {
        jassert (missingFor (n) == 0);
        const auto used = juce::jlimit (0, count, filter.process (ratio, waiting.data(), out, n));
        std::copy (waiting.begin() + used, waiting.begin() + count, waiting.begin());
        count -= used;
    }

private:
    double ratio = 1;
    std::vector<float> waiting;
    int count = 0;
    juce::Interpolators::WindowedSinc filter;

    int needed (int n) const            { return (int) std::ceil (n * ratio) + 2; }
};
} // namespace nd
