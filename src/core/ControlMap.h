#pragma once
#include "Automation.h"
#include <juce_audio_basics/juce_audio_basics.h>

/** Which knob, fader or key of a MIDI controller moves which control of Torch. Personal.

    A control is an automation target: a track's "volume" or "pan", the "level" of a send, a knob of a plugin.
    Buttons are targets too: "mute", "solo", "phase" and "arm" of a track, and "play", "stop", "record", "loop", "click" and "start"
    without a parent.
*/
namespace nd
{
class ControlMap
{
public:
    using Target = automation::Target;

    struct Source
    {
        bool note = false;
        int channel = 1, number = 0;
        String name() const;                    ///< "CC 21", "KEY C3", with the channel if it is not the first
        bool operator== (const Source& o) const { return note == o.note && channel == o.channel && number == o.number; }
    };

    static bool isButton (const Target&);
    /** Nothing for messages that can't be used, such as the end of a note. */
    static std::optional<Source> sourceOf (const juce::MidiMessage&);

    /** One source can move several controls, a control has one source. */
    void set (const Target&, const Source&);
    void remove (const Target&);
    void clear()                                { all.clear(); }
    const Source* find (const Target&) const;
    size_t size() const                         { return all.size(); }

    struct Move
    {
        Target target;
        double value = 0;                       ///< 0 to 1; 1 for a button that was pressed
        bool waiting = false;                   ///< the control stands elsewhere, and the hardware has not reached it yet
    };
    /** What a message does. A knob takes a control over when it passes the place where the control stands,
        so that nothing jumps. "now" tells where that is. */
    std::vector<Move> feed (const juce::MidiMessage&, const std::function<double (const Target&)>& now);

    var toVar() const;
    static ControlMap fromVar (const var&);

private:
    struct Entry
    {
        Target target;
        Source source;
        double last = -1, sent = -1;            ///< where the hardware was, what the control was set to
        bool holds = false;
    };
    std::vector<Entry> all;
};
} // namespace nd
