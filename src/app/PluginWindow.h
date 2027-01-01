#pragma once
#include "Session.h"
#include "WindowInput.h"
#include <optional>

/** A plugin's own window. What is done in it is shared with everybody as it happens. */
class PluginWindow : public juce::DocumentWindow, private juce::ChangeListener, private juce::Timer
{
public:
    /** Only for inserts that session.engine().pluginFor() knows. */
    PluginWindow (Session&, juce::String insertId, juce::Component& main, std::function<void()> onClose);
    /** Appears without taking the keyboard from where somebody types: another person has opened it. */
    void showQuietly();
    ~PluginWindow() override;
    void closeButtonPressed() override;

private:
    class Content;
    class Mice;
    std::unique_ptr<Mice> mice;
    Session& session;
    const juce::String insertId;
    const juce::Component::SafePointer<juce::Component> main;
    const std::function<void()> onClose;
    juce::String turnGesture;               ///< of knobs whose effect on the state has not been looked at yet
    juce::String gesture;                   ///< everything in one go is one undo step
    int restless = 0;            ///< times the state changed without a knob being turned
    double lastTurn = 0, nextStateCheck = 0;

    std::set<juce::String> writing;         ///< automated knobs that are being held
    int ticks = 0;
    bool quiet = false, watching = false;       ///< watching: an observer may only look

    // clicks that change what the plugin shows, not what it does: see tellClick()
    struct Click { juce::Point<float> at; double pressed; int windows; double released = 0; };
    std::unique_ptr<ButtonWatch> buttons;
    std::optional<Click> click;             ///< mine, until it is clear what it did
    int clicksTold = 0;
    double visitedAt = -1.0e9;                 ///< when somebody else's click was repeated here
    juce::Point<float> visitedPlace;
    bool visited = false;

    void buttonMoved (juce::Point<float> screen, bool down);
    void tellClick();
    void repeatClicks();
    void share (bool now);
    void timerCallback() override;
    void visibilityChanged() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
};
