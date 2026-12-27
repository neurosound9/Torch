#pragma once
#include <juce_core/juce_core.h>
#include <deque>

namespace nd
{
/** The pictures of a video that are on their way, each answered with "got". If the answers come later than usual, the line is getting full,
    and that has to be noticed long before the voices do. */
class InFlight
{
public:
    void sent (juce::uint32 number, double now)     { waiting.push_back ({ number, now }); }
    void got (juce::uint32 number, double now)
    {
        while (! waiting.empty() && (juce::int32) (number - waiting.front().first) >= 0)
        {
            const auto took = now - waiting.front().second;
            quickest = juce::jmin (took, quickest * 1.002 + 0.05);          // the way itself may become longer too
            slow = slow || took - quickest > 250;
            waiting.pop_front();
        }
    }
    bool isEmpty() const                            { return waiting.empty(); }
    /** Whether an answer came late since the last time. */
    bool takeSlow()                                 { return std::exchange (slow, false); }
    /** Nothing more should be added now. */
    bool isFull (double now) const                  { return waiting.size() >= 40 || (! waiting.empty() && now - waiting.front().second - juce::jmin (quickest, 1000.0) > 700); }

private:
    std::deque<std::pair<juce::uint32, double>> waiting;
    double quickest = 1000;
    bool slow = false;
};
} // namespace nd
