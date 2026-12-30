#pragma once
#include "../core/Tempo.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <functional>

namespace nd
{
/** Leads one machine outside: 24 ticks for each quarter note, and where to begin. The ticks go on while the song stands, so that the
    machine knows the tempo before it starts.

    At the beginning of the song it gets Start, and at a bar line its place and Continue. In the middle of a bar it waits for the next
    one: many machines don't read the place and always begin with the first step of their pattern, which is right only there. */
class ClockOut
{
public:
    using Send = std::function<void (const juce::MidiMessage&, double due)>;

    bool sendsClock = true, sendsStart = true;      ///< the ticks; start, stop and the place

    double bar = 4;                 ///< beats
    double until = 1.0e12;          ///< seconds: the end of the loop. What comes after it is not told ahead
    double room = 0;                ///< ms between now and "due": earlier than now is not possible

    /** On the audio thread, for one piece after the other. "due": monotonicMs() when its beginning is heard.
        "offset" ms later, or earlier if it is negative. */
    void block (const TempoMap&, double seconds, double length, bool playing, double due, double offset, const Send&);
    /** Tells the machine to stop, if it runs. */
    void stop (double due, const Send&);

    /** A small step in the song only shifts the ticks. A larger one stops the machine and starts it again in the new place. */
    static constexpr double smallStep = 0.06;       ///< seconds
private:
    bool running = false, waits = false;        ///< waits: for the bar where it begins
    double expected = 0;                        ///< seconds
    juce::int64 next = 0, begins = 0;           ///< ticks
    double last = -1.0e12;                      ///< when the newest one is due
    void tick (double due, const Send&);
};
} // namespace nd
