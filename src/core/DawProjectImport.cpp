#include "ProjectImport.h"

/** The open format DAWproject, a zip with project.xml: from Cubase 14 on, and from Bitwig, Studio One and others.

    Tracks stand inside each other in "Structure", and what lies on them in "Arrangement". A clip can hold notes, a sound,
    a sound with warp marks, or further clips. Everything has a unit of time, "beats" or "seconds", that counts for what is inside too.
*/
namespace nd
{
using juce::File;
using juce::StringArray;
using juce::XmlElement;

namespace
{
double number (const XmlElement* e, const char* name, double otherwise = 0)
{
    if (e == nullptr || ! e->hasAttribute (name))
        return otherwise;
    const auto text = e->getStringAttribute (name);
    const auto v = text.getDoubleValue();
    return std::isfinite (v) && ! text.containsIgnoreCase ("inf") && ! text.containsIgnoreCase ("nan") ? v : otherwise;
}

struct Reader
{
    ImportedProject& p;
    juce::ZipFile zip;
    const File from;
    File unpacked;
    TempoMap tempo;

    std::map<String, const XmlElement*> byId;
    std::vector<const XmlElement*> all;             ///< the tracks, in the order of p.tracks
    std::map<String, int> byTrack, byChannel;
    std::map<String, File> files;                   ///< by their path in the zip
    struct Target { int track = -1; String key; const XmlElement* parameter = nullptr; ImportedProject::Plugin* plugin = nullptr; };
    std::map<String, Target> targets;               ///< what can be automated, by the id of the parameter
    int inScenes = 0;

    Reader (const File& f, ImportedProject& project) : p (project), zip (f), from (f) {}

    juce::MemoryBlock load (const String& name)
    {
        juce::MemoryBlock m;
        if (const auto i = zip.getIndexOfFileName (name.replaceCharacter ('\\', '/')); i >= 0)
            if (const std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (i)); in != nullptr)
                in->readIntoMemoryBlock (m);
        return m;
    }

    /** The sound itself. It lies in the zip, or somewhere else on this computer. */
    File sound (const XmlElement& audio)
    {
        const auto* file = audio.getChildByName ("File");
        const auto path = file != nullptr ? file->getStringAttribute ("path") : String();
        if (path.isEmpty())
            return {};
        if (const auto known = files.find (path); known != files.end())
            return known->second;
        auto& out = files[path];
        if (const auto i = zip.getIndexOfFileName (path.replaceCharacter ('\\', '/')); i >= 0 && ! file->getBoolAttribute ("external"))
        {
            if (unpacked == File())
                unpacked = importing::emptyFolder();
            // each in a folder of its own: two of them can have the same name
            const auto to = unpacked.getChildFile (String (files.size())).getChildFile (File::createLegalFileName (path.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false)));
            to.getParentDirectory().createDirectory();
            const std::unique_ptr<juce::InputStream> in (zip.createStreamForEntry (i));
            juce::FileOutputStream stream (to);
            if (in != nullptr && stream.openedOk() && stream.writeFromInputStream (*in, -1) > 0)
                out = to;
        }
        else
        {
            out = importing::Finder (from.getParentDirectory(), { "Audio", "Samples", "Media" }).find (path);
        }
        return out;
    }

    //==========================================================================
    static double gainOf (const XmlElement* parameter, double value)
    {
        const auto unit = parameter != nullptr ? parameter->getStringAttribute ("unit", "linear") : String ("linear");
        return unit == "decibel" ? value : importing::toDb (unit == "percent" ? value / 100 : value);
    }
    static double shareOf (const XmlElement* parameter, double value)
    {
        const auto low = number (parameter, "min", 0), high = number (parameter, "max", 1);
        return high > low ? juce::jlimit (0.0, 1.0, (value - low) / (high - low)) : juce::jlimit (0.0, 1.0, value);
    }

    void readDevices (const XmlElement* channel, int track, std::vector<ImportedProject::Plugin>& out)
    {
        const auto* devices = channel != nullptr ? channel->getChildByName ("Devices") : nullptr;
        if (devices == nullptr)
            return;
        // what is automated is found again by its address: they must not move any more
        out.reserve ((size_t) devices->getNumChildElements());
        for (auto* d : devices->getChildIterator())
        {
            ImportedProject::Plugin x;
            x.name = d->getStringAttribute ("deviceName", d->getStringAttribute ("name", d->getTagName()));
            x.instrument = d->getStringAttribute ("deviceRole") == "instrument";
            if (auto* on = d->getChildByName ("Enabled"))
                x.on = on->getBoolAttribute ("value", true);
            const auto* state = d->getChildByName ("State");
            const auto preset = state != nullptr ? load (state->getStringAttribute ("path")) : juce::MemoryBlock();
            if (d->hasTagName ("Vst3Plugin"))
            {
                x.format = "VST3";
                x.uid = ImportedProject::Plugin::uidOf (d->getStringAttribute ("deviceID").removeCharacters ("{}-"));
                x.readable = importing::readPreset (preset, x);
            }
            else if (d->hasTagName ("Vst2Plugin"))
            {
                x.format = "VST2";
                x.old = ImportedProject::Vst2State::fromPreset (preset);
                if (x.old.id == 0)
                    x.old.id = (int) d->getStringAttribute ("deviceID").getLargeIntValue();
            }
            else if (d->hasTagName ("AuPlugin"))        x.format = "AU";
            else if (d->hasTagName ("ClapPlugin"))      x.format = "CLAP";
            else
            {
                x.format = p.program;
                x.native = true;
            }
            out.push_back (std::move (x));
            if (auto* parameters = d->getChildByName ("Parameters"))
                for (auto* k : parameters->getChildIterator())
                    if (k->hasAttribute ("id") && k->hasAttribute ("parameterID"))
                        targets[k->getStringAttribute ("id")] = { track, {}, k, &out.back() };
        }
    }

    void collectTracks (const XmlElement* list, int folder)
    {
        for (auto* e : list->getChildWithTagNameIterator ("Track"))
        {
            const auto* channel = e->getChildByName ("Channel");
            const auto role = channel != nullptr ? channel->getStringAttribute ("role") : String();
            const auto* inside = e->getChildByName ("Track");
            if (role == "vca")
            {
                p.skipped.add ("\"" + e->getStringAttribute ("name") + "\": a VCA fader");
                continue;
            }
            if (role == "master" && inside == nullptr && folder < 0)
            {
                p.masterDb = gainOf (channel->getChildByName ("Volume"), number (channel->getChildByName ("Volume"), "value", 1));
                if (std::abs (p.masterDb) < 0.01)
                    p.masterDb = 0;
                if (p.masterPlugins.empty())
                    readDevices (channel, -1, p.masterPlugins);
                continue;
            }
            const int n = (int) all.size();
            all.push_back (e);
            p.tracks.emplace_back();
            auto& t = p.tracks.back();
            const auto holds = StringArray::fromTokens (e->getStringAttribute ("contentType"), " ", "");
            t.name = e->getStringAttribute ("name", "Track " + String (n + 1));
            t.isFolder = inside != nullptr || holds.contains ("tracks");
            t.isMidi = holds.contains ("notes") && ! holds.contains ("audio");
            t.isBus = ! t.isFolder && (role == "effect" || role == "submix");
            t.inactive = ! e->getBoolAttribute ("loaded", true);
            t.folder = folder;
            if (const auto c = e->getStringAttribute ("color").trimCharactersAtStart ("#"); c.length() == 6 && c.containsOnly ("0123456789abcdefABCDEF"))
                t.colour = c.getHexValue32();
            byTrack[e->getStringAttribute ("id")] = n;
            if (channel != nullptr)
                byChannel[channel->getStringAttribute ("id")] = n;
            collectTracks (e, n);
        }
    }

    void readChannels()
    {
        for (int n = 0; n < (int) all.size(); ++n)
        {
            auto& t = p.tracks[(size_t) n];
            const auto* channel = all[(size_t) n]->getChildByName ("Channel");
            if (channel == nullptr)
                continue;
            if (auto* v = channel->getChildByName ("Volume"))
            {
                t.volumeDb = gainOf (v, number (v, "value", 1));
                targets[v->getStringAttribute ("id")] = { n, "volume", v, nullptr };
            }
            if (auto* v = channel->getChildByName ("Pan"))
            {
                t.pan = shareOf (v, number (v, "value", 0.5)) * 2 - 1;
                targets[v->getStringAttribute ("id")] = { n, "pan", v, nullptr };
            }
            if (auto* v = channel->getChildByName ("Mute"))
                t.mute = v->getBoolAttribute ("value");
            readDevices (channel, n, t.plugins);

            if (auto* sends = channel->getChildByName ("Sends"))
                for (auto* s : sends->getChildIterator())
                {
                    const auto to = byChannel.find (s->getStringAttribute ("destination"));
                    const auto* level = s->getChildByName ("Volume");
                    const auto* on = s->getChildByName ("Enable");
                    const auto db = gainOf (level, number (level, "value", 1));
                    if (to != byChannel.end() && to->second != n && db > -60 && (on == nullptr || on->getBoolAttribute ("value", true)))
                        p.tracks[(size_t) to->second].receives.push_back ({ n, db, s->getStringAttribute ("type") == "pre" });
                }

            const auto to = byChannel.find (channel->getStringAttribute ("destination"));
            if (to != byChannel.end() && to->second != n)
            {
                if (to->second != t.folder)
                    t.output = to->second;
                if (! p.tracks[(size_t) to->second].isFolder)
                    p.tracks[(size_t) to->second].isBus = true;
            }
            else if (t.folder >= 0 && channel->hasAttribute ("destination"))
            {
                t.output = ImportedProject::toMaster;
            }
        }
    }

    //==========================================================================
    /** Where a time that is written somewhere lies in the song. */
    struct Time
    {
        bool beats = true;
        double inside = 0, beat = 0;            ///< this time there is this beat of the song
        double of (double t, const TempoMap& map) const
        {
            if (beats)
                return beat + t - inside;
            return map.beatAt (juce::jmax (0.0, map.secondsAt (juce::jmax (0.0, beat)) + t - inside));
        }
    };
    struct Look
    {
        int track = 0;
        double from = 0, to = 1.0e9;            ///< beats of the song: what clips around this one let through
        double fadeIn = 0, fadeOut = 0;         ///< seconds, of the clips around, which begin and end there
        String name;
        bool muted = false;
    };

    static bool inBeats (const XmlElement* e, const char* attribute, bool otherwise)
    {
        const auto t = e->getStringAttribute (attribute);
        return t.isEmpty() ? otherwise : t != "seconds";
    }

    void readClips (const XmlElement* list, const Time& time, const Look& look)
    {
        for (auto* c : list->getChildWithTagNameIterator ("Clip"))
            readClip (c, time, look);
    }

    void readClip (const XmlElement* c, const Time& time, const Look& around)
    {
        const auto begin = time.of (number (c, "time"), tempo);
        const XmlElement* content = nullptr;
        for (auto* e : c->getChildIterator())
            if (content == nullptr)
                content = e;
        if (const auto r = byId.find (c->getStringAttribute ("reference")); content == nullptr && r != byId.end())
            content = r->second;            // it shares its content with another one
        if (content == nullptr)
            return;

        const bool beats = inBeats (c, "contentTimeUnit", time.beats);
        const auto start = number (c, "playStart");
        double end = begin;
        if (c->hasAttribute ("duration"))
            end = time.of (number (c, "time") + number (c, "duration"), tempo);
        else if (c->hasAttribute ("playStop"))
            end = Time { beats, start, begin }.of (number (c, "playStop"), tempo);
        else
            end = around.to < 1.0e8 ? around.to : begin;

        Look look = around;
        look.from = juce::jmax (around.from, begin);
        look.to = juce::jmin (around.to, end);
        look.muted = around.muted || ! c->getBoolAttribute ("enable", true);
        look.name = c->getStringAttribute ("name", around.name);
        if (look.to - look.from < 1.0e-6)
            return;
        // fades are written in the time of the song
        const bool fadeBeats = inBeats (c, "fadeTimeUnit", time.beats);
        const auto fade = [&] (const char* name, double at, int direction)
        {
            const auto length = juce::jmax (0.0, number (c, name));
            return fadeBeats ? std::abs (tempo.secondsAt (juce::jmax (0.0, at + direction * length)) - tempo.secondsAt (juce::jmax (0.0, at))) : length;
        };
        look.fadeIn = look.from > begin + 1.0e-6 ? 0 : number (c, "fadeInTime") > 0 ? fade ("fadeInTime", begin, 1) : around.from < begin - 1.0e-6 ? 0 : around.fadeIn;
        look.fadeOut = look.to < end - 1.0e-6 ? around.fadeOut : number (c, "fadeOutTime") > 0 ? fade ("fadeOutTime", end, -1) : around.to > end + 1.0e-6 ? 0 : around.fadeOut;

        // round and round, or once
        const auto loopFrom = number (c, "loopStart"), loopTo = number (c, "loopEnd");
        if (content->hasTagName ("Notes"))
            return readNotes (*content, beats, start, loopFrom, loopTo, begin, look);
        if (! c->hasAttribute ("loopEnd") || loopTo - loopFrom < 1.0e-3)
            return readContent (*content, { beats, start, begin }, look);
        auto at = begin, inside = start;
        for (int i = 0; at < look.to - 1.0e-6 && i < 20000; ++i)
        {
            const Time here { beats, inside, at };
            const auto next = here.of (loopTo, tempo);
            auto part = look;
            part.from = juce::jmax (look.from, at);
            part.to = juce::jmin (look.to, next);
            if (part.from > look.from + 1.0e-6) part.fadeIn = 0;
            if (part.to < look.to - 1.0e-6)     part.fadeOut = 0;
            if (part.to - part.from > 1.0e-6)
                readContent (*content, here, part);
            at = juce::jmax (next, at);
            inside = loopFrom;
        }
    }

    void readContent (const XmlElement& e, const Time& time, const Look& look)
    {
        if (e.hasTagName ("Clips"))
            readClips (&e, { inBeats (&e, "timeUnit", time.beats), time.inside, time.beat }, look);
        else if (e.hasTagName ("Notes"))
            readNotes (e, time.beats, time.inside, 0, 0, time.beat, look);
        else if (e.hasTagName ("Audio"))
            readAudio (e, nullptr, time, look);
        else if (e.hasTagName ("Warps"))
        {
            if (auto* audio = e.getChildByName ("Audio"))
                readAudio (*audio, &e, { inBeats (&e, "timeUnit", time.beats), time.inside, time.beat }, look);
            else
                p.skipped.add ("\"" + look.name + "\" on \"" + p.tracks[(size_t) look.track].name + "\": what is stretched there is not a sound");
        }
        else if (e.hasTagName ("Lanes"))
        {
            for (auto* x : e.getChildIterator())
                readContent (*x, { inBeats (&e, "timeUnit", time.beats), time.inside, time.beat }, look);
        }
        else if (e.hasTagName ("Points"))
            p.skipped.addIfNotAlreadyThere ("Automation inside clips on \"" + p.tracks[(size_t) look.track].name + "\"");
        else if (e.hasTagName ("Video"))
            p.skipped.addIfNotAlreadyThere ("Video on \"" + p.tracks[(size_t) look.track].name + "\"");
    }

    void readAudio (const XmlElement& audio, const XmlElement* warps, const Time& time, const Look& look)
    {
        auto& t = p.tracks[(size_t) look.track];
        ImportedProject::Item i;
        i.file = sound (audio);
        const auto path = audio.getChildByName ("File") != nullptr ? audio.getChildByName ("File")->getStringAttribute ("path") : String();
        const auto label = "\"" + (look.name.isNotEmpty() ? look.name : path) + "\" on \"" + t.name + "\"";
        if (i.file == File())
            return (void) p.skipped.add (label + ": file not found, " + path);
        if (! importing::isAudio (i.file.getFileName()))
            return (void) p.skipped.add (label + ": unsupported format " + i.file.getFileExtension());
        i.name = look.name.isNotEmpty() ? look.name : i.file.getFileNameWithoutExtension();
        i.muted = look.muted;
        i.beat = look.from;
        const auto songFrom = tempo.secondsAt (juce::jmax (0.0, look.from)), songTo = tempo.secondsAt (juce::jmax (0.0, look.to)), songBegin = tempo.secondsAt (juce::jmax (0.0, time.beat));
        i.fadeIn = look.fadeIn;
        i.fadeOut = look.fadeOut;

        std::vector<std::pair<double, double>> marks;           // the time here, seconds of the file
        if (warps != nullptr)
            for (auto* w : warps->getChildWithTagNameIterator ("Warp"))
                marks.push_back ({ number (w, "time"), number (w, "contentTime") });
        std::sort (marks.begin(), marks.end());

        if (marks.size() > 1 && time.beats)
        {
            // it goes along with the tempo of the song
            const auto m = importing::marksOf (marks, number (&audio, "duration"));
            if (m.tempo > 0)
            {
                const auto second = 60 / m.tempo;
                i.tempo = m.tempo;
                i.pins = m.pins;
                const auto algorithm = audio.getStringAttribute ("algorithm").toLowerCase();
                i.stretch = algorithm.contains ("repitch") || algorithm.contains ("tape") ? warp::repitch : algorithm.contains ("pro") || algorithm.contains ("solo") || algorithm.contains ("complex") ? warp::complex : warp::rhythmic;
                i.offset = m.timeOf (time.inside + look.from - time.beat);
                i.length = (look.to - look.from) * second;
                const auto share = i.length / juce::jmax (0.001, songTo - songFrom);
                i.fadeIn *= share;
                i.fadeOut *= share;
                return t.items.push_back (std::move (i));
            }
        }
        double rate = 1, at = 0, there = 0;
        if (marks.size() > 1)
        {
            // stretched, and in seconds: one speed for all of it
            const auto& a = marks.front(), &b = marks.back();
            if (b.first - a.first > 1.0e-6 && b.second - a.second > 1.0e-6)
                rate = juce::jlimit (0.05, 20.0, (b.second - a.second) / (b.first - a.first));
            at = a.first;
            there = a.second;
            if (std::any_of (marks.begin(), marks.end(), [&] (auto& x) { return std::abs (a.second + (x.first - a.first) * rate - x.second) > 0.002; }))
                p.skipped.add (label + ": its speed changes inside, here it is even");
        }
        // without marks, beats of the content are those of the song
        const auto inside = time.beats ? tempo.secondsAt (juce::jmax (0.0, time.beat) + time.inside) - songBegin : time.inside;
        i.rate = std::abs (rate - 1) < 1.0e-5 ? 1 : rate;
        i.offset = juce::jmax (0.0, there + (inside + songFrom - songBegin - at) * rate);
        i.length = songTo - songFrom;
        t.items.push_back (std::move (i));
    }

    void readNotes (const XmlElement& e, bool beats, double start, double loopFrom, double loopTo, double begin, const Look& look)
    {
        auto& t = p.tracks[(size_t) look.track];
        ImportedProject::MidiItem out;
        out.name = look.name.isNotEmpty() ? look.name : t.name;
        out.position = look.from;
        out.length = look.to - look.from;
        out.muted = look.muted;
        beats = inBeats (&e, "timeUnit", beats);

        const auto play = [&] (const Time& time, double from, double to)
        {
            for (auto* n : e.getChildWithTagNameIterator ("Note"))
            {
                const auto a = time.of (number (n, "time"), tempo);
                auto b = time.of (number (n, "time") + number (n, "duration"), tempo);
                if (a < from - 1.0e-6 || a >= to - 1.0e-6)
                    continue;
                b = juce::jmin (b, to);
                if (b - a > 1.0e-6)
                    out.notes.push_back ({ juce::jlimit (0, 127, n->getIntAttribute ("key", 60)), juce::jlimit (1, 127, juce::roundToInt (number (n, "vel", 0.8) * 127)), juce::jmax (0.0, a - look.from), b - a });
            }
        };
        if (loopTo - loopFrom < 1.0e-3)
        {
            play ({ beats, start, begin }, look.from, look.to);
        }
        else
        {
            auto at = begin, inside = start;
            for (int i = 0; at < look.to - 1.0e-6 && i < 20000; ++i)
            {
                const Time here { beats, inside, at };
                const auto next = juce::jmax (at, here.of (loopTo, tempo));
                play (here, juce::jmax (at, look.from), juce::jmin (next, look.to));
                at = next;
                inside = loopFrom;
            }
        }
        t.midi.push_back (std::move (out));
    }

    //==========================================================================
    void readPoints (const XmlElement* points, bool beats)
    {
        const auto* about = points->getChildByName ("Target");
        const auto target = targets.find (about != nullptr ? about->getStringAttribute ("parameter") : String());
        if (target == targets.end())
        {
            p.skipped.addIfNotAlreadyThere ("Automation of something that TORCH does not have");
            return;
        }
        auto& [track, key, parameter, plugin] = target->second;
        automation::Line line;
        const auto add = [&] (double beat, double value) { line.push_back ({ juce::jmax (0.0, beat), value }); };
        bool holds = false;
        for (auto* q : points->getChildIterator())
        {
            if (! q->hasTagName ("RealPoint") && ! q->hasTagName ("BoolPoint") && ! q->hasTagName ("IntegerPoint") && ! q->hasTagName ("EnumPoint"))
                continue;
            const auto beat = Time { beats, 0, 0 }.of (number (q, "time"), tempo);
            const auto written = q->hasTagName ("BoolPoint") ? (q->getBoolAttribute ("value") ? 1.0 : 0.0) : number (q, "value");
            const auto value = key == "volume" ? automation::faderOf (juce::jmin (6.0, gainOf (points->hasAttribute ("unit") ? points : parameter, written))) : shareOf (parameter, written);
            if (holds && ! line.empty())
                add (beat, line.back().value);          // it stays where it is until the next one
            add (beat, value);
            holds = q->getStringAttribute ("interpolation") != "linear";
        }
        if (line.empty())
            return;
        if (plugin != nullptr)
            plugin->moves.push_back ({ parameter->getIntAttribute ("parameterID"), parameter->getStringAttribute ("parameterID"), parameter->getStringAttribute ("name"), false, line });
        else if (track >= 0)
            p.tracks[(size_t) track].automation[key] = line;
    }

    void readLanes (const XmlElement* lanes, int track, bool beats)
    {
        beats = inBeats (lanes, "timeUnit", beats);
        if (const auto t = byTrack.find (lanes->getStringAttribute ("track")); t != byTrack.end())
            track = t->second;
        if (lanes->hasTagName ("Points"))
            return readPoints (lanes, beats);
        if (lanes->hasTagName ("Clips"))
        {
            if (track >= 0)
                readClips (lanes, { beats, 0, 0 }, { track });
            return;
        }
        if (lanes->hasTagName ("Notes") || lanes->hasTagName ("Audio") || lanes->hasTagName ("Warps"))
        {
            if (track >= 0)
                p.skipped.add ("What lies on \"" + p.tracks[(size_t) track].name + "\" without a clip");
            return;
        }
        for (auto* e : lanes->getChildIterator())
            readLanes (e, track, beats);
    }

    void collectIds (const XmlElement& e)
    {
        if (const auto id = e.getStringAttribute ("id"); id.isNotEmpty())
            byId.emplace (id, &e);
        for (auto* c : e.getChildIterator())
            collectIds (*c);
    }

    bool read()
    {
        const auto text = load ("project.xml");
        const auto xml = juce::parseXML (String::createStringFromData (text.getData(), (int) text.getSize()));
        if (xml == nullptr || ! xml->hasTagName ("Project"))
            return false;
        if (auto* a = xml->getChildByName ("Application"); a != nullptr && a->getStringAttribute ("name").isNotEmpty())
            p.program = a->getStringAttribute ("name");
        else
            p.program = "DAWproject";
        collectIds (*xml);

        const auto* transport = xml->getChildByName ("Transport");
        const auto* song = transport != nullptr ? transport->getChildByName ("Tempo") : nullptr;
        p.bpm = juce::jlimit (20.0, 400.0, number (song, "value", 120));
        if (auto* s = transport != nullptr ? transport->getChildByName ("TimeSignature") : nullptr)
        {
            p.beatsInBar = juce::jlimit (1, 32, s->getIntAttribute ("numerator", 4));
            p.beatUnit = juce::jlimit (1, 32, s->getIntAttribute ("denominator", 4));
        }
        const auto* arrangement = xml->getChildByName ("Arrangement");
        const bool beats = arrangement == nullptr || inBeats (arrangement, "timeUnit", true);
        if (auto* line = arrangement != nullptr ? arrangement->getChildByName ("TempoAutomation") : nullptr)
        {
            const bool here = inBeats (line, "timeUnit", beats);
            for (auto* q : line->getChildWithTagNameIterator ("RealPoint"))
            {
                const auto bpm = juce::jlimit (20.0, 400.0, number (q, "value", p.bpm));
                auto at = juce::jmax (0.0, number (q, "time"));
                if (! here)
                {
                    TempoMap before;
                    before.set (p.tempo.empty() ? p.bpm : p.tempo.front().bpm, p.tempo);
                    at = before.beatAt (at);
                }
                p.tempo.push_back ({ at, bpm, q->getStringAttribute ("interpolation") != "linear" });
            }
            if (! p.tempo.empty())
                p.bpm = p.tempo.front().bpm;
            if (p.tempo.size() < 2)
                p.tempo.clear();
        }
        if (auto* line = arrangement != nullptr ? arrangement->getChildByName ("TimeSignatureAutomation") : nullptr; line != nullptr && line->getNumChildElements() > 1)
            p.skipped.add ("Changes of the time signature: the first one counts for the whole song");
        tempo.set (p.bpm, p.tempo);

        if (auto* structure = xml->getChildByName ("Structure"))
            collectTracks (structure, -1);
        readChannels();
        if (arrangement != nullptr)
        {
            if (auto* lanes = arrangement->getChildByName ("Lanes"))
                readLanes (lanes, -1, beats);
            if (auto* marks = arrangement->getChildByName ("Markers"))
                for (auto* m : marks->getChildWithTagNameIterator ("Marker"))
                    p.markers.push_back ({ m->getStringAttribute ("name"), 0, juce::jmax (0.0, Time { inBeats (marks, "timeUnit", beats), 0, 0 }.of (number (m, "time"), tempo)) });
        }
        if (auto* scenes = xml->getChildByName ("Scenes"))
            for (auto* s : scenes->getChildWithTagNameIterator ("Scene"))
                countClips (*s);
        if (inScenes > 0)
            p.skipped.insert (0, String (inScenes) + " clips in scenes: only the arrangement is imported");
        return true;
    }

    void countClips (const XmlElement& e)
    {
        for (auto* c : e.getChildIterator())
        {
            if (c->hasTagName ("Clip"))
                ++inScenes;
            else
                countClips (*c);
        }
    }
};
} // namespace

bool importing::readDawProject (const File& f, ImportedProject& p)
{
    return Reader (f, p).read();
}
} // namespace nd
