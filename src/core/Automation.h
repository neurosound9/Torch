#pragma once
#include "Document.h"
#include <optional>

/** Automation: values that follow a line of points along the song.

    A point belongs to a track (keys "volume" and "pan") or to a plugin on it (the key of a knob).
    Its value goes from 0 to 1. For the volume that is the way of the fader, so that a straight
    line sounds like a steadily moved fader.
*/
namespace nd::automation
{
struct Target
{
    String parent, key;
    bool operator< (const Target& o) const      { return parent < o.parent || (parent == o.parent && key < o.key); }
    bool operator== (const Target& o) const     { return parent == o.parent && key == o.key; }
};

struct Point
{
    double beat = 0, value = 0;
    bool operator== (const Point& o) const      { return beat == o.beat && value == o.value; }
};
using Line = std::vector<Point>;

double faderOf (double decibels);           ///< -60 dB and below is 0
double decibelsOf (double fader);

/** The points of a target in order of time. */
std::vector<const Entity*> pointsOf (const Document&, const Target&);
Line lineOf (const Document&, const Target&);
/** Everything on a track that has points: volume, pan, then its plugins. */
std::vector<Target> targetsOf (const Document&, const String& trackId);
/** Everything that moves, in one go: a mix can have tens of thousands of points. Without muted lines. */
std::map<Target, Line> allLines (const Document&);

/** The value between two points lies on a straight line; before the first and after the last it stays. */
double valueAt (const Line&, double beat, double withoutPoints);

/** What the control stands at without any points. Nothing for a knob that nobody has touched. */
std::optional<double> restingValue (const Document&, const Target&);

/** A muted line stays as it is, and the control does not follow it. */
bool isMuted (const Document&, const Target&);
Changes setMuted (const Document&, const Target&, bool);
String laneId (const Target&);

/** A stretch of a line, counted from where it was cut out. */
struct Stretch
{
    Line line;
    double length = 0;          ///< beats
    bool isEmpty() const        { return line.empty(); }
};
Stretch copy (const Document&, const Target&, double from, double to);
/** Takes the points between two places out. Before and after, the line stays as it was. */
Changes remove (const Document&, const Target&, double from, double to);
/** Puts a stretch in place of what is there. */
Changes paste (const Document&, const Target&, const Stretch&, double beat, double resting);

Changes addPoint (const Target&, double beat, double value, const String& id);
Changes clear (const Document&, const Target&);
/** Replaces the part that was played with the movement; before and after, the line stays as it was.
    @param resting  the value where there are no points yet */
Changes write (const Document&, const Target&, Line movement, double resting, double tolerance = 0.01);
/** Raises or lowers the whole line. */
Changes shift (const Document&, const Target&, double by);

/** Leaves out points that lie on the way anyway. */
Line simplified (const Line&, double tolerance);
} // namespace nd::automation
