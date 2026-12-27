#pragma once
#include "EngineBridge.h"
#include "Finish.h"

namespace nd
{
/** Renders the mix, single tracks or buses into files, one after the other, with the engine that plays the project.
    While it exists nothing else may be done with that engine, and nothing is heard. */
class RenderJob : private juce::Thread, private juce::Timer
{
public:
    struct Item
    {
        String track;                       ///< empty: the mix with the master
        String name;
        juce::File file;
    };
    struct Order
    {
        std::vector<Item> items;
        double from = 0, to = 0;            ///< seconds
        bool tail = true;                   ///< goes on until everything has faded away
        bool plugins = true;                ///< without them only the instruments play on, or MIDI tracks would be silent
        double sampleRate = 48000;
        finish::Settings finish;
    };
    struct Outcome : finish::Result
    {
        String name;
        juce::File file;
    };

    /** Starts at once. "done" comes on the message thread, and may delete this object. It does not come if this is deleted before. */
    RenderJob (EngineBridge&, const Document&, Order, std::function<void (const std::vector<Outcome>&)> done);
    ~RenderJob() override;

    float getProgress() const;              ///< of everything, 0 to 1
    String getName() const                  { return order.items[current].name; }
    size_t getIndex() const                 { return current; }

private:
    EngineBridge& engine;
    const Order order;
    const Document document;
    const std::function<void (const std::vector<Outcome>&)> done;
    std::vector<Outcome> outcomes;
    size_t current = 0;
    juce::File raw;
    std::unique_ptr<EngineBridge::Rendering> rendering;
    std::atomic<bool> finishing { false };
    std::atomic<double> finished { 0 };

    void begin();
    void run() override;
    void timerCallback() override;
};
} // namespace nd
