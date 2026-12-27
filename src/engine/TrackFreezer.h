#pragma once
#include "EngineBridge.h"
#include "PluginLibrary.h"

namespace nd
{
/** Renders one track with its plugins while the person goes on working.

    It has an engine and plugins of its own, so nothing that is playing notices it.
*/
class TrackFreezer : private juce::Thread, private juce::Timer
{
public:
    /** Starts at once. "done" comes later on the message thread, with the file or, if it failed, without.
        The file belongs to whoever gets it. The document is one from freeze::only(). */
    TrackFreezer (const Document&, double sampleRate, const PluginLibrary*,
                  std::function<juce::File (const String&)> fileFor, std::function<void (juce::File)> done);
    ~TrackFreezer() override;

    float getProgress() const;

private:
    EngineBridge engine;
    const juce::File target;
    const double seconds, rate;
    const std::function<void (juce::File)> done;
    std::unique_ptr<EngineBridge::Rendering> rendering;

    void run() override;
    void timerCallback() override;
};
} // namespace nd
