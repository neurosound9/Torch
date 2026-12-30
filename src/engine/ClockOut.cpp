#include "ClockOut.h"

namespace nd
{
void ClockOut::tick (double due, const Send& send)
{
    last = due;
    if (sendsClock)
        send (juce::MidiMessage::midiClock(), due);
}

void ClockOut::stop (double due, const Send& send)
{
    if (std::exchange (running, false) && ! waits && sendsStart)
        send (juce::MidiMessage::midiStop(), due);
    waits = false;
}

void ClockOut::block (const TempoMap& tempo, double seconds, double length, bool playing, double due, double offset, const Send& send)
{
    const auto earliest = due - juce::jmax (0.0, room);
    if (! playing)
    {
        due = juce::jmax (earliest, due + offset);
        stop (juce::jmax (due, last), send);
        const auto step = 2500 / juce::jmax (1.0, tempo.bpmAt (tempo.beatAt (juce::jmax (0.0, seconds))));
        auto when = last + step;
        if (when < due - step || when > due + 1000)
            when = due;
        for (; when < due + length * 1000 - 1.0e-6; when += step)
            tick (when, send);
        return;
    }

    // earlier than the song: it is told what comes a little later in it
    const auto ahead = juce::jmax (0.0, -offset / 1000);
    const auto dueAt = [&] (double at) { return juce::jmax (earliest, due + offset + 1000 * (at - seconds)); };
    if (! running || std::abs (seconds - expected) > smallStep)
    {
        stop (juce::jmax (last, dueAt (seconds)), send);
        running = waits = true;
        const auto beat = tempo.beatAt (juce::jmax (0.0, seconds));
        const auto whole = juce::jmax (0.25, bar);
        // a moment after the bar line is still that bar: the song often begins some ms late
        auto bars = std::floor (beat / whole + 1.0e-9);
        if (seconds - tempo.secondsAt (bars * whole) > smallStep)
            ++bars;
        begins = 6 * (juce::int64) std::ceil (bars * whole * 4 - 1.0e-6);       // a place can only be told in sixteenths
        next = juce::jmin (begins, (juce::int64) std::ceil (beat * 24 - 1.0e-5));
        // so that it has time to go there
        if (const auto place = begins / 6; next < begins && place <= 0x3fff && sendsStart)
            send (juce::MidiMessage::songPositionPointer ((int) place), juce::jmax (last, dueAt (seconds)));
    }
    expected = seconds + length;
    const auto upTo = juce::jmin (juce::jmax (expected, until), expected + ahead);
    for (;; ++next)
    {
        const auto at = tempo.secondsAt ((double) next / 24);
        if (at >= upTo - 1.0e-9)
            return;
        auto when = dueAt (at);
        if (waits && next >= begins)
        {
            waits = false;
            // clearly before the tick that is its first, and behind all the others
            when = juce::jmax (when, last + 1);
            const auto start = juce::jmax (when - 2, (juce::jmin (last, when) + when) / 2);
            const auto place = (int) juce::jmin ((juce::int64) 0x3fff, next / 6);
            if (sendsStart)
            {
                if (place > 0)
                    send (juce::MidiMessage::songPositionPointer (place), start);
                send (place > 0 ? juce::MidiMessage::midiContinue() : juce::MidiMessage::midiStart(), start);
            }
        }
        else if (last > when - 1000 && last < when + 1000)
            when = juce::jmax (when, last + 1250 / juce::jmax (1.0, tempo.bpmAt ((double) next / 24)));     // after a small step they don't come all at once
        tick (when, send);
    }
}
} // namespace nd
