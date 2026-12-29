#pragma once
#include "../core/Tempo.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <functional>

namespace nd
{
/** Leads one machine outside: 24 ticks for each quarter note, and where to begin. Nothing is sent while the song stands. */
class ClockOut
{
public:
    using Send = std::function<void (const juce::MidiMessage&, double due)>;

    /** On the audio thread, for one piece after the other. "due": monotonicMs() when its beginning is heard.
        "offset" ms later, or earlier if it is negative. */
    void block (const TempoMap&, double seconds, double length, bool playing, double due, double offset, const Send&);
    /** Tells the machine to stop, if it runs. */
    void stop (double due, const Send&);

private:
    bool running = false, waits = false;        ///< waits: for the sixteenth where it begins
    double expected = 0;                        ///< seconds
    juce::int64 next = 0;                       ///< tick
};
} // namespace nd
