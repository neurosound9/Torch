#include "Finish.h"
#include <lame.h>

namespace nd::finish
{
namespace
{
constexpr int blockSize = 1 << 15;

double toDb (double gain)       { return gain > 1.0e-7 ? 20.0 * std::log10 (gain) : silence; }

/** Two filters after each other, as BS.1770 describes them: a shelf for the head, and a cut below. */
class Weighting
{
public:
    explicit Weighting (double rate)
    {
        {
            const double g = 3.999843853973347, q = 0.7071752369554196, k = std::tan (juce::MathConstants<double>::pi * 1681.974450955533 / rate);
            const double vh = std::pow (10.0, g / 20.0), vb = std::pow (vh, 0.4996667741545416), a0 = 1.0 + k / q + k * k;
            shelf = { (vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
        }
        {
            const double q = 0.5003270373238773, k = std::tan (juce::MathConstants<double>::pi * 38.13547087602444 / rate), a0 = 1.0 + k / q + k * k;
            cut = { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
        }
    }
    double operator() (double x)        { return cut (shelf (x)); }

private:
    struct Stage
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double operator() (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    Stage shelf, cut;
};

/** What a converter makes of the samples: three more values between every two. */
class Between
{
public:
    Between()
    {
        // a windowed sinc for each of the three places
        for (int p = 0; p < 3; ++p)
        {
            double sum = 0;
            for (int i = 0; i < length; ++i)
            {
                const double x = i - (length / 2 - 1) - (p + 1) / 4.0;
                const double window = 0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * x / (length / 2.0));
                const double sinc = std::abs (x) < 1.0e-9 ? 1.0 : std::sin (juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
                sum += taps[(size_t) p][(size_t) i] = (float) (sinc * window);
            }
            for (auto& t : taps[(size_t) p])
                t = (float) (t / sum);
        }
    }

    /** The largest of them. */
    float push (const float* in, int count)
    {
        held.resize ((size_t) (length - 1 + count));
        std::copy (in, in + count, held.begin() + length - 1);
        float most = 0;
        for (int n = 0; n < count; ++n)
            for (auto& t : taps)
            {
                float sum = 0;
                for (int i = 0; i < length; ++i)
                    sum += t[(size_t) i] * held[(size_t) (n + i)];
                most = juce::jmax (most, std::abs (sum));
            }
        std::copy (held.end() - (length - 1), held.end(), held.begin());
        held.resize ((size_t) (length - 1));
        return most;
    }

private:
    static constexpr int length = 24;
    std::array<std::array<float, length>, 3> taps {};
    std::vector<float> held = std::vector<float> ((size_t) length - 1, 0.0f);
};

/** Reads on, always from the same kind of buffer: one channel, or two. */
bool readBlock (juce::AudioFormatReader& in, juce::AudioBuffer<float>& b, juce::int64 at, int count, bool mono)
{
    b.clear();
    if (! in.read (&b, 0, count, at, true, true))
        return false;
    if (mono)
    {
        b.addFrom (0, 0, b, 1, 0, count);
        b.applyGain (0, 0, count, 0.5f);
    }
    return true;
}

/** Writes an MP3 of constant bit rate. */
class Mp3
{
public:
    Mp3 (juce::OutputStream& o, double rate, int channels, int kbps) : out (o), lame (lame_init())
    {
        lame_set_in_samplerate (lame, juce::roundToInt (rate));
        lame_set_out_samplerate (lame, juce::roundToInt (rate));
        lame_set_num_channels (lame, channels);
        lame_set_mode (lame, channels == 1 ? MONO : JOINT_STEREO);
        lame_set_brate (lame, kbps);
        lame_set_quality (lame, 2);
        lame_set_bWriteVbrTag (lame, 1);        // holds the exact length, so that nothing is added at the ends
        ready = lame_init_params (lame) >= 0;
    }
    ~Mp3()                      { lame_close (lame); }
    bool isReady() const        { return ready; }

    bool write (const juce::AudioBuffer<float>& b, int count)
    {
        packed.resize ((size_t) (count * 5 / 4 + 7200));
        const int size = lame_encode_buffer_ieee_float (lame, b.getReadPointer (0), b.getReadPointer (b.getNumChannels() > 1 ? 1 : 0), count, packed.data(), (int) packed.size());
        return size >= 0 && (size == 0 || out.write (packed.data(), (size_t) size));
    }
    bool close()
    {
        packed.resize (7200);
        const int size = lame_encode_flush (lame, packed.data(), (int) packed.size());
        if (size < 0 || (size > 0 && ! out.write (packed.data(), (size_t) size)))
            return false;
        packed.resize (4096);
        const auto tag = lame_get_lametag_frame (lame, packed.data(), packed.size());
        return tag == 0 || tag > packed.size() || (out.setPosition (0) && out.write (packed.data(), tag));
    }

private:
    juce::OutputStream& out;
    lame_global_flags* lame;
    bool ready = false;
    std::vector<unsigned char> packed;
};
}

//==============================================================================
Measured measure (juce::AudioFormatReader& in, bool mono, juce::int64 samples)
{
    const auto length = samples < 0 ? in.lengthInSamples : juce::jmin (samples, in.lengthInSamples);
    const int channels = mono ? 1 : 2;
    const int step = juce::jmax (1, juce::roundToInt (in.sampleRate / 10));

    juce::AudioBuffer<float> b (2, blockSize);
    std::vector<Weighting> weighting ((size_t) channels, Weighting (in.sampleRate));
    std::vector<Between> between ((size_t) channels);
    std::vector<double> tenths;             // the energy of each tenth of a second
    double energy = 0, peak = 0, truePeak = 0;
    int filled = 0;
    // a mono file is played on both sides
    const double share = mono || in.numChannels == 1 ? 2.0 / channels : 1.0;

    for (juce::int64 at = 0; at < length; at += blockSize)
    {
        const int count = (int) juce::jmin ((juce::int64) blockSize, length - at);
        if (! readBlock (in, b, at, count, mono))
            break;
        for (int c = 0; c < channels; ++c)
        {
            peak = juce::jmax (peak, (double) b.getMagnitude (c, 0, count));
            truePeak = juce::jmax (truePeak, (double) between[(size_t) c].push (b.getReadPointer (c), count));
        }
        for (int n = 0; n < count; ++n)
        {
            for (int c = 0; c < channels; ++c)
            {
                const double x = weighting[(size_t) c] (b.getSample (c, n));
                energy += x * x;
            }
            if (++filled == step)
            {
                tenths.push_back (energy * share / step);
                energy = 0;
                filled = 0;
            }
        }
    }

    Measured m;
    m.seconds = (double) length / in.sampleRate;
    m.peak = toDb (peak);
    m.truePeak = toDb (juce::jmax (peak, truePeak));

    // blocks of 0.4 s, each a tenth after the last. What is very quiet does not count
    if (tenths.empty())
        return m;
    while (tenths.size() < 4)
        tenths.push_back (tenths.back());
    std::vector<double> blocks;
    for (size_t i = 0; i + 4 <= tenths.size(); ++i)
        blocks.push_back ((tenths[i] + tenths[i + 1] + tenths[i + 2] + tenths[i + 3]) / 4);
    const auto lufs = [] (double e) { return e > 0 ? -0.691 + 10.0 * std::log10 (e) : silence; };
    const auto above = [&] (double gate)
    {
        double sum = 0;
        int number = 0;
        for (auto e : blocks)
            if (lufs (e) > gate)
            {
                sum += e;
                ++number;
            }
        return number > 0 ? sum / number : 0.0;
    };
    const auto loud = above (-70.0);
    if (loud > 0)
        m.loudness = lufs (above (lufs (loud) - 10.0));
    return m;
}

Result write (const File& raw, const File& target, const Settings& s, juce::int64 samples, const std::function<bool (double)>& goOn)
{
    Result result;
    const auto failed = [&] (const String& why) { target.deleteFile(); result.error = why; return result; };
    const auto on = [&] (double p) { return goOn == nullptr || goOn (p); };

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> in (wav.createReaderFor (raw.createInputStream().release(), true));
    if (in == nullptr || in->sampleRate <= 0)
        return failed ("the rendered sound cannot be read");
    const auto length = samples < 0 ? in->lengthInSamples : juce::jmin (samples, in->lengthInSamples);
    const int channels = s.mono ? 1 : 2;

    auto m = measure (*in, s.mono, length);
    if (! on (0.5))
        return failed ("stopped");
    if (m.peak > silence && s.level != Level::asIs)
    {
        result.gain = s.level == Level::peak ? s.target - m.truePeak : m.loudness > silence ? s.target - m.loudness : 0.0;
        if (s.level == Level::loudness && m.truePeak + result.gain > ceiling)
        {
            result.gain = ceiling - m.truePeak;
            result.heldBack = true;
        }
        m.peak += result.gain;
        m.truePeak += result.gain;
        if (m.loudness > silence)
            m.loudness += result.gain;
    }
    result.measured = m;
    const bool isFloat = s.format == Format::wav && s.bits == 32;
    result.clipped = m.peak > 0.0001 && ! isFloat;
    const auto gain = (float) juce::Decibels::decibelsToGain (result.gain, -300.0);

    target.deleteFile();
    auto out = target.createOutputStream();
    if (out == nullptr || out->failedToOpen())
        return failed ("the file cannot be written: " + target.getFullPathName());

    std::unique_ptr<Mp3> mp3;
    std::unique_ptr<juce::AudioFormatWriter> writer;
    auto* stream = out.get();
    if (s.format == Format::mp3)
    {
        mp3 = std::make_unique<Mp3> (*stream, in->sampleRate, channels, s.kbps);
        if (! mp3->isReady())
        {
            mp3.reset();
            out.reset();
            return failed ("an MP3 cannot have this sample rate");
        }
    }
    else
    {
        juce::FlacAudioFormat flac;
        juce::AudioFormat& f = s.format == Format::flac ? static_cast<juce::AudioFormat&> (flac) : wav;
        writer.reset (f.createWriterFor (stream, in->sampleRate, (unsigned int) channels, s.bits, {}, s.format == Format::flac ? 5 : 0));
        if (writer == nullptr)
        {
            out.reset();
            return failed ("this format cannot be written");
        }
        out.release();                          // belongs to the writer now
    }

    juce::AudioBuffer<float> b (2, blockSize);
    std::vector<int> whole[2] { std::vector<int> (blockSize), std::vector<int> (blockSize) };
    juce::Random random (4711);                 // the same song gives the same file
    const int bits = s.bits == 16 ? 16 : 24;
    const double steps = (double) (1 << (bits - 1));
    const bool dither = s.dither && bits == 16;
    bool worked = true;

    for (juce::int64 at = 0; at < length && worked; at += blockSize)
    {
        const int count = (int) juce::jmin ((juce::int64) blockSize, length - at);
        if (! readBlock (*in, b, at, count, s.mono))
        {
            worked = false;
            break;
        }
        b.applyGain (0, count, gain);
        if (mp3 != nullptr)
        {
            juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), channels, count);
            for (int c = 0; c < channels; ++c)
                juce::FloatVectorOperations::clip (part.getWritePointer (c), part.getReadPointer (c), -1.0f, 1.0f, count);
            worked = mp3->write (part, count);
        }
        else if (isFloat)
        {
            juce::AudioBuffer<float> part (b.getArrayOfWritePointers(), channels, count);
            worked = writer->writeFromAudioSampleBuffer (part, 0, count);
        }
        else
        {
            for (int n = 0; n < count; ++n)
                for (int c = 0; c < channels; ++c)
                {
                    double x = b.getSample (c, n) * steps;
                    if (dither)
                        x += random.nextDouble() - random.nextDouble();
                    whole[c][(size_t) n] = (int) juce::jlimit (-steps, steps - 1, std::floor (x + 0.5)) * (1 << (32 - bits));
                }
            const int* data[] { whole[0].data(), channels > 1 ? whole[1].data() : nullptr, nullptr };
            worked = writer->write (data, count);
        }
        if (worked && ! on (0.5 + 0.5 * (double) (at + count) / (double) length))
        {
            writer.reset();
            mp3.reset();
            out.reset();
            return failed ("stopped");
        }
    }
    if (worked && mp3 != nullptr)
        worked = mp3->close();
    if (worked && out != nullptr)
    {
        out->flush();
        worked = out->getStatus().wasOk();
    }
    if (worked && writer != nullptr)
        writer->flush();
    writer.reset();
    mp3.reset();
    out.reset();
    return worked ? result : failed ("the file cannot be written. Is the disk full?");
}
} // namespace nd::finish
