#pragma once
#include "Session.h"

/** SETTINGS > MIDI devices: for each input and output whether its clock counts, how much later, and what gets through. */
class MidiPage : public juce::Component, private juce::Timer
{
public:
    MidiPage (Session&, juce::Rectangle<int> roomOnScreen);
    ~MidiPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Row;
    struct List : juce::Component
    {
        void paint (juce::Graphics&) override;
        juce::OwnedArray<Row> in, out;
        int secondAt = 0;
    };
    Session& session;
    juce::Rectangle<int> room;
    juce::Viewport view;
    List list;
    juce::String seen;

    void build();
    void timerCallback() override;
};
