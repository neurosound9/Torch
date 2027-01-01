#include "StoredProject.h"
#include "ProjectFolder.h"
#include "Wire.h"
#include "../core/Edits.h"
#include "../core/Routing.h"
#include "../core/Draw.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
using juce::File;

juce::Result StoredProject::read (const File& file, StoredProject& out)
{
    const auto v = juce::JSON::parse (file);
    if ((int) v["version"] > protocolVersion)
        return juce::Result::fail ("This project was made with a newer TORCH");
    if (! v.isObject() || ! Document::fromVar (v["entities"], out.doc))
        return juce::Result::fail ("This is not a TORCH project, or it is damaged");
    out.file = file;

    // an older state lies one folder deeper, and what was done after it does not belong to it
    const bool older = file.getParentDirectory().getFileName() == "Backups";
    const auto root = older ? file.getParentDirectory().getParentDirectory() : file.getParentDirectory();
    if (! older)
    {
        std::set<String> known;
        if (auto* uids = v["uids"].getArray())
            for (auto& u : *uids)
                known.insert (u.toString());
        juce::StringArray lines;
        lines.addLines (root.getChildFile ("Data").getChildFile (file.getFileNameWithoutExtension() + ".journal").loadFileAsString());
        for (auto& line : lines)
        {
            Transaction t;
            if (const auto entry = line.isNotEmpty() ? juce::JSON::parse (line) : var(); entry.isObject() && Transaction::fromVar (entry, t) && known.insert (t.uid).second)
                out.doc.apply (t);
        }
    }
    out.files = ProjectFolder::filesIn (root);
    return juce::Result::ok();
}

File ownVersion::fileFor (const File& project)
{
    return project.getSiblingFile ("Backups").getChildFile (project.getFileNameWithoutExtension() + " (my version)" + ProjectFolder::extension);
}

void ownVersion::keep (const File& project, bool edited)
{
    const auto kept = fileFor (project);
    if (! edited && kept.existsAsFile() && (bool) juce::JSON::parse (kept)["edited"])
        return;
    StoredProject now;
    if (StoredProject::read (project, now).failed() || now.doc.tracks().empty())
        return;
    ProjectFolder::write (kept, now.doc, ProjectFolder::idOf (project), message ("project", { { "version", protocolVersion }, { "edited", edited } }));
}

namespace edits
{
std::set<String> filesFor (const Document& from, const std::vector<TrackWish>& wishes)
{
    std::set<String> out;
    for (auto& w : wishes)
    {
        if (w.part.clips)
            for (auto& f : filesOf (from, w.track))
                out.insert (f);
        if (w.part.plugins)
            for (auto* i : from.insertsOf (w.track))
            {
                for (auto* key : { "state", "origin", "sample" })
                    if (const auto f = i->str (key); f.isNotEmpty())
                        out.insert (f);
                for (auto* l : from.childrenOfType (i->id, "layer"))
                    if (const auto f = l->str ("sample"); f.isNotEmpty())
                        out.insert (f);
            }
    }
    return out;
}

Changes takeOver (const Document& here, const Document& from, const Wishes& wishes, const std::map<String, String>& names)
{
    Changes out;
    auto scratch = here;
    const auto also = [&] (const Changes& c)
    {
        if (c.empty())
            return;
        scratch.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    const auto called = [&] (const String& file) { const auto i = names.find (file); return i != names.end() ? i->second : file; };

    if (wishes.tempo)
    {
        Changes c;
        for (auto* p : here.tempoPoints())
            c.push_back (Change::del (p->id));
        auto& project = from.project();
        c.push_back (Change::set (Document::projectId, { { "bpm", project.num ("bpm") }, { "sigNum", project.num ("sigNum") }, { "sigDen", project.num ("sigDen") } }));
        for (auto* p : from.tempoPoints())
            c.push_back (Change::add (newId(), "tempo", p->props));
        also (c);
    }
    const auto inTime = [&] (double beat) { return secondsToBeats (scratch, beatsToSeconds (from, beat)); };

    if (wishes.markers)
    {
        Changes c;
        for (auto& [id, m] : from.all())
            if (m.type == "marker")
            {
                auto p = m.props;
                p["start"] = inTime (m.num ("start"));
                const bool there = std::any_of (here.all().begin(), here.all().end(), [&] (auto& e)
                {
                    return e.second.type == "marker" && e.second.str ("name") == m.str ("name") && std::abs (e.second.num ("start") - (double) p["start"]) < 0.01;
                });
                if (! there)
                    c.push_back (Change::add (newId(), "marker", p));
            }
        also (c);
    }

    // where the tracks will be, before anything speaks of them
    std::map<String, String> place;
    std::map<String, const TrackWish*> wished;
    for (auto& w : wishes.tracks)
    {
        auto* t = from.find (w.track);
        auto* onto = here.find (w.onto);
        if (t == nullptr || t->type != "track" || ! w.part.any() || wished.count (w.track) != 0
            || (w.onto.isNotEmpty() && (onto == nullptr || onto->type != "track" || onto->str ("kind") != t->str ("kind"))))
            continue;
        if (w.track == Document::masterId && w.onto != Document::masterId)
            continue;
        place[w.track] = w.onto.isNotEmpty() ? w.onto : newId();
        wished[w.track] = &w;
    }
    const auto busFor = [&] (const String& bus) -> String
    {
        if (bus.isEmpty() || bus == Document::masterId)
            return bus;
        if (auto i = place.find (bus); i != place.end())
            return i->second;
        auto* there = from.find (bus);
        for (auto* t : here.tracks())
            if (there != nullptr && routing::isBus (*t) && t->str ("kind") == there->str ("kind") && t->str ("name") == there->str ("name"))
                return t->id;
        return {};
    };

    std::vector<const Entity*> all;
    for (auto& p : routing::tree (from))
        all.push_back (p.track);
    all.push_back (&from.master());

    // first the tracks alone, so that everything they name is there
    auto order = here.tracks().empty() ? 0.0 : here.tracks().back()->num ("order") + 1;
    Changes tracks;
    for (auto* t : all)
    {
        const auto w = wished.find (t->id);
        if (w == wished.end() || w->second->onto.isNotEmpty())
            continue;
        Props p { { "name", t->str ("name") }, { "kind", t->str ("kind") }, { "colour", t->num ("colour") }, { "comment", t->str ("comment") }, { "order", order++ },
                  { "folder", busFor (t->str ("folder")) } };
        for (auto* key : { "drums", "inQuantise", "inGrid", "inStrength", "quality", "rack", "pad", "padKey", "choke", "repeat", "repeatStep", "catch" })
            p[key] = t->props.at (key);
        if (const auto i = place.find (t->str ("from")); i != place.end())
            p["from"] = i->second;
        tracks.push_back (Change::add (place.at (t->id), "track", p));
        if (t->str ("kind") == "audio" && ! w->second->part.clips)
        {
            const auto list = newId();
            tracks.push_back (Change::add (list, "playlist", { { "parent", place.at (t->id) }, { "name", t->str ("name") + ".01" } }));
            tracks.push_back (Change::set (place.at (t->id), { { "playlist", list } }));
        }
    }
    also (tracks);

    for (auto* t : all)
    {
        const auto w = wished.find (t->id);
        if (w == wished.end())
            continue;
        const auto& part = w->second->part;
        const auto id = place.at (t->id), kind = t->str ("kind");
        const bool existing = w->second->onto.isNotEmpty();
        const auto when = [&] (double beat) { return kind == "midi" ? beat : inTime (beat); };
        const auto takePoints = [&] (Changes& c, const String& parent, const String& newParent)
        {
            for (auto* point : from.childrenOfType (parent, "point"))
            {
                auto p = point->props;
                p["parent"] = newParent;
                p["start"] = when (point->num ("start"));
                c.push_back (Change::add (newId(), "point", p));
            }
        };
        Changes c;

        if (part.mix)
        {
            Props p;
            for (auto* key : { "volume", "pan", "mute", "phase" })
                p[key] = t->props.at (key);
            if (t->id != Document::masterId)
                if (const auto bus = busFor (t->str ("output")); bus.isNotEmpty() || ! existing)
                    p["output"] = bus;
            c.push_back (Change::set (id, p));
            if (existing)
                for (auto* s : scratch.childrenOfType (id, "send"))
                    c.push_back (Change::del (s->id));
        }
        if (part.automation && existing)
            for (auto* point : scratch.childrenOfType (id, "point"))
                c.push_back (Change::del (point->id));
        also (c);
        c.clear();

        if (part.mix)
            for (auto* s : from.childrenOfType (t->id, "send"))
                if (const auto bus = busFor (s->str ("to")); bus.isNotEmpty())
                {
                    String send;
                    auto add = addSend (scratch, id, bus, &send);
                    if (add.empty())
                        continue;
                    for (auto* key : { "level", "pre", "on" })
                        add.front().props[key] = s->props.at (key);
                    if (part.automation)
                        takePoints (add, s->id, send);
                    also (add);
                }
        if (part.automation)
            takePoints (c, t->id, id);

        if (part.plugins)
        {
            if (existing)
                for (auto* i : scratch.insertsOf (id))
                    c.push_back (Change::del (i->id));
            for (auto* i : from.insertsOf (t->id))
            {
                const auto insert = newId();
                auto p = i->props;
                p["parent"] = id;
                for (auto* key : { "state", "origin", "sample" })
                    p[key] = called (i->str (key));
                if (const auto key = place.find (i->str ("keyFrom")); key != place.end())
                    p["keyFrom"] = key->second;
                else if (scratch.find (i->str ("keyFrom")) == nullptr)
                    p.erase ("keyFrom");
                c.push_back (Change::add (insert, "insert", p));
                for (auto* knob : from.childrenOfType (i->id, "param"))
                    c.push_back (Change::add (insert + "-" + knob->str ("key"), "param", { { "parent", insert }, { "key", knob->str ("key") }, { "value", knob->num ("value") } }));
                for (auto* layer : from.childrenOfType (i->id, "layer"))
                {
                    auto lp = layer->props;
                    lp["parent"] = insert;
                    lp["sample"] = called (layer->str ("sample"));
                    c.push_back (Change::add (newId(), "layer", lp));
                }
                if (part.automation)
                    takePoints (c, i->id, insert);
            }
        }

        if (part.clips && holdsAudio (*t))
        {
            for (auto* l : from.playlistsOf (t->id))
            {
                const auto list = newId();
                c.push_back (Change::add (list, "playlist", { { "parent", id }, { "name", l->str ("name") }, { "live", l->flag ("live") }, { "order", l->num ("order") + (existing ? 1000 : 0) } }));
                if (l->id == t->str ("playlist"))
                    c.push_back (Change::set (id, { { "playlist", list } }));
                for (auto* clip : from.childrenOfType (l->id, "audio"))
                {
                    auto p = clip->props;
                    p["parent"] = list;
                    p["file"] = called (clip->str ("file"));
                    p["start"] = clip->flag ("warp") ? clip->num ("start") : inTime (clip->num ("start"));
                    c.push_back (Change::add (newId(), "audio", p));
                }
            }
            // what was drawn into the sound. If this file has been drawn in here as well, that counts
            for (auto& file : filesOf (from, t->id))
                if (auto* drawn = from.drawnIn (file); drawn != nullptr && scratch.drawnIn (called (file)) == nullptr)
                {
                    Changes strokes;
                    for (auto& stroke : drawn->ids)
                    {
                        auto p = from.find (stroke)->props;
                        p["file"] = called (file);
                        strokes.push_back (Change::add (newId(), "stroke", p));
                    }
                    also (strokes);
                }
        }
        if (part.clips && kind == "midi" && ! holdsAudio (*t))
        {
            also (c);
            c.clear();
            const auto copyTo = [&] (const Entity& clip, const String& parent)
            {
                const auto fresh = newId();
                auto p = clip.props;
                p["parent"] = parent;
                Changes one { Change::add (fresh, "midi", p) };
                std::map<String, String> ids;
                for (auto* n : from.childrenOf (clip.id))
                    ids[n->id] = newId();
                for (auto* n : from.childrenOf (clip.id))
                {
                    auto np = n->props;
                    np["parent"] = fresh;
                    if (const auto source = ids.find (n->str ("of")); source != ids.end())
                        np["of"] = source->second;
                    one.push_back (Change::add (ids[n->id], n->type, np));
                }
                also (one);
            };
            for (auto* l : from.playlistsOf (t->id))
            {
                const auto list = newId();
                also ({ Change::add (list, "playlist", { { "parent", id }, { "name", l->str ("name") }, { "order", l->num ("order") + (existing ? 1000 : 0) } }) });
                for (auto* clip : from.childrenOfType (l->id, "midi"))
                    copyTo (*clip, list);
            }
            for (auto* clip : from.childrenOfType (t->id, "midi"))
            {
                if (existing)
                    also (clearLane (scratch, id, { beatsToSeconds (scratch, clip->num ("start")), beatsToSeconds (scratch, clip->num ("start") + clip->num ("length")) }));
                copyTo (*clip, id);
            }
            if (! existing)
                for (auto* n : from.childrenOfType (t->id, "noteName"))
                {
                    auto p = n->props;
                    p["parent"] = id;
                    c.push_back (Change::add (newId(), "noteName", p));
                }
        }
        also (c);
    }
    return out;
}
} // namespace edits
} // namespace nd
