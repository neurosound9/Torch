#pragma once
#include "Session.h"

/** Routing > OSC IN: which address of another program moves which control here. OSC OUT: which control is told to whom. */
class OscPage : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    explicit OscPage (Session&);
    ~OscPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    /** Which of the two is shown. */
    void show (bool in);

private:
    class Row;
    struct List : juce::Component
    {
        void paint (juce::Graphics&) override;
        juce::OwnedArray<Row> in, out;
        bool showsIn = true;
    };
    Session& session;
    List list;
    look::Button onOff { "OSC", look::lit, "Everything here only works while this is on. Also in SETTINGS > OSC" };
    look::Button addIn { "ROUTE", look::text, "A new line: another program moves something in TORCH" }, addOut { "ROUTE", look::text, "A new line: TORCH tells another program where a control stands" };
    juce::Viewport view;
    juce::String seen;

    void add (bool in);
    void build();
    void layOut();
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override         { timerCallback(); }
};
