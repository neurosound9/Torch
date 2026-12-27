#include "ProjectImport.h"
#include <set>
#include <span>

/** Sessions of Pro Tools 10 and later (.ptx). There is no public description. What stands here was found out by other
    people, above all in ptformat by Damien Zammit, and compared with sessions and the text files that Pro Tools exports of them.

    The file is veiled with a key that changes every 4096 bytes. Behind it are blocks in blocks:
    "Z", u16 kind of block, u32 size, u16 type, contents. A block's "own" bytes are those between its children, with the type.
    Places in time are samples of the session, in playlists 40 times finer and from 10^12 on. Notes are in 1/960000 of a beat.
*/
namespace nd
{
using juce::File;
using juce::StringArray;

namespace
{
using Bytes = std::span<const juce::uint8>;
constexpr juce::int64 zero = 1000000000000;
constexpr double ticksInBeat = 960000;

juce::int64 number (Bytes b, size_t at, size_t width)
{
    juce::uint64 v = 0;
    if (at + width > b.size() || width > 8)
        return 0;
    for (size_t i = 0; i < width; ++i)
        v |= (juce::uint64) b[at + i] << (8 * i);
    return (juce::int64) v;
}
int whole (Bytes b, size_t at)                  { return (int) (juce::int32) number (b, at, 4); }
int half (Bytes b, size_t at)                   { return (int) number (b, at, 2); }
int octet (Bytes b, size_t at)                  { return at < b.size() ? b[at] : -1; }
double real (Bytes b, size_t at)
{
    const auto bits = (juce::uint32) number (b, at, 4);
    float f;
    std::memcpy (&f, &bits, 4);
    return std::isfinite (f) ? f : 0.0f;
}

/** Length, then letters. "at" moves behind it, or beyond the end if there is no such thing. */
String string (Bytes b, size_t& at)
{
    const auto length = (size_t) (juce::uint32) number (b, at, 4);
    if (at + 4 > b.size() || length > 4096 || at + 4 + length > b.size())
    {
        at = b.size() + 1;
        return {};
    }
    const auto text = String::fromUTF8 (reinterpret_cast<const char*> (b.data() + at + 4), (int) length);
    at += 4 + length;
    return text;
}

struct Block
{
    int type = 0;
    Bytes all;                              ///< with the type and the children
    std::vector<Block> children;
    std::vector<Bytes> parts;               ///< the bytes before, between and after the children
    std::vector<size_t> placeOf;            ///< number of the part that follows each child

    std::vector<const Block*> list (int t) const
    {
        std::vector<const Block*> out;
        for (auto& c : children)
            if (c.type == t)
                out.push_back (&c);
        return out;
    }
    const Block* child (int t, size_t index = 0) const
    {
        for (auto& c : children)
            if (c.type == t && index-- == 0)
                return &c;
        return nullptr;
    }
    std::vector<juce::uint8> own() const
    {
        std::vector<juce::uint8> out;
        for (auto& p : parts)
            out.insert (out.end(), p.begin(), p.end());
        return out;
    }
    Bytes start() const                     { return parts.empty() ? Bytes() : parts.front(); }
    /** What comes right after a child. */
    Bytes after (const Block& c) const
    {
        const auto i = (size_t) (&c - children.data());
        return parts[placeOf[i]];
    }
};

const Block* below (const Block* b, std::initializer_list<int> types)
{
    for (auto t : types)
        if (b == nullptr || (b = b->child (t)) == nullptr)
            return nullptr;
    return b;
}

bool readBlock (Bytes data, size_t at, size_t end, Block& out, int depth);

void readInside (Bytes data, size_t at, size_t end, Block& out, int depth)
{
    auto from = out.all.empty() ? at : at - 2;
    while (at < end)
    {
        const auto* z = static_cast<const juce::uint8*> (std::memchr (data.data() + at, 'Z', end - at));
        if (z == nullptr)
            break;
        at = (size_t) (z - data.data());
        Block child;
        if (! readBlock (data, at, end, child, depth + 1))
        {
            ++at;
            continue;
        }
        out.parts.push_back (data.subspan (from, at - from));
        at += 7 + child.all.size();
        from = at;
        out.placeOf.push_back (out.parts.size());
        out.children.push_back (std::move (child));
    }
    out.parts.push_back (data.subspan (from, end - from));
}

bool readBlock (Bytes data, size_t at, size_t end, Block& out, int depth)
{
    if (at + 9 > end || data[at] != 'Z' || data[at + 2] != 0 || depth > 60)
        return false;
    const auto size = (size_t) (juce::uint32) number (data, at + 3, 4);
    if (size < 2 || size > end - at - 7)
        return false;
    out.all = data.subspan (at + 7, size);
    out.type = half (out.all, 0);
    // these hold numbers only, among which a "Z" can stand by chance
    for (auto flat : { 0x0002, 0x1028, 0x104f, 0x204d, 0x260a, 0x262f, 0x2637, 0x2000 })
        if (out.type == flat)
        {
            out.parts.push_back (out.all);
            return true;
        }
    readInside (data, at + 9, at + 7 + size, out, depth);
    return true;
}

/** Name, place inside of the file and length of an audio, MIDI or group clip. */
struct Shape
{
    String name;
    juce::int64 offset = 0, length = 0;
    size_t end = 0;
    bool good = false;
};

Shape shapeOf (Bytes head)
{
    // name | ? | widths of offset, length, two times | 8 for a part of a file | offset | length | ...
    Shape s;
    size_t at = 2;
    s.name = string (head, at);
    if (at + 5 > head.size())
        return s;
    const auto offset = (size_t) head[at + 1] >> 4, length = (size_t) head[at + 2] >> 4, times = (size_t) (head[at + 3] & 15) + (head[at + 3] >> 4);
    if (offset > 8 || length > 8 || at + 5 + offset + length > head.size())
        return s;
    s.offset = number (head, at + 5, offset);
    s.length = number (head, at + 5 + offset, length);
    s.end = at + 5 + offset + length + times + (head[at + 4] == 8 ? 8 : 0);
    s.good = true;
    return s;
}

struct Clip
{
    String name;
    int file = -1, gain = -1;
    juce::int64 offset = 0, length = 0;     ///< in the file
    double rate = 1;
    bool good = false;
};

struct Fade { enum Kind { none, in, out, cross } kind = none; juce::int64 length = 0, before = 0; };

/** One thing on a playlist. */
struct Event
{
    enum Kind { fade, clip, group } kind;
    juce::int64 at;
    int index;
    bool mute;
};

struct Placed
{
    int clip;
    juce::int64 at, offset, length, fadeIn = 0, fadeOut = 0;        ///< samples of the song; the offset as well
    bool muted = false;
};

struct Reader
{
    ImportedProject& p;
    File session;
    importing::Finder finder;
    std::vector<juce::uint8> data;
    Block root;
    double rate = 48000;
    TempoMap tempo;

    std::vector<Clip> clips;
    std::vector<Fade> fades;
    std::vector<double> gains;
    std::vector<Shape> groups;
    std::vector<int> insideOf;              ///< group -> its list in "insideGroups", or -1
    std::vector<std::vector<Event>> playlists, insideGroups;
    std::vector<File> files;
    StringArray fileNames;

    Reader (const File& f, ImportedProject& project) : p (project), session (f), finder (f.getParentDirectory(), { "Audio Files", "Bounced Files", "Rendered Files" }) {}

    bool open()
    {
        juce::MemoryBlock m;
        if (! session.loadFileAsData (m) || m.getSize() < 64)
            return false;
        data.assign (static_cast<const juce::uint8*> (m.getData()), static_cast<const juce::uint8*> (m.getData()) + m.getSize());
        if (data[0] != 3 || data[0x12] != 5 || data[0x11] != 0)
            return false;
        int step = 0;
        while (step < 256 && ((step * 11) & 0xff) != data[0x13])
            ++step;
        for (size_t i = 0x14; i < data.size(); ++i)
            data[i] ^= (juce::uint8) ((((i >> 12) & 0xff) * (size_t) (256 - step)) & 0xff);
        readInside (data, 0x14, data.size(), root, 0);
        return root.child (0x2519) != nullptr || root.child (0x1015) != nullptr;
    }

    //==========================================================================
    void readFiles()
    {
        // folder, then its files: 2, u32, name, four letters for the format. After all of them the paths of the folders
        const auto* list = below (&root, { 0x1004, 0x103a });
        if (list == nullptr)
            return;
        const auto b = list->start();
        size_t at = 11;
        while (at < b.size())
        {
            if (b[at] == 1)
                at += 5;
            else if (b[at] == 0)
                break;
            const auto folder = string (b, at);
            at += 4;
            while (at < b.size() && (b[at] == 0 || b[at] == 2))
            {
                const bool path = b[at] == 0;
                if (path && number (b, at + 1, 4) != 0xffffffff)
                    break;
                at += 5;
                auto name = string (b, at);
                at += 4;
                if (at > b.size())
                    break;
                if (path)
                {
                    // where a file from elsewhere is, or the folders of everything: 1, u32, the next name
                    StringArray parts { name };
                    while (at < b.size() && b[at] == 1)
                    {
                        at += 5;
                        parts.add (string (b, at));
                        at += 4;
                    }
                    elsewhere.add (parts.joinIntoString ("/"));
                    continue;
                }
                if (! File::createFileWithoutCheckingPath ("/" + name).getFileExtension().containsAnyOf ("vVfF"))
                    name << ".wav";
                fileNames.add (name);
                folders.add (folder);
            }
        }
    }
    StringArray elsewhere, folders;

    void findFiles()
    {
        for (int i = 0; i < fileNames.size(); ++i)
        {
            auto f = finder.find (folders[i] + "/" + fileNames[i]);
            for (auto& path : elsewhere)
                if (f == File())
                    for (auto& t : { path, "/" + path.fromFirstOccurrenceOf ("/", false, false), "/Volumes/" + path })
                        if (const File x = File::isAbsolutePath (t) ? File (t).getChildFile (folders[i]).getChildFile (fileNames[i]) : File(); f == File() && x.existsAsFile())
                            f = x;
            files.push_back (f);
        }
    }

    void readClips()
    {
        if (auto* list = root.child (0x262a))
            for (auto* b : list->list (0x2629))
            {
                Clip c;
                if (auto* n = b->child (0x2628))
                {
                    // elastic audio: the length in the song stands apart
                    const auto* elastic = n->child (0x2636);
                    const auto own = n->own();
                    const Bytes head (own);
                    const auto s = shapeOf (head);
                    c.name = s.name;
                    c.offset = s.offset;
                    c.length = s.length;
                    c.file = whole (b->after (*n), 0);
                    c.good = s.good && s.length > 0;
                    if (elastic != nullptr)
                        if (const auto e = elastic->own(); e.size() >= 60)
                            if (const auto stretched = (juce::int64) (juce::uint32) whole (e, 56) - number (e, 44, 8); stretched > 0 && stretched < c.length * 100)
                                c.rate = (double) c.length / (double) stretched;
                    // number of the gain, 33 bytes behind the mark
                    if (octet (head, s.end) == 0xfe && octet (head, s.end + 1) == 0xff && s.end + 37 <= head.size())
                        c.gain = whole (head, s.end + 33);
                }
                clips.push_back (c);
            }

        if (auto* list = root.child (0x2630))
            for (auto* b : list->list (0x262f))
            {
                // two widths, then the lengths, then what it is
                Fade f;
                const auto o = b->all;
                const auto a = (size_t) juce::jmax (0, octet (o, 7) >> 4), c = (size_t) (octet (o, 7) & 15);
                if (o.size() > 12 && a > 0 && a <= 4 && c <= 4)
                {
                    const auto kind = octet (o, 10 + a + c);
                    if (c == 0 && kind == 3)        f = { Fade::in, number (o, 10, a), 0 };
                    else if (c > 0 && kind == 2)    f = { Fade::out, number (o, 10, a), 0 };
                    else if (kind == 1)             f = { Fade::cross, number (o, 10 + c, a), number (o, 10, c) };
                }
                fades.push_back (f);
            }

        if (auto* b = root.child (0x2637))
        {
            const auto o = b->all;
            constexpr juce::uint8 mark[] { 1, 0x46, 1, 0 };
            std::vector<size_t> at;
            for (auto i = o.begin() + (std::ptrdiff_t) juce::jmin ((size_t) 6, o.size());;)
            {
                i = std::search (i, o.end(), std::begin (mark), std::end (mark));
                if (i == o.end())
                    break;
                at.push_back ((size_t) (i - o.begin()));
                i += 4;
            }
            for (size_t i = 0; i < at.size(); ++i)
            {
                // the longer ones are lines of gain. They have the value for the rest at 26
                const auto db = real (o, at[i] + 26);
                gains.push_back (db >= -144 && db <= 60 ? db : 0.0);
                if (octet (o, at[i] + 4) != 0x16)
                    lines.insert ((int) i);
            }
        }

        // A clip group is a window onto a list of clips: group -> entry with a name and, for several tracks or
        // channels, which of them -> contents -> list
        std::vector<int> contentsOf;
        if (auto* names = root.child (0x2424))
            for (auto* b : names->list (0x2423))
                contentsOf.push_back (whole (b->all, 2));
        std::vector<std::vector<int>> listsOf;
        if (auto* contents = root.child (0x2426))
            for (auto* b : contents->list (0x2425))
            {
                auto& lists = listsOf.emplace_back();
                for (int c = 0; c < whole (b->all, 2) && 11 + 5 * (size_t) c <= b->all.size(); ++c)
                    lists.push_back (whole (b->all, 7 + 5 * (size_t) c));
            }
        if (auto* list = root.child (0x262c))
            for (auto* b : list->list (0x262b))
            {
                auto* n = b->child (0x2628);
                auto s = n != nullptr ? shapeOf (n->start()) : Shape();
                s.offset = s.offset >= zero ? s.offset - zero : 0;
                groups.push_back (s);
                insideOf.push_back (-1);
                if (n != nullptr)
                {
                    const auto o = b->after (*n);
                    const auto entry = (size_t) (juce::uint32) whole (o, 1), channel = (size_t) half (o, 5);
                    if (entry < contentsOf.size())
                        if (const auto c = (size_t) (juce::uint32) contentsOf[entry]; c < listsOf.size() && channel < listsOf[c].size())
                            insideOf.back() = listsOf[c][channel];
                }
            }

        const auto readList = [&] (const Block* list, int finer, auto& into)
        {
            if (list != nullptr)
                for (auto* b : list->list (0x1052))
                    into.push_back (eventsOf (*b, finer));
        };
        readList (root.child (0x1054), 40, playlists);
        readList (below (&root, { 0x2428, 0x1054 }), 1, insideGroups);
    }
    std::set<int> lines;            ///< gains that change along the clip

    static std::vector<Event> eventsOf (const Block& playlist, int finer)
    {
        std::vector<Event> out;
        for (auto* e : playlist.list (0x1050))
            for (auto* q : e->list (0x104f))
            {
                const auto o = q->all;
                auto at = number (o, 9, 8);
                if (at >= zero)
                    at = (at - zero) / finer;
                const bool fade = octet (e->after (*q), 0) == 1;
                out.push_back ({ fade ? Event::fade : octet (o, 20) == 1 ? Event::group : Event::clip, at, whole (o, 4), octet (o, 2) > 0 });
            }
        return out;
    }

    /** The clips of a playlist with their fades. What lies in a group is there as if there was none. */
    std::vector<Placed> placed (const std::vector<Event>& events, const String& track, int depth = 0)
    {
        std::vector<Placed> out;
        std::map<juce::int64, Fade> next;           // fades that belong to the clip that begins there
        const auto before = [&] (juce::int64 at) -> Placed*
        {
            for (auto i = out.rbegin(); i != out.rend(); ++i)
                if (i->at + i->length == at)
                    return &*i;
            return nullptr;
        };
        for (auto& e : events)
        {
            if (e.kind == Event::clip)
            {
                if (e.index < 0 || e.index >= (int) clips.size() || ! clips[(size_t) e.index].good)
                    continue;
                auto& c = clips[(size_t) e.index];
                Placed x { e.index, e.at, (juce::int64) std::llround ((double) c.offset / c.rate), (juce::int64) std::llround ((double) c.length / c.rate) };
                x.muted = e.mute;
                if (const auto f = next.find (e.at); f != next.end())
                {
                    // in a crossfade the clip begins before the place where the two meet
                    const auto earlier = juce::jmin (f->second.before, x.offset, x.at);
                    x.at -= earlier;
                    x.offset -= earlier;
                    x.length += earlier;
                    x.fadeIn = f->second.length;
                    next.erase (f);
                }
                out.push_back (x);
            }
            else if (e.kind == Event::fade && e.index >= 0 && e.index < (int) fades.size())
            {
                const auto f = fades[(size_t) e.index];
                if (f.kind == Fade::out || f.kind == Fade::cross)
                    if (auto* left = before (e.at))
                    {
                        if (f.kind == Fade::cross)
                            left->length += juce::jmax ((juce::int64) 0, f.length - f.before);
                        left->fadeOut = f.length;
                    }
                if (f.kind == Fade::in || f.kind == Fade::cross)
                    next[e.at] = f;
            }
            else if (e.kind == Event::group && e.index >= 0 && e.index < (int) groups.size())
            {
                auto& g = groups[(size_t) e.index];
                const auto inside = insideOf[(size_t) e.index];
                if (depth > 8 || inside < 0 || inside >= (int) insideGroups.size())
                {
                    p.skipped.add ("\"" + g.name + "\" on \"" + track + "\": clip group");
                    continue;
                }
                for (auto x : placed (insideGroups[(size_t) inside], track, depth + 1))
                {
                    x.at -= g.offset;
                    if (const auto hidden = -x.at; hidden > 0)
                    {
                        // the group begins inside of this clip
                        x.at = 0;
                        x.offset += hidden;
                        x.length -= hidden;
                        x.fadeIn = 0;
                    }
                    if (const auto over = x.at + x.length - g.length; over > 0 && g.length > 0)
                    {
                        x.length -= over;
                        x.fadeOut = 0;
                    }
                    x.at += e.at;
                    x.muted = x.muted || e.mute;
                    if (x.length > 0)
                        out.push_back (x);
                }
            }
        }
        return out;
    }

    //==========================================================================
    void readTime()
    {
        if (auto* b = root.child (0x1028))
            if (const auto r = whole (b->all, 4); r >= 8000 && r <= 384000)
                rate = r;

        auto* b = root.child (0x2028);
        if (b == nullptr)
            b = below (&root, { 0x2718, 0x2028 });
        if (b != nullptr)
        {
            // "Tempo", version, size, u32 how many, u32, and for each: "Const", u16, u32 the size of the rest, "TMS", u16, u32 20,
            // ten bytes, i64 where, two bytes, the tempo, u32 the note value it counts. A slope is written as many steps
            const auto o = b->own();
            constexpr juce::uint8 beginning[] { 'C', 'o', 'n', 's', 't', 1, 0 };
            for (auto i = o.begin(); (int) p.tempo.size() < 100000;)
            {
                i = std::search (i, o.end(), std::begin (beginning), std::end (beginning));
                const auto at = (size_t) (i - o.begin());
                if (at + 52 > o.size())
                    break;
                const auto beat = (double) (number (o, at + 30, 8) - zero) / ticksInBeat;
                const auto unit = whole (o, at + 48);
                const auto bits = number (o, at + 40, 8);
                double bpm;
                std::memcpy (&bpm, &bits, 8);
                bpm *= unit > 0 ? unit / ticksInBeat : 1.0;
                if (bpm >= 20 && bpm <= 400 && beat < 1.0e7)
                    p.tempo.push_back ({ juce::jmax (0.0, beat), bpm, true });
                i += 7;
            }
            std::stable_sort (p.tempo.begin(), p.tempo.end(), [] (auto& x, auto& y) { return x.beat < y.beat; });
            if (! p.tempo.empty())
                p.bpm = p.tempo.front().bpm;
            if (p.tempo.size() < 2)
                p.tempo.clear();
        }
        tempo.set (p.bpm, p.tempo);

        // "Meter", version, size, u32 how many, and for each 36 bytes: i64 where, u32 bar, above, below. None is 4/4
        b = root.child (0x2029);
        if (b == nullptr)
            b = below (&root, { 0x2719, 0x2029 });
        if (b != nullptr)
        {
            const auto o = b->own();
            bool changes = false;
            for (size_t i = 0; i < (size_t) juce::jlimit (0, 100000, whole (o, 13)) && 17 + 36 * (i + 1) <= o.size(); ++i)
            {
                const auto above = whole (o, 17 + 36 * i + 12), under = whole (o, 17 + 36 * i + 16);
                if (above < 1 || above > 32 || under < 1 || under > 32 || ! juce::isPowerOfTwo (under))
                    continue;
                if (p.beatsInBar == 0)
                {
                    p.beatsInBar = above;
                    p.beatUnit = under;
                }
                changes = changes || above != p.beatsInBar || under != p.beatUnit;
            }
            if (changes)
                p.skipped.add ("Changes of the time signature: a project has one here, " + String (p.beatsInBar) + "/" + String (p.beatUnit));
        }

        if (auto* list = root.child (0x2030))
            for (auto* m : list->list (0x2077))
            {
                const auto h = m->start();
                size_t at = 8;
                const auto name = string (h, at);
                // 1: a marker, 2: a selection. Others are only views
                if (const auto kind = octet (h, 5) & 3; at + 16 <= h.size() && (kind == 1 || kind == 2))
                    if (const auto where = number (h, at, 8); where >= 0 && where < zero)
                        p.markers.push_back ({ name, (double) where / rate });
            }
        std::sort (p.markers.begin(), p.markers.end(), [] (auto& a, auto& b) { return a.position < b.position; });
    }

    //==========================================================================
    /** Notes by the name of the MIDI track, in order: there can be two of one name. */
    std::vector<std::pair<String, std::vector<ImportedProject::MidiItem>>> readNotes()
    {
        struct Chunk { juce::int64 from = 0; std::vector<edits::PlayedNote> notes; double end = 0; };       // beats from its beginning
        std::vector<Chunk> chunks;
        for (auto* b : root.list (0x2000))
        {
            constexpr juce::uint8 mark[] { 'M', 'd', 'N', 'L', 'B' };
            const auto o = b->all;
            for (auto i = o.begin();;)
            {
                i = std::search (i, o.end(), std::begin (mark), std::end (mark));
                if (i == o.end())
                    break;
                auto at = (size_t) (i - o.begin()) + 11;
                const auto count = whole (o, at);
                at += 4;
                Chunk c;
                c.from = number (o, at, 5);
                for (int n = 0; n < count && at + 18 <= o.size(); ++n, at += 35)
                {
                    edits::PlayedNote note;
                    note.start = (double) (number (o, at, 5) - c.from) / ticksInBeat;
                    note.pitch = juce::jlimit (0, 127, octet (o, at + 8));
                    note.length = (double) number (o, at + 9, 5) / ticksInBeat;
                    note.velocity = juce::jlimit (1, 127, octet (o, at + 17));
                    c.end = juce::jmax (c.end, note.start + note.length);
                    c.notes.push_back (note);
                }
                chunks.push_back (std::move (c));
                i = o.begin() + (std::ptrdiff_t) juce::jmin (o.size(), juce::jmax (at, (size_t) (i - o.begin()) + 5));
            }
        }

        std::vector<ImportedProject::MidiItem> parts;
        const auto* list = root.child (0x2634) != nullptr ? root.child (0x2634) : root.child (0x2002);
        if (list != nullptr)
            for (auto& b : list->children)
                for (auto& n : b.children)
                {
                    if ((b.type != 0x2633 && b.type != 0x2001) || (n.type != 0x2628 && n.type != 0x1007))
                        continue;
                    const auto own = n.own();
                    const auto s = shapeOf (own);
                    ImportedProject::MidiItem m;
                    m.name = s.name;
                    if (const auto c = whole (b.after (n), 0); c >= 0 && c < (int) chunks.size())
                    {
                        auto& chunk = chunks[(size_t) c];
                        const auto shift = s.length > 0 && s.offset > 0 ? (double) (chunk.from - s.offset) / ticksInBeat : 0.0;
                        m.length = s.length > 0 ? (double) s.length / ticksInBeat : chunk.end;
                        for (auto note : chunk.notes)
                        {
                            note.start += shift;
                            if (note.start < 0 || note.start >= m.length)
                                continue;
                            note.length = juce::jmin (note.length, m.length - note.start);
                            m.notes.push_back (note);
                        }
                    }
                    parts.push_back (std::move (m));
                }

        std::vector<std::pair<String, std::vector<ImportedProject::MidiItem>>> out;
        if (auto* lists = root.child (0x1058))
            for (auto* t : lists->list (0x1057))
            {
                size_t at = 2;
                out.push_back ({ string (t->start(), at), {} });
                for (auto* e : t->list (0x1056))
                    for (auto* q : e->list (0x104f))
                        if (const auto i = whole (q->all, 4); i >= 0 && i < (int) parts.size() && parts[(size_t) i].length > 0)
                        {
                            auto m = parts[(size_t) i];
                            m.position = juce::jmax (0.0, (double) (number (q->all, 9, 5) - zero) / ticksInBeat);
                            m.muted = octet (q->all, 2) > 0;
                            out.back().second.push_back (std::move (m));
                        }
            }
        return out;
    }

    //==========================================================================
    std::map<String, String> plugins;           ///< twelve letters -> name

    static String key (Bytes b, size_t at, bool turned)
    {
        String s;
        for (size_t i = 0; i < 12; ++i)
            s << String::toHexString (octet (b, at + (turned ? i / 4 * 4 + 3 - i % 4 : i))).paddedLeft ('0', 2);
        return s;
    }

    void readPluginNames (const Block& b)
    {
        for (auto& c : b.children)
        {
            if (c.type == 0x1017)
            {
                const auto o = c.own();
                size_t at = 3;
                if (octet (o, 2) == 3)
                    if (const auto name = string (o, at); at + 12 <= o.size())
                    {
                        const auto k = key (o, at, true);
                        plugins.emplace (k, name);
                        plugins.emplace (k.substring (0, 16), name);        // the same with other channels
                    }
            }
            else
            {
                readPluginNames (c);
            }
        }
    }

    void readInserts (const Block* strip, bool midi, std::vector<ImportedProject::Plugin>& out)
    {
        const auto* rack = strip != nullptr ? strip->child (0x2627) : nullptr;
        if (rack == nullptr)
            return;
        for (auto& c : rack->children)
        {
            const auto* slot = c.type == 0x2617 ? c.child (0x2616) : c.type == 0x2616 ? &c : nullptr;
            const auto* state = below (slot, { 0x2615, 0x2613, 0x1038 });
            if (state == nullptr)
                continue;
            const auto o = state->own();
            const auto k = key (o, 18, false);
            auto name = plugins.find (k);
            if (name == plugins.end())
                name = plugins.find (k.substring (0, 16));
            if (name == plugins.end() || name->second.isEmpty())
                continue;
            ImportedProject::Plugin x;
            x.format = "AAX";
            x.name = name->second;
            x.on = octet (slot->own(), 2) == 0;
            x.instrument = midi && out.empty();
            out.push_back (std::move (x));
        }
    }

    /** Value of a line of automation at every point. Empty if nothing moves. */
    std::vector<std::pair<double, int>> movesOf (const Block* b)
    {
        std::vector<std::pair<double, int>> out;
        if (b == nullptr)
            return out;
        const auto o = b->all;
        const auto count = whole (o, 12);
        if (o.size() <= 32 || count < 2 || 24 + 6 * (size_t) count > o.size())
            return out;
        for (size_t i = 0; i < (size_t) count; ++i)
            out.push_back ({ (double) (juce::uint32) whole (o, 24 + 6 * i) / rate, (int) (juce::int16) half (o, 28 + 6 * i) });
        if (std::all_of (out.begin(), out.end(), [&] (auto& x) { return x.second == out.front().second; }))
            return {};
        // Pro Tools writes a point for every movement. Those on a level line say nothing
        std::vector<std::pair<double, int>> needed;
        for (size_t i = 0; i < out.size(); ++i)
            if (i == 0 || i + 1 == out.size() || out[i].second != needed.back().second || out[i].second != out[i + 1].second)
                needed.push_back (out[i]);
        return needed;
    }

    //==========================================================================
    /** A fader in tenths of a decibel: where it stands, and how it moves. */
    struct Fader
    {
        double still = 0;
        std::vector<std::pair<double, int>> moves;

        double at (double second) const
        {
            const auto next = std::upper_bound (moves.begin(), moves.end(), second, [] (double s, auto& m) { return s < m.first; });
            if (next == moves.begin())
                return moves.empty() ? still : moves.front().second;
            const auto last = std::prev (next);
            if (next == moves.end() || next->first <= last->first)
                return last->second;
            return last->second + (next->second - last->second) * (second - last->first) / (next->first - last->first);
        }
    };

    /** What is heard if several faders work on one track. All the way down stays silent. */
    static double together (const std::vector<Fader>& all, double second)
    {
        double sum = 0;
        for (auto& f : all)
        {
            const auto v = second < 0 ? f.still : f.at (second);
            if (v <= -600)
                return -60;
            sum += v / 10;
        }
        return juce::jlimit (-60.0, 6.0, sum);
    }

    struct Group { String name; int vca = -1; bool on = true, mix = false, edit = false; std::vector<int> strips; };

    /** Mix and edit groups. A VCA is a track of its own that one of them is tied to.

        Name, u8 0 edit, 1 mix, more: both, i32 number, two u8 whether the edit and the mix group are on, u32 how many tracks, u16 for each,
        two bytes, u32 what is linked, the volume first, u32, u16 the VCA
    */
    std::vector<Group> readGroups()
    {
        std::vector<Group> out;
        std::set<int> known;            // the list is there twice
        if (auto* all = root.child (0x202b))
            for (auto* b : all->list (0x202a))
            {
                const auto o = b->own();
                size_t at = 2;
                Group g;
                g.name = string (o, at);
                const auto kind = octet (o, at), id = whole (o, at + 1), count = whole (o, at + 7);
                const auto end = at + 11 + 2 * (size_t) juce::jlimit (0, 0xffff, count);
                if (id < 0 || count < 1 || end + 12 > o.size() || ! known.insert (id).second)       // -1 is "all"
                    continue;
                for (int i = 0; i < count; ++i)
                    g.strips.push_back (half (o, at + 11 + 2 * (size_t) i));
                if (const auto v = half (o, end + 10); v != 0xffff)
                    g.vca = v;
                const bool editOn = octet (o, at + 5) != 0, mixOn = octet (o, at + 6) != 0;
                g.mix = kind != 0 && (g.vca >= 0 || (octet (o, end + 2) & 1) != 0);
                g.edit = kind != 1;
                g.on = (g.mix && mixOn) || (g.edit && editOn);
                if (g.on)
                {
                    g.mix = g.mix && mixOn;
                    g.edit = g.edit && editOn;
                }
                if (g.mix || g.edit)
                    out.push_back (std::move (g));
            }
        // a track is in one group here: VCAs first, then what is switched on, then what moves faders
        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b)
        {
            const auto rank = [] (const Group& g) { return (g.vca >= 0 ? 0 : 4) + (g.on ? 0 : 2) + (g.mix ? 0 : 1); };
            return rank (a) < rank (b);
        });
        return out;
    }

    /** Twenty-three colours around the circle in three shades, the first of each twice. */
    static int colourOf (int number)
    {
        if (number < 24 || number > 95)
            return -1;
        const auto shade = (number - 24) / 24, hue = juce::jmax (0, (number - 24) % 24 - 1);
        constexpr float bright[] { 0.9f, 0.65f, 0.42f };
        const auto h = std::fmod (0.695f + (float) hue / 23.0f, 1.0f) * 6.0f;
        const auto ramp = [&] (float shift) { const auto k = std::fmod (shift + h, 6.0f); return juce::roundToInt (255 * bright[shade] * (1 - juce::jlimit (0.0f, 1.0f, juce::jmin (k, 4.0f - k)))); };
        return ramp (5) << 16 | ramp (3) << 8 | ramp (1);
    }

    //==========================================================================
    /** Puts the clips of one track on one of its playlists. */
    void place (const std::vector<int>& channels, int number, ImportedProject::Track& t)
    {
        const auto listOf = [&] (size_t c) { return c < channels.size() && channels[c] >= 0 && channels[c] < (int) playlists.size() ? &playlists[(size_t) channels[c]] : nullptr; };
        const auto* first = listOf (0);
        if (first == nullptr)
            return;
        const auto left = placed (*first, t.name);
        std::vector<Placed> right;
        if (auto* second = listOf (1))
        {
            const auto said = p.skipped.size();
            right = placed (*second, t.name);
            p.skipped.removeRange (said, p.skipped.size() - said);          // the left side has said it already
        }
        for (auto& x : left)
        {
            auto& c = clips[(size_t) x.clip];
            const auto fileOf = [&] (const Clip& k) { return k.file >= 0 && k.file < (int) files.size() ? files[(size_t) k.file] : File(); };
            auto file = fileOf (c);
            const auto label = "\"" + c.name + "\" on \"" + t.name + "\"";
            if (file == File())
            {
                p.skipped.add (label + ": file not found, " + (c.file >= 0 ? fileNames[c.file] : String()));
                continue;
            }
            if (! importing::isAudio (file.getFileName()))
            {
                p.skipped.add (label + ": unsupported format " + file.getFileExtension());
                continue;
            }

            auto name = c.name;
            const auto partner = std::find_if (right.begin(), right.end(), [&] (auto& r) { return r.at == x.at && r.length == x.length; });
            if (partner != right.end())
            {
                if (name.endsWith (".L"))
                    name = name.dropLastCharacters (2);
                if (const auto other = fileOf (clips[(size_t) partner->clip]); other != File() && other != file && partner->offset == x.offset)
                {
                    // both sides become one file
                    const auto stem = file.getFileNameWithoutExtension();
                    const auto made = File::getSpecialLocation (File::tempDirectory).getChildFile ("Torch import").getChildFile (String::toHexString (file.getFullPathName().hashCode64()))
                                          .getChildFile ((stem.endsWithIgnoreCase (".L") ? stem.dropLastCharacters (2) : stem) + ".wav");
                    p.joined[made.getFullPathName()] = { file, other };
                    file = made;
                }
            }
            if (channels.size() > 2)
                p.skipped.addIfNotAlreadyThere ("\"" + t.name + "\": has " + String (channels.size()) + " channels, the first two are there");

            ImportedProject::Item i;
            i.file = file;
            i.name = name;
            i.playlist = number;
            i.muted = x.muted;
            i.position = (double) x.at / rate;
            i.length = (double) x.length / rate;
            i.rate = c.rate;
            i.offset = (double) x.offset * c.rate / rate;
            i.fadeIn = (double) x.fadeIn / rate;
            i.fadeOut = (double) x.fadeOut / rate;
            if (c.gain >= 0 && c.gain < (int) gains.size())
            {
                i.gainDb = gains[(size_t) c.gain];
                if (lines.count (c.gain) != 0)
                    p.skipped.add (label + ": its gain changes inside, here it is the same everywhere");
            }
            t.items.push_back (std::move (i));
        }
    }

    void readTracks()
    {
        const auto* strips = root.child (0x2624);
        const auto* heads = root.child (0x2519);
        if (strips == nullptr || heads == nullptr)
            return;
        const auto names = heads->list (0x251a);
        const auto count = strips->children.size();
        if (names.size() < count)
            return;
        readPluginNames (root);

        // every list of clips: name, ?, u32 number of channels, u16 for each of them
        std::vector<std::pair<String, std::vector<int>>> lists;
        if (auto* all = root.child (0x1015))
            for (auto* e : all->list (0x1014))
            {
                const auto o = e->start();
                size_t at = 2;
                lists.push_back ({ string (o, at), {} });
                const auto channels = whole (o, at + 1);
                for (int c = 0; c < channels && c < 64 && at + 7 + 2 * (size_t) c <= o.size(); ++c)
                    lists.back().second.push_back (half (o, at + 5 + 2 * (size_t) c));
            }
        auto notes = readNotes();

        enum { audio = 0x261c, master = 0x261d, aux = 0x261e, vca = 0x261f, video = 0x2623, folder = 0x263b };
        const auto groups = readGroups();
        const auto fadersOver = [&] (int n)             // of the VCAs that work on this strip, and of those that work on them
        {
            std::vector<int> found { n };
            for (size_t i = 0; i < found.size(); ++i)
                for (auto& g : groups)
                    if (g.vca >= 0 && g.vca < (int) count && strips->children[(size_t) g.vca].type == vca
                          && std::find (g.strips.begin(), g.strips.end(), found[i]) != g.strips.end()
                          && std::find (found.begin(), found.end(), g.vca) == found.end())
                        found.push_back (g.vca);
            found.erase (found.begin());
            return found;
        };
        std::vector<int> place (count, -1);             // strip -> track
        std::vector<int> inputs (count, 0xffff);
        std::map<String, int> byId;                     // any eight bytes behind the name -> strip
        struct Head { String name; std::vector<juce::uint8> own; size_t end = 0; };
        std::vector<Head> head (count);
        int masters = 0;
        for (size_t n = 0; n < count; ++n)
        {
            auto& h = head[n];
            h.own = names[n]->own();
            h.end = 4;
            h.name = string (h.own, h.end);
            for (auto at = h.end; at + 8 <= h.own.size(); ++at)
                byId.emplace (String::toHexString (h.own.data() + at, 8, 0), (int) n);
        }

        for (size_t n = 0; n < count; ++n)
        {
            auto& strip = strips->children[n];
            auto& h = head[n];
            if (strip.type == video)
                p.skipped.add ("\"" + h.name + "\": video track");
            if (strip.type == vca && std::none_of (groups.begin(), groups.end(), [&] (auto& g) { return g.vca == (int) n; }))
                p.skipped.add ("\"" + h.name + "\": VCA track without a group");
            if (strip.type == vca || strip.type == video)
                continue;

            ImportedProject::Track t;
            t.name = h.name.isNotEmpty() ? h.name : "Track " + String (n + 1);
            t.isFolder = strip.type == folder;
            t.isBus = strip.type == aux;
            t.isMidi = strip.type != audio && strip.type != master && ! t.isBus && ! t.isFolder;
            t.colour = colourOf (half (h.own, h.own.size() >= h.end + 53 ? h.end + 51 : h.own.size() - 2));
            const bool stereo = octet (h.own, h.end) != 0;

            const auto* sound = strip.child (0x261b);
            const auto* out = sound != nullptr ? sound->child (0x260d) : nullptr;
            if (out != nullptr)
            {
                inputs[n] = half (sound->own(), 3);
                if (auto* f = out->child (0x1029))
                {
                    const auto o = f->own();
                    t.volumeDb = juce::jlimit (-60.0, 12.0, whole (o, 3) / 10.0);
                    t.mute = octet (o, 7) == 1;
                    const auto a = whole (o, 15), b = whole (o, 43);
                    t.pan = juce::jlimit (-1.0, 1.0, stereo ? (a + b) / 200.0 : a / 100.0);
                }
                std::vector<Fader> faders { { t.volumeDb * 10, movesOf (out->child (0x260a)) } };
                for (auto v : fadersOver ((int) n))
                    if (auto* b = strips->children[(size_t) v].child (0x2610))
                    {
                        // the level and the mute button. The first point says how they stand
                        const auto lines = b->list (0x260a);
                        const auto first = [&] (size_t k) { return k < lines.size() && whole (lines[k]->all, 12) > 0 ? (int) (juce::int16) half (lines[k]->all, 28) : 0; };
                        faders.push_back ({ (double) first (0), lines.empty() ? std::vector<std::pair<double, int>>() : movesOf (lines[0]) });
                        t.mute = t.mute || first (1) != 0;
                    }
                automation::Line line;
                std::set<double> moments;
                for (auto& f : faders)
                    for (auto& m : f.moves)
                        moments.insert (m.first);
                for (auto second : moments)
                    line.push_back ({ tempo.beatAt (second), automation::faderOf (together (faders, second)) });
                if (faders.size() > 1)
                {
                    t.volumeDb = together (faders, -1);
                    line = automation::simplified (line, 0.002);
                }
                if (! line.empty())
                    t.automation["volume"] = std::move (line);
                if (auto* pan = below (out, { 0x260c, 0x260a }); pan != nullptr && ! stereo)
                    for (auto& [second, value] : movesOf (pan))
                        t.automation["pan"].push_back ({ tempo.beatAt (second), (value + 100) / 200.0 });
                readInserts (sound, t.isMidi, t.plugins);
            }
            if (strip.type == audio && octet (h.own, h.end + 47) == 0)
            {
                t.inactive = true;
            }

            if (strip.type == master)
            {
                // the master is there anyway
                if (masters++ == 0)
                {
                    p.masterPlugins = t.plugins;
                    p.masterDb = t.volumeDb;
                }
                else
                {
                    p.skipped.add ("\"" + t.name + "\": a further master fader");
                }
                continue;
            }

            if (strip.type == audio && sound != nullptr)
            {
                // behind the sound: u32, how many lists, and which. The one in use has the name of the track
                const auto o = strip.after (*sound);
                std::vector<int> mine;
                for (int k = 0; k < half (o, 4) && 8 + 4 * (size_t) k <= o.size(); ++k)
                    if (const auto i = half (o, 6 + 4 * (size_t) k); i < (int) lists.size())
                        mine.push_back (i);
                std::stable_partition (mine.begin(), mine.end(), [&] (int i) { return lists[(size_t) i].first == t.name; });
                int number = 0;
                for (auto i : mine)
                {
                    const auto had = t.items.size();
                    this->place (lists[(size_t) i].second, number, t);
                    if (number == 0 || t.items.size() > had)
                        ++number;
                }
            }
            if (t.isMidi)
                if (const auto i = std::find_if (notes.begin(), notes.end(), [&] (auto& x) { return x.first == t.name; }); i != notes.end())
                {
                    t.midi = std::move (i->second);
                    notes.erase (i);
                }
            place[n] = (int) p.tracks.size();
            p.tracks.push_back (std::move (t));
        }

        for (auto& g : groups)
        {
            std::vector<int> members;
            for (auto n : g.strips)
                if (n < (int) count && place[(size_t) n] >= 0 && p.tracks[(size_t) place[(size_t) n]].group < 0)
                    members.push_back (place[(size_t) n]);
            if (members.size() < 2)
                continue;
            for (auto t : members)
                p.tracks[(size_t) t].group = (int) p.groups.size();
            p.groups.push_back ({ g.vca >= 0 && g.vca < (int) count && head[(size_t) g.vca].name.isNotEmpty() ? head[(size_t) g.vca].name : g.name, g.on, g.mix, g.edit });
        }

        // owner, number of children, children. An id is five bytes, 2a 00 00 00, and eight that are its own
        if (auto* b = root.child (0x210c))
        {
            const auto o = b->all;
            const auto trackAt = [&] (size_t at)
            {
                const auto i = at + 17 <= o.size() ? byId.find (String::toHexString (o.data() + at + 9, 8, 0)) : byId.end();
                return i != byId.end() ? place[(size_t) i->second] : -1;
            };
            size_t at = 6;
            for (int n = whole (o, 2); --n >= 0 && at + 21 <= o.size();)
            {
                const auto owner = trackAt (at);
                auto children = whole (o, at + 17);
                for (at += 21; --children >= 0 && at + 17 <= o.size(); at += 17)
                    if (const auto child = trackAt (at); owner >= 0 && child >= 0 && child != owner)
                    {
                        p.tracks[(size_t) child].folder = owner;
                        p.tracks[(size_t) owner].isFolder = true;
                        p.tracks[(size_t) owner].isBus = false;
                    }
            }
        }
        // Torch wants a folder to stand before what is in it. Whatever says otherwise is not a folder
        for (size_t n = 0; n < p.tracks.size(); ++n)
            if (p.tracks[n].folder >= (int) n)
                p.tracks[n].folder = -1;

        // A send or an output names a path. What takes its sound from the same path is where it goes
        const auto busAt = [&] (const Block* slot) -> int
        {
            const auto* to = slot != nullptr ? slot->child (0x260e) : nullptr;
            const auto path = to != nullptr ? half (to->own(), 2) : 0xffff;
            if (path != 0xffff)
                for (size_t n = 0; n < count; ++n)
                    if (inputs[n] == path && place[n] >= 0 && strips->children[n].type == aux)
                        return place[n];
            return -1;
        };
        for (size_t n = 0; n < count; ++n)
        {
            const auto* sound = strips->children[n].child (0x261b);
            if (place[n] < 0 || sound == nullptr)
                continue;
            const auto slots = sound->list (0x260d);
            auto& t = p.tracks[(size_t) place[n]];
            if (! slots.empty())
            {
                const auto bus = busAt (slots[0]);
                // only a folder with an input of its own lets the sound pass through
                int around = t.folder;
                while (around >= 0)
                {
                    const auto s = std::find (place.begin(), place.end(), around) - place.begin();
                    if (strips->children[(size_t) s].type == aux)
                        break;
                    around = p.tracks[(size_t) around].folder;
                }
                // left and right mean another thing if the track goes to one of the channels of a surround path
                if (auto* f = slots[0]->child (0x1029); f != nullptr && bus < 0 && octet (head[n].own, head[n].end) == 0 && whole (f->own(), 19) != 0)
                    t.pan = 0;
                if (bus >= 0)
                    t.output = bus == around ? (int) ImportedProject::asUsual : bus;
                else if (around >= 0)
                    t.output = ImportedProject::toMaster;
            }
            for (size_t s = 1; s < slots.size(); ++s)
                if (const auto bus = busAt (slots[s]); bus >= 0)
                    if (auto* f = slots[s]->child (0x1029))
                    {
                        const auto o = f->own();
                        if (octet (o, 7) != 1)
                            p.tracks[(size_t) bus].receives.push_back ({ place[n], juce::jlimit (-60.0, 6.0, whole (o, 3) / 10.0), octet (o, 2) == 0 });
                    }
        }
        for (auto& [name, items] : notes)
            if (! items.empty())
                p.skipped.add ("\"" + name + "\": a further playlist with notes");
    }
};
} // namespace

bool importing::readProTools (const File& ptx, ImportedProject& p)
{
    Reader r (ptx, p);
    if (! r.open())
        return false;
    r.readTime();
    r.readFiles();
    r.findFiles();
    r.readClips();
    r.readTracks();
    return true;
}
} // namespace nd
