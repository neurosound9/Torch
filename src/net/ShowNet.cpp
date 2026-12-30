#include "ShowNet.h"
#include "../../touchdesigner/TorchNet.h"

namespace nd
{
static_assert (showPort == torchnet::port);

namespace
{
constexpr int guestsAtOnce = 8;

bool writeAll (juce::StreamingSocket& s, const void* data, int n)
{
    const auto* p = static_cast<const char*> (data);
    while (n > 0)
    {
        if (s.waitUntilReady (false, 3000) != 1)
            return false;
        const auto done = s.write (p, juce::jmin (n, 65536));
        if (done <= 0)
            return false;
        p += done;
        n -= done;
    }
    return true;
}
bool readAll (juce::StreamingSocket& s, void* data, int n)
{
    auto* p = static_cast<char*> (data);
    while (n > 0)
    {
        if (s.waitUntilReady (true, 4000) != 1)
            return false;
        const auto got = s.read (p, juce::jmin (n, 65536), false);
        if (got <= 0)
            return false;
        p += got;
        n -= got;
    }
    return true;
}
}

/** One plugin. */
struct ShowNet::Guest : juce::Thread
{
    Guest (std::unique_ptr<juce::StreamingSocket> s, std::shared_ptr<State> st, juce::String suf)
        : Thread ("TORCH show"), socket (std::move (s)), state (std::move (st)), suffix (std::move (suf)) { startThread(); }
    ~Guest() override
    {
        signalThreadShouldExit();
        socket->close();
        stopThread (6000);
    }

    void run() override
    {
        torchnet::Head h {};
        torchnet::Hello hello {};
        if (! readAll (*socket, &h, sizeof (h)) || h.what != torchnet::hello || h.size != sizeof (hello) || ! readAll (*socket, &hello, sizeof (hello))
            || std::memcmp (hello.mark, "TORCH-TD", 8) != 0)
            return;
        if (hello.version != torchnet::version)
        {
            say (torchnet::refused, nullptr, 0);
            return;
        }
        auto& count = hello.role == torchnet::reader ? state->readers : state->cameras;
        ++count;
        if (hello.role == torchnet::reader)     show();
        else                                    while (! threadShouldExit() && hears (200)) {}
        --count;
    }

    const std::unique_ptr<juce::StreamingSocket> socket;
    const std::shared_ptr<State> state;
    const juce::String suffix;
    torchnet::Wants wanted {};
    std::vector<char> out;                  ///< goes out in one piece

    bool say (torchnet::What w, const void* data, int n)
    {
        const torchnet::Head h { w, {}, (uint32_t) n };
        return writeAll (*socket, &h, sizeof (h)) && writeAll (*socket, data, n);
    }

    /** What the plugin says, if it says something. False: it is gone. */
    bool hears (int patience)
    {
        for (int i = 0; i < 20; ++i)
        {
            const auto r = socket->waitUntilReady (true, i == 0 ? patience : 0);
            if (r < 0)
                return false;
            if (r == 0)
                return true;
            torchnet::Head h {};
            if (! readAll (*socket, &h, sizeof (h)) || h.size > torchnet::largest)
                return false;
            juce::MemoryBlock body (h.size);
            if (! readAll (*socket, body.getData(), (int) h.size))
                return false;
            if (h.what == torchnet::ping && h.size == sizeof (torchnet::Times))
            {
                auto t = body.begin();
                torchnet::Times x {};
                std::memcpy (&x, t, sizeof (x));
                x.here = torchshare::now();
                if (! say (torchnet::ping, &x, sizeof (x)))
                    return false;
            }
            else if (h.what == torchnet::wants && h.size == sizeof (wanted))
                std::memcpy (&wanted, body.getData(), sizeof (wanted));
            else if (h.what == torchnet::picture)
            {
                const std::lock_guard<std::mutex> l (state->lock);
                state->jpeg = std::move (body);
                ++state->number;
                state->pictureAt = monotonicMs();
            }
        }
        return true;
    }

    template <typename T> void add (torchnet::What w, const T& t, int more = 0)
    {
        const torchnet::Head h { w, {}, (uint32_t) (sizeof (T) + (size_t) more) };
        const auto at = out.size();
        out.resize (at + sizeof (h) + sizeof (T) + (size_t) more);
        std::memcpy (out.data() + at, &h, sizeof (h));
        std::memcpy (out.data() + at + sizeof (h), &t, sizeof (T));
    }

    void show()
    {
        std::unique_ptr<torchshare::Mapping> memory;
        std::vector<torchshare::Track> tracks ((size_t) torchshare::maxSlots);
        std::vector<juce::uint64> sent ((size_t) torchshare::maxSlots);
        juce::uint64 writer = 0, events = 0;
        double clockAt = 0, looked = -1.0e9;
        bool isNew = true;
        while (! threadShouldExit())
        {
            if (! hears (4))
                return;
            const auto now = torchshare::now();
            if (memory == nullptr)
            {
                if (now - looked < 200)
                    continue;
                looked = now;
                memory = torchshare::Mapping::open (false, suffix.toStdString());
                isNew = true;
                if (memory == nullptr)
                    continue;
            }
            auto& m = **memory;
            if (now - m.alive.load() > torchshare::goneAfter)
            {
                memory.reset();
                looked = now;
                continue;
            }
            if (const auto w = m.writer.load(); w != writer || std::exchange (isNew, false))
            {
                writer = w;
                events = m.events.load();
                for (int i = 0; i < torchshare::maxSlots; ++i)
                {
                    sent[(size_t) i] = m.slot[i].written.load();
                    tracks[(size_t) i] = {};
                    tracks[(size_t) i].order = -1;           // so that every one is told
                }
            }
            out.clear();
            for (int i = 0; i < torchshare::maxSlots; ++i)
            {
                torchshare::Track t {};
                if (m.slot[i].track.read (t) && std::memcmp (&t, &tracks[(size_t) i], sizeof (t)) != 0)
                {
                    tracks[(size_t) i] = t;
                    add (torchnet::track, torchnet::TrackHead { i, 0, t });
                }
            }
            if (now - clockAt > 15)
            {
                clockAt = now;
                torchnet::ClockHead c {};
                c.has = m.hasClock.load() != 0 && m.clock.read (c.clock) ? 1 : 0;
                add (torchnet::clock, c);
            }
            if (const auto all = m.events.load (std::memory_order_acquire); all != events)
            {
                if (all < events || all - events > (juce::uint64) torchshare::numEvents / 2)
                    events = all;
                for (; events < all; ++events)
                {
                    const auto& e = m.event[events % (juce::uint64) torchshare::numEvents];
                    if (e.number.load (std::memory_order_acquire) != events + 1)
                        continue;
                    torchnet::EventHead x { e.due, e.slot, {} };
                    std::memcpy (x.bytes, e.bytes, 4);
                    std::atomic_thread_fence (std::memory_order_acquire);
                    if (e.number.load (std::memory_order_relaxed) == events + 1)
                        add (torchnet::event, x);
                }
            }
            for (int i = 0; i < torchshare::maxSlots; ++i)
            {
                auto& s = m.slot[i];
                const auto written = s.written.load (std::memory_order_acquire);
                auto& from = sent[(size_t) i];
                torchshare::Heard h {};
                if (wanted.slot[i] == 0 || written < from || written - from > (juce::uint64) torchshare::ringSize / 4)
                    from = written;
                if (written == from || ! s.heard.read (h) || h.rate <= 0)
                    continue;
                const int n = (int) (written - from);
                torchnet::AudioHead a { i, n, from, h.due + ((double) (juce::int64) (from - h.sample)) * 1000 / h.rate, h.rate, 1, 0 };
                for (int c = 0; c < 2 && a.silent != 0; ++c)
                    for (int k = 0; k < n && a.silent != 0; ++k)
                        a.silent = s.ring[c][(from + (juce::uint64) k) & (torchshare::ringSize - 1)] == 0.0f ? 1 : 0;
                const int bytes = a.silent != 0 ? 0 : n * 2 * (int) sizeof (float);
                add (torchnet::audio, a, bytes);
                if (bytes > 0)
                {
                    auto* to = out.data() + out.size() - bytes;
                    for (int c = 0; c < 2; ++c)
                        for (int k = 0; k < n; ++k, to += sizeof (float))
                            std::memcpy (to, &s.ring[c][(from + (juce::uint64) k) & (torchshare::ringSize - 1)], sizeof (float));
                }
                from = written;
            }
            if (! out.empty() && ! writeAll (*socket, out.data(), (int) out.size()))
                return;
        }
    }
};

struct ShowNet::Door : juce::Thread
{
    Door (int p, bool w, std::shared_ptr<State> s, juce::String suf) : Thread ("TORCH show door"), port (p), wide (w), state (std::move (s)), suffix (std::move (suf)) { startThread(); }
    ~Door() override
    {
        signalThreadShouldExit();
        stopThread (6000);
        socket.close();
        guests.clear();
        state->listening = false;
        state->taken = false;
    }
    void run() override
    {
        while (! threadShouldExit())
        {
            if (! state->listening)
            {
                state->listening = socket.createListener (port, wide ? juce::String() : juce::String ("127.0.0.1"));
                state->taken = ! state->listening;
                if (state->taken)
                {
                    wait (1000);
                    continue;
                }
            }
            for (size_t i = 0; i < guests.size();)
                if (guests[i]->isThreadRunning())   ++i;
                else                                guests.erase (guests.begin() + (std::ptrdiff_t) i);
            if (socket.waitUntilReady (true, 100) != 1)
                continue;
            if (std::unique_ptr<juce::StreamingSocket> s (socket.waitForNextConnection()); s != nullptr && guests.size() < guestsAtOnce)
                guests.push_back (std::make_unique<Guest> (std::move (s), state, suffix));
        }
    }
    const int port;
    const bool wide;
    const std::shared_ptr<State> state;
    const juce::String suffix;
    juce::StreamingSocket socket;
    std::vector<std::unique_ptr<Guest>> guests;
};

struct ShowNet::Source : VideoSource
{
    explicit Source (std::shared_ptr<State> s) : state (std::move (s))      { choice = { "touch", "TouchDesigner", false }; }
    bool grab (juce::Image& out) override
    {
        juce::MemoryBlock jpeg;
        {
            const std::lock_guard<std::mutex> l (state->lock);
            if (state->number == seen || monotonicMs() - state->pictureAt > 5000)
                return false;
            seen = state->number;
            jpeg = state->jpeg;
        }
        auto i = juce::ImageFileFormat::loadFrom (jpeg.getData(), jpeg.getSize());
        if (! i.isValid() || i.getWidth() > 8192 || i.getHeight() > 8192)
            return false;
        out = i.getFormat() == juce::Image::RGB ? i : i.convertedToFormat (juce::Image::RGB);
        return true;
    }
    const std::shared_ptr<State> state;
    juce::uint64 seen = 0;
};

ShowNet::ShowNet (const juce::String& s, int p) : suffix (s), port (p), state (std::make_shared<State>()) {}
ShowNet::~ShowNet()                                             { door.reset(); }
std::unique_ptr<VideoSource> ShowNet::picture() const           { return std::make_unique<Source> (state); }

void ShowNet::set (bool on, bool network)
{
    if (on == open && (network == wide || ! on))
        return;
    open = on;
    wide = network;
    door.reset();
    if (on)
        door = std::make_unique<Door> (port, wide, state, suffix);
}

juce::StringArray ShowNet::addresses()
{
    juce::StringArray out;
    for (auto& a : juce::IPAddress::getAllAddresses (false))
        if (const auto s = a.toString(); s != "127.0.0.1" && ! s.startsWith ("169.254."))
            out.add (s);
    return out;
}
} // namespace nd
