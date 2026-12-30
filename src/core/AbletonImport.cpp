#include "ProjectImport.h"
#include "Effects.h"
#include "Pads.h"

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

    static double manual (const XmlElement* e, const String& path, double otherwise = 0)     { return number (e, path + "/Manual", otherwise); }

    /** Simpler, Sampler and Drum Sampler with a sound in them become TORCH's sampler. "pan" is what it adds to the panorama of the track. */
    bool readSampler (const XmlElement& d, const String& where, ImportedProject::Plugin& plugin, double& pan)
    {
        using namespace SamplerKnob;
        const auto name = nameOf (d);
        const auto lost = [&] (const String& what) { p.skipped.add (name + " on \"" + where + "\": " + what); };
        auto& knobs = plugin.sampler;
        const XmlElement* source = nullptr;
        if (d.hasTagName ("DrumCell"))
        {
            source = at (&d, "UserSample/Value");
            const auto from = manual (&d, "Voice_PlaybackStart"), decays = manual (&d, "Voice_Envelope_Decay", 60) * 1000, holds = manual (&d, "Voice_Envelope_Hold", 60) * 1000;
            knobs = { { gain, importing::toDb (manual (&d, "Voice_Gain", 1)) + manual (&d, "Volume") }, { pitch, manual (&d, "Voice_Transpose") }, { fine, manual (&d, "Voice_Detune") * 100 },
                      { start, from * 100 }, { end, juce::jmin (1.0, from + manual (&d, "Voice_PlaybackLength", 1)) * 100 },
                      { attack, manual (&d, "Voice_Envelope_Attack") * 1000 }, { velocity, manual (&d, "Voice_VelocityToVolume", 0.5) * 100 } };
            pan = manual (&d, "Pan");
            if (manual (&d, "Voice_Envelope_Mode") >= 0.5)
            {
                knobs[gate] = 1;
                knobs[release] = decays;
            }
            else if (holds < 10000 && decays < 10000)
            {
                knobs[decay] = holds + decays;          // it stays up for a while and then falls. Here it falls all the time
                knobs[sustain] = 0;
            }
            if (flag (&d, "Effect_On/Manual", false))
                lost ("its effect is left out");
            if (flag (&d, "Voice_Filter_On/Manual", false))
                lost ("its filter is left out");
        }
        else if (d.hasTagName ("OriginalSimpler") || d.hasTagName ("MultiSampler"))
        {
            const auto* parts = at (&d, "Player/MultiSampleMap/SampleParts");
            source = parts != nullptr ? parts->getFirstChildElement() : nullptr;
            if (source == nullptr)
                return false;
            if (parts->getNumChildElements() > 1)
                lost ("only the first of its " + String (parts->getNumChildElements()) + " sounds is there");
            const auto frames = number (source, "SampleRef/DefaultDuration");
            const auto first = frames > 0 ? number (source, "SampleStart") / frames : 0.0, last = frames > 0 ? number (source, "SampleEnd", frames) / frames : 1.0;
            const auto from = juce::jlimit (0.0, 1.0, first + (last - first) * manual (&d, "Player/LoopModulators/SampleStart"));
            const auto semitones = manual (&d, "Pitch/TransposeKey") + 60 - number (source, "RootKey", 60);
            knobs = { { gain, manual (&d, "VolumeAndPan/Volume") + importing::toDb (number (source, "Volume", 1)) }, { pitch, semitones },
                      { fine, manual (&d, "Pitch/TransposeFine") + number (source, "Detune") }, { start, from * 100 },
                      { end, juce::jlimit (from, 1.0, from + (last - from) * manual (&d, "Player/LoopModulators/SampleLength", 1)) * 100 },
                      { velocity, manual (&d, "VolumeAndPan/VolumeVelScale", 0.35) * 100 } };
            pan = juce::jlimit (-1.0, 1.0, manual (&d, "VolumeAndPan/Panorama") + number (source, "Panorama"));
            const auto mode = (int) number (&d, "Globals/PlaybackMode");
            if (mode == 1)
            {
                knobs[attack] = manual (&d, "VolumeAndPan/OneShotEnvelope/FadeInTime");
                knobs[release] = manual (&d, "VolumeAndPan/OneShotEnvelope/FadeOutTime");
                knobs[gate] = manual (&d, "VolumeAndPan/OneShotEnvelope/SustainMode") >= 0.5 ? 1 : 0;
            }
            else
            {
                const String shape = "VolumeAndPan/Envelope/";
                knobs[attack] = manual (&d, shape + "AttackTime");
                knobs[decay] = manual (&d, shape + "DecayTime", 600);
                knobs[sustain] = manual (&d, shape + "SustainLevel", 1) * 100;
                knobs[release] = manual (&d, shape + "ReleaseTime", 50);
                knobs[gate] = 1;
            }
            if (mode == 2)
                lost ("its slices are left out, the whole sound is there");
            if (flag (&d, "Player/Reverse/Manual", false))
                lost ("played backwards there, forwards here");
            if (mode == 0 && flag (&d, "Player/LoopModulators/LoopOn/Manual", false))
                lost ("its loop is left out");
            if (flag (&d, "Filter/IsOn/Manual", false))
                lost ("its filter is left out");
        }
        String wanted;
        if (at (source, "SampleRef/FileRef") == nullptr)
            return false;
        plugin.sound = sound (source, wanted);
        if (plugin.sound == File())
        {
            if (wanted.isEmpty())
                return false;
            p.skipped.add (wanted + ": the sound of \"" + where + "\" was not found");
            return false;
        }
        if (! importing::isAudio (plugin.sound.getFileName()))
        {
            p.skipped.add (plugin.sound.getFileName() + ": the sound of \"" + where + "\" is in a format that TORCH does not read");
            plugin.sound = File();
            return false;
        }
        const auto& all = Effect::find (pads::sampler)->knobs;
        for (auto& [k, value] : knobs)
            value = juce::jlimit (all[(size_t) k].low, all[(size_t) k].high, value);
        plugin.format = "TORCH";
        plugin.name = "Sampler";
        plugin.instrument = true;
        plugin.native = false;
        return true;
    }

    /** What the racks of a track had besides their first chain, and what belongs to that one. */
    struct Layers
    {
        std::vector<ImportedProject::Layer> all;
        double volumeDb = 0, pan = 0;
        ImportedProject::Zone zone;
    };

    void readPads (const XmlElement& rack, const String& where, std::vector<ImportedProject::Pad>& out)
    {
        std::set<int> taken;
        for (auto* b : rack.getChildByName ("Branches")->getChildWithTagNameIterator ("DrumBranch"))
        {
            // it is kept upside down: 92 is C1, note 36. 0 is every note
            const auto received = (int) number (b, "BranchInfo/ReceivingNote");
            ImportedProject::Pad pad;
            pad.note = 128 - received;
            pad.name = text (b, "Name/EffectiveName", text (b, "Name/UserName"));
            if (received < 1 || received > 128)
            {
                p.skipped.add ("\"" + pad.name + "\" in the drum rack of \"" + where + "\": plays on every note, left out");
                continue;
            }
            if (! taken.insert (pad.note).second)
            {
                p.skipped.add ("\"" + pad.name + "\" in the drum rack of \"" + where + "\": a second chain on the same note. It sounds and has its track, but the window of the pads only shows the first");
            }
            pad.key = juce::jlimit (0, 127, (int) number (b, "BranchInfo/SendingNote", 60));
            pad.choke = juce::jlimit (0, 16, (int) number (b, "BranchInfo/ChokeGroup"));
            if (const auto c = (int) number (b, "Color", -1); c >= 0 && c < (int) std::size (colours))
                pad.colour = colours[c];
            pad.volumeDb = importing::toDb (manual (b, "MixerDevice/Volume", 1));
            pad.pan = manual (b, "MixerDevice/Panorama");
            pad.mute = ! flag (b, "MixerDevice/Speaker/Manual", true);
            double pan = 0;
            readDevices (b->getChildByName ("DeviceChain"), pad.name.isNotEmpty() ? pad.name : where, true, pad.plugins, true, nullptr, &pan);
            pad.pan = juce::jlimit (-1.0, 1.0, pad.pan + pan);
            if (pad.name.isEmpty())
                for (auto& x : pad.plugins)
                    if (x.instrument && pad.name.isEmpty())
                        pad.name = x.sound != File() ? x.sound.getFileNameWithoutExtension() : x.name;
            out.push_back (std::move (pad));
        }
        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.note < b.note; });
        if (auto* returns = rack.getChildByName ("ReturnBranches"); returns != nullptr && returns->getNumChildElements() > 0)
            p.skipped.add ("The return chains inside the drum rack of \"" + where + "\"");
    }

    /** With "rack", a drum rack among them gives its pads there. */
    void readDevices (const XmlElement* e, const String& where, bool midi, std::vector<ImportedProject::Plugin>& out, bool on = true, std::vector<ImportedProject::Pad>* rack = nullptr, double* pan = nullptr,
                      Layers* layers = nullptr)
    {
        const auto* devices = below (e, "Devices");
        if (devices == nullptr)
            return;
        const auto layersBefore = layers != nullptr ? layers->all.size() : 0;
        size_t heardByAll = 0;              // what comes after a rack with several chains works on all of them
        const auto passOn = [&]
        {
            if (layers != nullptr)
                for (auto i = layersBefore; i < layers->all.size(); ++i)
                    for (auto k = heardByAll; k < out.size(); ++k)
                        layers->all[i].plugins.push_back (out[k]);
        };
        for (auto* d : devices->getChildIterator())
        {
            // older formats do not say what they are. On a MIDI track the first one makes the sound
            const bool played = std::any_of (out.begin(), out.end(), [] (auto& x) { return x.instrument; });
            ImportedProject::Plugin plugin;
            plugin.on = on && flag (d, "On/Manual", true);

            if (auto* branches = d->getChildByName ("Branches"))
            {
                if (d->hasTagName ("DrumGroupDevice") && rack != nullptr && rack->empty() && branches->getNumChildElements() > 0)
                {
                    readPads (*d, where, *rack);
                    midi = midi && rack->empty();       // what follows works on its sound
                    continue;
                }
                const bool instrument = d->hasTagName ("InstrumentGroupDevice");
                if (instrument && layers != nullptr && midi && ! played && (rack == nullptr || rack->empty()))
                {
                    readChains (*branches, where, out, plugin.on, rack, *layers);
                    midi = midi && (rack == nullptr || rack->empty());
                    heardByAll = out.size();
                    continue;
                }
                if (branches->getNumChildElements() > 1)
                    p.skipped.add ((d->hasTagName ("DrumGroupDevice") ? "Drum rack" : "Rack") + String (" with ") + String (branches->getNumChildElements()) + " chains on \"" + where + "\""
                                   + (instrument ? ": only its first chain is there" : ": left out"));
                if (branches->getNumChildElements() == 1 || (instrument && branches->getNumChildElements() > 0))
                    readDevices (branches->getFirstChildElement(), where, midi, out, plugin.on, rack, pan);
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
                double aside = 0;
                if (midi && ! played && readSampler (*d, where, plugin, aside) && pan != nullptr)
                    *pan = aside;
            }
            if (d->hasTagName ("PluginDevice"))
                readKnobs (d, plugin);
            if (plugin.name.isNotEmpty())
                out.push_back (std::move (plugin));
        }
        passOn();
    }

    /** An instrument rack: its first chain goes on in "out" and "rack", and every other one is a layer. */
    void readChains (const XmlElement& branches, const String& where, std::vector<ImportedProject::Plugin>& out, bool on, std::vector<ImportedProject::Pad>* rack, Layers& layers)
    {
        std::vector<const XmlElement*> chains;
        for (auto* b : branches.getChildIterator())
            if (flag (b, "MixerDevice/Speaker/Manual", true))
                chains.push_back (b);
        if (const int silent = branches.getNumChildElements() - (int) chains.size(); silent > 0)
            p.skipped.add (String (silent) + (silent == 1 ? " chain" : " chains") + " of the rack on \"" + where + "\": switched off there, left out");

        const auto began = layers.all.size();
        for (size_t i = 0; i < chains.size(); ++i)
        {
            const auto* b = chains[i];
            const auto volume = importing::toDb (manual (b, "MixerDevice/Volume", 1));
            const auto pan = manual (b, "MixerDevice/Panorama");
            const auto range = [b] (const char* what, const char* end, int usual) { return (int) number (b, String ("ZoneSettings/") + what + "/" + end, usual); };
            const ImportedProject::Zone zone { range ("KeyRange", "Min", 0), range ("KeyRange", "Max", 127), range ("VelocityRange", "Min", 1), range ("VelocityRange", "Max", 127) };
            const auto inside = layers.all.size();
            double aside = 0;
            if (i == 0)
            {
                readDevices (b, where, true, out, on, rack, &aside, &layers);
                // the first of the chains further in may have been changed by them already
                layers.volumeDb += volume;
                layers.pan += pan + aside;
                layers.zone = layers.zone.within (zone);
            }
            else
            {
                ImportedProject::Layer l;
                Layers further;
                readDevices (b, where, true, l.plugins, on, &l.pads, &aside, &further);
                l.volumeDb = volume + further.volumeDb;
                l.pan = pan + aside + further.pan;
                l.zone = zone.within (further.zone);
                if (l.pads.empty() && std::none_of (l.plugins.begin(), l.plugins.end(), [] (auto& x) { return x.instrument; }))
                {
                    p.skipped.add ("Chain " + String ((int) i + 1) + " of the rack on \"" + where + "\": has no instrument, left out");
                    continue;
                }
                layers.all.push_back (std::move (l));
                for (auto& x : further.all)
                    layers.all.push_back (std::move (x));
                // those that were found further in are below this chain's fader as well
                for (auto k = inside + 1; k < layers.all.size(); ++k)
                    lower (layers.all[k], volume, pan, zone);
                continue;
            }
            for (auto k = inside; k < layers.all.size(); ++k)
                lower (layers.all[k], volume, pan, zone);
        }
        if (const auto more = (int) (layers.all.size() - began); more > 0 && chains.size() > 1)
            p.skipped.add ("Rack with " + String ((int) chains.size()) + " chains on \"" + where + "\": every chain is a track of its own here, with the same notes");
    }

    static void lower (ImportedProject::Layer& l, double volumeDb, double pan, const ImportedProject::Zone& zone)
    {
        l.volumeDb += volumeDb;
        l.pan += pan;
        l.zone = l.zone.within (zone);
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
        // a preset counts from the library that it lies in, which is some folders up
        if (file.hasFileExtension ("adg") && relative.isNotEmpty() && ! relative.contains (".."))
            for (auto up = file.getParentDirectory(); up != up.getParentDirectory(); up = up.getParentDirectory())
                if (const auto f = up.getChildFile (relative); f.existsAsFile())
                    return f;
        if (auto parts = folders (at (ref, "SearchHint/PathHint")); ! parts.isEmpty())
        {
            parts.add (name);
            return finder.find ("/" + parts.joinIntoString ("/"));
        }
        return {};
    }

    static importing::Marks marksOf (const XmlElement* clip, double seconds)
    {
        std::vector<std::pair<double, double>> m;           // beat, seconds
        if (auto* all = clip->getChildByName ("WarpMarkers"))
            for (auto* w : all->getChildWithTagNameIterator ("WarpMarker"))
                m.push_back ({ w->getDoubleAttribute ("BeatTime"), w->getDoubleAttribute ("SecTime") });
        std::sort (m.begin(), m.end());
        return importing::marksOf (m, seconds);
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
        const auto marks = flag (clip, "IsWarped", true) ? marksOf (clip, rate > 0 ? number (clip, "SampleRef/DefaultDuration") / rate : 0) : importing::Marks();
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

    void readInstruments (const XmlElement* chain, ImportedProject::Track& t)
    {
        Layers layers;
        double aside = 0;
        readDevices (chain, t.name, t.isMidi, t.plugins, true, &t.pads, &aside, &layers);
        t.volumeDb += layers.volumeDb;
        t.pan = juce::jlimit (-1.0, 1.0, t.pan + layers.pan + aside);
        t.zone = layers.zone;
        t.layers = std::move (layers.all);
        for (auto& l : t.layers)            // they count from the fader of the track, and that one has the first chain in it now
        {
            l.volumeDb -= layers.volumeDb;
            l.pan -= layers.pan + aside;
        }
    }

    /** "S3" is the fourth pair of the sound card, "M4" its fifth channel. */
    static String portOf (const String& target, const char* prefix, bool pairsOnly, int* oneSide = nullptr)
    {
        const auto what = target.fromFirstOccurrenceOf ("/External/", false, false);
        const int n = what.substring (1).getIntValue();
        if (what.length() < 2 || ! what.substring (1).containsOnly ("0123456789") || n > 500)
            return {};
        if (what[0] == 'S')
            return prefix + String (n * 2 + 1) + "+" + String (n * 2 + 2);
        if (what[0] != 'M')
            return {};
        if (! pairsOnly)
            return prefix + String (n + 1);
        if (oneSide != nullptr)
            *oneSide = n % 2 == 0 ? -1 : 1;
        return prefix + String (n / 2 * 2 + 1) + "+" + String (n / 2 * 2 + 2);
    }

    /** "MidiIn/External.Dev:UCX II Midi Port 1{2A39-3F82-0-in-0}/4", the channel from 0, -1: all. */
    static String deviceOf (const String& target, int& channel)
    {
        if (! target.contains ("/External.Dev:"))
            return {};
        const auto rest = target.fromFirstOccurrenceOf ("/External.Dev:", false, false);
        channel = juce::jlimit (0, 16, rest.fromLastOccurrenceOf ("/", false, false).getIntValue() + 1);
        const auto name = rest.upToLastOccurrenceOf ("/", false, false);
        return (name.endsWithChar ('}') ? name.upToLastOccurrenceOf ("{", false, false) : name).trim();
    }

    void readPorts (const XmlElement& chain, ImportedProject::Track& t)
    {
        if (t.isFolder || t.isBus)
        {
            if (const auto to = portOf (text (&chain, "AudioOutputRouting/Target"), "OUT ", true); to.isNotEmpty() && to != "OUT 1+2")
                p.skipped.add ("\"" + t.name + "\": went to " + to + " of the sound card, choose that at AUDIO OUT");
            return;
        }
        auto& ports = t.ports;
        ports.monitored = (int) number (&chain, "MainSequencer/MonitoringEnum", 1) == 0;
        if (t.isMidi)
        {
            ports.midiIn = deviceOf (text (&chain, "MidiInputRouting/Target"), ports.channelIn);
            ports.midiOut = deviceOf (text (&chain, "MidiOutputRouting/Target"), ports.channelOut);
            ports.channelOut = juce::jmax (1, ports.channelOut);
        }
        else
        {
            const auto from = text (&chain, "AudioInputRouting/Target");
            ports.audioIn = portOf (from, "IN ", false);
            if (from.startsWith ("AudioIn/Track.") || from.startsWith ("AudioIn/GroupTrack"))
                p.skipped.add ("\"" + t.name + "\": listened to another track, here it has an input of the sound card");
        }
        int side = 0;
        ports.audioOut = portOf (text (&chain, "AudioOutputRouting/Target"), "OUT ", true, &side);
        if (side != 0)
        {
            t.pan = side;
            for (auto& l : t.layers)
                l.pan = 0;
            t.automation.erase ("pan");
            p.skipped.add ("\"" + t.name + "\": went to output " + String (ports.audioOut.substring (4).getIntValue() + (side > 0 ? 1 : 0)) + " alone, here it is " + ports.audioOut
                           + " with the pan fully to the " + (side < 0 ? "left" : "right"));
        }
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

            readInstruments (chain->getChildByName ("DeviceChain"), t);
            readPorts (*chain, t);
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

/** The XML of a set or a preset. */
static std::unique_ptr<XmlElement> unpackAbleton (const File& als)
{
    juce::FileInputStream in (als);
    if (! in.openedOk())
        return {};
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
    return juce::parseXML (text);
}

/** In a preset the chains of a rack stand beside it, each in a wrapping of its own. This gives the device as it stands in a set. */
static std::unique_ptr<XmlElement> deviceOfPreset (const XmlElement& preset, int depth = 0)
{
    const auto* device = preset.getChildByName ("Device");
    device = device != nullptr ? device->getFirstChildElement() : nullptr;
    if (device == nullptr || depth > 8)
        return {};
    auto out = std::make_unique<XmlElement> (*device);
    const auto* chains = preset.getChildByName ("BranchPresets");
    if (chains == nullptr)
        return out;

    // an instrument rack in which every chain has one key of its own is a rack of drums as well
    std::set<int> keys;
    bool single = out->hasTagName ("InstrumentGroupDevice");
    for (auto* c : chains->getChildIterator())
    {
        const auto low = (int) number (c, "ZoneSettings/KeyRange/Min", -1), high = (int) number (c, "ZoneSettings/KeyRange/Max", -2);
        single = single && low == high && low >= 0 && low < 128;
        keys.insert (low);
    }
    single = single && keys.size() > 1;
    const bool drums = single || out->hasTagName ("DrumGroupDevice");
    if (single)
        out->setTagName ("DrumGroupDevice");

    if (auto* old = out->getChildByName ("Branches"))
        out->removeChildElement (old, true);
    auto* branches = out->createNewChildElement ("Branches");
    const auto put = [] (XmlElement* into, const char* name, const String& value) { into->createNewChildElement (name)->setAttribute ("Value", value); };
    for (auto* c : chains->getChildIterator())
    {
        auto* b = branches->createNewChildElement (drums ? "DrumBranch" : "InstrumentBranch");
        put (b->createNewChildElement ("Name"), "EffectiveName", text (c, "Name"));
        put (b, "Color", text (c, "DocumentColorIndex", text (c, "Color", "-1")));
        auto* info = b->createNewChildElement ("BranchInfo");
        const auto key = (int) number (c, "ZoneSettings/KeyRange/Min");
        put (info, "ReceivingNote", single ? String (128 - key) : text (c, "ZoneSettings/ReceivingNote", "0"));
        put (info, "SendingNote", single ? String (key) : text (c, "ZoneSettings/SendingNote", "60"));
        put (info, "ChokeGroup", text (c, "ZoneSettings/ChokeGroup", "0"));
        auto* mixer = b->createNewChildElement ("MixerDevice");
        if (auto* wrapped = c->getChildByName ("MixerPreset"); wrapped != nullptr && wrapped->getFirstChildElement() != nullptr)
            if (const auto m = deviceOfPreset (*wrapped->getFirstChildElement(), depth + 1))
                for (auto* e : m->getChildIterator())
                    mixer->addChildElement (new XmlElement (*e));
        auto* devices = b->createNewChildElement ("DeviceChain")->createNewChildElement ("Devices");
        if (auto* inside = c->getChildByName ("DevicePresets"))
            for (auto* d : inside->getChildIterator())
                if (auto made = deviceOfPreset (*d, depth + 1))
                    devices->addChildElement (made.release());
    }
    return out;
}

bool importing::readAbletonRack (const File& adg, ImportedProject& p)
{
    p = {};
    p.program = "Ableton Live";
    const auto xml = unpackAbleton (adg);
    const auto* preset = xml != nullptr && xml->hasTagName ("Ableton") ? xml->getFirstChildElement() : nullptr;
    auto device = preset != nullptr ? deviceOfPreset (*preset) : nullptr;
    if (device == nullptr)
        return false;
    XmlElement chain ("DeviceChain");
    chain.createNewChildElement ("Devices")->addChildElement (device.release());

    Reader r (adg, p);
    ImportedProject::Track t;
    t.name = adg.getFileNameWithoutExtension();
    t.isMidi = true;
    r.readInstruments (&chain, t);
    if (t.pads.empty() && t.plugins.empty())
        return false;
    p.tracks.push_back (std::move (t));
    return true;
}

bool importing::readAbleton (const File& als, ImportedProject& p)
{
    const auto xml = unpackAbleton (als);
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
