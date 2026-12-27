#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

struct DenoiseState;

namespace nd
{
/** Makes a voice ready for the others: takes fans, keyboards and rooms out of it with a small neural network
    (RNNoise, it runs here and sends nothing anywhere), and sets how loud it is. Mono at 48 kHz.

    Only for the voice chat. What is recorded never goes through this. */
class VoiceCleaner
{
public:
    VoiceCleaner();
    ~VoiceCleaner();

    std::atomic<bool> removesNoise { true };
    /** Louder for everybody. A limiter keeps it from clipping. */
    std::atomic<float> gain { 1.0f };

    /** On the audio thread, in place, any number of samples. It comes out 10 ms late. */
    void process (float* samples, int n);

private:
    static constexpr int frame = 480;
    DenoiseState* state;
    float in[frame] {}, out[frame] {};
    int place = 0;
    float reduction = 1, now = 1;
    bool wasOn = true;
};
} // namespace nd
