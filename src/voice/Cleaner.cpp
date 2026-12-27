#include "Cleaner.h"
#include <rnnoise.h>

namespace nd
{
VoiceCleaner::VoiceCleaner() : state (rnnoise_create (nullptr))     { jassert (rnnoise_get_frame_size() == frame); }
VoiceCleaner::~VoiceCleaner()                                       { rnnoise_destroy (state); }

void VoiceCleaner::process (float* s, int n)
{
    constexpr float loudest = 0.89f, scale = 32768.0f;      // -1 dB; the network was trained with 16-bit numbers
    const auto wanted = gain.load();
    for (int i = 0; i < n; ++i)
    {
        in[place] = s[i] * scale;
        auto x = out[place] / scale;

        now += (wanted - now) * 0.002f;
        x *= now;
        const auto need = std::abs (x) > loudest ? loudest / std::abs (x) : 1.0f;
        reduction = need < reduction ? need : reduction + (need - reduction) * 0.0004f;
        s[i] = x * reduction;

        if (++place < frame)
            continue;
        place = 0;
        // it always listens, so that it knows the room when it is switched on
        float clean[frame];
        rnnoise_process_frame (state, clean, in);
        const bool on = removesNoise;
        for (int k = 0; k < frame; ++k)
        {
            const auto w = on == wasOn ? 1.0f : (float) k / frame;
            out[k] = on ? clean[k] * w + in[k] * (1.0f - w) : in[k] * w + clean[k] * (1.0f - w);
        }
        wasOn = on;
    }
}
} // namespace nd
