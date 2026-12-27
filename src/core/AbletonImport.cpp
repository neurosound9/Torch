#include "ProjectImport.h"

/** Live sets: XML, packed with gzip. What is read is the Arrangement; clips of the Session view have no place in time.

    Clips count in beats, but the inside of a clip that is not warped counts in seconds. The marks of a warped clip
    tie its beats to seconds of the file, and the last two of them only say how fast it goes on after them.
*/
namespace nd
{
using juce::File;
using juce::StringArray;
using juce::XmlElement;

namespace
{
using Item = ImportedProject::Item;

/** "Mixer/Volume/Manual" -> that element, or nothing. */
const XmlElement* at (const XmlElement* e, const String& path)
{
    for (auto& name : StringArray::fromTokens (path, "/", ""))
        if (e == nullptr || (e = e->getChildByName (name)) == nullptr)
            return nullptr;
    return e;
}

String text (const XmlElement* e, const String& path, const String& otherwise = {})
{
    const auto* found = at (e, path);
    return found != nullptr ? found->getStringAttribute ("Value", otherwise) : otherwise;
}

double number (const XmlElement* e, const String& path, double otherwise = 0)
{
    const auto t = text (e, path);
    const auto v = t.isNotEmpty() ? t.getDoubleValue() : otherwise;
    return std::isfinite (v) ? v : otherwise;
}

bool flag (const XmlElement* e, const String& path, bool otherwise)
{
    const auto t = text (e, path);
    return t.isEmpty() ? otherwise : t == "true" || t == "1";
}

/** The nearest one below, wherever it is. */
const XmlElement* below (const XmlElement* e, const char* name)
{
    if (e == nullptr)
        return nullptr;
    if (auto* c = e->getChildByName (name))
        return c;
    for (auto* c : e->getChildIterator())
        if (auto* found = below (c, name))
            return found;
    return nullptr;
}

/** The palette of Live 10 and later. */
constexpr int colours[] {
    0xff94a6, 0xffa529, 0xcc9927, 0xf7f47c, 0xbffb00, 0x1aff2f, 0x25ffa8, 0x5cffe8, 0x8bc5ff, 0x5480e4, 0x92a7ff, 0xd86ce4, 0xe553a0, 0xffffff,
    0xff3636, 0xf66c03, 0x99724b, 0xfff034, 0x87ff67, 0x3dc300, 0x00bfaf, 0x19e9ff, 0x10a4ee, 0x007dc0, 0x886ce4, 0xb677c6, 0xff39d4, 0xd0d0d0,
    0xe2675a, 0xffa374, 0xd3ad71, 0xedffae, 0xd2e498, 0xbad074, 0x9bc48d, 0xd4fde1, 0xcdf1f8, 0xb9c1e3, 0xcdbbe4, 0xae98e5, 0xe5dce1, 0xa9a9a9,
    0xc6928b, 0xb78256, 0x99836a, 0xbfba69, 0xa6be00, 0x7db04d, 0x88c2ba, 0x9bb3c4, 0x85a5c2, 0x8393cc, 0xa595b5, 0xbf9fbe, 0xbc7196, 0x7b7b7b,
    0xaf3333, 0xa95131, 0x724f41, 0xdbc300, 0x85961f, 0x539f31, 0x0a9c8e, 0x236384, 0x1a2f96, 0x2f52a2, 0x624bad, 0xa34bad, 0xcc2e6e, 0x3c3c3c };

/** A value of the mixer and how it moves. */
struct Control
{
    double value = 0;
    std::vector<std::pair<double, double>> moves;       ///< beat, value
};

struct Reader
{
    const File file;
    ImportedProject& p;
    importing::Finder finder;
    TempoMap tempo;
    std::map<String, const XmlElement*> envelopes;      ///< events by what they move
    std::set<String> takenOver;                         ///< the knobs of plugins among them
    int inSession = 0, onTakeLanes = 0;

    Reader (const File& f, ImportedProject& project)
        : file (f), p (project),
          finder (f.getParentDirectory().getFileName() == "Backup" ? f.getParentDirectory().getParentDirectory() : f.getParentDirectory(), { "Samples" }) {}

    void collectEnvelopes (const XmlElement* track)
    {
        if (auto* all = at (track, "AutomationEnvelopes/Envelopes"))
            for (auto* e : all->getChildIterator())
                if (auto* events = at (e, "Automation/Events"))
                    envelopes[text (e, "EnvelopeTarget/PointeeId")] = events;
    }

    Control control (const XmlElement* e, double otherwise)
    {
        Control c;
        c.value = otherwise;
        const auto* target = at (e, "AutomationTarget");
        const auto found = target != nullptr ? envelopes.find (target->getStringAttribute ("Id")) : envelopes.end();
        const auto* events = found != envelopes.end() ? found->second : at (e, "ArrangerAutomation/Events");
        if (events != nullptr)
            for (auto* v : events->getChildIterator())
                if (v->hasAttribute ("Value"))
                {
                    const auto s = v->getStringAttribute ("Value");
                    c.moves.push_back ({ v->getDoubleAttribute ("Time"), s == "true" ? 1.0 : s.getDoubleValue() });
                }
        // the first one stands far before the song
        if (! c.moves.empty())
            c.value = c.moves.front().second;
        if (at (e, "Manual") != nullptr)
            c.value = text (e, "Manual") == "true" ? 1.0 : number (e, "Manual", otherwise);
        if (std::all_of (c.moves.begin(), c.moves.end(), [&] (auto& m) { return m.second == c.moves.front().second; }))
            c.moves.clear();
        return c;
    }

    static const XmlElement* chainOf (const XmlElement* track)
    {
        auto* c = track->getChildByName ("DeviceChain");
        return c != nullptr ? c : track->getChildByName ("MasterChain");
    }

    void readSong (const XmlElement* master)
    {
        const auto* mixer = at (chainOf (master), "Mixer");
        const auto c = control (at (mixer, "Tempo"), 120);
        p.bpm = juce::jlimit (20.0, 400.0, c.value);
        for (auto& [beat, bpm] : c.moves)
            p.tempo.push_back ({ juce::jmax (0.0, beat), juce::jlimit (20.0, 400.0, bpm), false });
        tempo.set (p.bpm, p.tempo);

        // one number: the upper part, and 99 more for each step of the lower one
        if (const auto s = (int) control (at (mixer, "TimeSignature"), -1).value; s >= 0 && s < 99 * 5)
        {
            p.beatsInBar = juce::jmin (32, s % 99 + 1);
            p.beatUnit = 1 << (s / 99);
        }
        p.masterDb = importing::toDb (control (at (mixer, "Volume"), 1).value);
        if (std::abs (p.masterDb) < 0.01)
            p.masterDb = 0;
        readDevices (chainOf (master)->getChildByName ("DeviceChain"), "Master", false, p.masterPlugins);
    }

    //==========================================================================
    static String nameOf (const XmlElement& device)
    {
        static const std::map<String, String> names { { "Eq8", "EQ Eight" }, { "FilterEQ3", "EQ Three" }, { "Compressor2", "Compressor" }, { "GlueCompressor", "Glue Compressor" },
            { "MultibandDynamics", "Multiband Dynamics" }, { "OriginalSimpler", "Simpler" }, { "MultiSampler", "Sampler" }, { "StereoGain", "Utility" }, { "UltraAnalog", "Analog" },
            { "LoungeLizard", "Electric" }, { "StringStudio", "Tension" }, { "InstrumentVector", "Wavetable" }, { "CrossDelay", "Simple Delay" }, { "PingPongDelay", "Ping Pong Delay" },
            { "FilterDelay", "Filter Delay" }, { "AutoFilter", "Auto Filter" }, { "AutoPan", "Auto Pan" }, { "BeatRepeat", "Beat Repeat" }, { "Tube", "Dynamic Tube" },
            { "GrainDelay", "Grain Delay" }, { "InstrumentImpulse", "Impulse" }, { "MidiArpeggiator", "Arpeggiator" }, { "FrequencyShifter", "Frequency Shifter" }, { "ProxyAudioEffectDevice", "External Audio Effect" } };
        const auto tag = device.getTagName();
        const auto i = names.find (tag);
        return i != names.end() ? i->second : tag.startsWith ("MxDevice") ? String ("Max for Live device") : tag;
    }

    static juce::MemoryBlock hex (const XmlElement* e)
    {
        juce::MemoryBlock m;
        if (e != nullptr)
            m.loadFromHexString (e->getAllSubText());
        return m;
    }

    /** "e" has the element "Devices" somewhere below. */
    /** PluginFloatParameter: the place of the knob in the plugin, its name, and what moves it. Live only lists the knobs that were touched. */
    void readKnobs (const XmlElement* device, ImportedProject::Plugin& plugin)
    {
        const auto* list = device->getChildByName ("ParameterList");
        if (list == nullptr)
            return;
        for (auto* k : list->getChildIterator())
        {
            const auto index = (int) number (k, "ParameterId", -1);
            const auto* value = k->getChildByName ("ParameterValue");
            const auto lowest = number (value, "MidiControllerRange/Min"), highest = number (value, "MidiControllerRange/Max", 1);
            if (index < 0 || highest <= lowest)
                continue;
            ImportedProject::Plugin::Move move { index, {}, text (k, "ParameterName"), {} };
            for (auto& [beat, v] : control (value, 0).moves)
                move.line.push_back ({ juce::jmax (0.0, beat), juce::jlimit (0.0, 1.0, (v - lowest) / (highest - lowest)) });
            if (move.line.empty())
                continue;
            if (const auto* target = at (value, "AutomationTarget"))
                takenOver.insert (target->getStringAttribute ("Id"));
            plugin.moves.push_back (std::move (move));
        }
    }

    void readDevices (const XmlElement* e, const String& where, bool midi, std::vector<ImportedProject::Plugin>& out, bool on = true)
    {
        const auto* devices = below (e, "Devices");
        if (devices == nullptr)
            return;
        for (auto* d : devices->getChildIterator())
        {
            // older formats do not say what they are. On a MIDI track the first one makes the sound
            const bool played = std::any_of (out.begin(), out.end(), [] (auto& x) { return x.instrument; });
            ImportedProject::Plugin plugin;
            plugin.on = on && flag (d, "On/Manual", true);

            if (auto* branches = d->getChildByName ("Branches"))
            {
                const bool instrument = d->hasTagName ("InstrumentGroupDevice");
                if (branches->getNumChildElements() > 1)
                    p.skipped.add ((d->hasTagName ("DrumGroupDevice") ? "Drum rack" : "Rack") + String (" with ") + String (branches->getNumChildElements()) + " chains on \"" + where + "\""
                                   + (instrument ? ": only its first chain is there" : ": left out"));
                if (branches->getNumChildElements() == 1 || (instrument && branches->getNumChildElements() > 0))
                    readDevices (branches->getFirstChildElement(), where, midi, out, plugin.on);
                continue;
            }

            if (d->hasTagName ("PluginDevice"))
            {
                if (auto* v3 = at (d, "PluginDesc/Vst3PluginInfo"))
                {
                    auto* preset = at (v3, "Preset/Vst3Preset");
                    auto* id = v3->getChildByName ("Uid") != nullptr ? v3->getChildByName ("Uid") : at (preset, "Uid");
                    const auto part = [&] (int i) { return (juce::uint32) text (id, "Fields." + String (i)).getLargeIntValue(); };
                    plugin.format = "VST3";
                    plugin.name = text (v3, "Name");
                    plugin.uid = ImportedProject::Plugin::uidOf (part (0), part (1), part (2), part (3));
                    plugin.instrument = number (v3, "DeviceType") == 1;
                    plugin.component = hex (at (preset, "ProcessorState"));
                    plugin.controller = hex (at (preset, "ControllerState"));
                    plugin.readable = ! plugin.component.isEmpty();
                }
                else if (auto* v2 = at (d, "PluginDesc/VstPluginInfo"))
                {
                    plugin.format = "VST2";
                    plugin.name = text (v2, "PlugName");
                    plugin.old.id = (int) text (v2, "UniqueId").getLargeIntValue();
                    // a block of its own, or for every program a name and all the knobs
                    auto* preset = at (v2, "Preset/VstPreset");
                    plugin.old.block = hex (at (preset, "Buffer"));
                    const auto knobs = (int) number (preset, "ParameterCount"), programs = (int) number (preset, "ProgramCount");
                    if (knobs > 0 && programs > 0 && knobs < 100000 && plugin.old.block.getSize() == (size_t) programs * (28 + 4 * (size_t) knobs))
                    {
                        juce::MemoryInputStream in (std::exchange (plugin.old.block, {}));
                        in.setPosition ((juce::int64) juce::jlimit (0, programs - 1, (int) number (preset, "ProgramNumber")) * (28 + 4 * knobs) + 28);
                        for (int i = 0; i < knobs; ++i)
                            plugin.old.knobs.push_back (juce::jlimit (0.0f, 1.0f, in.readFloat()));
                    }
                    plugin.instrument = midi && ! played;
                }
            }
            else if (d->hasTagName ("AuPluginDevice"))
            {
                plugin.format = "AU";
                plugin.name = text (d, "PluginDesc/AuPluginInfo/Name");
                plugin.instrument = midi && ! played;
            }
            else
            {
                plugin.format = "Ableton Live";
                plugin.name = nameOf (*d);
                plugin.native = true;
                plugin.instrument = d->getTagName().startsWith ("Original") || d->hasTagName ("Operator");
            }
            if (d->hasTagName ("PluginDevice"))
                readKnobs (d, plugin);
            if (plugin.name.isNotEmpty())
                out.push_back (std::move (plugin));
        }
    }

    //==========================================================================
    File sound (const XmlElement* clip, String& wanted)
    {
        const auto* ref = at (clip, "SampleRef/FileRef");
        const auto absolute = text (ref, "Path");
        auto relative = text (ref, "RelativePath");
        // until Live 10, a path was a list of folders with the name apart
        const auto folders = [] (const XmlElement* list)
        {
            StringArray parts;
            if (list != nullptr)
                for (auto* e : list->getChildWithTagNameIterator ("RelativePathElement"))
                    parts.add (e->getStringAttribute ("Dir").isEmpty() ? ".." : e->getStringAttribute ("Dir"));
            return parts;
        };
        const auto name = text (ref, "Name");
        if (name.isNotEmpty() && relative.isEmpty())
        {
            auto parts = folders (at (ref, "RelativePath"));
            parts.add (name);
            relative = parts.joinIntoString ("/");
        }
        wanted = absolute.isNotEmpty() ? absolute : relative;

        for (auto& path : { absolute, relative })
            if (const auto f = finder.find (path); f != File())
                return f;
        if (auto parts = folders (at (ref, "SearchHint/PathHint")); ! parts.isEmpty())
        {
            parts.add (name);
            return finder.find ("/" + parts.joinIntoString ("/"));
        }
        return {};
    }

    /** Beats and seconds of the file. In the end of a warped clip it goes on as between the last two marks. */
    struct Marks
    {
        double tempo = 0;
        warp::Pins pins;
        double first = 0;           ///< the beat of clip time 0

        double timeOf (double beat) const   { return (beat - first) * 60 / tempo; }
    };

    static Marks marksOf (const XmlElement* clip, double seconds)
    {
        std::vector<std::pair<double, double>> m;           // beat, seconds
        if (auto* all = clip->getChildByName ("WarpMarkers"))
            for (auto* w : all->getChildWithTagNameIterator ("WarpMarker"))
                m.push_back ({ w->getDoubleAttribute ("BeatTime"), w->getDoubleAttribute ("SecTime") });
        std::sort (m.begin(), m.end());
        // both have to grow
        std::vector<std::pair<double, double>> good;
        for (auto& x : m)
            if (good.empty() || (x.first > good.back().first + 1.0e-6 && x.second > good.back().second + 1.0e-6))
                good.push_back (x);
        Marks out;
        if (good.size() < 2)
            return out;

        const auto speed = [&] (size_t i) { return (good[i + 1].first - good[i].first) / (good[i + 1].second - good[i].second); };      // beats for a second
        const auto last = good.size() - 2;
        const auto fileStart = good[0].first - good[0].second * speed (0);

        // Is there only one tempo? Then the clip needs no pins
        const auto even = (good[good.size() - 1].first - good[0].first) / (good[good.size() - 1].second - good[0].second);
        if (std::all_of (good.begin(), good.end(), [&] (auto& x) { return std::abs (good[0].second + (x.first - good[0].first) / even - x.second) < 0.0005; })
            && std::abs (speed (last) / even - 1) < 0.002)
        {
            out.tempo = (good.size() > 2 ? even : speed (0)) * 60;
            out.first = good[0].first - good[0].second * out.tempo / 60;
            return out;
        }

        out.tempo = juce::jlimit (1.0, 400.0, good.size() > 2 ? (good[last].first - good[0].first) / (good[last].second - good[0].second) * 60 : even * 60);
        out.first = fileStart;
        std::vector<std::pair<double, double>> ties { { fileStart, 0.0 } };
        ties.insert (ties.end(), good.begin(), good.end() - 1);
        if (seconds > good[last].second)
            ties.push_back ({ good[last].first + (seconds - good[last].second) * speed (last), seconds });
        for (auto& [beat, second] : ties)
            if (second >= 0 && (out.pins.empty() || (out.timeOf (beat) - out.pins.back().time >= warp::closest && second - out.pins.back().source >= warp::closest)))
                out.pins.push_back ({ juce::jmax (0.0, out.timeOf (beat)), second });
        return out;
    }

    /** Calls back for every part that is heard: from "inside" of the clip, "lengthwise" beats, "along" from its beginning. */
    template <typename Callback>
    static void unroll (const XmlElement* clip, double beats, Callback&& each)
    {
        const auto* loop = clip->getChildByName ("Loop");
        const auto from = number (loop, "LoopStart"), to = number (loop, "LoopEnd");
        auto inside = from + number (loop, "StartRelative");
        if (! flag (loop, "LoopOn", false) || to - from < 1.0e-3)
            return each (inside, beats, 0.0);
        double along = 0;
        for (int i = 0; along < beats - 1.0e-6 && i < 20000; ++i)
        {
            const auto part = juce::jmin (to - inside, beats - along);
            if (part > 1.0e-6)
                each (inside, part, along);
            along += juce::jmax (0.0, part);
            inside = from;
        }
    }

    void readAudio (const XmlElement* clip, ImportedProject::Track& track)
    {
        const auto start = number (clip, "CurrentStart"), beats = number (clip, "CurrentEnd") - start;
        const auto name = text (clip, "Name");
        const auto label = "\"" + name + "\" on \"" + track.name + "\"";
        if (beats <= 0)
            return;

        String wanted;
        const auto file = sound (clip, wanted);
        if (file == File())
            return (void) p.skipped.add (label + ": file not found, " + wanted);
        if (! importing::isAudio (file.getFileName()))
            return (void) p.skipped.add (label + ": unsupported format " + file.getFileExtension());

        Item item;
        item.file = file;
        item.name = name.isNotEmpty() ? name : file.getFileNameWithoutExtension();
        item.muted = flag (clip, "Disabled", false);
        item.gainDb = importing::toDb (number (clip, "SampleVolume", 1));
        item.pitch = number (clip, "PitchCoarse") + number (clip, "PitchFine") / 100;
        const auto fadeIn = juce::jmax (0.0, number (clip, "Fades/FadeInLength")), fadeOut = juce::jmax (0.0, number (clip, "Fades/FadeOutLength"));

        const auto rate = number (clip, "SampleRef/DefaultSampleRate");
        const auto marks = flag (clip, "IsWarped", true) ? marksOf (clip, rate > 0 ? number (clip, "SampleRef/DefaultDuration") / rate : 0) : Marks();
        if (marks.tempo > 0)
        {
            const auto mode = (int) number (clip, "WarpMode");
            item.stretch = mode == 3 ? warp::repitch : mode == 0 ? warp::rhythmic : warp::complex;
            if (mode == 3)
                item.pitch = 0;         // there it is the tempo alone that turns the pitch
            item.tempo = marks.tempo;
            item.pins = marks.pins;
            const auto second = 60 / marks.tempo;
            unroll (clip, beats, [&] (double inside, double part, double along)
            {
                auto i = item;
                i.beat = start + along;
                i.offset = marks.timeOf (inside);
                i.length = part * second;
                i.fadeIn = along == 0 ? fadeIn * second : 0;
                i.fadeOut = along + part >= beats - 1.0e-6 ? fadeOut * second : 0;
                track.items.push_back (std::move (i));
            });
            return;
        }

        // Without warp, a transposed clip simply runs faster or slower
        item.beat = start;
        item.offset = number (clip, "Loop/LoopStart") + number (clip, "Loop/StartRelative");
        item.length = tempo.secondsAt (start + beats) - tempo.secondsAt (start);
        item.rate = std::pow (2.0, item.pitch / 12);
        item.keepsPitch = item.pitch == 0;
        item.pitch = 0;
        item.fadeIn = fadeIn / item.rate;
        item.fadeOut = fadeOut / item.rate;
        track.items.push_back (std::move (item));
    }

    void readMidi (const XmlElement* clip, ImportedProject::Track& track)
    {
        ImportedProject::MidiItem out;
        out.position = number (clip, "CurrentStart");
        out.length = number (clip, "CurrentEnd") - out.position;
        out.name = text (clip, "Name");
        if (out.name.isEmpty())
            out.name = track.name;
        if (out.length <= 0)
            return;
        out.muted = flag (clip, "Disabled", false);

        std::vector<edits::PlayedNote> notes;           // in the time of the clip
        if (auto* keys = at (clip, "Notes/KeyTracks"))
            for (auto* k : keys->getChildIterator())
                if (auto* list = k->getChildByName ("Notes"))
                    for (auto* n : list->getChildWithTagNameIterator ("MidiNoteEvent"))
                        if (n->getBoolAttribute ("IsEnabled", true) && n->getDoubleAttribute ("Duration") > 0)
                            notes.push_back ({ juce::jlimit (0, 127, (int) number (k, "MidiKey", 60)), juce::jlimit (1, 127, juce::roundToInt (n->getDoubleAttribute ("Velocity", 100))),
                                               n->getDoubleAttribute ("Time"), n->getDoubleAttribute ("Duration") });
        unroll (clip, out.length, [&] (double inside, double part, double along)
        {
            for (auto n : notes)
                if (n.start >= inside - 1.0e-6 && n.start < inside + part - 1.0e-6)
                {
                    n.length = juce::jmin (n.length, inside + part - n.start);
                    n.start = juce::jmax (0.0, n.start - inside + along);
                    out.notes.push_back (n);
                }
        });
        track.midi.push_back (std::move (out));
    }

    void readClips (const XmlElement* track, ImportedProject::Track& out)
    {
        const auto* sequencer = at (chainOf (track), "MainSequencer");
        for (auto* place : { "Sample/ArrangerAutomation/Events", "ClipTimeable/ArrangerAutomation/Events" })
            if (auto* events = at (sequencer, place))
                for (auto* c : events->getChildIterator())
                {
                    if (c->hasTagName ("AudioClip"))        readAudio (c, out);
                    else if (c->hasTagName ("MidiClip"))    readMidi (c, out);
                }
        if (auto* slots = at (sequencer, "ClipSlotList"))
            for (auto* s : slots->getChildIterator())
                if (auto* v = at (s, "ClipSlot/Value"))
                    inSession += v->getNumChildElements();
        if (auto* lanes = below (track, "TakeLanes"))
            for (auto* l : lanes->getChildIterator())
                if (auto* events = below (l, "Events"))
                    onTakeLanes += events->getNumChildElements();
    }

    //==========================================================================
    void readTracks (const XmlElement* set)
    {
        const auto* list = set->getChildByName ("Tracks");
        if (list == nullptr)
            return;
        std::vector<const XmlElement*> all;
        for (auto* t : list->getChildIterator())
            if (t->getTagName().endsWith ("Track") && chainOf (t) != nullptr)
                all.push_back (t);
        for (auto* t : all)
            collectEnvelopes (t);

        std::map<String, int> byId;
        std::vector<int> returns;
        for (size_t n = 0; n < all.size(); ++n)
        {
            byId[all[n]->getStringAttribute ("Id")] = (int) n;
            if (all[n]->hasTagName ("ReturnTrack"))
                returns.push_back ((int) n);
        }
        std::vector<bool> before;           // which returns take the sound before the fader
        if (auto* pre = set->getChildByName ("SendsPre"))
            for (auto* s : pre->getChildIterator())
                before.push_back (s->getBoolAttribute ("Value"));

        p.tracks.resize (all.size());
        for (size_t n = 0; n < all.size(); ++n)
        {
            auto* x = all[n];
            auto& t = p.tracks[n];
            const auto* chain = chainOf (x);
            const auto* mixer = chain->getChildByName ("Mixer");
            for (auto* name : { "Name/EffectiveName", "Name/UserName", "Name" })
                if (t.name.isEmpty())
                    t.name = text (x, name);
            if (t.name.isEmpty())
                t.name = "Track " + String (n + 1);

            t.isFolder = x->hasTagName ("GroupTrack");
            t.isBus = x->hasTagName ("ReturnTrack");
            t.isMidi = x->hasTagName ("MidiTrack");
            if (const auto g = byId.find (text (x, "TrackGroupId", "-1")); g != byId.end() && g->second != (int) n && all[(size_t) g->second]->hasTagName ("GroupTrack"))
                t.folder = g->second;
            if (const auto c = (int) number (x, "Color", -1); c >= 0 && c < (int) std::size (colours))
                t.colour = colours[c];

            const auto volume = control (at (mixer, "Volume"), 1), pan = control (at (mixer, "Pan"), 0);
            t.volumeDb = importing::toDb (volume.value);
            t.pan = juce::jlimit (-1.0, 1.0, pan.value);
            t.mute = control (at (mixer, "Speaker"), 1).value == 0;
            for (auto& [beat, value] : volume.moves)
                t.automation["volume"].push_back ({ juce::jmax (0.0, beat), automation::faderOf (juce::jmin (6.0, importing::toDb (value))) });
            for (auto& [beat, value] : pan.moves)
                t.automation["pan"].push_back ({ juce::jmax (0.0, beat), (value + 1) / 2 });

            size_t send = 0;
            if (auto* sends = at (mixer, "Sends"))
                for (auto* h : sends->getChildIterator())
                {
                    const auto level = control (h->getChildByName ("Send"), 0).value;
                    if (send < returns.size() && level > 0.00032 && flag (h, "Active", true) && returns[send] != (int) n)
                        p.tracks[(size_t) returns[send]].receives.push_back ({ (int) n, importing::toDb (level), send < before.size() && before[send] });
                    ++send;
                }

            // AudioOut/Master, AudioOut/GroupTrack, AudioOut/None, AudioOut/Track.12/TrackIn
            const auto out = text (chain, "AudioOutputRouting/Target");
            if (out == "AudioOut/None")
                p.skipped.add ("\"" + t.name + "\": went only to its sends, here its output is the master");
            else if ((out == "AudioOut/Master" || out == "AudioOut/Main") && t.folder >= 0)
                t.output = ImportedProject::toMaster;
            else if (out.startsWith ("AudioOut/Track."))
                p.skipped.add ("\"" + t.name + "\": went to another track, here its output is the master");
            if (auto* midiOut = at (chain, "MidiOutputRouting"); t.isMidi && midiOut != nullptr && text (midiOut, "Target").startsWith ("MidiOut/Track."))
                p.skipped.add ("\"" + t.name + "\": played the instrument of another track");

            readDevices (chain->getChildByName ("DeviceChain"), t.name, t.isMidi, t.plugins);
            readClips (x, t);
        }

        // automation of anything else
        for (auto& t : all)
            if (auto* envs = at (t, "AutomationEnvelopes/Envelopes"))
            {
                const auto known = [&] (const char* what) { auto* e = at (chainOf (t), String ("Mixer/") + what + "/AutomationTarget"); return e != nullptr ? e->getStringAttribute ("Id") : String(); };
                const auto volume = known ("Volume"), pan = known ("Pan");
                for (auto* e : envs->getChildIterator())
                    if (const auto id = text (e, "EnvelopeTarget/PointeeId"); id != volume && id != pan && takenOver.count (id) == 0)
                    {
                        p.skipped.add ("Automation of sends or of Live's own devices on \"" + p.tracks[(size_t) byId[t->getStringAttribute ("Id")]].name + "\"");
                        break;
                    }
            }
    }
};
} // namespace

bool importing::readAbleton (const File& als, ImportedProject& p)
{
    juce::FileInputStream in (als);
    if (! in.openedOk())
        return false;
    String text;
    if (in.readByte() == 0x1f)
    {
        in.setPosition (0);
        juce::GZIPDecompressorInputStream unpacked (&in, false, juce::GZIPDecompressorInputStream::gzipFormat);
        text = unpacked.readEntireStreamAsString();
    }
    else
    {
        text = als.loadFileAsString();      // some tools leave it unpacked
    }
    const auto xml = juce::parseXML (text);
    const auto* set = xml != nullptr && xml->hasTagName ("Ableton") ? xml->getChildByName ("LiveSet") : nullptr;
    if (set == nullptr)
        return false;

    Reader r (als, p);
    auto* master = set->getChildByName ("MasterTrack") != nullptr ? set->getChildByName ("MasterTrack") : set->getChildByName ("MainTrack");
    if (master != nullptr && Reader::chainOf (master) != nullptr)
    {
        r.collectEnvelopes (master);
        r.readSong (master);
    }
    r.readTracks (set);

    if (auto* marks = at (set, "Locators/Locators"))
        for (auto* m : marks->getChildIterator())
            p.markers.push_back ({ ::nd::text (m, "Name"), 0, juce::jmax (0.0, number (m, "Time")) });
    if (r.inSession > 0)
        p.skipped.insert (0, String (r.inSession) + " clips of the Session view: only the Arrangement is imported");
    if (r.onTakeLanes > 0)
        p.skipped.add (String (r.onTakeLanes) + " clips on take lanes");
    return true;
}
} // namespace nd
