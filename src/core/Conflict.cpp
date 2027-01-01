#include "Conflict.h"
#include <algorithm>

namespace nd
{
namespace
{
constexpr size_t remembered = 3000;

/** Where and how long something is counts as one value: moving a clip collides with trimming it. */
String groupOf (const String& property)
{
    for (auto* p : { "start", "length", "offset", "parent", "pitch" })
        if (property == p)
            return "place";
    return property;
}

bool overlap (const std::set<String>& a, const std::set<String>& b)
{
    auto& fewer = a.size() < b.size() ? a : b;
    auto& more = a.size() < b.size() ? b : a;
    return std::any_of (fewer.begin(), fewer.end(), [&] (auto& x) { return more.count (x) != 0; });
}

var toList (const std::set<String>& s)
{
    juce::Array<var> a;
    for (auto& x : s)
        a.add (x);
    return a;
}

std::set<String> toSet (const var& v)
{
    std::set<String> s;
    if (auto* a = v.getArray())
        for (auto& x : *a)
            s.insert (x.toString());
    return s;
}
}

Footprint Footprint::of (const Document& before, const Transaction& t)
{
    Footprint f;
    for (auto& c : t.changes)
    {
        // the line of one control is one thing, however many points of it are touched
        if (auto* e = before.find (c.id); e != nullptr && e->type == "point")
            f.values.insert (e->parent() + "/line/" + e->str ("key"));
        else if (c.kind == Change::Kind::add && c.type == "point")
            if (auto p = c.props.find ("parent"), k = c.props.find ("key"); p != c.props.end() && k != c.props.end())
                f.values.insert (p->second.toString() + "/line/" + k->second.toString());

        // and so is the tempo curve, together with the tempo that counts without one
        if (auto* e = before.find (c.id); (e != nullptr && e->type == "tempo") || (c.kind == Change::Kind::add && c.type == "tempo")
            || (e != nullptr && e->type == "marker" && (c.props.count ("bpm") != 0 || (e->num ("bpm") > 0 && (c.kind == Change::Kind::del || c.props.count ("start") != 0))))
            || (c.kind == Change::Kind::add && c.type == "marker" && c.props.count ("bpm") != 0 && (double) c.props.at ("bpm") > 0))
            f.values.insert (String (Document::projectId) + "/bpm");

        // drawn samples collide where two people draw in the same part of a file
        if (auto* e = before.find (c.id); (e != nullptr && e->type == "stroke") || (c.kind == Change::Kind::add && c.type == "stroke"))
        {
            auto props = e != nullptr ? e->props : c.props;
            const auto place = props["file"].toString() + "/" + props["channel"].toString() + "/";
            const auto from = (juce::int64) (double) props["at"], to = from + juce::jmin (100000, props["samples"].toString().length()) / 4;
            for (auto part = from / 1000; part <= to / 1000; ++part)
                f.values.insert (place + String (part));
        }

        if (c.kind == Change::Kind::del)
        {
            std::vector<String> queue { c.id };
            while (! queue.empty())
            {
                const auto id = queue.back();
                queue.pop_back();
                f.removed.insert (id);
                for (auto* child : before.childrenOf (id))
                    queue.push_back (child->id);
            }
            continue;
        }

        if (c.kind == Change::Kind::set)
        {
            f.used.insert (c.id);
            for (auto& [k, v] : c.props)
                f.values.insert (c.id + "/" + groupOf (k));
        }

        if (c.kind == Change::Kind::add && c.type == "param")
            f.values.insert (c.id + "/value");

        if (auto p = c.props.find ("parent"); p != c.props.end())
            f.used.insert (p->second.toString());
    }
    return f;
}

bool Footprint::collidesWith (const Footprint& o) const
{
    return overlap (values, o.values) || overlap (removed, o.used) || overlap (used, o.removed);
}

var Footprint::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("values", toList (values));
    o->setProperty ("removed", toList (removed));
    o->setProperty ("used", toList (used));
    return o;
}

Footprint Footprint::fromVar (const var& v)
{
    return { toSet (v["values"]), toSet (v["removed"]), toSet (v["used"]) };
}

//==============================================================================
HostRule::Verdict HostRule::judge (const Document& now, const Transaction& t, bool fromHost) const
{
    Verdict v;
    const auto mine = Footprint::of (now, t);

    if (! fromHost)
    {
        for (auto e = host.rbegin(); e != host.rend() && e->seq > t.base; ++e)
            if (mine.collidesWith (e->footprint))
            {
                v.accepted = false;
                return v;
            }
        return v;
    }

    // newest first, so that a chain of edits to one thing unwinds to where the host saw it
    auto scratch = now;
    for (auto e = guests.rbegin(); e != guests.rend() && e->seq > t.base; ++e)
    {
        if (! mine.collidesWith (e->footprint))
            continue;

        const auto back = e->undo.takeBack (scratch, e->author);
        scratch.apply ({ "back", e->author, back });
        v.takeBackFirst.insert (v.takeBackFirst.end(), back.begin(), back.end());
        v.overruled.insert (e->uid);
    }
    return v;
}

void HostRule::remember (const Document& before, const Transaction& t, bool fromHost)
{
    auto& list = fromHost ? host : guests;
    list.push_back ({ t.seq, t.uid, t.author, Footprint::of (before, t), fromHost ? UndoStep() : UndoStep::of (before, t) });
    if (list.size() > remembered)
        list.pop_front();
}

void HostRule::forget (const std::set<String>& uids)
{
    guests.erase (std::remove_if (guests.begin(), guests.end(), [&] (auto& e) { return uids.count (e.uid) != 0; }), guests.end());
}

var HostRule::toVar() const
{
    juce::Array<var> a;
    for (auto& e : host)
    {
        auto v = e.footprint.toVar();
        v.getDynamicObject()->setProperty ("seq", e.seq);
        a.add (v);
    }
    return a;
}

void HostRule::fromVar (const var& v)
{
    host.clear();
    if (auto* a = v.getArray())
        for (auto& x : *a)
            host.push_back ({ (juce::int64) x["seq"], {}, {}, Footprint::fromVar (x), {} });
}
} // namespace nd
