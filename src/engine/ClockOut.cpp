#include "ClockOut.h"

namespace nd
{
void ClockOut::stop (double due, const Send& send)
{
    if (std::exchange (running, false) && ! waits)
        send (juce::MidiMessage::midiStop(), due);
    waits = false;
}

void ClockOut::block (const TempoMap& tempo, double seconds, double length, bool playing, double due, double offset, const Send& send)
{
    if (! playing)
        return stop (due, send);
    if (offset < 0)
        seconds -= offset / 1000;           // it is told what comes a little later in the song
    else
        due += offset;

    if (! running || std::abs (seconds - expected) > 0.002)
    {
        stop (due, send);
        running = waits = true;
        // a place can only be told in sixteenths
        next = 6 * (juce::int64) std::ceil (tempo.beatAt (juce::jmax (0.0, seconds)) * 4 - 1.0e-6);
    }
    expected = seconds + length;
    for (;; ++next)
    {
        const auto at = tempo.secondsAt ((double) next / 24);
        if (at >= expected - 1.0e-9)
            return;
        const auto when = due + 1000 * juce::jmax (0.0, at - seconds);
        if (std::exchange (waits, false))
        {
            const auto place = (int) juce::jmin ((juce::int64) 0x3fff, next / 6);
            if (place > 0)
                send (juce::MidiMessage::songPositionPointer (place), when);
            send (place > 0 ? juce::MidiMessage::midiContinue() : juce::MidiMessage::midiStart(), when);
        }
        send (juce::MidiMessage::midiClock(), when);
    }
}
} // namespace nd
