#include "Actions.h"
#include "Automation.h"
#include "Edits.h"
#include "Effects.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace nd::actions
{
namespace
{
String decibels (double v)      { return v <= -60 ? String ("off") : (v > 0 ? "+" : "") + String (v, 1) + " dB"; }
String percent (double v)       { return String (juce::roundToInt (v * 100)) + "%"; }
String quoted (const String& s) { return s.isEmpty() ? String ("without a name") : "\"" + s + "\""; }

/** Several things of the same kind that happen to the same sort of item. */
struct Heap
{
    String verb, noun, plural;      // "Moved", "clip", "clips"
    String subject, more;           // the only one, and what there is to say about it
    String key;
    int count = 0;
    String from, to;                // of the only one
    String by;                      // how far all of them went, as long as that is the same

    Line line() const
    {
        return count == 1 ? Line { (verb + " " + noun + " " + subject + more).trimEnd(), key, from, to }
                          : Line { verb + " " + String (count) + " " + plural + (by.isEmpty() ? String() : " by " + by), key, {}, {} };
    }
};

class Teller
{
public:
    Teller (const Document& d, const Transaction& t, const KnobNames& k) : before (d), knobNames (k)
    {
        // what comes with the same transaction has names too
        for (auto& c : t.changes)
            if (c.kind == Change::Kind::add)
                added[c.id] = &c;
        for (auto& c : t.changes)
            tell (c);
    }

    std::vector<Line> lines() const
    {
        std::vector<Line> out;
        for (auto& h : heaps)
            out.push_back (h.line());
        return out;
    }

private:
    const Document& before;
    const KnobNames& knobNames;
    std::map<String, const Change*> added;
    std::vector<Heap> heaps;
    std::set<String> counted;       // the same item only once in each heap

    String typeOf (const String& id) const
    {
        if (auto i = added.find (id); i != added.end())
            return i->second->type;
        auto* e = before.find (id);
        return e != nullptr ? e->type : String();
    }
    var valueOf (const String& id, const char* key) const
    {
        if (auto i = added.find (id); i != added.end())
        {
            auto p = i->second->props.find (key);
            return p != i->second->props.end() ? p->second : var();
        }
        auto* e = before.find (id);
        if (e == nullptr)
            return {};
        auto p = e->props.find (key);
        return p != e->props.end() ? p->second : var();
    }
    String parentOf (const String& id) const        { return valueOf (id, "parent").toString(); }

    /** "Vox" for whatever stands somewhere on that track. */
    String trackOf (String id) const
    {
        for (int i = 0; i < 6 && id.isNotEmpty(); ++i, id = parentOf (id))
            if (typeOf (id) == "track")
                return id == Document::masterId ? String ("the master") : quoted (valueOf (id, "name").toString());
        return {};
    }
    String on (const String& id) const              { const auto t = trackOf (id); return t.isEmpty() ? t : " on " + t; }
    String effectOf (const String& insert) const    { return quoted (effectName (valueOf (insert, "effect").toString())); }

    /** "bar 5, beat 2.5". */
    String place (double beat) const
    {
        const auto bar = edits::barLength (before), one = 4 / juce::jmax (1.0, before.project().num ("sigDen"));
        const auto bars = std::floor (beat / bar + 1.0e-6);
        const auto inside = juce::jmax (0.0, (beat - bars * bar) / one) + 1;
        return "bar " + String ((int) bars + 1) + (inside > 1.005 ? ", beat " + number (inside) : String());
    }
    static String number (double v)
    {
        const auto t = String (v, 2);
        return t.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    }
    static String beats (double v)              { return (v > 0 ? "+" : "") + number (v) + " beats"; }
    /** How long a clip lasts, or its fades. */
    String lasting (const String& id, double v) const   { return typeOf (id) == "audio" ? String (v, 2) + " s" : number (v) + " beats"; }

    struct Way { String from, to, by; };

    void put (const String& id, const String& verb, const String& noun, const String& subject, const String& more = {}, String plural = {}, const Way& way = {})
    {
        const auto kind = verb + "/" + noun;
        if (! counted.insert (kind + "/" + id).second)
            return;
        for (auto& h : heaps)
            if (h.verb == verb && h.noun == noun)
            {
                ++h.count;
                h.key << " " << id;
                if (h.by != way.by)
                    h.by = {};
                return;
            }
        heaps.push_back ({ verb, noun, plural.isEmpty() ? noun + "s" : plural, subject, more, kind + "/" + id, 1, way.from, way.to, way.by });
    }

    void tell (const Change& c)
    {
        const auto type = c.kind == Change::Kind::add ? c.type : typeOf (c.id);
        if (type.isEmpty())
            return;
        const auto name = quoted (valueOf (c.id, "name").toString());
        const auto has = [&c] (const char* key) { return c.props.count (key) != 0; };
        const auto now = [&c] (const char* key) { auto i = c.props.find (key); return i != c.props.end() ? i->second : var(); };
        const bool is = c.kind == Change::Kind::set;
        const String verb (c.kind == Change::Kind::add ? "Added" : "Deleted");
        const auto was = [&] (const char* key) { return (double) valueOf (c.id, key); };

        if (type == "track")
        {
            const bool folder = valueOf (c.id, "kind").toString() == "folder";
            if (! is)
                return put (c.id, verb, folder ? "folder" : "track", name);
            if (has ("name"))           put (c.id, "Renamed", "track", name, " to " + quoted (now ("name").toString()));
            if (has ("volume"))         put (c.id, "Volume of", "track", name, {}, {}, { decibels (was ("volume")), decibels (now ("volume")), {} });
            if (has ("pan"))            put (c.id, "Panorama of", "track", name, {}, {}, { panorama (was ("pan")), panorama (now ("pan")), {} });
            if (has ("inactive"))       put (c.id, now ("inactive") ? "Made inactive:" : "Made active:", "track", name);
            if (has ("mute"))           put (c.id, now ("mute") ? "Muted" : "Unmuted", "track", name);
            if (has ("phase"))          put (c.id, "Turned the phase of", "track", name);
            if (has ("colour"))         put (c.id, "Coloured", "track", name);
            if (has ("playlist"))       put (c.id, "Changed the playlist of", "track", name, ": " + quoted (valueOf (now ("playlist").toString(), "name").toString()));
            if (has ("order") || has ("folder"))    put (c.id, "Moved", "track", name);
            if (has ("output"))         put (c.id, "Changed the output of", "track", name, {}, {}, { busName (valueOf (c.id, "output").toString()), busName (now ("output").toString()), {} });
            if (has ("group"))          put (c.id, now ("group").toString().isEmpty() ? "Took out of a group:" : "Put into a group:", "track", name);
            if (has ("comment"))        put (c.id, "Wrote a comment on", "track", name);
            if (has ("freeze"))         put (c.id, now ("freeze") ? "Froze" : "Unfroze", "track", name);
            if (has ("inQuantise") || has ("inGrid") || has ("inStrength"))     put (c.id, "Changed the input quantise of", "track", name);
            return;
        }
        if (type == "audio" || type == "midi")
        {
            const String noun (type == "audio" ? "audio clip" : "MIDI clip");
            if (! is)
                return put (c.id, verb, noun, name, on (c.id) + " at " + place (c.kind == Change::Kind::add ? (double) now ("start") : was ("start")));
            const bool trims = has ("length") || has ("offset");
            const auto start = has ("start") ? (double) now ("start") : was ("start");
            if (has ("parent"))
            {
                // the clips of a MIDI track also change their holder when another playlist is heard
                const auto from = trackOf (c.id), to = trackOf (now ("parent").toString());
                if (from != to)
                    put (c.id, "Moved", noun, name, {}, {}, { from + ", " + place (was ("start")), to + ", " + place (start), {} });
            }
            else if (trims)
            {
                const auto length = has ("length") ? (double) now ("length") : was ("length");
                put (c.id, "Changed the length of", noun, name, on (c.id) + " at " + place (start), {}, { lasting (c.id, was ("length")), lasting (c.id, length), {} });
            }
            else if (has ("start"))     put (c.id, "Moved", noun, name, on (c.id), {}, { place (was ("start")), place (start), beats (start - was ("start")) });
            if (has ("name"))           put (c.id, "Renamed", noun, name, " to " + quoted (now ("name").toString()));
            if (has ("gain"))           put (c.id, "Gain of", noun, name, on (c.id), {}, { decibels (was ("gain")), decibels (now ("gain")), {} });
            if (has ("fadeIn") || has ("fadeOut") || has ("curveIn") || has ("curveOut") || has ("centreIn") || has ("centreOut"))
            {
                const auto fades = [&] (bool after)
                {
                    const auto value = [&] (const char* key) { return String (after && has (key) ? (double) now (key) : was (key), 2) + " s"; };
                    return "in " + value ("fadeIn") + ", out " + value ("fadeOut");
                };
                const auto a = fades (false), b = fades (true);
                put (c.id, "Changed the fades of", noun, name, on (c.id), {}, a == b ? Way() : Way { a, b, {} });
            }
            if (has ("muted"))          put (c.id, now ("muted") ? "Muted" : "Unmuted", noun, name, on (c.id));
            if (has ("eq"))             put (c.id, "Changed the EQ of", noun, name, on (c.id));
            if (has ("pitch"))          put (c.id, "Transposed", noun, name, on (c.id), {}, { semitones (was ("pitch")), semitones (now ("pitch")), {} });
            if (! trims && (has ("warp") || has ("pins") || has ("stretch") || has ("tempo")))
                                        put (c.id, "Warped", noun, name, on (c.id));
            if (has ("colour"))         put (c.id, "Coloured", noun, name, on (c.id));
            return;
        }
        if (type == "note" || type == "cc")
        {
            // counted by themselves, and named by their clip
            const auto clip = parentOf (c.id);
            if (added.count (clip) != 0 || (! is && deletedWith (clip)))
                return;
            const auto where = " in " + quoted (valueOf (clip, "name").toString()) + on (clip);
            if (type == "cc")
                return put (clip, "Changed", "controllers", {}, where, "controllers");
            const auto called = [] (const var& pitch) { return juce::MidiMessage::getMidiNoteName ((int) pitch, true, true, 4); };
            const auto at = [&] (double start) { return place ((double) valueOf (clip, "start") + start); };
            const auto pitch = called (valueOf (c.id, "pitch"));
            if (! is)
                return put (c.id, verb, "note", pitch, where + " at " + at (valueOf (c.id, "start")));
            if (has ("start") || has ("pitch"))
                put (c.id, "Moved", "note", pitch, where, {}, { pitch + ", " + at (was ("start")), called (has ("pitch") ? now ("pitch") : valueOf (c.id, "pitch")) + ", " + at (has ("start") ? (double) now ("start") : was ("start")), {} });
            else if (has ("length"))
                put (c.id, "Changed the length of", "note", pitch, where, {}, { beatsOf (was ("length")), beatsOf (now ("length")), {} });
            else if (has ("velocity"))
                put (c.id, "Velocity of", "note", pitch, where, {}, { String ((int) was ("velocity")), String ((int) now ("velocity")), {} });
            else
                put (c.id, "Changed", "note", pitch, where);
            return;
        }
        if (type == "insert")
        {
            if (added.count (parentOf (c.id)) != 0)
                return;
            const auto effect = effectOf (c.id);
            if (! is)
                return put (c.id, verb, "plugin", effect, on (c.id));
            if (has ("on"))             put (c.id, now ("on") ? "Switched on" : "Switched off", "plugin", effect, on (c.id));
            if (has ("effect"))         put (c.id, "Changed", "plugin", effect, " to " + quoted (effectName (now ("effect").toString())) + on (c.id));
            if (has ("parent") || has ("order"))    put (c.id, "Moved", "plugin", effect, on (has ("parent") ? now ("parent").toString() : c.id));
            for (auto& [key, value] : c.props)
                if (key.startsWithChar ('p') && key.length() > 1 && key.substring (1).containsOnly ("0123456789"))
                    put (c.id, "Turned a knob of", "plugin", effect, on (c.id) + knob (c.id, key), {}, { percent (valueOf (c.id, key.toRawUTF8())), percent (value), {} });
            if (has ("state"))          put (c.id, "Changed the settings of", "plugin", effect, on (c.id));
            return;
        }
        if (type == "layer")
        {
            const auto insert = c.kind == Change::Kind::add && c.props.count ("parent") != 0 ? now ("parent").toString() : parentOf (c.id);
            if (added.count (insert) == 0 && ! (c.kind == Change::Kind::del && deletedWith (insert)))
                put (c.id, is ? String ("Changed") : verb, "layer", quoted (valueOf (c.id, "title").toString()), on (insert));
            return;
        }
        if (type == "param")
        {
            const auto insert = c.kind == Change::Kind::add ? c.props.count ("parent") != 0 ? now ("parent").toString() : String() : parentOf (c.id);
            if (added.count (insert) == 0 && c.kind != Change::Kind::del)
            {
                const auto key = c.kind == Change::Kind::add ? now ("key").toString() : valueOf (c.id, "key").toString();
                put (insert, "Turned a knob of", "plugin", effectOf (insert), on (insert) + knob (insert, key), {}, { is ? percent (was ("value")) : String(), percent (now ("value")), {} });
            }
            return;
        }
        if (type == "send")
        {
            if (added.count (parentOf (c.id)) != 0)
                return;
            const auto to = quoted (valueOf (valueOf (c.id, "to").toString(), "name").toString());
            if (! is)
                return put (c.id, verb, "send", "to " + to, on (c.id));
            if (has ("level"))          put (c.id, "Level of", "send", "to " + to, on (c.id), {}, { decibels (was ("level")), decibels (now ("level")), {} });
            else if (has ("to"))        put (c.id, "Moved", "send", "to " + to, on (c.id), {}, { to, quoted (valueOf (now ("to").toString(), "name").toString()), {} });
            else if (has ("pre"))       put (c.id, now ("pre") ? "Before the fader now:" : "Behind the fader now:", "send", "to " + to, on (c.id));
            else                        put (c.id, has ("on") ? now ("on") ? "Switched on" : "Switched off" : "Changed", "send", "to " + to, on (c.id));
            return;
        }
        if (type == "point")
        {
            const auto of = parentOf (c.id);
            if (added.count (of) == 0 && ! (c.kind == Change::Kind::del && deletedWith (of)))
            {
                const auto key = valueOf (c.id, "key").toString();
                const auto what = typeOf (of) == "insert" ? knob (of, key) + " of " + effectOf (of) : " of " + key;
                put (of, "Changed", "automation", {}, (what + on (of)).trimStart(), "lines of automation");
            }
            return;
        }
        if (type == "lane")
        {
            const auto of = c.kind == Change::Kind::add ? now ("parent").toString() : parentOf (c.id);
            if (has ("mute") && added.count (of) == 0)
                put (c.id, now ("mute") ? "Muted" : "Unmuted", "automation", {}, "of " + (c.kind == Change::Kind::add ? now ("key") : valueOf (c.id, "key")).toString() + on (of), "lines of automation");
            return;
        }
        if (type == "playlist")
        {
            if (added.count (parentOf (c.id)) != 0 || (c.kind == Change::Kind::del && deletedWith (parentOf (c.id))))
                return;
            return put (c.id, is ? has ("name") ? String ("Renamed") : String ("Moved") : verb, "playlist", name, on (c.id));
        }
        if (type == "marker")           return put (c.id, is ? has ("name") ? String ("Renamed") : String ("Moved") : verb, "marker", is && has ("name") ? quoted (now ("name").toString()) : name, {}, {},
                                                     is && has ("start") ? Way { place (was ("start")), place (now ("start")), {} } : Way());
        if (type == "group")            return put (c.id, is ? String ("Changed") : verb, "group", name);
        if (type == "tempo")            return put ("tempo", "Changed", "the tempo curve", {}, {}, "points of the tempo curve");
        if (type == "stroke")           return put ("stroke", "Drew", "in a sound", {}, {}, "times in a sound");
        if (type == "noteName")         return put (c.id, "Renamed", "drum", quoted (now ("name").toString()), on (c.id));
        if (type == "project")
        {
            if (has ("bpm"))                            put ("bpm", "Changed", "the tempo", {}, {}, {}, { String (was ("bpm"), 2), String ((double) now ("bpm"), 2) + " BPM", {} });
            if (has ("sigNum") || has ("sigDen"))
            {
                const auto part = [&] (const char* key, bool after) { return String ((int) (after && has (key) ? (double) now (key) : was (key))); };
                put ("sig", "Changed", "the time signature", {}, {}, {}, { part ("sigNum", false) + "/" + part ("sigDen", false), part ("sigNum", true) + "/" + part ("sigDen", true), {} });
            }
            if (has ("scale") || has ("root"))          put ("scale", "Changed", "the scale", {});
        }
    }

    String busName (const String& id) const         { return id.isEmpty() ? String ("the usual one") : id == Document::masterId ? String ("the master") : quoted (valueOf (id, "name").toString()); }
    static String semitones (double v)              { return (v > 0 ? "+" : "") + number (v) + (std::abs (v) == 1 ? " semitone" : " semitones"); }
    static String beatsOf (double v)                { return number (v) + (v == 1 ? " beat" : " beats"); }
    String knob (const String& insert, const String& key) const
    {
        auto name = knobNames ? knobNames (insert, key) : String();
        if (auto* e = name.isEmpty() ? Effect::find (valueOf (insert, "effect").toString()) : nullptr)
            if (const auto i = key.substring (1).getIntValue(); key.startsWithChar ('p') && juce::isPositiveAndBelow (i, (int) e->knobs.size()))
                name = e->knobs[(size_t) i].label;
        return name.isEmpty() ? String() : ", " + name;
    }

    /** Whatever goes together with its track or clip is not worth a line of its own. */
    bool deletedWith (const String& holder) const   { return counted.count ("Deleted/track/" + holder) + counted.count ("Deleted/audio clip/" + holder) + counted.count ("Deleted/MIDI clip/" + holder) != 0; }

    static String panorama (double v)
    {
        return std::abs (v) < 0.005 ? String ("centre") : percent (std::abs (v)) + (v < 0 ? " left" : " right");
    }
};
} // namespace

std::vector<Line> describe (const Document& before, const Transaction& t, const KnobNames& knobs)     { return Teller (before, t, knobs).lines(); }

void Log::add (juce::int64 at, const String& person, const Line& line)
{
    ++changes;
    // a fader on its way is one action, also while others do something
    for (size_t i = entries.size(), looked = 0; i-- > 0 && looked < 12; ++looked)
        if (auto& e = entries[i]; e.person == person)
        {
            if (line.key.isEmpty() || e.key != line.key || at - e.at > pause)
                break;
            // from where it began, not from the step before
            const Line all { line.text, line.key, e.from, line.to };
            e.text = all.whole();
            e.at = at;
            return;
        }
    entries.push_back ({ at, person, line.whole(), line.key, line.from });
    if (entries.size() > most)
        entries.pop_front();
}
} // namespace nd::actions
