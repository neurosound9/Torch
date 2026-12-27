#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <map>
#include <vector>

/** Notes that are played live, on their way to somebody else's instrument.

    Every message carries what has just been played, and also all that is held down at that moment: keys, pedals, the pitch wheel.
    While something is held it is repeated. So whatever gets lost, the end of a note above all, is put right by the next message,
    and when nothing comes any more, the one who hears it ends the notes.
*/
namespace nd::playing
{
/** What is held down. A key or a pedal that is at rest is not in it. */
struct Held
{
    std::map<int, juce::uint8> notes;       ///< by channel and pitch: the velocity
    std::map<int, int> controls;            ///< by channel and number (128: pitch wheel, 129: pressure)

    /** Follows a message. Gives back what it means: "all notes off" as the ends of the notes, and nothing for what no instrument plays. */
    std::vector<juce::MidiMessage> follow (const juce::MidiMessage&);
    /** What has to be played to come from here to there. */
    std::vector<juce::MidiMessage> leadingTo (const Held&) const;
    bool isEmpty() const                    { return notes.empty() && controls.empty(); }
};

class Sender
{
public:
    void feed (const juce::MidiMessage&);
    /** What has to be sent now, or nothing. */
    juce::String take (double nowMs);

    static constexpr double again = 200, sign = 2000;       ///< ms: while something is held, and to say that it is still there
private:
    Held held;
    std::vector<juce::MidiMessage> fresh;
    juce::int64 number = juce::Time::currentTimeMillis();   // so that a later sender counts on from an earlier one
    double sent = -1.0e9, changed = -1.0e9;
};

class Receiver
{
public:
    /** What has to be played. */
    std::vector<juce::MidiMessage> receive (const juce::String&, double nowMs);
    /** Ends everything if nothing has come for too long. */
    std::vector<juce::MidiMessage> check (double nowMs);
    std::vector<juce::MidiMessage> end();
    /** Whether the sender is no longer there. */
    bool isGone (double nowMs) const        { return nowMs - heard > 3 * Sender::sign; }

    static constexpr double patience = 1500;
private:
    Held held;
    juce::int64 number = 0;
    double heard = 0;
};
} // namespace nd::playing
