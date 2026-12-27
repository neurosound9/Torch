#include "Tempo.h"
#include <algorithm>
#include <cmath>

namespace nd
{
/** Seconds that so many beats last from here. */
double TempoMap::Knot::after (double beats) const
{
    return std::abs (slope) < 1.0e-9 || beats <= 0 ? beats * 60.0 / bpm : 60.0 / slope * std::log1p (slope * beats / bpm);
}

void TempoMap::set (double bpm, const std::vector<Point>& points)
{
    knots.clear();
    knots.push_back ({ 0, 0, points.empty() ? bpm : points.front().bpm, 0 });
    for (size_t i = 0; i < points.size(); ++i)
    {
        auto& p = points[i];
        const auto at = std::max (0.0, p.beat);
        double slope = 0;
        if (i + 1 < points.size() && ! p.hold && points[i + 1].beat > at)
            slope = (points[i + 1].bpm - p.bpm) / (points[i + 1].beat - at);

        auto& last = knots.back();
        const Knot k { at, last.seconds + last.after (at - last.beat), p.bpm, slope };
        if (at <= last.beat)                                                last = k;
        else if (last.bpm != p.bpm || last.slope != 0 || slope != 0)        knots.push_back (k);
    }

    all.clear();
    for (size_t i = 0; i < knots.size(); ++i)
    {
        auto& k = knots[i];
        const auto length = i + 1 < knots.size() ? knots[i + 1].beat - k.beat : 0.0;
        // each step stays within half a millisecond of the glide
        const auto change = std::abs (std::log ((k.bpm + k.slope * length) / k.bpm));
        const auto count = k.slope == 0 ? 1 : (int) std::clamp (std::ceil (std::max (change / 0.004, length / 2)), 1.0, std::max (1.0, std::min (length * 8, 2000.0)));
        for (int n = 0; n < count; ++n)
        {
            const auto a = length * n / count, b = length * (n + 1) / count;
            all.push_back ({ k.beat + a, k.seconds + k.after (a), k.slope == 0 ? k.bpm : (b - a) * 60 / (k.after (b) - k.after (a)) });
        }
    }
}

double TempoMap::secondsAt (double beat) const
{
    auto k = std::upper_bound (knots.begin(), knots.end(), beat, [] (double b, auto& x) { return b < x.beat; });
    if (k != knots.begin())
        --k;
    return k->seconds + k->after (beat - k->beat);
}

double TempoMap::beatAt (double seconds) const
{
    auto k = std::upper_bound (knots.begin(), knots.end(), seconds, [] (double s, auto& x) { return s < x.seconds; });
    if (k != knots.begin())
        --k;
    const auto t = seconds - k->seconds;
    return k->beat + (std::abs (k->slope) < 1.0e-9 || t <= 0 ? t * k->bpm / 60.0 : k->bpm / k->slope * std::expm1 (k->slope * t / 60.0));
}

double TempoMap::bpmAt (double beat) const
{
    auto k = std::upper_bound (knots.begin(), knots.end(), beat, [] (double b, auto& x) { return b < x.beat; });
    if (k != knots.begin())
        --k;
    return k->bpm + k->slope * std::max (0.0, beat - k->beat);
}

bool TempoMap::isSteady (double from, double to) const
{
    if (isConstant())
        return true;
    auto k = std::upper_bound (knots.begin(), knots.end(), from + 1.0e-6, [] (double b, auto& x) { return b < x.beat; });
    if (k != knots.begin() && (k - 1)->slope != 0)
        return false;
    return k == knots.end() || k->beat >= to - 1.0e-6;
}
} // namespace nd
