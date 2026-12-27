#include "Fade.h"
#include "Warp.h"

namespace nd::fades
{
static edits::Span spanOf (const Document& d, const Entity& c, bool out)
{
    const auto from = c.num ("offset"), to = from + c.num ("length");
    const auto all = edits::spanOf (d, c);
    return out ? edits::Span { warp::secondsAt (d, c, to - c.num ("fadeOut")), all.end } : edits::Span { all.start, warp::secondsAt (d, c, from + c.num ("fadeIn")) };
}

Spot at (const Document& d, const String& playlist, double seconds)
{
    Spot s;
    for (auto* c : d.childrenOf (playlist))
        for (const bool out : { true, false })
        {
            if (c->type != "audio" || c->num (out ? "fadeOut" : "fadeIn") <= 0)
                continue;
            const auto span = spanOf (d, *c, out);
            if (seconds < span.start || seconds > span.end)
                continue;
            auto& mine = out ? s.out : s.in;
            if (mine.isNotEmpty() || (out ? s.in : s.out) == c->id)
                continue;
            s.span = s.exists() ? edits::Span { juce::jmin (s.span.start, span.start), juce::jmax (s.span.end, span.end) } : span;
            mine = c->id;
            s.curve = juce::roundToInt (c->num (out ? "curveOut" : "curveIn"));
            s.centre = out ? span.end - span.length() * c->num ("centreOut") : span.start + span.length() * c->num ("centreIn");
        }
    return s;
}

Changes setCurve (const Spot& s, int curve)
{
    Changes c;
    if (s.out.isNotEmpty())     c.push_back (Change::set (s.out, { { "curveOut", curve } }));
    if (s.in.isNotEmpty())      c.push_back (Change::set (s.in, { { "curveIn", curve } }));
    return c;
}

Changes moveCentre (const Document& d, const Spot& s, double seconds)
{
    Changes c;
    for (const bool out : { true, false })
        if (auto* clip = d.find (out ? s.out : s.in))
            if (const auto span = spanOf (d, *clip, out); span.length() > 0)
            {
                const auto part = juce::jlimit (0.05, 0.95, (seconds - span.start) / span.length());
                c.push_back (Change::set (clip->id, { { out ? "centreOut" : "centreIn", out ? 1 - part : part } }));
            }
    return c;
}
} // namespace nd::fades
