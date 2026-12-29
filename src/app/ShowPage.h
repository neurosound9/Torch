#pragma once
#include "Session.h"

/** SETTINGS > OSC and SETTINGS > TouchDesigner: what other programs get from this TORCH, and whether they may steer it. */
class ShowPage : public juce::Component, private juce::Timer
{
public:
    enum class For { osc, touchDesigner };
    ShowPage (Session&, For);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Field : juce::Label
    {
        Field (const juce::String& tip, bool onlyNumbers);
    };
    Session& session;
    const For purpose;
    look::Button receive { "RECEIVE", look::orange, "Other programs may steer TORCH: play, stop, record, move the playhead, volume, pan, mute, solo" };
    look::Button send { "SEND", look::orange, "TORCH tells the other program what happens here" };
    look::Button on { "SEND TO TOUCHDESIGNER", look::orange, "For the TORCH plugin in TouchDesigner on this computer" };
    look::Button sound { "SOUND", look::green, "The sound of each track behind its fader, and of the master" };
    look::Button clock { "CLOCK", look::green, "Play, tempo and the place in the song" };
    look::Button mixer { "MIXER", look::green, "Volume, pan, mute, solo and record of each track" };
    look::Button levels { "LEVELS", look::green, "How loud each track is, about twenty times a second" };
    look::Button notes { "MIDI", look::green, "Notes, controllers and pitch bend of each MIDI track, from clips and played live" };
    look::Button tracks { {}, look::text, "Which tracks are sent" };
    look::Button install { "INSTALL PLUGIN", look::text, "Copies the plugin into the folder where TouchDesigner looks for it" };
    Field portIn { "The port where TORCH listens", true }, portOut { "The port where the other program listens", true }, address { "The computer of the other program. 127.0.0.1 is this one", false };
    juce::String told;
    bool toldBad = false;

    void refresh();
    void chooseTracks();
    void installPlugin();
    juce::String status (bool& bad) const;
    void timerCallback() override       { refresh(); repaint(); }
};
