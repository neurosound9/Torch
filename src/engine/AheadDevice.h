#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <atomic>
#include <functional>
#include <memory>

namespace nd
{
/** Lets the engine work a little ahead of the sound card. Heavy plugins do not take equally long for every block, and
    a single late one is heard as a crackle. With a stock of finished sound only the average has to be fast enough.

    It sits between a sound card and juce::AudioDeviceManager, which takes it for the sound card itself. Whoever plays
    or sings along needs to be heard at once: then the stock is used up and the sound card asks the engine directly. */
class Ahead
{
public:
    /** What the engine did in the block that it has just made. */
    struct Place { double time = 0; bool playing = false; };

    Ahead();
    ~Ahead();

    /** All sound cards of this computer, wrapped. */
    void addDeviceTypes (juce::AudioDeviceManager&);
    /** One kind of them. The object has to live longer than that. */
    std::unique_ptr<juce::AudioIODeviceType> wrap (std::unique_ptr<juce::AudioIODeviceType>);

    /** Seconds of sound to have in stock, 0 for none. From any thread. */
    void setStock (double seconds);
    double getStock() const                             { return stock; }

    /** Half speed, as with a tape: twice as long and an octave lower. Only with a stock, and it counts from the
        next block that the engine makes. */
    void setHalf (bool on)                              { half = on; }

    /** From the audio thread, once per block: where the engine is. */
    void setPlace (Place p, double length = 0)          { madeTime = p.time; madePlaying = p.playing; madeLength = length; }

    /** Where the engine was at the end of the block before, in the song. */
    double madeUpTo() const                             { return madePlaying ? madeTime.load() + madeLength.load() : madeTime.load(); }

    /** Say this before the engine starts, stops or jumps: what is in stock from before will not be played any more. */
    void willJump();

    /** What is heard now. False while that is not known; then the engine itself is right. */
    bool heard (Place&) const;

    /** On the audio thread, around every block that the engine makes. "in" is what the sound card records; it is nullptr while
        sound is made ahead. "early": how many seconds later the block will be heard. A sound card may be running already, so
        set both and then say ready(). */
    std::function<void (const float* const* in, int numIn, int numSamples, double rate, double early)> onBlock;
    /** "out" is what will be heard. Something can be added to it. */
    std::function<void (float* const* out, int numOut, int numSamples, double rate)> onBlockDone;

    void ready()                                        { called = true; }

    /** How often the sound card had to be given silence because nothing was ready. */
    int getDropouts() const                             { return dropouts; }

private:
    struct Device;
    struct Type;

    std::atomic<double> stock { 0 }, madeTime { 0 }, madeLength { 0 }, heardTime { 0 };
    std::atomic<bool> madePlaying { false }, heardPlaying { false }, knowsPlace { false }, half { false };
    std::atomic<double> jumpUntil { 0 };
    std::atomic<int> dropouts { 0 };
    std::atomic<bool> called { false };          ///< onBlock and onBlockDone are there
};
} // namespace nd
