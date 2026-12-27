#pragma once
#include <juce_graphics/juce_graphics.h>
#include <vector>

class ISVCEncoder;
class ISVCDecoder;

namespace nd
{
/** One picture as the codec wants it: brightness, and two colours at half the size. */
struct Yuv
{
    int width = 0, height = 0;              ///< even
    std::vector<juce::uint8> y, u, v;

    void resize (int w, int h);
    bool operator== (const Yuv&) const = default;

    /** Shrunk to this size. It is not made bigger. */
    static Yuv from (const juce::Image&, int maxWidth, int maxHeight);
    /** No larger than it has to be for this many pixels. */
    juce::Image toImage (int wantedWidth, int wantedHeight) const;
};

/** H.264, good for a face or for a screen with small letters on it. */
class VideoEncoder
{
public:
    VideoEncoder (int width, int height, bool isScreen, double framesPerSecond, int bitsPerSecond);
    ~VideoEncoder();
    bool isOk() const               { return encoder != nullptr; }

    void setRate (int bitsPerSecond);
    /** Empty if this picture is better left out, or did not work. The first one, and any with "key", can be understood without the ones before. */
    std::vector<juce::uint8> encode (const Yuv&, bool key, bool& isKey, double milliseconds);

private:
    ISVCEncoder* encoder = nullptr;
    const int width, height;
};

class VideoDecoder
{
public:
    VideoDecoder();
    ~VideoDecoder();
    /** False if nothing can be seen. */
    bool decode (const void*, size_t, Yuv&);

private:
    ISVCDecoder* decoder = nullptr;
};
} // namespace nd
