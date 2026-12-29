#include "ShowFeed.h"
#include "../../touchdesigner/TorchShare.h"
#include "../net/Wire.h"

namespace nd
{
int ShowFeed::mostTracks()                  { return torchshare::maxSlots; }

ShowFeed::ShowFeed (const String& s) : suffix (s), me ((juce::uint64) juce::Random::getSystemRandom().nextInt64() | 1), peaks ((size_t) torchshare::maxSlots)
{
    waiting.reserve (4096);
}

ShowFeed::~ShowFeed()                       { setShared (false); }

void ShowFeed::clean()
{
    auto& m = **memory;
    m.hasClock = 0;
    for (auto& s : m.slot)
    {
        s.track.write ({});
        s.heard.write ({});
        s.written = 0;
    }
}

void ShowFeed::setShared (bool on)
{
    if (on == (memory != nullptr))
        return;
    if (! on)
    {
        clean();
        (*memory)->alive = 0;
        std::unique_ptr<torchshare::Mapping> old;
        const juce::SpinLock::ScopedLockType a (lock), b (noteLock);
        old = std::move (memory);
        taken = false;
        return;
    }
    const auto now = torchshare::now();
    if (now - tried < 1000)
        return;
    tried = now;
    auto fresh = torchshare::Mapping::open (true, suffix.toStdString());
    if (fresh == nullptr)
        return;
    taken = (*fresh)->writer.load() != me && now - (*fresh)->alive.load() < torchshare::goneAfter && now >= (*fresh)->alive.load();
    if (taken)
        return;
    {
        const juce::SpinLock::ScopedLockType a (lock), b (noteLock);
        memory = std::move (fresh);
    }
    clean();
    (*memory)->alive = now;
    (*memory)->writer = me;
    shown.clear();              // everything is told anew
}

void ShowFeed::update (const std::vector<Entry>& all, bool mixer, const Clock* clock)
{
    const auto now = torchshare::now();
    if (all != shown || mixer != mixerShown)
    {
        std::map<String, int> next;
        std::vector<bool> used ((size_t) torchshare::maxSlots);
        for (auto& e : all)
            if (const auto s = slots.find (e.id); s != slots.end())
            {
                next[e.id] = s->second;
                used[(size_t) s->second] = true;
            }
        for (auto& e : all)
            if (next.count (e.id) == 0)
                if (const auto free = std::find (used.begin(), used.end(), false); free != used.end())
                {
                    next[e.id] = (int) (free - used.begin());
                    *free = true;
                }
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            slots = next;
        }
        if (memory != nullptr)
        {
            auto& m = **memory;
            for (size_t i = 0; i < used.size(); ++i)
                if (! used[i])
                    m.slot[i].track.write ({});
            for (size_t i = 0; i < all.size(); ++i)
                if (const auto s = next.find (all[i].id); s != next.end())
                {
                    const auto& e = all[i];
                    torchshare::Track t {};
                    t.used = 1;
                    t.order = (int) i;
                    t.kind = e.kind;
                    t.hasSound = e.sound;
                    t.hasNotes = e.notes;
                    t.hasMixer = mixer;
                    e.name.copyToUTF8 (t.name, sizeof (t.name));
                    t.volume = (float) e.volume;
                    t.pan = (float) e.pan;
                    t.mute = e.mute;
                    t.solo = e.solo;
                    t.armed = e.armed;
                    m.slot[s->second].track.write (t);
                }
        }
        shown = all;
        mixerShown = mixer;
    }
    if (memory == nullptr)
        return;
    auto& m = **memory;
    m.alive = now;
    if (clock != nullptr)
    {
        const auto bar = std::floor (juce::jmax (0.0, clock->beat) / clock->beatsInBar() + 1.0e-9);
        m.clock.write ({ now, clock->beat, clock->seconds, clock->bpm, bar + 1, bar * clock->beatsInBar(), clock->playing, clock->recording, clock->numerator, clock->denominator });
    }
    m.hasClock = clock != nullptr;
}

float ShowFeed::takePeak (const String& track)
{
    const juce::SpinLock::ScopedLockType sl (lock);
    const auto s = slots.find (track);
    return s != slots.end() ? std::exchange (peaks[(size_t) s->second], 0.0f) : 0.0f;
}

void ShowFeed::setNotesWanted (bool on)
{
    const juce::SpinLock::ScopedLockType sl (noteLock);
    notesWanted = on;
    if (! on)
        waiting.clear();
}

std::vector<ShowFeed::Note> ShowFeed::takeNotes (double until)
{
    std::vector<Note> out;
    const juce::SpinLock::ScopedLockType sl (noteLock);
    for (auto i = waiting.begin(); i != waiting.end();)
        if (i->due <= until)
        {
            out.push_back (std::move (*i));
            i = waiting.erase (i);
        }
        else
            ++i;
    return out;
}

//============================================================================== the audio threads
void ShowFeed::sound (const String& track, const juce::AudioBuffer<float>& audio, int n, double rate, double due)
{
    const juce::SpinLock::ScopedTryLockType sl (lock);
    if (! sl.isLocked())
        return;
    const auto found = slots.find (track);
    if (found == slots.end())
        return;
    auto& peak = peaks[(size_t) found->second];
    peak = juce::jmax (peak, audio.getMagnitude (0, n));
    if (memory == nullptr)
        return;
    auto& s = (*memory)->slot[found->second];
    const auto at = s.written.load (std::memory_order_relaxed);
    constexpr auto size = (juce::uint64) torchshare::ringSize;
    for (int c = 0; c < 2; ++c)
    {
        const auto* from = audio.getReadPointer (juce::jmin (c, audio.getNumChannels() - 1));
        const auto start = at % size, first = juce::jmin ((juce::uint64) n, size - start);
        std::memcpy (s.ring[c] + start, from, first * sizeof (float));
        std::memcpy (s.ring[c], from + first, ((juce::uint64) n - first) * sizeof (float));
    }
    s.written.store (at + (juce::uint64) n, std::memory_order_release);
    s.heard.write ({ at, due - monotonicMs() + torchshare::now(), rate });
}

void ShowFeed::note (const String& track, const juce::MidiMessage& m, double due)
{
    if (m.getRawDataSize() > 3 || m.getRawDataSize() < 1)
        return;
    int slot = -1;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        if (const auto s = slots.find (track); s != slots.end())
            slot = s->second;
    }
    if (slot < 0)
        return;
    const juce::SpinLock::ScopedLockType sl (noteLock);
    if (notesWanted && waiting.size() < 4096)
        waiting.push_back ({ track, m, due });
    if (memory == nullptr)
        return;
    auto& all = **memory;
    const auto at = all.events.load (std::memory_order_relaxed);
    auto& e = all.event[at % (juce::uint64) torchshare::numEvents];
    e.number.store (0, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);
    e.due = due - monotonicMs() + torchshare::now();
    e.slot = slot;
    std::memset (e.bytes, 0, 4);
    std::memcpy (e.bytes, m.getRawData(), (size_t) m.getRawDataSize());
    e.number.store (at + 1, std::memory_order_release);
    all.events.store (at + 1, std::memory_order_release);
}
} // namespace nd
