#include "CompoundFile.h"
#include <algorithm>
#include <cstring>

namespace nd::aaf
{
using juce::int64;
using juce::uint32;

namespace
{
constexpr int sectorSize = 4096, smallSector = 64, smallLimit = 4096, idsPerSector = sectorSize / 4;
constexpr uint32 free_ = 0xffffffff, endOfChain = 0xfffffffe, fatSector = 0xfffffffd, difatSector = 0xfffffffc, none = 0xffffffff;
// Windows locks this part of large files, so nothing may lie there
constexpr int64 lockedSector = 0x7fffff00 / sectorSize - 1;

int64 sectorsFor (int64 bytes)      { return (bytes + sectorSize - 1) / sectorSize; }

struct Item
{
    const Entry* entry;
    uint32 left = none, right = none, child = none, sector = endOfChain;
    bool red = false;
};

bool comesFirst (const Entry* a, const Entry* b)
{
    if (a->name.length() != b->name.length())
        return a->name.length() < b->name.length();
    return a->name.toUpperCase().compare (b->name.toUpperCase()) < 0;
}

/** Children hang in a red-black tree. This makes a balanced one, whose last incomplete row is red. */
uint32 tree (std::vector<Item>& items, const std::vector<uint32>& sorted, int from, int to, int depth, int redDepth)
{
    if (from >= to)
        return none;
    const auto middle = (from + to) / 2;
    const auto id = sorted[(size_t) middle];
    const auto left = tree (items, sorted, from, middle, depth + 1, redDepth), right = tree (items, sorted, middle + 1, to, depth + 1, redDepth);
    items[id].left = left;
    items[id].right = right;
    items[id].red = depth == redDepth;
    return id;
}

void list (std::vector<Item>& items, const Entry& e, uint32 id)
{
    std::vector<const Entry*> children;
    for (auto& c : e.children)
        children.push_back (c.get());
    std::sort (children.begin(), children.end(), comesFirst);

    std::vector<uint32> ids;
    for (auto* c : children)
    {
        ids.push_back ((uint32) items.size());
        items.push_back ({ c });
    }
    int rows = 0;
    while ((1 << rows) - 1 < (int) ids.size())
        ++rows;
    const bool full = (1 << rows) - 1 == (int) ids.size();
    items[id].child = tree (items, ids, 0, (int) ids.size(), 0, full ? -1 : rows - 1);

    for (size_t i = 0; i < children.size(); ++i)
        if (children[i]->folder)
            list (items, *children[i], ids[i]);
}

/** Hands out sectors and remembers their chains. */
struct Sectors
{
    std::vector<uint32> fat;

    uint32 next (uint32 mark)
    {
        if ((int64) fat.size() == lockedSector)
            fat.push_back (endOfChain);
        fat.push_back (mark);
        return (uint32) fat.size() - 1;
    }
    uint32 chain (int64 count)
    {
        uint32 first = endOfChain, last = endOfChain;
        for (int64 i = 0; i < count; ++i)
        {
            const auto s = next (endOfChain);
            if (last == endOfChain)     first = s;
            else                        fat[last] = s;
            last = s;
        }
        return first;
    }
};

struct Output
{
    juce::OutputStream& out;
    int64 sector = 0;

    void pad()
    {
        if (const auto over = out.getPosition() % sectorSize; over != 0)
            out.writeRepeatedByte (0, (size_t) (sectorSize - over));
        skipLocked();
    }
    void skipLocked()
    {
        if (out.getPosition() / sectorSize - 1 == lockedSector)
            out.writeRepeatedByte (0, sectorSize);
    }
};

/** Passes everything on, and leaves the locked sector out. */
struct SkippingStream : juce::OutputStream
{
    explicit SkippingStream (Output& o) : output (o) {}
    void flush() override                       {}
    bool setPosition (int64) override           { return false; }
    int64 getPosition() override                { return written; }
    bool write (const void* data, size_t size) override
    {
        auto* bytes = static_cast<const char*> (data);
        while (size > 0)
        {
            output.skipLocked();
            const auto room = (size_t) (sectorSize - output.out.getPosition() % sectorSize), now = juce::jmin (room, size);
            if (! output.out.write (bytes, now))
                return false;
            bytes += now;
            size -= now;
            written += (int64) now;
        }
        return true;
    }
    Output& output;
    int64 written = 0;
};
} // namespace

Entry& Entry::folderNamed (const juce::String& n)
{
    for (auto& c : children)
        if (c->name == n)
            return *c;
    children.push_back (std::make_unique<Entry>());
    children.back()->name = n;
    return *children.back();
}

void Entry::stream (const juce::String& n, juce::MemoryBlock block)
{
    children.push_back (std::make_unique<Entry>());
    auto& s = *children.back();
    s.name = n;
    s.folder = false;
    s.size = (int64) block.getSize();
    s.data = std::move (block);
}

void Entry::stream (const juce::String& n, int64 bytes, std::function<bool (juce::OutputStream&)> w)
{
    stream (n, {});
    children.back()->size = bytes;
    children.back()->writer = std::move (w);
}

bool writeCompoundFile (const Entry& root, juce::OutputStream& out)
{
    std::vector<Item> items { { &root } };
    list (items, root, 0);

    // small streams share one big stream
    Sectors sectors;
    juce::MemoryOutputStream small;
    std::vector<uint32> smallFat;
    std::vector<Item*> large;
    for (auto& i : items)
    {
        if (i.entry->folder || i.entry->size == 0)
            continue;
        if (i.entry->size >= smallLimit)
        {
            i.sector = sectors.chain (sectorsFor (i.entry->size));
            large.push_back (&i);
            continue;
        }
        i.sector = (uint32) smallFat.size();
        const auto before = small.getPosition();
        if (i.entry->writer != nullptr)     i.entry->writer (small);
        else                                small << i.entry->data;
        if (small.getPosition() - before != i.entry->size)
            return false;
        while (small.getPosition() % smallSector != 0)
            small.writeByte (0);
        const auto count = (small.getPosition() - before) / smallSector;
        for (int64 n = 1; n <= count; ++n)
            smallFat.push_back (n == count ? endOfChain : (uint32) smallFat.size() + 1);
    }

    items[0].sector = small.getPosition() > 0 ? sectors.chain (sectorsFor (small.getPosition())) : endOfChain;
    const auto smallFatSectors = sectorsFor ((int64) smallFat.size() * 4);
    const auto firstSmallFat = sectors.chain (smallFatSectors);
    const auto directorySectors = sectorsFor ((int64) items.size() * 128);
    const auto firstDirectory = sectors.chain (directorySectors);

    // the table of sectors needs sectors itself
    std::vector<uint32> fatPlaces, difatPlaces;
    while ((int64) fatPlaces.size() * idsPerSector < (int64) sectors.fat.size())
    {
        fatPlaces.push_back (sectors.next (fatSector));
        while (109 + (int64) difatPlaces.size() * (idsPerSector - 1) < (int64) fatPlaces.size())
            difatPlaces.push_back (sectors.next (difatSector));
    }
    sectors.fat.resize (fatPlaces.size() * idsPerSector, free_);

    //--- header
    Output o { out };
    const juce::uint8 signature[] = { 0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1 };
    // "AAF file with sectors of 4096 bytes", in a place that other kinds of file leave empty
    const juce::uint8 kind[] = { 0x01, 0x02, 0x01, 0x0d, 0x00, 0x02, 0x00, 0x00, 0x06, 0x0e, 0x2b, 0x34, 0x03, 0x02, 0x01, 0x01 };
    out.write (signature, 8);
    out.write (kind, 16);
    out.writeShort (0x3e);
    out.writeShort (4);
    out.writeShort ((short) 0xfffe);
    out.writeShort (12);
    out.writeShort (6);
    out.writeRepeatedByte (0, 6);
    out.writeInt ((int) directorySectors);
    out.writeInt ((int) fatPlaces.size());
    out.writeInt ((int) firstDirectory);
    out.writeInt (0);
    out.writeInt (smallLimit);
    out.writeInt ((int) firstSmallFat);
    out.writeInt ((int) smallFatSectors);
    out.writeInt ((int) (difatPlaces.empty() ? endOfChain : difatPlaces.front()));
    out.writeInt ((int) difatPlaces.size());
    for (size_t i = 0; i < 109; ++i)
        out.writeInt ((int) (i < fatPlaces.size() ? fatPlaces[i] : free_));
    o.pad();

    //--- contents, in the order in which the sectors were handed out
    for (auto* i : large)
    {
        SkippingStream s (o);
        const bool ok = i->entry->writer != nullptr ? i->entry->writer (s) : s.write (i->entry->data.getData(), i->entry->data.getSize());
        if (! ok || s.written != i->entry->size)
            return false;
        o.pad();
    }
    {
        SkippingStream s (o);
        s.write (small.getData(), small.getDataSize());
        o.pad();
        SkippingStream t (o);
        for (auto x : smallFat)
            t.writeInt ((int) x);
        while (t.written % sectorSize != 0)
            t.writeInt ((int) free_);
        o.pad();
    }
    {
        SkippingStream s (o);
        for (size_t n = 0; n < (size_t) (directorySectors * sectorSize / 128); ++n)
        {
            char raw[128] = {};
            juce::MemoryOutputStream d (raw, sizeof (raw));
            if (n < items.size())
            {
                auto& i = items[n];
                const auto name = n == 0 ? juce::String ("Root Entry") : i.entry->name;
                const auto length = juce::jmin (31, name.length());
                for (int c = 0; c < length; ++c)
                    d.writeShort ((short) name[c]);
                d.writeRepeatedByte (0, (size_t) (64 - length * 2));
                d.writeShort ((short) ((length + 1) * 2));
                d.writeByte (n == 0 ? 5 : i.entry->folder ? 1 : 2);
                d.writeByte (i.red ? 0 : 1);
                for (auto x : { i.left, i.right, i.child })
                    d.writeInt ((int) x);
                if (i.entry->folder)    d << i.entry->classId;
                else                    d.writeRepeatedByte (0, 16);
                d.writeRepeatedByte (0, 20);
                d.writeInt ((int) (i.entry->folder && n != 0 ? 0 : i.sector));
                d.writeInt64 (n == 0 ? small.getPosition() : i.entry->folder ? 0 : i.entry->size);
            }
            else
            {
                d.writeRepeatedByte (0, 68);
                d.writeRepeatedByte (0xff, 12);
            }
            d.flush();
            s.write (raw, sizeof (raw));
        }
        o.pad();
    }

    //--- tables. Their sectors lie mixed, so they are put together first
    std::vector<std::pair<uint32, juce::MemoryBlock>> tables;
    for (size_t i = 0; i < fatPlaces.size(); ++i)
        tables.push_back ({ fatPlaces[i], juce::MemoryBlock (sectors.fat.data() + i * idsPerSector, sectorSize) });
    for (size_t i = 0; i < difatPlaces.size(); ++i)
    {
        std::vector<uint32> ids ((size_t) idsPerSector, free_);
        for (size_t k = 0; k + 1 < ids.size(); ++k)
            if (const auto place = 109 + i * (ids.size() - 1) + k; place < fatPlaces.size())
                ids[k] = fatPlaces[place];
        ids.back() = i + 1 < difatPlaces.size() ? difatPlaces[i + 1] : endOfChain;
        tables.push_back ({ difatPlaces[i], juce::MemoryBlock (ids.data(), sectorSize) });
    }
    std::sort (tables.begin(), tables.end(), [] (auto& a, auto& b) { return a.first < b.first; });
    for (auto& [place, block] : tables)
    {
        o.skipLocked();
        if (out.getPosition() != ((int64) place + 1) * sectorSize)
            return false;
        out.write (block.getData(), block.getSize());
    }
    out.flush();
    return true;
}
} // namespace nd::aaf
