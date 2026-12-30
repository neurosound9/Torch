#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <deque>

namespace nd
{
/** Understands another machine that leads: MIDI Clock with Start, Stop, Continue and Song Position, or MIDI Timecode.

    What comes over a cable or from another program is never quite even, so the place and the tempo are taken
    from a line through the last seconds. All times are milliseconds of one clock.
*/
class ExternalClock
{
public:
    /** From any thread. "device" tells several inputs apart: the first that says something leads until it falls silent. */
    void feed (int device, const juce::MidiMessage&, double now);
    void reset();

    struct State
    {
        enum class Kind { none, clock, timecode } kind = Kind::none;       ///< none: nothing comes
        bool running = false;
        double bpm = 0;             ///< clock only. 0 while it is not known yet
        double at = 0;              ///< where the other one is now: quarter notes for the clock, seconds for timecode
        int starts = 0;             ///< changes with each start, stop and jump
    };
    State at (double now) const;

    /** What somebody has probably set there: 119.98 is 120. */
    static double tidy (double bpm);

private:
    struct Line { double slope = 0, value = 0; };       ///< per ms, and at the newest point
    static constexpr double silence = 500;              ///< ms after which nothing comes any more
    static constexpr size_t longest = 480;              ///< ticks

    Line line() const;
    void tick (double now);
    void quarterFrame (int piece, int value, double now);
    void timecodeAt (double seconds, double now);
    static double secondsOf (int hours, int minutes, int seconds, int frames, int type);

    mutable juce::CriticalSection lock;
    int leader = -1;
    double lastHeard = -1.0e9;
    State::Kind kind = State::Kind::none;
    bool running = false, ticked = false;       ///< ticked: it sends a clock at all. Some only say start and stop
    int starts = 0;

    std::deque<double> ticks;           ///< when the last ones came
    juce::int64 count = 0;              ///< of the newest tick since the start; -1: the next one is the first
    double startBeat = 0;               ///< where the first one stands
    int strange = 0;

    int pieces[8] {}, nextPiece = 0;
    std::deque<double> offsets;         ///< song time minus clock time, in ms
};
} // namespace nd
