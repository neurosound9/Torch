#include "VideoCodec.h"
#include <codec_api.h>
#include <thread>

namespace nd
{
using juce::uint8;

void Yuv::resize (int w, int h)
{
    width = w;
    height = h;
    y.resize ((size_t) (w * h));
    u.resize ((size_t) (w / 2 * (h / 2)));
    v.resize (u.size());
}

/** The largest even size that fits, with the same proportions. */
static juce::Point<int> fitted (int w, int h, int maxW, int maxH)
{
    const auto factor = juce::jmin (1.0, (double) maxW / w, (double) maxH / h);
    const auto even = [factor] (int n) { return juce::jmax (16, (int) (n * factor / 2 + 0.01) * 2); };
    return { even (w), even (h) };
}

/** The sound needs the other cores. */
static int threadsForVideo()            { return juce::jlimit (1, 3, juce::SystemStats::getNumCpus() / 2); }

/** Where the pixels that become one begin. One more than there are. */
static std::vector<int> cuts (int from, int to)
{
    std::vector<int> c ((size_t) to + 1);
    for (int i = 0; i <= to; ++i)
        c[(size_t) i] = (int) ((juce::int64) i * from / to);
    return c;
}

Yuv Yuv::from (const juce::Image& image, int maxWidth, int maxHeight)
{
    Yuv out;
    if (image.getWidth() < 2 || image.getHeight() < 2)
        return out;
    const auto size = fitted (image.getWidth(), image.getHeight(), maxWidth, maxHeight);
    const int w = size.x, h = size.y;
    out.resize (w, h);
    const juce::Image::BitmapData data (image, juce::Image::BitmapData::readOnly);
    if (data.pixelFormat == juce::Image::SingleChannel)
        return {};
    const auto step = data.pixelStride;
    const auto across = cuts (data.width, w), down = cuts (data.height, h);

    const auto some = [&] (int begin, int end)
    {
    // the colours of a row, and of the one above it
    std::vector<int> rows[2];
    for (auto& r : rows)
        r.resize ((size_t) w * 3);
    for (int py = begin; py < end; ++py)
    {
        auto& row = rows[py & 1];
        const int top = down[(size_t) py], bottom = juce::jmax (top + 1, down[(size_t) py + 1]);
        auto* bright = out.y.data() + (size_t) py * (size_t) w;
        for (int px = 0; px < w; ++px)
        {
            const int left = across[(size_t) px], right = juce::jmax (left + 1, across[(size_t) px + 1]);
            int r = 0, g = 0, b = 0;
            for (int sy = juce::jmin (top, data.height - 1); sy < juce::jmin (bottom, data.height); ++sy)
            {
                auto* p = data.getLinePointer (sy) + juce::jmin (left, data.width - 1) * step;
                for (int sx = left; sx < right; ++sx, p += step)
                {
                    b += p[juce::PixelRGB::indexB];
                    g += p[juce::PixelRGB::indexG];
                    r += p[juce::PixelRGB::indexR];
                }
            }
            if (const int n = (bottom - top) * (right - left); n > 1)
            {
                r /= n;
                g /= n;
                b /= n;
            }
            row[(size_t) px * 3] = r;
            row[(size_t) px * 3 + 1] = g;
            row[(size_t) px * 3 + 2] = b;
            bright[px] = (uint8) (((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
        }
        if ((py & 1) == 0)
            continue;
        const auto at = (size_t) (py / 2) * (size_t) (w / 2);
        for (int cx = 0; cx < w / 2; ++cx)
        {
            int sum[3] {};
            for (auto& two : rows)
                for (int k = 0; k < 3; ++k)
                    sum[k] += two[(size_t) (cx * 6 + k)] + two[(size_t) (cx * 6 + 3 + k)];
            const int r = sum[0] / 4, g = sum[1] / 4, b = sum[2] / 4;
            out.u[at + (size_t) cx] = (uint8) (((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            out.v[at + (size_t) cx] = (uint8) (((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);
        }
    }
    };
    // large ones in parts at the same time
    const int parts = h < 700 ? 1 : threadsForVideo();
    std::vector<std::thread> others;
    for (int i = 1; i < parts; ++i)
        others.emplace_back (some, h / 2 * i / parts * 2, h / 2 * (i + 1) / parts * 2);
    some (0, h / 2 / parts * 2);
    for (auto& t : others)
        t.join();
    return out;
}

static void shrink (const std::vector<uint8>& from, int w, int h, std::vector<uint8>& to, int newW, int newH)
{
    const auto across = cuts (w, newW), down = cuts (h, newH);
    for (int y = 0; y < newH; ++y)
        for (int x = 0; x < newW; ++x)
        {
            const int left = across[(size_t) x], right = juce::jmax (left + 1, across[(size_t) x + 1]), top = down[(size_t) y], bottom = juce::jmax (top + 1, down[(size_t) y + 1]);
            int sum = 0;
            for (int sy = top; sy < bottom; ++sy)
                for (int sx = left; sx < right; ++sx)
                    sum += from[(size_t) sy * (size_t) w + (size_t) sx];
            to[(size_t) y * (size_t) newW + (size_t) x] = (uint8) (sum / ((right - left) * (bottom - top)));
        }
}

juce::Image Yuv::toImage (int wantedWidth, int wantedHeight) const
{
    if (width == 0 || height == 0)
        return {};
    if (const auto size = fitted (width, height, juce::jmax (16, wantedWidth), juce::jmax (16, wantedHeight)); size.x < width && size.y < height)
    {
        Yuv small;
        small.resize (size.x, size.y);
        shrink (y, width, height, small.y, size.x, size.y);
        shrink (u, width / 2, height / 2, small.u, size.x / 2, size.y / 2);
        shrink (v, width / 2, height / 2, small.v, size.x / 2, size.y / 2);
        return small.toImage (size.x, size.y);
    }
    juce::Image image (juce::Image::RGB, width, height, false, juce::SoftwareImageType());
    juce::Image::BitmapData data (image, juce::Image::BitmapData::writeOnly);
    const auto limited = [] (int n) { return (uint8) juce::jlimit (0, 255, n >> 8); };
    for (int py = 0; py < height; ++py)
    {
        auto* p = data.getLinePointer (py);
        auto* bright = y.data() + (size_t) py * (size_t) width;
        const auto half = (size_t) (py / 2) * (size_t) (width / 2);
        for (int px = 0; px < width; ++px, p += data.pixelStride)
        {
            const int c = 298 * (bright[px] - 16) + 128, d = u[half + (size_t) (px / 2)] - 128, e = v[half + (size_t) (px / 2)] - 128;
            p[juce::PixelRGB::indexR] = limited (c + 409 * e);
            p[juce::PixelRGB::indexG] = limited (c - 100 * d - 208 * e);
            p[juce::PixelRGB::indexB] = limited (c + 516 * d);
        }
    }
    return image;
}

//==============================================================================
VideoEncoder::VideoEncoder (int w, int h, bool isScreen, double fps, int rate) : width (w), height (h)
{
    if (WelsCreateSVCEncoder (&encoder) != 0 || encoder == nullptr)
    {
        encoder = nullptr;
        return;
    }
    int quiet = WELS_LOG_QUIET;
    encoder->SetOption (ENCODER_OPTION_TRACE_LEVEL, &quiet);
    SEncParamExt p;
    encoder->GetDefaultParams (&p);
    juce::ignoreUnused (isScreen);          // the way for screens takes much longer when something moves, and then ten times the bits
    p.iUsageType = CAMERA_VIDEO_REAL_TIME;
    p.iPicWidth = w;
    p.iPicHeight = h;
    p.iTargetBitrate = rate;
    p.iMaxBitrate = UNSPECIFIED_BIT_RATE;
    p.fMaxFrameRate = (float) fps;
    p.iRCMode = RC_BITRATE_MODE;
    p.bEnableFrameSkip = false;             // it would leave out many in a row. The sender waits instead, see VideoLink.cpp
    p.uiIntraPeriod = 0;                    // only when somebody needs one
    const int parts = h < 700 ? 1 : threadsForVideo();
    p.iMultipleThreadIdc = (unsigned short) parts;
    p.iSpatialLayerNum = p.iTemporalLayerNum = 1;
    p.iComplexityMode = LOW_COMPLEXITY;
    auto& layer = p.sSpatialLayers[0];
    layer.iVideoWidth = w;
    layer.iVideoHeight = h;
    layer.fFrameRate = (float) fps;
    layer.iSpatialBitrate = rate;
    layer.iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
    layer.uiProfileIdc = PRO_BASELINE;
    layer.sSliceArgument.uiSliceMode = parts > 1 ? SM_FIXEDSLCNUM_SLICE : SM_SINGLE_SLICE;
    layer.sSliceArgument.uiSliceNum = (unsigned) parts;
    if (encoder->InitializeExt (&p) != 0)
    {
        WelsDestroySVCEncoder (encoder);
        encoder = nullptr;
    }
}

VideoEncoder::~VideoEncoder()
{
    if (encoder == nullptr)
        return;
    encoder->Uninitialize();
    WelsDestroySVCEncoder (encoder);
}

void VideoEncoder::setRate (int rate)
{
    SBitrateInfo info {};
    info.iLayer = SPATIAL_LAYER_ALL;
    info.iBitrate = rate;
    if (encoder != nullptr)
        encoder->SetOption (ENCODER_OPTION_BITRATE, &info);
}

std::vector<uint8> VideoEncoder::encode (const Yuv& picture, bool key, bool& isKey, double ms)
{
    std::vector<uint8> out;
    if (encoder == nullptr || picture.width != width || picture.height != height)
        return out;
    if (key)
        encoder->ForceIntraFrame (true);
    SSourcePicture s {};
    s.iColorFormat = videoFormatI420;
    s.iPicWidth = width;
    s.iPicHeight = height;
    s.iStride[0] = width;
    s.iStride[1] = s.iStride[2] = width / 2;
    s.pData[0] = const_cast<uint8*> (picture.y.data());
    s.pData[1] = const_cast<uint8*> (picture.u.data());
    s.pData[2] = const_cast<uint8*> (picture.v.data());
    s.uiTimeStamp = (long long) ms;
    SFrameBSInfo f {};
    if (encoder->EncodeFrame (&s, &f) != cmResultSuccess || f.eFrameType == videoFrameTypeSkip || f.eFrameType == videoFrameTypeInvalid)
        return out;
    isKey = f.eFrameType == videoFrameTypeIDR;
    for (int i = 0; i < f.iLayerNum; ++i)
    {
        auto& layer = f.sLayerInfo[i];
        int size = 0;
        for (int k = 0; k < layer.iNalCount; ++k)
            size += layer.pNalLengthInByte[k];
        out.insert (out.end(), layer.pBsBuf, layer.pBsBuf + size);
    }
    return out;
}

//==============================================================================
VideoDecoder::VideoDecoder()
{
    if (WelsCreateDecoder (&decoder) != 0 || decoder == nullptr)
    {
        decoder = nullptr;
        return;
    }
    int quiet = WELS_LOG_QUIET;
    decoder->SetOption (DECODER_OPTION_TRACE_LEVEL, &quiet);
    SDecodingParam p {};
    p.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
    p.eEcActiveIdc = ERROR_CON_DISABLE;
    if (decoder->Initialize (&p) != 0)
    {
        WelsDestroyDecoder (decoder);
        decoder = nullptr;
    }
}

VideoDecoder::~VideoDecoder()
{
    if (decoder == nullptr)
        return;
    decoder->Uninitialize();
    WelsDestroyDecoder (decoder);
}

bool VideoDecoder::decode (const void* data, size_t size, Yuv& out)
{
    if (decoder == nullptr || size == 0)
        return false;
    unsigned char* planes[3] {};
    SBufferInfo info {};
    if (decoder->DecodeFrameNoDelay (static_cast<const unsigned char*> (data), (int) size, planes, &info) != dsErrorFree || info.iBufferStatus != 1 || planes[0] == nullptr)
        return false;
    const auto& b = info.UsrData.sSystemBuffer;
    if (b.iWidth < 2 || b.iHeight < 2 || b.iWidth > 4096 || b.iHeight > 4096)
        return false;
    out.resize (b.iWidth & ~1, b.iHeight & ~1);
    for (int r = 0; r < out.height; ++r)
        std::copy_n (planes[0] + r * b.iStride[0], out.width, out.y.data() + (size_t) r * (size_t) out.width);
    for (int r = 0; r < out.height / 2; ++r)
    {
        std::copy_n (planes[1] + r * b.iStride[1], out.width / 2, out.u.data() + (size_t) r * (size_t) (out.width / 2));
        std::copy_n (planes[2] + r * b.iStride[1], out.width / 2, out.v.data() + (size_t) r * (size_t) (out.width / 2));
    }
    return true;
}
} // namespace nd
