#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

namespace nd
{
/** What one MIDI device may say or hear, and whether its clock counts. Each person has their own. */
struct MidiRules
{
    enum Kind { notes = 1, controls = 2, bend = 4, aftertouch = 8, programs = 16, everything = 31 };

    bool sync = false;              ///< an input: its clock leads. An output: it gets the clock of the song
    bool start = false;             ///< an input: it starts and stops the song. An output: the song starts and stops it
    double offset = 0;              ///< ms, later if positive
    int passes = everything;        ///< Kinds
    static constexpr double farthest = 500;

    bool isUsual() const                            { return *this == MidiRules(); }
    bool operator== (const MidiRules&) const = default;

    static int kindOf (const juce::MidiMessage& m)
    {
        if (m.isNoteOnOrOff())                              return notes;
        if (m.isController())                               return m.getControllerNumber() < 120 ? controls : 0;    // the others end what sounds
        if (m.isPitchWheel())                               return bend;
        if (m.isChannelPressure() || m.isAftertouch())      return aftertouch;
        return m.isProgramChange() ? programs : 0;
    }
    static bool lets (int passes, const juce::MidiMessage& m)
    {
        const auto kind = kindOf (m);
        return ! m.isSysEx() && (kind == 0 || (passes & kind) != 0);
    }

    juce::var toVar() const
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty ("sync", sync);
        o->setProperty ("start", start);
        o->setProperty ("offset", offset);
        o->setProperty ("passes", passes);
        return juce::var (o.get());
    }
    static MidiRules fromVar (const juce::var& v)
    {
        MidiRules r;
        r.sync = v["sync"];
        r.start = v.hasProperty ("start") ? (bool) v["start"] : r.sync;     // up to 0.34 one tick meant both
        r.offset = juce::jlimit (-farthest, farthest, (double) v["offset"]);
        r.passes = v.hasProperty ("passes") ? (int) v["passes"] & everything : (int) everything;
        return r;
    }
};
} // namespace nd
