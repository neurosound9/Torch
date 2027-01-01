#include "Slices.h"
#include "Pads.h"
#include "Edits.h"
#include "Effects.h"

namespace nd
{
std::vector<slices::int64> slices::attacks (juce::AudioFormatReader& reader, int64 from, int64 to, double sensitivity, double shortest)
{
    from = juce::jlimit ((int64) 0, reader.lengthInSamples, from);
    to = juce::jlimit (from, reader.lengthInSamples, to);
    const auto rate = reader.sampleRate;
    const int hop = juce::jmax (16, juce::roundToInt (rate * 0.003));
    if (rate <= 0 || to - from < hop * 8)
        return {};

    // How loud each short step is, in dB. The difference to the sample before stands beside the sound itself: an attack is bright
    std::vector<float> level;
    const int block = hop * 256, channels = juce::jlimit (1, 2, (int) reader.numChannels);
    juce::AudioBuffer<float> b (channels, block);
    float last[2] {};
    for (auto at = from; at < to; at += block)
    {
        const auto n = (int) juce::jmin ((int64) block, to - at);
        reader.read (&b, 0, n, at, true, true);
        for (int i = 0; i < n; i += hop)
        {
            double sum = 0;
            const int end = juce::jmin (n, i + hop);
            for (int c = 0; c < channels; ++c)
                for (int k = i; k < end; ++k)
                {
                    const auto x = b.getSample (c, k), d = x - last[c];
                    last[c] = x;
                    sum += x * x * 0.25 + d * d;
                }
            level.push_back ((float) (10 * std::log10 (sum / juce::jmax (1, (end - i) * channels) + 1.0e-9)));
        }
    }

    // how much louder than just before it
    const int steps = (int) level.size(), back = 5;
    const auto loudest = *std::max_element (level.begin(), level.end());
    std::vector<float> rise ((size_t) steps);
    for (int i = 0; i < steps; ++i)
    {
        float before = 0;
        for (int k = 1; k <= back; ++k)
            before = juce::jmax (k == 1 ? -200.0f : before, i >= k ? level[(size_t) (i - k)] : -90.0f);
        rise[(size_t) i] = juce::jmax (0.0f, level[(size_t) i] - juce::jmax (before, loudest - 60));
    }
    const auto s = juce::jlimit (0.0, 1.0, sensitivity);
    const auto needed = (float) (18 - 15 * s), audible = (float) (loudest - 12 - 40 * s);

    std::vector<int64> out;
    auto before = from;
    const auto gap = (int64) juce::jmax (shortest * rate, (double) hop * 4);
    for (int i = 1; i < steps; ++i)
    {
        if (rise[(size_t) i] < needed)
            continue;
        // the top of the step may come a little later
        auto top = level[(size_t) i];
        for (int k = 1; k <= 4 && i + k < steps; ++k)
            top = juce::jmax (top, level[(size_t) (i + k)]);
        const auto at = from + (int64) i * hop;
        if (top < audible || at - before < gap || to - at < gap)
            continue;

        // to the sample: from there on it is no longer as quiet as before
        juce::AudioBuffer<float> around (channels, hop * 3);
        const auto begin = juce::jmax (from, at - hop * 2);
        const auto n = (int) juce::jmin ((int64) around.getNumSamples(), to - begin);
        reader.read (&around, 0, n, begin, true, true);
        const auto peak = around.getMagnitude (0, n), quiet = around.getMagnitude (0, juce::jmin (n, hop));
        const auto limit = juce::jmax (quiet * 1.5f, peak * 0.1f);
        int first = juce::jmin (n - 1, hop * 2);
        for (int k = hop / 2; k < n; ++k)
        {
            float x = 0;
            for (int c = 0; c < channels; ++c)
                x = juce::jmax (x, std::abs (around.getSample (c, k)));
            if (x > limit)
            {
                first = k;
                break;
            }
        }
        // and back to where the wave crosses the middle, so that it does not click
        for (int k = first; k > juce::jmax (0, first - hop); --k)
            if (around.getSample (0, k) * around.getSample (0, k - 1) <= 0)
            {
                first = k;
                break;
            }
        const auto place = begin + first;
        if (place - before < gap)
            continue;
        out.push_back (place);
        before = place;
        if ((int) out.size() >= mostPieces - 1)
            break;
    }
    return out;
}

slices::int64 slices::zeroNear (juce::AudioFormatReader& reader, int64 at, int reach)
{
    const auto from = juce::jmax ((int64) 1, at - reach), to = juce::jmin (reader.lengthInSamples - 1, at + reach);
    if (to <= from || at <= 0 || at >= reader.lengthInSamples)
        return at;
    const int n = (int) (to - from) + 2, channels = juce::jlimit (1, 2, (int) reader.numChannels);
    juce::AudioBuffer<float> b (channels, n);
    reader.read (&b, 0, n, from - 1, true, true);
    const auto x = [&] (int i) { return channels == 1 ? b.getSample (0, i) : b.getSample (0, i) + b.getSample (1, i); };
    int64 best = -1;
    for (int i = 1; i < n; ++i)
        if ((x (i - 1) <= 0 && x (i) >= 0) || (x (i - 1) >= 0 && x (i) <= 0))
        {
            // of the two around the crossing the one that is nearer to the middle
            const auto here = from - 1 + (std::abs (x (i - 1)) < std::abs (x (i)) ? i - 1 : i);
            if (best < 0 || std::abs (here - at) < std::abs (best - at))
                best = here;
        }
    return best < 0 ? at : best;
}

std::vector<slices::int64> slices::every (int64 from, int64 to, double samples)
{
    std::vector<int64> out;
    if (samples >= 16)
        for (int i = 1; i < mostPieces; ++i)
        {
            const auto at = from + (int64) std::llround (samples * i);
            if (at >= to - 16)
                break;
            out.push_back (at);
        }
    return out;
}

std::vector<slices::int64> slices::equal (int64 from, int64 to, int pieces)
{
    std::vector<int64> out;
    pieces = juce::jlimit (1, mostPieces, pieces);
    if (to - from >= pieces * 16)
        for (int i = 1; i < pieces; ++i)
            out.push_back (from + (to - from) * i / pieces);
    return out;
}

Changes edits::slicePad (const Document& d, const String& padId, const std::vector<std::pair<double, double>>& parts, int* made)
{
    if (made != nullptr)
        *made = 0;
    auto* pad = d.find (padId);
    auto* rack = pads::rackOf (d, padId);
    auto* insert = rack != nullptr ? pads::instrumentOf (d, padId) : nullptr;
    if (insert == nullptr || insert->str ("effect") != pads::sampler || parts.empty())
        return {};
    auto now = d;
    Changes all;
    const auto add = [&] (const Changes& c)
    {
        now.apply ({ "scratch", {}, c });
        all.insert (all.end(), c.begin(), c.end());
    };
    const auto& knobs = Effect::find (pads::sampler)->knobs;
    const auto rackId = rack->id, name = pad->str ("name");
    int note = pads::noteOf (*pad), count = 0;
    for (auto& [from, to] : parts)
    {
        auto id = padId;
        if (count > 0)
        {
            note = pads::freeNote (now, rackId, note);
            if (note < 0)
                break;
            add (copyPad (now, padId, note));
            id = pads::of (now, rackId).at (note)->id;
        }
        ++count;
        add ({ Change::set (pads::instrumentOf (now, id)->id, { { "p" + String ((int) SamplerKnob::start), knobs[SamplerKnob::start].toProportion (from * 100) },
                                                               { "p" + String ((int) SamplerKnob::end), knobs[SamplerKnob::end].toProportion (to * 100) } }) });
    }
    // the names come last, or every copy would have the "1" as well
    if (count > 1)
    {
        note = pads::noteOf (*pad);
        const auto there = pads::of (now, rackId);
        const auto before = pads::of (d, rackId);
        int i = 0;
        for (auto& [n, p] : there)
            if (n >= note && (p->id == padId || before.count (n) == 0))
                add ({ Change::set (p->id, { { "name", name + " " + String (++i) } }) });
    }
    if (made != nullptr)
        *made = count;
    return all;
}
} // namespace nd
