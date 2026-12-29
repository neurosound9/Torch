#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_gui_basics/juce_gui_basics.h>

/** The computer keyboard as a piano, with the keys where Ableton Live has them: A W S E D F T G Y H U J K O L P ; are the notes,
    Z and X change the octave, C and V how loud it is. It goes by the place of the keys, so another language does not matter.
    A thread of its own looks at the keys, because a window only hears of them when it gets round to it, and in some layouts not by place. */
class KeyPiano : private juce::Thread, private juce::Timer
{
public:
    /** "play" comes on the thread of this, "changed" on the message thread. */
    KeyPiano (std::function<void (const juce::MidiMessage&)> play, std::function<void (const juce::String&)> changed);
    ~KeyPiano() override;

    /** While something wants to hear it. What is held ends when it is switched off. */
    void setOn (bool);
    bool isOn() const                       { return isThreadRunning(); }
    /** Whether this key belongs to the piano now, and is no shortcut. */
    bool takes (const juce::KeyPress&) const;

    /** Whether the window of a plugin is in front. It may have the keyboard without telling. */
    std::function<bool()> pluginInFront;

    /** One look at the keyboard, in the order of the keys above, then Z X C V. For the tests; the thread does it by itself. */
    static constexpr int numNotes = 17, numKeys = numNotes + 4;
    void look (const std::array<bool, numKeys>& down, bool allowed);
    int getOctave() const                   { return octave; }
    int getVelocity() const                 { return velocity; }

private:
    std::function<void (const juce::MidiMessage&)> play;
    std::function<void (const juce::String&)> changed;
    std::array<bool, numKeys> was {};
    std::array<int, numNotes> sounding;
    std::atomic<int> octave { 4 }, velocity { 100 };        ///< octave 4 begins at C4, note 60
    std::atomic<bool> mayPlay { false }, told { false };

    void run() override;
    void timerCallback() override;
    void end();
};
