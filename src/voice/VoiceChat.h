#pragma once
#include "Cleaner.h"
#include "DeviceGuard.h"
#include "Rate.h"
#include "SteadyDevice.h"
#include "VoiceLink.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>

namespace nd
{
/** Connects a VoiceLink to a sound card.

    It has a device manager of its own, separate from the DAW's. So the DAW can run on
    ASIO while the chat uses the laptop microphone through Windows Audio.
*/
class VoiceChat : private juce::AudioIODeviceCallback, private juce::ChangeListener
{
public:
    VoiceChat (ServerAddress, juce::String userName);
    ~VoiceChat() override;

    /** Joins. Opens the device from saved settings, or the system's default one. Returns an error text or nothing.
        "me" is my number in the session. */
    juce::String start (const juce::XmlElement* savedDevice, int me = 0);
    /** My number is another one after the connection has come back. */
    void renumber (int me);
    void stop();
    bool isRunning() const                      { return link != nullptr; }

    /** Opens the device without joining, for whoever needs it. Every open() needs its close(). */
    juce::String open (const juce::XmlElement* savedDevice);
    void close();
    bool isOpen() const                         { return users > 0; }

    /** Keeps what comes from the microphone, for the speech recognition. The others in the chat don't hear it.
        The device has to be open. */
    void beginListening();
    /** Mono at 48 kHz, at most "longest" seconds. */
    std::vector<float> endListening();
    bool isListening() const                    { return listening; }
    /** Loudest moment since the last call, 0..1. */
    float takeLoudness()                        { return loudness.exchange (0.0f); }
    static constexpr int longest = 60;

    juce::AudioDeviceManager& devices()         { return deviceManager; }
    /** The chosen devices that are not there. They are waited for and never replaced: call watch() about once a second. */
    juce::StringArray missingDevices() const    { return steady.missing(); }
    void watch()                                { steady.check (true); }
    /** What to save, or nothing. */
    std::unique_ptr<juce::XmlElement> chosenDevices() const     { return steady.chosen(); }
    VoiceLink* getLink()                        { return link.get(); }
    /** What happens to my voice before the others hear it. */
    VoiceCleaner cleaner;

private:
    const ServerAddress address;
    const juce::String name;
    int number = 0;
    DeviceGuard::Manager deviceManager;
    SteadyDevice steady { deviceManager, 1, 2 };
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { steady.check (false); }
    std::unique_ptr<VoiceLink> link;

    // resampling between the device's rate and 48 kHz
    double deviceRate = 48000;
    RateChanger toNetwork, fromNetwork;
    std::vector<float> mono, converted;

    int users = 0;
    std::vector<float> heard;
    std::atomic<int> numHeard { 0 };
    std::atomic<bool> listening { false };
    std::atomic<float> loudness { 0.0f };
    /** Exchanges the link while the device may be running. */
    void setLink (std::unique_ptr<VoiceLink>);
    void take (float* samples, int);

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
};
} // namespace nd
