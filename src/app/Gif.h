#pragma once
#include <juce_graphics/juce_graphics.h>

/** An animated GIF. JUCE reads only the first picture of one. The pictures are unpacked one at a time while it plays,
    so that a long one needs no more memory than a short one. */
class Gif
{
public:
    /** The whole file. The first picture is there at once, if it can be read. */
    explicit Gif (juce::MemoryBlock file);
    bool isValid() const                    { return valid; }
    /** Always the same image, with new contents after next(). */
    const juce::Image& picture() const      { return canvas; }
    /** How long the picture stays, in ms. */
    int delay() const                       { return wait; }
    /** More than one picture. */
    bool moves() const                      { return several; }
    /** Draws the next one, and after the last the first again. */
    void next();

private:
    struct Palette { juce::uint32 colours[256] {}; };

    const juce::MemoryBlock data;
    size_t start = 0, at = 0;               ///< of the first block, and of the next one
    int width = 0, height = 0, wait = 100;
    bool valid = false, several = false;
    Palette common;
    juce::Image canvas, before;             ///< before: for pictures that vanish again and leave what was there
    juce::Rectangle<int> last;
    int lastWay = 0;                        ///< what happens to the last picture before the next: 2 goes away, 3 gives back what was there

    int byte (size_t i) const               { return i < data.getSize() ? (int) static_cast<const juce::uint8*> (data.getData())[i] : 0; }
    int word (size_t i) const               { return byte (i) + 256 * byte (i + 1); }
    size_t readPalette (size_t from, int flags, Palette&) const;
    size_t pastBlocks (size_t from) const;
    bool drawNext();
    void draw (juce::Rectangle<int> area, bool interlaced, const Palette&, int transparent, size_t from);
};
