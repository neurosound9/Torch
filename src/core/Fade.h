#pragma once
#include "Edits.h"

/** The shape of fades. A crossfade is a fade out and a fade in over the same time.

    "t" goes from 0, where a clip is silent, to 1. The centre is the place where both sides are equally loud;
    it can lie anywhere inside the fade. For both sides of a crossfade the same place is meant, so what one
    loses the other one gains.
*/
namespace nd::fades
{
enum Curve { linear, equalPower, slow, soft };

inline double gainAt (double t, int curve, double centre)
{
    t = juce::jlimit (0.0, 1.0, t);
    if (centre != 0.5)
        t = t * (1 - centre) / (t * (1 - centre) + (1 - t) * centre);
    switch (curve)
    {
        case equalPower:    return std::sin (t * juce::MathConstants<double>::halfPi);
        case slow:          return 1 - std::cos (t * juce::MathConstants<double>::halfPi);
        case soft:          return t * t * (3 - 2 * t);
        default:            return t;
    }
}

/** The fades that lie at one place of a playlist. One of the two clips may be missing. */
struct Spot
{
    String out, in;             ///< the clip that ends, and the one that begins
    edits::Span span;           ///< in seconds
    double centre = 0;          ///< in seconds
    int curve = linear;
    bool exists() const         { return out.isNotEmpty() || in.isNotEmpty(); }
    bool isCross() const        { return out.isNotEmpty() && in.isNotEmpty(); }
};
Spot at (const Document&, const String& playlist, double seconds);

Changes setCurve (const Spot&, int curve);
Changes moveCentre (const Document&, const Spot&, double seconds);
} // namespace nd::fades
