#include "Routing.h"
#include "Edits.h"
#include "Pads.h"
#include "Automation.h"
#include "Warp.h"
#include <algorithm>
#include <functional>
#include <juce_cryptography/juce_cryptography.h>

namespace nd::routing
{
bool isInactive (const Document& d, const String& trackId)
{
    int most = 100;
    for (auto id = trackId; id.isNotEmpty() && --most > 0; id = folderOf (d, id))
    {
        auto* t = d.find (id);
        if (t == nullptr)
            return false;
        if (t->flag ("inactive"))
            return true;
    }
    return false;
}

bool playsNotes (const Entity& t)     { return t.type == "track" && t.str ("kind") == "midi"; }
bool isRack (const Entity& t)         { return playsNotes (t) && t.flag ("rack"); }
bool holds (const Entity& t)          { return t.type == "track" && (t.str ("kind") == "folder" || isRack (t)); }
bool isRemote (const Entity& t)       { return t.type == "track" && t.str ("kind") == "remote"; }

bool isBus (const Entity& t)
{
    const auto kind = t.type == "track" ? t.str ("kind") : String();
    return kind == "aux" || kind == "folder" || kind == "master";
}

static const Entity* folder (const Document& d, const String& id)
{
    auto* f = d.find (id);
    return f != nullptr && f->type == "track" && holds (*f) ? f : nullptr;
}

String folderOf (const Document& d, const String& trackId)
{
    auto* t = d.find (trackId);
    if (t == nullptr || t->type != "track" || folder (d, t->str ("folder")) == nullptr)
        return {};

    // Folders in a circle: the one with the smallest id is taken out of its folder.
    std::vector<String> way { trackId };
    for (auto at = t->str ("folder"); folder (d, at) != nullptr; at = d.find (at)->str ("folder"))
    {
        if (const auto seen = std::find (way.begin(), way.end(), at); seen != way.end())
        {
            if (*std::min_element (seen, way.end()) == trackId)
                return {};
            break;
        }
        way.push_back (at);
    }
    return t->str ("folder");
}

std::vector<Place> tree (const Document& d)
{
    std::map<String, std::vector<const Entity*>> in;
    for (auto* t : d.tracks())
        in[folderOf (d, t->id)].push_back (t);

    std::vector<Place> out;
    const std::function<void (const String&, int)> add = [&] (const String& parent, int depth)
    {
        for (auto* t : in[parent])
        {
            out.push_back ({ t, depth });
            if (in.count (t->id) != 0)
                add (t->id, depth + 1);
        }
    };
    add ({}, 0);
    return out;
}

std::vector<String> inside (const Document& d, const String& folderId)
{
    std::vector<String> out;
    int depth = -1;
    for (auto& p : tree (d))
    {
        if (p.track->id == folderId)            depth = p.depth;
        else if (depth >= 0 && p.depth > depth) out.push_back (p.track->id);
        else if (depth >= 0)                    break;
    }
    return out;
}

bool Graph::reaches (const String& from, const String& to) const
{
    std::set<String> seen;
    std::vector<String> queue { from };
    while (! queue.empty())
    {
        const auto at = queue.back();
        queue.pop_back();
        if (at == to)
            return true;
        if (! seen.insert (at).second)
            continue;
        if (const auto o = output.find (at); o != output.end())
            queue.push_back (o->second);
        for (auto* s : sends)
            if (s->parent() == at)
                queue.push_back (s->str ("to"));
        for (auto* i : keyed)
            if (i->str ("keyFrom") == at)
                queue.push_back (i->parent());
    }
    return false;
}

Graph resolve (const Document& d)
{
    Graph g;
    const auto isBusId = [&] (const String& id) { auto* t = d.find (id); return t != nullptr && isBus (*t); };
    const auto tracks = d.tracks();
    for (auto* t : tracks)
    {
        auto to = t->str ("output");
        if (! isBusId (to) || g.reaches (to, t->id))
            to = folderOf (d, t->id);
        if (to.isEmpty() || g.reaches (to, t->id))
            to = Document::masterId;
        g.output[t->id] = to;
    }
    for (auto* t : tracks)
        for (auto* s : d.childrenOfType (t->id, "send"))
            if (const auto to = s->str ("to"); isBusId (to) && to != Document::masterId && ! g.reaches (to, t->id))
                g.sends.push_back (s);
    const auto keysOf = [&] (const String& id)
    {
        for (auto* i : d.insertsOf (id))
            if (const auto from = i->str ("keyFrom"); from.isNotEmpty() && from != Document::masterId)
                if (auto* t = d.find (from); t != nullptr && t->type == "track" && ! isRemote (*t) && ! g.reaches (id, from))
                    g.keyed.push_back (i);
    };
    for (auto* t : tracks)
        keysOf (t->id);
    keysOf (Document::masterId);
    return g;
}

std::set<String> audible (const Graph& g, const std::set<String>& solo)
{
    std::set<String> out = solo;
    // what runs into a soloed bus through its output. Its sends elsewhere are heard too, as when it is soloed itself
    for (auto& [track, bus] : g.output)
        for (auto at = bus; at != Document::masterId;)
        {
            if (solo.count (at) != 0)
            {
                out.insert (track);
                break;
            }
            const auto next = g.output.find (at);
            if (next == g.output.end())
                break;
            at = next->second;
        }
    // and what is sent to a soloed one: otherwise a soloed reverb would be silent
    for (auto* s : g.sends)
        if (solo.count (s->str ("to")) != 0)
            out.insert (s->parent());

    std::vector<String> queue (out.begin(), out.end());
    while (! queue.empty())
    {
        const auto at = queue.back();
        queue.pop_back();
        const auto add = [&] (const String& id) { if (out.insert (id).second) queue.push_back (id); };
        if (const auto o = g.output.find (at); o != g.output.end())
            add (o->second);
        for (auto* s : g.sends)
            if (s->parent() == at)
                add (s->str ("to"));
    }
    return out;
}

std::vector<String> linked (const Document& d, const String& trackId, const char* what)
{
    std::vector<String> out { trackId };
    auto* t = d.find (trackId);
    auto* group = t != nullptr ? d.find (t->str ("group")) : nullptr;
    if (group == nullptr || group->type != "group" || ! group->flag ("on") || ! group->flag (what) || (String (what) != "edit" && ! group->flag ("mix")))
        return out;
    for (auto* other : d.tracks())
        if (other->id != trackId && other->str ("group") == group->id)
            out.push_back (other->id);
    return out;
}

std::vector<String> partners (const Document& d, const String& clipId)
{
    std::vector<String> out;
    auto* c = d.find (clipId);
    auto* holder = c != nullptr && (c->type == "audio" || c->type == "midi") ? d.find (c->parent()) : nullptr;
    if (holder == nullptr)
        return out;
    const auto track = holder->type == "playlist" ? holder->parent() : holder->id;
    if (holder->type == "playlist" && d.activePlaylist (track) != holder)
        return out;

    const auto span = edits::spanOf (d, *c);
    for (auto& mate : linked (d, track, "edit"))
    {
        if (mate == track)
            continue;
        auto* list = d.activePlaylist (mate);
        for (auto* other : d.childrenOf (list != nullptr ? list->id : mate))
            if (other->type == "audio" || other->type == "midi")
                if (const auto s = edits::spanOf (d, *other); std::abs (s.start - span.start) < 0.002 && std::abs (s.end - span.end) < 0.002)
                {
                    out.push_back (other->id);
                    break;
                }
    }
    return out;
}
} // namespace nd::routing

namespace nd::edits
{
using namespace routing;

Changes setOutput (const Document& d, const String& trackId, const String& busId)
{
    auto* bus = d.find (busId);
    if (d.find (trackId) == nullptr || trackId == Document::masterId
        || (busId.isNotEmpty() && (bus == nullptr || ! isBus (*bus) || resolve (d).reaches (busId, trackId))))
        return {};
    return { Change::set (trackId, { { "output", busId } }) };
}

bool isKeyed (const Document& d, const String& trackId)
{
    const auto inserts = d.insertsOf (trackId);
    return std::any_of (inserts.begin(), inserts.end(), [] (auto* i) { return i->str ("keyFrom").isNotEmpty(); });
}

Changes setSidechain (const Document& d, const String& insertId, const String& trackId)
{
    auto* i = d.find (insertId);
    if (i == nullptr || i->type != "insert" || i->str ("keyFrom") == trackId)
        return {};
    auto scratch = d;
    const Changes c { Change::set (insertId, { { "keyFrom", trackId } }) };
    scratch.apply ({ "scratch", {}, c });
    const auto keyed = resolve (scratch).keyed;
    if (trackId.isNotEmpty() && std::none_of (keyed.begin(), keyed.end(), [&] (auto* k) { return k->id == insertId; }))
        return {};
    return c;
}

Changes moveSend (const Document& d, const String& sendId, const String& busId)
{
    auto* s = d.find (sendId);
    if (s == nullptr)
        return {};
    // its id says where it goes, so it is a new one
    auto scratch = d;
    Changes out { Change::del (sendId) };
    scratch.apply ({ "scratch", {}, out });
    String id;
    auto added = addSend (scratch, s->parent(), busId, &id);
    if (added.empty())
        return {};
    auto props = s->props;
    props["to"] = busId;
    added.front().props = props;
    out.push_back (added.front());
    for (auto* p : d.childrenOf (sendId))
    {
        auto more = p->props;
        more["parent"] = id;
        out.push_back (Change::add (p->type == "lane" ? automation::laneId ({ id, p->str ("key") }) : newId(), p->type, more));
    }
    return out;
}

Changes addSend (const Document& d, const String& trackId, const String& busId, String* newId_)
{
    auto* t = d.find (trackId);
    auto* bus = d.find (busId);
    // made from both ids: if two people add the same send at once, there is still only one
    const auto id = juce::SHA256 ((trackId + ">" + busId).toUTF8()).toHexString().substring (0, 32);
    const auto existing = d.childrenOfType (trackId, "send");
    if (t == nullptr || bus == nullptr || trackId == Document::masterId || busId == Document::masterId || ! isBus (*bus)
        || d.find (id) != nullptr || existing.size() >= (size_t) maxSends || resolve (d).reaches (busId, trackId))
        return {};
    if (newId_ != nullptr)
        *newId_ = id;
    return { Change::add (id, "send", { { "parent", trackId }, { "to", busId }, { "order", existing.empty() ? 0.0 : existing.back()->num ("order") + 1 } }) };
}

/** Numbers the tracks as they stand in this list. */
static void number (const Document& d, const std::vector<String>& order, Changes& out)
{
    for (size_t n = 0; n < order.size(); ++n)
        if (auto* t = d.find (order[n]); t != nullptr && t->num ("order") != (double) n)
            out.push_back (Change::set (order[n], { { "order", (double) n } }));
}

static std::vector<String> idsOf (const std::vector<Place>& places)
{
    std::vector<String> out;
    for (auto& p : places)
        out.push_back (p.track->id);
    return out;
}

static bool has (const std::vector<String>& v, const String& id)        { return std::find (v.begin(), v.end(), id) != v.end(); }

/** Tracks whose folder is in the list as well come along with it by themselves. */
static std::vector<String> outermost (const Document& d, const std::vector<String>& tracks)
{
    std::vector<String> out;
    for (auto& p : tree (d))
    {
        if (! has (tracks, p.track->id))
            continue;
        bool along = false;
        for (auto f = folderOf (d, p.track->id); f.isNotEmpty(); f = folderOf (d, f))
            along = along || has (tracks, f);
        if (! along)
            out.push_back (p.track->id);
    }
    return out;
}

Changes moveTracks (const Document& d, std::vector<String> tracks, const String& before, const String& into)
{
    tracks = outermost (d, tracks);
    auto* f = d.find (into);
    if (into.isNotEmpty() && (f == nullptr || f->type != "track" || ! holds (*f)))
        return {};
    if (f != nullptr && isRack (*f) && std::any_of (tracks.begin(), tracks.end(), [&] (auto& t) { auto* e = d.find (t); return e == nullptr || ! playsNotes (*e) || isRack (*e) || e->num ("pad") < 0; }))
        return {};                          // only pads go into a rack
    for (auto& t : tracks)
        if (t == into || has (inside (d, t), into) || has (inside (d, t), before))
            return {};
    if (tracks.empty())
        return {};

    std::vector<String> moving, rest, order;
    for (auto& id : tracks)
    {
        moving.push_back (id);
        for (auto& i : inside (d, id))
            moving.push_back (i);
    }
    for (auto& id : idsOf (tree (d)))
        if (! has (moving, id))
            rest.push_back (id);

    auto next = before;
    if (has (moving, next))                 // dropped where it is: the next one that stays
    {
        const auto all = idsOf (tree (d));
        auto i = std::find (all.begin(), all.end(), next);
        while (i != all.end() && has (moving, *i))
            ++i;
        next = i != all.end() ? *i : String();
    }
    if (next.isEmpty() && into.isNotEmpty())        // the end of the folder
    {
        auto last = into;
        for (auto& i : inside (d, into))
            if (! has (moving, i))
                last = i;
        const auto at = std::find (rest.begin(), rest.end(), last);
        next = at != rest.end() && at + 1 != rest.end() ? *(at + 1) : String();
    }

    for (auto& id : rest)
    {
        if (id == next)
            order.insert (order.end(), moving.begin(), moving.end());
        order.push_back (id);
    }
    if (! has (order, moving.front()))
        order.insert (order.end(), moving.begin(), moving.end());

    Changes out;
    for (auto& id : tracks)
        if (folderOf (d, id) != into)
            out.push_back (Change::set (id, { { "folder", into } }));
    number (d, order, out);
    return out;
}

Changes putInFolder (const Document& d, const std::vector<String>& chosen, const String& name, String* newFolderId)
{
    const auto tracks = outermost (d, chosen);
    const auto id = newId();
    if (newFolderId != nullptr)
        *newFolderId = id;

    auto around = tracks.empty() ? String() : folderOf (d, tracks.front());
    if (auto* r = d.find (around); r != nullptr && isRack (*r))
        around = folderOf (d, around);      // there are only pads in a rack
    auto scratch = d;
    Changes out { Change::add (id, "track", { { "name", name }, { "kind", "folder" }, { "folder", around }, { "colour", trackColour (nextTrackNumber (d)) },
                                              { "order", (double) d.tracks().size() } }) };
    const auto also = [&] (const Changes& c)
    {
        scratch.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    scratch.apply ({ "scratch", {}, out });
    if (! tracks.empty())
    {
        also (moveTracks (scratch, { id }, tracks.front(), around));
        also (moveTracks (scratch, tracks, {}, id));
    }
    return out;
}

Changes deleteTracks (const Document& d, const std::vector<String>& chosen)
{
    Changes out;
    // the pads are nothing without their rack
    auto tracks = chosen;
    for (auto& id : chosen)
        if (auto* t = d.find (id); t != nullptr && isRack (*t))
            for (auto& pad : inside (d, id))
                if (! has (tracks, pad))
                    tracks.push_back (pad);
    for (auto* t : d.tracks())
        if (! has (tracks, t->id))
        {
            auto f = folderOf (d, t->id);
            const bool loses = f.isNotEmpty() && has (tracks, f);
            while (f.isNotEmpty() && has (tracks, f))
                f = folderOf (d, f);
            if (loses)
                out.push_back (Change::set (t->id, { { "folder", f } }));
        }
    // an instrument that plays for other pads goes to the first of them
    for (auto& id : tracks)
    {
        std::vector<const Entity*> others;
        for (auto* p : pads::linkedTo (d, id))
            if (! has (tracks, p->id))
                others.push_back (p);
        if (others.empty())
            continue;
        const auto heir = others.front()->id;
        for (auto* i : d.insertsOf (heir))
            out.push_back (Change::del (i->id));
        out.push_back (Change::set (heir, { { "from", "" } }));
        for (auto* i : d.insertsOf (id))
            out.push_back (Change::set (i->id, { { "parent", heir } }));
        for (auto* p : others)
            if (p->id != heir)
                out.push_back (Change::set (p->id, { { "from", heir } }));
    }
    for (auto& id : tracks)
        if (id != Document::masterId && d.find (id) != nullptr)
        {
            for (auto* t : d.tracks())
                if (! has (tracks, t->id))
                    for (auto* s : d.childrenOfType (t->id, "send"))
                        if (s->str ("to") == id)
                            out.push_back (Change::del (s->id));
            out.push_back (Change::del (id));
        }
    return out;
}

Changes duplicateTracks (const Document& d, const std::vector<String>& chosen)
{
    std::map<String, String> renamed;
    std::vector<String> all;
    for (auto& id : outermost (d, chosen))
    {
        all.push_back (id);
        for (auto& i : inside (d, id))
            all.push_back (i);
    }

    Changes out;
    // ids first, because playlists, folders and buses are named before they come
    const std::function<void (const String&)> name = [&] (const String& id)
    {
        renamed[id] = newId();
        for (auto* c : d.childrenOf (id))
            name (c->id);
    };
    for (auto& id : all)
        name (id);

    const std::function<void (const String&)> copy = [&] (const String& id)
    {
        auto& e = *d.find (id);
        auto p = e.props;
        for (auto* key : { "parent", "playlist", "folder", "output", "to", "of", "from" })
            if (auto i = p.find (key); i != p.end() && renamed.count (i->second.toString()) != 0)
                i->second = renamed.at (i->second.toString());
        auto newOne = renamed.at (id);
        if (e.type == "param")
            newOne = p["parent"].toString() + "-" + e.str ("key");
        else if (e.type == "lane")
            newOne = automation::laneId ({ p["parent"].toString(), e.str ("key") });
        else if (e.type == "send")
            newOne = juce::SHA256 ((p["parent"].toString() + ">" + p["to"].toString()).toUTF8()).toHexString().substring (0, 32);
        renamed[id] = newOne;
        if (e.type == "track" && has (outermost (d, chosen), id))
            p["name"] = e.str ("name") + " copy";
        if (e.type == "track")
            for (auto* key : { "freeze", "frozen", "frozenLength", "frozenClips", "frozenSound" })
                p.erase (key);
        out.push_back (Change::add (newOne, e.type, p));
        for (auto* c : d.childrenOf (id))
            copy (c->id);
    };
    for (auto& id : all)
        copy (id);

    // behind the last one that was copied
    std::vector<String> order;
    const auto shown = idsOf (tree (d));
    for (auto& id : shown)
    {
        order.push_back (id);
        if (! all.empty() && id == all.back())
            for (auto& a : all)
                order.push_back (renamed.at (a));
    }
    auto scratch = d;
    scratch.apply ({ "scratch", {}, out });
    number (scratch, order, out);
    return out;
}

std::set<String> filesOf (const Document& d, const String& trackId)
{
    std::set<String> out;
    for (auto* p : d.playlistsOf (trackId))
        for (auto* c : d.childrenOfType (p->id, "audio"))
            if (const auto f = c->str ("file"); f.isNotEmpty())
                out.insert (f);
    return out;
}

Changes splitToMono (const Document& d, const String& trackId, const std::set<String>& mono)
{
    auto* original = d.find (trackId);
    if (original == nullptr || original->type != "track" || original->str ("kind") != "audio")
        return {};

    const auto lists = d.playlistsOf (trackId);
    std::vector<String> fresh;
    Changes out;
    for (const bool left : { true, false })
    {
        const String side = left ? ".L" : ".R";
        // a fader in the middle gives each side its full level, and one at the end twice of that
        const auto pan = original->num ("pan");
        const auto quieter = 20 * std::log10 (juce::jmax (0.001, (left ? 1 - pan : 1 + pan) / 2));
        const auto id = newId();
        fresh.push_back (id);

        auto p = original->props;
        for (auto* key : { "freeze", "frozen", "frozenLength", "frozenClips", "frozenSound", "group", "mute", "playlist" })
            p.erase (key);
        p["name"] = original->str ("name") + side;
        p["pan"] = left ? -1.0 : 1.0;
        p["volume"] = juce::jlimit (-60.0, 6.0, original->num ("volume") + quieter);

        Changes inside;
        for (auto* l : lists)
        {
            const auto list = newId();
            if (l->id == original->str ("playlist"))
                p["playlist"] = list;
            auto lp = l->props;
            lp["parent"] = id;
            lp["name"] = l->str ("name").replace (original->str ("name"), p["name"].toString());
            inside.push_back (Change::add (list, "playlist", lp));
            for (auto* c : d.childrenOfType (l->id, "audio"))
            {
                auto cp = c->props;
                cp["parent"] = list;
                if (mono.count (c->str ("file")) == 0 && c->num ("side") == 0)
                {
                    cp["side"] = left ? 1 : 2;
                    cp["name"] = c->str ("name") + side;
                }
                inside.push_back (Change::add (newId(), "audio", cp));
            }
        }
        for (auto* point : d.childrenOfType (trackId, "point"))
            if (const auto key = point->str ("key"); key == "volume" || key == "mute")
            {
                auto pp = point->props;
                pp["parent"] = id;
                if (key == "volume")
                    pp["value"] = automation::faderOf (automation::decibelsOf (point->num ("value")) + quieter);
                inside.push_back (Change::add (newId(), "point", pp));
            }
        out.push_back (Change::add (id, "track", p));
        out.insert (out.end(), inside.begin(), inside.end());
    }
    out.push_back (Change::set (trackId, { { "mute", true } }));

    std::vector<String> order;
    for (auto& id : idsOf (tree (d)))
    {
        order.push_back (id);
        if (id == trackId)
            order.insert (order.end(), fresh.begin(), fresh.end());
    }
    auto scratch = d;
    scratch.apply ({ "scratch", {}, out });
    number (scratch, order, out);
    return out;
}

Changes ungroup (const Document& d, const std::vector<String>& tracks)
{
    Changes out;
    std::map<String, int> left;
    for (auto* t : d.tracks())
        if (const auto g = t->str ("group"); g.isNotEmpty())
        {
            if (has (tracks, t->id))    { out.push_back (Change::set (t->id, { { "group", String() } })); left[g] += 0; }
            else                        ++left[g];
        }
    for (auto& [id, count] : left)
        if (count < 2 && d.find (id) != nullptr && std::any_of (tracks.begin(), tracks.end(), [&, &g = id] (auto& t) { auto* e = d.find (t); return e != nullptr && e->str ("group") == g; }))
            out.push_back (Change::del (id));
    return out;
}

Changes groupTracks (const Document& d, const std::vector<String>& tracks, const String& name)
{
    if (tracks.size() < 2)
        return {};
    auto out = ungroup (d, tracks);
    const auto id = newId();
    out.push_back (Change::add (id, "group", { { "name", name } }));
    for (auto& t : tracks)
        out.push_back (Change::set (t, { { "group", id } }));
    return out;
}

namespace
{
constexpr double samePlace = 0.002;     // seconds

bool isClip (const Entity& e)       { return e.type == "audio" || e.type == "midi"; }

/** Seconds of one clip in the other, where they begin. */
double rateOf (const Document& d, const Entity& from, const Entity& to)
{
    const auto lasts = [&] (const Entity& x) { return x.type == "audio" ? warp::timeOfBeat (d, x, x.num ("start") + 1) - x.num ("offset") : 1.0; };
    return lasts (to) / lasts (from);
}

/** What a change of one clip means for another. "atStart", "atEnd": which of its ends belong to those of the other one. */
Props carriedOver (const Document& d, const Entity& e, const Entity& other, const Props& props, bool atStart, bool atEnd)
{
    const auto same = rateOf (d, e, other);
    const auto by = [&] (const char* key) { const auto i = props.find (key); return i != props.end() ? (double) i->second - e.num (key) : 0.0; };
    const bool both = atStart && atEnd, alike = other.type == e.type;
    const auto seconds = e.type == "audio" ? same : 1.0;
    Props p;
    if (both)
    {
        if (props.count ("start") != 0)                     p["start"] = juce::jmax (0.0, other.num ("start") + by ("start"));
        if (props.count ("length") != 0 && alike)           p["length"] = other.num ("length") + by ("length") * seconds;
        if (props.count ("offset") != 0 && other.type == "audio")   p["offset"] = juce::jmax (0.0, other.num ("offset") + by ("offset") * same);
    }
    else if (alike && atStart && std::abs (by ("start")) > 1.0e-9)      // only this end: the other one stays
    {
        const auto cut = e.type == "audio" ? by ("offset") * same : by ("start");
        p["start"] = juce::jmax (0.0, other.num ("start") + by ("start"));
        p["length"] = other.num ("length") - cut;
        if (e.type == "audio")
            p["offset"] = juce::jmax (0.0, other.num ("offset") + cut);
    }
    else if (alike && atEnd && props.count ("length") != 0)
        p["length"] = other.num ("length") + (e.type == "audio" ? by ("length") + by ("offset") : by ("length") + by ("start")) * seconds;

    if (other.type == "audio")
        for (auto& [key, value] : props)
        {
            if ((key == "fadeIn" && atStart) || (key == "fadeOut" && atEnd))
                p[key] = (double) value * same;
            else if (((key == "curveIn" || key == "centreIn") && atStart) || ((key == "curveOut" || key == "centreOut") && atEnd))
                p[key] = value;
            else if (both && (key == "warp" || key == "tempo" || key == "stretch" || key == "pitch" || key == "pins"))
                p[key] = value;         // microphones around the same drums have to be stretched alike
        }
    if (both && props.count ("muted") != 0)
        p["muted"] = props.at ("muted");
    if (p.count ("length") != 0 && (double) p["length"] < shortest)
        return {};
    return p;
}
}

std::vector<String> lanesWithout (const Document& d, const String& clipId)
{
    std::vector<String> out;
    auto* c = d.find (clipId);
    auto* holder = c != nullptr && isClip (*c) ? d.find (c->parent()) : nullptr;
    if (holder == nullptr)
        return out;
    const auto track = trackOf (d, holder->id);
    if (holder->type == "playlist" && d.activePlaylist (track) != holder)
        return out;
    std::set<String> with;
    for (auto& id : partners (d, clipId))
        with.insert (d.find (id)->parent());
    for (auto& mate : linked (d, track, "edit"))
    {
        auto* list = d.activePlaylist (mate);
        const auto lane = list != nullptr ? list->id : mate;
        if (mate != track && ! isBus (*d.find (mate)) && with.count (lane) == 0)
            out.push_back (lane);
    }
    return out;
}

static Changes forMates (const Document& d, const Changes& changes, bool byPlace, bool copying)
{
    auto out = changes;
    std::set<String> touched;
    for (auto& c : changes)
        touched.insert (c.id);

    // what is moved by its place, so that a clip under two others moves once
    auto scratch = d;
    const auto also = [&] (Changes c)
    {
        if (c.empty())
            return;
        scratch.apply ({ "mates", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    struct Move { String clip; double start; };
    std::vector<Move> moves;
    std::set<String> moved;

    for (auto& c : changes)
    {
        auto* e = d.find (c.id);
        if (e == nullptr || ! isClip (*e) || c.kind == Change::Kind::add)
            continue;
        for (auto& id : partners (d, c.id))
        {
            if (! touched.insert (id).second)
                continue;
            if (c.kind == Change::Kind::del)
                out.push_back (Change::del (id));
            else if (const auto p = carriedOver (d, *e, *d.find (id), c.props, true, true); ! p.empty())
                out.push_back (Change::set (id, p));
        }

        const auto span = spanOf (d, *e);
        const auto lanes = lanesWithout (d, c.id);
        if (lanes.empty())
            continue;
        if (c.kind == Change::Kind::del)
        {
            for (auto& lane : byPlace ? lanes : std::vector<String>())
                also (clearLane (scratch, lane, span));
            continue;
        }
        auto after = d;
        after.apply ({ "after", {}, { c } });
        const auto now = spanOf (after, *after.find (c.id));
        const auto by = after.find (c.id)->num ("start") - e->num ("start");
        const bool moves_ = byPlace && std::abs (by) > 1.0e-9 && c.props.count ("length") == 0 && c.props.count ("offset") == 0;
        for (auto& lane : lanes)
        {
            if (moves_)
            {
                const auto from = secondsToBeats (d, span.start);
                if (copying)
                {
                    for (auto& part : copyRange (d, { lane }, span, { trackOf (d, lane) }).parts)
                        also (pasteInto (part.clip, lane, from + part.start + by));
                    continue;
                }
                for (auto at : { span.start, span.end })
                    also (cutLane (scratch, lane, secondsToBeats (scratch, at)));
                for (auto* clip : scratch.childrenOf (lane))
                    if (const auto s = spanOf (scratch, *clip); isClip (*clip) && (s.start + s.end) / 2 > span.start && (s.start + s.end) / 2 < span.end && moved.insert (clip->id).second)
                        moves.push_back ({ clip->id, juce::jmax (0.0, clip->num ("start") + by) });
                continue;
            }
            // the clip that has the same beginning or the same end
            for (auto* clip : d.childrenOf (lane))
            {
                if (! isClip (*clip) || touched.count (clip->id) != 0)
                    continue;
                const auto s = spanOf (d, *clip);
                const bool atStart = std::abs (s.start - span.start) < samePlace, atEnd = std::abs (s.end - span.end) < samePlace;
                Props p;
                if (atStart || atEnd)
                    p = carriedOver (d, *e, *clip, c.props, atStart, atEnd);
                if (byPlace && c.props.count ("muted") != 0 && s.start > span.start - samePlace && s.end < span.end + samePlace)
                    p["muted"] = c.props.at ("muted");
                if (! p.empty())
                {
                    if (p.count ("start") != 0 || p.count ("length") != 0)
                        touched.insert (clip->id);
                    also ({ Change::set (clip->id, p) });
                }
            }
            // pulled in: what lies outside now goes
            if (byPlace && now.start > span.start + samePlace)
                also (clearLane (scratch, lane, { span.start, now.start }));
            if (byPlace && now.end < span.end - samePlace)
                also (clearLane (scratch, lane, { now.end, span.end }));
        }
    }
    for (auto& m : moves)
        out.push_back (Change::set (m.clip, { { "start", m.start } }));
    return out;
}

Changes forPartners (const Document& d, const Changes& changes)                 { return forMates (d, changes, false, false); }
std::set<String> withMates (Document& scratch, const std::set<String>& clips)
{
    std::set<String> out;
    std::vector<std::pair<String, Span>> beside;
    for (auto& id : clips)
        if (auto* c = scratch.find (id))
        {
            out.insert (id);
            for (auto& other : routing::partners (scratch, id))
                out.insert (other);
            for (auto& lane : lanesWithout (scratch, id))
                beside.push_back ({ lane, spanOf (scratch, *c) });
        }
    for (auto& [lane, span] : beside)
    {
        for (auto at : { span.start, span.end })
            scratch.apply ({ "scratch", {}, cutLane (scratch, lane, secondsToBeats (scratch, at)) });
        for (auto* c : scratch.childrenOf (lane))
            if (c->type == "audio" || c->type == "midi")
                if (const auto s = spanOf (scratch, *c); s.start > span.start - shortest && s.end < span.end + shortest)
                    out.insert (c->id);
    }
    return out;
}

Changes forGroup (const Document& d, const Changes& changes, bool copying)      { return forMates (d, changes, true, copying); }
} // namespace nd::edits
