#include "Gif.h"

using namespace juce;

Gif::Gif (MemoryBlock file) : data (std::move (file))
{
    constexpr int64 mostPixels = 16 << 20;
    if (data.getSize() < 14 || (std::memcmp (data.getData(), "GIF89a", 6) != 0 && std::memcmp (data.getData(), "GIF87a", 6) != 0))
        return;
    width = word (6);
    height = word (8);
    if (width == 0 || height == 0 || (int64) width * height > mostPixels)
        return;
    start = readPalette (13, byte (10), common);
    at = start;
    canvas = Image (Image::ARGB, width, height, true, SoftwareImageType());
    valid = drawNext();
    if (valid)
    {
        // is there another one?
        auto i = at;
        while (byte (i) == 0x21)
            i = pastBlocks (i + 2);
        several = byte (i) == 0x2c;
    }
}

size_t Gif::readPalette (size_t from, int flags, Palette& p) const
{
    if ((flags & 0x80) == 0)
        return from;
    const auto count = (size_t) 2 << (flags & 7);
    for (size_t i = 0; i < count; ++i)
        p.colours[i] = 0xff000000u | (uint32) byte (from + i * 3) << 16 | (uint32) byte (from + i * 3 + 1) << 8 | (uint32) byte (from + i * 3 + 2);
    return from + count * 3;
}

size_t Gif::pastBlocks (size_t from) const
{
    while (from < data.getSize())
    {
        const auto size = (size_t) byte (from);
        from += size + 1;
        if (size == 0)
            break;
    }
    return from;
}

void Gif::next()
{
    if (valid && ! drawNext())
    {
        at = start;
        last = {};
        lastWay = 0;
        canvas.clear (canvas.getBounds());
        drawNext();
    }
}

/** False at the end. */
bool Gif::drawNext()
{
    int way = 0, transparent = -1;
    while (at < data.getSize())
    {
        const auto kind = byte (at);
        if (kind == 0x21)
        {
            if (byte (at + 1) == 0xf9)
            {
                const auto flags = byte (at + 3);
                way = (flags >> 2) & 7;
                transparent = (flags & 1) != 0 ? byte (at + 6) : -1;
                // browsers do the same with those that want to go at full speed
                wait = word (at + 4) <= 1 ? 100 : word (at + 4) * 10;
            }
            at = pastBlocks (at + 2);
            continue;
        }
        if (kind != 0x2c)
            return false;

        if (lastWay == 2)
            canvas.clear (last);
        else if (lastWay == 3 && before.isValid())
        {
            canvas.clear (last);
            Graphics g (canvas);
            g.drawImageAt (before.getClippedImage (last), last.getX(), last.getY());
        }

        const Rectangle<int> area (word (at + 1), word (at + 3), word (at + 5), word (at + 7));
        const auto flags = byte (at + 9);
        auto own = common;
        const auto pixels = readPalette (at + 10, flags, own);
        if (way == 3)
            before = canvas.createCopy();
        last = area.getIntersection (canvas.getBounds());
        lastWay = way;
        draw (area, (flags & 0x40) != 0, own, transparent, pixels);
        at = pastBlocks (pixels + 1);
        return true;
    }
    return false;
}

void Gif::draw (Rectangle<int> area, bool interlaced, const Palette& palette, int transparent, size_t from)
{
    const auto smallest = byte (from++);
    if (smallest < 1 || smallest > 11 || area.isEmpty())
        return;

    Image::BitmapData out (canvas, Image::BitmapData::readWrite);
    int x = 0, y = 0, pass = interlaced ? 0 : 3;
    static constexpr int first[] { 0, 4, 2, 1 }, step[] { 8, 8, 4, 2 };
    const auto put = [&] (int index)
    {
        if (y >= area.getHeight())
            return false;
        if (index != transparent && area.getX() + x < width && area.getY() + y < height)
            reinterpret_cast<PixelARGB*> (out.getPixelPointer (area.getX() + x, area.getY() + y))->set (Colour (palette.colours[index & 255]).getPixelARGB());
        if (++x == area.getWidth())
        {
            x = 0;
            y += interlaced ? step[pass] : 1;
            while (interlaced && y >= area.getHeight() && pass < 3)
                y = first[++pass];
        }
        return true;
    };

    // LZW: every code stands for a row of pixels, which is the row of an earlier code and one pixel more
    constexpr int most = 4096;
    std::array<int16, most> earlier;
    std::array<uint8, most> pixel;
    std::array<uint8, most + 1> row;
    const int clear = 1 << smallest, end = clear + 1;
    int size = smallest + 1, count = end + 1, previous = -1, firstPixel = 0;
    for (int i = 0; i < clear; ++i)
    {
        earlier[(size_t) i] = -1;
        pixel[(size_t) i] = (uint8) i;
    }

    uint32 bits = 0;
    int numBits = 0, left = 0;
    for (;;)
    {
        while (numBits < size)
        {
            if (left == 0)
            {
                left = byte (from++);
                if (left == 0 || from >= data.getSize())
                    return;
            }
            bits |= (uint32) byte (from++) << numBits;
            numBits += 8;
            --left;
        }
        const auto code = (int) (bits & ((1u << size) - 1));
        bits >>= size;
        numBits -= size;

        if (code == end)
            return;
        if (code == clear)
        {
            size = smallest + 1;
            count = end + 1;
            previous = -1;
            continue;
        }
        if (code > count || (code == count && previous < 0) || (previous < 0 && code >= clear))
            return;         // damaged. What is there stays

        size_t length = 0;
        auto c = code;
        if (code == count)
        {
            row[length++] = (uint8) firstPixel;
            c = previous;
        }
        for (; c >= 0 && length < row.size(); c = earlier[(size_t) c])
            row[length++] = pixel[(size_t) c];
        firstPixel = row[length - 1];
        if (previous >= 0 && count < most)
        {
            earlier[(size_t) count] = (int16) previous;
            pixel[(size_t) count] = (uint8) firstPixel;
            if (++count == 1 << size && size < 12)
                ++size;
        }
        previous = code;
        while (length > 0)
            if (! put (row[--length]))
                return;
    }
}
