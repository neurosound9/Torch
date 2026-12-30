#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace nd
{
/** Keeps drivers that hang or crash away from TORCH.

    Before the device of the voice chat is opened for the first time, a second copy of this program tries it: if that one hangs or
    crashes, nothing happens here, and the device is left out from then on. The DAW's own sound card is not tried that way, as many
    ASIO drivers only serve one program. Instead a note is written down before every opening and taken away afterwards. If it is
    still there at the next start, that device took the program with it, and it is left out as well.

    What was left out stays so until the person says retry(). */
class DeviceGuard
{
public:
    /** The one of this program. */
    static DeviceGuard& get();

    struct Device
    {
        juce::String type, name;                ///< without a name: this whole kind of devices, even listing them does not end
        bool operator< (const Device& o) const  { return std::tie (type, name) < std::tie (o.type, o.name); }
    };
    /** What is opened together. */
    struct Pair
    {
        juce::String type, out, in;
        bool isEmpty() const                    { return out.isEmpty() && in.isEmpty(); }
        bool operator< (const Pair& o) const    { return std::tie (type, out, in) < std::tie (o.type, o.out, o.in); }
    };

    /** Where it is remembered. Returns what has been left out since the last time, to tell the person. */
    std::vector<Device> remember (const juce::File&);
    std::set<Device> leftOut() const;
    bool isLeftOut (const Pair&) const;
    void retry();
    static constexpr const char* error = "driver error";

    /** Tries a device in a second copy of the program, on a thread of its own. Without names it is the one that the system would take.
        Calls back on the message thread, with false if a driver had to be left out. */
    void check (Pair, std::function<void (bool)> done);
    /** The same, and waits for it. */
    bool checkNow (Pair);
    /** In the second copy: tries what the arguments say. False if they are about something else. */
    static bool runHelper (const juce::StringArray& args);
    static constexpr const char* option = "--try-device";
    /** Further kinds of devices for that copy. For the tests. */
    static std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)> more;
    static int patience;                        ///< ms

    /** The same kind of devices, guarded. "tried": in a second copy first. */
    static std::unique_ptr<juce::AudioIODeviceType> wrap (std::unique_ptr<juce::AudioIODeviceType>, bool tried);

    /** A manager whose devices are all tried first. */
    struct Manager : juce::AudioDeviceManager
    {
        void createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>&) override;
    };

private:
    struct WrappedDevice;
    struct WrappedType;
    enum class Outcome { fine, broken };
    static Outcome run (Pair&);
    void leaveOut (const Device&);
    void begin (const Pair&);
    void end();
    void write() const;

    juce::CriticalSection lock;
    juce::File file;
    std::set<Device> out;
    std::set<Pair> good;                        ///< since the program was started
    Pair opening;
    bool isOpening = false;
};
} // namespace nd
