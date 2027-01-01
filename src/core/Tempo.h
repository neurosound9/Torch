#pragma once
#include <vector>

namespace nd
{
/** How fast the song goes at every place, and what that makes of beats and seconds.

    Without any points the tempo is the same everywhere. Between two points it glides evenly from beat to beat,
    unless the first one holds its value up to the next. Two points on one beat are a jump. Before the first
    and after the last point the tempo stays as it is there.
*/
class TempoMap
{
public:
    struct Point
    {
        double beat = 0, bpm = 120;
        bool hold = false;
        bool operator== (const Point&) const = default;
    };

    TempoMap() : TempoMap (120.0) {}
    explicit TempoMap (double bpm)              { set (bpm, {}); }
    /** "bpm" counts when there are no points. They have to be in order. */
    void set (double bpm, const std::vector<Point>&);

    double secondsAt (double beat) const;
    double beatAt (double seconds) const;
    double bpmAt (double beat) const;
    bool isConstant() const                     { return knots.size() == 1; }
    /** Whether nothing changes between these beats. */
    bool isSteady (double from, double to) const;
    /** The beats between which one may take the tempo as constant: near enough that nobody hears it. Begins with 0.
        Only the changes, so a constant tempo gives a single step. */
    struct Step { double beat, seconds, bpm; };
    const std::vector<Step>& steps() const      { return all; }

    /** All the corners, the jumps at the markers too. "hold": it stays level until the next one. */
    std::vector<Point> corners() const
    {
        std::vector<Point> out;
        for (auto& k : knots)
            out.push_back ({ k.beat, k.bpm, k.slope == 0 });
        return out;
    }

    bool operator== (const TempoMap& o) const   { return knots == o.knots; }

private:
    struct Knot
    {
        double beat, seconds, bpm, slope;       ///< slope: bpm for each beat, up to the next knot
        bool operator== (const Knot&) const = default;
        double after (double beats) const;
    };
    std::vector<Knot> knots;                    ///< never empty
    std::vector<Step> all;
};
} // namespace nd
