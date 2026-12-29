#include "MidiOuts.h"
#include "../net/Wire.h"

namespace nd
{
MidiOuts::MidiOuts() : juce::Thread ("Torch MIDI out")
{
    events.resize ((size_t) fifo.getTotalSize());
    startThread (juce::Thread::Priority::highest);
}

MidiOuts::~MidiOuts()
{
    silence();
    for (int i = 0; i < 50 && shouldBeSilent; ++i)
        juce::Thread::sleep (2);
    signalThreadShouldExit();
    some.signal();
    stopThread (2000);
}

int MidiOuts::open (const juce::String& id)
{
    const juce::ScopedLock l (lock);
    for (size_t i = 0; i < devices.size(); ++i)
        if (devices[i]->id == id)
        {
            if (devices[i]->out == nullptr && onSend == nullptr)
                devices[i]->out = juce::MidiOutput::openDevice (id);        // it may have been switched on meanwhile
            return devices[i]->out != nullptr || onSend != nullptr ? (int) i : -1;
        }
    auto d = std::make_unique<Device>();
    d->id = id;
    if (const auto p = passes.find (id); p != passes.end())
        d->passes = p->second;
    if (onSend == nullptr)
        d->out = juce::MidiOutput::openDevice (id);
    const bool here = d->out != nullptr || onSend != nullptr;
    devices.push_back (std::move (d));
    return here ? (int) devices.size() - 1 : -1;
}

void MidiOuts::push (int device, const juce::MidiMessage& m, double due)
{
    if (device < 0 || m.getRawDataSize() > 3)
        return;
    const juce::SpinLock::ScopedLockType l (pushing);
    const auto w = fifo.write (1);
    if (w.blockSize1 + w.blockSize2 == 0)
        return;
    auto& e = events[(size_t) (w.blockSize1 > 0 ? w.startIndex1 : w.startIndex2)];
    e.due = due;
    e.device = device;
    e.size = (juce::uint8) m.getRawDataSize();
    std::copy_n (m.getRawData(), e.size, e.bytes);
    some.signal();
}

void MidiOuts::setPasses (std::map<juce::String, int> all)
{
    const juce::ScopedLock l (lock);
    passes = std::move (all);
    for (auto& d : devices)
    {
        const auto p = passes.find (d->id);
        const int now = p != passes.end() ? p->second : (int) MidiRules::everything;
        for (auto& m : d->held.leadingTo ({}))
            if (! MidiRules::lets (now, m))
                send (*d, m);
        d->passes = now;
    }
}

void MidiOuts::silence()
{
    shouldBeSilent = true;
    some.signal();
}

void MidiOuts::send (Device& d, const juce::MidiMessage& m)
{
    if (! MidiRules::lets (d.passes, m))
        return;
    d.held.follow (m);
    if (onSend != nullptr)      onSend (d.id, m, monotonicMs());
    else if (d.out != nullptr)  d.out->sendMessageNow (m);
}

void MidiOuts::run()
{
    while (! threadShouldExit())
    {
        if (shouldBeSilent.exchange (false))
        {
            {
                const auto r = fifo.read (fifo.getNumReady());
                r.forEach ([&] (int i) { waiting.push_back (events[(size_t) i]); });
            }
            // a machine that follows the clock still has to hear that it stops
            std::erase_if (waiting, [] (auto& e) { return e.bytes[0] < 0xf0 || e.bytes[0] == 0xf8; });
            const juce::ScopedLock l (lock);
            for (auto& d : devices)
                for (auto& m : d->held.leadingTo ({}))
                    send (*d, m);
        }
        {
            const auto r = fifo.read (fifo.getNumReady());
            r.forEach ([&] (int i) { waiting.push_back (events[(size_t) i]); });
        }
        // what is due at the same time keeps its order
        std::stable_sort (waiting.begin(), waiting.end(), [] (auto& a, auto& b) { return a.due < b.due; });
        const auto now = monotonicMs();
        size_t n = 0;
        {
            const juce::ScopedLock l (lock);
            for (; n < waiting.size() && waiting[n].due <= now + 0.3; ++n)
                send (*devices[(size_t) waiting[n].device], juce::MidiMessage (waiting[n].bytes, waiting[n].size));
        }
        waiting.erase (waiting.begin(), waiting.begin() + (std::ptrdiff_t) n);
        some.wait (waiting.empty() ? 100 : 1);
    }
}
} // namespace nd
