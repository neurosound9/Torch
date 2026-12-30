#include "Aiff.h"

namespace nd::aiff
{
namespace
{
struct Shape
{
    juce::String kind;                  ///< four letters, "NONE" for plain AIFF
    int channels = 0, bits = 0;
    double rate = 0;
    juce::int64 from = 0, frames = 0;
    int bytes() const
    {
        if (kind == "fl64")                         return 8;
        if (kind == "fl32" || kind == "in32" || kind == "23ni")  return 4;
        if (kind == "in24" || kind == "42ni")       return 3;
        if (kind == "in16")                         return 2;
        if (kind == "ulaw" || kind == "alaw" || kind == "raw ")  return 1;
        return kind == "none" || kind == "twos" || kind == "sowt" ? (bits + 7) / 8 : 0;
    }
};

juce::String letters (juce::InputStream& in)
{
    char c[4] {};
    return in.read (c, 4) == 4 ? juce::String (juce::CharPointer_ASCII (c), 4) : juce::String();
}

/** A number as in the old Macs' 80 bits. */
double extended (juce::InputStream& in)
{
    const int e = (juce::uint16) in.readShortBigEndian();
    const auto m = (juce::uint64) in.readInt64BigEndian();
    return std::ldexp ((double) m, (e & 0x7fff) - 16383 - 63) * ((e & 0x8000) != 0 ? -1 : 1);
}

bool look (juce::InputStream& in, Shape& s)
{
    if (letters (in) != "FORM")
        return false;
    in.readInt();
    const auto form = letters (in);
    if (form != "AIFF" && form != "AIFC")
        return false;
    s.kind = "none";
    juce::int64 stated = 0, held = 0;
    while (! in.isExhausted())
    {
        const auto name = letters (in);
        const auto size = (juce::int64) (juce::uint32) in.readIntBigEndian();
        const auto start = in.getPosition();
        if (name.isEmpty())
            break;
        if (name == "COMM")
        {
            s.channels = in.readShortBigEndian();
            stated = (juce::uint32) in.readIntBigEndian();
            s.bits = in.readShortBigEndian();
            s.rate = extended (in);
            if (form == "AIFC" && size >= 22)
                s.kind = letters (in);
        }
        else if (name == "SSND")
        {
            const auto offset = (juce::int64) (juce::uint32) in.readIntBigEndian();
            s.from = start + 8 + offset;
            held = juce::jmin (start + size, in.getTotalLength()) - s.from;
        }
        if (! in.setPosition (start + size + (size & 1)))
            break;
    }
    // some write them in capitals, and "able" stays what it is
    if (s.kind != "able")
        s.kind = s.kind.toLowerCase();
    if (const auto each = s.bytes() * s.channels; each > 0)
        s.frames = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, stated), held / each);
    return true;
}

float fromMuLaw (juce::uint8 v)
{
    v = (juce::uint8) ~v;
    const int x = (((v & 15) << 3) + 132) << ((v >> 4) & 7);
    return (float) ((v & 0x80) != 0 ? 132 - x : x - 132) / 32768.0f;
}

float fromALaw (juce::uint8 v)
{
    v ^= 0x55;
    const int e = (v >> 4) & 7;
    int x = ((v & 15) << 4) + 8;
    if (e > 0)
        x = (x + 256) << (e - 1);
    return (float) ((v & 0x80) != 0 ? x : -x) / 32768.0f;
}

class Reader : public juce::AudioFormatReader
{
public:
    Reader (juce::InputStream* in, const Shape& s) : juce::AudioFormatReader (in, "AIFF"), shape (s)
    {
        sampleRate = s.rate;
        lengthInSamples = s.frames;
        numChannels = (unsigned int) s.channels;
        // as floats everything fits, except the full 32 bits; nobody hears those
        bitsPerSample = 32;
        usesFloatingPointData = true;
    }

    bool readSamples (int* const* out, int numOut, int startInOut, juce::int64 start, int n) override
    {
        clearSamplesBeyondAvailableLength (out, numOut, startInOut, start, n, lengthInSamples);
        if (n <= 0)
            return true;
        const int each = shape.bytes(), frame = each * shape.channels;
        block.resize ((size_t) (frame * n));
        input->setPosition (shape.from + start * frame);
        const int got = juce::jmax (0, input->read (block.data(), (int) block.size()));
        std::fill (block.begin() + got, block.end(), (juce::uint8) 0);
        const bool little = shape.kind == "sowt" || shape.kind == "42ni" || shape.kind == "23ni";
        for (int c = 0; c < numOut; ++c)
            if (auto* to = out[c] != nullptr ? reinterpret_cast<float*> (out[c]) + startInOut : nullptr)
                for (int i = 0; i < n; ++i)
                    to[i] = c < shape.channels ? sample (block.data() + i * frame + c * each, each, little) : 0.0f;
        return true;
    }

private:
    const Shape shape;
    std::vector<juce::uint8> block;

    float sample (const juce::uint8* p, int each, bool little) const
    {
        using B = juce::ByteOrder;
        if (shape.kind == "ulaw")   return fromMuLaw (*p);
        if (shape.kind == "alaw")   return fromALaw (*p);
        if (shape.kind == "raw ")   return (float) (*p - 128) / 128.0f;
        if (shape.kind == "fl32")   { const auto v = B::bigEndianInt (p); float f; std::memcpy (&f, &v, 4); return f; }
        if (shape.kind == "fl64")   { const auto v = B::bigEndianInt64 (p); double d; std::memcpy (&d, &v, 8); return (float) d; }
        switch (each)
        {
            case 1:     return (float) (juce::int8) *p / 128.0f;
            case 2:     return (float) (juce::int16) (little ? B::littleEndianShort (p) : B::bigEndianShort (p)) / 32768.0f;
            case 3:     return (float) (little ? B::littleEndian24Bit (p) : B::bigEndian24Bit (p)) / 8388608.0f;
            case 4:     return (float) ((double) (juce::int32) (little ? B::littleEndianInt (p) : B::bigEndianInt (p)) / 2147483648.0);
            default:    return 0;
        }
    }
};

std::unique_ptr<juce::AudioFormatReader> openUsual (const juce::File& f)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
    return r != nullptr && r->sampleRate > 0 && r->lengthInSamples > 0 && r->numChannels > 0 ? std::move (r) : nullptr;
}
} // namespace

bool is (const juce::File& f)       { return f.hasFileExtension ("aif;aiff;aifc"); }

bool isProtected (const juce::File& f)
{
    Shape s;
    juce::FileInputStream in (f);
    return is (f) && in.openedOk() && look (in, s) && s.kind == "able";
}

std::unique_ptr<juce::AudioFormatReader> open (const juce::File& f)
{
    if (auto r = openUsual (f))
        return r;
    auto in = std::make_unique<juce::FileInputStream> (f);
    if (in->failedToOpen())
        return {};
    Shape s;
    if (look (*in, s))
        return s.frames > 0 && s.rate > 0 && s.channels > 0 && s.channels <= 64 ? std::make_unique<Reader> (in.release(), s) : nullptr;
    // another kind of sound under a wrong name
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    in->setPosition (0);
    std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (std::unique_ptr<juce::InputStream> (std::move (in))));
    return r != nullptr && r->sampleRate > 0 && r->lengthInSamples > 0 ? std::move (r) : nullptr;
}

juce::File usual (const juce::File& f, const juce::File& folder)
{
    if (openUsual (f) != nullptr)
        return f;
    auto in = open (f);
    if (in == nullptr || ! folder.createDirectory())
        return {};
    const auto to = folder.getNonexistentChildFile (f.getFileNameWithoutExtension(), ".wav", false);
    auto stream = to.createOutputStream();
    if (stream == nullptr)
        return {};
    juce::WavAudioFormat wav;
    const int bits = in->usesFloatingPointData ? 32 : juce::jlimit (16, 32, (int) in->bitsPerSample);
    std::unique_ptr<juce::AudioFormatWriter> out (wav.createWriterFor (stream.get(), in->sampleRate, in->numChannels, bits, {}, 0));
    if (out == nullptr)
        return {};
    stream.release();
    const bool all = out->writeFromAudioReader (*in, 0, in->lengthInSamples);
    out.reset();
    if (all)
        return to;
    to.deleteFile();
    return {};
}
} // namespace nd::aiff
