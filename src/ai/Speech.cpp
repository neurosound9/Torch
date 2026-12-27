#include "Speech.h"
#include <whisper.h>
#include <array>
#include <cmath>

namespace nd::ai
{
Pause::State Pause::add (float level, double seconds)
{
    if (now == State::finished || now == State::nothing)
        return now;
    total += seconds;
    loudest = juce::jmax (loudest, level);
    quietest = juce::jmin (quietest, level);
    // well above the noise of the room, and not far below the voice
    const bool voice = level > 0.004f && level > quietest * 2.5f && level > loudest * 0.12f;
    if (voice)
    {
        spoken += seconds;
        silent = 0;
        if (spoken > 0.25)
            now = State::speaking;
    }
    else
        silent += seconds;
    if (now == State::speaking && silent > 1.4)
        now = State::finished;
    if (now == State::waiting && total > 8)
        now = State::nothing;
    if (total > 45)
        now = now == State::speaking ? State::finished : State::nothing;
    return now;
}

//==============================================================================
Speech::Speech (juce::File folder, String from, String check)
    : model (folder.getChildFile (from.fromLastOccurrenceOf ("/", false, false))), address (std::move (from)), sha1 (std::move (check)) {}

Speech::~Speech()
{
    stopTimer();
    stopDownload();
    loader.removeAllJobs (true, 20000);
    worker.removeAllJobs (true, 60000);
    if (context != nullptr)
        whisper_free (context);
}

bool Speech::isPossible()
{
#if JUCE_INTEL
    return juce::SystemStats::hasAVX2() && juce::SystemStats::hasFMA3();
#else
    return true;
#endif
}

String Speech::sha1Of (const juce::File& file)
{
    juce::FileInputStream in (file);
    if (! in.openedOk())
        return {};
    std::array<juce::uint32, 5> h { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
    const auto turn = [] (juce::uint32 x, int n) { return (x << n) | (x >> (32 - n)); };
    const auto chunk = [&] (const juce::uint8* p)
    {
        std::array<juce::uint32, 80> w;
        for (size_t i = 0; i < 16; ++i)
            w[i] = juce::ByteOrder::bigEndianInt (p + i * 4);
        for (size_t i = 16; i < 80; ++i)
            w[i] = turn (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        auto [a, b, c, d, e] = h;
        for (size_t i = 0; i < 80; ++i)
        {
            const auto f = i < 20 ? ((b & c) | (~b & d)) : i < 40 ? (b ^ c ^ d) : i < 60 ? ((b & c) | (b & d) | (c & d)) : (b ^ c ^ d);
            const juce::uint32 k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
            const auto t = turn (a, 5) + f + e + k + w[i];
            e = d; d = c; c = turn (b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    };
    juce::HeapBlock<juce::uint8> block (1 << 20);
    juce::uint64 total = 0;
    int left = 0;
    for (;;)
    {
        const auto n = in.read (block + left, (1 << 20) - left);
        if (n <= 0)
            break;
        total += (juce::uint64) n;
        left += n;
        int at = 0;
        for (; at + 64 <= left; at += 64)
            chunk (block + at);
        left -= at;
        std::memmove (block, block + at, (size_t) left);
    }
    std::array<juce::uint8, 128> end {};
    std::memcpy (end.data(), block, (size_t) left);
    end[(size_t) left] = 0x80;
    const size_t size = left < 56 ? 64 : 128;
    for (size_t i = 0; i < 8; ++i)
        end[size - 1 - i] = (juce::uint8) ((total * 8) >> (8 * i));
    chunk (end.data());
    if (size == 128)
        chunk (end.data() + 64);
    String s;
    for (auto x : h)
        s << String::toHexString ((juce::int64) x).paddedLeft ('0', 8);
    return s;
}

//============================================================================== the model
void Speech::download()
{
    if (downloading || isHere())
        return;
    downloading = true;
    stop = false;
    done = 0;
    trouble.clear();
    startTimer (200);
    sendChangeMessage();
    juce::WeakReference<Speech> weak (this);
    loader.addJob ([this, weak]
    {
        const auto error = fetch();
        juce::MessageManager::callAsync ([weak, error]
        {
            if (weak == nullptr)
                return;
            weak->trouble = error;
            weak->downloading = false;
            weak->sendChangeMessage();
        });
    });
}

void Speech::stopDownload()
{
    stop = true;
    const juce::ScopedLock l (streamLock);
    if (stream != nullptr)
        stream->cancel();
}

String Speech::fetch()
{
    if (! model.getParentDirectory().createDirectory())
        return "The folder for the speech model can't be created.";
    if (model.getParentDirectory().getBytesFreeOnVolume() < (juce::int64) megabytes * 2 * 1024 * 1024 && address == source)
        return "There is not enough room on the disk for the speech model.";
    const auto part = model.withFileExtension ("part");
    part.deleteFile();
    juce::WebInputStream in (juce::URL (address), false);
    in.withConnectionTimeout (30000).withNumRedirectsToFollow (8);
    {
        const juce::ScopedLock l (streamLock);
        stream = &in;
    }
    const auto leave = [&] (const String& error)
    {
        {
            const juce::ScopedLock l (streamLock);
            stream = nullptr;
        }
        if (error.isNotEmpty() || stop)
            part.deleteFile();
        return stop ? String ("The download was stopped.") : error;
    };
    if (stop || ! in.connect (nullptr) || in.getStatusCode() != 200)
        return leave ("The speech model could not be downloaded. Is there a connection to the internet?");
    const auto length = in.getTotalLength();
    {
        juce::FileOutputStream out (part);
        if (! out.openedOk())
            return leave ("The speech model can't be written.");
        juce::HeapBlock<char> block (1 << 16);
        juce::int64 got = 0;
        while (! stop)
        {
            const auto n = in.read (block, 1 << 16);
            if (n <= 0)
                break;
            if (! out.write (block, (size_t) n))
                return leave ("The speech model can't be written.");
            got += n;
            done = juce::jlimit (0.0, 1.0, (double) got / (double) (length > 0 ? length : (juce::int64) megabytes << 20));
        }
        out.flush();
    }
    if (stop)
        return leave ({});
    if (sha1Of (part) != sha1)
        return leave ("The speech model arrived damaged. Please try again.");
    if (! part.moveFileTo (model))
        return leave ("The speech model can't be written.");
    return leave ({});
}

void Speech::timerCallback()
{
    if (downloading)
        return sendChangeMessage();
    // it takes a lot of memory, so not longer than needed
    if (working == 0 && juce::Time::getMillisecondCounterHiRes() - lastUse > 180000)
    {
        stopTimer();
        worker.addJob ([this]
        {
            if (context != nullptr)
                whisper_free (context);
            context = nullptr;
        });
    }
}

//============================================================================== recognising
std::vector<float> Speech::to16k (const std::vector<float>& in)
{
    constexpr int half = 48;
    static const auto filter = []
    {
        std::array<float, 2 * half + 1> f;
        double sum = 0;
        for (int i = -half; i <= half; ++i)
        {
            const auto x = juce::MathConstants<double>::twoPi * 7200.0 / 48000.0 * i;
            const auto w = 0.42 + 0.5 * std::cos (juce::MathConstants<double>::pi * i / half) + 0.08 * std::cos (juce::MathConstants<double>::twoPi * i / half);
            f[(size_t) (i + half)] = (float) (w * (i == 0 ? 1.0 : std::sin (x) / x));
            sum += f[(size_t) (i + half)];
        }
        for (auto& v : f)
            v /= (float) sum;
        return f;
    }();
    std::vector<float> out (in.size() / 3);
    for (size_t i = 0; i < out.size(); ++i)
    {
        float v = 0;
        for (int k = -half; k <= half; ++k)
            if (const auto at = (juce::int64) i * 3 + k; at >= 0 && at < (juce::int64) in.size())
                v += in[(size_t) at] * filter[(size_t) (k + half)];
        out[i] = v;
    }
    return out;
}

String Speech::cleaned (const String& text)
{
    String out;
    int depth = 0;
    for (auto t = text.getCharPointer(); ! t.isEmpty(); ++t)
    {
        if (*t == '[' || *t == '(' || *t == '*')
        {
            if (*t == '*' && depth > 0)     --depth;
            else                            ++depth;
        }
        else if (*t == ']' || *t == ')')    depth = juce::jmax (0, depth - 1);
        else if (depth == 0)                out << String::charToString (*t);
    }
    return out.trim();
}

void Speech::recognise (std::vector<float> samples, const String& language, const String& hint, int threads, std::function<void (String, String)> ready)
{
    ++working;
    startTimer (5000);
    juce::WeakReference<Speech> weak (this);
    worker.addJob ([this, weak, samples = std::move (samples), language, hint, threads, ready]() mutable
    {
        String text, error;
        if (context == nullptr)
        {
            auto p = whisper_context_default_params();
            p.use_gpu = false;
            context = whisper_init_from_file_with_params (model.getFullPathName().toRawUTF8(), p);
        }
        if (context == nullptr)
            error = "The speech model can't be read.";
        else
        {
            // some silence at the end helps, and less than a second is refused
            samples.resize (juce::jmax (samples.size() + sampleRate / 2, (size_t) sampleRate * 3 / 2), 0.0f);
            // a quiet microphone
            float peak = 0;
            for (auto s : samples)
                peak = juce::jmax (peak, std::abs (s));
            if (peak > 0.0001f && peak < 0.5f)
                for (auto& s : samples)
                    s *= juce::jmin (30.0f, 0.5f / peak);

            auto p = whisper_full_default_params (WHISPER_SAMPLING_GREEDY);
            const std::string lang = language.isEmpty() ? "auto" : language.toStdString(), prompt = hint.toStdString();
            p.language = lang.c_str();
            p.initial_prompt = prompt.empty() ? nullptr : prompt.c_str();
            p.n_threads = juce::jmax (1, threads);
            p.no_context = true;
            p.no_timestamps = true;
            p.suppress_blank = true;
            p.suppress_nst = true;
            p.print_progress = p.print_realtime = p.print_timestamps = p.print_special = false;
            // It always looks at 30 seconds. Looking only at what there is takes a fraction of the time.
            if (const auto seconds = (double) samples.size() / sampleRate; seconds < 24)
                p.audio_ctx = juce::jlimit (384, 1500, (int) std::ceil (seconds * 50) + 128);
            p.abort_callback = [] (void* s) { return ((Speech*) s)->stop.load() && ! ((Speech*) s)->downloading.load(); };
            p.abort_callback_user_data = this;
            if (whisper_full (context, p, samples.data(), (int) samples.size()) != 0)
                error = "The speech could not be recognised.";
            else
                for (int i = 0; i < whisper_full_n_segments (context); ++i)
                    text << String::fromUTF8 (whisper_full_get_segment_text (context, i));
        }
        juce::MessageManager::callAsync ([weak, ready, text = cleaned (text), error]
        {
            if (weak == nullptr)
                return;
            --weak->working;
            weak->lastUse = juce::Time::getMillisecondCounterHiRes();
            ready (text, error);
        });
    });
}
} // namespace nd::ai
