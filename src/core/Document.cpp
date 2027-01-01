#include "Document.h"
#include "Draw.h"
#include "Warp.h"
#include <juce_cryptography/juce_cryptography.h>
#include <algorithm>
#include <cmath>

namespace nd
{
namespace
{
enum class ValueKind { number, text, boolean, parentId, fileName, pins, samples };

struct Field
{
    const char* name;
    ValueKind kind;
    double low, high, initial;
    const char* initialText = "";
};

struct Schema
{
    const char* type;
    const char* parentType;     // nullptr: no parent. "|" stands between two that are possible
    std::vector<Field> fields;
};

constexpr double maxBeats = 100000.0, maxSeconds = 100000.0;
constexpr int maxTextLength = 200;

const std::vector<Schema>& schemas()
{
    using K = ValueKind;
    static const std::vector<Schema> s
    {
        { "project", nullptr,
          { { "bpm",      K::number, 20, 400, 120 },
            { "sigNum",   K::number, 1, 32, 4 },
            { "sigDen",   K::number, 1, 32, 4 },
            { "name",     K::text, 0, 0, 0 },
            { "scale",    K::number, 0, 32, 0 },             // Midi.h: 0 is none
            { "root",     K::number, 0, 11, 0 },
            { "listenAt", K::text, 0, 0, 0 },                // LATENCY SHIFT LOCAL: whose computer everybody hears in one room
            { "tracksMade", K::number, -1, 1.0e6, -1 },      // how many there have been, for the colour of the next one. -1: nobody has counted yet
            { "multiRec", K::boolean, 0, 0, 0 } } },         // any record button is for the armed tracks of everybody

        { "track", nullptr,
          { { "name",     K::text, 0, 0, 0 },
            { "kind",     K::text, 0, 0, 0, "audio" },
            { "order",    K::number, -1.0e6, 1.0e6, 0 },
            { "volume",   K::number, -60, 6, 0 },
            { "pan",      K::number, -1, 1, 0 },
            { "mute",     K::boolean, 0, 0, 0 },
            { "phase",    K::boolean, 0, 0, 0 },             // turned over, behind the inserts
            { "inactive", K::boolean, 0, 0, 0 },             // still there, but not heard, and its plugins are not loaded
            { "colour",   K::number, 0, anyColour + 0xffffff, 0 },
            { "playlist", K::parentId, 0, 0, 0 },            // the playlist that is heard
            { "folder",   K::parentId, 0, 0, 0 },            // Routing.h says what these three mean
            { "output",   K::parentId, 0, 0, 0 },
            { "group",    K::parentId, 0, 0, 0 },
            { "comment",  K::text, 0, 0, 0 },
            { "drums",    K::boolean, 0, 0, 0 },             // MIDI: the editor shows named rows instead of a keyboard
            { "inQuantise", K::boolean, 0, 0, 0 },          // MIDI: what is recorded goes to a grid of this many beats
            { "inGrid",   K::number, 0.015625, 4, 0.25 },
            { "inStrength", K::number, 0, 1, 1 },
            { "rack",     K::boolean, 0, 0, 0 },             // MIDI: its notes are played by the pads inside it, see Pads.h
            { "pad",      K::number, -1, 127, -1 },          // a pad: the note of the rack that it plays
            { "padKey",   K::number, 0, 127, 60 },           // the note that its instrument gets for that
            { "choke",    K::number, 0, 16, 0 },             // pads with the same number cut each other off, 0: none
            { "repeat",   K::boolean, 0, 0, 0 },             // a pad: while it is held it is played again and again
            { "repeatStep", K::number, 0.015625, 4, 0.25 },  // at this distance in beats
            { "from",     K::parentId, 0, 0, 0 },            // a pad: the one whose instrument plays its notes too
            { "catch",    K::boolean, 0, 0, 0 },             // a pad: its sound is recorded when its rack is
            { "owner",    K::text, 0, 0, 0 },                // remote tracks: who sends what is heard there
            { "master",   K::boolean, 0, 0, 0 },             // their master is in it
            { "quality",  K::boolean, 0, 0, 0 },             // without any loss, but later
            { "freeze",   K::boolean, 0, 0, 0 },             // everybody plays the finished sound, and the plugins rest
            { "frozen",   K::fileName, 0, 0, 0 },            // the finished sound, see Freeze.h
            { "frozenLength", K::number, 0, maxSeconds, 0 },
            { "frozenClips",  K::text, 0, 0, 0 },
            { "frozenSound",  K::text, 0, 0, 0 } } },

        // Like in Pro Tools: an audio track holds any number of alternative playlists
        // and plays one of them. On a MIDI track the clips that are heard sit on the track directly, and the playlist
        // that "playlist" names is empty: its clips go back into it when another one is heard.
        // A pad has playlists with audio like an audio track, and one of them that stays empty: with "live" the pad is only played.
        { "playlist", "track",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "name",     K::text, 0, 0, 0 },
            { "live",     K::boolean, 0, 0, 0 },
            { "order",    K::number, -1.0e6, 1.0e6, 0 } } },

        // Clips start on a beat. Audio lasts seconds and MIDI lasts beats, so audio is
        // not stretched when the tempo changes, unless it is warped. Warp.h says what the last five mean.
        { "audio", "playlist",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "name",     K::text, 0, 0, 0 },
            { "file",     K::fileName, 0, 0, 0 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "length",   K::number, 0.001, maxSeconds, 1 },
            { "offset",   K::number, 0, maxSeconds, 0 },
            { "source",   K::number, 0, maxSeconds, 0 },     // length of the whole file
            { "side",     K::number, 0, 2, 0 },              // one channel of the file: 1 the left, 2 the right, 0 all
            { "gain",     K::number, -60, 24, 0 },
            { "fadeIn",   K::number, 0, maxSeconds, 0 },
            { "fadeOut",  K::number, 0, maxSeconds, 0 },
            { "curveIn",  K::number, 0, 3, 0 },              // see Fade.h
            { "curveOut", K::number, 0, 3, 0 },
            { "centreIn",  K::number, 0.05, 0.95, 0.5 },     // of the length, from the silent end
            { "centreOut", K::number, 0.05, 0.95, 0.5 },
            { "warp",     K::boolean, 0, 0, 0 },
            { "tempo",    K::number, 0, 400, 0 },            // the one it was made for, 0: not known
            { "stretch",  K::number, 0, 2, 0 },
            { "pitch",    K::number, -24, 24, 0 },           // semitones
            { "pins",     K::pins, 0, 0, 0 },
            { "eq",       K::text, 0, 0, 0 },                // engine/ClipEq.h
            { "muted",    K::boolean, 0, 0, 0 },             // it stays where it is, and is not heard
            { "colour",   K::number, -1, anyColour + 0xffffff, -1 } } },   // -1: that of the track

        { "midi", "track|playlist",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "name",     K::text, 0, 0, 0 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "length",   K::number, 0.0625, maxBeats, 4 },
            { "muted",    K::boolean, 0, 0, 0 },
            { "colour",   K::number, -1, anyColour + 0xffffff, -1 } } },

        // A note's start is measured from the start of its clip.
        { "note", "midi",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "pitch",    K::number, 0, 127, 60 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "length",   K::number, 0.015625, maxBeats, 1 },
            { "velocity", K::number, 1, 127, 100 },
            { "was",      K::number, -1, maxBeats, -1 },      // where it was played before it was quantised, -1: it was not
            { "wasLength", K::number, -1, maxBeats, -1 },
            { "retrig",   K::number, 0, 4, 0 },               // Midi.h: the distance of its repeats, 0: off
            { "of",       K::text, 0, 0, 0 },                 // a repeat: of which note
            { "full",     K::number, -1, maxBeats, -1 } } },  // how long it was before it was repeated, -1: it is not

        // One value of a controller in a MIDI clip: the number of the controller, "bend" or "pressure". It holds until the next one.
        { "cc", "midi",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "key",      K::text, 0, 0, 0 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "value",    K::number, 0, 1, 0 } } },

        // What a drum is called on this track.
        { "noteName", "track",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "pitch",    K::number, 0, 127, 60 },
            { "name",     K::text, 0, 0, 0 } } },

        // An effect or an instrument on a track. The knobs of a built-in effect are p0..p16, from 0 to 1;
        // Effects.h says what they mean. A plugin has "param" children and a file with its complete state.
        { "insert", "track",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "effect",   K::text, 0, 0, 0 },
            { "order",    K::number, -1.0e6, 1.0e6, 0 },
            { "on",       K::boolean, 0, 0, 1 },
            { "p0", K::number, 0, 1, 0 }, { "p1", K::number, 0, 1, 0 }, { "p2", K::number, 0, 1, 0 }, { "p3", K::number, 0, 1, 0 },
            { "p4", K::number, 0, 1, 0 }, { "p5", K::number, 0, 1, 0 }, { "p6", K::number, 0, 1, 0 }, { "p7", K::number, 0, 1, 0 },
            { "p8", K::number, 0, 1, 0 }, { "p9", K::number, 0, 1, 0 }, { "p10", K::number, 0, 1, 0 }, { "p11", K::number, 0, 1, 0 },
            { "p12", K::number, 0, 1, 0 }, { "p13", K::number, 0, 1, 0 }, { "p14", K::number, 0, 1, 0 }, { "p15", K::number, 0, 1, 0.5 }, { "p16", K::number, 0, 1, 0.5 },
            { "keyFrom",  K::parentId, 0, 0, 0 },           // the track whose sound arrives at its sidechain input
            { "sample",   K::fileName, 0, 0, 0 },           // what the built-in sampler plays: its first layer
            { "title",    K::text, 0, 0, 0 },               // what that sound is called
            { "loopTempo", K::number, 0, 400, 0 },          // that of the sound, 0: not known. With WARP it follows the song
            { "tempoMarks", K::text, 0, 0, 0 },             // places in the sound from which on it has another tempo, see pads::TempoMark
            { "layerMute", K::boolean, 0, 0, 0 },           // the first layer alone
            { "layerSolo", K::boolean, 0, 0, 0 },
            { "layerPlay", K::number, 0, 2, 0 },            // its layers: 0 together, 1 by strength, 2 in turn
            { "state",    K::fileName, 0, 0, 0 },
            // Settings that it came with from another program. Knobs that nobody has touched are where they are in here.
            { "origin",   K::fileName, 0, 0, 0 } } },

        // One more sound of the built-in sampler. It has those knobs for itself that SamplerKnob::ofLayer names.
        { "layer", "insert",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "order",    K::number, -1.0e6, 1.0e6, 0 },
            { "sample",   K::fileName, 0, 0, 0 },
            { "title",    K::text, 0, 0, 0 },
            { "loopTempo", K::number, 0, 400, 0 },
            { "tempoMarks", K::text, 0, 0, 0 },
            { "layerMute", K::boolean, 0, 0, 0 },
            { "layerSolo", K::boolean, 0, 0, 0 },
            { "p0", K::number, 0, 1, 0 }, { "p1", K::number, 0, 1, 0.5 }, { "p2", K::number, 0, 1, 0.5 }, { "p3", K::number, 0, 1, 0 }, { "p4", K::number, 0, 1, 1 },
            { "p11", K::number, 0, 1, 0 }, { "p13", K::number, 0, 1, 0 }, { "p16", K::number, 0, 1, 0.5 } } },

        // A knob of a plugin that somebody has touched. It counts more than the state file.
        // The id is made from the insert and the key, so there is only ever one for each knob.
        { "param", "insert",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "key",      K::text, 0, 0, 0 },
            { "value",    K::number, 0, 1, 0 } } },

        // A copy of a track's sound for a bus. There is one for each bus at most: see edits::addSend.
        { "send", "track",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "to",       K::parentId, 0, 0, 0 },
            { "level",    K::number, -60, 6, 0 },
            { "pre",      K::boolean, 0, 0, 0 },            // before the fader
            { "on",       K::boolean, 0, 0, 1 },
            { "order",    K::number, -1.0e6, 1.0e6, 0 } } },

        // Tracks that are handled together. A track is in one group at most.
        { "group", nullptr,
          { { "name",     K::text, 0, 0, 0 },
            { "on",       K::boolean, 0, 0, 1 },
            { "mix",      K::boolean, 0, 0, 1 },            // the next five, all at once
            { "volume",   K::boolean, 0, 0, 1 },
            { "pan",      K::boolean, 0, 0, 0 },
            { "mute",     K::boolean, 0, 0, 1 },
            { "solo",     K::boolean, 0, 0, 1 },
            { "arm",      K::boolean, 0, 0, 1 },            // ready to record
            { "edit",     K::boolean, 0, 0, 1 } } },        // clips and selections

        { "marker", nullptr,
          { { "name",     K::text, 0, 0, 0 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "bpm",      K::number, 0, 400, 0 },            // from here to the next marker with a tempo the song goes that fast. 0: none
            { "colour",   K::number, 0, anyColour + 0xffffff, 0 } } },

        // One point of the tempo curve. Tempo.h says what lies between them. Without any, the project's "bpm" counts.
        { "tempo", nullptr,
          { { "start",    K::number, 0, maxBeats, 0 },
            { "bpm",      K::number, 20, 400, 120 },
            { "hold",     K::boolean, 0, 0, 0 } } },         // stays up to the next point

        // Samples of a file that were drawn by hand, see Draw.h.
        { "stroke", nullptr,
          { { "file",     K::fileName, 0, 0, 0 },
            { "at",       K::number, 0, 1.0e10, 0 },
            { "channel",  K::number, 0, 63, 0 },
            { "samples",  K::samples, 0, 0, 0 },
            { "order",    K::number, 0, 1.0e9, 0 } } },

        // One point of an automation line. Automation.h says what the keys and values mean.
        { "point", "track|insert|send",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "key",      K::text, 0, 0, 0 },
            { "start",    K::number, 0, maxBeats, 0 },
            { "value",    K::number, 0, 1, 0 } } },

        // What holds for a whole automation line. The id is made like that of a "param".
        { "lane", "track|insert|send",
          { { "parent",   K::parentId, 0, 0, 0 },
            { "key",      K::text, 0, 0, 0 },
            { "mute",     K::boolean, 0, 0, 0 } } }          // the line stays, and nothing follows it
    };
    return s;
}

const Schema* schemaFor (const String& type)
{
    for (auto& s : schemas())
        if (type == s.type)
            return &s;
    return nullptr;
}

bool hasParent (const String& type)
{
    auto* s = schemaFor (type);
    return s != nullptr && s->parentType != nullptr;
}

double canonical (double v, const Field& f)
{
    if (! std::isfinite (v))
        v = f.initial;
    return juce::jlimit (f.low, f.high, std::round (v * 1.0e6) / 1.0e6);
}

bool isValidId (const String& id)
{
    return id.isNotEmpty() && id.length() <= 64
        && id.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
}

var propsToVar (const Props& props)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : props)
        o->setProperty (k, v);
    return o;
}

Props propsFromVar (const var& v)
{
    Props p;
    if (auto* o = v.getDynamicObject())
        for (auto& nv : o->getProperties())
            p[nv.name.toString()] = nv.value;
    return p;
}
} // namespace

String newId()                                      { return juce::Uuid().toString(); }

double Entity::num (const char* k) const            { auto i = props.find (k); return i == props.end() ? 0.0 : (double) i->second; }
String Entity::str (const char* k) const            { auto i = props.find (k); return i == props.end() ? String() : i->second.toString(); }
bool   Entity::flag (const char* k) const           { auto i = props.find (k); return i != props.end() && (bool) i->second; }

//==============================================================================
Change Change::add (String id, String type, Props p)
{
    Change c;
    c.kind = Kind::add; c.id = std::move (id); c.type = std::move (type); c.props = std::move (p);
    return c;
}

Change Change::set (String id, Props p)
{
    Change c;
    c.id = std::move (id); c.props = std::move (p);
    return c;
}

Change Change::del (String id)
{
    Change c;
    c.kind = Kind::del; c.id = std::move (id);
    return c;
}

var Change::toVar() const
{
    auto* o = new juce::DynamicObject();
    var result (o);
    o->setProperty ("k", kind == Kind::add ? "add" : kind == Kind::set ? "set" : "del");
    o->setProperty ("id", id);

    if (kind == Kind::add)
    {
        o->setProperty ("type", type);
        if (author.isNotEmpty())
            o->setProperty ("by", author);
    }

    if (kind != Kind::del)
        o->setProperty ("p", propsToVar (props));

    return result;
}

bool Change::fromVar (const var& v, Change& c)
{
    const auto k = v["k"].toString();
    c = {};
    c.id = v["id"].toString();

    if (! isValidId (c.id))
        return false;

    if (k == "del")         { c.kind = Kind::del; return true; }

    c.props = propsFromVar (v["p"]);

    if (k == "set")         { c.kind = Kind::set; return true; }
    if (k != "add")         return false;

    c.kind = Kind::add;
    c.type = v["type"].toString();
    c.author = v["by"].toString().substring (0, maxTextLength);
    return true;
}

var Transaction::toVar() const
{
    juce::Array<var> list;
    for (auto& c : changes)
        list.add (c.toVar());

    auto* o = new juce::DynamicObject();
    o->setProperty ("uid", uid);
    o->setProperty ("author", author);
    o->setProperty ("base", base);
    o->setProperty ("seq", seq);
    o->setProperty ("changes", list);
    return o;
}

bool Transaction::fromVar (const var& v, Transaction& t)
{
    t = {};
    t.uid = v["uid"].toString();
    t.author = v["author"].toString().substring (0, maxTextLength);

    t.base = v["base"];
    t.seq = v["seq"];

    if (! isValidId (t.uid) || ! v["changes"].isArray())
        return false;

    for (auto& cv : *v["changes"].getArray())
    {
        Change c;
        if (! Change::fromVar (cv, c))
            return false;
        t.changes.push_back (std::move (c));
    }
    return true;
}

//==============================================================================
Document::Document()
{
    Entity p;
    p.id = projectId;
    p.type = "project";
    normalise (p.type, p.props, true);
    entities[p.id] = p;

    Entity m;
    m.id = masterId;
    m.type = "track";
    m.props = { { "name", "Master" }, { "kind", "master" } };
    normalise (m.type, m.props, true);
    entities[m.id] = m;
}

const Entity* Document::find (const String& id) const
{
    auto i = entities.find (id);
    return i == entities.end() ? nullptr : &i->second;
}

std::vector<const Entity*> Document::childrenOf (const String& parentId) const
{
    std::vector<const Entity*> out;
    if (auto i = children.find (parentId); i != children.end())
        for (auto& id : i->second)
            out.push_back (&entities.at (id));
    return out;
}

static std::vector<const Entity*> inOrder (std::vector<const Entity*> v)
{
    std::sort (v.begin(), v.end(), [] (auto* a, auto* b)
    {
        const auto x = a->num ("order"), y = b->num ("order");
        return x < y || (x == y && a->id < b->id);
    });
    return v;
}

std::vector<const Entity*> Document::tracksAndMaster() const
{
    auto v = tracks();
    v.push_back (&master());
    return v;
}

std::vector<const Entity*> Document::tracks() const
{
    std::vector<const Entity*> out;
    for (auto& [id, e] : entities)
        if (e.type == "track" && id != masterId)
            out.push_back (&e);
    return inOrder (std::move (out));
}

std::vector<const Entity*> Document::tempoPoints() const
{
    std::vector<const Entity*> out;
    for (auto& [id, e] : entities)
        if (e.type == "tempo")
            out.push_back (&e);
    // by id where two stand on one beat, so that it is the same everywhere
    std::stable_sort (out.begin(), out.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    return out;
}

void Document::readTempo()
{
    std::vector<TempoMap::Point> points;
    for (auto* p : tempoPoints())
        points.push_back ({ p->num ("start"), p->num ("bpm"), p->flag ("hold") });
    tempoMap.set (project().num ("bpm"), points);
    const auto marks = tempoMarkers();
    if (marks.empty())
        return;

    // At a marker the curve jumps, and it stays there until its next point
    std::vector<TempoMap::Point> all;
    if (points.empty() || points.front().beat > marks.front()->num ("start"))
        all.push_back ({ 0, tempoMap.bpmAt (0), true });
    size_t next = 0;
    for (auto* m : marks)
    {
        const auto beat = m->num ("start");
        for (; next < points.size() && points[next].beat <= beat; ++next)
            all.push_back (points[next]);
        if (! all.empty() && ! all.back().hold && all.back().beat < beat)
            all.push_back ({ beat, tempoMap.bpmAt (beat), true });
        all.push_back ({ beat, m->num ("bpm"), true });
    }
    for (; next < points.size(); ++next)
        all.push_back (points[next]);
    tempoMap.set (project().num ("bpm"), all);
}

std::vector<const Entity*> Document::tempoMarkers() const
{
    std::vector<const Entity*> out;
    for (auto& [id, e] : entities)
        if (e.type == "marker" && e.num ("bpm") >= 20)
            out.push_back (&e);
    std::stable_sort (out.begin(), out.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    return out;
}

bool holdsAudio (const Entity& t)
{
    return t.type == "track" && (t.str ("kind") == "audio" || (t.str ("kind") == "midi" && t.num ("pad") >= 0));
}

void Document::readDrawn()
{
    drawn.clear();
    std::vector<const Entity*> all;
    for (auto& [id, e] : entities)
        if (e.type == "stroke")
            all.push_back (&e);
    std::map<String, String> text;
    for (auto* e : inOrder (std::move (all)))
    {
        drawn[e->str ("file")].ids.push_back (e->id);
        text[e->str ("file")] << "|" << String ((juce::int64) e->num ("at")) << "|" << e->str ("channel") << "|" << e->str ("samples");
    }
    for (auto& [file, d] : drawn)
        d.sound = "drawn-" + juce::SHA256 ((file + text[file]).toUTF8()).toHexString().substring (0, 40) + ".wav";
}

std::vector<const Entity*> Document::playlistsOf (const String& trackId) const
{
    return childrenOfType (trackId, "playlist");
}

std::vector<const Entity*> Document::insertsOf (const String& trackId) const
{
    return childrenOfType (trackId, "insert");
}

std::vector<const Entity*> Document::childrenOfType (const String& parentId, const char* type) const
{
    auto v = childrenOf (parentId);
    v.erase (std::remove_if (v.begin(), v.end(), [&] (auto* e) { return e->type != type; }), v.end());
    return inOrder (std::move (v));
}

const Entity* Document::activePlaylist (const String& trackId) const
{
    auto* t = find (trackId);
    return t == nullptr || ! holdsAudio (*t) ? nullptr : heardPlaylist (trackId);
}

const Entity* Document::heardPlaylist (const String& trackId) const
{
    auto all = playlistsOf (trackId);
    if (all.empty())
        return nullptr;

    const auto wanted = find (trackId)->str ("playlist");
    for (auto* p : all)
        if (p->id == wanted)
            return p;
    return all.front();     // the chosen one was deleted by somebody
}

bool Document::isValidFileName (const String& name)
{
    const auto hash = name.upToFirstOccurrenceOf (".", false, false);
    const auto ext = name.fromFirstOccurrenceOf (".", false, false);
    return hash.length() == 64 && hash.containsOnly ("0123456789abcdef")
        && (ext == "wav" || ext == "aiff" || ext == "flac" || ext == "ogg" || ext == "state");
}

bool Document::isValidSharedFile (const String& name)
{
    static const juce::StringArray others { "png", "jpg", "jpeg", "gif", "webp", "bmp", "heic", "mp4", "mov", "m4v", "mkv", "webm", "avi", "mp3", "m4a", "mid", "pdf", "txt", "zip", "rpp", "als", "song", "ptx", "aaf" };
    const auto ext = name.fromFirstOccurrenceOf (".", false, false);
    return isValidFileName (name) || (others.contains (ext) && isValidFileName (name.upToFirstOccurrenceOf (".", true, false) + "wav"));
}

bool Document::normalise (const String& type, Props& props, bool fillDefaults)
{
    auto* schema = schemaFor (type);
    if (schema == nullptr)
        return false;

    Props clean;
    for (auto& f : schema->fields)
    {
        auto i = props.find (f.name);
        const bool given = i != props.end();

        if (! given && ! fillDefaults)
            continue;

        switch (f.kind)
        {
            case ValueKind::number:   clean[f.name] = canonical (given ? (double) i->second : f.initial, f); break;
            case ValueKind::boolean:  clean[f.name] = given ? (bool) i->second : f.initial != 0; break;
            case ValueKind::parentId: clean[f.name] = given ? i->second.toString() : String(); break;

            case ValueKind::text:
                clean[f.name] = given ? i->second.toString().substring (0, maxTextLength) : String (f.initialText);
                break;

            case ValueKind::pins:     clean[f.name] = given ? warp::toText (warp::parse (i->second.toString())) : String(); break;

            case ValueKind::samples:  clean[f.name] = given ? draw::toText (draw::parse (i->second.toString())) : String(); break;

            case ValueKind::fileName:
                if (given && (i->second.toString().isEmpty() || isValidFileName (i->second.toString())))
                    clean[f.name] = i->second.toString();
                else if (fillDefaults)
                    clean[f.name] = String();
                break;
        }
    }
    props = std::move (clean);
    return true;
}

bool Document::parentIsValid (const String& type, const String& parent) const
{
    auto* schema = schemaFor (type);
    auto* p = find (parent);

    if (schema == nullptr || schema->parentType == nullptr || p == nullptr || ! juce::StringArray::fromTokens (schema->parentType, "|", {}).contains (p->type))
        return false;

    if (type == "insert" || type == "point" || type == "lane")
        return true;
    if (type == "send")
        return parent != masterId;
    if (p->type == "playlist")
    {
        auto& t = *find (p->parent());
        return type == (holdsAudio (t) ? "audio" : "midi") && ! p->flag ("live");
    }
    return p->type != "track" || p->str ("kind") == "midi" || (type == "playlist" && p->str ("kind") == "audio");
}

void Document::collect (const String& id, std::vector<String>& out) const
{
    out.push_back (id);
    if (auto i = children.find (id); i != children.end())
        for (auto& c : i->second)
            collect (c, out);
}

void Document::erase (const String& id)
{
    auto i = entities.find (id);
    if (i == entities.end())
        return;

    if (auto p = children.find (i->second.parent()); p != children.end())
    {
        p->second.erase (id);
        if (p->second.empty())
            children.erase (p);
    }
    entities.erase (i);
}

Change Document::settled (const Change& c) const
{
    // Two people may touch the same knob of a plugin for the first time at once.
    // For the second one it is an ordinary change of value.
    if (auto* e = c.kind == Change::Kind::add && (c.type == "param" || c.type == "lane") ? find (c.id) : nullptr; e != nullptr && e->type == c.type)
        for (auto* key : { "value", "mute" })
            if (auto v = c.props.find (key); v != c.props.end())
                return Change::set (c.id, { { key, v->second } });
    return c;
}

std::set<String> Document::apply (const Transaction& t)
{
    std::set<String> touched;
    bool otherTempo = false, otherStrokes = false;

    for (auto& original : t.changes)
    {
        const auto c = settled (original);
        if (const auto e = entities.find (c.id); c.type == "tempo" || c.type == "marker" || (e != entities.end() && (e->second.type == "tempo" || e->second.type == "marker" || c.id == projectId)))
            otherTempo = true;
        if (const auto e = entities.find (c.id); c.type == "stroke" || (e != entities.end() && e->second.type == "stroke"))
            otherStrokes = true;
        if (c.kind == Change::Kind::add)
        {
            if (c.type == "project" || ! isValidId (c.id) || entities.count (c.id) != 0)
                continue;

            Entity e;
            e.id = c.id;
            e.type = c.type;
            e.author = c.author.isNotEmpty() ? c.author : t.author;
            e.props = c.props;

            if (! normalise (e.type, e.props, true))
                continue;

            if (e.type == "track")
            {
                if (! juce::StringArray { "midi", "aux", "folder", "remote" }.contains (e.str ("kind")))
                    e.props["kind"] = "audio";
                // a number is used up by the track that takes its colour; one that comes back or is a copy has its colour already
                if (const auto number = nextTrackNumber (*this); e.num ("colour") == trackColour (number))
                    entities.at (projectId).props["tracksMade"] = (double) (number + 1);
            }
            else if (hasParent (e.type) && ! parentIsValid (e.type, e.parent()))
            {
                continue;
            }

            if (hasParent (e.type))
                children[e.parent()].insert (e.id);

            touched.insert (e.id);
            entities[e.id] = std::move (e);
        }
        else if (c.kind == Change::Kind::set)
        {
            auto i = entities.find (c.id);
            if (i == entities.end())
                continue;

            auto& e = i->second;
            auto props = c.props;
            props.erase ("kind");       // a track never changes kind
            normalise (e.type, props, false);

            if (auto p = props.find ("parent"); p != props.end())
            {
                const auto newParent = p->second.toString();

                if (newParent == e.parent() || ! parentIsValid (e.type, newParent))
                {
                    props.erase (p);
                }
                else
                {
                    auto old = children.find (e.parent());
                    old->second.erase (e.id);
                    if (old->second.empty())
                        children.erase (old);
                    children[newParent].insert (e.id);
                }
            }

            for (auto& [k, v] : props)
                e.props[k] = v;

            if (! props.empty())
                touched.insert (e.id);
        }
        else if (c.id != projectId && c.id != masterId && entities.count (c.id) != 0)
        {
            std::vector<String> ids;
            collect (c.id, ids);

            for (auto id = ids.rbegin(); id != ids.rend(); ++id)
            {
                erase (*id);
                touched.insert (*id);
            }
        }
    }
    if (otherTempo)
        readTempo();
    if (otherStrokes)
        readDrawn();
    return touched;
}

Changes Document::inverseOf (const Transaction& t) const
{
    // Nothing but new things: they only have to go again. Large imports are like that
    {
        std::set<String> ids;
        if (std::all_of (t.changes.begin(), t.changes.end(), [&] (auto& c) { return c.kind == Change::Kind::add && find (c.id) == nullptr && ids.insert (c.id).second; }))
        {
            Changes out;
            for (auto c = t.changes.rbegin(); c != t.changes.rend(); ++c)
                out.push_back (Change::del (c->id));
            return out;
        }
    }

    // Replays on a scratch copy, so later changes may depend on earlier ones.
    auto scratch = *this;
    std::vector<Changes> steps;

    for (auto& original : t.changes)
    {
        const auto c = scratch.settled (original);
        Changes undo;
        auto* before = scratch.find (c.id);

        if (c.kind == Change::Kind::add && before == nullptr)
        {
            undo.push_back (Change::del (c.id));
        }
        else if (c.kind == Change::Kind::set && before != nullptr)
        {
            Props old;
            for (auto& [k, v] : c.props)
                if (auto i = before->props.find (k); i != before->props.end())
                    old[k] = i->second;
            undo.push_back (Change::set (c.id, old));
        }
        else if (c.kind == Change::Kind::del && before != nullptr && c.id != projectId && c.id != masterId)
        {
            std::vector<String> ids;
            scratch.collect (c.id, ids);        // parents come first
            for (auto& id : ids)
            {
                auto& e = scratch.entities.at (id);
                auto restore = Change::add (id, e.type, e.props);
                restore.author = e.author;
                undo.push_back (restore);
            }
        }

        scratch.apply ({ t.uid, t.author, { c } });
        steps.push_back (std::move (undo));
    }

    Changes out;
    for (auto s = steps.rbegin(); s != steps.rend(); ++s)
        out.insert (out.end(), s->begin(), s->end());
    return out;
}

/** Parents before children. */
static const std::vector<const char*>& typesInOrder()
{
    static const std::vector<const char*> all { "project", "track", "group", "marker", "tempo", "stroke", "playlist", "audio", "midi", "note", "cc", "noteName", "insert", "layer", "param", "send", "point", "lane" };
    return all;
}

Changes Document::changesTo (const Document& other) const
{
    Changes out;
    auto scratch = *this;
    const auto put = [&] (Change c)
    {
        scratch.apply ({ {}, {}, { c } });
        out.push_back (std::move (c));
    };
    for (auto& [id, e] : entities)
        if (other.find (id) == nullptr && scratch.find (id) != nullptr)         // with a parent its children go too
            put (Change::del (id));
    for (auto* type : typesInOrder())
        for (auto& [id, e] : other.entities)
            if (e.type == type && scratch.find (id) == nullptr)
            {
                auto c = Change::add (id, e.type, e.props);
                c.author = e.author;
                put (std::move (c));
            }
    // also what could not be said before everything was there, such as an output to a track that came later
    for (auto& [id, e] : other.entities)
        if (auto* now = scratch.find (id))
        {
            Props different;
            for (auto& [key, value] : e.props)
                if (const auto i = now->props.find (key); i == now->props.end() || i->second != value)
                    different[key] = value;
            if (! different.empty())
                put (Change::set (id, different));
        }
    return out;
}

//==============================================================================
var Document::toVar() const
{
    juce::Array<var> list;
    for (auto& [id, e] : entities)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("id", e.id);
        o->setProperty ("type", e.type);
        o->setProperty ("by", e.author);
        o->setProperty ("p", propsToVar (e.props));
        list.add (o);
    }
    return list;
}

bool Document::fromVar (const var& v, Document& d)
{
    if (! v.isArray())
        return false;

    d = Document();

    for (auto* pass : typesInOrder())
    {
        for (auto& ev : *v.getArray())
        {
            if (ev["type"].toString() != pass)
                continue;

            const auto id = ev["id"].toString();
            auto c = id == projectId || id == masterId ? Change::set (id, propsFromVar (ev["p"]))
                                                      : Change::add (ev["id"].toString(), pass, propsFromVar (ev["p"]));
            c.author = ev["by"].toString();
            d.apply ({ {}, {}, { c } });
        }
    }
    return true;
}

String Document::fingerprint (const std::set<String>& without) const
{
    juce::MemoryOutputStream out;
    for (auto& [id, e] : entities)
    {
        out << id << ' ' << e.type << ' ' << e.author;
        for (auto& [k, v] : e.props)
        {
            if (without.count (k) != 0)
                continue;
            out << ' ' << k << '=';
            if (v.isDouble())   out << (juce::int64) std::llround ((double) v * 1.0e6);
            else                out << v.toString().quoted();
        }
        out << '\n';
    }
    return out.toUTF8();
}

int trackShade (int base, int shade)
{
    const auto c = trackPalette[(size_t) (juce::jmax (0, base) % numTrackColours)];
    // the wave in a clip is nearly black: even the darkest one has to stand out from it
    constexpr double light[] { 0, 0.5, 0.26, 0, 0, 0, 0 }, part[] { 1, 1, 1, 0.87, 0.75, 0.64, 0.54 };
    const auto n = (size_t) juce::jlimit (0, numTrackShades, shade);
    int out = 0;
    for (int at : { 16, 8, 0 })
    {
        const auto v = ((c >> at) & 255) * part[n];
        out |= juce::roundToInt (v + (255 - v) * light[n]) << at;
    }
    return out;
}

double trackColour (int number)
{
    const auto n = juce::jmax (0, number) % (numTrackColours * (1 + numTrackShades));
    return anyColour + trackShade (n % numTrackColours, n / numTrackColours);
}

int nextTrackNumber (const Document& d)
{
    const auto made = (int) d.project().num ("tracksMade");
    return made >= 0 ? made : (int) d.tracks().size();
}
} // namespace nd
