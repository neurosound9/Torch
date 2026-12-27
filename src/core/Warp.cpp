#include "Warp.h"
#include "Draw.h"
#include "Edits.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <cmath>

namespace nd::warp
{
namespace
{
constexpr size_t mostPins = 4000;
juce::int64 micro (double s)        { return (juce::int64) std::llround (s * 1.0e6); }

const Entity* audioClip (const Document& d, const String& id)
{
    auto* c = d.find (id);
    return c != nullptr && c->type == "audio" ? c : nullptr;
}

/** With pins at the edges that can be seen, so that a change inside does not move anything outside. */
Pins withEdges (const Entity& c)
{
    auto pins = pinsOf (c);
    if (pins.empty())
        for (const auto t : { c.num ("offset"), c.num ("offset") + c.num ("length") })
            pins.push_back ({ t, t });
    return pins;
}

Changes finished (const Document& d, const String& id, Props p)
{
    return edits::withCrossfades (d, { Change::set (id, std::move (p)) }, id);
}
}

Pins parse (const String& text)
{
    Pins out;
    for (auto& part : juce::StringArray::fromTokens (text, ";", {}))
    {
        const auto colon = part.indexOfChar (':');
        if (colon <= 0 || out.size() >= mostPins)
            continue;
        const Pin p { (double) part.substring (0, colon).getLargeIntValue() / 1.0e6, (double) part.substring (colon + 1).getLargeIntValue() / 1.0e6 };
        if (std::abs (p.time) < 100000 && std::abs (p.source) < 100000
            && (out.empty() || (p.time > out.back().time + 0.0005 && p.source > out.back().source + 0.0005)))
            out.push_back (p);
    }
    return out;
}

String toText (const Pins& pins)
{
    juce::StringArray parts;
    for (auto& p : pins)
        parts.add (String (micro (p.time)) + ":" + String (micro (p.source)));
    return parts.joinIntoString (";");
}

bool isOn (const Entity& c)                 { return c.type == "audio" && c.flag ("warp") && c.num ("tempo") >= 1; }
Pins pinsOf (const Entity& c)               { return isOn (c) ? parse (c.str ("pins")) : Pins(); }

/** From x to y along the pins, given which side is which. */
static double along (const Pins& pins, double at, double Pin::* x, double Pin::* y)
{
    if (pins.empty())
        return at;
    if (at <= pins.front().*x)      return pins.front().*y + (at - pins.front().*x);
    if (at >= pins.back().*x)       return pins.back().*y + (at - pins.back().*x);
    const auto b = std::upper_bound (pins.begin(), pins.end(), at, [x] (double v, const Pin& p) { return v < p.*x; }), a = b - 1;
    return *a.*y + (at - *a.*x) * (*b.*y - *a.*y) / (*b.*x - *a.*x);
}

double sourceAt (const Pins& p, double time)        { return along (p, time, &Pin::time, &Pin::source); }
double timeAt (const Pins& p, double source)        { return along (p, source, &Pin::source, &Pin::time); }

/** The tempo that a warped clip was made for, as far as it can be stretched. */
static double ownTempo (const Document& d, const Entity& c)
{
    const auto bpm = d.tempo().bpmAt (0);
    return d.tempo().isConstant() ? juce::jlimit (bpm * 0.05, bpm * 20, c.num ("tempo")) : juce::jmax (20.0, c.num ("tempo"));
}

double endOf (const Entity& c)                      { return timeAt (pinsOf (c), c.num ("source")); }

double timeOfBeat (const Document& d, const Entity& c, double beat)
{
    return isOn (c) ? c.num ("offset") + (beat - c.num ("start")) * 60 / ownTempo (d, c)
                    : timeAtSeconds (d, c, d.tempo().secondsAt (beat));
}

double beatOf (const Document& d, const Entity& c, double time)
{
    return isOn (c) ? c.num ("start") + (time - c.num ("offset")) * ownTempo (d, c) / 60
                    : d.tempo().beatAt (secondsAt (d, c, time));
}

double secondsAt (const Document& d, const Entity& c, double time)
{
    return isOn (c) ? d.tempo().secondsAt (beatOf (d, c, time))
                    : d.tempo().secondsAt (c.num ("start")) + time - c.num ("offset");
}

double timeAtSeconds (const Document& d, const Entity& c, double seconds)
{
    return isOn (c) ? timeOfBeat (d, c, d.tempo().beatAt (seconds))
                    : c.num ("offset") + seconds - d.tempo().secondsAt (c.num ("start"));
}

//==============================================================================
String Recipe::name() const
{
    const auto text = file + "|" + String (mode) + "|" + String (micro (pitch)) + "|" + String (micro (scale)) + "|" + String (micro (from)) + "|" + String (micro (to)) + "|" + toText (pins);
    return "warp-" + juce::SHA256 (text.toUTF8()).toHexString().substring (0, 40) + ".wav";
}

/** The part of the clip's sound that is made, in clip seconds. */
static juce::Range<double> madePart (const Entity& c)
{
    juce::Range<double> r (0, juce::jmax (endOf (c), c.num ("offset") + c.num ("length")));

    // Usually the whole file, so that cutting and trimming need no new sound. Only a part of very long ones.
    if (constexpr double part = 300; r.getEnd() > 2 * part)
        r = { juce::jmax (0.0, std::floor ((c.num ("offset") - 5) / part) * part),
              juce::jmin (r.getEnd(), std::ceil ((c.num ("offset") + c.num ("length") + 5) / part) * part) };
    return r;
}

namespace
{
/** How a warped clip lies on the tempo of the song. */
struct Lie
{
    Lie (const Document& d, const Entity& c) : map (d.tempo()), tempo (ownTempo (d, c)), part (madePart (c))
    {
        // rounded, so that both halves of a clip that was cut still share one sound
        zero = std::round ((c.num ("start") - c.num ("offset") * tempo / 60) * 1.0e4) / 1.0e4;
        steady = map.isSteady (beat (part.getStart()), beat (part.getEnd()));
        scale = tempo / map.bpmAt (beat (part.getStart()));
    }
    double beat (double time) const         { return zero + time * tempo / 60; }
    /** Real seconds after the first moment of the file. */
    double real (double time) const         { return steady ? time * scale : map.secondsAt (beat (time)) - map.secondsAt (zero); }

    const TempoMap& map;
    double tempo, zero = 0, scale = 1;
    juce::Range<double> part;
    bool steady = true;
};
}

bool needsRecipe (const Document& d, const Entity& c)
{
    if (! isOn (c) || c.str ("file").isEmpty())
        return false;
    const Lie lie (d, c);
    if (! lie.steady || std::abs (lie.scale - 1) > 1.0e-6 || (c.num ("pitch") != 0 && (int) c.num ("stretch") != repitch))
        return true;
    const auto pins = pinsOf (c);
    return std::any_of (pins.begin(), pins.end(), [] (auto& p) { return micro (p.time) != micro (p.source); });
}

Recipe recipeOf (const Document& d, const Entity& c)
{
    const Lie lie (d, c);
    Recipe r;
    r.file = draw::soundOf (d, c.str ("file"));
    r.mode = (int) c.num ("stretch");
    r.pitch = r.mode == repitch ? 0.0 : c.num ("pitch");
    r.pins = pinsOf (c);
    r.from = lie.part.getStart();
    r.to = lie.part.getEnd();
    if (lie.steady)
    {
        r.scale = lie.scale;
        return r;
    }

    // Along a tempo curve every part is stretched differently. So the curve becomes pins, in real seconds.
    std::vector<double> times { r.from, r.to };
    for (auto& p : r.pins)
        times.push_back (p.time);
    for (auto& s : lie.map.steps())
        times.push_back ((s.beat - lie.zero) * 60 / lie.tempo);
    std::sort (times.begin(), times.end());
    Pins pins;
    for (auto t : times)
    {
        if (t < r.from || t > r.to)
            continue;
        const Pin p { lie.real (t), sourceAt (r.pins, t) };
        if (pins.empty() || (p.time - pins.back().time > 0.001 && p.source - pins.back().source > 0.001))
            pins.push_back (p);
    }
    r.pins = std::move (pins);
    r.from = lie.real (r.from);
    r.to = lie.real (r.to);
    return r;
}

Sound soundOf (const Document& d, const Entity& c)
{
    if (! needsRecipe (d, c))
        return { draw::soundOf (d, c.str ("file")), c.num ("offset") };
    const Lie lie (d, c);
    return { recipeOf (d, c).name(), juce::jmax (0.0, lie.real (c.num ("offset")) - lie.real (lie.part.getStart())) };
}

//==============================================================================
Changes setOn (const Document& d, const String& id, bool on)
{
    auto* c = audioClip (d, id);
    if (c == nullptr || c->flag ("warp") == on)
        return {};
    Props p { { "warp", on } };
    if (on && c->num ("tempo") < 1)
        p["tempo"] = d.tempo().bpmAt (c->num ("start"));       // nothing changes until the tempo does
    if (! on)
    {
        // pins no longer count, but the same place of the file stays at the start
        const auto pins = pinsOf (*c);
        const auto from = juce::jlimit (0.0, juce::jmax (0.0, c->num ("source") - edits::shortest), sourceAt (pins, c->num ("offset")));
        const auto to = juce::jmin (c->num ("source"), sourceAt (pins, c->num ("offset") + c->num ("length")));
        p["offset"] = from;
        p["length"] = juce::jmax (edits::shortest, to - from);
        p["pins"] = String();
    }
    return finished (d, id, p);
}

Changes setTempo (const Document& d, const String& id, double bpm)
{
    if (audioClip (d, id) == nullptr || ! std::isfinite (bpm))
        return {};
    return finished (d, id, { { "warp", true }, { "tempo", juce::jlimit (20.0, 400.0, bpm) } });
}

static Changes setProperty (const Document& d, const String& id, const char* key, double value)
{
    auto* c = audioClip (d, id);
    if (c == nullptr)
        return {};
    Props p { { key, value }, { "warp", true } };
    if (c->num ("tempo") < 1)
        p["tempo"] = d.tempo().bpmAt (c->num ("start"));
    return { Change::set (id, p) };
}

Changes setMode (const Document& d, const String& id, int mode)             { return setProperty (d, id, "stretch", mode); }
Changes setPitch (const Document& d, const String& id, double semitones)    { return setProperty (d, id, "pitch", semitones); }

Changes addPin (const Document& d, const String& id, double beat)
{
    auto* c = audioClip (d, id);
    if (c == nullptr || ! isOn (*c))
        return {};
    auto pins = withEdges (*c);
    const auto time = timeOfBeat (d, *c, beat);
    const Pin p { time, sourceAt (pins, time) };
    for (auto& o : pins)
        if (std::abs (o.time - p.time) < closest || std::abs (o.source - p.source) < closest)
            return {};
    pins.insert (std::upper_bound (pins.begin(), pins.end(), p, [] (auto& a, auto& b) { return a.time < b.time; }), p);
    return { Change::set (id, { { "pins", toText (pins) } }) };
}

Changes movePin (const Document& d, const String& id, int pin, double beat)
{
    auto* c = audioClip (d, id);
    if (c == nullptr)
        return {};
    auto pins = pinsOf (*c);
    if (! juce::isPositiveAndBelow (pin, (int) pins.size()))
        return {};
    auto& p = pins[(size_t) pin];
    auto time = timeOfBeat (d, *c, beat);
    // not past its neighbours, and never so close that a piece is squeezed to nothing
    if (pin > 0)
        time = juce::jmax (time, pins[(size_t) pin - 1].time + juce::jmax (closest, (p.source - pins[(size_t) pin - 1].source) / 10));
    if (pin + 1 < (int) pins.size())
        time = juce::jmin (time, pins[(size_t) pin + 1].time - juce::jmax (closest, (pins[(size_t) pin + 1].source - p.source) / 10));
    p.time = time;
    return { Change::set (id, { { "pins", toText (pins) } }) };
}

Changes deletePin (const Document& d, const String& id, int pin)
{
    auto* c = audioClip (d, id);
    if (c == nullptr)
        return {};
    auto pins = pinsOf (*c);
    if (! juce::isPositiveAndBelow (pin, (int) pins.size()))
        return {};
    pins.erase (pins.begin() + pin);
    if (std::all_of (pins.begin(), pins.end(), [] (auto& p) { return micro (p.time) == micro (p.source); }))
        pins.clear();
    return { Change::set (id, { { "pins", toText (pins) } }) };
}

Changes quantise (const Document& d, const String& id, const std::vector<double>& hits, double step)
{
    auto* c = audioClip (d, id);
    if (c == nullptr || ! isOn (*c) || step <= 0)
        return {};

    const auto old = pinsOf (*c);
    const auto from = c->num ("offset"), to = from + c->num ("length");
    std::map<juce::int64, std::pair<double, Pin>> best;        // one hit for each line of the grid, the nearest
    for (auto s : hits)
    {
        const auto time = timeAt (old, s);
        if (time < from || time > to)
            continue;
        const auto beat = beatOf (d, *c, time);
        const auto line = (juce::int64) std::llround (beat / step);
        const auto away = std::abs (beat - (double) line * step);
        if (auto b = best.find (line); b == best.end() || away < b->second.first)
            best[line] = { away, { timeOfBeat (d, *c, (double) line * step), s } };
    }

    // the edges stay where they are, unless a hit is right beside them
    const Pin first { from, sourceAt (old, from) }, last { to, sourceAt (old, to) };
    Pins pins { first };
    for (auto& [line, hit] : best)
    {
        auto& p = hit.second;
        const auto fits = [&p = p] (const Pin& a, bool after) { return (after ? p.time - a.time : a.time - p.time) >= closest && (after ? p.source - a.source : a.source - p.source) >= closest; };
        if (pins.size() == 1 && ! fits (pins.back(), true) && std::abs (p.time - from) < closest)
            pins.back() = p;            // the first hit is the start
        else if (fits (pins.back(), true) && fits (last, false))
            pins.push_back (p);
    }
    if (last.time - pins.back().time >= closest && last.source - pins.back().source >= closest)
        pins.push_back (last);
    if (pins.size() < 2)
        return {};
    return { Change::set (id, { { "pins", toText (pins) } }) };
}
} // namespace nd::warp
