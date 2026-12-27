#include "Warper.h"
#include <juce_dsp/juce_dsp.h>
#include <rubberband/RubberBandStretcher.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace nd::warp
{
namespace
{
using juce::int64;
constexpr int piece = 8192;

std::unique_ptr<juce::AudioFormatReader> open (const File& f)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (f));
}

/** Reads any place, also before the start and after the end, where there is silence. */
void read (juce::AudioFormatReader& in, juce::AudioBuffer<float>& to, int64 at, int n)
{
    to.clear();
    const auto from = juce::jmax ((int64) 0, at), end = juce::jmin (in.lengthInSamples, at + n);
    if (end > from)
        in.read (&to, (int) (from - at), (int) (end - from), from, true, true);
}

using Write = std::function<bool (const float* const*, int)>;

bool stretch (juce::AudioFormatReader& in, const Recipe& r, int64 first, int64 frames, int64 outFrames, const Write& write, const std::atomic<bool>* stop)
{
    using R = RubberBand::RubberBandStretcher;
    const auto channels = (int) in.numChannels;
    const auto rate = in.sampleRate;
    R rubber ((size_t) rate, (size_t) channels,
              R::OptionProcessOffline | R::OptionThreadingNever | R::OptionChannelsTogether | (r.mode == complex ? R::OptionEngineFiner : R::OptionEngineFaster),
              (double) outFrames / (double) frames, std::pow (2.0, r.pitch / 12));
    rubber.setDebugLevel (0);
    rubber.setExpectedInputDuration ((size_t) frames);
    rubber.setMaxProcessSize (piece);

    std::map<size_t, size_t> keys;
    size_t lastOut = 0;
    const auto lead = (long long) (0.005 * rate);       // tied just before the hit, its beginning comes out at the right moment
    for (auto& p : r.pins)
    {
        const auto x = std::llround (p.source * rate) - first - lead;
        const auto y = std::llround ((p.time - r.from) * r.scale * rate) - lead;
        if (x > 0 && x < frames && y > (long long) lastOut && y < outFrames && (keys.empty() || (size_t) x > keys.rbegin()->first))
            keys[(size_t) x] = lastOut = (size_t) y;
    }
    if (! keys.empty())
        rubber.setKeyFrameMap (keys);

    juce::AudioBuffer<float> buffer (channels, piece), out (channels, piece);
    const auto stopped = [stop] { return stop != nullptr && stop->load(); };
    for (int64 at = 0; at < frames; at += piece)
    {
        if (stopped())
            return false;
        const auto n = (int) juce::jmin ((int64) piece, frames - at);
        read (in, buffer, first + at, n);
        rubber.study (buffer.getArrayOfReadPointers(), (size_t) n, at + n >= frames);
    }
    int64 written = 0;
    const auto drain = [&]
    {
        for (int ready; (ready = rubber.available()) > 0;)
        {
            const auto n = (int) rubber.retrieve (out.getArrayOfWritePointers(), (size_t) juce::jmin (ready, piece));
            const auto use = (int) juce::jmin ((int64) n, outFrames - written);
            if (use > 0 && ! write (out.getArrayOfReadPointers(), use))
                return false;
            written += use;
            if (n == 0)
                break;
        }
        return true;
    };
    for (int64 at = 0; at < frames; at += piece)
    {
        if (stopped())
            return false;
        const auto n = (int) juce::jmin ((int64) piece, frames - at);
        read (in, buffer, first + at, n);
        rubber.process (buffer.getArrayOfReadPointers(), (size_t) n, at + n >= frames);
        if (! drain())
            return false;
    }
    out.clear();
    while (written < outFrames)         // it may come out a few samples short
    {
        const auto n = (int) juce::jmin ((int64) piece, outFrames - written);
        if (! write (out.getArrayOfReadPointers(), n))
            return false;
        written += n;
    }
    return true;
}

/** Like a tape that runs faster or slower: the pitch goes along. */
bool resample (juce::AudioFormatReader& in, const Recipe& r, int64 outFrames, const Write& write, const std::atomic<bool>* stop)
{
    constexpr int half = 24, steps = 512;
    const auto channels = (int) in.numChannels;
    const auto rate = in.sampleRate;
    juce::AudioBuffer<float> out (channels, piece), source;
    std::vector<float> table;
    double tableSpeed = 0;
    int reach = half;

    for (int64 at = 0; at < outFrames; at += piece)
    {
        if (stop != nullptr && stop->load())
            return false;
        const auto n = (int) juce::jmin ((int64) piece, outFrames - at);
        const auto place = [&] (int64 i) { return sourceAt (r.pins, r.from + (double) i / rate / r.scale) * rate; };
        const auto begin = place (at), end = place (at + n);
        // everything above what the new speed can carry has to go before it folds back
        const auto speed = juce::jlimit (1.0, 40.0, std::ceil ((end - begin) / n * 20 - 0.01) / 20);
        if (speed != tableSpeed)
        {
            tableSpeed = speed;
            reach = (int) std::ceil (half * speed);
            table.resize ((size_t) ((reach + 1) * steps + 2));
            for (size_t i = 0; i < table.size(); ++i)
            {
                const auto x = (double) i / steps, w = x / reach;
                const auto s = x * juce::MathConstants<double>::pi / speed;
                table[i] = w >= 1 ? 0.0f : (float) ((x == 0 ? 1.0 : std::sin (s) / s) / speed * (0.42 + 0.5 * std::cos (juce::MathConstants<double>::pi * w) + 0.08 * std::cos (juce::MathConstants<double>::twoPi * w)));
            }
        }
        const auto low = (int64) std::floor (begin) - reach - 1;
        const auto count = (int) ((int64) std::ceil (end) + reach + 2 - low);
        source.setSize (channels, count, false, false, true);
        read (in, source, low, count);
        for (int i = 0; i < n; ++i)
        {
            const auto x = place (at + i) - (double) low;
            const auto centre = (int) std::floor (x);
            for (int c = 0; c < channels; ++c)
            {
                auto* s = source.getReadPointer (c);
                float sum = 0;
                for (int k = juce::jmax (0, centre - reach + 1); k <= juce::jmin (count - 1, centre + reach); ++k)
                    sum += s[k] * table[(size_t) (std::abs (x - k) * steps + 0.5)];
                out.setSample (c, i, sum);
            }
        }
        if (! write (out.getArrayOfReadPointers(), n))
            return false;
    }
    return true;
}
}

bool make (const Recipe& r, const File& source, const File& target, const std::atomic<bool>* stop)
{
    auto in = open (source);
    if (in == nullptr || in->lengthInSamples <= 0 || in->sampleRate <= 0 || r.to <= r.from)
        return false;

    const auto rate = in->sampleRate;
    const auto first = (int64) std::llround (sourceAt (r.pins, r.from) * rate);
    const auto frames = juce::jmax ((int64) 1, (int64) std::llround (sourceAt (r.pins, r.to) * rate) - first);
    const auto outFrames = juce::jmax ((int64) 1, (int64) std::llround ((r.to - r.from) * r.scale * rate));

    target.getParentDirectory().createDirectory();
    const auto temp = target.getSiblingFile ("part " + juce::Uuid().toString() + ".wav");
    auto stream = std::make_unique<juce::FileOutputStream> (temp);
    if (! stream->openedOk())
        return false;
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> out (wav.createWriterFor (stream.get(), rate, in->numChannels, 32, {}, 0));
    if (out == nullptr)
    {
        stream.reset();
        temp.deleteFile();
        return false;
    }
    stream.release();

    const Write write = [&] (const float* const* data, int n) { return out->writeFromFloatArrays (data, (int) in->numChannels, n); };
    bool worked = r.mode == repitch ? resample (*in, r, outFrames, write, stop) : stretch (*in, r, first, frames, outFrames, write, stop);
    out.reset();
    worked = worked && (target.existsAsFile() || temp.moveFileTo (target));
    temp.deleteFile();
    return worked;
}

bool makeDrawn (const std::vector<draw::Stroke>& strokes, const File& source, const File& target)
{
    auto in = open (source);
    if (in == nullptr || in->lengthInSamples <= 0)
        return false;
    target.getParentDirectory().createDirectory();
    const auto temp = target.getSiblingFile ("part " + juce::Uuid().toString() + ".wav");
    auto stream = std::make_unique<juce::FileOutputStream> (temp);
    juce::WavAudioFormat wav;
    const bool real = in->usesFloatingPointData;
    std::unique_ptr<juce::AudioFormatWriter> out;
    if (stream->openedOk())
        out.reset (wav.createWriterFor (stream.get(), in->sampleRate, in->numChannels, real ? 32 : (int) in->bitsPerSample, {}, 0));
    bool worked = out != nullptr;
    if (worked)
        stream.release();

    // whole numbers as they are in the file, or floats in the same place
    constexpr int size = 1 << 16;
    const auto channels = (int) in->numChannels;
    juce::HeapBlock<int> data ((size_t) (size * channels));
    std::vector<int*> to;
    for (int c = 0; c < channels; ++c)
        to.push_back (data + c * size);
    to.push_back (nullptr);
    for (int64 at = 0; worked && at < in->lengthInSamples; at += size)
    {
        const auto n = (int) juce::jmin ((int64) size, in->lengthInSamples - at);
        worked = in->read (to.data(), channels, at, n, false);
        for (auto& s : strokes)
            for (auto i = juce::jmax (at, s.at), end = juce::jmin (at + n, s.at + (int64) s.values.size()); s.channel < channels && i < end; ++i)
            {
                const auto v = s.values[(size_t) (i - s.at)];
                auto* place = to[(size_t) s.channel] + (i - at);
                if (real)   std::memcpy (place, &v, sizeof (v));
                else        *place = (int) std::llround ((double) v * 8388608.0) * 256;
            }
        worked = worked && out->write (const_cast<const int**> (to.data()), n);
    }
    out.reset();
    stream.reset();
    worked = worked && (target.existsAsFile() || temp.moveFileTo (target));
    temp.deleteFile();
    return worked;
}

//==============================================================================
namespace
{
constexpr int hop = 256, order = 10;

/** How much louder each moment is than the one before, over all frequencies. One value for each "hop". */
std::vector<float> rises (const File& file, double from, double to, double& perSecond)
{
    auto in = open (file);
    std::vector<float> out;
    if (in == nullptr || in->sampleRate <= 0)
        return out;
    // about the same resolution in time for every sample rate
    const int by = juce::jmax (1, juce::roundToInt (in->sampleRate / 48000.0)) * hop;
    perSecond = in->sampleRate / by;
    const auto first = (int64) (juce::jmax (0.0, from) * in->sampleRate) - (1 << order);       // what begins at once rises too
    const auto last = juce::jmin (in->lengthInSamples, (int64) (to * in->sampleRate));

    constexpr int size = 1 << order;
    juce::dsp::FFT fft (order);
    juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
    std::vector<float> data ((size_t) size * 2), before ((size_t) size / 2);
    juce::AudioBuffer<float> block ((int) in->numChannels, 1 << 16);
    int64 blockStart = first - 1;
    bool any = false;
    for (auto at = first; at < last; at += by)
    {
        if (! std::exchange (any, true) || at + size > blockStart + block.getNumSamples())
            read (*in, block, blockStart = at, block.getNumSamples());
        std::fill (data.begin(), data.end(), 0.0f);
        for (int c = 0; c < block.getNumChannels(); ++c)
            juce::FloatVectorOperations::add (data.data(), block.getReadPointer (c, (int) (at - blockStart)), size);
        window.multiplyWithWindowingTable (data.data(), (size_t) size);
        fft.performFrequencyOnlyForwardTransform (data.data(), true);
        float sum = 0;
        for (size_t i = 1; i < before.size(); ++i)
        {
            const auto now = std::log1p (data[i] * 2);          // quiet hits count as well
            sum += juce::jmax (0.0f, now - before[i]);
            before[i] = now;
        }
        out.push_back (at == first ? 0.0f : sum / (float) before.size());
    }
    return out;
}
}

std::vector<double> findHits (const File& file)
{
    double perSecond = 0;
    const auto r = rises (file, 0, 1.0e6, perSecond);
    std::vector<double> out;
    if (r.empty())
        return out;
    const auto n = (int) r.size();
    float top = 0;
    for (auto v : r)
        top = juce::jmax (top, v);

    auto in = open (file);
    const auto around = (int) (perSecond * 0.1), apart = (int) (perSecond * 0.04);
    int lastHit = -apart;
    for (int i = 0; i < n; ++i)
    {
        // higher than everything close by, and clearly higher than usual around here
        float highest = 0, sum = 0;
        const int a = juce::jmax (0, i - around), b = juce::jmin (n - 1, i + around);
        for (int k = a; k <= b; ++k)
        {
            sum += r[(size_t) k];
            if (std::abs (k - i) <= apart)
                highest = juce::jmax (highest, r[(size_t) k]);
        }
        const auto v = r[(size_t) i];
        if (v < highest || v < 0.08f * top || v < 0.01f || v < 1.6f * sum / (float) (b - a + 1) || i - lastHit < apart)
            continue;
        lastHit = i;

        // the exact place: where the level first leaves what it was before
        const auto rate = in->sampleRate;
        const auto from = (int64) (i / perSecond * rate) - (1 << order);
        constexpr int size = (1 << order) + hop, step = 32;
        juce::AudioBuffer<float> block ((int) in->numChannels, size);
        read (*in, block, from, size);
        float loudest = 0;
        for (int k = 0; k < size; k += step)
            loudest = juce::jmax (loudest, block.getMagnitude (k, step));
        const auto start = block.getMagnitude (0, step * 4);
        int k = 0;
        while (k < size - step && block.getMagnitude (k, step) < start + (loudest - start) * 0.2f)
            k += step;
        out.push_back ((double) juce::jmax ((int64) 0, from + k) / rate);
    }
    return out;
}

double findTempo (const File& file, double from, double to)
{
    // two minutes are plenty
    double perSecond = 0;
    auto r = rises (file, from, juce::jmin (to, from + 120), perSecond);
    const auto n = (int) r.size();
    if (n < (int) (perSecond * 2))
        return 0;
    double mean = 0;
    for (auto v : r)
        mean += v / n;
    double power = 0;
    for (auto& v : r)
    {
        v -= (float) mean;
        power += v * v;
    }
    if (power < 1.0e-9)
        return 0;

    // how much it is like itself some time later
    const auto longest = juce::jmin (n / 2, (int) (perSecond * 17));
    std::vector<double> like ((size_t) longest + 2);
    for (int lag = 1; lag < (int) like.size(); ++lag)
    {
        double s = 0;
        for (int i = 0; i + lag < n; ++i)
            s += r[(size_t) i] * r[(size_t) (i + lag)];
        like[(size_t) lag] = s / power * n / (n - lag);
    }
    const auto at = [&] (double lag)
    {
        const auto i = (size_t) lag;
        if (i + 1 >= like.size())
            return -1.0;
        // hits are never on the exact sample: a little to each side counts too
        double best = 0;
        for (auto k = i > 1 ? i - 1 : i; k <= i + 2 && k < like.size(); ++k)
            best = juce::jmax (best, like[k]);
        return best;
    };

    double best = 0, bestScore = 0;
    for (double bpm = 60; bpm < 200; bpm *= 1.002)
    {
        const auto beat = perSecond * 60 / bpm;
        double score = 0, weight = 0;
        for (int k : { 1, 2, 3, 4, 8 })
            if (const auto v = at (beat * k); v >= 0)
            {
                const double w = k == 3 ? 0.5 : 1.0;
                score += v * w;
                weight += w;
            }
        const auto away = std::log2 (bpm / 115);
        score = weight > 0 ? score / weight * std::exp (-0.5 * away * away / 0.8) : 0;
        if (score > bestScore)
        {
            bestScore = score;
            best = bpm;
        }
    }
    if (bestScore < 0.05)
        return 0;

    // more exact, from as many beats as there are
    for (int beats = 2; beats * perSecond * 60 / best < (double) longest; beats *= 2)
    {
        const auto lag = beats * perSecond * 60 / best;
        const auto room = juce::jmax (2.0, perSecond * 60 / best * 0.12);
        int top = 0;
        for (int k = juce::jmax (1, (int) (lag - room)); k <= juce::jmin (longest - 1, (int) (lag + room)); ++k)
            if (top == 0 || like[(size_t) k] > like[(size_t) top])
                top = k;
        if (top <= 1 || like[(size_t) top] < 0.05)
            continue;
        const auto a = like[(size_t) top - 1], b = like[(size_t) top], c = like[(size_t) top + 1];
        const auto curve = a - 2 * b + c;
        const auto exact = top + (curve < 0 ? juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / curve) : 0.0);
        best = beats * perSecond * 60 / exact;
    }

    // a loop is cut to whole bars, and that says it better than any measurement
    const auto beats = (to - from) * best / 60;
    if (const auto whole = std::round (beats / 4) * 4; whole >= 4 && whole <= 64 && std::abs (beats - whole) < whole * 0.012)
    {
        best = whole * 60 / (to - from);
        return std::abs (best - std::round (best)) < 0.02 ? std::round (best) : best;
    }
    if (std::abs (best - std::round (best)) < 0.12)
        best = std::round (best);
    return best;
}

//==============================================================================
Warper::Warper (File f, std::function<File (const String&)> files, std::function<void()> r)
    : fileFor (std::move (files)), ready (std::move (r))
{
    setFolder (f);
}

void Warper::setFolder (const File& f)
{
    stop();
    folder = f;
    if (folder == File())
        return;
    // made sounds that nobody has used for a month can be made again
    for (auto& old : folder.findChildFiles (File::findFiles, false, "*.wav"))
        if (juce::Time::getCurrentTime() - old.getLastModificationTime() > juce::RelativeTime::days (30))
            old.deleteFile();
}

Warper::~Warper()       { stop(); }

void Warper::stop()
{
    stopTimer();
    for (auto& [name, job] : jobs)
        job->stop = true;
    pool.removeAllJobs (true, 30000);
    cancelPendingUpdate();
}

void Warper::follow (const Document& d)
{
    std::map<String, Recipe> now;
    std::map<String, Drawing> drawn;
    int notHere = 0;
    for (auto* t : d.tracks())
        if (auto* p = d.activePlaylist (t->id))
            for (auto* c : d.childrenOf (p->id))
            {
                if (c->type == "audio" && d.drawnIn (c->str ("file")) != nullptr)
                    if (const auto name = draw::soundOf (d, c->str ("file")); drawn.count (name) == 0)
                        drawn[name] = { c->str ("file"), draw::strokesOf (d, c->str ("file")) };
                if (needsRecipe (d, *c))
                {
                    auto r = recipeOf (d, *c);
                    const auto name = r.name();
                    if (const auto file = get (name); now.count (name) == 0)
                    {
                        if (! file.existsAsFile())
                            ++notHere;
                        else if (wanted.count (name) == 0)
                            file.setLastModificationTime (juce::Time::getCurrentTime());        // still in use
                    }
                    now[name] = std::move (r);
                }
            }
    wanted = std::move (now);
    drawings = std::move (drawn);
    bool atOnce = false;                    // there is nothing to wait for with a drawing: the pencil has been lifted
    for (auto& [name, x] : drawings)
        if (! get (name).existsAsFile())
        {
            ++notHere;
            atOnce = true;
        }
    missing = notHere;
    for (auto& [name, job] : jobs)
        if (! isWanted (name))
            job->stop = true;
    if (missing > 0)
        startTimer (atOnce ? 1 : 200);
}

void Warper::start (const String& name, const String& sourceName, std::function<void (const File&, const File&, const std::atomic<bool>&)> work)
{
    const auto target = get (name), source = fileFor (sourceName);
    // if the source is not here, follow() is called again when it is
    if (target.existsAsFile() || jobs.count (name) != 0 || ! source.existsAsFile())
        return;
    auto job = std::make_shared<Job>();
    jobs[name] = job;
    pool.addJob ([this, job, source, target, work = std::move (work)]
    {
        if (! job->stop)
            work (source, target, job->stop);
        job->done = true;
        triggerAsyncUpdate();
    });
}

void Warper::timerCallback()
{
    stopTimer();
    for (auto& [name, drawing] : drawings)
        start (name, drawing.file, [strokes = drawing.strokes] (auto& source, auto& target, auto&) { makeDrawn (strokes, source, target); });
    for (auto& [name, recipe] : wanted)
        start (name, recipe.file, [recipe = recipe] (auto& source, auto& target, auto& stopped) { make (recipe, source, target, &stopped); });
}

void Warper::handleAsyncUpdate()
{
    bool again = false;
    for (auto i = jobs.begin(); i != jobs.end();)
    {
        if (! i->second->done)  { ++i; continue; }
        again = again || (i->second->stop && isWanted (i->first));      // wanted, not wanted, wanted
        i = jobs.erase (i);
    }
    if (again)
        startTimer (1);
    ready();

    // each stroke makes a whole new copy, so the ones before it go. After an undo it is made again
    for (auto& old : folder.findChildFiles (File::findFiles, false, "drawn-*.wav"))
        if (! isWanted (old.getFileName()))
            old.deleteFile();
}
} // namespace nd::warp
