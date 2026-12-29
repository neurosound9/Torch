#pragma once
#include "../core/LiveKeys.h"
#include "../core/MidiRules.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

namespace nd
{
/** Plays notes on synthesizers outside, at the moment when the sound that belongs to them leaves the sound card.
    The audio threads only put them into a queue; a thread of its own sends them. */
class MidiOuts : private juce::Thread
{
public:
    MidiOuts();
    ~MidiOuts() override;

    static juce::Array<juce::MidiDeviceInfo> available()        { return juce::MidiOutput::getAvailableDevices(); }

    /** The number to use in push(), -1 if it cannot be opened. It stays open. Not on an audio thread. */
    int open (const juce::String& device);
    /** On an audio thread. "due" is monotonicMs(). Only messages of up to three bytes. */
    void push (int device, const juce::MidiMessage&, double due);
    /** What is still waiting will not be played, and what sounds is let go. */
    void silence();

    /** What may go to a device: MidiRules::Kind. What sounds of the rest is let go. Not on an audio thread. */
    void setPasses (std::map<juce::String, int>);

    /** For tests: takes the place of the real ones. */
    std::function<void (const juce::String& device, const juce::MidiMessage&, double now)> onSend;

private:
    struct Event
    {
        double due = 0;
        int device = 0;
        juce::uint8 bytes[3] {}, size = 0;
    };
    struct Device
    {
        juce::String id;
        std::unique_ptr<juce::MidiOutput> out;
        playing::Held held;
        int passes = MidiRules::everything;
    };
    juce::SpinLock pushing;                     // the audio threads among themselves
    juce::AbstractFifo fifo { 8192 };
    std::vector<Event> events;
    juce::WaitableEvent some;
    std::atomic<bool> shouldBeSilent { false };
    juce::CriticalSection lock;                 // devices
    std::vector<std::unique_ptr<Device>> devices;
    std::map<juce::String, int> passes;
    std::vector<Event> waiting;                 // sending thread only

    void run() override;
    void send (Device&, const juce::MidiMessage&);
};
} // namespace nd
