#pragma once
#include "Session.h"

/** Arms a track for recording. While a colleague has it, it stands in their colour and cannot be taken.
    The right mouse button chooses how this track records, and arms it on a colleague's sound card, or takes it back. */
class ArmButton : public look::RecordButton
{
public:
    ArmButton (Session&, juce::String trackId);
    void refresh();
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    Session& session;
    const juce::String trackId;
    juce::String owner;                 ///< empty: nobody else
    void showMenu();
};

/** The lines for overdub, merge and QuickPunch. Without a track: of the main record button. */
void addRecordModes (juce::PopupMenu&, Session&, const juce::String& track);
/** What is on, in words. */
juce::String recordModeText (const Session&, const juce::String& track);

/** Input monitoring: what comes from the sound card or the keyboard goes through the track, also without recording. */
class MonitorButton : public look::Button
{
public:
    MonitorButton (Session&, juce::String trackId);
    void refresh();
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    int shown = 0;
    Session& session;
    const juce::String trackId;
};

/** Q on a MIDI track: what is recorded goes onto a grid. A right click chooses which one. */
class QuantiseButton : public look::Button
{
public:
    QuantiseButton (Session&, juce::String trackId);
    void refresh();

private:
    Session& session;
    const juce::String trackId;
    void showMenu();
};

/** Headphones. On a track that a colleague has armed, and on their remote track: hears at once what they play there.
    On one of mine: lit while somebody hears me. Not there otherwise. */
class ListenButton : public look::Button
{
public:
    ListenButton (Session&, juce::String trackId);
    /** Whether it has a place now. */
    bool refresh();
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    Session& session;
    const juce::String trackId;
    bool mine = false, remote = false;
};

/** The colour of whoever has a track for recording, and their name on it. Nothing if nobody else has. */
void paintOwner (juce::Graphics&, const Session&, const juce::String& trackId, juce::Rectangle<float>);

/** Somebody's mouse with their name. "at" is its tip. */
void paintPointer (juce::Graphics&, const juce::String& name, juce::Point<float> at);
/** What that covers. */
juce::Rectangle<float> pointerArea (const juce::String& name, juce::Point<float> at);

/** The mice of the others, each with a name in the person's colour. Lies over a window and lets everything through. */
class Pointers : public juce::Component, private juce::Timer
{
public:
    /** Where in the parent a place is that somebody points at, if it can be seen. */
    using Find = std::function<std::optional<juce::Point<float>> (const juce::var&)>;
    /** What is under the mouse here. Nothing if the mouse is elsewhere. */
    using Describe = std::function<juce::var (juce::Point<float>)>;

    Pointers (Session&, Find, Describe);
    void paint (juce::Graphics&) override;

private:
    struct Shown
    {
        juce::Point<float> at;
        bool visible = false;
        juce::String name;
        juce::Rectangle<int> area() const;
    };
    Session& session;
    const Find find;
    const Describe describe;
    std::map<int, Shown> shown;
    bool wasHere = false;
    int ticks = 0;
    void timerCallback() override;
};

/** A word beside the mouse for half a second: somebody has written. In their colour. It lets everything through. */
class Wink : public juce::Component, private juce::Timer
{
public:
    explicit Wink (const juce::String& from);
    void paint (juce::Graphics&) override;

private:
    static constexpr const char* word = "Byl'k";
    const juce::Colour colour;
    const double since;
    void timerCallback() override;
    void follow();
};

/** Over everything that an observer may only look at. */
class Veil : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit Veil (Session& s) : session (s)        { setTooltip ("You are an observer: you listen, watch and point. The host can change that"); }
    /** What stays usable. */
    std::vector<juce::Component*> free;
    bool hitTest (int x, int y) override;
    void mouseDown (const juce::MouseEvent&) override                                       { session.mayNot(); }
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override  {}

private:
    Session& session;
};
