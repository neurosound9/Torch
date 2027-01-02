#include "VideoLink.h"

namespace nd
{
using juce::String;
using juce::uint8;

std::atomic<int> VideoWatcher::slowness { 0 };

namespace
{
constexpr size_t largestPicture = 4 << 20;
constexpr int lowestRate = 150000;
constexpr double keysApart = 1500;          // ms

constexpr int highestScreen = 6000000, highestFace = 1400000, highestChosenFace = 3000000;

std::unique_ptr<FrameSocket> signIn (const ServerAddress& address, const std::function<bool()>& cancelled, std::initializer_list<std::pair<const char*, juce::var>> more)
{
    auto s = address.connect (4000, cancelled);
    Frame f;
    if (s == nullptr || ! s->read (f, 5000, 1 << 16))
        return {};
    auto hello = message ("hello", more);
    hello.getDynamicObject()->setProperty ("version", protocolVersion);
    hello.getDynamicObject()->setProperty ("role", "video");
    hello.getDynamicObject()->setProperty ("proof", proofOf (address.password, f.json()["challenge"].toString()));
    if (! s->write (hello) || ! s->read (f, 5000, 1 << 16) || f.json()["t"].toString() != "ready")
        return {};
    return s;
}
}

//==============================================================================
VideoStep videoStepFor (bool isScreen, const VideoQuality& q, int rate, double cost, const VideoStep& now)
{
    std::vector<int> heights;
    if (q.height > 0)       heights = { q.height };
    else if (isScreen)      heights = { 1080, 720 };
    else                    heights = { 540, 360, 270 };
    const double wanted = q.fps > 0 ? q.fps : isScreen ? 24 : 20;
    const auto fits = [&] (const VideoStep& s)
    {
        // what is more than now needs some room to spare
        const bool more = now.width > 0 && s.needs() > now.needs() * 1.01;
        return rate >= s.needs() * (more ? 1.25 : 1.0) && cost * s.width * s.height / 1.0e6 * s.fps <= (more ? 650.0 : 850.0);
    };
    VideoStep s;
    for (auto h : heights)
    {
        s = { h * 16 / 9, h, wanted };
        if (fits (s))
            return s;
    }
    for (const double fps : { 20.0, 15.0, 10.0, 7.0, 5.0, 3.0 })
        if (fps < wanted)
        {
            s.fps = fps;
            if (fits (s))
                break;
        }
    return s;
}

//==============================================================================
VideoSender::VideoSender (ServerAddress a, String n, int me, int s, std::unique_ptr<VideoSource> from)
    : slot (s), address (std::move (a)), name (std::move (n)), person (me), source (std::move (from))
{
    rate = source->choice.isScreen ? 2500000 : 700000;
    network = std::thread ([this] { talk(); });
    pictures = std::thread ([this] { show(); });
}

VideoSender::~VideoSender()
{
    stop = true;
    wake.signal();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (socket != nullptr)
            socket->close();
    }
    network.join();
    pictures.join();
}

void VideoSender::setPerson (int p)
{
    if (person.exchange (p) == p)
        return;
    const std::lock_guard<std::mutex> l (lock);
    if (socket != nullptr)
        socket->close();
}

juce::Image VideoSender::getPreview (int width, int height) const
{
    const std::lock_guard<std::mutex> l (lock);
    previewSize = { juce::jlimit (160, 1920, width), juce::jlimit (90, 1080, height) };
    previewAsked = monotonicMs();
    return preview;
}

void VideoSender::setQuality (const VideoQuality& q)
{
    const std::lock_guard<std::mutex> l (lock);
    quality = q;
}

VideoQuality VideoSender::getQuality() const
{
    const std::lock_guard<std::mutex> l (lock);
    return quality;
}

VideoStep VideoSender::getStep() const
{
    const std::lock_guard<std::mutex> l (lock);
    return step;
}

void VideoSender::talk()
{
    while (! stop)
    {
        session();
        online = false;
        watching = 0;
        for (int i = 0; i < 15 && ! stop; ++i)
            juce::Thread::sleep (100);
    }
}

void VideoSender::session()
{
    std::shared_ptr<FrameSocket> s = signIn (address, [this] { return stop.load(); },
                                             { { "name", name }, { "person", person.load() }, { "slot", slot }, { "sends", true }, { "title", source->choice.name }, { "screen", source->choice.isScreen } });
    if (s == nullptr)
        return;
    {
        const std::lock_guard<std::mutex> l (lock);
        if (stop)
            return;
        socket = s;
        flight = {};
    }
    wantsKey = true;
    online = true;

    Frame f;
    // nobody watching is normal, so there is no limit on silence here
    while (! stop && s->read (f, 24 * 3600 * 1000, 1 << 16) && f.kind == FrameKind::json)
    {
        const auto m = f.json();
        const auto type = m["t"].toString();
        if (type == "got")
        {
            const std::lock_guard<std::mutex> l (lock);
            flight.got ((juce::uint32) (juce::int64) m["n"], monotonicMs());
        }
        else if (type == "watching")
        {
            watching = (int) m["n"];
            wake.signal();
        }
        else if (type == "key")
        {
            wantsKey = true;
        }
        else if (type == "slow")
        {
            slowThere = true;
        }
    }
    s->close();
    const std::lock_guard<std::mutex> l (lock);
    socket.reset();
}

void VideoSender::show()
{
    juce::Thread::setCurrentThreadName ("Torch video");
    std::unique_ptr<VideoEncoder> encoder;
    VideoStep current;
    VideoQuality chosen;
    Yuv before;
    juce::Image image;
    juce::uint32 number = 0;
    double next = 0, lastKey = -1.0e9, lastSent = 0, lastChange = 0, lastLook = 0, lastPreview = 0;
    int calm = 0, encodedAt = 0;
    const bool isScreen = source->choice.isScreen;
    double owed = 0, paid = 0;      // bits that are more than the rate allows, and since when that is counted
    double cost = 0, ceiling = highestScreen, previewTook = 0;

    while (! stop)
    {
        const auto now = monotonicMs();
        if (now < next)
        {
            wake.wait (juce::jlimit (1, 200, (int) (next - now) + 1));
            continue;
        }
        std::shared_ptr<FrameSocket> s;
        bool full = false, seen = false;
        juce::Point<int> mirror;
        VideoQuality asked;
        {
            const std::lock_guard<std::mutex> l (lock);
            s = socket;
            full = flight.isFull (now);
            seen = now - previewAsked < 600;
            mirror = previewSize;
            asked = quality;
        }
        const bool sends = s != nullptr && online && watching > 0;

        // once in a second: is there room for more, or was it too much?
        if (now - lastLook > 1000)
        {
            lastLook = now;
            bool tooMuch = slowThere.exchange (false) || full;
            {
                const std::lock_guard<std::mutex> l (lock);
                tooMuch = flight.takeSlow() || tooMuch;
            }
            calm = tooMuch || ! sends ? 0 : calm + 1;
            // where it was too much it is not tried again at once: each time the voices would notice
            if (tooMuch)
            {
                ceiling = juce::jmax ((double) lowestRate, rate * 0.85);
                rate = juce::jmax (lowestRate, (int) (rate * 0.7));
            }
            else
            {
                if (calm > 10)
                    ceiling = juce::jmin ((double) highestScreen, ceiling * 1.04);
                const auto most = isScreen ? highestScreen : asked == VideoQuality() ? highestFace : highestChosenFace;
                if (rate > most)
                    rate = most;
                else if (calm >= 4)
                    rate = juce::jmax (rate.load(), juce::jmin (most, (int) ceiling, (int) (rate * 1.12)));
            }
            cost *= 0.97;               // perhaps something else kept the computer busy
        }
        if (std::exchange (chosen, asked) != asked)
        {
            // begins as chosen, and becomes less only if it has to
            current = {};
            const auto needs = videoStepFor (isScreen, chosen, 1 << 30, 0, {}).needs() * 1.1;
            rate = juce::jmax (rate.load(), (int) juce::jmin (needs, ceiling, (double) (isScreen ? highestScreen : highestChosenFace)));
        }
        const auto wanted = videoStepFor (isScreen, chosen, rate, cost, current);
        {
            const std::lock_guard<std::mutex> l (lock);
            step = wanted;
        }
        const auto fps = sends || seen ? wanted.fps : isScreen ? 1.0 : 8.0;
        next = juce::jmax (now - 20, next) + 1000.0 / fps;
        next = juce::jlimit (now, now + 1000, next);

        if (s != nullptr && online && now - lastSent > 4000)
        {
            s->write (FrameKind::data, nullptr, 0);         // still here
            lastSent = now;
        }
        owed = juce::jmax (0.0, owed - (now - std::exchange (paid, now)) / 1000 * rate);
        // rather a pause after a large picture than a full line
        full = full || owed > rate * 0.35;
        const bool isNew = source->grab (image);
        if (! image.isValid())
            continue;
        const auto grabbed = monotonicMs();
        // looking at oneself must not cost the others anything
        if (isNew && now - lastPreview > juce::jmax (sends ? 60.0 : 25.0, previewTook * 3))
        {
            lastPreview = now;
            auto small = Yuv::from (image, mirror.x, mirror.y).toImage (mirror.x, mirror.y);
            previewTook = monotonicMs() - grabbed;
            const std::lock_guard<std::mutex> l (lock);
            preview = small;
        }
        const auto begun = monotonicMs();
        if (! sends || full || (! isNew && ! wantsKey))
            continue;

        if (current != wanted || encoder == nullptr)
        {
            current = wanted;
            encoder.reset();
        }
        auto picture = Yuv::from (image, wanted.width, wanted.height);
        if (picture != before)
            lastChange = now;
        const bool sameSize = picture.width == before.width && picture.height == before.height;
        before = std::move (picture);
        const bool key = wantsKey && now - lastKey > keysApart;
        // a screen where nothing happens costs nothing, once it is sharp
        if (encoder != nullptr && sameSize && ! key && now - lastChange > 1500)
            continue;
        if (encoder == nullptr || ! sameSize)
        {
            encodedAt = rate;
            encoder = std::make_unique<VideoEncoder> (before.width, before.height, isScreen, wanted.fps, encodedAt);
            if (! encoder->isOk())
            {
                encoder.reset();
                continue;
            }
        }
        else if (encodedAt != rate)
        {
            encodedAt = rate;
            encoder->setRate (encodedAt);
        }

        bool isKey = false;
        const auto data = encoder->encode (before, key, isKey, now);
        const auto took = (grabbed - now + monotonicMs() - begun) / (wanted.width * wanted.height / 1.0e6);
        cost += (took - cost) * (took > cost ? 0.15 : 0.05);
        if (data.empty())
            continue;
        if (isKey)
        {
            lastKey = now;
            wantsKey = false;
        }
        std::vector<uint8> packet (videoHead + data.size());
        packet[0] = isKey ? 1 : 0;
        const auto head = juce::ByteOrder::swapIfBigEndian (++number);
        std::memcpy (packet.data() + 1, &head, 4);
        std::copy (data.begin(), data.end(), packet.begin() + videoHead);
        {
            const std::lock_guard<std::mutex> l (lock);
            flight.sent (number, monotonicMs());
        }
        owed += (double) packet.size() * 8;
        address.meter->add (Meter::up, packet.size());
        if (s->write (FrameKind::data, packet.data(), packet.size()))
            ++sent;
        else
            s->close();
        lastSent = monotonicMs();
    }
}

//==============================================================================
VideoWatcher::VideoWatcher (ServerAddress a, String n, int i, int who, int s) : address (std::move (a)), name (std::move (n)), me (i), person (who), slot (s)
{
    network = std::thread ([this]
    {
        juce::Thread::setCurrentThreadName ("Torch video in");
        while (! stop)
        {
            session();
            online = false;
            if (! stop)
                wake.wait (1500);
        }
    });
}

VideoWatcher::~VideoWatcher()
{
    stop = true;
    wake.signal();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (socket != nullptr)
            socket->close();
    }
    network.join();
}

juce::Image VideoWatcher::getImage() const
{
    const std::lock_guard<std::mutex> l (lock);
    return newest;
}

void VideoWatcher::session()
{
    std::shared_ptr<FrameSocket> s = signIn (address, [this] { return stop.load(); }, { { "name", name }, { "person", person }, { "slot", slot }, { "sends", false }, { "listener", me } });
    if (s == nullptr)
        return;
    {
        const std::lock_guard<std::mutex> l (lock);
        if (stop)
            return;
        socket = s;
    }
    online = true;
    VideoDecoder decoder;
    Yuv picture;
    Frame f;
    while (! stop)
    {
        if (! s->isWaiting (5000))
        {
            if (! s->isOpen() || ! s->write (message ("here")))
                break;
            continue;
        }
        if (! s->read (f, 10000, largestPicture) || f.kind != FrameKind::data)
            break;
        if (f.payload.getSize() <= videoHead)
            continue;
        address.meter->add (Meter::down, f.payload.getSize());
        const auto* d = static_cast<const uint8*> (f.payload.getData());
        if (decoder.decode (d + videoHead, f.payload.getSize() - videoHead, picture))
        {
            auto image = picture.toImage (wantedWidth, wantedHeight);
            const std::lock_guard<std::mutex> l (lock);
            newest = std::move (image);
            ++count;
        }
        if (slowness > 0)
            juce::Thread::sleep (slowness);
        if (! s->write (message ("got", { { "n", (juce::int64) juce::ByteOrder::littleEndianInt (d + 1) } })))
            break;
    }
    s->close();
    const std::lock_guard<std::mutex> l (lock);
    socket.reset();
}
} // namespace nd
