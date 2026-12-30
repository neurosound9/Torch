#pragma once
#include "Automation.h"
#include "Edits.h"
#include "Warp.h"
#include <functional>

namespace nd
{
/** A project of another program: REAPER (.rpp), Ableton Live (.als), Studio One (.song), Pro Tools (.ptx) or FL Studio (.flp).

    Folders, buses and tracks with names, volume, pan, mute, sends and outputs, every audio clip with its
    position, trimming, gain and fades, notes, markers, and the VST3 plugins with their settings.
    Each program has a file of its own that reads it (ReaperImport.cpp and so on). What becomes of it here is the same for all.
*/
struct ImportedProject
{
    struct Item
    {
        juce::File file;
        String name;
        double position = 0, length = 0, offset = 0, gainDb = 0, fadeIn = 0, fadeOut = 0;     // seconds
        int playlist = 0;       ///< 0 is what the program plays
        double rate = 1, pitch = 0;     ///< changed playback rate, semitones
        bool keepsPitch = true;
        bool muted = false;             ///< it is there, and not heard

        double beat = -1;       ///< where it begins, if the program counts in beats. Otherwise "position" says it
        /** Above 0, the clip follows the tempo of the song: it is warped and was made for this tempo.
            Then offset, length and fades are clip seconds, see Warp.h, and "rate" means nothing. */
        double tempo = 0;
        int stretch = warp::rhythmic;
        warp::Pins pins;
    };

    struct MidiItem
    {
        String name;
        double position = 0, length = 0;            // beats
        std::vector<edits::PlayedNote> notes;       ///< from the start of the item
        bool muted = false;
    };

    struct Send { int from = 0; double gainDb = 0; bool pre = false; };     ///< from: number of a track
    struct Marker { String name; double position = 0; double beat = -1; };  // seconds, or beats

    /** What a VST2 saved: a block in a form of its own, or all its knobs in order, 0 to 1. */
    struct Vst2State
    {
        int id = 0;                     ///< the four letters of the plugin
        juce::MemoryBlock block;
        std::vector<float> knobs;
        bool isEmpty() const            { return block.isEmpty() && knobs.empty(); }
        /** From an .fxp or .fxb file. */
        static Vst2State fromPreset (const juce::MemoryBlock&);
    };

    /** One slot of an effects chain. */
    struct Plugin
    {
        String name, format;            ///< "VST3", "VST2", "JS"...
        int uid = 0;                    ///< of a VST3: the number that a PluginRef has
        bool instrument = false, on = true;
        double wet = 1;                 ///< how much of it is mixed in
        bool readable = false;          ///< the two blocks are what a VST3 saved
        bool native = false;            ///< it exists only in the other program
        juce::MemoryBlock component, controller;
        Vst2State old;                  ///< of a VST2
        String place;                   ///< what the project calls this slot, for those who read it
        juce::MemoryBlock carried;      ///< what became of it for the VST3 of the same plugin, see CarryOver

        /** A knob that is automated, and its way from 0 to 1. */
        struct Move
        {
            int index = -1;             ///< among the knobs of the plugin in the other program
            String id;                  ///< the number that the VST3 itself gives the knob, if the project knows it
            String name;
            bool byNumber = false;      ///< the other program tells nothing but "index"
            automation::Line line;
        };
        std::vector<Move> moves;
        /** Not empty: a sound that is played from notes. It becomes TORCH's own sampler, with these values for its knobs, see SamplerKnob. */
        juce::File sound;
        std::map<int, double> sampler;
        struct Knob { String id, name; };
        std::vector<Knob> knobs;        ///< all that the VST3 on this computer has, in order. Needed for moves without an id
        /** Whether "knobs" is needed to know what moves. */
        bool asksForKnobs() const;
        /** The id of the knob here. Empty if it can't be told. */
        String knobFor (const Move&) const;

        /** From the four numbers of a VST3 class, the way JUCE makes one out of them. */
        static int uidOf (juce::uint32, juce::uint32, juce::uint32, juce::uint32);
        /** From 32 hexadecimal digits. */
        static int uidOf (const String&);
        /** Whether two names mean one plugin: the maker or "x64" may be missing in one of them. */
        static bool isSameName (const String&, const String&);
    };

    /** One pad of a rack of drums. */
    struct Pad
    {
        String name;
        int note = 36, key = 60, choke = 0, colour = -1;
        double volumeDb = 0, pan = 0;
        bool mute = false;
        std::vector<Plugin> plugins;
    };

    /** What a track was connected to on the computer that it comes from: names of ports, see Setup::called(). Empty: nothing special. */
    struct Ports
    {
        String audioIn, audioOut, midiIn, midiOut;      ///< "IN 5", "OUT 7+8", "UCX II Midi Port 1"
        int channelIn = 0, channelOut = 1;              ///< of MIDI. 0: all
        bool monitored = false;                         ///< its input is heard all the time
        bool isEmpty() const        { return audioIn.isEmpty() && audioOut.isEmpty() && midiIn.isEmpty() && midiOut.isEmpty() && ! monitored; }
    };

    /** Which notes reach an instrument. */
    struct Zone
    {
        int low = 0, high = 127, softest = 1, loudest = 127;
        bool has (const edits::PlayedNote& n) const     { return n.pitch >= low && n.pitch <= high && n.velocity >= softest && n.velocity <= loudest; }
        Zone within (const Zone& o) const               { return { juce::jmax (low, o.low), juce::jmin (high, o.high), juce::jmax (softest, o.softest), juce::jmin (loudest, o.loudest) }; }
    };

    /** A further instrument for the same notes. It becomes a track of its own. */
    struct Layer
    {
        String name;
        std::vector<Plugin> plugins;
        std::vector<Pad> pads;
        double volumeDb = 0, pan = 0;       ///< on top of those of the track
        Zone zone;
    };

    enum { asUsual = -1, toMaster = -2 };           ///< outputs: into the folder around it, or past it

    struct Track
    {
        String name;
        std::vector<Plugin> plugins;
        std::vector<Pad> pads;          ///< with any, it becomes a NeuroRack
        double volumeDb = 0, pan = 0;
        bool mute = false;
        bool inactive = false;          ///< silent, and its plugins are not loaded
        std::vector<Item> items;
        std::vector<MidiItem> midi;
        std::vector<Send> receives;
        int folder = -1;                ///< number of the folder track around it
        bool isFolder = false;
        bool isBus = false;             ///< an aux track, even if nothing arrives there
        bool isMidi = false;            ///< even if there is nothing on it
        int output = asUsual;           ///< or the number of a track that is a bus
        int group = -1;                 ///< in "groups"
        int colour = -1;                ///< 0xRRGGBB
        Ports ports;
        Zone zone;                      ///< of its own instrument
        std::vector<Layer> layers;
        std::map<String, automation::Line> automation;      ///< by the key of the target: "volume", "pan"
    };

    /** Tracks that are handled together. */
    struct Group { String name; bool on = true, mix = true, edit = false; };

    std::vector<Group> groups;
    double bpm = 120;
    std::vector<TempoMap::Point> tempo;     ///< if it changes
    int beatsInBar = 0, beatUnit = 4;       ///< 0: not known
    double masterDb = 0;
    std::vector<Track> tracks;
    std::vector<Marker> markers;
    std::vector<Plugin> masterPlugins;
    juce::StringArray skipped;      ///< in plain words, for the person who imports
    String program;                 ///< "Reaper"

    /** Files that do not exist yet: some programs keep the left and right side of a clip in two files. */
    struct Pair { juce::File left, right; };
    std::map<String, Pair> joined;                  ///< by the full path of the file in "items"
    /** Makes such a file. Does nothing for the others. Can be called on any thread. */
    bool prepare (const juce::File&) const;

    /** The endings of the projects that can be read, "rpp;als;song;ptx;flp;zip", and whether a file has one of them. */
    static const char* endings();
    static bool isProject (const juce::File&);
    /** The name of the program that such a file is from. */
    static String programOf (const juce::File&);
    static bool read (const juce::File&, ImportedProject&);

    /** Every file the items use, once. */
    std::vector<juce::File> files() const;

    struct Shared { String name; double seconds = 0; };     ///< shared name and length of an imported file

    /** Where the audio items go. */
    struct Places
    {
        TempoMap tempo;
        std::vector<std::vector<String>> playlists;     ///< by track, then by the item's playlist
        std::vector<std::pair<String, Ports>> ports;            ///< by the id of the track
        std::vector<std::pair<String, String>> samplers;        ///< the full path of a sound, and the insert that plays it
    };
    /** What becomes of a plugin: an insert's "effect", empty if it cannot be used, its "state", and what the person should know. */
    struct Insert { String effect, state, note; };
    using Inserter = std::function<Insert (const Plugin&)>;
    /** Everything except the audio. An empty project also takes over the tempo and the plugins of the master.
        "notes" gets a line for every plugin that is not there as it was. */
    Changes tracksFor (const Document&, Places&, const Inserter& = {}, juce::StringArray* notes = nullptr) const;
    /** The items of one file, once it is there. */
    Changes clipsOf (const juce::File&, const Shared&, const Places&) const;
    /** All at once. */
    Changes toChanges (const Document&, const std::map<String, Shared>& byPath) const;

    int numItems() const;
};

/** What the readers have in common. */
namespace importing
{
bool readReaper (const juce::File&, ImportedProject&);
bool readAbleton (const juce::File&, ImportedProject&);
bool readAbletonRack (const juce::File&, ImportedProject&);     ///< an .adg: one track, with its pads if it is a rack of drums
bool readStudioOne (const juce::File&, ImportedProject&);
bool readProTools (const juce::File&, ImportedProject&);
bool readFlStudio (const juce::File&, ImportedProject&);
bool readDawProject (const juce::File&, ImportedProject&);
bool isPackedFlStudio (const juce::File&);      ///< a .zip with a project of FL Studio in it, the way that program exports one

double toDb (double gain);              ///< from -60 dB on
bool isAudio (const String& fileName);  ///< one of the formats that Torch reads

/** Beats and seconds of the file. In the end of a warped clip it goes on as between the last two marks. */
struct Marks
{
    double tempo = 0;           ///< 0: there are not enough of them
    warp::Pins pins;
    double first = 0;           ///< the beat of clip time 0

    double timeOf (double beat) const   { return (beat - first) * 60 / tempo; }
};
/** From pairs of a beat and a second of the file, in order. The file has so many seconds, 0 if that is not known. */
Marks marksOf (const std::vector<std::pair<double, double>>&, double seconds);
/** What is in a .vstpreset. */
bool readPreset (const juce::MemoryBlock&, ImportedProject::Plugin&);
/** For what is unpacked from a project. The one of the import before goes away. */
juce::File emptyFolder();

/** Finds the audio of a project that may have been moved. */
class Finder
{
public:
    /** "folders" are those next to the project where the program keeps audio. They are searched in depth. */
    Finder (const juce::File& projectFolder, juce::StringArray folders);
    /** A path as the program wrote it, absolute or from the project's folder, of any system. Nothing if it is not there. */
    juce::File find (const String& path);

private:
    juce::File folder;
    juce::StringArray places;
    std::map<String, juce::File> byName;
    bool looked = false;
};
} // namespace importing
} // namespace nd
