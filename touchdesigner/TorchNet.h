// MIT License, see LICENSE.txt. How TORCH and its plugins for TouchDesigner talk to each other, on one computer or in one network.
#pragma once
#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
#else
 #include <arpa/inet.h>
 #include <fcntl.h>
 #include <netdb.h>
 #include <netinet/in.h>
 #include <netinet/tcp.h>
 #include <poll.h>
 #include <sys/socket.h>
 #include <unistd.h>
#endif
#include "TorchShare.h"
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

/** TORCH listens, the plugins connect. Every message: [u8 what][3 bytes 0][u32 size][what it says]. Numbers as both computers have
    them: all that TORCH and TouchDesigner run on keep the small end first. */
namespace torchnet
{
constexpr int port = 47802, version = 1;
constexpr uint32_t largest = 32u << 20;

/** From the plugin: hello, wants, ping, picture. From TORCH: the others, and pong. */
enum What : uint8_t { hello = 'H', wants = 'S', ping = 'P', picture = 'J', track = 'T', clock = 'C', audio = 'A', event = 'E', refused = 'R' };
enum Role : int32_t { reader = 1, camera = 2 };

struct Head { uint8_t what; uint8_t zero[3]; uint32_t size; };
struct Hello { char mark[8]; int32_t version, role; };          ///< mark: "TORCH-TD"
struct Wants { uint8_t slot[torchshare::maxSlots]; };           ///< whose sound is needed
struct Times { double asked, here; };                           ///< now() of who asked, and of who answers
struct TrackHead { int32_t slot, zero; torchshare::Track track; };
struct ClockHead { int32_t has, zero; torchshare::Clock clock; };
struct AudioHead { int32_t slot, samples; uint64_t first; double due, rate; int32_t silent, zero; };       ///< then all of the left, all of the right
struct EventHead { double due; int32_t slot; uint8_t bytes[4]; };
static_assert (sizeof (Head) == 8 && sizeof (AudioHead) == 40 && sizeof (EventHead) == 16);

//==============================================================================
/** Without spaces around it. */
inline std::string plainAddress (std::string s)
{
    while (! s.empty() && std::strchr (" \t\r\n", s.back()) != nullptr)       s.pop_back();
    while (! s.empty() && std::strchr (" \t\r\n", s.front()) != nullptr)      s.erase (0, 1);
    return s;
}
inline std::string notFound (const std::string& address, const std::string& whatIsOn)
{
    if (address.empty())
        return "TORCH does not answer on this computer. Switch it on there: " + whatIsOn + ".";
    return "TORCH does not answer at " + address + ". Switch on " + whatIsOn + " and NETWORK in SETTINGS > TouchDesigner there, and look at its firewall.";
}

/** The plugin's end. It keeps trying, on a thread of its own. */
class Link
{
public:
    enum class State { waiting, connected, refused };

    Link (std::string computer, Role r) : address (std::move (computer)), role (r), memory (r == reader ? torchshare::Mapping::own() : nullptr)
    {
        thread = std::thread ([this] { run(); });
    }
    virtual ~Link()
    {
        leaving = true;
        wake.notify_all();
        thread.join();
    }

    State state() const                                             { return now; }
    const std::string address;
    /** What TORCH shows, as if it were on this computer. The times are those of this computer. */
    std::shared_ptr<torchshare::Mapping> shown() const              { return memory; }

    /** The one that reads from there. Several operators share it, as it takes much memory. */
    static std::shared_ptr<Link> readerFor (const std::string& computer)
    {
        static std::mutex m;
        static std::map<std::string, std::weak_ptr<Link>> all;
        const std::lock_guard<std::mutex> l (m);
        auto& known = all[computer];
        auto link = known.lock();
        if (link == nullptr)
            known = link = std::make_shared<Link> (computer, reader);
        return link;
    }

    /** Only their sound comes over the network. "who": the operator that wants it. */
    void setWanted (const void* who, const std::vector<int>& slots)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (slots.empty())      wishes.erase (who);
        else                    wishes[who] = slots;
        Wants w {};
        for (auto& [x, list] : wishes)
            for (const int s : list)
                if (s >= 0 && s < torchshare::maxSlots)
                    w.slot[s] = 1;
        if (std::memcmp (&w, &wanted, sizeof (w)) != 0)
        {
            wanted = w;
            wantedChanged = true;
        }
    }

    /** A JPEG. An older one that is still waiting is forgotten. */
    void show (std::vector<uint8_t> jpeg)
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            next = std::move (jpeg);
        }
        wake.notify_all();
    }

private:
   #if defined (_WIN32)
    using Socket = SOCKET;
    static constexpr Socket none = INVALID_SOCKET;
    static void shut (Socket s)     { closesocket (s); }
    struct Winsock { Winsock() { WSADATA d; WSAStartup (MAKEWORD (2, 2), &d); } ~Winsock() { WSACleanup(); } } winsock;
    static void block (Socket s, bool on)   { u_long x = on ? 0 : 1; ioctlsocket (s, FIONBIO, &x); }
    static int waitFor (Socket s, bool toWrite, int ms)
    {
        WSAPOLLFD p { s, (SHORT) (toWrite ? POLLOUT : POLLIN), 0 };
        return WSAPoll (&p, 1, ms);
    }
    static constexpr int noSignal = 0;
   #else
    using Socket = int;
    static constexpr Socket none = -1;
    static void shut (Socket s)     { ::close (s); }
    static void block (Socket s, bool on)   { const int f = fcntl (s, F_GETFL, 0); fcntl (s, F_SETFL, on ? f & ~O_NONBLOCK : f | O_NONBLOCK); }
    static int waitFor (Socket s, bool toWrite, int ms)
    {
        pollfd p { s, (short) (toWrite ? POLLOUT : POLLIN), 0 };
        return ::poll (&p, 1, ms);
    }
    #if defined (MSG_NOSIGNAL)
    static constexpr int noSignal = MSG_NOSIGNAL;
    #else
    static constexpr int noSignal = 0;
    #endif
   #endif

    const Role role;
    const std::shared_ptr<torchshare::Mapping> memory;
    std::thread thread;
    std::atomic<bool> leaving { false };
    std::atomic<State> now { State::waiting };
    std::mutex lock;
    std::condition_variable wake;
    std::map<const void*, std::vector<int>> wishes;
    Wants wanted {};
    bool wantedChanged = false;
    std::vector<uint8_t> next;
    double difference = 0, bestTrip = 1.0e9, bestAt = 0;        ///< now() here minus now() there
    bool knowsDifference = false;

    Socket connect()
    {
        addrinfo hints {}, *found = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        // "192.168.1.5", or with another port behind it
        const auto colon = address.find (':');
        const auto host = address.substr (0, colon), door = colon != std::string::npos ? address.substr (colon + 1) : std::to_string (port);
        if (getaddrinfo (host.empty() ? "127.0.0.1" : host.c_str(), door.c_str(), &hints, &found) != 0 || found == nullptr)
            return none;
        const auto s = ::socket (found->ai_family, found->ai_socktype, found->ai_protocol);
        bool ok = false;
        if (s != none)
        {
            block (s, false);
            ::connect (s, found->ai_addr, (int) found->ai_addrlen);
            for (int i = 0; i < 20 && ! ok && ! leaving; ++i)
                ok = waitFor (s, true, 100) > 0;
            int problem = 0;
            socklen_t size = sizeof (problem);
            ok = ok && getsockopt (s, SOL_SOCKET, SO_ERROR, (char*) &problem, &size) == 0 && problem == 0;
            block (s, true);
            const int yes = 1;
            setsockopt (s, IPPROTO_TCP, TCP_NODELAY, (const char*) &yes, sizeof (yes));
           #if defined (__APPLE__)
            setsockopt (s, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof (yes));
           #endif
        }
        freeaddrinfo (found);
        if (! ok && s != none)
            shut (s);
        return ok ? s : none;
    }

    bool write (Socket s, const void* data, size_t n)
    {
        const auto* p = static_cast<const char*> (data);
        while (n > 0)
        {
            if (leaving || waitFor (s, true, 3000) <= 0)
                return false;
            const auto done = ::send (s, p, (int) (n > 65536 ? 65536 : n), noSignal);
            if (done <= 0)
                return false;
            p += done;
            n -= (size_t) done;
        }
        return true;
    }
    bool say (Socket s, What w, const void* data, size_t n)
    {
        const Head h { w, {}, (uint32_t) n };
        return write (s, &h, sizeof (h)) && write (s, data, n);
    }
    bool readAll (Socket s, void* data, size_t n)
    {
        auto* p = static_cast<char*> (data);
        while (n > 0)
        {
            if (leaving || waitFor (s, false, 4000) <= 0)
                return false;
            const auto got = ::recv (s, p, (int) (n > 65536 ? 65536 : n), 0);
            if (got <= 0)
                return false;
            p += got;
            n -= (size_t) got;
        }
        return true;
    }

    void run()
    {
        while (! leaving)
        {
            if (const auto s = connect(); s != none)
            {
                Hello h { { 'T', 'O', 'R', 'C', 'H', '-', 'T', 'D' }, version, role };
                if (say (s, hello, &h, sizeof (h)))
                {
                    now = State::connected;
                    if (role == reader)     listen (s);
                    else                    film (s);
                }
                shut (s);
                if (memory != nullptr)
                    (*memory)->alive = 0;
                if (now == State::connected)
                    now = State::waiting;
            }
            for (int i = 0; i < 10 && ! leaving; ++i)
                std::this_thread::sleep_for (std::chrono::milliseconds (100));
        }
    }

    void film (Socket s)
    {
        double told = torchshare::now();
        while (! leaving)
        {
            std::vector<uint8_t> jpeg;
            {
                std::unique_lock<std::mutex> l (lock);
                wake.wait_for (l, std::chrono::milliseconds (200), [this] { return leaving || ! next.empty(); });
                jpeg.swap (next);
            }
            if (! jpeg.empty())
            {
                if (! say (s, picture, jpeg.data(), jpeg.size()))
                    return;
                told = torchshare::now();
            }
            else if (torchshare::now() - told > 1000)
            {
                const Times t { torchshare::now(), 0 };
                if (! say (s, ping, &t, sizeof (t)))
                    return;
                told = torchshare::now();
            }
            if (! hears (s, 0))
                return;
        }
    }

    void listen (Socket s)
    {
        knowsDifference = false;
        bestTrip = 1.0e9;
        for (auto& x : (*memory)->slot)
        {
            x.track.write ({});
            x.heard.write ({});
            x.written = 0;
        }
        (*memory)->hasClock = 0;
        (*memory)->writer = (*memory)->writer.load() + 1;
        {
            const std::lock_guard<std::mutex> l (lock);
            wantedChanged = true;
        }
        double asked = -1.0e9;
        int asks = 0;
        while (! leaving)
        {
            if (const auto t = torchshare::now(); t - asked > (asks < 10 ? 30 : 500))
            {
                asked = t;
                ++asks;
                const Times x { t, 0 };
                if (! say (s, ping, &x, sizeof (x)))
                    return;
            }
            Wants w {};
            bool tell = false;
            {
                const std::lock_guard<std::mutex> l (lock);
                tell = std::exchange (wantedChanged, false);
                w = wanted;
            }
            if ((tell && ! say (s, wants, &w, sizeof (w))) || ! hears (s, 20))
                return;
        }
    }

    /** Whatever has come. False: the line is broken. */
    bool hears (Socket s, int patience)
    {
        for (int i = 0; i < 200; ++i)
        {
            const int r = waitFor (s, false, i == 0 ? patience : 0);
            if (r < 0)
                return false;
            if (r == 0)
                return true;
            Head h {};
            if (! readAll (s, &h, sizeof (h)) || h.size > largest)
                return false;
            body.resize (h.size);
            if (! readAll (s, body.data(), h.size))
                return false;
            if (h.what == refused)
            {
                now = State::refused;
                return false;
            }
            take ((What) h.what);
        }
        return true;
    }

    std::vector<char> body;
    template <typename T> bool as (T& t) const
    {
        if (body.size() < sizeof (T))
            return false;
        std::memcpy (&t, body.data(), sizeof (T));
        return true;
    }

    void take (What what)
    {
        const auto t = torchshare::now();
        if (what == ping)
        {
            // the quickest answers say best what time it is there. They grow old, as no two clocks run alike
            Times x {};
            if (! as (x))
                return;
            const auto trip = t - x.asked, d = x.asked + trip / 2 - x.here;
            if (! knowsDifference || trip <= bestTrip + 0.2 || t - bestAt > 10000)
            {
                difference = ! knowsDifference || std::fabs (d - difference) > 20 ? d : difference + (d - difference) * 0.2;
                bestTrip = trip;
                bestAt = t;
                knowsDifference = true;
            }
            return;
        }
        if (memory == nullptr || ! knowsDifference)
            return;
        auto& m = **memory;
        m.alive = t;
        if (what == track)
        {
            TrackHead x {};
            if (as (x) && x.slot >= 0 && x.slot < torchshare::maxSlots)
                m.slot[x.slot].track.write (x.track);
        }
        else if (what == clock)
        {
            ClockHead x {};
            if (as (x))
            {
                x.clock.at += difference;
                m.clock.write (x.clock);
                m.hasClock = x.has;
            }
        }
        else if (what == audio)
        {
            AudioHead x {};
            if (! as (x) || x.slot < 0 || x.slot >= torchshare::maxSlots || x.samples < 1 || x.samples > torchshare::ringSize / 2
                || (x.silent == 0 && body.size() < sizeof (x) + (size_t) x.samples * 2 * sizeof (float)))
                return;
            auto& s = m.slot[x.slot];
            for (int c = 0; c < 2; ++c)
            {
                const auto* from = body.data() + sizeof (x) + (size_t) c * (size_t) x.samples * sizeof (float);
                for (int i = 0; i < x.samples; ++i)
                {
                    float v = 0;
                    if (x.silent == 0)
                        std::memcpy (&v, from + (size_t) i * sizeof (float), sizeof (float));
                    s.ring[c][(x.first + (uint64_t) i) & (torchshare::ringSize - 1)] = v;
                }
            }
            s.written.store (x.first + (uint64_t) x.samples, std::memory_order_release);
            s.heard.write ({ x.first, x.due + difference, x.rate });
        }
        else if (what == event)
        {
            EventHead x {};
            if (! as (x))
                return;
            const auto at = m.events.load (std::memory_order_relaxed);
            auto& e = m.event[at % (uint64_t) torchshare::numEvents];
            e.number.store (0, std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_release);
            e.due = x.due + difference;
            e.slot = x.slot;
            std::memcpy (e.bytes, x.bytes, 4);
            e.number.store (at + 1, std::memory_order_release);
            m.events.store (at + 1, std::memory_order_release);
        }
    }
};
} // namespace torchnet
