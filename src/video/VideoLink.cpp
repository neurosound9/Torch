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

/** What a rate is good for. */
struct Step
{
    int rate, width, height;
    double fps;
};
constexpr Step faces[]   { { 0, 480, 270, 10 }, { 220000, 640, 360, 15 }, { 600000, 960, 540, 20 } };
constexpr Step screens[] { { 0, 1280, 720, 3 }, { 300000, 1280, 720, 7 }, { 800000, 1920, 1080, 10 } };

const Step& stepFor (bool isScreen, int rate, const Step* now)
{
    auto& steps = isScreen ? screens : faces;
    const Step* best = steps;
    for (auto& s : steps)
        if (rate >= (now != nullptr && s.rate > now->rate ? s.rate * 5 / 4 : s.rate))       // not to and fro
            best = &s;
    return *best;
}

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
VideoSender::VideoSender (ServerAddress a, String n, int me, int s, std::unique_ptr<VideoSource> from)
    : slot (s), address (std::move (a)), name (std::move (n)), person (me), source (std::move (from))
{
    rate = source->choice.isScreen ? 1200000 : 700000;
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

juce::Image VideoSender::getPreview() const
{
    const std::lock_guard<std::mutex> l (lock);
    return preview;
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
    const Step* step = nullptr;
    Yuv before;
    juce::Image image;
    juce::uint32 number = 0;
    double next = 0, lastKey = -1.0e9, lastSent = 0, lastChange = 0, lastLook = 0, lastPreview = 0;
    int calm = 0, encodedAt = 0;
    const bool isScreen = source->choice.isScreen;

    while (! stop)
    {
        const auto now = monotonicMs();
        if (now < next)
        {
            wake.wait (juce::jlimit (1, 200, (int) (next - now) + 1));
            continue;
        }
        std::shared_ptr<FrameSocket> s;
        bool full = false;
        {
            const std::lock_guard<std::mutex> l (lock);
            s = socket;
            full = flight.isFull (now);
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
            if (tooMuch)
                rate = juce::jmax (lowestRate, (int) (rate * 0.7));
            else if (calm >= 4)
                rate = juce::jmin (isScreen ? 2500000 : 1400000, (int) (rate * 1.12));
        }
        const auto& wanted = stepFor (isScreen, rate, step);
        const auto fps = sends ? wanted.fps : isScreen ? 1.0 : 8.0;
        next = juce::jmax (now - 20, next) + 1000.0 / fps;
        next = juce::jlimit (now, now + 1000, next);

        if (s != nullptr && online && now - lastSent > 4000)
        {
            s->write (FrameKind::data, nullptr, 0);         // still here
            lastSent = now;
        }
        const bool isNew = source->grab (image);
        if (! image.isValid())
            continue;
        if (isNew && now - lastPreview > 100)
        {
            lastPreview = now;
            auto small = Yuv::from (image, 640, 360).toImage (640, 360);
            const std::lock_guard<std::mutex> l (lock);
            preview = small;
        }
        if (! sends || full || (! isNew && ! wantsKey))
            continue;

        if (step != &wanted || encoder == nullptr)
        {
            step = &wanted;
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
