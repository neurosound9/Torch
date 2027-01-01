#include "Automation.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <cmath>

namespace nd::automation
{
namespace
{
constexpr double instant = 0.005;       // beats; a jump is two points this far apart
constexpr double lowest = -60;
}

// the curve of the engine's own fader
double faderOf (double db)          { return db <= lowest ? 0.0 : std::exp ((db - 6) / 20); }
double decibelsOf (double fader)    { return fader <= faderOf (lowest + 0.001) ? lowest : juce::jlimit (lowest, 6.0, 20 * std::log (fader) + 6); }

std::vector<const Entity*> pointsOf (const Document& d, const Target& t)
{
    auto v = d.childrenOf (t.parent);
    v.erase (std::remove_if (v.begin(), v.end(), [&] (auto* e) { return e->type != "point" || e->str ("key") != t.key; }), v.end());
    std::sort (v.begin(), v.end(), [] (auto* a, auto* b)
    {
        const auto x = a->num ("start"), y = b->num ("start");
        return x < y || (x == y && a->id < b->id);
    });
    return v;
}

Line lineOf (const Document& d, const Target& t)
{
    Line line;
    for (auto* p : pointsOf (d, t))
        line.push_back ({ p->num ("start"), p->num ("value") });
    return line;
}

std::map<Target, Line> allLines (const Document& d)
{
    struct Point { double beat; const String* id; double value; };
    std::map<Target, std::vector<Point>> points;
    for (auto& [id, e] : d.all())
        if (e.type == "point")
            points[{ e.parent(), e.str ("key") }].push_back ({ e.num ("start"), &id, e.num ("value") });

    std::map<Target, Line> out;
    for (auto& [t, list] : points)
    {
        const auto* parent = d.find (t.parent);
        if (parent == nullptr || (parent->type == "track" && t.key != "volume" && t.key != "pan") || (parent->type == "send" && t.key != "level")
            || isMuted (d, t))
            continue;
        std::sort (list.begin(), list.end(), [] (auto& a, auto& b) { return a.beat < b.beat || (a.beat == b.beat && *a.id < *b.id); });
        auto& line = out[t];
        for (auto& p : list)
            line.push_back ({ p.beat, p.value });
    }
    return out;
}

std::vector<Target> targetsOf (const Document& d, const String& trackId)
{
    std::vector<Target> out;
    const auto keysOf = [&] (const String& parent)
    {
        std::set<String> keys;
        for (auto* e : d.childrenOf (parent))
            if (e->type == "point")
                keys.insert (e->str ("key"));
        return keys;
    };
    const auto own = keysOf (trackId);
    for (auto* key : { "volume", "pan" })
        if (own.count (key) != 0)
            out.push_back ({ trackId, key });
    for (auto* i : d.insertsOf (trackId))
        for (auto& key : keysOf (i->id))
            out.push_back ({ i->id, key });
    for (auto* s : d.childrenOfType (trackId, "send"))
        if (keysOf (s->id).count ("level") != 0)
            out.push_back ({ s->id, "level" });
    return out;
}

double valueAt (const Line& line, double beat, double withoutPoints)
{
    if (line.empty())
        return withoutPoints;
    const auto next = std::upper_bound (line.begin(), line.end(), beat, [] (double b, auto& p) { return b < p.beat; });
    if (next == line.begin())   return next->value;
    if (next == line.end())     return line.back().value;
    const auto before = std::prev (next);
    return before->value + (next->value - before->value) * (beat - before->beat) / (next->beat - before->beat);
}

std::optional<double> restingValue (const Document& d, const Target& t)
{
    auto* e = d.find (t.parent);
    if (e == nullptr)
        return {};
    if (e->type == "send")
        return faderOf (e->num ("level"));
    if (e->type == "track")
        return t.key == "volume" ? faderOf (e->num ("volume")) : (e->num ("pan") + 1) / 2;
    for (auto* p : d.childrenOfType (t.parent, "param"))
        if (p->str ("key") == t.key)
            return p->num ("value");
    if (e->type == "insert" && e->str ("effect") == "sampler" && e->props.count (t.key) != 0)
        return e->num (t.key.toRawUTF8());
    return {};
}

// as long as those of a "param" at most, whatever the control is called
String laneId (const Target& t)     { return juce::SHA256 ((t.parent + "/" + t.key).toUTF8()).toHexString().substring (0, 32); }

bool isMuted (const Document& d, const Target& t)
{
    const auto* lane = d.find (laneId (t));
    return lane != nullptr && lane->flag ("mute");
}

Changes setMuted (const Document& d, const Target& t, bool on)
{
    if (d.find (laneId (t)) != nullptr)
        return { Change::set (laneId (t), { { "mute", on } }) };
    return { Change::add (laneId (t), "lane", { { "parent", t.parent }, { "key", t.key }, { "mute", on } }) };
}

Stretch copy (const Document& d, const Target& t, double from, double to)
{
    const auto line = lineOf (d, t);
    if (line.empty() || to <= from)
        return {};
    Stretch out;
    out.length = to - from;
    out.line.push_back ({ 0, valueAt (line, from, 0) });
    for (auto& p : line)
        if (p.beat > from && p.beat < to)
            out.line.push_back ({ p.beat - from, p.value });
    out.line.push_back ({ out.length, valueAt (line, to, 0) });
    return out;
}

Changes remove (const Document& d, const Target& t, double from, double to)
{
    const auto line = lineOf (d, t);
    Changes c;
    bool before = false, after = false;
    for (auto* p : pointsOf (d, t))
    {
        const auto beat = p->num ("start");
        before = before || beat < from;
        after = after || beat > to;
        if (beat >= from && beat <= to)
            c.push_back (Change::del (p->id));
    }
    if (c.empty())
        return c;
    if (before)
        c.push_back (addPoint (t, from, valueAt (line, from, 0), newId()).front());
    if (after)
        c.push_back (addPoint (t, to, valueAt (line, to, 0), newId()).front());
    return c;
}

Changes paste (const Document& d, const Target& t, const Stretch& s, double beat, double resting)
{
    auto line = s.line;
    for (auto& p : line)
        p.beat += beat;
    return write (d, t, line, resting, 0);
}

Changes addPoint (const Target& t, double beat, double value, const String& id)
{
    return { Change::add (id, "point", { { "parent", t.parent }, { "key", t.key }, { "start", beat }, { "value", value } }) };
}

Changes clear (const Document& d, const Target& t)
{
    Changes c;
    for (auto* p : pointsOf (d, t))
        c.push_back (Change::del (p->id));
    return c;
}

Line simplified (const Line& line, double tolerance)
{
    if (line.size() < 3)
        return line;

    std::vector<bool> keep (line.size(), false);
    keep.front() = keep.back() = true;
    std::vector<std::pair<size_t, size_t>> parts { { 0, line.size() - 1 } };
    while (! parts.empty())
    {
        const auto [a, b] = parts.back();
        parts.pop_back();
        size_t worst = a;
        double most = tolerance;
        for (auto i = a + 1; i < b; ++i)
        {
            const auto span = line[b].beat - line[a].beat;
            const auto onLine = span > 0 ? line[a].value + (line[b].value - line[a].value) * (line[i].beat - line[a].beat) / span : line[a].value;
            if (const auto off = std::abs (line[i].value - onLine); off > most)
            {
                most = off;
                worst = i;
            }
        }
        if (worst != a)
        {
            keep[worst] = true;
            parts.push_back ({ a, worst });
            parts.push_back ({ worst, b });
        }
    }
    Line out;
    for (size_t i = 0; i < line.size(); ++i)
        if (keep[i])
            out.push_back (line[i]);
    return out;
}

Changes write (const Document& d, const Target& t, Line movement, double resting, double tolerance)
{
    if (movement.empty())
        return {};
    const auto before = lineOf (d, t);
    const auto from = movement.front().beat, to = movement.back().beat;

    Changes c;
    for (auto* p : pointsOf (d, t))
        if (p->num ("start") >= from - instant && p->num ("start") <= to + instant)
            c.push_back (Change::del (p->id));

    auto line = simplified (movement, tolerance);
    if (from > instant)
        line.insert (line.begin(), { from - instant, valueAt (before, from, resting) });
    line.push_back ({ to + instant, valueAt (before, to, resting) });

    for (auto& p : line)
        for (auto& change : addPoint (t, juce::jmax (0.0, p.beat), juce::jlimit (0.0, 1.0, p.value), newId()))
            c.push_back (change);
    return c;
}

Changes shift (const Document& d, const Target& t, double by)
{
    Changes c;
    for (auto* p : pointsOf (d, t))
        c.push_back (Change::set (p->id, { { "value", juce::jlimit (0.0, 1.0, p->num ("value") + by) } }));
    return c;
}
} // namespace nd::automation
