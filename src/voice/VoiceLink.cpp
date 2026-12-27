#include "VoiceLink.h"
#include "../net/Air.h"
#include <opus.h>
#include <thread>

namespace nd
{
std::atomic<int> VoiceLink::losePercent { 0 };

namespace
{
/** Sound between two samples, for playing a little faster or slower. */
struct Between
{
    static constexpr int taps = 16, steps = 256;
    float weights[steps + 1][taps];

    Between()
    {
        for (int s = 0; s <= steps; ++s)
        {
            float sum = 0;
            for (int t = 0; t < taps; ++t)
            {
                const auto x = t - (taps / 2 - 1) - (double) s / steps;
                const auto pi = juce::MathConstants<double>::pi;
                const auto window = 0.42 + 0.5 * std::cos (pi * x / (taps / 2)) + 0.08 * std::cos (2 * pi * x / (taps / 2));
                const auto w = std::abs (x) >= taps / 2 ? 0.0 : (std::abs (x) < 1.0e-9 ? 1.0 : std::sin (pi * x) / (pi * x) * window);
                sum += weights[s][t] = (float) w;
            }
            for (auto& w : weights[s])
                w /= sum;
        }
    }
};
const Between between;

constexpr int edge = 96;            // samples: how fast sound comes and goes where some is missing
constexpr size_t headSize = 6;      // [u32 number][u16 age in 0.1 ms]
}

/** Reads on its own thread. One inner thread encodes and sends, another one hears the datagrams. */
class VoiceLink::Network : public juce::Thread
{
public:
    explicit Network (VoiceLink& v) : juce::Thread ("Torch voice"), owner (v) {}

    void run() override
    {
        while (! threadShouldExit())
        {
            session();
            owner.online = false;
            owner.air = false;
            wait (1500);
        }
    }

private:
    VoiceLink& owner;

    void session()
    {
        auto s = owner.address.connect (4000, [this] { return threadShouldExit(); });
        Frame f;
        if (s == nullptr || ! s->read (f, 5000, 1 << 16)
            || ! s->write (message ("hello", { { "version", protocolVersion }, { "role", owner.format.role }, { "name", owner.name },
                                               { "person", owner.person }, { "sends", owner.sends },
                                               { "track", owner.track }, { "listener", owner.listener },
                                               { "proof", proofOf (owner.address.password, f.json()["challenge"].toString()) } }))
            || ! s->read (f, 5000, 1 << 16))
            return;
        const auto ready = f.json();
        if (ready["t"].toString() != "ready")
            return;

        auto* raw = s.get();
        {
            const std::lock_guard<std::mutex> l (owner.lock);
            if (threadShouldExit())
                return;
            owner.socket = std::move (s);
        }

        std::unique_ptr<AirClient> air;
        if (owner.format.urgent && ready["air"].toString().isNotEmpty())
            air = std::make_unique<AirClient> (raw->peerAddress(), raw->peerPort(), ready["air"].toString(),
                                               [this] (juce::uint32 voice, const unsigned char* d, size_t n)
                                               {
                                                   owner.address.meter->add (Meter::down, n);
                                                   owner.received (voice, d, n);
                                               });
        owner.online = true;

        std::atomic<bool> stop { false };
        std::thread sending ([&] { send (*raw, air.get(), stop); });

        // nobody talking is normal, so there is no limit on silence here
        while (! threadShouldExit() && raw->read (f, 24 * 3600 * 1000, 1 << 16) && f.kind == FrameKind::data)
            if (f.payload.getSize() > 4)
            {
                owner.address.meter->add (Meter::down, f.payload.getSize());
                owner.received ((juce::uint32) juce::ByteOrder::littleEndianInt (f.payload.getData()),
                                static_cast<const unsigned char*> (f.payload.getData()) + 4, f.payload.getSize() - 4);
            }

        stop = true;
        owner.written.signal();
        raw->close();
        sending.join();

        const std::lock_guard<std::mutex> l (owner.lock);
        owner.socket.reset();
    }

    void send (FrameSocket& s, AirClient* air, std::atomic<bool>& stop)
    {
        const auto channels = owner.format.channels, size = owner.format.packet;
        int error = 0;
        auto* encoder = opus_encoder_create (sampleRate, channels, ! owner.format.isMusic ? OPUS_APPLICATION_VOIP
                                                                   : owner.format.urgent ? OPUS_APPLICATION_RESTRICTED_LOWDELAY : OPUS_APPLICATION_AUDIO, &error);
        if (encoder == nullptr)
            return;
        opus_encoder_ctl (encoder, OPUS_SET_BITRATE (owner.format.bitrate));
        opus_int32 ahead = 0;
        opus_encoder_ctl (encoder, OPUS_GET_LOOKAHEAD (&ahead));

        std::vector<float> packet ((size_t) (size * channels));
        unsigned char encoded[headSize + 1500];
        double lastSent = monotonicMs();
        juce::uint32 number = 0;
        auto& fifo = owner.micFifo;
        fifo.finishedRead (fifo.getNumReady());     // whatever was said before we were connected

        while (! stop)
        {
            if (air != nullptr)
            {
                air->keepOpen();
                owner.air = air->isOpen();
                owner.halfWay = air->getRoundTrip() / 2;
            }
            if (fifo.getNumReady() < size)
            {
                if (monotonicMs() - lastSent > 4000)
                {
                    if (! s.write (FrameKind::data, nullptr, 0))
                        break;
                    lastSent = monotonicMs();
                }
                owner.written.wait (20);
                continue;
            }

            int start1, size1, start2, size2;
            fifo.prepareToRead (size, start1, size1, start2, size2);
            std::copy_n (owner.micSamples.data() + start1 * channels, size1 * channels, packet.data());
            std::copy_n (owner.micSamples.data() + start2 * channels, size2 * channels, packet.data() + size1 * channels);
            fifo.finishedRead (size1 + size2);

            const auto range = juce::FloatVectorOperations::findMinAndMax (packet.data(), size * channels);
            owner.inputLevel = owner.muted ? 0.0f : juce::jmax (-range.getStart(), range.getEnd(), owner.inputLevel * 0.9f);
            if (owner.muted)
                continue;

            const auto n = opus_encode_float (encoder, packet.data(), size, encoded + headSize, (opus_int32) (sizeof (encoded) - headSize));
            if (n <= 0)
                continue;
            const auto old = owner.ownAge + 1000.0 * (size + ahead) / sampleRate + owner.halfWay;
            const auto head = juce::ByteOrder::swapIfBigEndian (++number);
            const auto age = juce::ByteOrder::swapIfBigEndian ((juce::uint16) juce::jlimit (0.0, 65535.0, old * 10));
            std::memcpy (encoded, &head, 4);
            std::memcpy (encoded + 4, &age, 2);
            owner.address.meter->add (Meter::up, headSize + (size_t) n);
            if (air != nullptr && air->isOpen())
                air->send (encoded, headSize + (size_t) n);
            else if (s.write (FrameKind::data, encoded, headSize + (size_t) n))
                lastSent = monotonicMs();
            else
                break;
        }
        opus_encoder_destroy (encoder);
        s.close();
    }
};

VoiceLink::VoiceLink (ServerAddress a, juce::String n, int me) : VoiceLink (std::move (a), std::move (n), voice, me, true) {}

std::unique_ptr<VoiceLink> VoiceLink::sendInput (ServerAddress a, juce::String n, int me, const juce::String& track, bool best)
{
    return std::unique_ptr<VoiceLink> (new VoiceLink (std::move (a), std::move (n), best ? quality : live, me, true, track));
}

std::unique_ptr<VoiceLink> VoiceLink::hearInput (ServerAddress a, juce::String n, int from, const juce::String& track, int me, bool best)
{
    return std::unique_ptr<VoiceLink> (new VoiceLink (std::move (a), std::move (n), best ? quality : live, from, false, track, me));
}

VoiceLink::VoiceLink (ServerAddress a, juce::String n, const Format& f, int p, bool s, juce::String t, int l)
    : address (std::move (a)), name (std::move (n)), format (f), person (p), sends (s), track (std::move (t)), listener (l)
{
    micSamples.resize ((size_t) (micFifo.getTotalSize() * format.channels));
    work.resize ((size_t) ((512 + Speaker::taps) * format.channels));
    for (auto& speaker : speakers)
    {
        speaker.samples.resize ((size_t) (speaker.fifo.getTotalSize() * format.channels));
        speaker.margin = format.margin;
    }
    network = std::make_unique<Network> (*this);
    network->startThread (juce::Thread::Priority::high);
}

VoiceLink::~VoiceLink()
{
    network->signalThreadShouldExit();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (socket != nullptr)
            socket->close();
    }
    network->notify();
    network->stopThread (10000);

    for (auto& s : speakers)
        if (s.decoder != nullptr)
            opus_decoder_destroy (s.decoder);
}

void VoiceLink::write (const float* in, int n)
{
    const auto channels = format.channels;
    int start1, size1, start2, size2;
    micFifo.prepareToWrite (n, start1, size1, start2, size2);       // when full, the rest is dropped
    std::copy_n (in, size1 * channels, micSamples.data() + start1 * channels);
    std::copy_n (in + size1 * channels, size2 * channels, micSamples.data() + start2 * channels);
    micFifo.finishedWrite (size1 + size2);
    if (micFifo.getNumReady() >= format.packet)
        written.signal();
}

void VoiceLink::setGain (juce::uint32 id, float g)
{
    const std::lock_guard<std::mutex> l (receiving);
    gains[id] = g;
    for (auto& s : speakers)
        if (s.id == id)
            s.gain = g;
}

float VoiceLink::takeLevel (juce::uint32 id)
{
    for (auto& s : speakers)
        if (id != 0 && s.shownId == id)
            return s.level.exchange (0.0f);
    return 0;
}

/** Packets can come twice, late, or not at all, and over two ways. */
void VoiceLink::received (juce::uint32 id, const unsigned char* data, size_t size)
{
    if (size <= headSize || (losePercent > 0 && juce::Random::getSystemRandom().nextInt (100) < losePercent))
        return;
    const auto number = (juce::uint32) juce::ByteOrder::littleEndianInt (data);
    const auto age = juce::ByteOrder::littleEndianShort (data + 4) / 10.0f;
    const std::lock_guard<std::mutex> l (receiving);
    const auto now = monotonicMs();

    Speaker* speaker = nullptr;
    for (auto& s : speakers)
        if (s.id == id)
            speaker = &s;

    if (speaker == nullptr)
    {
        // a free place, or the one that has been silent longest
        speaker = &*std::min_element (speakers.begin(), speakers.end(),
                                      [] (auto& a, auto& b) { return a.lastPacket < b.lastPacket; });
        if (speaker->decoder == nullptr)
        {
            int error = 0;
            speaker->decoder = opus_decoder_create (sampleRate, format.channels, &error);
            if (speaker->decoder == nullptr)
                return;
        }
        opus_decoder_ctl (speaker->decoder, OPUS_RESET_STATE);
        speaker->id = id;
        speaker->shownId = id;
        speaker->last = number - 1;
        const auto g = gains.find (id);
        speaker->gain = g != gains.end() ? g->second : 1.0f;
    }

    const auto step = (juce::int32) (number - speaker->last);
    constexpr int tooFar = 1000;
    if (step <= 0 && step > -tooFar)
        return;                                 // it has been replaced already
    const auto channels = format.channels;
    float pcm[960 * 6 * 2];

    const auto put = [&] (int n)
    {
        int start1, size1, start2, size2;
        speaker->fifo.prepareToWrite (n, start1, size1, start2, size2);
        std::copy_n (pcm, size1 * channels, speaker->samples.data() + start1 * channels);
        std::copy_n (pcm + size1 * channels, size2 * channels, speaker->samples.data() + start2 * channels);
        speaker->fifo.finishedWrite (size1 + size2);
    };

    // The decoder can guess a few missing ones from what it heard before. After a silence nothing is missing: nobody talked.
    if (step > 1 && step < tooFar)
    {
        lost += step - 1;
        if (step <= 5 && now - speaker->lastPacket < 200)
            for (int i = 1; i < step; ++i)
                if (const auto n = opus_decode_float (speaker->decoder, nullptr, 0, pcm, format.packet, 0); n > 0)
                    put (n);
    }
    ++arrived;
    speaker->last = number;
    speaker->lastPacket = now;
    speaker->age = age;
    if (const auto n = opus_decode_float (speaker->decoder, data + headSize, (opus_int32) (size - headSize), pcm, 960 * 6, 0); n > 0)
        put (n);
}

void VoiceLink::mix (float* out, int n, int block)
{
    bool any = false;
    for (auto& s : speakers)
        if (s.playing || s.fifo.getNumReady() > 0)
        {
            for (int at = 0; at < n; at += 256)
                play (s, out + at * format.channels, juce::jmin (256, n - at), juce::jmax (n, block));
            any = any || s.playing;
            if (s.playing)
                delay = s.age + halfWay + 1000.0 * (juce::jmax (0, juce::jmin (s.low, s.lowBefore)) + juce::jmax (n, block) + Speaker::taps / 2) / sampleRate;
        }
    if (! any)
        delay = 0;
}

void VoiceLink::play (Speaker& s, float* out, int n, int block)
{
    const auto channels = format.channels;
    constexpr int taps = Speaker::taps;
    constexpr int window = sampleRate / 2;
    auto ready = s.fifo.getNumReady();

    if (! s.playing)
    {
        if (ready < s.margin + juce::jmax (n, block))
            return;
        s.playing = s.startsSoftly = true;
        s.place = 0;
        s.speed = 1;
        s.low = s.lowBefore = ready;
        s.counted = 0;
        std::fill (std::begin (s.history), std::end (s.history), 0.0f);
    }

    if (const auto most = s.margin + juce::jmax (n, block) + format.tooMuch; ready > most)
    {
        // the network caught up after a hiccup: skip, and blend over the cut
        const auto size = s.fifo.getTotalSize();
        const auto skip = ready - s.margin - juce::jmax (n, block);
        int start1, size1, start2, size2;
        s.fifo.prepareToRead (skip + edge, start1, size1, start2, size2);
        if (size1 + size2 == skip + edge)
            for (int i = 0; i < edge; ++i)
                for (int c = 0; c < channels; ++c)
                {
                    const auto w = (float) i / edge;
                    auto& to = s.samples[(size_t) (((start1 + skip + i) % size) * channels + c)];
                    to = to * w + s.samples[(size_t) (((start1 + i) % size) * channels + c)] * (1.0f - w);
                }
        s.fifo.finishedRead (skip);
        ready = s.fifo.getNumReady();
        s.low = s.lowBefore = ready;
    }

    // fetch what is needed behind the last few samples
    const auto end = s.place + n * s.speed;
    const auto need = (int) end;
    const auto got = juce::jmin (need, ready);
    std::copy_n (s.history, taps * channels, work.data());
    auto* fresh = work.data() + taps * channels;
    int start1, size1, start2, size2;
    s.fifo.prepareToRead (got, start1, size1, start2, size2);
    std::copy_n (s.samples.data() + start1 * channels, size1 * channels, fresh);
    std::copy_n (s.samples.data() + start2 * channels, size2 * channels, fresh + size1 * channels);
    s.fifo.finishedRead (got);
    if (got < need)
    {
        const auto soft = juce::jmin (edge, got);
        for (int i = 0; i < soft; ++i)
            for (int c = 0; c < channels; ++c)
                fresh[(got - 1 - i) * channels + c] *= (float) i / (float) soft;
        std::fill (fresh + got * channels, fresh + need * channels, 0.0f);
    }
    if (std::exchange (s.startsSoftly, false))
        for (int i = 0; i < juce::jmin (edge, got); ++i)
            for (int c = 0; c < channels; ++c)
                fresh[i * channels + c] *= (float) i / (float) edge;

    const auto gain = s.gain.load();
    float loud = 0;
    for (int i = 0; i < n; ++i)
    {
        const auto p = s.place + i * s.speed;
        const auto whole = (int) p;
        const auto* w = between.weights[(int) ((p - whole) * Between::steps + 0.5)];
        const auto* from = work.data() + whole * channels;
        for (int c = 0; c < channels; ++c)
        {
            float sum = 0;
            for (int t = 0; t < taps; ++t)
                sum += from[t * channels + c] * w[t];
            sum *= gain;
            out[i * channels + c] += sum;
            loud = juce::jmax (loud, std::abs (sum));
        }
    }
    if (loud > s.level)
        s.level = loud;
    s.place = end - need;
    std::copy_n (work.data() + need * channels, taps * channels, s.history);

    if (got < need)
    {
        // ran dry. Somebody who stops talking looks the same as a slow network, so the buffer does not grow for ever
        s.playing = false;
        s.margin = juce::jmin (s.margin + format.packet, format.margin + format.tooMuch / 2);
        s.calm = 0;
        ++gaps;
        return;
    }

    s.low = juce::jmin (s.low, ready - got);
    s.counted += n;
    if (s.counted >= window)
    {
        s.counted = 0;
        const auto left = juce::jmin (s.low, s.lowBefore);
        s.speed = 1.0 + juce::jlimit (-format.bend, format.bend, (left - s.margin) / (double) sampleRate);
        s.lowBefore = std::exchange (s.low, ready - got);
        if (++s.calm > 20 && s.margin > format.margin)
            s.margin = juce::jmax (format.margin, s.margin - format.packet / 10);
    }
}
} // namespace nd
