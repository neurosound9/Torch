// MIT License, see LICENSE.txt. Used by TORCH, which writes, and by its plugin for TouchDesigner, which reads.
#pragma once
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#else
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

/** One TORCH shows what it plays to other programs on the same computer. */
namespace torchshare
{
/** Goes up with every change of what lies below. It is part of the name, so different ones never meet. */
constexpr int version = 1;

/** ms, the same for all programs on this computer. */
inline double now()
{
    return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count();
}

constexpr int maxSlots = 65, ringSize = 65536, numEvents = 8192;

/** Written by one thread and read by others, who notice if it changed meanwhile. */
template <typename T>
struct Guarded
{
    void write (const T& v)
    {
        const auto s = turn.load (std::memory_order_relaxed);
        turn.store (s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        std::memcpy (&value, &v, sizeof (T));
        turn.store (s + 2, std::memory_order_release);
    }
    bool read (T& out) const
    {
        for (int i = 0; i < 100; ++i)
        {
            const auto s = turn.load (std::memory_order_acquire);
            if ((s & 1) != 0)
                continue;
            std::memcpy (&out, &value, sizeof (T));
            std::atomic_thread_fence (std::memory_order_acquire);
            if (turn.load (std::memory_order_relaxed) == s)
                return true;
        }
        return false;
    }

private:
    std::atomic<uint32_t> turn;
    T value;
};

struct Clock
{
    double at;                  ///< now() at this moment of the song
    double beat, seconds, bpm;  ///< beat: quarter notes since the beginning
    double bar, barBeat;        ///< the number of the bar, from 1, and where it began
    int32_t playing, recording, numerator, denominator;
};

enum Kind { audio = 0, midi = 1, bus = 2, master = 3 };

struct Track
{
    int32_t used, order, kind, hasSound, hasNotes;
    char name[128];             ///< UTF-8
    int32_t hasMixer;
    float volume, pan;          ///< dB, -1 to 1
    int32_t mute, solo, armed;
};

/** When a sample is heard. */
struct Heard { uint64_t sample; double due, rate; };

struct Slot
{
    Guarded<Track> track;
    Guarded<Heard> heard;
    std::atomic<uint64_t> written;      ///< samples since the beginning
    float ring[2][ringSize];
};

struct Event
{
    std::atomic<uint64_t> number;       ///< from 1. Written last
    double due;
    int32_t slot;
    uint8_t bytes[4];
};

struct Memory
{
    std::atomic<uint64_t> writer;       ///< which TORCH
    std::atomic<double> alive;          ///< now(), several times a second
    std::atomic<int32_t> hasClock;
    Guarded<Clock> clock;
    std::atomic<uint64_t> events;       ///< written so far
    Event event[numEvents];
    Slot slot[maxSlots];
};
static_assert (std::atomic<uint64_t>::is_always_lock_free && std::atomic<double>::is_always_lock_free, "it is shared between programs");

/** The memory itself. It begins with zeros. */
class Mapping
{
public:
    static std::unique_ptr<Mapping> open (bool create, const std::string& suffix = {})
    {
        std::unique_ptr<Mapping> m (new Mapping());
        const auto name = "torch-show-" + std::to_string (version) + suffix;
       #if defined (_WIN32)
        const auto full = "Local\\" + name;
        m->handle = create ? CreateFileMappingA (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, (DWORD) sizeof (Memory), full.c_str())
                           : OpenFileMappingA (FILE_MAP_READ, FALSE, full.c_str());
        if (m->handle == nullptr)
            return {};
        m->memory = static_cast<Memory*> (MapViewOfFile (m->handle, create ? FILE_MAP_ALL_ACCESS : FILE_MAP_READ, 0, 0, sizeof (Memory)));
       #else
        const auto full = "/" + name;
        const int file = shm_open (full.c_str(), create ? O_RDWR | O_CREAT : O_RDONLY, 0600);
        if (file < 0)
            return {};
        struct stat info {};
        if (create && (fstat (file, &info) != 0 || (info.st_size == 0 && ftruncate (file, sizeof (Memory)) != 0)))
        {
            ::close (file);
            return {};
        }
        if (fstat (file, &info) == 0 && (size_t) info.st_size >= sizeof (Memory))
            if (auto* p = mmap (nullptr, sizeof (Memory), create ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, file, 0); p != MAP_FAILED)
                m->memory = static_cast<Memory*> (p);
        ::close (file);
       #endif
        return m->memory != nullptr ? std::move (m) : nullptr;
    }

    /** Not shared with anybody: for what comes from another computer. */
    static std::shared_ptr<Mapping> own()
    {
        std::shared_ptr<Mapping> m (new Mapping());
        m->mine.reset (new Memory());
        m->memory = m->mine.get();
        return m;
    }

    ~Mapping()
    {
        if (mine != nullptr)
            return;
       #if defined (_WIN32)
        if (memory != nullptr)
            UnmapViewOfFile (memory);
        if (handle != nullptr)
            CloseHandle (handle);
       #else
        if (memory != nullptr)
            munmap (memory, sizeof (Memory));
       #endif
    }
    Mapping (const Mapping&) = delete;
    Mapping& operator= (const Mapping&) = delete;

    Memory& operator*() const       { return *memory; }
    Memory* operator->() const      { return memory; }

private:
    Mapping() = default;
    Memory* memory = nullptr;
    std::unique_ptr<Memory> mine;
   #if defined (_WIN32)
    HANDLE handle = nullptr;
   #endif
};

/** Without a sign for so long it is gone. */
constexpr double goneAfter = 2000;

//==============================================================================
/** The side of the reader. */
class Reader
{
public:
    explicit Reader (std::string nameSuffix = {}) : suffix (std::move (nameSuffix)) {}

    /** Reads this one, which stays: from another computer. nullptr: what TORCH on this computer shows. */
    void use (std::shared_ptr<Mapping> m)
    {
        if (m == given)
            return;
        given = m;
        memory = std::move (m);
        looked = -1.0e9;
        writer = 0;
    }

    /** Looks for TORCH again now and then. False while there is none. */
    bool isThere()
    {
        const auto t = now();
        if (memory == nullptr && t - looked > 500)
        {
            looked = t;
            memory = Mapping::open (false, suffix);
            seen = 0;
        }
        if (memory == nullptr)
            return false;
        if (t - (*memory)->alive.load() > goneAfter)
        {
            // it was closed, or it has crashed. The next one may use a new piece of memory
            if (t - looked > 500 && given == nullptr)
                memory.reset();
            return false;
        }
        if (const auto w = (*memory)->writer.load(); w != writer)
        {
            writer = w;
            seen = (*memory)->events.load();
            for (auto& n : notes)
                n = {};
            for (auto& p : places)
                p = {};
        }
        return true;
    }

    struct Entry { int slot = 0; Track track {}; };
    /** In the order of TORCH, the master last. */
    std::vector<Entry> tracks() const
    {
        std::vector<Entry> out;
        for (int i = 0; i < maxSlots; ++i)
        {
            Entry e { i, {} };
            if ((*memory)->slot[i].track.read (e.track) && e.track.used != 0)
            {
                e.track.name[sizeof (e.track.name) - 1] = 0;
                auto at = out.begin();
                while (at != out.end() && at->track.order <= e.track.order)
                    ++at;
                out.insert (at, e);
            }
        }
        return out;
    }

    /** At this moment. */
    bool clock (Clock& c) const
    {
        if ((*memory)->hasClock.load() == 0 || ! (*memory)->clock.read (c))
            return false;
        if (c.playing != 0)
        {
            const auto s = std::fmin (goneAfter, std::fmax (0.0, now() - c.at)) / 1000;
            c.seconds += s;
            c.beat += s * c.bpm / 60;
            c.at += s * 1000;
        }
        return true;
    }

    /** Of the first slot that has any, or 0. */
    double sampleRate() const
    {
        Heard h;
        for (int i = 0; i < maxSlots; ++i)
            if ((*memory)->slot[i].written.load() > 0 && (*memory)->slot[i].heard.read (h) && h.rate > 0)
                return h.rate;
        return 0;
    }

    /** The next n samples: what is heard about now, "delay" ms later. It goes on without a gap where the last call ended. */
    void sound (int slot, float* left, float* right, int n, double delay)
    {
        for (int i = 0; i < n; ++i)
            left[i] = right[i] = 0;
        auto& s = (*memory)->slot[slot];
        Heard h;
        const auto written = (int64_t) s.written.load (std::memory_order_acquire);
        if (written == 0 || ! s.heard.read (h) || h.rate <= 0)
            return;
        auto& p = places[slot];
        const auto wanted = (double) h.sample + (now() - delay - h.due) * h.rate / 1000 - n;
        if (! p.running || std::fabs (p.next - wanted) > h.rate * 0.08)
        {
            p.next = std::floor (wanted);
            p.off = 0;
        }
        p.running = true;
        // The clock of the sound card and the one of TouchDesigner never run quite alike. Pictures do not come evenly either, so
        // only what stays counts, and then the sound runs a little faster or slower until it fits
        p.off += (wanted - p.next - p.off) * std::fmin (1.0, n / (h.rate * 0.7));
        const auto close = h.rate * 0.004;
        p.correcting = std::fabs (p.off) > (p.correcting ? close / 4 : close);
        const auto speed = 1 + (p.correcting ? std::fmax (-0.005, std::fmin (0.005, p.off / h.rate)) : 0.0);
        const auto at = [&] (int c, int64_t i) { return i < 0 || i >= written || i < written - ringSize + 4096 ? 0.0f : s.ring[c][i & (ringSize - 1)]; };
        for (int i = 0; i < n; ++i)
        {
            const auto place = p.next + i * speed;
            const auto k = (int64_t) std::floor (place);
            const auto f = (float) (place - (double) k);
            for (auto [c, to] : { std::pair<int, float*> (0, left), std::pair<int, float*> (1, right) })
            {
                if (f == 0)
                {
                    to[i] = at (c, k);
                    continue;
                }
                // through four neighbours
                const auto a = at (c, k - 1), b = at (c, k), d = at (c, k + 1), e = at (c, k + 2);
                to[i] = b + 0.5f * f * (d - a + f * (2 * a - 5 * b + 4 * d - e + f * (3 * (b - d) + e - a)));
            }
        }
        p.next += n * speed;
        p.off -= n * (speed - 1);
    }

    struct Keys
    {
        uint8_t velocity[128] {}, controls[128] {};
        int last = 0, lastVelocity = 0, held = 0, bend = 8192, pressure = 0;
    };
    /** What is held now in a slot. Call follow() first. */
    const Keys& keys (int slot) const       { return notes[slot]; }

    /** Every note up to this moment. */
    void follow (double delay)
    {
        const auto until = now() - delay;
        const auto written = (*memory)->events.load (std::memory_order_acquire);
        if (written - seen > (uint64_t) numEvents)
            seen = written - (uint64_t) numEvents;
        for (; seen < written; ++seen)
        {
            const auto& e = (*memory)->event[seen % numEvents];
            const auto number = e.number.load (std::memory_order_acquire);
            if (number < seen + 1)
                return;                         // it is being written
            const auto due = e.due;
            const auto slot = e.slot;
            uint8_t b[4];
            std::memcpy (b, e.bytes, 4);
            std::atomic_thread_fence (std::memory_order_acquire);
            if (e.number.load (std::memory_order_relaxed) != seen + 1)
                continue;                       // it is a newer one already
            if (due > until && due < until + 5000)
                return;
            if (slot >= 0 && slot < maxSlots)
                play (notes[slot], b);
        }
    }

private:
    const std::string suffix;
    std::shared_ptr<Mapping> memory, given;
    double looked = -1.0e9;
    uint64_t writer = 0, seen = 0;
    struct Place { double next = 0, off = 0; bool running = false, correcting = false; };
    Place places[maxSlots];
    Keys notes[maxSlots];

    static void play (Keys& k, const uint8_t* b)
    {
        const int kind = b[0] & 0xf0, one = b[1] & 127, two = b[2] & 127;
        if (kind == 0x90 && two > 0)
        {
            k.held += k.velocity[one] == 0 ? 1 : 0;
            k.velocity[one] = (uint8_t) two;
            k.last = one;
            k.lastVelocity = two;
        }
        else if (kind == 0x80 || kind == 0x90)
        {
            k.held -= k.velocity[one] != 0 ? 1 : 0;
            k.velocity[one] = 0;
        }
        else if (kind == 0xb0 && (one == 120 || one == 123))
        {
            std::memset (k.velocity, 0, sizeof (k.velocity));
            k.held = 0;
        }
        else if (kind == 0xb0)      k.controls[one] = (uint8_t) two;
        else if (kind == 0xd0)      k.pressure = one;
        else if (kind == 0xe0)      k.bend = one | (two << 7);
    }
};
} // namespace torchshare
