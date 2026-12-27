#include "ProjectImport.h"

/** Songs of Studio One and Fender Studio Pro: a zip with XML, notes in binary JSON, and presets of the plugins.

    Song/song.xml has the tracks and what lies on them, Song/mediapool.xml the files behind the clips, and
    Devices/audiomixer.xml the channels. An instrument track plays into a channel of its own.
    A track is stretched along with the song if its "tempoFollow" is 2.
*/
namespace nd
{
using juce::File;
using juce::StringArray;
using juce::XmlElement;

namespace
{
using Item = ImportedProject::Item;

/** The child with this x:id. */
const XmlElement* part (const XmlElement* e, const char* id)
{
    if (e != nullptr)
        for (auto* c : e->getChildIterator())
            if (c->compareAttribute ("x:id", id))
                return c;
    return nullptr;
}

String uid (const XmlElement* e, const char* id)
{
    auto* u = part (e, id);
    return u != nullptr ? u->getStringAttribute ("uid") : String();
}

/** "{A-B-...}/Input" -> "{A-B-...}" */
String target (const XmlElement* e, const char* connection)
{
    auto* c = part (e, connection);
    return c != nullptr ? c->getStringAttribute ("objectID").upToFirstOccurrenceOf ("/", false, false) : String();
}

double number (const XmlElement* e, const char* name, double otherwise = 0)
{
    const auto v = e != nullptr ? e->getDoubleAttribute (name, otherwise) : otherwise;
    return std::isfinite (v) ? v : otherwise;
}

/** The binary JSON of notes and automation: a mark for the type, then the value, everything with the high byte first. */
struct Binary
{
    juce::MemoryInputStream in;
    explicit Binary (const juce::MemoryBlock& m) : in (m, false) {}

    juce::var number (char type)
    {
        switch (type)
        {
            case 'i': return (int) (signed char) in.readByte();
            case 'U': return (int) (juce::uint8) in.readByte();
            case 'I': return (int) in.readShortBigEndian();
            case 'l': return in.readIntBigEndian();
            case 'L': return in.readInt64BigEndian();
            case 'd': return (double) in.readFloatBigEndian();
            case 'D': return in.readDoubleBigEndian();
            default:  return {};
        }
    }
    String string()
    {
        const auto length = (int) number ((char) in.readByte());
        juce::MemoryBlock m;
        if (length > 0 && length <= in.getNumBytesRemaining())
            in.readIntoMemoryBlock (m, length);
        return m.toString();
    }
    juce::var value (int depth = 0)
    {
        if (in.isExhausted() || depth > 40)
            return {};
        const auto type = (char) in.readByte();
        if (type == 'S') return string();
        if (type == 'C') return String::charToString ((juce::juce_wchar) (juce::uint8) in.readByte());
        if (type == 'T') return true;
        if (type == 'F') return false;
        if (type == '[')
        {
            juce::Array<juce::var> list;
            while (! in.isExhausted() && ! ends (']'))
                list.add (value (depth + 1));
            return list;
        }
        if (type == '{')
        {
            auto* o = new juce::DynamicObject();
            juce::var keep (o);
            while (! in.isExhausted() && ! ends ('}'))
            {
                const auto name = string();
                auto v = value (depth + 1);
                if (name.isNotEmpty())
                    o->setProperty (name, v);
            }
            return keep;
        }
        return number (type);
    }
    bool ends (char mark)
    {
        const auto at = in.getPosition();
        if ((char) in.readByte() == mark)
            return true;
        in.setPosition (at);
        return false;
    }
};

struct Reader
{
    ImportedProject& p;
    juce::ZipFile zip;
    importing::Finder finder;
    TempoMap tempo;

    struct Sound
    {
        File file;
        String wanted;
        double beat = 0;            ///< seconds of a beat, 0: not known
        bool changes = false;
    };
    std::map<String, Sound> sounds;             ///< by the clip's id
    std::map<String, String> performances;      ///< notes: name in the zip
    std::map<String, const XmlElement*> channels, instruments, musicChannels;
    std::vector<String> order;              ///< of the channels in the mixer
    std::map<String, int> tracksOfChannel;      ///< which track shows this channel
    std::set<String> outputs, played;
    std::vector<String> channelOf;              ///< by track

    Reader (const File& f, ImportedProject& project) : p (project), zip (f), finder (f.getParentDirectory(), { "Media", "Bounces", "Audio" }) {}

    juce::MemoryBlock load (const String& name)
    {
        juce::MemoryBlock m;
        if (const auto i = zip.getIndexOfFileName (name); i >= 0)
            if (const std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (i)); in != nullptr)
                in->readIntoMemoryBlock (m);
        return m;
    }
    std::unique_ptr<XmlElement> xml (const String& name)
    {
        const auto m = load (name);
        return juce::parseXML (String::createStringFromData (m.getData(), (int) m.getSize()));
    }
    static String insideOf (const XmlElement* url)     { return url != nullptr ? url->getStringAttribute ("url").fromFirstOccurrenceOf ("media:///", false, false) : String(); }

    //==========================================================================
    void readPool (const XmlElement& pool)
    {
        for (auto* c : pool.getChildIterator())
        {
            if (c->hasTagName ("AudioClip"))
            {
                Sound s;
                const auto* path = part (c, "path");
                s.wanted = path != nullptr ? path->getStringAttribute ("url") : String();
                if (s.wanted.startsWith ("file://"))
                {
                    // file:///J:/Songs/x.wav, or file:///Users/me/x.wav
                    auto name = s.wanted.substring (7);
                    if (name.length() > 2 && name[2] == ':')
                        name = name.substring (1);
                    s.file = finder.find (name);
                    if (s.file == File())
                        s.file = finder.find (juce::URL::removeEscapeChars (name));
                    s.wanted = name;
                }
                else if (s.wanted.startsWith ("media:///"))
                {
                    s.wanted = insideOf (path);
                    s.file = finder.find (s.wanted);
                }
                if (auto* map = part (c, "tempoMap"))
                    for (auto* m : map->getChildWithTagNameIterator ("AudioTempoMapSegment"))
                        if (const auto beat = number (m, "tempo"); beat > 0)
                        {
                            s.changes = s.changes || (s.beat > 0 && std::abs (s.beat / beat - 1) > 0.001);
                            if (s.beat <= 0)
                                s.beat = beat;
                        }
                sounds[c->getStringAttribute ("mediaID")] = s;
            }
            else if (c->hasTagName ("MusicClip"))
            {
                performances[c->getStringAttribute ("mediaID")] = insideOf (part (c, "dataPath"));
            }
            else
            {
                readPool (*c);
            }
        }
    }

    static void collect (const XmlElement* mixer, std::map<String, const XmlElement*>& into, std::vector<String>* order = nullptr)
    {
        if (auto* list = part (mixer, "channels"))
            for (auto* group : list->getChildIterator())
                for (auto* c : group->getChildIterator())
                    if (const auto id = uid (c, "uniqueID"); id.isNotEmpty() && into.emplace (id, c).second && order != nullptr)
                        order->push_back (id);
    }

    void readTime (const XmlElement* context)
    {
        double beat = 0;
        if (auto* map = part (context, "tempoMap"))
            for (auto* s : map->getChildWithTagNameIterator ("TempoMapSegment"))
            {
                const auto each = number (s, "tempo");          // seconds of a beat
                if (each <= 0)
                    continue;
                const auto bpm = juce::jlimit (20.0, 400.0, 60 / each);
                if (p.tempo.empty() || std::abs (p.tempo.back().bpm - bpm) > 1.0e-6)
                    p.tempo.push_back ({ beat, bpm, true });
                const auto length = (number (s, "end") - number (s, "start")) / each;
                if (length > 1.0e6)
                    break;
                beat += juce::jmax (0.0, length);
            }
        if (! p.tempo.empty())
            p.bpm = p.tempo.front().bpm;
        if (p.tempo.size() < 2)
            p.tempo.clear();
        tempo.set (p.bpm, p.tempo);
        if (auto* map = part (context, "timeSignatureMap"))
            if (auto* s = map->getFirstChildElement())
            {
                p.beatsInBar = juce::jlimit (1, 32, s->getIntAttribute ("numerator", 4));
                p.beatUnit = juce::jlimit (1, 32, s->getIntAttribute ("denominator", 4));
                if (map->getNumChildElements() > 1)
                    p.skipped.add ("Changes of the time signature: the first one counts for the whole song");
            }
    }

    //==========================================================================
    static bool readPreset (const juce::MemoryBlock& m, ImportedProject::Plugin& plugin)
    {
        // "VST3", version, 32 digits of the class, where the list of parts is: "List", number, then name, place and size of each
        juce::MemoryInputStream in (m, false);
        char mark[4] {}, digits[32] {};
        in.read (mark, 4);
        in.readInt();
        in.read (digits, 32);
        const auto list = in.readInt64();
        if (std::memcmp (mark, "VST3", 4) != 0 || list < 48 || list > (juce::int64) m.getSize() - 8)
            return false;
        plugin.uid = ImportedProject::Plugin::uidOf (String (digits, 32));
        in.setPosition (list + 4);
        const auto count = juce::jlimit (0, 64, in.readInt());
        for (int i = 0; i < count; ++i)
        {
            in.read (mark, 4);
            const auto from = in.readInt64(), size = in.readInt64();
            if (from < 0 || size < 0 || from + size > (juce::int64) m.getSize())
                return false;
            if (std::memcmp (mark, "Comp", 4) == 0)
                plugin.component = { juce::addBytesToPointer (m.getData(), from), (size_t) size };
            else if (std::memcmp (mark, "Cont", 4) == 0)
                plugin.controller = { juce::addBytesToPointer (m.getData(), from), (size_t) size };
        }
        return ! plugin.component.isEmpty();
    }

    /** One slot of a rack, or an instrument. */
    void readDevice (const XmlElement* slot, bool instrument, std::vector<ImportedProject::Plugin>& out, bool on = true)
    {
        const auto* info = part (part (slot, "ghostData"), "classInfo");
        const auto* preset = part (slot, "presetPath");
        const auto* data = part (slot, "deviceData");
        ImportedProject::Plugin plugin;
        plugin.name = info != nullptr ? info->getStringAttribute ("name") : data != nullptr ? data->getStringAttribute ("name") : String();
        if (plugin.name.isEmpty())
            return;
        const auto kind = info != nullptr ? info->getStringAttribute ("subCategory") : String();
        const auto file = preset != nullptr ? preset->getStringAttribute ("text") : String();
        plugin.instrument = instrument;
        plugin.place = uid (data, "uniqueID") + uid (slot, "uniqueID");
        plugin.on = on && ! slot->getBoolAttribute ("bypass");
        if (kind.startsWith ("VST3") || file.endsWith (".vstpreset"))
        {
            plugin.format = "VST3";
            plugin.uid = ImportedProject::Plugin::uidOf ((info != nullptr ? info->getStringAttribute ("classID") : String()).removeCharacters ("{}-"));
            plugin.readable = readPreset (load (file), plugin);
        }
        else if (kind.startsWith ("VST2") || kind.startsWith ("VST") || file.endsWith (".fxb") || file.endsWith (".fxp"))
        {
            plugin.format = "VST2";
            plugin.old = ImportedProject::Vst2State::fromPreset (load (file));
        }
        else if (kind.startsWith ("AU") || file.endsWith (".aupreset"))
        {
            plugin.format = "AU";
        }
        else if (kind.startsWith ("CLAP") || file.endsWith (".clappreset"))
        {
            plugin.format = "CLAP";
        }
        else
        {
            plugin.format = "Studio One";
            plugin.native = true;
        }
        out.push_back (std::move (plugin));
    }

    void readChannel (const XmlElement* channel, ImportedProject::Track& t)
    {
        if (channel == nullptr)
            return;
        t.volumeDb = importing::toDb (number (channel, "gain", 1));
        const auto* panner = part (channel, "Panner");
        // 1 is left and 0 is right
        t.pan = juce::jlimit (-1.0, 1.0, 1 - 2 * number (panner, "panX1", number (channel, "pan", 0.5)));
        t.mute = channel->getBoolAttribute ("mute");
        readInserts (channel, t.plugins);
    }

    void readInserts (const XmlElement* channel, std::vector<ImportedProject::Plugin>& out)
    {
        for (auto* rack : { part (channel, "Inserts"), part (channel, "PostFaderInserts") })
            if (rack != nullptr)
                for (auto* slot : rack->getChildIterator())
                    if (slot->getStringAttribute ("name").startsWith ("FX"))
                        readDevice (slot, false, out, ! rack->getBoolAttribute ("bypass"));
    }

    //==========================================================================
    void readAudio (const XmlElement* e, const XmlElement* track, int playlist, double shift, juce::Range<double> visible, bool muted, ImportedProject::Track& t)
    {
        const auto name = e->getStringAttribute ("name");
        const auto label = "\"" + name + "\" on \"" + t.name + "\"";
        const auto s = sounds.find (e->getStringAttribute ("clipID"));
        if (s == sounds.end())
            return (void) p.skipped.add (label + ": no audio file");
        if (s->second.file == File())
            return (void) p.skipped.add (label + (s->second.wanted.startsWith ("package:") ? ": a loop from Studio One's own library" : ": file not found, " + s->second.wanted));
        if (! importing::isAudio (s->second.file.getFileName()))
            return (void) p.skipped.add (label + ": unsupported format " + s->second.file.getFileExtension());

        // "timeFormat" 2: beats, 0: seconds. The start counts the way the whole track does
        const bool inBeats = e->getIntAttribute ("timeFormat", 2) != 0;
        auto start = number (e, "start");
        if (track->getIntAttribute ("timeFormat", 2) == 0)
            start = tempo.beatAt (start);
        start += shift;
        const auto from = tempo.secondsAt (juce::jmax (0.0, start));
        auto beats = inBeats ? number (e, "length") : tempo.beatAt (from + number (e, "length")) - start;
        const auto inSeconds = [&] (double v) { return inBeats ? tempo.secondsAt (juce::jmax (0.0, start) + v) - from : v; };
        // what a part hides
        const auto cut = juce::jmax (0.0, visible.getStart() - start);
        const auto end = juce::jmin (start + beats, visible.getEnd());
        if (end - start - cut < 1.0e-6)
            return;

        const auto* curve = part (e, "volumeCurve");
        const auto fadeIn = juce::jmax (0.0, number (curve, "fadeIn.length")), fadeOut = juce::jmax (0.0, number (curve, "fadeOut.length"));
        const auto speed = juce::jmax (0.01, number (e, "speed", 1));

        Item i;
        i.file = s->second.file;
        i.name = name.isNotEmpty() ? name : i.file.getFileNameWithoutExtension();
        i.playlist = playlist;
        i.muted = muted || e->getBoolAttribute ("mute");
        i.gainDb = importing::toDb (number (curve, "level", 1));
        i.pitch = number (e, "transpose") + number (e, "tune") / 100;
        i.beat = start + cut;
        i.keepsPitch = track->hasAttribute ("materialMode");       // without it: like a tape
        if (track->getIntAttribute ("tempoFollow") == 2 && s->second.beat > 0)
        {
            const auto second = s->second.beat * speed;             // clip seconds of a beat of the song
            const auto toClip = [&] (double v) { return inBeats ? v * second : (tempo.beatAt (from + v) - start) * second; };
            i.tempo = 60 / second;
            i.stretch = ! i.keepsPitch ? warp::repitch : track->getIntAttribute ("materialMode") == 0 ? warp::rhythmic : warp::complex;
            i.offset = toClip (number (e, "offset") + 0.0) + cut * second;
            i.length = (end - start - cut) * second;
            i.fadeIn = cut > 0 ? 0 : toClip (fadeIn);
            i.fadeOut = toClip (fadeOut);
            if (s->second.changes)
                p.skipped.addIfNotAlreadyThere ("\"" + i.file.getFileName() + "\": its tempo changes inside, here the first one counts");
        }
        else
        {
            const auto hidden = tempo.secondsAt (start + cut) - from;
            i.rate = speed;
            i.offset = (inSeconds (number (e, "offset")) + hidden) * speed;
            i.length = tempo.secondsAt (end) - from - hidden;
            i.fadeIn = cut > 0 ? 0 : inSeconds (fadeIn);
            i.fadeOut = inSeconds (fadeOut);
        }
        t.items.push_back (std::move (i));
    }

    void readNotes (const XmlElement* e, const XmlElement* channel, ImportedProject::Track& t)
    {
        ImportedProject::MidiItem out;
        out.name = e->getStringAttribute ("name", t.name);
        out.position = number (e, "start");
        out.length = number (e, "length");
        if (out.length <= 0)
            return;
        out.muted = e->getBoolAttribute ("mute");

        const auto offset = number (e, "offset");
        const auto higher = e->getIntAttribute ("transpose") + (channel != nullptr ? channel->getIntAttribute ("transpose") : 0);
        const auto file = performances.find (e->getStringAttribute ("clipID"));
        const auto data = file != performances.end() ? Binary (load (file->second)).value() : juce::var();
        if (auto* notes = data["events"].getArray())
            for (auto& n : *notes)
            {
                if (! n.hasProperty ("pitch") || (bool) n["mute"])
                    continue;
                auto from = (double) n["start"] - offset, length = (double) n["length"];
                if (from < -1.0e-6 || from >= out.length - 1.0e-6 || length <= 0)
                    continue;
                out.notes.push_back ({ juce::jlimit (0, 127, (int) n["pitch"] + higher), juce::jlimit (1, 127, juce::roundToInt ((double) n.getProperty ("velocity", 0.8) * 127)),
                                       juce::jmax (0.0, from), juce::jmin (length, out.length - from) });
            }
        t.midi.push_back (std::move (out));
    }

    void readEvents (const XmlElement* events, const XmlElement* track, const XmlElement* channel, int playlist, ImportedProject::Track& t)
    {
        if (events == nullptr)
            return;
        constexpr juce::Range<double> all (-1.0e9, 1.0e9);
        for (auto* e : events->getChildIterator())
        {
            if (e->hasTagName ("AudioEvent"))
            {
                readAudio (e, track, playlist, 0, all, false, t);
            }
            else if (e->hasTagName ("AudioPart"))
            {
                // several events in one. They lie where they would without it
                const auto start = number (e, "start"), length = number (e, "length");
                const auto shift = start - number (e, "offset");
                if (auto* inside = part (e, "Events"))
                    for (auto* x : inside->getChildWithTagNameIterator ("AudioEvent"))
                        readAudio (x, track, playlist, shift, { start, start + length }, e->getBoolAttribute ("mute"), t);
            }
            else if (e->hasTagName ("MusicPart"))
            {
                if (playlist == 0)
                    readNotes (e, channel, t);
            }
            else if (e->hasAttribute ("start") || e->hasAttribute ("clipID"))
            {
                p.skipped.add ("\"" + e->getStringAttribute ("name") + "\" on \"" + t.name + "\": " + e->getTagName());
            }
        }
    }

    //==========================================================================
    /** "vstp" and the number that a VST3 itself gives the knob. With a VST2 it is its place. The values go from 0 to 1. */
    bool moveKnob (const String& what, const String& title, const juce::Array<juce::var>& events)
    {
        const auto knob = what.fromLastOccurrenceOf ("/", false, false);
        const auto place = "{" + what.fromLastOccurrenceOf ("{", false, false).upToFirstOccurrenceOf ("}", true, false);
        const auto number = knob.substring (4);
        if (! knob.startsWith ("vstp") || number.isEmpty() || ! number.containsOnly ("-0123456789"))
            return false;
        ImportedProject::Plugin::Move move;
        move.id = String ((juce::uint32) number.getLargeIntValue());
        move.index = number.getIntValue();
        move.name = title;
        for (auto& e : events)
            move.line.push_back ({ (double) e["start"], juce::jlimit (0.0, 1.0, (double) e["value"]) });

        bool found = false;
        const auto give = [&] (std::vector<ImportedProject::Plugin>& chain)
        {
            for (auto& plugin : chain)
                if (! plugin.native && plugin.place.contains (place))
                {
                    plugin.moves.push_back (move);
                    found = true;
                }
        };
        for (auto& t : p.tracks)
            give (t.plugins);
        give (p.masterPlugins);
        return found;
    }

    void readAutomation (const XmlElement* track)
    {
        auto* regions = part (track, "AutomationRegionList");
        if (regions == nullptr)
            return;
        for (auto* r : regions->getChildWithTagNameIterator ("AutomationRegion"))
        {
            const auto data = Binary (load (insideOf (part (r, "points")))).value();
            auto* events = data["events"].getArray();
            if (events == nullptr || events->size() < 2 || r->getBoolAttribute ("mute"))
                continue;
            // param:///AudioMixer/{channel}/volume, param:///AudioMixer/{channel}/Inserts/{slot}/vstp7, param:///Synths/{slot}/vstp7
            const auto what = r->getStringAttribute ("identity");
            if (what.contains ("/Inserts/{") || what.startsWith ("param:///Synths/{"))
            {
                if (! moveKnob (what, r->getStringAttribute ("title"), *events))
                    p.skipped.add ("Automation of \"" + r->getStringAttribute ("title") + "\" on \"" + track->getStringAttribute ("name") + "\"");
                continue;
            }
            const auto channel = "{" + what.fromFirstOccurrenceOf ("{", false, false).upToFirstOccurrenceOf ("}", true, false);
            const auto found = tracksOfChannel.find (channel);
            const bool volume = what.endsWith ("}/volume"), pan = what.endsWith ("/Panner/panX1") || what.endsWith ("}/pan");
            if (found == tracksOfChannel.end() || (! volume && ! pan))
            {
                p.skipped.add ("Automation of \"" + r->getStringAttribute ("title") + "\" on \"" + track->getStringAttribute ("name") + "\"");
                continue;
            }
            auto& line = p.tracks[(size_t) found->second].automation[volume ? "volume" : "pan"];
            line.clear();
            for (auto& e : *events)
            {
                const auto v = (double) e["value"];
                // the highest value of the fader is +10 dB
                line.push_back ({ (double) e["start"], volume ? automation::faderOf (juce::jmin (6.0, importing::toDb (v * std::sqrt (10.0)))) : 1 - v });
            }
        }
    }

    void readTracks (const XmlElement* list)
    {
        std::map<String, int> byId;
        std::vector<const XmlElement*> all;
        for (auto* t : list->getChildIterator())
        {
            if (! t->hasTagName ("MediaTrack") && ! t->hasTagName ("FolderTrack"))
                continue;
            byId[t->getStringAttribute ("trackID")] = (int) all.size();
            all.push_back (t);
        }
        p.tracks.resize (all.size());
        channelOf.resize (all.size());
        for (size_t n = 0; n < all.size(); ++n)
        {
            auto* x = all[n];
            auto& t = p.tracks[n];
            t.name = x->getStringAttribute ("name", "Track " + String (n + 1));
            t.isFolder = x->hasTagName ("FolderTrack");
            t.isMidi = x->getStringAttribute ("mediaType") == "Music";
            if (const auto c = x->getStringAttribute ("color"); c.length() == 8 && c.containsOnly ("0123456789abcdefABCDEF") && ! c.startsWith ("00"))
            {
                // blue stands before green and red
                const auto v = c.getHexValue32();
                t.colour = (v & 0xff) << 16 | (v & 0xff00) | (v >> 16 & 0xff);
            }
            if (const auto f = byId.find (x->getStringAttribute ("parentFolder")); f != byId.end() && f->second != (int) n && all[(size_t) f->second]->hasTagName ("FolderTrack"))
                t.folder = f->second;

            auto channel = uid (x, "channelID");
            const XmlElement* music = nullptr;
            if (t.isMidi)
            {
                // the track itself has no sound: it goes to an instrument, and that to a channel
                const auto m = musicChannels.find (channel);
                music = m != musicChannels.end() ? m->second : nullptr;
                channel = target (music, "instrumentOut");
                if (const auto i = instruments.find (target (music, "destination")); i != instruments.end())
                {
                    readDevice (i->second, true, t.plugins);
                    if (! played.insert (i->first).second)
                        p.skipped.add ("\"" + t.name + "\": shared its instrument with another track, here it has a copy of its own");
                }
            }
            const auto c = channels.find (channel);
            if (c != channels.end())
            {
                readChannel (c->second, t);
                channelOf[n] = channel;
                tracksOfChannel.emplace (channel, (int) n);
            }
            if (music != nullptr && music->getBoolAttribute ("mute"))
                t.mute = true;

            if (auto* layers = part (x, "Layers"); layers != nullptr && layers->getNumChildElements() > 0)
            {
                const auto active = layers->getIntAttribute ("activeLayer");
                int index = 0, further = 0;
                for (auto* l : layers->getChildIterator())
                {
                    const bool heard = l->getIntAttribute ("id", index++) == active;
                    readEvents (part (l, "Events") != nullptr ? part (l, "Events") : l, x, music, heard ? 0 : ++further, t);
                }
                if (std::none_of (t.items.begin(), t.items.end(), [] (auto& i) { return i.playlist == 0; }))
                    readEvents (part (x, "Events"), x, music, 0, t);
            }
            else
            {
                readEvents (part (x, "Events"), x, music, 0, t);
            }
        }

        // Buses and effect channels that no folder stands for
        for (auto& id : order)
            if (auto* c = channels[id]; tracksOfChannel.count (id) == 0 && (c->hasTagName ("AudioGroupChannel") || c->hasTagName ("AudioEffectChannel") || c->hasTagName ("AudioSynthBusChannel")))
            {
                ImportedProject::Track t;
                t.name = c->getStringAttribute ("label", "Bus");
                t.isBus = true;
                readChannel (c, t);
                tracksOfChannel[id] = (int) p.tracks.size();
                channelOf.push_back (id);
                p.tracks.push_back (std::move (t));
            }

        for (size_t n = 0; n < p.tracks.size(); ++n)
        {
            const auto c = channels.find (channelOf[n]);
            if (c == channels.end())
                continue;
            auto& t = p.tracks[n];
            const auto to = target (c->second, "destination");
            // A folder without a channel lets everything through, so what is meant for the master may stay in it
            int around = t.folder;
            while (around >= 0 && channelOf[(size_t) around].isEmpty())
                around = p.tracks[(size_t) around].folder;
            if (const auto bus = tracksOfChannel.find (to); bus != tracksOfChannel.end())
                t.output = around == bus->second ? ImportedProject::asUsual : bus->second;
            else if (outputs.count (to) != 0 && around >= 0)
                t.output = ImportedProject::toMaster;

            if (auto* sends = part (c->second, "Sends"))
                for (auto* s : sends->getChildIterator())
                    if (s->getStringAttribute ("name").startsWith ("Send") && ! s->getBoolAttribute ("bypass"))
                        if (const auto bus = tracksOfChannel.find (target (s, "destination")); bus != tracksOfChannel.end())
                            p.tracks[(size_t) bus->second].receives.push_back ({ (int) n, importing::toDb (number (s, "level", 1)), s->getBoolAttribute ("prefader") });
        }
        for (auto* t : list->getChildIterator())
            readAutomation (t);
    }
};
} // namespace

bool importing::readStudioOne (const File& song, ImportedProject& p)
{
    Reader r (song, p);
    const auto xml = r.xml ("Song/song.xml");
    const auto* root = part (xml.get(), "Root");
    const auto* tracks = part (root, "Tracks");
    if (tracks == nullptr)
        return false;

    const auto pool = r.xml ("Song/mediapool.xml"), mixer = r.xml ("Devices/audiomixer.xml"), music = r.xml ("Devices/musictrackdevice.xml"), synths = r.xml ("Devices/audiosynthfolder.xml");
    r.readTime (part (root, "timeContext"));
    if (pool != nullptr)
        r.readPool (*pool);
    Reader::collect (mixer.get(), r.channels, &r.order);
    Reader::collect (music.get(), r.musicChannels);
    if (synths != nullptr)
        for (auto* s : synths->getChildIterator())
            if (const auto id = uid (part (s, "deviceData"), "uniqueID"); id.isNotEmpty())
                r.instruments[id] = s;

    bool first = true;
    if (auto* list = part (mixer.get(), "channels"))
        for (auto* group : list->getChildWithTagNameIterator ("ChannelGroup"))
            for (auto* c : group->getChildWithTagNameIterator ("AudioOutputChannel"))
            {
                r.outputs.insert (uid (c, "uniqueID"));
                if (std::exchange (first, false))
                {
                    ImportedProject::Track main;
                    r.readChannel (c, main);
                    p.masterPlugins = main.plugins;
                    p.masterDb = std::abs (main.volumeDb) < 0.01 ? 0 : main.volumeDb;
                }
            }
    r.readTracks (tracks);

    for (auto* t : tracks->getChildIterator())
        if (t->hasTagName ("MarkerTrack"))
            for (auto* m : t->getChildWithTagNameIterator ("MarkerEvent"))
                if (m->getIntAttribute ("markerType") == 0)         // the others are the start and the end of the song
                    p.markers.push_back ({ m->getStringAttribute ("name"), 0, juce::jmax (0.0, t->getIntAttribute ("timeFormat", 2) == 0 ? r.tempo.beatAt (number (m, "start")) : number (m, "start")) });
    return true;
}
} // namespace nd
