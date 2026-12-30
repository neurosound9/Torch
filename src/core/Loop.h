#pragma once
#include "Tempo.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace nd
{
/** The part of the song that is played again and again. In beats, or in any other unit of time. */
struct Loop
{
    double from = 0, to = 0;
    bool on = false;

    bool hasRange() const                   { return to - from > 0.01; }
    bool isActive() const                   { return on && hasRange(); }
    double length() const                   { return to - from; }
    /** Where playing starts: a place outside the loop becomes its beginning. */
    double contain (double at) const        { return isActive() && (at < from || at >= to) ? from : at; }
    /** Where a time that runs on without the loop is inside it. */
    double wrap (double at) const           { return isActive() && at >= to ? from + std::fmod (at - from, length()) : at; }
    /** From b to a, the short way round. */
    double distance (double a, double b) const
    {
        const auto d = a - b;
        return isActive() && std::abs (d) > length() / 2 && std::abs (d) <= length() ? d - std::copysign (length(), d) : d;
    }
    bool operator== (const Loop& o) const   { return from == o.from && to == o.to && on == o.on; }
    bool operator!= (const Loop& o) const   { return ! (*this == o); }
};

/** The same loop, in seconds. */
inline Loop inSeconds (const TempoMap& t, const Loop& l)        { return { t.secondsAt (l.from), t.secondsAt (l.to), l.on }; }

/** Where playing has come to so many seconds after it was at a beat. */
inline double beatAfter (const TempoMap& t, double beat, double seconds, const Loop& loop)
{
    const auto at = t.secondsAt (beat) + seconds;
    return t.beatAt (loop.isActive() ? inSeconds (t, loop).wrap (at) : at);
}

/** One stretch of a recording that goes into the song. In seconds. */
struct Take
{
    double offset = 0;      ///< where it begins in the recorded file
    double start = 0;       ///< where it goes in the song
    double length = 0;
    bool whole = true;      ///< false: the last time round, which was stopped before the end of the loop
};

/** The same places in the song get what was recorded "by" seconds later in the file, as far as there is something. */
inline std::vector<Take> shifted (std::vector<Take> all, double by, double recorded)
{
    for (auto& t : all)
    {
        t.offset += by;
        if (t.offset < 0)
        {
            t.start -= t.offset;
            t.length += t.offset;
            t.offset = 0;
        }
        t.length = std::min (t.length, recorded - t.offset);
    }
    std::erase_if (all, [] (auto& t) { return t.length < 0.001; });
    return all;
}

/** Cuts a recording that ran without a break into what goes into the song.
    "began": where it began, in a time that runs on without the loop. "wanted": the pieces between punching in and out,
    in the same time. Without any, all of it is wanted. */
inline std::vector<Take> takesOf (double began, double length, const Loop& loop, bool punched, const std::vector<std::pair<double, double>>& wanted)
{
    std::vector<Take> out;
    const auto end = began + length;
    const auto add = [&] (double a, double b)
    {
        a = std::max (a, began);
        b = std::min (b, end);
        while (b - a > 0.001)
        {
            const auto at = loop.wrap (a);
            const auto stop = loop.isActive() ? std::min (b, a + (loop.to - at)) : b;
            const bool whole = punched || out.empty() || ! loop.isActive() || loop.to - at - (stop - a) < 0.02;
            if (stop - a >= 0.05)
                out.push_back ({ a - began, at, stop - a, whole });
            a = std::max (stop, a + 0.001);
        }
    };
    if (punched)
        for (auto& [a, b] : wanted)
            add (a, b);
    else
        add (began, end);
    return out;
}
} // namespace nd
