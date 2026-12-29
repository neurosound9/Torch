#pragma once
#include "Session.h"

/** SETTINGS > Connection check: everybody in the session with ping, speed of the line, and what the inputs of their sound card get. */
class CheckPage : public juce::Component, private juce::Timer
{
public:
    CheckPage (Session&);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    Session& session;
    look::Button measure { "MEASURE THE SPEED", look::cyan, "Loads the line of one person after the other for about 15 seconds each. Better not during a recording" };
    int turns = 0;

    /** 0, which is me, and then the others. */
    std::vector<int> people() const;
    void paintPerson (juce::Graphics&, juce::Rectangle<int>, int person) const;
    void timerCallback() override;
};
