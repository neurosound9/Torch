#include "WaveMaps.h"

using namespace juce;

namespace
{
constexpr int mark = 0x31504b54;        // of the files, with their version
}

void Wave::allocate (int numChannels, double sampleRate, int64 samples)
{
    channels = numChannels;
    rate = sampleRate;
    length = samples;
    levels.reserve (32);            // they are looked at while coarser ones are added, so they must not move
    levels.resize (1);
    levels[0].assign ((size_t) ((samples + block - 1) / block * numChannels), {});
}

void Wave::makeCoarser()
{
    while (levels.back().size() > (size_t) (channels * 64))
    {
        const auto& fine = levels.back();
        const auto many = fine.size() / (size_t) channels;
        std::vector<Part> coarse ((many + step - 1) / step * (size_t) channels);
        for (size_t c = 0; c < (size_t) channels; ++c)
            for (size_t i = 0; i < many; i += step)
            {
                int low = 32767, high = -32768;
                double sum = 0;
                const auto end = jmin (many, i + step);
                for (auto k = i; k < end; ++k)
                {
                    const auto& p = fine[k * (size_t) channels + c];
                    low = jmin (low, (int) p.low);
                    high = jmax (high, (int) p.high);
                    sum += square ((double) p.rms);
                }
                coarse[i / step * (size_t) channels + c] = { (int16) low, (int16) high, (uint16) roundToInt (std::sqrt (sum / (double) (end - i))) };
            }
        levels.push_back (std::move (coarse));
    }
}

Wave::Span Wave::look (int channel, double from, double to) const
{
    if (! isOpen() || channel >= channels || to < 0 || from >= (double) length)
        return {};
    size_t level = 0;
    double size = block;
    const bool all = isReady();
    while (all && level + 1 < levels.size() && size * step * 2 <= to - from)
    {
        ++level;
        size *= step;
    }
    const auto& parts = levels.data()[level];
    const auto many = all ? (int64) parts.size() / channels : done.load (std::memory_order_acquire);
    const auto first = jmax ((int64) 0, (int64) (from / size)), last = jmin (many - 1, jmax (first, (int64) std::ceil (to / size) - 1));
    if (last < first)
        return {};
    int low = 32767, high = -32768;
    double sum = 0;
    for (auto i = first; i <= last; ++i)
    {
        const auto& p = parts[(size_t) (i * channels + channel)];
        low = jmin (low, (int) p.low);
        high = jmax (high, (int) p.high);
        sum += square ((double) p.rms);
    }
    return { (float) low / 32767.0f, (float) high / 32767.0f, (float) (std::sqrt (sum / (double) (last - first + 1)) / 32767.0) };
}

//==============================================================================
void WaveMaps::clear()
{
    stop = true;
    pool.removeAllJobs (true, 20000);
    stop = false;
    waves.clear();
}

void WaveMaps::setFolder (const File& f)
{
    clear();
    folder = f;
}

bool WaveMaps::isBusy() const       { return pool.getNumJobs() > 0; }

void WaveMaps::forget (const std::function<bool (const String&)>& which)
{
    for (auto i = waves.begin(); i != waves.end();)
        i = which (i->first) ? waves.erase (i) : std::next (i);         // who still reads it holds it as well
}

const Wave* WaveMaps::get (const String& name, const File& source)
{
    if (auto i = waves.find (name); i != waves.end())
        return i->second.get();
    if (name.isEmpty() || ! source.existsAsFile())
        return nullptr;
    auto wave = std::make_shared<Wave>();
    waves[name] = wave;
    const auto kept = folder == File() ? File() : folder.getChildFile (String::toHexString (name.hashCode64()) + ".peaks");
    pool.addJob ([this, wave, source, kept] { read (*wave, source, kept); });
    return wave.get();
}

void WaveMaps::read (Wave& w, const File& source, const File& kept)
{
    if (load (w, kept))
    {
        w.open = w.ready = true;
        return sendChangeMessage();
    }
    const std::unique_ptr<AudioFormatReader> in (formats.createReaderFor (source));
    if (in == nullptr || in->numChannels == 0 || in->sampleRate <= 0 || in->lengthInSamples <= 0)
        return;
    const auto channels = (int) jmin (in->numChannels, 32u);
    w.allocate (channels, in->sampleRate, in->lengthInSamples);
    w.open.store (true, std::memory_order_release);

    constexpr int blocks = 512, many = blocks * Wave::block;
    AudioBuffer<float> data (channels, many);
    auto shown = Time::getMillisecondCounter();
    const auto to16 = [] (float v) { return (int16) roundToInt (jlimit (-1.0f, 1.0f, v) * 32767.0f); };
    for (int64 at = 0; at < in->lengthInSamples; at += many)
    {
        if (stop)
            return;
        const auto n = (int) jmin ((int64) many, in->lengthInSamples - at);
        data.clear();
        in->read (&data, 0, n, at, true, true);
        for (int i = 0; i < n; i += Wave::block)
        {
            const auto length = jmin (Wave::block, n - i);
            for (int c = 0; c < channels; ++c)
            {
                const auto range = data.findMinMax (c, i, length);
                w.levels[0][(size_t) (((at + i) / Wave::block) * channels + c)] = { to16 (range.getStart()), to16 (range.getEnd()), (uint16) to16 (data.getRMSLevel (c, i, length)) };
            }
        }
        w.done.store ((at + n + Wave::block - 1) / Wave::block, std::memory_order_release);
        if (const auto now = Time::getMillisecondCounter(); now - shown > 250)
        {
            shown = now;
            sendChangeMessage();
        }
    }
    w.makeCoarser();
    w.ready.store (true, std::memory_order_release);
    if (kept != File())
        save (w, kept);
    sendChangeMessage();
}

bool WaveMaps::load (Wave& w, const File& f)
{
    FileInputStream in (f);
    if (! in.openedOk() || in.readInt() != mark)
        return false;
    const auto channels = in.readInt();
    const auto rate = in.readDouble();
    const auto length = in.readInt64();
    if (channels < 1 || channels > 32 || ! (rate > 0) || length < 1 || length > (int64) 1 << 40)
        return false;
    GZIPDecompressorInputStream unpacked (in);
    MemoryBlock data;
    unpacked.readIntoMemoryBlock (data);
    if ((int64) data.getSize() != (length + Wave::block - 1) / Wave::block * channels * (int64) sizeof (Wave::Part))
        return false;
    w.allocate (channels, rate, length);
    std::memcpy (w.levels[0].data(), data.getData(), data.getSize());
    w.makeCoarser();
    return true;
}

void WaveMaps::save (const Wave& w, const File& to)
{
    to.getParentDirectory().createDirectory();
    TemporaryFile fresh (to);
    {
        FileOutputStream out (fresh.getFile());
        if (! out.openedOk())
            return;
        out.writeInt (mark);
        out.writeInt (w.channels);
        out.writeDouble (w.rate);
        out.writeInt64 (w.length);
        GZIPCompressorOutputStream packed (out, 1);
        packed.write (w.levels[0].data(), w.levels[0].size() * sizeof (Wave::Part));
    }
    fresh.overwriteTargetFileWithTemporary();
}
