#include "ProjectImport.h"
#include "Effects.h"
#include "Pads.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <set>

namespace nd
{
using juce::File;
using juce::StringArray;

namespace importing
{
double toDb (double gain)       { return juce::Decibels::gainToDecibels (std::abs (gain), -60.0); }

bool isAudio (const String& name)
{
    return File::createFileWithoutCheckingPath ("/" + name.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false)).hasFileExtension ("wav;aif;aiff;flac;ogg;mp3");
}

Finder::Finder (const File& f, StringArray p) : folder (f), places (std::move (p)) {}

File Finder::find (const String& path)
{
    const auto local = path.replaceCharacter ('\\', '/');
    if (local.isEmpty())
        return {};
    const bool absolute = local.startsWithChar ('/') || (local.length() > 1 && local[1] == ':');
    if (! absolute)
        if (const auto f = folder.getChildFile (local); f.existsAsFile())
            return f;
    if (absolute && File::isAbsolutePath (path))
        if (const File f (path); f.existsAsFile())
            return f;

    // a project that has moved keeps its audio next to it
    const auto name = local.fromLastOccurrenceOf ("/", false, false);
    const auto parent = local.upToLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("/", false, false);
    if (parent.isNotEmpty() && ! parent.endsWithChar (':') && parent != "..")
        if (const auto f = folder.getChildFile (parent).getChildFile (name); f.existsAsFile())
            return f;
    if (const auto f = folder.getChildFile (name); f.existsAsFile())
        return f;

    if (! looked)
    {
        looked = true;
        int left = 50000;
        for (auto& p : places)
            for (auto& e : juce::RangedDirectoryIterator (folder.getChildFile (p), true, "*", File::findFiles))
            {
                if (--left < 0)
                    break;
                if (isAudio (e.getFile().getFileName()))
                    byName.emplace (e.getFile().getFileName().toLowerCase(), e.getFile());
            }
    }
    const auto i = byName.find (name.toLowerCase());
    return i != byName.end() ? i->second : File();
}
} // namespace importing

int ImportedProject::Plugin::uidOf (juce::uint32 a, juce::uint32 b, juce::uint32 c, juce::uint32 d)
{
    juce::uint32 uid = 0;
    for (auto n : { a, b, c, d })
        uid = uid * 31 + n;
    return (int) uid;
}

int ImportedProject::Plugin::uidOf (const String& hex)
{
    const auto part = [&] (int i) { return (juce::uint32) hex.substring (i * 8, i * 8 + 8).getHexValue32(); };
    return uidOf (part (0), part (1), part (2), part (3));
}

ImportedProject::Vst2State ImportedProject::Vst2State::fromPreset (const juce::MemoryBlock& m)
{
    Vst2State out;
    juce::MemoryInputStream in (m, false);
    const auto word = [&] (juce::int64 at) { in.setPosition (at); return at + 4 <= in.getTotalLength() ? in.readIntBigEndian() : 0; };
    constexpr int file = 0x43636e4b, programBlock = 0x46504368, bankBlock = 0x46424368, program = 0x4678436b, bank = 0x4678426b;   // CcnK FPCh FBCh FxCk FxBk
    const auto kind = word (8);
    if (word (0) != file)
        return out;
    out.id = word (16);

    if (kind == programBlock || kind == bankBlock)
    {
        const auto at = kind == programBlock ? 56 : 156;
        if (const auto size = word (at); size > 0 && at + 4 + size <= in.getTotalLength())
            out.block = { juce::addBytesToPointer (m.getData(), at + 4), (size_t) size };
        return out;
    }
    // a bank with knobs is a row of programs, all of one size
    juce::int64 at = 0;
    if (kind == bank)
        at = 156 + (juce::int64) juce::jlimit (0, juce::jmax (0, word (24) - 1), word (12) >= 2 ? word (28) : 0) * (word (156 + 4) + 8);
    if (word (at) == file && word (at + 8) == program)
        if (const auto n = word (at + 24); n > 0 && at + 56 + 4 * (juce::int64) n <= in.getTotalLength())
        {
            in.setPosition (at + 56);
            for (int i = 0; i < n; ++i)
                out.knobs.push_back (juce::jlimit (0.0f, 1.0f, in.readFloatBigEndian()));
        }
    return out;
}

bool ImportedProject::Plugin::asksForKnobs() const
{
    return std::any_of (moves.begin(), moves.end(), [&] (auto& m) { return format != "VST3" || m.id.isEmpty(); });
}

String ImportedProject::Plugin::knobFor (const Move& move) const
{
    if (format == "VST3" && move.id.isNotEmpty())
        return move.id;
    const auto plain = [] (const String& name) { return name.toLowerCase().retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789"); };
    const auto wanted = plain (move.name);
    const auto* there = move.index >= 0 && move.index < (int) knobs.size() ? &knobs[(size_t) move.index] : nullptr;
    if (move.byNumber)
        return there != nullptr ? there->id : String();
    if (there != nullptr && plain (there->name) == wanted)      // also if neither has a name in Latin letters
        return there->id;

    const Knob* found = nullptr;
    if (wanted.isNotEmpty())
        for (auto& k : knobs)
            if (plain (k.name) == wanted)
            {
                if (found != nullptr)
                    return {};                                  // two knobs of that name: better none than the wrong one
                found = &k;
            }
    if (found != nullptr)
        return found->id;

    // the names of a VST2 are often cut short
    if (there != nullptr && wanted.length() >= 3 && plain (there->name).startsWith (wanted))
        return there->id;
    return {};
}

importing::Marks importing::marksOf (const std::vector<std::pair<double, double>>& m, double seconds)
{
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

bool importing::readPreset (const juce::MemoryBlock& m, ImportedProject::Plugin& plugin)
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

File importing::emptyFolder()
{
    const auto folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("Torch import");
    folder.deleteRecursively();
    const auto place = folder.getChildFile (juce::Uuid().toString());
    place.createDirectory();
    return place;
}

bool ImportedProject::Plugin::isSameName (const String& a, const String& b)
{
    const auto plain = [] (String s)
    {
        for (auto* end : { "(x64)", "_x64", " x64", "-x64", "_64", "(64 bit)", ".64" })
            if (s.endsWithIgnoreCase (end))
                s = s.dropLastCharacters ((int) String (end).length());
        return s.trim().toLowerCase();
    };
    const auto x = plain (a), y = plain (b);
    return x.isNotEmpty() && y.isNotEmpty() && (x == y || (y.length() > 3 && x.endsWith (" " + y)) || (x.length() > 3 && y.endsWith (" " + x)));
}

namespace
{
struct Program { const char* ending; const char* name; bool (*read) (const File&, ImportedProject&); };
constexpr Program programs[] { { "rpp", "Reaper", importing::readReaper }, { "als", "Ableton Live", importing::readAbleton },
                               { "song", "Studio One", importing::readStudioOne }, { "ptx", "Pro Tools", importing::readProTools },
                               { "flp", "FL Studio", importing::readFlStudio }, { "zip", "FL Studio", importing::readFlStudio },
                               { "dawproject", "DAWproject", importing::readDawProject } };

const Program* find (const File& f)
{
    for (auto& p : programs)
        if (f.hasFileExtension (p.ending) && (! f.hasFileExtension ("zip") || importing::isPackedFlStudio (f)))
            return &p;
    return nullptr;
}
} // namespace

const char* ImportedProject::endings()                  { return "rpp;als;song;ptx;flp;zip;dawproject"; }
bool ImportedProject::isProject (const File& f)         { return find (f) != nullptr; }
String ImportedProject::programOf (const File& f)       { auto* p = find (f); return p != nullptr ? p->name : ""; }

/** One line for what happened many times: 'muted clip: 60 times: "a" on "1 dx", ...' */
static StringArray condensed (const StringArray& lines)
{
    const auto splitAt = [] (const String& s) { return s.lastIndexOf (": "); };
    const auto kindOf = [&] (const String& s) { const auto i = splitAt (s); return i < 0 ? s : s.substring (i + 2).startsWith ("file not found, ") ? String ("file not found") : s.substring (i + 2); };
    std::map<String, StringArray> byKind;
    for (auto& s : lines)
        byKind[kindOf (s)].add (s);

    StringArray out;
    std::set<String> said;
    for (auto& s : lines)
    {
        const auto kind = kindOf (s);
        const auto& all = byKind[kind];
        if (all.size() < 6)
        {
            out.add (s);
            continue;
        }
        if (! said.insert (kind).second)
            continue;
        const bool file = kind == "file not found";
        StringArray where;
        for (auto& x : all)
            where.addIfNotAlreadyThere (file ? x.fromLastOccurrenceOf ("file not found, ", false, false) : x.substring (0, splitAt (x)));
        const int shown = file ? 40 : 8;
        out.add (kind + ", " + String (all.size()) + " times: " + where.joinIntoString (", ", 0, shown) + (where.size() > shown ? " and " + String (where.size() - shown) + " more" : String()));
    }
    return out;
}

bool ImportedProject::read (const File& f, ImportedProject& p)
{
    p = {};
    auto* from = find (f);
    if (from == nullptr || ! from->read (f, p))
        return false;
    if (p.program.isEmpty())
        p.program = from->name;
    p.skipped = condensed (p.skipped);
    // Recorded movements have a point for every moment. A tenth of a dB does not need one
    for (auto& t : p.tracks)
        for (auto& [key, line] : t.automation)
            line = automation::simplified (line, 0.004);
    return true;
}

bool ImportedProject::prepare (const File& f) const
{
    const auto i = joined.find (f.getFullPathName());
    if (i == joined.end())
        return true;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> left (formats.createReaderFor (i->second.left)), right (formats.createReaderFor (i->second.right));
    if (left == nullptr || right == nullptr || left->sampleRate != right->sampleRate)
        return false;

    f.getParentDirectory().createDirectory();
    f.deleteFile();
    auto out = f.createOutputStream();
    if (out == nullptr)
        return false;
    juce::WavAudioFormat wav;
    const int bits = left->usesFloatingPointData || right->usesFloatingPointData ? 32 : juce::jlimit (16, 32, (int) juce::jmax (left->bitsPerSample, right->bitsPerSample));
    const std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (out.get(), left->sampleRate, 2, bits, {}, 0));
    if (writer == nullptr)
        return false;
    out.release();

    const auto length = juce::jmax (left->lengthInSamples, right->lengthInSamples);
    juce::AudioBuffer<float> both (2, 65536), one (2, 65536);
    for (juce::int64 at = 0; at < length; at += both.getNumSamples())
    {
        const auto n = (int) juce::jmin ((juce::int64) both.getNumSamples(), length - at);
        for (int c = 0; c < 2; ++c)
        {
            (c == 0 ? left : right)->read (&one, 0, n, at, true, false);
            both.copyFrom (c, 0, one, 0, 0, n);
        }
        if (! writer->writeFromAudioSampleBuffer (both, 0, n))
            return false;
    }
    return true;
}

std::vector<File> ImportedProject::files() const
{
    std::vector<File> out;
    const auto take = [&out] (const File& f)
    {
        if (f != File() && std::find (out.begin(), out.end(), f) == out.end())
            out.push_back (f);
    };
    for (auto& t : tracks)
    {
        for (auto& i : t.items)
            take (i.file);
        for (auto& x : t.plugins)
            take (x.sound);
        for (auto& pad : t.pads)
            for (auto& x : pad.plugins)
                take (x.sound);
    }
    return out;
}

int ImportedProject::numItems() const
{
    size_t n = 0;
    for (auto& t : tracks)
        n += t.items.size() + t.midi.size();
    return (int) n;
}

Changes ImportedProject::tracksFor (const Document& d, Places& places, const Inserter& inserter, StringArray* notes) const
{
    Changes out;
    const auto existing = d.tracks();
    places = {};
    if (existing.empty())
    {
        places.tempo.set (bpm, tempo);
        out = edits::clearTempo (d);
        Props song { { "bpm", bpm } };
        if (beatsInBar > 0)
        {
            song["sigNum"] = beatsInBar;
            song["sigDen"] = beatUnit;
        }
        out.push_back (Change::set (Document::projectId, song));
        for (auto& t : tempo)
            out.push_back (Change::add (newId(), "tempo", { { "start", t.beat }, { "bpm", t.bpm }, { "hold", t.hold } }));
        if (masterDb != 0)
            out.push_back (Change::set (Document::masterId, { { "volume", juce::jlimit (-60.0, 6.0, masterDb) } }));
    }
    else
    {
        places.tempo = d.tempo();
    }

    // what happened to a plugin -> where
    std::vector<std::pair<String, StringArray>> remarks;
    const auto remark = [&] (const String& what, const String& where)
    {
        auto i = std::find_if (remarks.begin(), remarks.end(), [&] (auto& r) { return r.first == what; });
        if (i == remarks.end())
            i = remarks.insert (remarks.end(), { what, {} });
        i->second.addIfNotAlreadyThere (where);
    };
    const auto addLine = [&] (const String& onto, const String& key, const automation::Line& line)
    {
        // two points at one place are a jump. Here the order of points is the order of their places
        double before = -1;
        for (auto& point : line)
        {
            before = juce::jmax (0.0, point.beat, before + 0.005);
            out.push_back (Change::add (newId(), "point", { { "parent", onto }, { "key", key }, { "start", before }, { "value", juce::jlimit (0.0, 1.0, point.value) } }));
        }
    };
    enum class Which { all, effects, instrument };
    const auto insertAll = [&] (const std::vector<Plugin>& chain, const String& onto, const String& where, Which which)
    {
        int count = 0;
        bool played = false;
        for (auto& p : chain)
        {
            if ((which == Which::effects && p.instrument) || (which == Which::instrument && ! p.instrument))
                continue;
            const bool sampler = p.sound != File();
            if (! inserter && ! sampler)
                continue;
            const auto made = sampler ? Insert { pads::sampler, {}, {} } : inserter (p);
            if (made.note.isNotEmpty())
                remark (made.note, where);
            const auto ref = PluginRef::parse (made.effect);
            if (! ref && ! sampler)
                continue;
            const bool instrument = sampler || ref->instrument;
            if (instrument && (which == Which::effects || played))
                { remark (p.name + (played ? ": a track has one instrument" : ": an instrument, and this is not a MIDI track"), where); continue; }
            if (count == edits::maxInserts)
                { remark (p.name + ": a track has room for " + String (edits::maxInserts) + " plugins", where); continue; }
            if (p.wet < 0.995)
                remark (p.name + ": was mixed in with " + String (juce::roundToInt (p.wet * 100)) + "%, here it is heard fully", where);
            played = played || instrument;
            Props props { { "parent", onto }, { "effect", made.effect }, { "on", p.on }, { "order", instrument ? -1.0 : (double) count } };
            if (made.state.isNotEmpty())
                props["state"] = props["origin"] = made.state;
            const auto insert = newId();
            if (sampler)
            {
                auto& all = Effect::find (pads::sampler)->knobs;
                for (auto& [k, value] : p.sampler)
                    props["p" + String (k)] = all[(size_t) k].toProportion (value);
                places.samplers.push_back ({ p.sound.getFullPathName(), insert });
            }
            out.push_back (Change::add (insert, "insert", props));
            ++count;

            StringArray lost;
            bool byNumber = false;
            for (auto& move : p.moves)
            {
                const auto key = p.knobFor (move);
                byNumber = byNumber || (move.byNumber && key.isNotEmpty());
                if (key.isEmpty())
                    lost.addIfNotAlreadyThere (move.name.isNotEmpty() ? move.name : "knob " + String (move.index + 1));
                else
                    addLine (insert, key, automation::simplified (move.line, 0.004));
            }
            if (! lost.isEmpty())
                remark (p.name + ": automation of " + lost.joinIntoString (", ") + " could not be matched to a knob", where);
            if (byNumber)
                remark (p.name + ": the project only knows the number of an automated knob, not its name. Check that the right one moves", where);
        }
    };
    if (existing.empty() && d.insertsOf (Document::masterId).empty())
        insertAll (masterPlugins, Document::masterId, "Master", Which::effects);
    else if (inserter)
        for (auto& p : masterPlugins)
            remark (p.name + ": the master of this project keeps its own plugins", "Master");

    auto order = existing.empty() ? 0.0 : existing.back()->num ("order") + 1.0;
    int number = nextTrackNumber (d);

    // In REAPER one track can be anything at once. Here a folder, an aux, an audio and a MIDI track are different ones.
    std::map<int, String> folderIds, auxIds, soundIds;
    // the tracks whose fader is the one of the original
    std::map<int, std::vector<String>> faders;
    for (int n = 0; n < (int) tracks.size(); ++n)
    {
        auto& t = tracks[(size_t) n];
        const auto shade = trackColour (number);
        number += t.colour < 0 ? 1 : 0;
        const auto add = [&] (const String& name, const char* kind, bool withLevels, int folder)
        {
            const auto id = newId();
            Props p { { "name", name }, { "kind", kind }, { "order", order++ }, { "colour", t.colour >= 0 ? anyColour + t.colour : shade } };
            if (const auto f = folderIds.find (folder); f != folderIds.end())
                p["folder"] = f->second;
            if (withLevels)
            {
                p["volume"] = juce::jlimit (-60.0, 6.0, t.volumeDb);
                p["pan"] = t.pan;
                p["mute"] = t.mute;
                p["inactive"] = t.inactive;
            }
            out.push_back (Change::add (id, "track", p));
            if (withLevels)
                faders[n].push_back (id);
            return id;
        };

        int around = t.folder;
        if (t.isFolder)
        {
            folderIds[n] = add (t.name, "folder", true, t.folder);
            around = n;
            insertAll (t.plugins, folderIds[n], t.name, Which::effects);
        }
        // a track that only has an instrument is there to be played
        const bool midi = t.isMidi || ! t.pads.empty() || ! t.midi.empty() || (! t.isFolder && t.items.empty()
                                               && std::any_of (t.plugins.begin(), t.plugins.end(), [] (auto& p) { return p.instrument; }));
        const bool aux = ! t.isFolder && t.items.empty() && ! midi && (t.isBus || ! t.receives.empty());
        if (aux)
        {
            auxIds[n] = add (t.name, "aux", true, around);
            insertAll (t.plugins, auxIds[n], t.name, Which::effects);
        }

        std::vector<String> playlists;
        if (! t.items.empty() || (! aux && ! t.isFolder && ! midi))
        {
            int last = 0;
            for (auto& i : t.items)
                last = juce::jmax (last, i.playlist);
            const auto track = add (t.name, "audio", ! t.isFolder, around);
            soundIds[n] = track;
            for (int k = 0; k <= last; ++k)
            {
                playlists.push_back (newId());
                out.push_back (Change::add (playlists.back(), "playlist", { { "parent", track }, { "order", k },
                                                                            { "name", t.name + "." + String (k + 1).paddedLeft ('0', 2) } }));
            }
            out.push_back (Change::set (track, { { "playlist", playlists[0] } }));
            if (! t.isFolder)
                insertAll (t.plugins, track, t.name, Which::effects);
        }
        places.playlists.push_back (playlists);

        if (midi)
        {
            const auto name = t.name + (t.items.empty() ? "" : " MIDI");
            const auto track = add (name, "midi", ! t.isFolder, around);
            if (t.items.empty() && ! t.isFolder)
                soundIds[n] = track;
            const auto fill = [&] (const String& id, const String& where, const std::vector<Plugin>& chain, const std::vector<Pad>& all, const Zone& zone)
            {
                if (! all.empty())
                    out.push_back (Change::set (id, { { "rack", true } }));
                insertAll (chain, id, where, t.isFolder ? Which::instrument : all.empty() ? Which::all : Which::effects);
                for (auto& pad : all)
                {
                    const auto made = newId();
                    out.push_back (Change::add (made, "track", { { "name", pad.name }, { "kind", "midi" }, { "order", order++ }, { "folder", id }, { "pad", pad.note }, { "padKey", pad.key }, { "choke", pad.choke },
                                                                 { "colour", pad.colour >= 0 ? anyColour + pad.colour : t.colour >= 0 ? anyColour + t.colour : shade },
                                                                 { "volume", juce::jlimit (-60.0, 6.0, pad.volumeDb) }, { "pan", juce::jlimit (-1.0, 1.0, pad.pan) }, { "mute", pad.mute } }));
                    insertAll (pad.plugins, made, where + ": " + pad.name, Which::all);
                }
                for (auto& m : t.midi)
                {
                    if (m.length < 0.001)
                        continue;
                    const auto clip = newId();
                    out.push_back (Change::add (clip, "midi", { { "parent", id }, { "name", m.name }, { "start", m.position }, { "length", m.length }, { "muted", m.muted } }));
                    for (auto& note : m.notes)
                        if (zone.has (note))
                            out.push_back (Change::add (newId(), "note", { { "parent", clip }, { "pitch", note.pitch }, { "velocity", note.velocity },
                                                                           { "start", note.start }, { "length", note.length } }));
                }
            };
            fill (track, t.name, t.plugins, t.pads, t.zone);
            for (size_t k = 0; k < t.layers.size(); ++k)
            {
                auto& l = t.layers[k];
                const auto called = name + " " + String ((int) k + 2);
                const auto id = add (called, "midi", true, around);
                out.push_back (Change::set (id, { { "volume", juce::jlimit (-60.0, 6.0, t.volumeDb + l.volumeDb) }, { "pan", juce::jlimit (-1.0, 1.0, t.pan + l.pan) } }));
                fill (id, called, l.plugins, l.pads, l.zone);
                auto same = t.ports;
                same.midiOut.clear();           // or an outer device would get every note twice
                if (! same.isEmpty())
                    places.ports.push_back ({ id, same });
            }
        }
        if (const auto own = soundIds.find (n); own != soundIds.end() && ! t.ports.isEmpty())
            places.ports.push_back ({ own->second, t.ports });
    }

    const auto oneOf = [&] (int n, std::initializer_list<const std::map<int, String>*> maps)
    {
        for (auto* m : maps)
            if (const auto i = m->find (n); i != m->end())
                return i->second;
        return String();
    };
    for (int n = 0; n < (int) tracks.size(); ++n)
    {
        auto& t = tracks[(size_t) n];
        double at = 0;
        if (const auto bus = oneOf (n, { &auxIds, &folderIds }); bus.isNotEmpty())
            for (auto& r : t.receives)
                if (const auto from = oneOf (r.from, { &soundIds, &auxIds, &folderIds }); from.isNotEmpty() && r.from != n)
                    out.push_back (Change::add (newId(), "send", { { "parent", from }, { "to", bus }, { "level", juce::jlimit (-60.0, 6.0, r.gainDb) },
                                                                   { "pre", r.pre }, { "order", at++ } }));

        const auto to = t.output == toMaster ? String (Document::masterId) : oneOf (t.output, { &auxIds, &folderIds });
        for (auto& id : faders[n])
        {
            if (to.isNotEmpty() && t.output != n)
                out.push_back (Change::set (id, { { "output", to } }));
            for (auto& [key, line] : t.automation)
                addLine (id, key, line);
        }
    }
    for (int g = 0; g < (int) groups.size(); ++g)
    {
        std::vector<String> members;
        for (int n = 0; n < (int) tracks.size(); ++n)
            if (tracks[(size_t) n].group == g)
                members.insert (members.end(), faders[n].begin(), faders[n].end());
        if (members.size() < 2)
            continue;
        auto& group = groups[(size_t) g];
        const auto id = newId();
        out.push_back (Change::add (id, "group", { { "name", group.name }, { "on", group.on }, { "mix", group.mix }, { "edit", group.edit } }));
        for (auto& t : members)
            out.push_back (Change::set (t, { { "group", id } }));
    }
    for (auto& m : markers)
        out.push_back (Change::add (newId(), "marker", { { "name", m.name }, { "start", juce::jmax (0.0, m.beat >= 0 ? m.beat : places.tempo.beatAt (m.position)) } }));
    if (notes != nullptr)
        for (auto& [what, where] : remarks)
            notes->add (what + " (" + where.joinIntoString (", ", 0, 4) + (where.size() > 4 ? " and " + String (where.size() - 4) + " more" : String()) + ")");
    return out;
}

Changes ImportedProject::clipsOf (const File& file, const Shared& shared, const Places& places) const
{
    Changes out;
    for (auto& [path, insert] : places.samplers)
        if (path == file.getFullPathName())
            out.push_back (Change::set (insert, { { "sample", shared.name } }));
    for (size_t n = 0; n < tracks.size() && n < places.playlists.size(); ++n)
        for (auto& i : tracks[n].items)
        {
            if (i.file != file)
                continue;

            Props p { { "parent", places.playlists[n][(size_t) i.playlist] }, { "name", i.name }, { "file", shared.name },
                      { "source", shared.seconds }, { "gain", juce::jlimit (-60.0, 24.0, i.gainDb) } };
            if (i.muted)
                p["muted"] = true;
            if (i.tempo > 0)
            {
                const auto beat = juce::jmax (0.0, i.beat >= 0 ? i.beat : places.tempo.beatAt (i.position));
                const auto lead = juce::jmax (0.0, -i.offset);
                const auto offset = juce::jmax (0.0, i.offset);
                const auto end = i.pins.empty() ? shared.seconds : warp::timeAt (i.pins, shared.seconds);
                const auto length = juce::jmin (i.length - lead, end - offset);
                if (length < edits::shortest)
                    continue;
                p["start"] = beat + lead * i.tempo / 60.0;
                p["length"] = length;
                p["offset"] = offset;
                p["fadeIn"] = juce::jlimit (0.0, length, i.fadeIn);
                p["fadeOut"] = juce::jlimit (0.0, length, i.fadeOut);
                p["warp"] = true;
                p["tempo"] = juce::jlimit (1.0, 400.0, i.tempo);
                p["stretch"] = (double) i.stretch;
                p["pitch"] = juce::jlimit (-24.0, 24.0, i.pitch);
                if (! i.pins.empty())
                    p["pins"] = warp::toText (i.pins);
                out.push_back (Change::add (newId(), "audio", p));
                continue;
            }

            // REAPER may loop an item past the end of its file or start it before the beginning
            const auto lead = juce::jmax (0.0, -i.offset) / i.rate;
            const auto offset = juce::jmax (0.0, i.offset);
            const auto length = juce::jmin ((i.length - lead) * i.rate, shared.seconds - offset);     // of the file
            if (length < edits::shortest)
                continue;

            const auto position = i.beat >= 0 ? places.tempo.secondsAt (i.beat) : i.position;
            const auto start = i.beat >= 0 && lead == 0 ? i.beat : juce::jmax (0.0, places.tempo.beatAt (position + lead));
            p["start"] = start;
            p["length"] = length;
            p["offset"] = offset;
            p["fadeIn"] = juce::jlimit (0.0, length, i.fadeIn * i.rate);
            p["fadeOut"] = juce::jlimit (0.0, length, i.fadeOut * i.rate);
            if (std::abs (i.rate - 1.0) > 1.0e-6 || i.pitch != 0)
            {
                // the same as a warped clip that was made for another tempo
                p["warp"] = true;
                p["tempo"] = juce::jlimit (1.0, 400.0, places.tempo.bpmAt (start) / i.rate);
                p["stretch"] = (double) (i.keepsPitch ? warp::rhythmic : warp::repitch);
                p["pitch"] = juce::jlimit (-24.0, 24.0, i.pitch);
            }
            out.push_back (Change::add (newId(), "audio", p));
        }
    return out;
}

Changes ImportedProject::toChanges (const Document& d, const std::map<String, Shared>& byPath) const
{
    Places places;
    auto out = tracksFor (d, places);
    for (auto& f : files())
        if (const auto s = byPath.find (f.getFullPathName()); s != byPath.end())
            for (auto& c : clipsOf (f, s->second, places))
                out.push_back (c);
    return out;
}
} // namespace nd
