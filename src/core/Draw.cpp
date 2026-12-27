#include "Draw.h"
#include <algorithm>
#include <cmath>

namespace nd::draw
{
String toText (const std::vector<float>& values)
{
    std::vector<juce::uint8> bytes;
    bytes.reserve (values.size() * 3);
    for (auto v : values)
    {
        const auto n = juce::jlimit (-8388607, 8388607, juce::roundToInt ((std::isfinite (v) ? (double) v : 0.0) * 8388608.0));
        for (int shift : { 0, 8, 16 })
            bytes.push_back ((juce::uint8) ((juce::uint32) n >> shift));
    }
    return juce::Base64::toBase64 (bytes.data(), bytes.size());
}

std::vector<float> parse (const String& text)
{
    juce::MemoryOutputStream out;
    if (text.length() > longest * 4 || ! juce::Base64::convertFromBase64 (out, text))
        return {};
    auto* b = static_cast<const juce::uint8*> (out.getData());
    std::vector<float> values (out.getDataSize() / 3);
    for (auto& v : values)
    {
        v = (float) ((juce::int32) ((juce::uint32) b[0] << 8 | (juce::uint32) b[1] << 16 | (juce::uint32) b[2] << 24) / 256) / 8388608.0f;
        b += 3;
    }
    return values;
}

static Stroke strokeOf (const Entity& e)        { return { (juce::int64) e.num ("at"), (int) e.num ("channel"), parse (e.str ("samples")) }; }

std::vector<Stroke> strokesOf (const Document& d, const String& file)
{
    std::vector<Stroke> out;
    if (auto* drawn = d.drawnIn (file))
        for (auto& id : drawn->ids)
            out.push_back (strokeOf (*d.find (id)));
    return out;
}

String soundOf (const Document& d, const String& file)
{
    auto* drawn = d.drawnIn (file);
    return drawn != nullptr ? drawn->sound : file;
}

void apply (const std::vector<Stroke>& strokes, int channel, juce::int64 start, float* samples, int count)
{
    for (auto& s : strokes)
        if (s.channel == channel)
            for (auto i = juce::jmax (start, s.at), end = juce::jmin (start + count, s.at + (juce::int64) s.values.size()); i < end; ++i)
                samples[i - start] = s.values[(size_t) (i - s.at)];
}

Changes add (const Document& d, const String& file, const Stroke& s)
{
    if (file.isEmpty() || s.values.empty() || s.values.size() > (size_t) longest || s.at < 0)
        return {};
    Changes out;
    double order = 0;
    if (auto* drawn = d.drawnIn (file))
        for (auto& id : drawn->ids)
        {
            auto& e = *d.find (id);
            order = juce::jmax (order, e.num ("order") + 1);
            // what is covered completely is of no use any more
            if (const auto old = strokeOf (e); old.channel == s.channel && old.at >= s.at && old.at + (juce::int64) old.values.size() <= s.at + (juce::int64) s.values.size())
                out.push_back (Change::del (id));
        }
    out.push_back (Change::add (newId(), "stroke", { { "file", file }, { "at", (double) s.at }, { "channel", s.channel }, { "samples", toText (s.values) }, { "order", order } }));
    return out;
}

Changes restore (const Document& d, const String& file)
{
    Changes out;
    if (auto* drawn = d.drawnIn (file))
        for (auto& id : drawn->ids)
            out.push_back (Change::del (id));
    return out;
}

double waveAt (double turns)        { return std::sin (turns * juce::MathConstants<double>::twoPi); }

double triangleAt (double turns)
{
    const auto t = turns - std::floor (turns);
    return t < 0.25 ? t * 4 : t < 0.75 ? 2 - t * 4 : t * 4 - 4;
}

std::vector<Dot> triangle (double from, double to, double centre, double height, double length)
{
    std::vector<Dot> out;
    if (to <= from || length <= 0)
        return out;
    // only the corners. If there are far too many of them, the rounds get longer
    length = juce::jmax (length, (to - from) / 2500);
    out.push_back ({ from, centre });
    for (int corner = 0;; ++corner)
    {
        const auto beat = from + length * (0.25 + corner * 0.5);
        if (beat >= to - 1.0e-6)
            break;
        out.push_back ({ beat, corner % 2 == 0 ? centre + height : centre - height });
    }
    out.push_back ({ to, centre + height * triangleAt ((to - from) / length) });
    return out;
}

std::vector<Dot> wave (double from, double to, double centre, double height, double length)
{
    std::vector<Dot> out;
    if (to <= from || length <= 0)
        return out;
    // sixteen straight pieces for each round are close enough, and fewer where there are very many rounds
    const auto pieces = (to - from) / length > 200 ? 4.0 : (to - from) / length > 60 ? 8.0 : 16.0;
    const auto at = [&] (double beat) { return Dot { beat, centre + height * waveAt ((beat - from) / length) }; };
    const auto count = (int) std::floor (juce::jmin (5000.0, (to - from) / length * pieces));
    for (int i = 0; i <= count; ++i)
        out.push_back (at (from + i * length / pieces));
    if (to - out.back().beat > 1.0e-6)
        out.push_back (at (to));
    return out;
}
} // namespace nd::draw
