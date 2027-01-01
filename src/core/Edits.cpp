#include "Edits.h"
#include "Automation.h"
#include "Warp.h"
#include <algorithm>
#include <cmath>

namespace nd::edits
{
double barLength (const Document& d)
{
    return juce::jlimit (0.125, 128.0, d.project().num ("sigNum") * 4 / juce::jmax (1.0, d.project().num ("sigDen")));
}

double beatsToSeconds (const Document& d, double beats)       { return d.tempo().secondsAt (beats); }
double secondsToBeats (const Document& d, double seconds)     { return d.tempo().beatAt (seconds); }

int channelOf (const Entity& clip, int channels)
{
    const int side = juce::roundToInt (clip.num ("side"));
    return side > 0 && channels > 1 ? side - 1 : -1;
}

Span spanOf (const Document& d, const Entity& c)
{
    return { beatsToSeconds (d, c.num ("start")),
             c.type == "audio" ? warp::secondsAt (d, c, c.num ("offset") + c.num ("length")) : beatsToSeconds (d, c.num ("start") + c.num ("length")) };
}

/** The part of an audio clip that lies inside the range, as properties for a clip. Fades survive
    only at edges that were not cut. */
static Props cutTo (const Document& d, const Entity& c, Span range)
{
    const auto s = spanOf (d, c);
    const auto from = juce::jmax (s.start, range.start), to = juce::jmin (s.end, range.end);

    const auto first = warp::timeAtSeconds (d, c, from), length = warp::timeAtSeconds (d, c, to) - first;

    auto p = c.props;
    p["start"]  = secondsToBeats (d, from);
    p["length"] = length;
    p["offset"] = from > s.start ? first : c.num ("offset");
    if (from > s.start)     { p["fadeIn"] = 0.0;  p["curveIn"] = 0;  p["centreIn"] = 0.5; }
    if (to < s.end)         { p["fadeOut"] = 0.0; p["curveOut"] = 0; p["centreOut"] = 0.5; }
    p["fadeIn"]  = juce::jmin ((double) p["fadeIn"], length);
    p["fadeOut"] = juce::jmin ((double) p["fadeOut"], length);
    return p;
}

static void append (Changes& to, Changes from)
{
    to.insert (to.end(), from.begin(), from.end());
}

static double nextOrder (const std::vector<const Entity*>& v)
{
    return v.empty() ? 0.0 : v.back()->num ("order") + 1.0;
}

//==============================================================================
Changes addTrack (const Document& d, const String& kind, const String& name, String* newTrackId)
{
    const auto tracks = d.tracks();
    const auto track = newId(), playlist = newId();
    if (newTrackId != nullptr)
        *newTrackId = track;

    Changes out { Change::add (track, "track", { { "name", name }, { "kind", kind }, { "order", nextOrder (tracks) },
                                                 { "colour", trackColour (nextTrackNumber (d)) },
                                                 { "playlist", kind == "audio" ? playlist : String() } }) };
    if (kind == "pads")
    {
        out.front().props["kind"] = "midi";
        out.front().props["rack"] = true;
    }
    if (kind == "audio")
        out.push_back (Change::add (playlist, "playlist", { { "parent", track }, { "name", name + ".01" } }));
    return out;
}

static String nextPlaylistName (const Document& d, const Entity& track)
{
    // "Vox.01", "Vox.02", ... numbers are not used twice while they exist
    const auto lists = d.playlistsOf (track.id);
    const bool pad = track.str ("kind") == "midi" && holdsAudio (track);          // the live one does not count
    for (int n = juce::jmax (1, (int) lists.size() + (pad ? 0 : 1));; ++n)
    {
        const auto name = track.str ("name") + "." + String (n).paddedLeft ('0', 2);
        if (std::none_of (lists.begin(), lists.end(), [&] (auto* p) { return p->str ("name") == name; }))
            return name;
    }
}

/** The clips on a MIDI track have no playlist until a second one is made. */
static Changes nameHeard (const Document& d, const String& trackId, String& heard)
{
    if (auto* list = d.heardPlaylist (trackId))
    {
        heard = list->id;
        return {};
    }
    heard = newId();
    return { addPlaylist (d, trackId, heard), Change::set (trackId, { { "playlist", heard } }) };
}

/** The clips of a MIDI track go into the playlist. */
static Changes putAway (const Document& d, const String& trackId, const String& playlist)
{
    Changes out;
    for (auto* c : d.childrenOfType (trackId, "midi"))
        out.push_back (Change::set (c->id, { { "parent", playlist } }));
    return out;
}

Changes livePlaylist (const Document& d, const String& padId)
{
    auto* t = d.find (padId);
    if (t == nullptr || t->str ("kind") != "midi" || ! holdsAudio (*t))
        return {};
    for (auto* p : d.playlistsOf (padId))
        if (p->flag ("live"))
            return {};
    // the same one whoever makes it
    return { Change::add (padId.substring (0, 58) + "-live", "playlist", { { "parent", padId }, { "name", "LIVE" }, { "live", true }, { "order", -1 } }) };
}

Changes newPlaylist (const Document& d, const String& trackId)
{
    auto* t = d.find (trackId);
    if (t != nullptr && t->str ("kind") == "midi" && ! holdsAudio (*t))
    {
        Changes out;
        auto now = d;
        const auto also = [&] (Changes c) { now.apply ({ "scratch", {}, c }); append (out, std::move (c)); };
        String heard;
        also (nameHeard (now, trackId, heard));
        const auto id = newId();
        also ({ addPlaylist (now, trackId, id) });
        also (putAway (now, trackId, heard));
        also ({ Change::set (trackId, { { "playlist", id } }) });
        return out;
    }
    if (t == nullptr || ! holdsAudio (*t))
        return {};

    const auto id = newId();
    auto now = d;
    auto live = livePlaylist (d, trackId);
    now.apply ({ "scratch", {}, live });
    Changes out { Change::add (id, "playlist", { { "parent", trackId }, { "name", nextPlaylistName (now, *t) },
                                                 { "order", nextOrder (now.playlistsOf (trackId)) } }),
                  Change::set (trackId, { { "playlist", id } }) };
    append (out, std::move (live));
    return out;
}

Change addPlaylist (const Document& d, const String& trackId, const String& id)
{
    auto* t = d.find (trackId);
    return Change::add (id, "playlist", { { "parent", trackId }, { "name", t != nullptr ? nextPlaylistName (d, *t) : String() }, { "order", nextOrder (d.playlistsOf (trackId)) } });
}

Changes duplicatePlaylist (const Document& d, const String& trackId)
{
    auto* source = d.activePlaylist (trackId);
    auto out = newPlaylist (d, trackId);
    if (auto* t = d.find (trackId); t != nullptr && ! holdsAudio (*t))
        for (auto* c : d.childrenOfType (trackId, "midi"))
            append (out, pasteInto (copyClip (d, c->id), trackId, c->num ("start")));
    if (source == nullptr || out.empty())
        return out;

    for (auto* c : d.childrenOf (source->id))
    {
        auto p = c->props;
        p["parent"] = out.front().id;
        out.push_back (Change::add (newId(), "audio", p));
    }
    return out;
}

Changes deletePlaylist (const Document& d, const String& playlistId)
{
    auto* p = d.find (playlistId);
    if (p == nullptr || p->type != "playlist" || d.playlistsOf (p->parent()).size() < 2 || p->flag ("live"))
        return {};

    Changes out;
    if (! holdsAudio (*d.find (p->parent())) && d.heardPlaylist (p->parent()) == p)
    {
        for (auto* c : d.childrenOfType (p->parent(), "midi"))
            out.push_back (Change::del (c->id));
        for (auto* other : d.playlistsOf (p->parent()))
            if (other != p)
            {
                for (auto* c : d.childrenOf (other->id))
                    out.push_back (Change::set (c->id, { { "parent", p->parent() } }));
                out.push_back (Change::set (p->parent(), { { "playlist", other->id } }));
                break;
            }
    }
    else if (d.activePlaylist (p->parent()) == p)
        for (auto* other : d.playlistsOf (p->parent()))
            if (other != p)
            {
                out.push_back (Change::set (p->parent(), { { "playlist", other->id } }));
                break;
            }

    out.push_back (Change::del (playlistId));
    return out;
}

Changes activatePlaylist (const Document& d, const String& playlistId)
{
    auto* p = d.find (playlistId);
    if (p == nullptr || p->type != "playlist" || d.heardPlaylist (p->parent()) == p)
        return {};
    if (! holdsAudio (*d.find (p->parent())))
    {
        auto out = putAway (d, p->parent(), d.heardPlaylist (p->parent())->id);
        for (auto* c : d.childrenOf (playlistId))
            out.push_back (Change::set (c->id, { { "parent", p->parent() } }));
        out.push_back (Change::set (p->parent(), { { "playlist", playlistId } }));
        return out;
    }
    return { Change::set (p->parent(), { { "playlist", playlistId } }) };
}

//==============================================================================
Changes clearRange (const Document& d, const String& playlistId, Span range)
{
    Changes out;
    for (auto* c : d.childrenOf (playlistId))
    {
        const auto s = spanOf (d, *c);
        if (s.end <= range.start || s.start >= range.end)
            continue;

        const bool left  = range.start - s.start >= shortest;
        const bool right = s.end - range.end >= shortest;

        if (left)
        {
            auto p = cutTo (d, *c, { s.start, range.start });
            out.push_back (Change::set (c->id, { { "length", p["length"] }, { "fadeIn", p["fadeIn"] }, { "fadeOut", p["fadeOut"] } }));
            if (right)
                out.push_back (Change::add (newId(), "audio", cutTo (d, *c, { range.end, s.end })));
        }
        else if (right)
        {
            auto p = cutTo (d, *c, { range.end, s.end });
            p.erase ("parent");
            out.push_back (Change::set (c->id, p));
        }
        else
        {
            out.push_back (Change::del (c->id));
        }
    }
    return out;
}

Changes addTake (const Document& d, const String& trackId, const String& file, double start, double length)
{
    return length < shortest ? Changes() : addTakes (d, trackId, file, length, { { 0, start, length, true } });
}

Changes addTakes (const Document& d, const String& trackId, const String& file, double source, const std::vector<Take>& takes)
{
    Changes out;
    auto scratch = d;
    const auto also = [&] (Changes c)
    {
        scratch.apply ({ "take", {}, c });
        append (out, std::move (c));
    };
    auto* active = d.activePlaylist (trackId);
    if (auto* t = d.find (trackId); t != nullptr && holdsAudio (*t) && t->str ("kind") == "midi" && (active == nullptr || active->flag ("live")))
    {
        also (newPlaylist (scratch, trackId));          // a pad that was only played so far
        active = scratch.activePlaylist (trackId);
    }
    if (active == nullptr)
        return {};

    std::vector<Span> placed;           // in the playlist that is active now
    bool fresh = false;                 // it was made here, so it may be changed
    String heard = active->id;
    for (auto& t : takes)
    {
        const Span range { t.start, t.start + t.length };
        const auto meets = [&] (const Span& s) { return s.end > range.start + 1.0e-6 && s.start < range.end - 1.0e-6; };
        const auto clips = scratch.childrenOf (scratch.activePlaylist (trackId)->id);
        const bool occupied = std::any_of (clips.begin(), clips.end(), [&] (auto* c) { return meets (spanOf (scratch, *c)); });
        if (occupied && (! fresh || std::any_of (placed.begin(), placed.end(), meets)))
        {
            also (duplicatePlaylist (scratch, trackId));
            placed.clear();
            fresh = true;
        }
        const auto target = scratch.activePlaylist (trackId);
        const auto id = target->id;
        const auto name = target->str ("name");
        if (occupied)
            also (clearRange (scratch, id, range));
        placed.push_back (range);
        // a punch must not click at its edges
        const auto fade = takes.size() > 1 || t.length < source - shortest ? juce::jmin (0.003, t.length / 4) : 0.0;
        also ({ Change::add (newId(), "audio", { { "parent", id }, { "name", name }, { "file", file }, { "start", secondsToBeats (d, t.start) },
                                                 { "length", t.length }, { "offset", t.offset }, { "source", source }, { "fadeIn", fade }, { "fadeOut", fade } }) });
        if (t.whole)
            heard = id;
    }
    if (auto* now = scratch.activePlaylist (trackId); now != nullptr && now->id != heard)
        also (activatePlaylist (scratch, heard));
    return out;
}

Changes mergeTakes (const Document& d, const String& trackId, const String& file, double source, const std::vector<Take>& takes)
{
    auto* active = d.activePlaylist (trackId);
    if (active == nullptr || active->flag ("live") || d.find (trackId)->str ("kind") == "midi")
        return addTakes (d, trackId, file, source, takes);

    Changes out;
    auto scratch = d;
    const auto also = [&] (Changes c)
    {
        scratch.apply ({ "take", {}, c });
        append (out, std::move (c));
    };
    const auto main = active->id;
    std::vector<String> beside;             // the playlists made here for what has to make room
    const auto roomFor = [&] (Span range)
    {
        for (auto& list : beside)
        {
            const auto clips = scratch.childrenOf (list);
            if (std::none_of (clips.begin(), clips.end(), [&] (auto* c) { const auto s = spanOf (scratch, *c); return s.end > range.start + 1.0e-6 && s.start < range.end - 1.0e-6; }))
                return list;
        }
        beside.push_back (newId());
        also ({ addPlaylist (scratch, trackId, beside.back()) });
        return beside.back();
    };

    for (auto& t : takes)
    {
        const Span range { t.start, t.start + t.length };
        auto target = main;
        if (t.whole)
        {
            Changes moved;
            String list;
            for (auto* c : d.find (main) != nullptr ? scratch.childrenOf (main) : std::vector<const Entity*>())
            {
                const auto s = spanOf (scratch, *c);
                if (juce::jmin (s.end, range.end) - juce::jmax (s.start, range.start) < shortest)
                    continue;
                moved.push_back (Change::add (newId(), "audio", cutTo (scratch, *c, range)));
            }
            if (! moved.empty())
            {
                list = roomFor (range);
                for (auto& m : moved)
                    m.props["parent"] = list;
                also (std::move (moved));
                also (clearRange (scratch, main, range));
            }
        }
        else target = roomFor (range);          // the loop was left half way: kept, but not heard

        const auto fade = takes.size() > 1 || t.length < source - shortest ? juce::jmin (0.003, t.length / 4) : 0.0;
        also ({ Change::add (newId(), "audio", { { "parent", target }, { "name", scratch.find (target)->str ("name") }, { "file", file }, { "start", secondsToBeats (d, t.start) },
                                                 { "length", t.length }, { "offset", t.offset }, { "source", source }, { "fadeIn", fade }, { "fadeOut", fade } }) });
    }
    return out;
}

Changes addPlayed (const Document& d, const String& trackId, double startBeat, double endBeat, const std::vector<PlayedNote>& notes, const std::vector<PlayedControl>& controls)
{
    auto* track = d.find (trackId);
    if (track == nullptr || track->str ("kind") != "midi" || (notes.empty() && controls.empty()))
        return {};

    for (auto& n : notes)
    {
        startBeat = juce::jmin (startBeat, n.start);
        endBeat = juce::jmax (endBeat, n.start + n.length);
    }
    const auto first = notes.empty() ? controls.front().start : notes.front().start;
    auto last = first;
    for (auto& n : notes)
        last = juce::jmax (last, n.start);
    startBeat = std::floor (startBeat + 1.0e-6);
    endBeat = std::ceil (endBeat - 1.0e-6);

    Changes out;
    String clip;
    double origin = startBeat;
    for (auto* c : d.childrenOfType (trackId, "midi"))
        if (const auto from = c->num ("start"), to = from + c->num ("length"); from <= first && first < to)
        {
            clip = c->id;
            origin = from;
            if (last >= to)
                out.push_back (Change::set (clip, { { "length", endBeat - from } }));
        }

    if (clip.isEmpty())
    {
        clip = newId();
        out.push_back (Change::add (clip, "midi", { { "parent", trackId }, { "name", track->str ("name") }, { "start", startBeat }, { "length", juce::jmax (1.0, endBeat - startBeat) } }));
    }
    for (auto n : notes)
    {
        n.start = juce::jmax (0.0, n.start - origin);
        if (n.was >= 0)
            n.was = juce::jmax (0.0, n.was - origin);
        out.push_back (addNote (clip, n));
    }
    // from the first to the last value of a controller, what was there before goes
    std::map<String, Span> moved;
    for (auto& c : controls)
    {
        const auto [i, fresh] = moved.try_emplace (c.key, Span { c.start, c.start });
        i->second = { juce::jmin (i->second.start, c.start), juce::jmax (i->second.end, c.start) };
    }
    for (auto* c : d.childrenOfType (clip, "cc"))
        if (const auto i = moved.find (c->str ("key")); i != moved.end())
            if (const auto at = origin + c->num ("start"); at >= i->second.start && at <= i->second.end)
                out.push_back (Change::del (c->id));
    for (auto c : controls)
    {
        c.start = juce::jmax (0.0, c.start - origin);
        out.push_back (addControl (clip, c));
    }
    return out;
}

Changes addPlayedTake (const Document& d, const String& trackId, double startBeat, double endBeat, const std::vector<PlayedNote>& notes, const std::vector<PlayedControl>& controls, bool merge)
{
    auto* track = d.find (trackId);
    if (track == nullptr || track->str ("kind") != "midi" || (notes.empty() && controls.empty()))
        return {};
    for (auto& n : notes)
    {
        startBeat = juce::jmin (startBeat, n.start);
        endBeat = juce::jmax (endBeat, n.start + n.length);
    }
    startBeat = juce::jmax (0.0, std::floor (startBeat + 1.0e-6));
    endBeat = juce::jmax (startBeat + 1, std::ceil (endBeat - 1.0e-6));
    const Span range { beatsToSeconds (d, startBeat), beatsToSeconds (d, endBeat) };
    const auto old = d.childrenOfType (trackId, "midi");
    const bool occupied = std::any_of (old.begin(), old.end(), [&] (auto* c) { return c->num ("start") < endBeat - 1.0e-6 && c->num ("start") + c->num ("length") > startBeat + 1.0e-6; });

    Changes out;
    auto now = d;
    const auto also = [&] (Changes c) { now.apply ({ "take", {}, c }); append (out, std::move (c)); };
    if (occupied && merge)
    {
        String heard;
        also (nameHeard (now, trackId, heard));
        const auto beside = newId();
        also ({ addPlaylist (now, trackId, beside) });
        const auto covered = copyRange (now, { trackId }, range, { trackId });
        for (auto& p : covered.parts)
            also (pasteInto (p.clip, beside, startBeat + p.start));
    }
    else if (occupied)
        also (duplicatePlaylist (now, trackId));
    also (clearLane (now, trackId, range));

    const auto clip = newId();
    also ({ Change::add (clip, "midi", { { "parent", trackId }, { "name", track->str ("name") }, { "start", startBeat }, { "length", endBeat - startBeat } }) });
    also (addPlayed (now, trackId, startBeat, endBeat, notes, controls));
    return out;
}

Change addNote (const String& clip, const PlayedNote& n)
{
    Props p { { "parent", clip }, { "pitch", n.pitch }, { "velocity", n.velocity }, { "start", n.start }, { "length", n.length } };
    if (n.was >= 0)
    {
        p["was"] = n.was;
        p["wasLength"] = n.wasLength;
    }
    return Change::add (newId(), "note", p);
}

Change addControl (const String& clip, const PlayedControl& c)
{
    return Change::add (newId(), "cc", { { "parent", clip }, { "key", c.key }, { "start", c.start }, { "value", c.value } });
}

/** What a clip starts with if it begins at this place of another one: for each controller the value that holds there. */
static std::map<String, const Entity*> controlsAt (const Document& d, const String& clip, double beat)
{
    std::map<String, const Entity*> out;
    for (auto* c : d.childrenOfType (clip, "cc"))
        if (c->num ("start") <= beat + 1.0e-9)
            if (auto& last = out[c->str ("key")]; last == nullptr || last->num ("start") <= c->num ("start"))
                last = c;
    return out;
}

/** The place of a note or a value after the beginning of its clip has moved. */
static Props shifted (const Entity& e, double start)
{
    Props p { { "start", start } };
    if (e.type == "note" && e.num ("was") >= 0)
        p["was"] = juce::jmax (0.0, e.num ("was") + start - e.num ("start"));
    return p;
}

Changes copyRangeToActive (const Document& d, const String& sourceId, Span range)
{
    auto* source = d.find (sourceId);
    if (source == nullptr || source->type != "playlist" || range.length() < shortest)
        return {};

    if (! holdsAudio (*d.find (source->parent())))
    {
        if (d.heardPlaylist (source->parent()) == source)
            return {};
        const TrackOrder only { source->parent() };
        auto out = clearLane (d, source->parent(), range);
        auto after = d;
        after.apply ({ "room", {}, out });
        append (out, paste (after, copyRange (d, { sourceId }, range, only), source->parent(), secondsToBeats (d, range.start), only));
        return out;
    }
    auto* target = d.activePlaylist (source->parent());
    if (target == nullptr || target == source || target->flag ("live"))
        return {};

    auto out = clearRange (d, target->id, range);
    for (auto* c : d.childrenOf (sourceId))
    {
        const auto s = spanOf (d, *c);
        if (juce::jmin (s.end, range.end) - juce::jmax (s.start, range.start) < shortest)
            continue;
        auto p = cutTo (d, *c, range);
        p["parent"] = target->id;
        out.push_back (Change::add (newId(), "audio", p));
    }
    return out;
}

Changes split (const Document& d, const String& clipId, double beat)
{
    auto* c = d.find (clipId);
    if (c == nullptr)
        return {};

    if (c->type == "audio")
    {
        const auto s = spanOf (d, *c);
        const auto at = beatsToSeconds (d, beat);
        if (at - s.start < shortest || s.end - at < shortest)
            return {};

        auto left = cutTo (d, *c, { s.start, at });
        return { Change::set (clipId, { { "length", left["length"] }, { "fadeIn", left["fadeIn"] }, { "fadeOut", left["fadeOut"] } }),
                 Change::add (newId(), "audio", cutTo (d, *c, { at, s.end })) };
    }

    if (c->type != "midi")
        return {};

    const auto cut = beat - c->num ("start"), length = c->num ("length");
    if (cut < 0.0625 || length - cut < 0.0625)
        return {};

    const auto rightId = newId();
    auto p = c->props;
    p["start"] = beat;
    p["length"] = length - cut;
    Changes out { Change::set (clipId, { { "length", cut } }), Change::add (rightId, "midi", p) };

    for (auto& [key, c] : controlsAt (d, clipId, cut))
        if (c->num ("start") < cut)
            out.push_back (addControl (rightId, { key, 0, c->num ("value") }));
    for (auto* n : d.childrenOf (clipId))
    {
        const auto start = n->num ("start"), end = start + (n->type == "note" ? n->num ("length") : 0.0);
        if (start >= cut)
        {
            auto p2 = shifted (*n, start - cut);
            p2["parent"] = rightId;
            out.push_back (Change::set (n->id, p2));
        }
        else if (end > cut)
        {
            // a held note is cut as well and goes on in the right-hand clip
            out.push_back (Change::set (n->id, { { "length", cut - start } }));
            auto rest = n->props;
            rest["parent"] = rightId;
            rest["start"] = 0.0;
            rest["length"] = end - cut;
            rest["was"] = rest["wasLength"] = -1;
            out.push_back (Change::add (newId(), "note", rest));
        }
    }
    return out;
}

Changes trim (const Document& d, const String& clipId, double newStart, double newEnd)
{
    auto* c = d.find (clipId);
    if (c == nullptr)
        return {};

    newStart = juce::jmax (0.0, newStart);

    if (c->type == "audio")
    {
        const auto s = spanOf (d, *c);
        const auto earliest = warp::secondsAt (d, *c, 0), latest = warp::secondsAt (d, *c, warp::endOf (*c));

        const auto start = juce::jmax (beatsToSeconds (d, newStart), earliest);
        const auto end = juce::jmin (beatsToSeconds (d, newEnd), latest);
        if (end - start < shortest)
            return {};

        const auto first = warp::timeAtSeconds (d, *c, start), length = warp::timeAtSeconds (d, *c, end) - first;
        return { Change::set (clipId, { { "start", secondsToBeats (d, start) }, { "length", length },
                                        { "offset", std::abs (start - s.start) < 1.0e-9 ? c->num ("offset") : juce::jmax (0.0, first) },
                                        { "fadeIn", juce::jmin (c->num ("fadeIn"), length) },
                                        { "fadeOut", juce::jmin (c->num ("fadeOut"), length) } }) };
    }

    if (c->type != "midi" || newEnd - newStart < 0.0625)
        return {};

    // Notes stay where they are in the song. The ones before a new start are cut off or removed.
    const auto shift = newStart - c->num ("start");
    Changes out { Change::set (clipId, { { "start", newStart }, { "length", newEnd - newStart } }) };
    if (std::abs (shift) > 1.0e-9)
    {
        const auto held = controlsAt (d, clipId, shift);
        for (auto* n : d.childrenOf (clipId))
        {
            const auto start = n->num ("start") - shift;
            if (n->type == "cc")
            {
                if (start >= 0)
                    out.push_back (Change::set (n->id, { { "start", start } }));
                else if (held.at (n->str ("key")) == n)
                    out.push_back (Change::set (n->id, { { "start", 0.0 } }));
                else
                    out.push_back (Change::del (n->id));
                continue;
            }
            const auto end = start + n->num ("length");
            if (end <= 0.015625)
                out.push_back (Change::del (n->id));
            else if (start < 0)
                out.push_back (Change::set (n->id, { { "start", 0.0 }, { "length", end }, { "was", -1 }, { "wasLength", -1 } }));
            else
                out.push_back (Change::set (n->id, shifted (*n, start)));
        }
    }
    return out;
}

Changes copyTo (const Document& d, const std::map<String, Props>& places, std::set<String>* added)
{
    Changes out;
    std::vector<String> ids;
    for (auto& [clip, place] : places)
    {
        auto* c = d.find (clip);
        if (c == nullptr || (c->type != "audio" && c->type != "midi"))
            continue;
        auto p = c->props;
        for (auto& [key, value] : place)
            p[key] = value;
        const auto id = newId();
        ids.push_back (id);
        out.push_back (Change::add (id, c->type, p));
        for (auto* n : d.childrenOf (clip))
        {
            auto note = n->props;
            note["parent"] = id;
            out.push_back (Change::add (newId(), n->type, note));
        }
    }
    out = placeOver (d, std::move (out), { ids.begin(), ids.end() });
    if (added != nullptr)
        added->insert (ids.begin(), ids.end());
    return out;
}

Changes heal (const Document& d, const std::set<String>& clips)
{
    std::map<String, std::vector<const Entity*>> lanes;
    for (auto& id : clips)
        if (auto* c = d.find (id); c != nullptr && (c->type == "audio" || c->type == "midi"))
            lanes[c->parent()].push_back (c);

    Changes out;
    for (auto& [lane, all] : lanes)
    {
        std::sort (all.begin(), all.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
        const Entity* first = nullptr;          // the clip that the others are joined to
        const Entity* last = nullptr;
        double length = 0;
        for (auto* c : all)
        {
            bool fits = first != nullptr && c->type == last->type && std::abs (secondsToBeats (d, spanOf (d, *last).end) - c->num ("start")) < 1.0e-4;
            fits = fits && c->flag ("muted") == last->flag ("muted");
            if (fits && c->type == "audio")
            {
                fits = std::abs (last->num ("offset") + last->num ("length") - c->num ("offset")) < 1.0e-4;
                for (auto* key : { "file", "side", "gain", "eq", "warp", "tempo", "stretch", "pitch", "pins" })
                    fits = fits && last->str (key) == c->str (key) && std::abs (last->num (key) - c->num (key)) < 1.0e-9;
            }
            if (! fits)
            {
                first = last = c;
                length = c->num ("length");
                continue;
            }
            if (c->type == "midi")
                for (auto* n : d.childrenOf (c->id))
                {
                    auto p = shifted (*n, n->num ("start") + c->num ("start") - first->num ("start"));
                    p["parent"] = first->id;
                    out.push_back (Change::set (n->id, p));
                }
            length += c->num ("length");
            Props p { { "length", length } };
            if (c->type == "audio")
                p["fadeOut"] = c->num ("fadeOut");
            out.push_back (Change::set (first->id, p));
            out.push_back (Change::del (c->id));
            last = c;
        }
    }
    return out;
}

namespace
{
/** Pulls both clips over a range, as far as they have sound, and fades from one to the other. */
Changes crossfadeOver (const Document& d, const Entity& ends, const Entity& begins, Span range)
{
    auto scratch = d;
    Changes out;
    const auto also = [&] (const Changes& c)
    {
        scratch.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    const auto left = ends.id, right = begins.id;
    also (trim (scratch, left, ends.num ("start"), secondsToBeats (d, range.end)));
    also (trim (scratch, right, secondsToBeats (d, range.start), secondsToBeats (d, spanOf (d, begins).end)));
    const auto faded = withCrossfades (scratch, { Change::set (left, { { "fadeOut", 0 } }) }, left);
    if (faded.size() > 1)       // there was sound beyond the edges
        also (faded);
    return out;
}

/** The two clips at a joint, the earlier one first. */
std::pair<const Entity*, const Entity*> clipsAtJoint (const Document& d, const Entity& clip, bool atEnd)
{
    constexpr double touching = 0.002;
    if (clip.type != "audio")
        return {};
    for (auto* o : d.childrenOf (clip.parent()))
        if (o->type == "audio" && o->id != clip.id)
        {
            const auto* first = atEnd ? &clip : o;
            const auto* second = atEnd ? o : &clip;
            const auto a = spanOf (d, *first), b = spanOf (d, *second);
            if (a.start < b.start && a.end < b.end && a.end >= b.start - touching)
                return { first, second };
        }
    return {};
}
}

std::optional<Span> jointOf (const Document& d, const Entity& clip, bool atEnd)
{
    const auto [first, second] = clipsAtJoint (d, clip, atEnd);
    if (first == nullptr)
        return {};
    const auto a = spanOf (d, *first).end, b = spanOf (d, *second).start;
    return Span { juce::jmin (a, b), juce::jmax (a, b) };
}

Changes stretchJoint (const Document& d, const Entity& clip, bool atEnd, double seconds)
{
    const auto [first, second] = clipsAtJoint (d, clip, atEnd);
    if (first == nullptr)
        return {};
    const auto joint = *jointOf (d, clip, atEnd);
    const auto middle = (joint.start + joint.end) / 2;
    // the fades at the other ends stay as they are
    const auto before = warp::timeAtSeconds (d, *first, middle) - first->num ("offset") - first->num ("fadeIn");
    const auto after = second->num ("offset") + second->num ("length") - second->num ("fadeOut") - warp::timeAtSeconds (d, *second, middle);
    const auto most = juce::jmin (before, after) * 0.98;
    const auto half = juce::jmax (microFade / 2, juce::jmin (most, (joint.end - joint.start) / 2 + seconds));
    return crossfadeOver (d, *first, *second, { middle - half, middle + half });
}

Changes fadeRange (const Document& d, const String& lane, Span range)
{
    Changes out;
    const auto inside = [&] (double seconds) { return seconds > range.start - 1.0e-6 && seconds < range.end + 1.0e-6; };
    const Entity* ends = nullptr;
    const Entity* begins = nullptr;
    for (auto* c : d.childrenOf (lane))
        if (c->type == "audio")
        {
            const auto s = spanOf (d, *c);
            if (inside (s.end) && s.start < range.start)        ends = c;
            if (inside (s.start) && s.end > range.end)          begins = c;
        }
    if (ends != nullptr && begins != nullptr)
        return crossfadeOver (d, *ends, *begins, range);
    const auto lengthIn = [&] (const Entity& c, double a, double b) { return juce::jlimit (0.0, c.num ("length"), warp::timeAtSeconds (d, c, b) - warp::timeAtSeconds (d, c, a)); };
    if (ends != nullptr)
        out.push_back (Change::set (ends->id, { { "fadeOut", lengthIn (*ends, range.start, spanOf (d, *ends).end) } }));
    if (begins != nullptr)
        out.push_back (Change::set (begins->id, { { "fadeIn", lengthIn (*begins, spanOf (d, *begins).start, range.end) } }));
    return out;
}

std::optional<Span> crossOf (const Document& d, const String& first, const String& second)
{
    auto* a = d.find (first);
    auto* b = d.find (second);
    if (a == nullptr || b == nullptr || a->type != "audio" || b->type != "audio" || a->parent() != b->parent())
        return {};
    const Span shared { spanOf (d, *b).start, spanOf (d, *a).end };
    return shared.length() > shortest && spanOf (d, *a).start < shared.start && spanOf (d, *b).end > shared.end ? std::optional (shared) : std::nullopt;
}

std::optional<Cross> crossAt (const Document& d, const String& playlist, double seconds)
{
    std::vector<const Entity*> here;
    for (auto* c : d.childrenOf (playlist))
        if (const auto s = spanOf (d, *c); c->type == "audio" && seconds >= s.start && seconds <= s.end)
            here.push_back (c);
    for (auto* a : here)
        for (auto* b : here)
            if (const auto s = a != b ? crossOf (d, a->id, b->id) : std::nullopt)
                return Cross { a->id, b->id, *s };
    return {};
}

/** Into the change that a clip has already: clips that are edited together follow one change for each clip. */
static void alsoSet (Changes& out, const String& id, const Props& p)
{
    for (auto& c : out)
        if (c.id == id && c.kind == Change::Kind::set)
        {
            for (auto& [key, value] : p)
                c.props[key] = value;
            return;
        }
    out.push_back (Change::set (id, p));
}

Changes moveCross (const Document& d, const String& first, const String& second, double seconds)
{
    const auto shared = crossOf (d, first, second);
    if (! shared)
        return {};
    auto& a = *d.find (first);
    auto& b = *d.find (second);
    constexpr double room = 0.001;
    const auto fadedIn = warp::secondsAt (d, a, a.num ("offset") + a.num ("fadeIn")) + room;
    const auto fadesOut = warp::secondsAt (d, b, b.num ("offset") + b.num ("length") - b.num ("fadeOut")) - room;
    const auto lowest = juce::jmin (0.0, juce::jmax (warp::secondsAt (d, b, 0), fadedIn) - shared->start);
    const auto highest = juce::jmax (0.0, juce::jmin (warp::secondsAt (d, a, warp::endOf (a)), fadesOut) - shared->end);
    const auto by = juce::jlimit (lowest, highest, seconds);
    if (std::abs (by) < 1.0e-6)
        return {};

    const Span to { shared->start + by, shared->end + by };
    auto out = trim (d, first, a.num ("start"), secondsToBeats (d, to.end));
    append (out, trim (d, second, secondsToBeats (d, to.start), secondsToBeats (d, spanOf (d, b).end)));
    if (out.size() < 2)
        return {};
    // a fade as long as the crossfade stays so, also where the clip is stretched differently. Others keep their length
    const auto fade = [&] (const Entity& c, const char* key)
    {
        const auto length = [&] (Span s) { return warp::timeAtSeconds (d, c, s.end) - warp::timeAtSeconds (d, c, s.start); };
        return std::abs (c.num (key) - length (*shared)) < 0.002 ? length (to) : c.num (key);
    };
    alsoSet (out, first, { { "fadeOut", fade (a, "fadeOut") }, { "fadeIn", a.num ("fadeIn") } });
    alsoSet (out, second, { { "fadeIn", fade (b, "fadeIn") }, { "fadeOut", b.num ("fadeOut") } });
    return out;
}

Changes removeCross (const Document& d, const String& first, const String& second)
{
    const auto shared = crossOf (d, first, second);
    if (! shared)
        return {};
    const auto middle = secondsToBeats (d, (shared->start + shared->end) / 2);
    auto& a = *d.find (first);
    auto& b = *d.find (second);
    auto out = trim (d, first, a.num ("start"), middle);
    append (out, trim (d, second, middle, secondsToBeats (d, spanOf (d, b).end)));
    if (out.size() < 2)
        return {};
    alsoSet (out, first, { { "fadeOut", 0 }, { "curveOut", 0 }, { "centreOut", 0.5 } });
    alsoSet (out, second, { { "fadeIn", 0 }, { "curveIn", 0 }, { "centreIn", 0.5 } });
    return out;
}

std::optional<double> nextEdge (const Document& d, const std::vector<String>& lanes, double beat, int direction)
{
    std::optional<double> best;
    for (auto& lane : lanes)
        for (auto* c : d.childrenOf (lane))
            if (c->type == "audio" || c->type == "midi")
                for (auto at : { c->num ("start"), secondsToBeats (d, spanOf (d, *c).end) })
                    if ((at - beat) * direction > 1.0e-4 && (! best || (at - *best) * direction < 0))
                        best = at;
    return best;
}

Changes withCrossfades (const Document& d, Changes changes, const String& clipId)
{
    if (changes.empty())
        return changes;

    auto after = d;
    after.apply ({ "preview", {}, changes });
    auto* c = after.find (clipId);
    if (c == nullptr || c->type != "audio")
        return changes;

    const auto me = spanOf (after, *c);
    for (auto* o : after.childrenOf (c->parent()))
    {
        const auto other = spanOf (after, *o);
        if (o == c || other.end <= me.start || other.start >= me.end)
            continue;

        const bool meFirst = me.start < other.start;
        const auto overlap = juce::jmin (me.end, other.end) - juce::jmax (me.start, other.start);
        if (overlap < shortest || (meFirst ? other.end <= me.end : me.end <= other.end))
            continue;       // one lies completely inside the other

        const auto fadeTime = [&] (const Entity& e, bool atEnd)
        {
            const auto span = spanOf (after, e);
            return atEnd ? e.num ("offset") + e.num ("length") - warp::timeAtSeconds (after, e, span.end - overlap)
                         : warp::timeAtSeconds (after, e, span.start + overlap) - e.num ("offset");
        };
        auto& first = meFirst ? *c : *o;
        auto& second = meFirst ? *o : *c;
        changes.push_back (Change::set (first.id, { { "fadeOut", fadeTime (first, true) } }));
        changes.push_back (Change::set (second.id, { { "fadeIn", fadeTime (second, false) } }));
    }
    return changes;
}

std::set<String> movedBy (const Changes& changes)
{
    std::set<String> out;
    for (auto& c : changes)
        if (c.kind == Change::Kind::set && c.props.count ("start") != 0)
            out.insert (c.id);
    return out;
}

Changes placeOver (const Document& d, Changes changes, const std::set<String>& clips, bool trimmed)
{
    auto after = d;
    after.apply ({ "preview", {}, changes });
    const auto also = [&] (const Changes& c)
    {
        after.apply ({ "preview", {}, c });
        append (changes, c);
    };
    const auto sharedBy = [] (const Span& a, const Span& b) { return Span { juce::jmax (a.start, b.start), juce::jmin (a.end, b.end) }; };
    // how two clips lay over each other before
    const auto before = [&] (const String& a, const String& b)
    {
        auto* one = d.find (a);
        auto* two = d.find (b);
        return one != nullptr && two != nullptr && one->parent() == two->parent() ? sharedBy (spanOf (d, *one), spanOf (d, *two)) : Span();
    };

    for (auto& id : clips)
    {
        auto* top = after.find (id);
        if (top == nullptr || top->type != "audio")
            continue;
        const auto me = spanOf (after, *top);
        std::vector<String> below;
        for (auto* o : after.childrenOf (top->parent()))
            if (o->id != id && o->type == "audio")
                if (const auto s = sharedBy (me, spanOf (after, *o)); s.end - s.start > shortest)
                    below.push_back (o->id);

        for (auto& other : below)
        {
            const auto under = spanOf (after, *after.find (other));
            const auto shared = sharedBy (me, under), was = before (id, other);
            const auto same = [] (double a, double b) { return std::abs (a - b) < 1.0e-6; };
            const bool movedToo = clips.count (other) != 0;
            if (same (shared.start, was.start) && same (shared.end, was.end))
                continue;
            if (movedToo && was.end > was.start && same (shared.end - shared.start, was.end - was.start))
                continue;               // both went the same way
            if (trimmed && was.end - was.start > microFade * 1.5)
            {
                // the two edges of a crossfade
                auto faded = withCrossfades (after, { Change::set (id, {}) }, id);
                faded.erase (faded.begin());
                faded.erase (std::remove_if (faded.begin(), faded.end(), [&] (auto& c) { return c.id != id && c.id != other; }), faded.end());
                also (faded);
                continue;
            }

            const auto fade = juce::jmin (microFade, (me.end - me.start) / 4);
            const bool left = me.start - under.start > shortest, right = under.end - me.end > shortest;
            if (! left && ! right)
            {
                also ({ Change::del (other) });
                continue;
            }
            auto rest = other;          // what is there after the clip
            if (left && right)
            {
                rest = newId();
                also ({ Change::add (rest, "audio", after.find (other)->props) });
            }
            // its fade there belonged to a neighbour that it has left
            const auto fadeOf = [&] (bool atEnd)
            {
                auto* c = d.find (id);
                auto length = after.find (id)->num (atEnd ? "fadeOut" : "fadeIn");
                if (c != nullptr)
                    for (auto* o : d.childrenOf (c->parent()))
                        if (o != c && o->type == "audio")
                            if (const auto mine = spanOf (d, *c), s = spanOf (d, *o); atEnd ? s.start > mine.start && s.start < mine.end && s.end > mine.end : s.end < mine.end && s.end > mine.start && s.start < mine.start)
                                length = 0;
                return length;
            };
            const auto inClip = [&] (const String& clip, bool atEnd)
            {
                auto& c = *after.find (clip);
                const auto s = spanOf (after, c);
                return atEnd ? c.num ("offset") + c.num ("length") - warp::timeAtSeconds (after, c, s.end - fade) : warp::timeAtSeconds (after, c, s.start + fade) - c.num ("offset");
            };
            const auto even = [] (bool atEnd, double length)
            {
                return atEnd ? Props { { "fadeOut", length }, { "curveOut", 0 }, { "centreOut", 0.5 } } : Props { { "fadeIn", length }, { "curveIn", 0 }, { "centreIn", 0.5 } };
            };
            const auto join = [&] (const String& clip, double from, double to, bool atEnd)
            {
                const auto cut = trim (after, clip, secondsToBeats (after, from), secondsToBeats (after, to));
                if (cut.empty())
                    return;
                also (cut);
                also ({ Change::set (clip, even (atEnd, inClip (clip, atEnd))) });
                if (const auto mine = inClip (id, ! atEnd); fadeOf (! atEnd) < mine)
                    also ({ Change::set (id, even (! atEnd, mine)) });
            };
            if (left)   join (other, under.start, me.start + fade, true);
            if (right)  join (rest, me.end - fade, under.end, false);
        }
    }
    return changes;
}

Clipping copyClip (const Document& d, const String& clipId)
{
    auto* c = d.find (clipId);
    if (c == nullptr || (c->type != "audio" && c->type != "midi"))
        return {};

    Clipping out { c->type, c->props, {}, {} };
    for (auto* n : d.childrenOf (clipId))
    {
        out.notes.push_back (n->props);
        out.ids.push_back (n->id);
    }
    return out;
}

Changes paste (const Document& d, const Clipping& c, const String& trackId, double beat)
{
    auto* t = d.find (trackId);
    if (t == nullptr || c.type.isEmpty() || t->str ("kind") != c.type)
        return {};

    auto* playlist = d.activePlaylist (trackId);
    if (c.type == "audio" && playlist == nullptr)
        return {};

    return pasteInto (c, c.type == "audio" ? playlist->id : trackId, beat);
}

Changes pasteInto (const Clipping& c, const String& lane, double beat)
{
    const auto id = newId();
    auto p = c.props;
    p["parent"] = lane;
    p["start"] = juce::jmax (0.0, beat);
    Changes out { Change::add (id, c.type, p) };
    std::map<String, String> renamed;
    for (auto& old : c.ids)
        renamed[old] = newId();
    for (size_t i = 0; i < c.notes.size(); ++i)
    {
        auto n = c.notes[i];
        n["parent"] = id;
        if (auto of = n.find ("of"); of != n.end())
            of->second = renamed.count (of->second.toString()) != 0 ? renamed.at (of->second.toString()) : String();
        out.push_back (Change::add (i < c.ids.size() ? renamed.at (c.ids[i]) : newId(), n.count ("key") != 0 ? "cc" : "note", n));
    }
    return out;
}

Changes duplicateClip (const Document& d, const String& clipId)
{
    auto* c = d.find (clipId);
    if (c == nullptr || (c->type != "audio" && c->type != "midi"))
        return {};

    return pasteInto (copyClip (d, clipId), c->parent(), secondsToBeats (d, spanOf (d, *c).end));
}

//==============================================================================
String trackOf (const Document& d, const String& lane)
{
    auto* e = d.find (lane);
    return e == nullptr ? String() : e->type == "playlist" ? e->parent() : e->id;
}

static bool isClip (const Entity& e)        { return e.type == "audio" || e.type == "midi"; }

Changes cutLane (const Document& d, const String& lane, double beat)
{
    Changes out;
    for (auto* c : d.childrenOf (lane))
        if (isClip (*c))
            append (out, split (d, c->id, beat));
    return out;
}

/** A document in which the lane is cut at both ends of the range, and the clips between them. */
static std::vector<String> cutOut (Document& scratch, Changes& done, const String& lane, Span range)
{
    for (auto at : { range.start, range.end })
    {
        auto c = cutLane (scratch, lane, secondsToBeats (scratch, at));
        scratch.apply ({ "cut", {}, c });
        append (done, std::move (c));
    }
    std::vector<String> inside;
    for (auto* c : scratch.childrenOf (lane))
        if (const auto s = spanOf (scratch, *c); isClip (*c) && (s.start + s.end) / 2 > range.start && (s.start + s.end) / 2 < range.end && s.end <= range.end + 0.1 && s.start >= range.start - 0.1)
            inside.push_back (c->id);
    return inside;
}

Changes clearLane (const Document& d, const String& lane, Span range)
{
    if (auto* e = d.find (lane); e == nullptr || (e->type == "playlist" && holdsAudio (*d.find (e->parent()))))
        return e == nullptr ? Changes() : clearRange (d, lane, range);

    Changes out;
    auto scratch = d;
    for (auto& id : cutOut (scratch, out, lane, range))
        out.push_back (Change::del (id));
    return out;
}

Span extentOf (const Document& d, const std::set<String>& clips)
{
    Span all { 1.0e12, 0 };
    for (auto& id : clips)
        if (auto* c = d.find (id); c != nullptr && isClip (*c))
        {
            const auto s = spanOf (d, *c);
            all = { juce::jmin (all.start, s.start), juce::jmax (all.end, s.end) };
        }
    return all.end > all.start ? all : Span();
}

/** "lanes": all that were selected, also where nothing lies on them. The first one is where the block begins. */
static Block blockOf (const Document& d, const std::vector<String>& clips, const std::vector<String>& lanes, double startBeat, double length, const TrackOrder& order)
{
    const auto placeOf = [&] (const String& lane) { return (int) (std::find (order.begin(), order.end(), trackOf (d, lane)) - order.begin()); };
    auto first = (int) order.size();
    for (auto& l : lanes)
        first = juce::jmin (first, placeOf (l));

    Block out;
    out.length = length;
    for (auto& id : clips)
        if (const auto place = placeOf (d.find (id)->parent()); place < (int) order.size())
            out.parts.push_back ({ place - first, d.find (id)->num ("start") - startBeat, copyClip (d, id) });
    return out;
}

Block copyClips (const Document& d, const std::set<String>& clips, const TrackOrder& order)
{
    std::vector<String> there, lanes;
    for (auto& id : clips)
        if (auto* c = d.find (id); c != nullptr && isClip (*c))
        {
            there.push_back (id);
            lanes.push_back (c->parent());
        }
    const auto all = extentOf (d, clips);
    return blockOf (d, there, lanes, secondsToBeats (d, all.start), secondsToBeats (d, all.end) - secondsToBeats (d, all.start), order);
}

Block copyRange (const Document& d, const std::vector<String>& lanes, Span range, const TrackOrder& order)
{
    auto scratch = d;
    Changes ignored;
    std::vector<String> clips;
    for (auto& lane : lanes)
        for (auto& id : cutOut (scratch, ignored, lane, range))
            clips.push_back (id);
    return blockOf (scratch, clips, lanes, secondsToBeats (d, range.start), secondsToBeats (d, range.end) - secondsToBeats (d, range.start), order);
}

Changes paste (const Document& d, const Block& block, const String& trackId, double beat, const TrackOrder& order, std::set<String>* added)
{
    const auto first = std::find (order.begin(), order.end(), trackId);
    if (first == order.end())
        return {};

    // room first, so that the clips of the block do not remove each other
    Changes out;
    auto scratch = d;
    std::vector<std::pair<const Block::Part*, String>> places;
    for (auto& p : block.parts)
    {
        if (order.end() - first <= p.lane)
            continue;
        const auto track = first[p.lane];
        auto* t = d.find (track);
        auto* list = d.activePlaylist (track);
        if (t == nullptr || t->str ("kind") != p.clip.type || (p.clip.type == "audio" && list == nullptr))
            continue;
        places.push_back ({ &p, track });

        Entity e;
        e.type = p.clip.type;
        e.props = p.clip.props;
        e.props["start"] = juce::jmax (0.0, beat + p.start);
        auto c = clearLane (scratch, p.clip.type == "audio" ? list->id : track, spanOf (d, e));
        scratch.apply ({ "room", {}, c });
        append (out, std::move (c));
    }
    for (auto& [p, track] : places)
    {
        auto c = paste (scratch, p->clip, track, beat + p->start);
        if (added != nullptr && ! c.empty())
            added->insert (c.front().id);
        append (out, std::move (c));
    }
    return out;
}

//==============================================================================
Changes addTempo (const Document& d, double beat, double bpm, const String& id)
{
    Props p { { "start", juce::jmax (0.0, beat) }, { "bpm", juce::jlimit (20.0, 400.0, bpm) } };
    // a point on a level stretch that waits for the next one keeps it level
    for (auto* other : d.tempoPoints())
        if (other->num ("start") <= beat)
            p["hold"] = other->flag ("hold");
    return { Change::add (id, "tempo", p) };
}

Changes deleteTempo (const Document& d, const String& id)
{
    auto* e = d.find (id);
    if (e == nullptr || e->type != "tempo")
        return {};
    return d.tempoPoints().size() == 1 ? clearTempo (d) : Changes { Change::del (id) };
}

Changes clearTempo (const Document& d)
{
    // the song goes on as it begins
    Changes out;
    if (const auto all = d.tempoPoints(); ! all.empty())
    {
        out.push_back (Change::set (Document::projectId, { { "bpm", d.tempo().bpmAt (0) } }));
        for (auto* p : all)
            out.push_back (Change::del (p->id));
    }
    return out;
}

Changes writeTempo (const Document& d, const std::vector<draw::Dot>& drawn)
{
    if (drawn.size() < 2)
        return {};
    constexpr double beside = 0.001;
    const auto from = drawn.front().beat, to = drawn.back().beat;
    Changes out;
    bool holdBefore = false, holdAfter = false;
    for (auto* p : d.tempoPoints())
    {
        const auto beat = p->num ("start");
        if (beat < from - beside)       holdBefore = p->flag ("hold");
        if (beat <= to + beside)        holdAfter = p->flag ("hold");
        if (beat >= from - beside && beat <= to + beside)
            out.push_back (Change::del (p->id));
    }
    const auto point = [&] (double beat, double bpm, bool hold = false)
    {
        out.push_back (Change::add (newId(), "tempo", { { "start", juce::jmax (0.0, beat) }, { "bpm", std::round (juce::jlimit (20.0, 400.0, bpm) * 100) / 100 }, { "hold", hold } }));
    };
    if (from > beside)
        point (from - beside, d.tempo().bpmAt (from - beside), holdBefore);
    automation::Line line;
    for (auto& p : drawn)
        line.push_back ({ p.beat, p.value });
    for (auto& p : automation::simplified (line, 0.25))
        point (p.beat, p.value);
    point (to + beside, d.tempo().bpmAt (to + beside), holdAfter);
    return out;
}
} // namespace nd::edits
