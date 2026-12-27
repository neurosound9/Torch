#include "ProjectImport.h"

namespace nd
{
using juce::File;
using juce::StringArray;

namespace
{
using importing::toDb;

/** An RPP file is a tree: "<NAME args", lines, ">". */
struct Block
{
    StringArray header;
    std::vector<StringArray> lines;
    std::vector<Block> children;
    /** For lines and children in their common order: a line's index, or -1 - child index. */
    std::vector<int> order;

    const StringArray* line (const char* key) const
    {
        for (auto& l : lines)
            if (l[0] == key)
                return &l;
        return nullptr;
    }
};

StringArray split (const String& text)
{
    // REAPER quotes with ", ' or ` depending on what the text contains
    StringArray out;
    auto p = text.getCharPointer();
    for (;;)
    {
        p.incrementToEndOfWhitespace();
        if (p.isEmpty())
            return out;

        const auto q = *p;
        String word;
        if (q == '"' || q == '\'' || q == '`')
        {
            ++p;
            const auto from = p;
            while (! p.isEmpty() && *p != q)
                ++p;
            word = String (from, p);
            if (! p.isEmpty())
                ++p;
        }
        else
        {
            const auto from = p;
            while (! p.isEmpty() && ! p.isWhitespace())
                ++p;
            word = String (from, p);
        }
        out.add (word);
    }
}

Block parse (const StringArray& lines, int& i, int depth)
{
    Block b;
    b.header = split (lines[i++].trim().substring (1));
    while (i < lines.size())
    {
        const auto text = lines[i].trim();
        if (text == ">")
        {
            ++i;
            break;
        }
        if (text.startsWithChar ('<') && depth < 50)
        {
            b.children.push_back (parse (lines, i, depth + 1));
            b.order.push_back (-(int) b.children.size());
            continue;
        }
        if (auto words = split (text); ! words.isEmpty())
        {
            b.lines.push_back (words);
            b.order.push_back ((int) b.lines.size() - 1);
        }
        ++i;
    }
    return b;
}

double number (const StringArray* line, int index, double otherwise = 0)
{
    return line != nullptr && index < line->size() ? (*line)[index].getDoubleValue() : otherwise;
}

/** The tempo points. REAPER writes them in seconds, and between two of them the tempo changes evenly in seconds as well.
    Here it changes evenly along the beats, so a long way becomes several short ones that are never off by an audible time. */
std::vector<TempoMap::Point> readTempo (const Block& b, double bpm)
{
    struct Point { double seconds, bpm; bool hold; };
    std::vector<Point> points;
    for (auto& l : b.lines)
        if (l[0] == "PT" && l.size() > 2)
            points.push_back ({ juce::jmax (0.0, number (&l, 1)), juce::jlimit (20.0, 400.0, number (&l, 2)), number (&l, 3) == 1 });
    std::stable_sort (points.begin(), points.end(), [] (auto& a, auto& c) { return a.seconds < c.seconds; });
    if (! points.empty() && points.front().seconds > 1.0e-6)
        points.insert (points.begin(), { 0, bpm, true });

    std::vector<TempoMap::Point> out;
    double beat = 0;
    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto& p = points[i];
        const bool last = i + 1 == points.size(), glides = ! last && ! p.hold && points[i + 1].bpm != p.bpm;
        if (out.empty() || ! out.back().hold || out.back().bpm != p.bpm || glides)
            out.push_back ({ beat, p.bpm, ! glides });
        if (last)
            break;
        const auto seconds = points[i + 1].seconds - p.seconds;
        const auto change = glides ? points[i + 1].bpm - p.bpm : 0;
        const auto beatsUntil = [&] (double part) { return seconds * part * (p.bpm + change * part / 2) / 60; };
        const auto parts = glides ? juce::jlimit (1, 64, (int) std::ceil (std::abs (std::log (points[i + 1].bpm / p.bpm)) * std::sqrt (seconds / 0.00025))) : 1;
        for (int k = 1; k < parts; ++k)
            out.push_back ({ beat + beatsUntil ((double) k / parts), p.bpm + change * k / parts, false });
        beat += beatsUntil (1);
    }
    return out.size() == 1 && out.front().bpm == bpm ? std::vector<TempoMap::Point>() : out;
}

/** The points of an envelope from beat to beat, with the values it has in the file. Its curves become short straight lines.
    Nothing if it is switched off. */
automation::Line readLine (const Block& b, const TempoMap& tempo)
{
    automation::Line out;
    if (number (b.line ("ACT"), 1, 1) == 0)
        return out;
    struct Point { double seconds, value; int shape; };
    std::vector<Point> points;
    for (auto& l : b.lines)
        if (l[0] == "PT" && l.size() > 2)
            points.push_back ({ number (&l, 1), number (&l, 2), (int) number (&l, 3) });
    std::stable_sort (points.begin(), points.end(), [] (auto& a, auto& c) { return a.seconds < c.seconds; });

    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto& p = points[i];
        const auto beatOf = [&] (double seconds) { return seconds <= 0 ? 0.0 : tempo.beatAt (seconds); };
        out.push_back ({ beatOf (p.seconds), p.value });
        if (i + 1 == points.size() || points[i + 1].value == p.value)
            continue;
        const auto& next = points[i + 1];
        if (p.shape == 1)                               // stays, then jumps
        {
            out.push_back ({ beatOf (next.seconds), p.value });
            continue;
        }
        constexpr int parts = 12;
        for (int k = 1; k < parts; ++k)
        {
            const auto x = (double) k / parts, left = 1 - x;
            const auto way = p.shape == 2 ? x * x * (3 - 2 * x)         // slow at both ends
                           : p.shape == 3 ? 1 - left * left * left      // fast at first
                           : p.shape == 4 ? x * x * x                   // fast at the end
                                          : x;
            out.push_back ({ beatOf (p.seconds + (next.seconds - p.seconds) * x), p.value + (next.value - p.value) * way });
        }
    }
    return out;
}

struct Take
{
    String name;
    const Block* source = nullptr;
    double offset = 0, volume = 1, rate = 1, pitch = 0;
    bool keepsPitch = true;
    bool chosen = false;
};

/** The notes of a MIDI item: "E <ticks since the last event> <status> <data> <data>", in hexadecimal. */
ImportedProject::MidiItem readMidi (const Block& source, const Block& item, const Take& take, const TempoMap& tempo)
{
    const auto perBeat = juce::jmax (1.0, number (source.line ("HASDATA"), 2, 960));
    std::vector<edits::PlayedNote> notes;
    std::map<int, std::pair<double, int>> held;         // channel and pitch -> start, velocity
    double at = 0;
    const auto end = [&] (int key)
    {
        if (const auto h = held.find (key); h != held.end())
        {
            if (at > h->second.first)
                notes.push_back ({ key & 127, h->second.second, h->second.first, at - h->second.first });
            held.erase (h);
        }
    };
    for (auto& l : source.lines)
    {
        const bool muted = l[0].equalsIgnoreCase ("em");
        if (! (l[0].equalsIgnoreCase ("e") || muted) || l.size() < 4)
            continue;
        at += l[1].getDoubleValue() / perBeat;
        const auto status = l[2].getHexValue32(), data = l[3].getHexValue32() & 127, velocity = l[4].getHexValue32() & 127;
        const auto key = ((status & 15) << 7) | data;
        if ((status & 0xf0) == 0x90 && velocity > 0)
        {
            end (key);
            if (! muted)
                held[key] = { at, velocity };
        }
        else if ((status & 0xf0) == 0x80 || (status & 0xf0) == 0x90)
            end (key);
    }
    while (! held.empty())
        end (held.begin()->first);

    // the item shows a part of this, perhaps faster, perhaps over and over
    const auto beatAt = [&] (double seconds) { return seconds >= 0 ? tempo.beatAt (seconds) : seconds * tempo.bpmAt (0) / 60; };
    const auto position = number (item.line ("POSITION"), 1);
    ImportedProject::MidiItem m;
    m.name = take.name;
    m.position = beatAt (position);
    m.length = beatAt (position + number (item.line ("LENGTH"), 1)) - m.position;
    const auto rate = take.rate > 0 ? take.rate : 1.0;
    const auto offset = (m.position - beatAt (position - take.offset)) * rate;
    const bool loops = number (item.line ("LOOP"), 1) != 0 && at > 0.01;
    for (int round = loops ? (int) std::floor (offset / at) : 0; round < 10000; ++round)
    {
        const auto shift = round * at - offset;
        if (round > 0 && (! loops || shift / rate >= m.length))
            break;
        for (auto& n : notes)
        {
            const auto start = (n.start + shift) / rate;
            if (start < -1.0e-6 || start >= m.length)
                continue;
            auto out = n;
            out.start = juce::jmax (0.0, start);
            out.length = juce::jmin (n.length / rate, m.length - start);
            m.notes.push_back (out);
        }
    }
    return m;
}

/** What stands between "<VST ..." and ">": a header with the plugin's connections, then what it saved. A VST3 saves two blocks,
    each after its length and a number. A VST2 saves one block, or REAPER writes down its knobs after a mark. */
bool readState (const Block& b, ImportedProject::Plugin& p)
{
    juce::MemoryOutputStream all;
    for (auto& l : b.lines)
        if (! juce::Base64::convertFromBase64 (all, l[0]))
            break;                                  // the name of a preset may follow

    juce::MemoryInputStream in (all.getData(), all.getDataSize(), false);
    p.old.id = in.readInt();
    if (((juce::uint32) in.readInt() & 0xfffffffeu) != 0xfeed5eeeu)
        return false;
    for (int side = 0; side < 2; ++side)            // inputs, outputs
    {
        const auto n = in.readInt();
        if (n < 0 || n > 1024)
            return false;
        in.skipNextBytes (n * 8);
    }
    const auto size = (juce::int64) in.readInt();
    in.skipNextBytes (8);
    const auto end = in.getPosition() + size;
    if (size < (p.format == "VST2" ? 1 : 8) || end > in.getTotalLength())
        return false;
    if (p.format == "VST2")
    {
        const auto* data = juce::addBytesToPointer (all.getData(), in.getPosition());
        if (size < 8 || juce::ByteOrder::littleEndianInt (data) != 0xdeadbeef || juce::ByteOrder::littleEndianInt (juce::addBytesToPointer (data, 4)) != 0xdeadf00d)
        {
            p.old.block = { data, (size_t) size };
            return true;
        }
        in.skipNextBytes (8);
        while (in.getPosition() + 4 <= end)
            p.old.knobs.push_back (juce::jlimit (0.0f, 1.0f, in.readFloat()));
        return true;
    }

    const auto block = [&] (juce::MemoryBlock& to)
    {
        const auto length = (juce::int64) in.readInt();
        in.readInt();
        if (length < 0 || in.getPosition() + length > end)
            return false;
        to.setSize ((size_t) length);
        return in.read (to.getData(), (int) length) == (int) length;
    };
    if (! block (p.component))
        return false;
    return end - in.getPosition() < 8 || block (p.controller);
}

/** "VST3i: Name (Maker) (2->6ch)" */
String plainName (String name)
{
    const auto prefix = name.upToFirstOccurrenceOf (":", false, false);
    if (prefix.isNotEmpty() && prefix.length() < 7 && ! prefix.containsChar (' '))
        name = name.fromFirstOccurrenceOf (":", false, false).trim();
    // where the last pair of brackets opens. A maker can have some of its own: "Name (Universal Audio (UADx))"
    const auto opens = [&]
    {
        int depth = 0;
        for (int i = name.endsWithChar (')') ? name.length() : 0; --i > 0;)
        {
            depth += name[i] == ')' ? 1 : name[i] == '(' ? -1 : 0;
            if (depth == 0)
                return name[i - 1] == ' ' ? i : -1;
        }
        return -1;
    };
    const auto last = [&] { const auto i = opens(); return i > 0 ? name.substring (i + 1, name.length() - 1) : String(); };
    const auto drop = [&] { name = name.substring (0, opens()).trim(); };
    if (const auto end = last(); end == "mono" || (end.endsWith ("ch") && end.containsOnly ("0123456789->ch")))
        drop();
    if (last().isNotEmpty())
        drop();
    return name;
}

/** A chain of effects. Containers are opened, because here every effect has a slot of its own. */
void readChain (const Block& chain, bool on, const TempoMap& tempo, std::vector<ImportedProject::Plugin>& out, StringArray& lost)
{
    bool next = on;
    size_t last = out.size();
    bool single = false;            // whether the one before was a plugin, and not a container
    for (auto o : chain.order)
    {
        if (o >= 0)
        {
            // BYPASS <bypassed> <offline> stands before each of them, WET after it
            auto& l = chain.lines[(size_t) o];
            if (l[0] == "BYPASS")
                next = on && number (&l, 1) == 0 && number (&l, 2) == 0;
            else if (l[0] == "WET")
                for (auto i = last; i < out.size(); ++i)
                    out[i].wet = number (&l, 1, 1);
            continue;
        }

        auto& b = chain.children[(size_t) (-o - 1)];
        const auto kind = b.header[0];
        if (kind == "PARMENV")
        {
            // PARMENV <place>:<what the plugin calls it> <lowest> <highest> <middle> "Name / Plugin"
            ImportedProject::Plugin::Move move;
            const auto id = b.header[1].fromFirstOccurrenceOf (":", false, false);
            const auto lowest = number (&b.header, 2), highest = number (&b.header, 3, 1);
            move.index = b.header[1].getIntValue();
            move.name = b.header.size() > 5 ? b.header[5].upToLastOccurrenceOf (" / ", false, false) : String();
            move.line = readLine (b, tempo);
            if (b.line ("POOLEDENVINST") != nullptr)
                lost.addIfNotAlreadyThere (move.name + " (automation items)");
            if (move.line.empty() || highest <= lowest)
                continue;
            if (! single || out.size() <= last || id == "wet" || id == "bypass" || id == "delta")
            {
                lost.addIfNotAlreadyThere (move.name);          // a knob of REAPER, not of the plugin
                continue;
            }
            for (auto& point : move.line)
                point.value = juce::jlimit (0.0, 1.0, (point.value - lowest) / (highest - lowest));
            if (id.isNotEmpty() && id.containsOnly ("-0123456789") && out.back().format == "VST3")
                move.id = String ((juce::uint32) id.getLargeIntValue());
            out.back().moves.push_back (std::move (move));
            continue;
        }
        static const StringArray others { "JS", "AU", "CLAP", "LV2", "DX", "VIDEO_EFFECT" };
        if (kind != "VST" && kind != "CONTAINER" && ! others.contains (kind))
            continue;

        last = out.size();
        single = kind != "CONTAINER";
        if (kind == "CONTAINER")
        {
            readChain (b, next, tempo, out, lost);
        }
        else
        {
            ImportedProject::Plugin p;
            p.on = next;
            p.name = plainName (b.header[1]);
            p.format = kind;
            p.instrument = b.header[1].upToFirstOccurrenceOf (":", false, false).endsWithChar ('i');
            if (kind == "JS")
                p.name = b.header[2].isNotEmpty() ? b.header[2] : b.header[1];
            if (kind == "VST")
            {
                p.format = "VST2";
                for (auto& word : b.header)
                    if (const auto id = word.fromFirstOccurrenceOf ("{", false, false).upToFirstOccurrenceOf ("}", false, false);
                        word.endsWithChar ('}') && id.length() == 32 && id.containsOnly ("0123456789abcdefABCDEF"))
                    {
                        p.format = "VST3";
                        p.uid = ImportedProject::Plugin::uidOf (id);
                    }
                const bool read = readState (b, p);
                if (p.format == "VST3")
                    p.readable = read;
                else
                    // newer versions write the number that a VST3 has if its maker meant it as the successor
                    for (auto& word : b.header)
                        if (const auto id = word.fromFirstOccurrenceOf ("<", false, false).upToFirstOccurrenceOf (">", false, false);
                            word.endsWithChar ('>') && id.length() == 32 && id.containsOnly ("0123456789abcdefABCDEF"))
                            p.uid = ImportedProject::Plugin::uidOf (id);
            }
            out.push_back (std::move (p));
        }
        next = on;
    }
}

void readItem (const Block& item, importing::Finder& finder, const TempoMap& tempo, ImportedProject::Track& track, StringArray& skipped)
{
    // The first take is written directly into the item, every further one after a TAKE line.
    std::vector<Take> takes (1);
    double itemVolume = 1;

    for (auto o : item.order)
    {
        if (o < 0)
        {
            auto& child = item.children[(size_t) (-o - 1)];
            if (child.header[0] == "SOURCE")
                takes.back().source = &child;
            else if (child.header[0] == "TAKEFX")
            {
                std::vector<ImportedProject::Plugin> onClip;
                StringArray lost;
                readChain (child, true, tempo, onClip, lost);
                for (auto& p : onClip)
                    skipped.add (p.name + ": was on a clip of \"" + track.name + "\", here plugins sit on tracks");
            }
            continue;
        }

        auto& l = item.lines[(size_t) o];
        if (l[0] == "TAKE")             { takes.push_back ({}); takes.back().chosen = l.contains ("SEL"); }
        else if (l[0] == "NAME")        takes.back().name = l[1];
        else if (l[0] == "SOFFS")       takes.back().offset = number (&l, 1);
        else if (l[0] == "PLAYRATE")    { takes.back().rate = number (&l, 1, 1); takes.back().keepsPitch = number (&l, 2, 1) != 0; takes.back().pitch = number (&l, 3); }
        else if (l[0] == "VOLPAN")      { itemVolume = number (&l, 1, 1); takes.back().volume = number (&l, 3, 1); }
        else if (l[0] == "TAKEVOLPAN")  takes.back().volume = number (&l, 2, 1);
    }

    size_t active = 0;
    for (size_t i = 1; i < takes.size(); ++i)
        if (takes[i].chosen)
            active = i;

    int alternative = 0;
    for (size_t i = 0; i < takes.size(); ++i)
    {
        auto& t = takes[i];
        const auto* source = t.source;
        double sectionStart = 0;
        bool reversed = false;

        while (source != nullptr && source->header[1] == "SECTION")
        {
            sectionStart += number (source->line ("STARTPOS"), 1);
            reversed = reversed || ((int) number (source->line ("MODE"), 1) & 2) != 0;
            source = source->children.empty() ? nullptr : &source->children.front();
        }

        const auto label = "\"" + (t.name.isNotEmpty() ? t.name : String ("item")) + "\" on \"" + track.name + "\"";
        const bool muted = number (item.line ("MUTE"), 1) != 0;
        const auto kind = source != nullptr ? source->header[1] : String();
        const auto* path = source != nullptr ? source->line ("FILE") : nullptr;

        if (kind.startsWith ("MIDI") && path == nullptr)
        {
            if (i == active && number (item.line ("LENGTH"), 1) > 0)
            {
                track.midi.push_back (readMidi (*source, item, t, tempo));
                track.midi.back().muted = muted;
            }
            continue;
        }
        if (path == nullptr)
        {
            if (source != nullptr || t.name.isNotEmpty())       // otherwise it is an empty item, a note for the eye
                skipped.add (label + ": no audio file");
            continue;
        }
        if (reversed)
        {
            skipped.add (label + ": reversed");
            continue;
        }

        const auto file = finder.find ((*path)[1]);
        if (file == File())
        {
            skipped.add (label + ": file not found, " + (*path)[1]);
            continue;
        }
        if (! importing::isAudio (file.getFileName()))
        {
            skipped.add (label + ": unsupported format " + file.getFileExtension());
            continue;
        }

        ImportedProject::Item out;
        out.file = file;
        out.name = t.name.isNotEmpty() ? t.name : file.getFileNameWithoutExtension();
        out.position = number (item.line ("POSITION"), 1);
        out.length = number (item.line ("LENGTH"), 1);
        out.offset = t.offset + sectionStart;
        out.gainDb = toDb (itemVolume * t.volume);
        out.rate = t.rate > 0 ? t.rate : 1.0;
        out.pitch = juce::jlimit (-24.0, 24.0, t.pitch);
        out.keepsPitch = t.keepsPitch;
        // FADEIN <shape> <length> <automatic length>
        out.fadeIn = juce::jmax (number (item.line ("FADEIN"), 2), number (item.line ("FADEIN"), 3));
        out.fadeOut = juce::jmax (number (item.line ("FADEOUT"), 2), number (item.line ("FADEOUT"), 3));
        out.playlist = i == active ? 0 : ++alternative;
        if (std::abs (out.rate - 1) > 1.0e-6 && ! tempo.isSteady (tempo.beatAt (out.position), tempo.beatAt (out.position + out.length)))
            skipped.add (label + ": plays at another speed, and the tempo changes under it. It follows the tempo here");
        out.muted = muted;
        track.items.push_back (out);
    }
}
} // namespace

bool importing::readReaper (const File& rpp, ImportedProject& p)
{
    StringArray lines;
    lines.addLines (rpp.loadFileAsString());
    if (lines.isEmpty() || ! lines[0].trim().startsWith ("<REAPER_PROJECT"))
        return false;

    int i = 0;
    const auto root = parse (lines, i, 0);
    p = {};
    p.bpm = juce::jlimit (20.0, 400.0, number (root.line ("TEMPO"), 1, 120));

    for (auto& l : root.lines)
        if (l[0] == "MARKER" && l.size() > 2)
        {
            // a region is written as two markers with one number, the second one without a name
            const bool regionEnd = ((int) number (&l, 4)) % 2 != 0 && l[3].isEmpty()
                                   && std::any_of (p.markers.begin(), p.markers.end(), [&] (auto& m) { return m.position < number (&l, 2); });
            if (! regionEnd)
                p.markers.push_back ({ l[3].isNotEmpty() ? l[3] : l[1], juce::jmax (0.0, number (&l, 2)) });
        }

    // TEMPO <bpm> <beats in a bar> <unit>, and the changes in an envelope that counts even if it is not shown
    p.beatsInBar = juce::jlimit (0, 32, (int) number (root.line ("TEMPO"), 2));
    p.beatUnit = juce::jlimit (1, 32, (int) number (root.line ("TEMPO"), 3, 4));
    for (auto& b : root.children)
        if (b.header[0] == "TEMPOENVEX")
        {
            p.tempo = readTempo (b, p.bpm);
            // 65536 times the unit, and the beats
            std::vector<int> signatures;
            for (auto& l : b.lines)
                if (const auto s = l[0] == "PT" ? (int) number (&l, 4) : 0; s > 0 && (signatures.empty() || signatures.back() != s))
                {
                    if (signatures.empty() && number (&l, 1) < 1.0e-6)
                    {
                        p.beatsInBar = juce::jlimit (1, 32, s & 0xffff);
                        p.beatUnit = juce::jlimit (1, 32, s >> 16);
                    }
                    signatures.push_back (s);
                }
            if (std::any_of (signatures.begin(), signatures.end(), [&] (int s) { return (s & 0xffff) != p.beatsInBar || (s >> 16) != p.beatUnit; }))
                p.skipped.add ("Changes of the time signature: a project has one here, " + String (p.beatsInBar) + "/" + String (p.beatUnit));
        }
    if (! juce::isPowerOfTwo (p.beatUnit))
        p.beatUnit = 4;
    if (! p.tempo.empty())
        p.bpm = p.tempo.front().bpm;
    TempoMap tempo;
    tempo.set (p.bpm, p.tempo);

    importing::Finder finder (rpp.getParentDirectory(), { "Media", "Audio" });
    std::vector<int> open;          // the folders around what comes next
    for (auto& b : root.children)
    {
        StringArray lost;
        const auto noteAutomation = [&] (const String& where)
        {
            if (! lost.isEmpty())
                p.skipped.add ("Automation on " + where + ": " + lost.joinIntoString (", "));
        };
        const auto moves = [&] (const Block& envelope)
        {
            const auto line = readLine (envelope, tempo);
            return std::any_of (line.begin(), line.end(), [&] (auto& x) { return x.value != line.front().value; });
        };
        if ((b.header[0] == "MASTERVOLENV2" || b.header[0] == "MASTERPANENV2") && moves (b))
            p.skipped.add (String ("Automation on the master: ") + (b.header[0] == "MASTERVOLENV2" ? "volume" : "pan"));
        if (b.header[0] == "MASTERFXLIST")
        {
            readChain (b, number (root.line ("MASTER_FX"), 1, 1) != 0, tempo, p.masterPlugins, lost);
            noteAutomation ("the master");
        }
        if (b.header[0] != "TRACK")
            continue;

        ImportedProject::Track t;
        if (auto* n = b.line ("NAME"))
            t.name = (*n)[1];
        if (t.name.isEmpty())
            t.name = "Track " + String (p.tracks.size() + 1);

        t.volumeDb = toDb (number (b.line ("VOLPAN"), 1, 1));
        t.pan = juce::jlimit (-1.0, 1.0, number (b.line ("VOLPAN"), 2));
        t.mute = number (b.line ("MUTESOLO"), 1) != 0;

        for (auto& item : b.children)
            if (item.header[0] == "ITEM")
                readItem (item, finder, tempo, t, p.skipped);

        // FX <0: the whole chain is off>
        for (auto& chain : b.children)
            if (chain.header[0] == "FXCHAIN")
                readChain (chain, number (b.line ("FX"), 1, 1) != 0, tempo, t.plugins, lost);

        // AUTOMODE 0: the fader stands before the line. In the others the line moves the fader
        const bool trims = number (b.line ("AUTOMODE"), 1) == 0;
        for (auto& envelope : b.children)
        {
            static const std::map<String, String> names { { "VOLENV2", "volume" }, { "PANENV2", "pan" }, { "VOLENV", "volume before the effects" }, { "PANENV", "pan before the effects" },
                { "MUTEENV", "mute" }, { "WIDTHENV2", "width" }, { "WIDTHENV", "width before the effects" }, { "VOLENV3", "trim volume" }, { "AUXVOLENV", "level of a send" }, { "AUXPANENV", "pan of a send" }, { "AUXMUTEENV", "mute of a send" } };
            const auto name = names.find (envelope.header[0]);
            if (name == names.end())
                continue;
            if (envelope.line ("POOLEDENVINST") != nullptr)
                lost.addIfNotAlreadyThere (name->second + " (automation items)");
            if (envelope.header[0] == "VOLENV2")
            {
                auto line = readLine (envelope, tempo);
                for (auto& point : line)
                    point.value = automation::faderOf (juce::jmin (6.0, toDb (point.value) + (trims ? t.volumeDb : 0.0)));
                t.automation["volume"] = automation::simplified (line, 0.004);
            }
            else if (envelope.header[0] == "PANENV2")
            {
                auto line = readLine (envelope, tempo);         // above 0 is left there, unlike the knob
                for (auto& point : line)
                    point.value = (juce::jlimit (-1.0, 1.0, (trims ? t.pan : 0.0) - point.value) + 1) / 2;
                t.automation["pan"] = automation::simplified (line, 0.004);
            }
            else if (moves (envelope))
                lost.addIfNotAlreadyThere (name->second);
        }
        // a line that never moves is only another place for the fader
        for (auto* key : { "volume", "pan" })
            if (const auto line = t.automation.find (key); line != t.automation.end()
                && std::all_of (line->second.begin(), line->second.end(), [&] (auto& x) { return std::abs (x.value - line->second.front().value) < 1.0e-6; }))
            {
                if (! line->second.empty())
                    (*key == 'v' ? t.volumeDb : t.pan) = *key == 'v' ? automation::decibelsOf (line->second.front().value) : line->second.front().value * 2 - 1;
                t.automation.erase (line);
            }
        noteAutomation ("\"" + t.name + "\"");

        // AUXRECV <track> <0: after the fader, 1: before the effects, 3: before the fader> <volume> <pan> <mute>
        for (auto& l : b.lines)
            if (l[0] == "AUXRECV" && number (&l, 5) == 0)
                t.receives.push_back ({ (int) number (&l, 1), juce::jlimit (-60.0, 6.0, toDb (number (&l, 3, 1))), number (&l, 2) != 0 });

        // ISBUS <1: a folder begins, 2: its last track> <steps down or up>
        t.folder = open.empty() ? -1 : open.back();
        t.isFolder = number (b.line ("ISBUS"), 1) == 1;
        if (t.isFolder)
            open.push_back ((int) p.tracks.size());
        for (auto up = (int) number (b.line ("ISBUS"), 2); up < 0 && ! open.empty(); ++up)
            open.pop_back();

        p.tracks.push_back (std::move (t));
    }
    return true;
}
} // namespace nd
