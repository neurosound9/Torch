#pragma once
#include "Session.h"
#include "../engine/ClipEq.h"

/** Below the tracks: the equaliser of the clip that is selected, over the sound it has. Every clip has its own.
    With several clips selected they all get what is done here. */
class ClipEqPanel : public juce::Component, public juce::SettableTooltipClient, private juce::ChangeListener
{
public:
    explicit ClipEqPanel (Session&);
    ~ClipEqPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    static constexpr int titleHeight = 30;
    Session& session;
    look::Button on { "ON", look::green, "Switches the equaliser of this clip on and off" };
    look::Button reset { "RESET", look::text, "Takes the equaliser away from this clip" };
    look::Button close { "X", look::text, "Closes the equaliser. It keeps working" };
    int over = -1, held = -1;
    juce::String gesture;
    juce::uint32 lastWheel = 0;
    nd::ClipEq atStart;

    juce::String shownSound;                    ///< what the spectrum below was made of
    std::vector<float> spectrum;                ///< decibels, one for each step along the axis

    nd::ClipEq now() const;
    void set (const nd::ClipEq&, const juce::String& mergeKey = {});
    juce::Rectangle<float> area() const;
    float xOf (double freq) const;
    double freqAt (float x) const;
    float yOf (double decibels) const;
    double decibelsAt (float y) const;
    juce::Point<float> dotOf (const nd::ClipEq&, int band) const;
    int bandAt (juce::Point<float>) const;
    void listen();
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
};
