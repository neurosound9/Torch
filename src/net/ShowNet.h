#pragma once
#include "../video/VideoSource.h"
#include "Wire.h"
#include <atomic>
#include <mutex>

namespace nd
{
constexpr int showPort = 47802;

/** Where the plugins of TouchDesigner connect, see touchdesigner/TorchNet.h: those on other computers get what lies in the shared
    memory of this one, and pictures come in from everywhere. */
class ShowNet
{
public:
    /** "suffix": of the shared memory, for the tests. */
    explicit ShowNet (const juce::String& suffix = {}, int port = showPort);
    ~ShowNet();

    /** Everybody in the network, or only programs on this computer. */
    void set (bool on, bool network);
    bool isOn() const                       { return state->listening; }
    /** Another program has the port. */
    bool isTaken() const                    { return state->taken; }
    int getReaders() const                  { return state->readers; }
    int getCameras() const                  { return state->cameras; }
    /** When the last picture came, monotonicMs(), or far in the past. */
    double lastPicture() const              { return state->pictureAt; }
    /** What comes from TouchDesigner, for the video chat. It outlives this. */
    std::unique_ptr<VideoSource> picture() const;

    /** The addresses of this computer in the network, for people. */
    static juce::StringArray addresses();

private:
    struct State
    {
        std::atomic<bool> listening { false }, taken { false };
        std::atomic<int> readers { 0 }, cameras { 0 };
        std::atomic<double> pictureAt { -1.0e12 };
        std::mutex lock;
        juce::MemoryBlock jpeg;
        juce::uint64 number = 0;            ///< pictures so far
    };
    struct Guest;
    struct Door;
    struct Source;
    const juce::String suffix;
    const int port;
    const std::shared_ptr<State> state;
    std::unique_ptr<Door> door;
    bool open = false, wide = false;
};
} // namespace nd
