#include "ProjectImport.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <set>

/** FL Studio projects: a row of events, each with a number and a value. What belongs together stands one after the other:
    first the patterns, then every channel with its sound, then the playlist, then every insert of the mixer with its plugins.
    The numbers are not published by the maker; they are known from open readers of the format, and from projects.

    The playlist of FL Studio lets everything lie on any track, and the sound goes from the channel to the mixer. Here a
    track is one way to the mixer: the audio clips of one playlist track that go to the same insert become a track, and
    so does every instrument. An insert that only one of them goes through is part of that track, any other becomes a bus.
*/
namespace nd
{
using juce::File;
using juce::MemoryBlock;

namespace
{
using Plugin = ImportedProject::Plugin;

/** Numbers from a block, little end first. Beyond its end everything is 0. */
struct Bytes
{
    const juce::uint8* data = nullptr;
    size_t size = 0;

    Bytes() = default;
    Bytes (const void* d, size_t s) : data (static_cast<const juce::uint8*> (d)), size (s) {}

    bool has (size_t at, size_t count) const    { return at <= size && count <= size - at; }
    int byte (size_t at) const                  { return has (at, 1) ? data[at] : 0; }
    int word (size_t at) const                  { return has (at, 2) ? juce::ByteOrder::littleEndianShort (data + at) : 0; }
    juce::uint32 dword (size_t at) const        { return has (at, 4) ? juce::ByteOrder::littleEndianInt (data + at) : 0; }
    int number (size_t at) const                { return (int) dword (at); }
    float real (size_t at) const
    {
        const auto bits = dword (at);
        float f;
        std::memcpy (&f, &bits, sizeof (f));
        return std::isfinite (f) ? f : 0.0f;
    }
    double longReal (size_t at) const
    {
        if (! has (at, 8))
            return 0;
        const auto bits = juce::ByteOrder::littleEndianInt64 (data + at);
        double d;
        std::memcpy (&d, &bits, sizeof (d));
        return std::isfinite (d) ? d : 0.0;
    }
    Bytes part (size_t at, size_t count) const  { return has (at, count) ? Bytes (data + at, count) : Bytes(); }
    MemoryBlock block() const                   { return size > 0 ? MemoryBlock (data, size) : MemoryBlock(); }
};

/** Calls back for every part of "number, length in eight bytes, content". */
template <typename Callback>
void eachPart (Bytes b, size_t at, Callback&& found)
{
    while (b.has (at, 12))
    {
        const auto id = b.dword (at);
        const auto length = (juce::uint64) b.dword (at + 4) | (juce::uint64) b.dword (at + 8) << 32;
        at += 12;
        if (length > b.size - at)
            return;
        found (id, b.part (at, (size_t) length));
        at += (size_t) length;
    }
}

struct Note { double start = 0, length = 0; int channel = 0, key = 60, velocity = 100; };       // beats
struct Pattern { String name; std::vector<Note> notes; };

struct Channel
{
    enum Kind { sampler = 0, native = 2, layer = 3, audioClip = 4, automationClip = 5 };
    int kind = sampler, insert = 0;
    bool on = true, reversed = false;
    String name, path;
    int pan = 6400, volume = 10000, root = 60, colour = -1;
    double cents = 0, longer = 1;       ///< pitch, and how much longer the sound is made
    double beats = 0;                   ///< the whole sound is stretched to this, if it is not 0
    bool resampled = true;              ///< no stretching: the pitch goes with the speed
    std::vector<int> children;          ///< of a layer
    automation::Line line;              ///< of an automation clip
    std::vector<Plugin> plugin;         ///< at most one
};

struct Insert
{
    String name;
    bool on = true, effects = true;
    int colour = -1;
    double volume = 12800, pan = 0;
    std::map<int, Plugin> slots;
    std::map<int, double> levels;       ///< of the ways to other inserts
    std::vector<int> to;
    bool equalised = false;
};

struct Clip { double start = 0, length = 0; int lane = 0, number = 0; bool pattern = false, muted = false; double from = -1, to = -1; };
struct Arrangement { int number = 0; std::vector<Clip> clips; };
struct Lane { String name; bool on = true; };
/** What an automation clip moves. "what" is 0x8000 and more for a knob of a plugin: in a slot of an insert, or if there is no such insert, of the channel "target". */
struct Link
{
    int channel = 0, what = 0, insert = 0, slot = 0, target = 0;
    bool isKnob() const         { return (what & 0x8000) != 0; }
    bool isVolume() const       { return ! isKnob() && (what & 0xff) == 192; }
    bool isPan() const          { return ! isKnob() && (what & 0xff) == 193; }
};

/** The way of all volume knobs: 12800 is 0 dB, and 16000, the end, +5.6 dB. */
double decibels (double volume)
{
    return importing::toDb ((std::pow (11.0, juce::jlimit (0.0, 16000.0, volume) / 12800.0) - 1) / 10);
}

constexpr double loudest = 16000;       ///< the top of a fader in the mixer: 125%, 5.6 dB
constexpr double fullRange = 12800;     ///< what the two knobs of an automation clip go up to
constexpr int usualVolume = 10000;      ///< where the knob of a new channel stands. Audio clips and plugins sound as they are then

/** FL Studio's C5 has the number of our C4, and its notes sound an octave too low here if they keep their numbers. */
constexpr int octaveUp = 12;

struct Reader
{
    const File file;
    ImportedProject& p;
    importing::Finder finder;
    double ppq = 96;
    bool wide = true;                   ///< text with two bytes for a letter
    std::map<int, Pattern> patterns;
    std::map<int, Channel> channels;
    std::vector<Insert> inserts;
    std::vector<Arrangement> arrangements;
    std::map<int, Lane> lanes;          ///< from 0
    std::vector<Link> links;
    MemoryBlock mixer;
    int current = 0;
    std::map<String, double> seconds;   ///< by path
    std::map<int, int> trackOfInsert;

    Reader (const File& f, ImportedProject& project) : file (f), p (project), finder (f.getParentDirectory(), { "Audio", "Samples", "Recorded", "Data" }) {}

    //==========================================================================
    String text (Bytes b) const
    {
        String s;
        if (wide)
        {
            for (size_t i = 0; i + 1 < b.size && b.word (i) != 0; i += 2)
            {
                auto letter = (juce::uint32) b.word (i);
                if (letter >= 0xd800 && letter < 0xdc00 && b.word (i + 2) >= 0xdc00 && b.word (i + 2) < 0xe000)
                {
                    letter = 0x10000 + ((letter - 0xd800) << 10) + ((juce::uint32) b.word (i + 2) - 0xdc00);
                    i += 2;
                }
                if (letter < 0xd800 || letter >= 0xe000)
                    s += juce::String::charToString ((juce::juce_wchar) letter);
            }
            return s.trim();
        }
        for (size_t i = 0; i < b.size && b.byte (i) != 0; ++i)
            s += juce::String::charToString ((juce::juce_wchar) b.byte (i));
        return s.trim();
    }

    static int colourOf (int v)
    {
        const auto r = v & 0xff, g = v >> 8 & 0xff, b = v >> 16 & 0xff;
        // what nobody has chosen is nearly grey
        return juce::jmax (r, g, b) - juce::jmin (r, g, b) < 64 ? -1 : r << 16 | g << 8 | b;
    }

    /** The parts of "Fruity Wrapper", in which every plugin of another maker lives. */
    static void readWrapper (Bytes b, Plugin& plugin)
    {
        Bytes state;
        int code = 0;
        plugin.format = "VST2";
        eachPart (b, 4, [&] (juce::uint32 id, Bytes part)
        {
            if (id == 51 && part.size >= 4)
                code = part.number (0);
            else if (id == 52 && part.size == 16)
            {
                plugin.format = "VST3";
                // Windows writes the first half of the number in groups of 4, 2 and 2 bytes, each from its end
                const auto big = [&] (size_t at) { return juce::ByteOrder::swap (part.dword (at)); };
                plugin.uid = Plugin::uidOf (part.dword (0), (juce::uint32) part.word (4) << 16 | (juce::uint32) part.word (6), big (8), big (12));
            }
            else if (id == 53)
                state = part;
            else if (id == 54)
                plugin.name = String::fromUTF8 (reinterpret_cast<const char*> (part.data), (int) part.size).trim();
        });

        if (plugin.format == "VST3")
        {
            eachPart (state, 4, [&] (juce::uint32 id, Bytes part)
            {
                if (id == 3)
                    plugin.component = part.block();
            });
            plugin.readable = ! plugin.component.isEmpty();
            return;
        }
        plugin.old.id = code;
        // a block of its own at the end, or all the knobs and then the names of the presets
        constexpr size_t head = 21;
        if (const auto length = (size_t) state.dword (9); length > 0 && state.has (head, length))
            plugin.old.block = state.part (head, length).block();
        else if (const auto knobs = (size_t) state.dword (head); length == 0 && knobs > 0 && knobs < 100000 && state.has (head + 8, knobs * 4))
            for (size_t i = 0; i < knobs; ++i)
                plugin.old.knobs.push_back (juce::jlimit (0.0f, 1.0f, state.real (head + 8 + i * 4)));
    }

    void readClips (Bytes b, std::vector<Clip>& out) const
    {
        // the older the program, the shorter a clip. In all of them the third number is the same
        size_t size = 0;
        for (const size_t s : { 32, 60, 80, 64, 72, 88, 96 })
        {
            if (size != 0 || b.size % s != 0)
                continue;
            bool fits = true;
            for (size_t at = 0; at < b.size && fits; at += s)
                fits = b.word (at + 4) == 20480 && b.word (at + 12) < 500;
            if (fits)
                size = s;
        }
        for (size_t at = 0; size > 0 && at < b.size; at += size)
        {
            Clip c;
            c.start = b.dword (at) / ppq;
            c.length = b.dword (at + 8) / ppq;
            const auto number = b.word (at + 6);
            c.pattern = number > 20480;
            c.number = c.pattern ? number - 20480 : number;
            c.lane = 499 - b.word (at + 12);
            c.muted = (b.word (at + 18) & 0x2000) != 0;
            if (c.pattern)
            {
                c.from = b.number (at + 24) > 0 ? b.number (at + 24) / ppq : 0;
            }
            else
            {
                c.from = b.real (at + 24);
                c.to = b.real (at + 28);
            }
            if (c.length > 0)
                out.push_back (c);
        }
    }

    bool readEvents (Bytes b)
    {
        if (! b.has (0, 22) || std::memcmp (b.data, "FLhd", 4) != 0 || b.dword (4) != 6 || std::memcmp (b.data + 14, "FLdt", 4) != 0)
            return false;
        ppq = juce::jmax (1, b.word (12));

        size_t at = 22;
        Pattern* pattern = nullptr;
        Channel* channel = nullptr;
        bool inMixer = false;
        Plugin plugin;                  // of a slot, whose number comes last
        std::vector<std::pair<Plugin, bool>> held;
        String made;                    // the plugin as the program calls it
        int numerator = 4;
        struct Mark { double beat = 0; bool signature = false; };
        std::optional<Mark> mark;

        while (at < b.size)
        {
            const auto id = b.byte (at++);
            Bytes v;
            size_t length = id < 64 ? 1 : id < 128 ? 2 : 4;
            if (id >= 192)
            {
                length = 0;
                for (int shift = 0; shift < 35; shift += 7)
                {
                    const auto part = b.byte (at++);
                    length |= (size_t) (part & 0x7f) << shift;
                    if ((part & 0x80) == 0)
                        break;
                }
            }
            if (! b.has (at, length))
                break;                  // cut off: what was there until here is still good
            v = b.part (at, length);
            at += length;
            const auto n = length == 1 ? v.byte (0) : length == 2 ? v.word (0) : v.number (0);

            switch (id)
            {
                case 199:
                {
                    const auto version = String (reinterpret_cast<const char*> (v.data), v.size);
                    wide = version.getDoubleValue() >= 11.5;
                    break;
                }
                case 156:  p.bpm = juce::jlimit (20.0, 400.0, n / 1000.0); break;
                case 17:   p.beatsInBar = juce::jlimit (1, 32, n); break;
                case 18:   p.beatUnit = n == 2 || n == 8 || n == 16 ? n : 4; break;

                case 65:   pattern = &patterns[n]; break;
                case 193:  if (pattern != nullptr) pattern->name = text (v); break;
                case 224:
                    if (pattern != nullptr)
                        for (size_t i = 0; i + 24 <= v.size; i += 24)
                            if ((v.word (i + 4) & 8) == 0)              // the others only bend a note
                            {
                                Note x { v.dword (i) / ppq, v.dword (i + 8) / ppq, v.word (i + 6), v.word (i + 12), v.byte (i + 21) };
                                if (x.length <= 0)
                                    x.length = 0.25;                    // a step of the sequencer
                                if (x.key < 128)
                                    pattern->notes.push_back (x);
                            }
                    break;

                case 64:   channel = &channels[n]; inMixer = false; made = {}; break;
                case 0:    if (channel != nullptr && ! inMixer) channel->on = n != 0; break;
                case 21:   if (channel != nullptr) channel->kind = n; break;
                case 22:   if (channel != nullptr) channel->insert = juce::jmax (0, (int) (juce::int8) n); break;
                case 104:  if (channel != nullptr) channel->insert = juce::jmax (0, (int) (juce::int16) n); break;     // version 25 has more than 127
                case 70:   if (channel != nullptr) channel->reversed = (n & 2) != 0; break;
                case 94:   if (channel != nullptr) channel->children.push_back (n); break;
                case 135:  if (channel != nullptr) channel->root = juce::jlimit (0, 127, n); break;
                case 196:  if (channel != nullptr) channel->path = text (v); break;
                case 128:  if (channel != nullptr && ! inMixer) channel->colour = colourOf (n); break;
                case 192:  if (channel != nullptr && ! inMixer && channel->name.isEmpty()) channel->name = text (v); break;
                case 219:
                    if (channel != nullptr)
                    {
                        channel->pan = v.number (0);
                        channel->volume = v.number (4);
                    }
                    break;
                case 215:
                    if (channel != nullptr && v.size >= 112)
                    {
                        // version 25 writes the length with a fraction. Then the whole number is far too big for one
                        const auto time = v.dword (96) >= 0x3f000000 ? (double) v.real (96) : (double) v.dword (96);
                        channel->beats = time > 0 && time < 1.0e7 ? time / 192 : 0;
                        channel->cents = juce::jlimit (-2400, 2400, v.number (100));
                        channel->longer = std::pow (2.0, juce::jlimit (-60000, 60000, v.number (104)) / 10000.0);
                        channel->resampled = v.number (108) == 0;
                    }
                    break;
                case 234:
                    if (channel != nullptr)
                    {
                        double beat = 0;
                        const auto count = v.dword (17);
                        for (juce::uint32 i = 0; i < count && v.has (21 + i * (size_t) 24, 24); ++i)
                        {
                            beat += juce::jmax (0.0, v.longReal (21 + i * (size_t) 24));
                            channel->line.push_back ({ beat, juce::jlimit (0.0, 1.0, v.longReal (29 + i * (size_t) 24)) });
                        }
                    }
                    break;

                // a plugin: what it is, its name here, where it is, its settings
                case 201:
                    made = text (v);
                    plugin = {};
                    plugin.name = made;
                    plugin.native = made.isNotEmpty() && made != "Fruity Wrapper";
                    plugin.format = "FL Studio";
                    break;
                case 203:
                    if (! inMixer && channel != nullptr)
                        channel->name = text (v);
                    else if (made == "Fruity Wrapper" && text (v).isNotEmpty())
                        plugin.name = text (v);
                    break;
                case 213:
                    if (made == "Fruity Wrapper")
                        readWrapper (v, plugin);
                    if (! inMixer && channel != nullptr && made.isNotEmpty() && channel->plugin.empty())
                    {
                        plugin.instrument = true;
                        channel->plugin.push_back (std::exchange (plugin, {}));
                        made = {};
                    }
                    break;
                case 98:
                    if (inMixer && ! inserts.empty() && made.isNotEmpty())
                        inserts.back().slots[n] = std::exchange (plugin, {});
                    made = {};
                    break;

                case 99:   arrangements.push_back ({ n, {} }); channel = nullptr; break;
                case 100:  current = n; break;
                case 233:
                    if (arrangements.empty())
                        arrangements.emplace_back();
                    readClips (v, arrangements.back().clips);
                    break;
                case 238:
                    if (const auto lane = v.number (0) - 1; lane >= 0 && lane < 1000 && arrangements.size() <= 1)
                    {
                        lanes[lane].on = v.byte (12) != 0;
                        lastLane = lane;
                    }
                    break;
                case 239:  if (arrangements.size() <= 1) lanes[lastLane].name = text (v); break;

                case 148:  mark = Mark { (v.dword (0) & 0x7ffffff) / ppq, v.dword (0) >= 0x8000000 }; break;
                case 33:   numerator = n; break;
                case 34:
                    if (mark && mark->signature)
                        p.skipped.add ("Time signature " + String (numerator) + "/" + String (n) + " in the middle of the song: TORCH has one for all");
                    break;
                case 205:
                    if (mark && ! mark->signature && arrangements.size() <= 1)
                        p.markers.push_back ({ text (v), 0, mark->beat });
                    mark.reset();
                    break;

                case 236:
                    inserts.emplace_back();
                    inMixer = true;
                    channel = nullptr;
                    made = {};
                    inserts.back().on = (v.dword (4) & 8) != 0;
                    inserts.back().effects = (v.dword (4) & 4) != 0;
                    break;
                case 204:  if (! inserts.empty()) inserts.back().name = text (v); break;
                case 149:  if (! inserts.empty()) inserts.back().colour = colourOf (n); break;
                case 235:
                    if (! inserts.empty())
                        for (size_t i = 0; i < v.size; ++i)
                            if (v.byte (i) != 0)
                                inserts.back().to.push_back ((int) i);
                    break;
                case 225:  mixer = v.block(); break;
                case 227:
                    for (size_t i = 0; i + 20 <= v.size; i += 20)
                        links.push_back ({ v.word (i + 2), v.word (i + 8), v.word (i + 10) >> 6, v.word (i + 10) & 63, v.word (i + 10) });
                    break;
                default: break;
            }
        }
        readMixer();
        return true;
    }

    int lastLane = 0;

    void readMixer()
    {
        const Bytes b (mixer.getData(), mixer.getSize());
        // Inserts are counted from a number that depends on the version. The first volume is the one of the master
        int first = 0x7fffffff;
        for (size_t at = 0; at + 12 <= b.size; at += 12)
            if (b.byte (at + 4) == 192)
                first = juce::jmin (first, b.word (at + 6) >> 6);
        for (size_t at = 0; at + 12 <= b.size; at += 12)
        {
            const auto what = b.byte (at + 4), n = (b.word (at + 6) >> 6) - first, slot = b.word (at + 6) & 63;
            const auto value = b.number (at + 8);
            if (n < 0 || n >= (int) inserts.size())
                continue;
            auto& insert = inserts[(size_t) n];
            if (what <= 1)
            {
                if (const auto s = insert.slots.find (slot); s != insert.slots.end())
                {
                    if (what == 0)
                        s->second.on = value != 0;
                    else
                        s->second.wet = juce::jlimit (0.0, 1.0, value / 12800.0);
                }
            }
            else if (what == 192)                   insert.volume = value;
            else if (what == 193)                   insert.pan = juce::jlimit (-1.0, 1.0, value / 6400.0);
            else if (what >= 64 && what < 192)      insert.levels[what - 64] = value;
            else if (what >= 208 && what <= 210)    insert.equalised = insert.equalised || value != 0;
        }
        for (auto& l : links)
            l.insert -= first;
    }

    //==========================================================================
    /** Where the places are that a path begins with. */
    File sound (const String& path)
    {
        if (path.isEmpty())
            return {};
        if (! path.startsWithChar ('%'))
            return finder.find (path);
        const auto place = path.substring (1).upToFirstOccurrenceOf ("%", false, false);
        const auto rest = path.substring (1).fromFirstOccurrenceOf ("%", false, false).replaceCharacter ('\\', '/').trimCharactersAtStart ("/");
        juce::Array<File> roots;
        if (place.equalsIgnoreCase ("USERPROFILE"))
            roots.add (File::getSpecialLocation (File::userHomeDirectory));
        else if (place.equalsIgnoreCase ("FLStudioUserData"))
            roots.add (File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Image-Line/FL Studio"));
        else if (place.equalsIgnoreCase ("FLStudioFactoryData"))
           #if JUCE_MAC
            for (auto& f : File ("/Applications").findChildFiles (File::findDirectories, false, "FL Studio*.app"))
                roots.add (f.getChildFile ("Contents/Resources/FL"));
           #else
            roots = File::getSpecialLocation (File::globalApplicationsDirectory).getChildFile ("Image-Line").findChildFiles (File::findDirectories, false, "FL Studio*");
           #endif
        for (auto& r : roots)
            if (const auto f = r.getChildFile (rest); f.existsAsFile())
                return f;
        return finder.find (rest);
    }

    double lengthOf (const File& f)
    {
        const auto [i, isNew] = seconds.emplace (f.getFullPathName(), 0.0);
        if (isNew)
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            if (const std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f)); r != nullptr && r->sampleRate > 0)
                i->second = (double) r->lengthInSamples / r->sampleRate;
        }
        return i->second;
    }

    /** The file of a channel, or a line that says why not. */
    File soundOf (const Channel& c)
    {
        const auto f = sound (c.path);
        const auto label = "\"" + c.name + "\"";
        if (f == File())
            p.skipped.addIfNotAlreadyThere (label + ": file not found, " + c.path);
        else if (! importing::isAudio (f.getFileName()))
            p.skipped.addIfNotAlreadyThere (label + ": unsupported format " + f.getFileExtension());
        else
            return f;
        return {};
    }

    //==========================================================================
    struct Made { int insert = 0; double volumeDb = 0; };

    /** A track that goes to an insert. "own" is the gain on top of the insert's. */
    int addTrack (const String& name, int insert, int pan, int colour, bool on, double own = 0)
    {
        ImportedProject::Track t;
        t.name = name;
        t.pan = juce::jlimit (-1.0, 1.0, (pan - 6400) / 6400.0);
        t.mute = ! on;
        t.colour = colour;
        t.volumeDb = own;
        p.tracks.push_back (std::move (t));
        const auto n = (int) p.tracks.size() - 1;
        sources[juce::isPositiveAndBelow (insert, (int) inserts.size()) ? insert : 0].push_back (n);
        return n;
    }

    std::map<int, std::vector<int>> sources;        ///< tracks by insert

    void readAudio (const std::vector<Clip>& clips)
    {
        struct Key
        {
            int lane, insert, pan;
            bool on;
            bool operator< (const Key& o) const { return std::tie (lane, insert, pan, on) < std::tie (o.lane, o.insert, o.pan, o.on); }
        };
        struct Row { int track; double end; };
        std::map<Key, std::vector<const Clip*>> groups;
        for (auto& c : clips)
            if (const auto ch = channels.find (c.number); ! c.pattern && ch != channels.end() && ch->second.kind == Channel::audioClip)
                groups[{ c.lane, ch->second.insert, ch->second.pan, ch->second.on && isLaneOn (c.lane) }].push_back (&c);

        for (auto& [key, all] : groups)
        {
            std::vector<Row> rows;                  // clips that sound at once need tracks of their own
            const auto& first = channels[all.front()->number];
            const auto alone = std::all_of (all.begin(), all.end(), [&] (auto* c) { return c->number == all.front()->number; });
            const auto lane = lanes.find (key.lane);
            const auto insertName = juce::isPositiveAndBelow (key.insert, (int) inserts.size()) && key.insert > 0 ? inserts[(size_t) key.insert].name : String();
            const auto name = lane != lanes.end() && lane->second.name.isNotEmpty() ? lane->second.name : ! alone && insertName.isNotEmpty() ? insertName : first.name;

            for (auto* c : all)
            {
                const auto& ch = channels[c->number];
                const auto f = soundOf (ch);
                if (f == File())
                    continue;
                ImportedProject::Item item;
                item.file = f;
                item.name = ch.name.isNotEmpty() ? ch.name : f.getFileNameWithoutExtension();
                item.beat = c->start;
                item.muted = c->muted;
                item.length = c->length * 60 / p.bpm;
                if (ch.beats > 0)
                    item.rate = lengthOf (f) / (ch.beats * 60 / p.bpm);
                item.rate /= ch.longer;
                if (item.rate < 0.02 || item.rate > 50)
                    item.rate = 1;
                item.keepsPitch = ! ch.resampled;
                item.pitch = ch.cents / 100;
                if (ch.resampled && ch.beats <= 0 && ch.cents != 0)
                {
                    item.rate *= std::pow (2.0, ch.cents / 1200);
                    item.pitch = 0;
                }
                item.offset = c->from > 0 ? c->from / 1000 : 0;       // of the sound as it is in the file
                item.gainDb = decibels (ch.volume) - decibels (usualVolume);
                if (ch.reversed)
                    p.skipped.addIfNotAlreadyThere ("\"" + ch.name + "\": is played backwards there, and forwards here");

                const auto end = c->start + c->length;
                auto row = std::find_if (rows.begin(), rows.end(), [&] (auto& r) { return r.end <= c->start + 0.01; });
                if (row == rows.end())
                {
                    rows.push_back ({ addTrack (name + (rows.empty() ? "" : " " + String (rows.size() + 1)), key.insert, key.pan, first.colour, key.on), 0 });
                    row = rows.end() - 1;
                }
                row->end = end;
                p.tracks[(size_t) row->track].items.push_back (std::move (item));
            }
        }
    }

    bool isLaneOn (int lane) const
    {
        const auto i = lanes.find (lane);
        return i == lanes.end() || i->second.on;
    }

    void readNotes (const std::vector<Clip>& clips)
    {
        std::vector<const Clip*> placed;
        for (auto& c : clips)
            if (c.pattern && patterns.count (c.number) != 0)
                placed.push_back (&c);

        std::map<int, std::vector<int>> layers;         // channel -> the layers that play it
        for (auto& [n, c] : channels)
            if (c.kind == Channel::layer)
                for (auto child : c.children)
                    layers[child].push_back (n);

        for (auto& [n, c] : channels)
        {
            if (c.kind == Channel::layer || c.kind == Channel::audioClip || c.kind == Channel::automationClip)
                continue;
            std::set<int> heard { n };
            if (const auto l = layers.find (n); l != layers.end())
                heard.insert (l->second.begin(), l->second.end());

            std::vector<ImportedProject::MidiItem> parts;
            for (auto* clip : placed)
            {
                ImportedProject::MidiItem m { patternName (clip->number), clip->start, clip->length, {}, clip->muted || ! isLaneOn (clip->lane) };
                for (auto& x : patterns[clip->number].notes)
                {
                    const auto start = x.start - clip->from;
                    if (heard.count (x.channel) != 0 && start > -1.0e-6 && start < clip->length - 1.0e-6)
                        m.notes.push_back ({ x.key, juce::jlimit (1, 127, x.velocity), juce::jmax (0.0, start), juce::jmin (x.length, clip->length - start) });
                }
                if (! m.notes.empty())
                    parts.push_back (std::move (m));
            }
            if (parts.empty())
                continue;

            const auto name = c.name.isNotEmpty() ? c.name : c.plugin.empty() ? "Channel " + String (n + 1) : c.plugin.front().name;
            const auto quieter = decibels (c.volume) - decibels (usualVolume);
            if (c.plugin.empty() && c.path.isNotEmpty())
                if (const auto f = soundOf (c); f != File() && playSampler (c, name, f, parts))
                    continue;

            auto& track = p.tracks[(size_t) addTrack (name, c.insert, c.pan, c.colour, c.on, quieter)];
            track.isMidi = true;
            track.midi = std::move (parts);
            for (auto& part : track.midi)
                for (auto& x : part.notes)
                    if (x.pitch + octaveUp < 128)
                        x.pitch += octaveUp;
            track.plugins = c.plugin;
            for (auto& plugin : track.plugins)
                plugin.place = placeOf (n);
            if (c.plugin.empty())
                p.skipped.add ("\"" + name + "\": its notes are here, but not the sampler that plays them");
        }
    }

    String patternName (int n)
    {
        const auto& name = patterns[n].name;
        return name.isNotEmpty() ? name : "Pattern " + String (n);
    }

    /** Torch has no sampler. A sample that is played by notes becomes a clip for every note, higher and lower with the key. */
    bool playSampler (const Channel& c, const String& name, const File& f, const std::vector<ImportedProject::MidiItem>& parts)
    {
        const auto length = lengthOf (f);
        if (length <= 0)
            return false;
        struct Hit { double beat; int key, velocity; };
        std::vector<Hit> heard, muted;
        for (auto& part : parts)
            for (auto& x : part.notes)
                (part.muted ? muted : heard).push_back ({ part.position + x.start, x.pitch, x.velocity });
        // a chord, or an instrument that sounds for long, is better off as notes
        for (auto* hits : { &heard, &muted })
        {
            std::stable_sort (hits->begin(), hits->end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
            if (hits->size() > 4000 || std::adjacent_find (hits->begin(), hits->end(), [] (auto& a, auto& b) { return b.beat - a.beat < 1.0e-6 && a.key != b.key; }) != hits->end())
                return false;
        }

        auto& track = p.tracks[(size_t) addTrack (name, c.insert, c.pan, c.colour, c.on)];
        for (auto* all : { &heard, &muted })
            for (size_t i = 0; i < all->size(); ++i)
            {
                const auto& hits = *all;
                if (i + 1 < hits.size() && hits[i + 1].beat - hits[i].beat < 1.0e-6)
                    continue;
                ImportedProject::Item item;
                item.file = f;
                item.name = name;
                item.beat = hits[i].beat;
                item.muted = all == &muted;
                item.keepsPitch = false;
                item.rate = juce::jlimit (0.05, 20.0, std::pow (2.0, (hits[i].key - c.root + c.cents / 100) / 12.0));
                item.length = length / item.rate;
                if (i + 1 < hits.size())
                    item.length = juce::jmin (item.length, (hits[i + 1].beat - hits[i].beat) * 60 / p.bpm);
                item.fadeOut = juce::jmin (0.003, item.length / 4);
                // the manual: a new channel stands at -5.2 dB, and together with the usual velocity of 100 it is 8.2 dB
                item.gainDb = decibels (c.volume) + 29 * std::log10 (hits[i].velocity / 127.0);
                track.items.push_back (std::move (item));
            }
        return true;
    }

    //==========================================================================
    static String placeOf (int insert, int slot)        { return "insert " + String (insert) + "/" + String (slot); }
    static String placeOf (int channel)                 { return "channel " + String (channel); }

    std::vector<Plugin> chainOf (int n) const
    {
        std::vector<Plugin> out;
        for (auto& [slot, plugin] : inserts[(size_t) n].slots)
        {
            out.push_back (plugin);
            out.back().place = placeOf (n, slot);
            out.back().on = plugin.on && inserts[(size_t) n].effects;
        }
        return out;
    }

    void readInserts()
    {
        const auto count = (int) inserts.size();
        if (count == 0)
            return;
        // which inserts something goes through, and what else comes into them
        std::map<int, std::vector<int>> into;
        std::set<int> used;
        std::vector<int> open;
        for (auto& [n, tracks] : sources)
            open.push_back (n);
        while (! open.empty())
        {
            const auto n = open.back();
            open.pop_back();
            if (n == 0 || ! used.insert (n).second)
                continue;
            for (auto to : inserts[(size_t) n].to)
                if (to < count && to != n)
                {
                    into[to].push_back (n);
                    open.push_back (to);
                }
        }

        for (auto n : used)
        {
            auto& insert = inserts[(size_t) n];
            const auto name = insert.name.isNotEmpty() ? insert.name : "Insert " + String (n);
            const auto ownTracks = sources.count (n) != 0 ? sources[n] : std::vector<int>();
            int here = -1;
            if (ownTracks.size() == 1 && into[n].empty())
            {
                here = ownTracks.front();
                auto& t = p.tracks[(size_t) here];
                const auto chain = chainOf (n);
                t.plugins.insert (t.plugins.end(), chain.begin(), chain.end());
                t.volumeDb += decibels (insert.volume);
                t.pan = juce::jlimit (-1.0, 1.0, t.pan + insert.pan);
                t.mute = t.mute || ! insert.on;
                if (insert.colour >= 0)
                    t.colour = insert.colour;
            }
            else
            {
                ImportedProject::Track bus;
                bus.name = name;
                bus.isBus = true;
                bus.plugins = chainOf (n);
                bus.volumeDb = decibels (insert.volume);
                bus.pan = insert.pan;
                bus.mute = ! insert.on;
                bus.colour = insert.colour;
                here = (int) p.tracks.size();
                p.tracks.push_back (std::move (bus));
                for (auto t : ownTracks)
                    p.tracks[(size_t) t].output = here;
            }
            trackOfInsert[n] = here;
            if (insert.equalised)
                p.skipped.add ("\"" + name + "\": the equaliser of the mixer");
        }

        for (auto n : used)
        {
            const auto& insert = inserts[(size_t) n];
            auto& track = p.tracks[(size_t) trackOfInsert[n]];
            const auto levelTo = [&] (int to) { const auto i = insert.levels.find (to); return i != insert.levels.end() ? i->second : 12800.0; };
            const auto nameOf = [&] (int to) { return to == 0 ? String ("Master") : p.tracks[(size_t) trackOfInsert[to]].name; };
            // the first way that can be heard is the output
            int output = -1;
            for (auto to : insert.to)
                if (to < count && to != n && levelTo (to) > 0 && (output < 0 || to == 0))
                    output = to;
            if (output < 0)
            {
                track.mute = true;
                p.skipped.add ("\"" + track.name + "\": goes nowhere in the mixer, so it is muted here");
            }
            for (auto to : insert.to)
            {
                if (to >= count || to == n)
                    continue;
                const auto level = levelTo (to);
                if (level <= 0)
                    p.skipped.add ("\"" + track.name + "\" to \"" + nameOf (to) + "\": only a sidechain");
                else if (to == output)
                {
                    track.output = to == 0 ? (int) ImportedProject::toMaster : trackOfInsert[to];
                    if (insert.to.size() == 1)
                        track.volumeDb += decibels (level);
                    else if (level != 12800)
                        p.skipped.add ("\"" + track.name + "\" to \"" + nameOf (to) + "\": goes there with 0 dB instead of " + String (decibels (level), 1) + " dB");
                }
                else if (to == 0)
                    p.skipped.add ("\"" + track.name + "\": a second way to the master");
                else
                    p.tracks[(size_t) trackOfInsert[to]].receives.push_back ({ trackOfInsert[n], decibels (level), false });
            }
        }
        p.masterPlugins = chainOf (0);
        p.masterDb = decibels (inserts[0].volume);
        if (std::abs (p.masterDb) < 0.01)
            p.masterDb = 0;
    }

    /** An automation clip goes over the whole range of what it moves, or over the part that its own two knobs leave.
        Volume and pan of the mixer and the knobs of plugins are taken over. */
    void readAutomation (const std::vector<Clip>& clips)
    {
        std::map<int, std::vector<const Clip*>> byChannel;
        for (auto& c : clips)
            if (const auto ch = channels.find (c.number); ! c.pattern && ! c.muted && ch != channels.end() && ch->second.kind == Channel::automationClip && ! ch->second.line.empty())
                byChannel[c.number].push_back (&c);

        for (auto& [n, placed] : byChannel)
        {
            const auto& ch = channels[n];
            const auto& clipsOfIt = placed;
            /** The line in the song, if "made" says what a value of the clip from 0 to 1 is there. */
            const auto lineOf = [&] (const std::function<double (double)>& made, bool isStraight)
            {
                automation::Line line;
                const auto at = [&] (double v) { return made ((ch.pan + (ch.volume - ch.pan) * v) / fullRange); };
                const auto value = [&] (double beat) { return at (automation::valueAt (ch.line, beat, 0)); };
                for (auto* c : clipsOfIt)
                {
                    const auto from = juce::jmax (0.0, c->from), to = from + c->length;
                    line.push_back ({ c->start, value (from) });
                    for (size_t i = 0; i < ch.line.size(); ++i)
                    {
                        const auto beat = ch.line[i].beat;
                        // a jump needs both its values, a long way one in between: the knob does not turn like the fader
                        if (! isStraight && i > 0 && ch.line[i - 1].beat < beat)
                            for (int k = 1; k < 8; ++k)
                                if (const auto between = ch.line[i - 1].beat + (beat - ch.line[i - 1].beat) * k / 8; between > from && between < to)
                                    line.push_back ({ c->start + between - from, value (between) });
                        if (beat > from && beat < to)
                            line.push_back ({ c->start + beat - from, at (ch.line[i].value) });
                    }
                    line.push_back ({ c->start + c->length, value (to) });
                }
                std::stable_sort (line.begin(), line.end(), [] (auto& a, auto& b) { return a.beat < b.beat; });
                return line;
            };

            bool done = false;
            for (auto& l : links)
            {
                if (l.channel != n)
                    continue;
                if (l.isKnob())
                {
                    ImportedProject::Plugin::Move move;
                    move.index = l.what & 0x7fff;
                    move.byNumber = true;
                    move.line = lineOf ([] (double v) { return juce::jlimit (0.0, 1.0, v); }, true);
                    const auto place = l.insert >= 0 ? placeOf (l.insert, l.slot) : placeOf (l.target);
                    const auto give = [&] (std::vector<Plugin>& chain)
                    {
                        for (auto& plugin : chain)
                            if (! plugin.native && plugin.place == place)
                            {
                                plugin.moves.push_back (move);
                                done = true;
                            }
                    };
                    for (auto& t : p.tracks)
                        give (t.plugins);
                    give (p.masterPlugins);
                    continue;
                }
                const auto t = trackOfInsert.find (l.insert);
                if (t == trackOfInsert.end() || ! (l.isVolume() || l.isPan()))
                    continue;
                auto& track = p.tracks[(size_t) t->second];
                const auto& insert = inserts[(size_t) l.insert];
                if (l.isVolume())
                {
                    const auto besides = track.volumeDb - decibels (insert.volume);
                    track.automation["volume"] = lineOf ([&] (double v) { return automation::faderOf (juce::jlimit (-60.0, 6.0, decibels (v * loudest) + besides)); }, false);
                }
                else
                {
                    const auto besides = track.pan - insert.pan;
                    track.automation["pan"] = lineOf ([&] (double v) { return juce::jlimit (0.0, 1.0, (juce::jlimit (-1.0, 1.0, 2 * v - 1 + besides) + 1) / 2); }, true);
                }
                done = true;
            }
            if (! done)
                p.skipped.add ("\"" + ch.name + "\": automation, only volume and pan in the mixer and the knobs of plugins are taken over");
        }
    }

    bool read()
    {
        MemoryBlock content;
        if (! file.loadFileAsData (content) || ! readEvents ({ content.getData(), content.getSize() }))
            return false;
        std::vector<Clip> clips;
        for (auto& a : arrangements)
            if (a.number == current || arrangements.size() == 1)
                clips = a.clips;
        if (arrangements.size() > 1)
            p.skipped.add (String (arrangements.size() - 1) + " more arrangement(s): only the open one is here");
        std::stable_sort (clips.begin(), clips.end(), [] (auto& a, auto& b) { return a.start < b.start; });

        readNotes (clips);
        readAudio (clips);
        readInserts();
        readAutomation (clips);
        return true;
    }
};

/** The packed project that FL Studio exports: everything lies side by side in it. Unpacked, it stays until the next one comes. */
File unpacked (const File& zip)
{
    juce::ZipFile archive (zip);
    const auto folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("Torch import");
    folder.deleteRecursively();
    const auto place = folder.getChildFile (juce::Uuid().toString());
    if (! place.createDirectory())
        return {};
    File project;
    for (int i = 0; i < archive.getNumEntries(); ++i)
    {
        const auto* entry = archive.getEntry (i);
        const auto name = File::createLegalFileName (entry->filename.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false));
        const bool isProject = name.endsWithIgnoreCase (".flp");
        if (name.isEmpty() || (! isProject && ! importing::isAudio (name)))
            continue;
        const auto to = place.getChildFile (name);
        const std::unique_ptr<juce::InputStream> in (archive.createStreamForEntry (i));
        juce::FileOutputStream out (to);
        if (in == nullptr || ! out.openedOk())
            continue;
        out.writeFromInputStream (*in, -1);
        if (isProject && project == File())
            project = to;
    }
    return project;
}
} // namespace

bool importing::isPackedFlStudio (const File& f)
{
    if (! f.hasFileExtension ("zip"))
        return false;
    const juce::ZipFile archive (f);
    for (int i = 0; i < archive.getNumEntries(); ++i)
        if (archive.getEntry (i)->filename.endsWithIgnoreCase (".flp"))
            return true;
    return false;
}

bool importing::readFlStudio (const File& f, ImportedProject& p)
{
    const auto project = f.hasFileExtension ("zip") ? unpacked (f) : f;
    return project.existsAsFile() && Reader (project, p).read();
}
} // namespace nd
