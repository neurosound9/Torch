#include "AafExport.h"
#include "../core/Routing.h"
#include "../core/Warp.h"
#include "CompoundFile.h"
#include "../core/Automation.h"
#include "../core/Edits.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>

namespace nd::aaf
{
extern const unsigned char dictionary[];
extern const int dictionarySize;

namespace
{
using juce::File;
using juce::int64;
using juce::MemoryBlock;
using juce::MemoryOutputStream;

//==============================================================================
// AAF objects as they are stored: a folder for each, whose stream "properties" lists its values.
// The numbers are from the AAF Object Specification.

MemoryBlock hex (const char* digits)
{
    MemoryBlock b;
    b.loadFromHexString (digits);
    return b;
}

/** A class of the AAF object model. */
MemoryBlock classId (int number)
{
    // 0d010101-0101-NN00-060e-2b3402060101
    auto id = hex ("0101010d01010000060e2b3402060101");
    id[7] = (char) number;
    return id;
}
enum Class { filler = 0x09, operationGroup = 0x0a, sequence = 0x0f, sourceClip = 0x11, timecode = 0x14, transition = 0x17, controlPoint = 0x19,
             essenceData = 0x23, compositionMob = 0x35, masterMob = 0x36, sourceMob = 0x37, timelineSlot = 0x3b, constantValue = 0x3d,
             varyingValue = 0x3e, pcmDescriptor = 0x48 };

template <typename Write>
MemoryBlock bytes (Write&& write)
{
    MemoryOutputStream o;
    write (o);
    return o.getMemoryBlock();
}
MemoryBlock i16 (int v)         { return bytes ([v] (auto& o) { o.writeShort ((short) v); }); }
MemoryBlock i32 (int v)         { return bytes ([v] (auto& o) { o.writeInt (v); }); }
MemoryBlock i64 (int64 v)       { return bytes ([v] (auto& o) { o.writeInt64 (v); }); }
MemoryBlock rational (int a, int b)     { return bytes ([a, b] (auto& o) { o.writeInt (a); o.writeInt (b); }); }
MemoryBlock text (const String& s)
{
    return bytes ([&s] (auto& o)
    {
        const auto utf16 = s.toUTF16();
        for (auto* c = utf16.getAddress(); *c != 0; ++c)
            o.writeShort ((short) *c);
        o.writeShort (0);
    });
}
MemoryBlock now()
{
    return bytes ([] (auto& o)
    {
        const auto t = juce::Time::getCurrentTime();
        o.writeShort ((short) t.getYear());
        for (auto x : { t.getMonth() + 1, t.getDayOfMonth(), t.getHours(), t.getMinutes(), t.getSeconds(), 0 })
            o.writeByte ((char) x);
    });
}

struct Object
{
    Entry& folder;
    struct Property { int pid, format; MemoryBlock data; };
    std::vector<Property> properties;

    Object (Entry& f, int classNumber) : folder (f)     { folder.classId = classId (classNumber); }
    ~Object()
    {
        MemoryOutputStream o;
        o.writeByte (0x4c);
        o.writeByte (0x20);
        o.writeShort ((short) properties.size());
        for (auto& p : properties)
        {
            o.writeShort ((short) p.pid);
            o.writeShort ((short) p.format);
            o.writeShort ((short) p.data.getSize());
        }
        for (auto& p : properties)
            o << p.data;
        folder.stream ("properties", o.getMemoryBlock());
    }
    JUCE_DECLARE_NON_COPYABLE (Object)

    void set (int pid, MemoryBlock data)        { properties.push_back ({ pid, 0x82, std::move (data) }); }

    /** Points to something in the dictionary. The table numbers belong to the dictionary's "referenced properties". */
    void refer (int pid, int table, const char* key)
    {
        properties.push_back ({ pid, 0x02, bytes ([&] (auto& o) { o.writeShort ((short) table); o.writeShort (0x1b01); o.writeByte (16); o << hex (key); }) });
    }
    Entry& child (int pid, const String& name)
    {
        const auto full = name + "-" + String::toHexString (pid);
        properties.push_back ({ pid, 0x22, text (full) });
        return folder.folderNamed (full);
    }
};

/** A list of objects inside another one. */
struct List
{
    List (Object& o, int pid, const String& n) : folder (o.folder), name (n + "-" + String::toHexString (pid))
    {
        o.properties.push_back ({ pid, 0x32, text (name) });
    }
    ~List()
    {
        folder.stream (name + " index", bytes ([this] (auto& o)
        {
            o.writeInt (count);
            o.writeInt (count);
            o.writeInt (-1);
            for (int i = 0; i < count; ++i)
                o.writeInt (i);
        }));
    }
    JUCE_DECLARE_NON_COPYABLE (List)
    Entry& next()       { return folder.folderNamed (name + "{" + String::toHexString (count++) + "}"); }

    Entry& folder;
    const String name;
    int count = 0;
};

/** Objects that are found by a key. */
struct KeyedSet
{
    Entry& folder;
    String name;
    int keyPid, keySize;
    std::vector<MemoryBlock> keys;

    Entry& next (MemoryBlock key)
    {
        keys.push_back (std::move (key));
        return folder.folderNamed (name + "{" + String::toHexString ((int) keys.size() - 1) + "}");
    }
    void finish()
    {
        folder.stream (name + " index", bytes ([this] (auto& o)
        {
            // in the order of their keys, so that a program can search by halving
            std::vector<int> order;
            for (int i = 0; i < (int) keys.size(); ++i)
                order.push_back (i);
            std::sort (order.begin(), order.end(), [this] (int a, int b) { return keys[(size_t) a] != keys[(size_t) b] && std::memcmp (keys[(size_t) a].getData(), keys[(size_t) b].getData(), (size_t) keySize) < 0; });
            o.writeInt ((int) keys.size());
            o.writeInt ((int) keys.size());
            o.writeInt (-1);
            o.writeShort ((short) keyPid);
            o.writeByte ((char) keySize);
            for (auto i : order)
            {
                o.writeInt (i);
                o.writeInt (1);
                o << keys[(size_t) i];
            }
        }));
    }
};

constexpr const char* soundKind     = "e1ebe178ef6cd211807d006008143e6f";
constexpr const char* timecodeKind  = "815e277fe577d211807f006008143e6f";
constexpr const char* gainEffect    = "94a82e9d6809d3118a380050040ef7d2";
constexpr const char* dissolve      = "41ea3b0c05fcd2118a290050040ef7d2";
constexpr const char* amplitude     = "212396e46722d3118a4c0050040ef7d2";
constexpr const char* level         = "202396e46722d3118a4c0050040ef7d2";
constexpr const char* linear        = "a4856c5bde0ed31180a9006008143e6f";
constexpr const char* rationalType  = "0001010300000000060e2b3401040101";

MemoryBlock newMobId()
{
    auto id = hex ("060a2b340101010501010f2013000000");
    const juce::Uuid unique;
    id.append (unique.getRawData(), 16);
    return id;
}

/** Every piece of a track has these two. */
void setKind (Object& o, int64 length, const char* kind = soundKind)
{
    o.refer (0x0201, 2, kind);
    o.set (0x0202, i64 (length));
}

void setMob (Object& o, const String& name, const MemoryBlock& id)
{
    o.set (0x4402, text (name));
    o.set (0x4401, id);
    o.set (0x4405, now());
    o.set (0x4404, now());
}

void setSlot (Object& o, int id, const String& name, int rate, int number)
{
    o.set (0x4801, i32 (id));
    o.set (0x4802, text (name));
    o.set (0x4b02, i64 (0));
    o.set (0x4b01, rational (rate, 1));
    o.set (0x4804, i32 (number));
}

void setSource (Object& o, int64 length, int64 start, const MemoryBlock& mob, int slot)
{
    setKind (o, length);
    o.set (0x1201, i64 (start));
    o.set (0x1101, mob);
    o.set (0x1102, i32 (slot));
}

MemoryBlock rationalValue (double v)
{
    constexpr int unit = 1 << 25;       // leaves room for 36 dB
    return bytes ([v] (auto& o) { o.writeByte (0x4c); o << hex (rationalType); o.writeInt (juce::roundToInt (juce::jlimit (0.0, 60.0, v) * unit)); o.writeInt (unit); });
}

//==============================================================================
/** A sound file with all its channels, each of which becomes a mob of its own. */
struct Sound
{
    String name;
    File file;
    int channels = 1;
    int64 length = 0;               ///< in samples of the AAF
    std::vector<MemoryBlock> mobs;
};

struct Piece
{
    Sound* sound = nullptr;
    int64 start = 0, offset = 0, length = 0, fadeIn = 0, fadeOut = 0;
    bool joined = false;                ///< crosses over into the next one
    double gain = 1;
    int64 end() const                   { return start + length; }
};

String channelName (const String& name, int channel, int channels)
{
    if (channels == 1)  return name;
    if (channels == 2)  return name + (channel == 0 ? ".L" : ".R");
    return name + "." + String (channel + 1);
}

/** The same sound at the rate of the AAF, and with its phase turned over if it has to be. */
/** All channels, or only one of them. */
bool convert (juce::AudioFormatReader& reader, int rate, bool turned, int only, const File& target)
{
    juce::AudioFormatReaderSource source (&reader, false);
    juce::ResamplingAudioSource resampler (&source, false, (int) reader.numChannels);
    resampler.setResamplingRatio (reader.sampleRate / rate);
    resampler.prepareToPlay (8192, rate);
    const auto length = (int64) std::llround ((double) reader.lengthInSamples * rate / reader.sampleRate);

    juce::WavAudioFormat wav;
    auto stream = std::make_unique<juce::FileOutputStream> (target);
    std::unique_ptr<juce::AudioFormatWriter> w (stream->openedOk() ? wav.createWriterFor (stream.get(), rate, only >= 0 ? 1 : reader.numChannels, 24, {}, 0) : nullptr);
    if (w == nullptr)
        return false;
    stream.release();
    juce::AudioBuffer<float> block ((int) reader.numChannels, 8192);
    for (int64 done = 0; done < length; done += 8192)
    {
        juce::AudioSourceChannelInfo info (&block, 0, (int) juce::jmin ((int64) 8192, length - done));
        resampler.getNextAudioBlock (info);
        if (turned)
            block.applyGain (-1.0f);
        juce::AudioBuffer<float> written (block.getArrayOfWritePointers() + juce::jmax (0, only), only >= 0 ? 1 : block.getNumChannels(), block.getNumSamples());
        if (! w->writeFromAudioSampleBuffer (written, 0, info.numSamples))
            return false;
    }
    return true;
}

/** One channel as 24-bit samples, straight from the file into the AAF. */
bool writeChannel (juce::OutputStream& out, const File& file, int channel, int64 length)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr)
        return false;

    constexpr int size = 65536;
    juce::AudioBuffer<float> block ((int) reader->numChannels, size);
    std::vector<juce::uint8> raw ((size_t) size * 3);
    for (int64 done = 0; done < length; done += size)
    {
        const auto n = (int) juce::jmin ((int64) size, length - done);
        block.clear();
        if (! reader->read (&block, 0, n, done, true, true))
            return false;
        auto* in = block.getReadPointer (juce::jmin (channel, block.getNumChannels() - 1));
        for (int i = 0; i < n; ++i)
            juce::ByteOrder::littleEndian24BitToChars (juce::jlimit (-8388608, 8388607, juce::roundToInt (in[i] * 8388608.0)), raw.data() + i * 3);
        if (! out.write (raw.data(), (size_t) n * 3))
            return false;
    }
    return true;
}

//==============================================================================
struct Export
{
    Export (const Document& document, const Input& in, const File& t) : d (document), input (in), target (t) {}

    const Document& d;
    const Input& input;
    const File target;
    int rate = 48000;
    juce::AudioFormatManager formats;
    std::map<String, Sound> sounds;
    juce::OwnedArray<juce::TemporaryFile> converted;

    int64 samples (double seconds) const        { return (int64) std::llround (seconds * rate); }

    /** "side": 1 or 2 for one channel only. */
    Sound* soundFor (const File& file, const String& name, bool turned = false, int side = 0)
    {
        const auto key = file.getFullPathName() + (turned ? " turned" : "") + (side > 0 ? " " + String (side) : String());
        if (auto s = sounds.find (key); s != sounds.end())
            return &s->second;

        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr || reader->lengthInSamples == 0)
            return nullptr;

        Sound s;
        s.name = name;
        s.file = file;
        const int only = side > 0 && reader->numChannels > 1 ? side - 1 : -1;
        s.channels = only >= 0 ? 1 : (int) reader->numChannels;
        s.length = reader->lengthInSamples;
        if (turned || only >= 0 || juce::roundToInt (reader->sampleRate) != rate)
        {
            auto* temp = converted.add (new juce::TemporaryFile (".wav"));
            if (! convert (*reader, rate, turned, only, temp->getFile()))
                return nullptr;
            s.file = temp->getFile();
            s.length = (int64) std::llround ((double) reader->lengthInSamples * rate / reader->sampleRate);
        }
        for (int c = 0; c < s.channels; ++c)
            s.mobs.push_back (newMobId());
        return &(sounds[key] = std::move (s));
    }

    /** The rate that most clips have. */
    void chooseRate()
    {
        std::map<int, int> count;
        for (auto* t : d.tracks())
            if (auto* p = d.activePlaylist (t->id); p != nullptr && t->str ("kind") == "audio")
                for (auto* c : d.childrenOf (p->id))
                    if (std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (input.fileFor (warp::soundOf (d, *c).file))); r != nullptr)
                        ++count[juce::roundToInt (r->sampleRate)];
        int most = 0;
        for (auto [r, n] : count)
            if (n > most)
            {
                most = n;
                rate = r;
            }
    }

    std::vector<Piece> piecesOf (const Entity& track, String& error)
    {
        std::vector<Piece> out;
        if (const auto r = input.rendered.find (track.id); r != input.rendered.end())
        {
            Piece p;
            p.sound = soundFor (r->second, track.str ("name"));
            if (p.sound != nullptr)
            {
                p.length = p.sound->length;
                out.push_back (p);
            }
            return out;
        }
        auto* playlist = d.activePlaylist (track.id);
        if (playlist == nullptr)
            return out;

        for (auto* c : d.childrenOf (playlist->id))
        {
            if (c->flag ("muted") || routing::isInactive (d, track.id))
                continue;
            Piece p;
            p.sound = soundFor (input.fileFor (warp::soundOf (d, *c).file), c->str ("name").isNotEmpty() ? c->str ("name") : track.str ("name"), track.flag ("phase"), (int) c->num ("side"));
            if (p.sound == nullptr)
            {
                error = "A SOUND FILE OF \"" + track.str ("name").toUpperCase() + "\" IS NOT HERE YET";
                return {};
            }
            p.start = samples (edits::beatsToSeconds (d, c->num ("start")));
            const auto from = c->num ("offset"), to = from + c->num ("length");
            const auto lasts = [&, &c = *c] (double a, double b) { return samples (warp::secondsAt (d, c, b) - warp::secondsAt (d, c, a)); };
            p.offset = juce::jmin (samples (warp::soundOf (d, *c).offset), p.sound->length);
            p.length = juce::jmin (lasts (from, to), p.sound->length - p.offset);
            p.fadeIn = juce::jmin (lasts (from, from + c->num ("fadeIn")), p.length);
            p.fadeOut = juce::jmin (lasts (to - c->num ("fadeOut"), to), p.length - p.fadeIn);
            p.gain = juce::Decibels::decibelsToGain (c->num ("gain"));
            if (p.length > 0)
                out.push_back (p);
        }
        std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.start < b.start; });

        // a track of an AAF plays one thing at a time, except while two cross over
        for (size_t i = 0; i + 1 < out.size();)
        {
            auto& a = out[i];
            auto& b = out[i + 1];
            const auto over = a.end() - b.start;
            const auto close = samples (0.003);
            if (over <= 0)
            {
                ++i;
            }
            else if (std::abs (a.fadeOut - over) <= close && std::abs (b.fadeIn - over) <= close && over < b.length && a.fadeIn + over <= a.length)
            {
                a.joined = true;
                a.fadeOut = b.fadeIn = over;
                b.fadeOut = juce::jmin (b.fadeOut, b.length - over);
                ++i;
            }
            else
            {
                // the later one counts
                a.length -= over;
                a.fadeIn = juce::jmin (a.fadeIn, a.length);
                a.fadeOut = juce::jmin (a.fadeOut, a.length - a.fadeIn);
                if (a.length <= 0)      out.erase (out.begin() + (std::ptrdiff_t) i);
                else                    ++i;
            }
        }
        return out;
    }

    /** Clip gain and the track's volume together, as Pro Tools writes it: a line for each clip. */
    void writeClip (Entry& e, const Piece& p, int channel, const automation::Line& volume, double resting)
    {
        const auto beatAt = [&] (int64 sample) { return edits::secondsToBeats (d, (double) sample / rate); };
        const auto factorAt = [&] (int64 sample)
        {
            const auto db = automation::decibelsOf (automation::valueAt (volume, beatAt (sample), resting));
            return db <= -60 ? 0.0 : p.gain * juce::Decibels::decibelsToGain (db);
        };

        automation::Line line;
        if (! volume.empty())
        {
            // a straight way of the fader is a curve in amplitude, so go along in small steps
            for (int64 s = 0; s < p.length; s += rate / 50)
                line.push_back ({ (double) s, factorAt (p.start + s) });
            line.push_back ({ (double) p.length, factorAt (p.end()) });
            line = automation::simplified (line, 0.004);
        }
        else
        {
            line = { { 0, factorAt (p.start) }, { (double) p.length, factorAt (p.end()) } };
        }

        const bool steady = std::all_of (line.begin(), line.end(), [&] (auto& x) { return std::abs (x.value - line.front().value) < 0.0005; });
        const auto writeSource = [&] (Entry& at)
        {
            Object clip (at, sourceClip);
            setSource (clip, p.length, p.offset, p.sound->mobs[(size_t) juce::jmin (channel, p.sound->channels - 1)], 1);
        };
        if (steady && std::abs (line.front().value - 1) < 0.0005)
            return writeSource (e);

        Object effect (e, operationGroup);
        setKind (effect, p.length);
        effect.refer (0x0b01, 4, gainEffect);
        {
            effect.properties.push_back ({ 0x0b03, 0x3a, text ("Parameters-b03") });
            KeyedSet parameters { effect.folder, "Parameters-b03", 0x1b01, 16, {} };
            auto& folder = parameters.next (hex (amplitude));
            if (steady)
            {
                Object value (folder, constantValue);
                value.set (0x4c01, hex (amplitude));
                value.set (0x4d01, rationalValue (line.front().value));
            }
            else
            {
                Object value (folder, varyingValue);
                value.set (0x4c01, hex (amplitude));
                value.refer (0x4e01, 5, linear);
                List points (value, 0x4e02, "PointList");
                for (auto& x : line)
                {
                    Object point (points.next(), controlPoint);
                    point.set (0x1a03, rational ((int) x.beat, (int) p.length));
                    point.set (0x1a02, rationalValue (x.value));
                }
            }
            parameters.finish();
        }
        List inputs (effect, 0x0b02, "InputSegments");
        writeSource (inputs.next());
    }

    static void writeFade (Entry& e, int64 length, bool in, bool both)
    {
        Object t (e, transition);
        setKind (t, length);
        t.set (0x1802, i64 (both ? length / 2 : in ? 0 : length));
        Object effect (t.child (0x1801, "OperationGroup"), operationGroup);
        setKind (effect, length);
        effect.refer (0x0b01, 4, dissolve);
        effect.properties.push_back ({ 0x0b03, 0x3a, text ("Parameters-b03") });
        KeyedSet parameters { effect.folder, "Parameters-b03", 0x1b01, 16, {} };
        {
            Object value (parameters.next (hex (level)), varyingValue);
            value.set (0x4c01, hex (level));
            value.refer (0x4e01, 5, linear);
            List points (value, 0x4e02, "PointList");
            for (int i = 0; i < 2; ++i)
            {
                Object point (points.next(), controlPoint);
                point.set (0x1a03, rational (i, 1));
                point.set (0x1a02, rationalValue (i));
            }
        }
        parameters.finish();
    }

    void writeSequence (Entry& e, const std::vector<Piece>& pieces, int channel, const automation::Line& volume, double resting)
    {
        Object s (e, sequence);
        setKind (s, pieces.empty() ? 0 : pieces.back().end());
        List parts (s, 0x1001, "Components");

        // A fade overlaps with the silence beside the clip, which therefore reaches under it.
        int64 position = 0, under = 0;
        bool joined = false;
        for (auto& p : pieces)
        {
            if (joined)
            {
                writeFade (parts.next(), p.fadeIn, true, true);
            }
            else
            {
                if (const auto silence = under + p.start - position + p.fadeIn; silence > 0)
                {
                    Object f (parts.next(), filler);
                    setKind (f, silence);
                }
                if (p.fadeIn > 0)
                    writeFade (parts.next(), p.fadeIn, true, false);
            }
            writeClip (parts.next(), p, channel, volume, resting);
            position = p.end();
            joined = p.joined;
            under = 0;
            if (! joined && p.fadeOut > 0)
            {
                writeFade (parts.next(), p.fadeOut, false, false);
                under = p.fadeOut;
            }
        }
        if (under > 0)
        {
            Object f (parts.next(), filler);
            setKind (f, under);
        }
    }

    String run()
    {
        formats.registerBasicFormats();
        chooseRate();

        std::vector<std::pair<const Entity*, std::vector<Piece>>> tracks;
        int64 end = 0;
        for (auto* t : d.tracks())
        {
            String error;
            auto pieces = piecesOf (*t, error);
            if (error.isNotEmpty())
                return error;
            if (pieces.empty())
                continue;
            end = juce::jmax (end, pieces.back().end());
            tracks.push_back ({ t, std::move (pieces) });
        }
        if (tracks.empty())
            return "NOTHING TO EXPORT YET";

        Entry root;
        if (! readDictionary (root))
            return "EXPORT FAILED";
        auto& content = root.folderNamed ("Header-2").folderNamed ("Content-3b03");
        KeyedSet mobs { content, "Mobs-1901", 0x4401, 32, {} }, essences { content, "EssenceData-1902", 0x2701, 32, {} };

        writeComposition (mobs, tracks, end);
        for (auto& [key, sound] : sounds)
            for (int c = 0; c < sound.channels; ++c)
                writeSound (mobs, essences, sound, c);
        mobs.finish();
        essences.finish();

        juce::TemporaryFile temp (target);
        {
            juce::FileOutputStream out (temp.getFile());
            if (! out.openedOk() || ! writeCompoundFile (root, out) || out.getStatus().failed())
                return "EXPORT FAILED. IS THERE ENOUGH ROOM ON THE DISK?";
        }
        return temp.overwriteTargetFileWithTemporary() ? String() : String ("EXPORT FAILED. IS THE FILE OPEN SOMEWHERE?");
    }

    void writeComposition (KeyedSet& mobs, const std::vector<std::pair<const Entity*, std::vector<Piece>>>& tracks, int64 end)
    {
        const auto id = newMobId();
        Object mob (mobs.next (id), compositionMob);
        setMob (mob, d.project().str ("name").isNotEmpty() ? d.project().str ("name") : target.getFileNameWithoutExtension(), id);
        mob.set (0x4408, hex ("0201010d01010007060e2b3404010101"));     // the top level
        List slots (mob, 0x4403, "Slots");
        {
            constexpr int frames = 25;
            const auto length = (end * frames + rate - 1) / rate;
            Object slot (slots.next(), timelineSlot);
            setSlot (slot, 1, "Timecode", frames, 1);
            Object t (slot.child (0x4803, "Segment"), timecode);
            setKind (t, length, timecodeKind);
            t.set (0x1501, i64 (0));
            t.set (0x1502, i16 (frames));
            t.set (0x1503, bytes ([] (auto& o) { o.writeByte (0); }));
        }
        int number = 0;
        for (auto& [track, pieces] : tracks)
        {
            const bool rendered = input.rendered.count (track->id) != 0;
            const automation::Target volume { track->id, "volume" };
            const auto line = rendered || automation::isMuted (d, volume) ? automation::Line() : automation::lineOf (d, volume);
            const auto resting = rendered ? automation::faderOf (0) : automation::restingValue (d, volume).value_or (automation::faderOf (0));

            int channels = 1;
            for (auto& p : pieces)
                channels = juce::jmax (channels, p.sound->channels);
            for (int c = 0; c < channels; ++c)
            {
                ++number;
                Object slot (slots.next(), timelineSlot);
                setSlot (slot, number + 1, channelName (track->str ("name"), c, channels), rate, number);
                writeSequence (slot.child (0x4803, "Segment"), pieces, c, line, resting);
            }
        }
    }

    void writeSound (KeyedSet& mobs, KeyedSet& essences, const Sound& sound, int channel)
    {
        const auto name = channelName (sound.name, channel, sound.channels);
        const auto essenceId = newMobId(), nowhere = MemoryBlock (32, true);
        {
            Object mob (mobs.next (sound.mobs[(size_t) channel]), masterMob);
            setMob (mob, name, sound.mobs[(size_t) channel]);
            List slots (mob, 0x4403, "Slots");
            Object slot (slots.next(), timelineSlot);
            setSlot (slot, 1, name, rate, 1);
            Object clip (slot.child (0x4803, "Segment"), sourceClip);
            setSource (clip, sound.length, 0, essenceId, 1);
        }
        {
            Object mob (mobs.next (essenceId), sourceMob);
            setMob (mob, name, essenceId);
            {
                Object p (mob.child (0x4701, "EssenceDescription"), pcmDescriptor);
                p.set (0x3d07, i32 (1));                    // channels
                p.set (0x3d0a, i16 (3));                    // bytes for each sample
                p.set (0x3001, rational (rate, 1));
                p.set (0x3d09, i32 (rate * 3));
                p.set (0x3d01, i32 (24));
                p.set (0x3d03, rational (rate, 1));
                p.set (0x3002, i64 (sound.length));
            }
            List slots (mob, 0x4403, "Slots");
            Object slot (slots.next(), timelineSlot);
            setSlot (slot, 1, name, rate, 1);
            Object clip (slot.child (0x4803, "Segment"), sourceClip);
            setSource (clip, sound.length, 0, nowhere, 0);
        }
        Object data (essences.next (essenceId), essenceData);
        data.set (0x2701, essenceId);
        data.properties.push_back ({ 0x2702, 0x42, bytes ([] (auto& o) { o.writeByte (0x55); o << text ("Data-2702"); }) });
        data.folder.stream ("Data-2702", sound.length * 3, [file = sound.file, channel, length = sound.length] (juce::OutputStream& o) { return writeChannel (o, file, channel, length); });
    }

    /** The part that is the same in every file. */
    static bool readDictionary (Entry& root)
    {
        juce::MemoryInputStream packed (dictionary, (size_t) dictionarySize, false);
        juce::GZIPDecompressorInputStream in (&packed, false, juce::GZIPDecompressorInputStream::zlibFormat);
        const auto readText = [&in] { MemoryBlock b; const auto n = in.readShort(); in.readIntoMemoryBlock (b, n); return n == 0 ? String() : b.toString(); };
        while (! in.isExhausted())
        {
            const auto path = readText();
            auto* folder = &root;
            for (auto& name : juce::StringArray::fromTokens (path, "/", {}))
                if (name.isNotEmpty())
                    folder = &folder->folderNamed (name);
            folder->classId.reset();
            if (in.readIntoMemoryBlock (folder->classId, 16) != 16)
                return ! root.children.empty() && path.isEmpty();
            for (int n = in.readShort(); --n >= 0;)
            {
                const auto name = readText();
                MemoryBlock data;
                const auto size = in.readInt();
                if (size > 0)
                    in.readIntoMemoryBlock (data, size);
                if (name == "properties")
                    setDates (data);
                folder->stream (name, std::move (data));
            }
        }
        return ! root.children.empty();
    }

    /** The dictionary was made on another day. */
    static void setDates (MemoryBlock& properties)
    {
        auto* b = static_cast<juce::uint8*> (properties.getData());
        const auto number = [b] (size_t at) { return b[at] + b[at + 1] * 256; };
        const auto count = (size_t) number (2);
        auto at = 4 + 6 * count;
        for (size_t i = 0; i < count; ++i)
        {
            const auto pid = number (4 + 6 * i), size = number (8 + 6 * i);
            if ((pid == 0x3b02 || pid == 0x3c06) && size == 8)
                properties.copyFrom (now().getData(), (int) at, 8);
            at += (size_t) size;
        }
    }
};
} // namespace

String write (const Document& d, const Input& input, const File& target)
{
    return Export (d, input, target).run();
}
} // namespace nd::aaf
