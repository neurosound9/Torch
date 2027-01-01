#include "Freeze.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd::freeze
{
namespace
{
Document reduced (const Document& d, const String& trackId, bool withPlugins)
{
    Document out;
    auto* track = d.find (trackId);
    if (track == nullptr || track->type != "track")
        return out;

    Changes all { Change::set (Document::projectId, { { "bpm", d.project().num ("bpm") } }) };
    const auto add = [&] (const Entity& e, Props props)
    {
        auto c = Change::add (e.id, e.type, std::move (props));
        c.author = e.author;
        all.push_back (std::move (c));
    };
    for (auto* p : d.tempoPoints())
        add (*p, p->props);
    for (auto* m : d.tempoMarkers())
        add (*m, { { "start", m->num ("start") }, { "bpm", m->num ("bpm") } });
    add (*track, { { "kind", track->str ("kind") }, { "playlist", track->str ("playlist") } });

    const auto* active = d.activePlaylist (trackId);
    std::vector<String> parents { trackId };
    while (! parents.empty())
    {
        const auto parent = parents.back();
        parents.pop_back();
        for (auto* e : d.childrenOf (parent))
        {
            if ((e->type == "playlist" && e != active)
                || ((e->type == "point" || e->type == "lane") && parent == trackId)            // volume and pan
                || e->type == "send" || e->type == "noteName"
                || (e->type == "insert" && ! withPlugins))
                continue;
            auto props = e->props;
            for (auto* key : { "name", "colour", "was", "wasLength" })
                props.erase (key);
            add (*e, std::move (props));
            parents.push_back (e->id);
        }
    }
    // what was drawn in the files that are heard
    std::set<String> files;
    for (auto& c : all)
        if (c.type == "audio")
            files.insert (c.props["file"].toString());
    for (auto& f : files)
        if (auto* drawn = d.drawnIn (f))
            for (auto& id : drawn->ids)
                add (*d.find (id), d.find (id)->props);
    out.apply ({ "freeze", {}, all });
    return out;
}

String digest (const Document& d)
{
    // these came later than the first projects with frozen tracks, and nobody hears them
    std::set<String> newer { "retrig", "of", "full", "inactive", "multiRec", "tracksMade", "listenAt", "rack", "pad", "padKey", "choke", "repeat", "repeatStep", "from", "catch", "live", "title" };
    // these are heard, but only where somebody has set them
    const std::set<String> heard { "keyFrom", "sample", "side", "p8", "p9", "p10", "p11", "p12", "p13", "p14", "p15", "p16", "loopTempo", "tempoMarks", "layerMute", "layerSolo", "layerPlay" };
    newer.insert (heard.begin(), heard.end());
    auto text = d.fingerprint (newer);
    for (auto& [id, e] : d.all())
        for (auto& key : heard)
            if (const auto p = e.props.find (key); p != e.props.end() && (p->second.isString() ? p->second.toString().isNotEmpty() : (double) p->second != (key == "p15" || key == "p16" ? 0.5 : 0.0)))
                text << id << ' ' << key << '=' << (p->second.isString() ? p->second.toString() : String (std::llround ((double) p->second * 1.0e6))) << '\n';
    return juce::SHA256 (text.toRawUTF8(), text.getNumBytesAsUTF8()).toHexString().substring (0, 32);
}
}

Document only (const Document& d, const String& id)         { return reduced (d, id, true); }
String clipsKey (const Document& d, const String& id)       { return digest (reduced (d, id, false)); }
String soundKey (const Document& d, const String& id)       { return digest (reduced (d, id, true)); }

String frozenTrackOf (const Document& d, const Changes& changes)
{
    for (auto& c : changes)
    {
        auto* e = d.find (c.id);
        if (e != nullptr && e->type == "track")
        {
            if (c.kind == Change::Kind::set && c.props.count ("playlist") != 0 && e->flag ("freeze"))
                return e->id;
            continue;               // its name, volume and so on; and it may be deleted
        }
        const auto type = e != nullptr ? e->type : c.type;
        if (type == "send" || type == "project" || type == "marker")
            continue;
        if (c.kind == Change::Kind::set && std::all_of (c.props.begin(), c.props.end(), [] (auto& p) { return p.first == "name" || p.first == "colour"; }))
            continue;
        // where it is, and where it goes
        for (auto parent : { e != nullptr ? e->parent() : String(), c.props.count ("parent") != 0 ? c.props.at ("parent").toString() : String() })
        {
            const auto direct = parent;
            String playlist;
            for (auto* p = d.find (parent); p != nullptr; p = d.find (p->parent()))
            {
                if (p->type == "playlist")
                    playlist = p->id;
                if (p->type != "track")
                    continue;
                const auto* active = d.activePlaylist (p->id);
                const bool unheard = (playlist.isNotEmpty() && (active == nullptr || active->id != playlist)) || type == "playlist" || ((type == "point" || type == "lane") && direct == p->id);
                if (p->flag ("freeze") && ! unheard)
                    return p->id;
                break;
            }
        }
    }
    return {};
}

Change result (const Document& d, const String& id, const String& file, double seconds)
{
    return Change::set (id, { { "frozen", file }, { "frozenLength", seconds }, { "frozenClips", clipsKey (d, id) }, { "frozenSound", soundKey (d, id) } });
}
} // namespace nd::freeze
