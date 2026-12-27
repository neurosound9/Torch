#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>

namespace nd
{
/** Keeps an AudioDeviceManager on the devices that were chosen.

    By itself the manager takes the system's default device as soon as the list of devices changes and the chosen one
    is not in it for a moment, and it never comes back. Here nothing is replaced: what is missing stays silent, the other
    half (microphone or loudspeaker) goes on, and as soon as the device is there again it is used again. */
class SteadyDevice
{
public:
    SteadyDevice (juce::AudioDeviceManager& m, int inputs, int outputs) : manager (m), numIn (inputs), numOut (outputs) {}

    /** Without saved settings the default devices are taken, and kept from then on. Returns an error or nothing. */
    juce::String open (const juce::XmlElement* saved);
    void close();

    /** Call it after every change of the manager, and now and then. "look": also search for devices that have come back. */
    void check (bool look);
    /** False while something else than what was chosen may be running: then nothing should be played or recorded. */
    bool isRight() const                                    { return right; }
    void doubt()                                            { right = false; }
    /** The chosen devices that are not there, or cannot be opened. Empty: all is well. */
    juce::StringArray missing() const;
    /** What to save. Nothing if nobody has chosen anything. */
    std::unique_ptr<juce::XmlElement> chosen() const;

private:
    struct Names
    {
        juce::String type, in, out;
        bool operator== (const Names&) const = default;
    };
    juce::AudioDeviceManager& manager;
    const int numIn, numOut;
    std::unique_ptr<juce::XmlElement> settings;
    Names wanted, away;
    juce::String applied;                   ///< what the manager was told last by this class
    bool isOpen = false, byUser = false;
    int stalled = 0;
    std::atomic<bool> right { false };

    static Names namesIn (const juce::XmlElement&);
    juce::String told() const;
    bool isHere (const juce::String& name, bool input) const;
    juce::String apply (const Names&);
};
} // namespace nd
