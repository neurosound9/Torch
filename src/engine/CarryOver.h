#pragma once
#include "../core/ProjectImport.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace nd
{
/** Settings of a VST2 for the VST3 of the same plugin.

    There is no rule for it. Most plugins read the old block as it is, some want it in the envelope that Steinberg describes
    or after its length, and knobs can be turned one by one. So the VST3 is opened, asked what its own settings look like, and gets
    the old ones in the forms that come into question until something in it changes. That happens in a second, invisible copy of
    the program: a plugin that crashes on it takes nothing down.
    Without old settings, the plugin is only asked for its knobs.
*/
class CarryOver
{
public:
    struct Order
    {
        juce::PluginDescription plugin;
        ImportedProject::Vst2State old;
        juce::MemoryBlock state;                ///< for the VST3 afterwards. Empty: it did not take them
        std::vector<ImportedProject::Plugin::Knob> knobs;       ///< all that the VST3 has, to find the ones that are automated
    };
    /** Both are called on the message thread. */
    CarryOver (std::vector<Order>, std::function<void (int done, int all)> onProgress, std::function<void (std::vector<Order>&)> onDone);
    ~CarryOver();

    /** What the second copy does. False: it was started for something else. */
    static bool runHelper (const juce::StringArray& args);

    /** Whether the plugin took them. */
    static bool give (juce::AudioPluginInstance&, const ImportedProject::Vst2State&);
    /** The envelope: what a VST3 finds in its settings if it takes the place of a VST2. */
    static juce::MemoryBlock envelope (const juce::MemoryBlock& block, int id, const juce::MemoryBlock& example);

private:
    std::vector<Order> orders;
    std::vector<std::vector<size_t>> groups;    ///< one plugin each
    std::atomic<int> next { 0 }, done { 0 }, busy { 0 };
    std::atomic<bool> stop { false };
    std::shared_ptr<CarryOver*> self;
    std::function<void (int, int)> onProgress;
    std::function<void (std::vector<Order>&)> onDone;
    std::vector<std::thread> workers;

    void work();
    void serve (std::vector<size_t>);
};
} // namespace nd
