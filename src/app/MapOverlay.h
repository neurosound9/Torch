#pragma once
#include "Session.h"

/** Marks a component as something that a MIDI controller can move. */
void setMidiTarget (juce::Component&, const nd::automation::Target&);

/** Still works as usual during mapping, to get at more controls. */
void keepDuringMapping (juce::Component&);

/** While MIDI mapping is on, lies over a window or a panel and shows all of its controls that can be mapped. */
class MapOverlay : public juce::Component, private juce::ChangeListener, private juce::ComponentListener, private juce::Timer
{
public:
    MapOverlay (Session&, juce::Component& root);
    ~MapOverlay() override;

    void paint (juce::Graphics&) override;
    bool hitTest (int x, int y) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    struct Place
    {
        nd::automation::Target target;
        juce::Rectangle<int> area;
        bool operator== (const Place& o) const      { return target == o.target && area == o.area; }
    };
    Session& session;
    juce::Component& root;
    std::vector<Place> places, through;

    void collect (juce::Component&, juce::Rectangle<int> visible, std::vector<Place>&, std::vector<Place>& throughHere) const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void componentMovedOrResized (juce::Component&, bool, bool) override;
    void timerCallback() override;
};
