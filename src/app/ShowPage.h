#pragma once
#include "Session.h"

/** SETTINGS > TouchDesigner: what it gets from this TORCH. */
class ShowPage : public juce::Component, private juce::Timer
{
public:
    explicit ShowPage (Session&);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    Session& session;
    look::Button on { "SEND TO TOUCHDESIGNER", look::lit, "For the TORCH plugins in TouchDesigner" };
    look::Button network { "NETWORK", look::lit, "Also to TouchDesigner on another computer in this network, and pictures from there. Its plugin needs the address of this computer" };
    look::Button sound { "SOUND", look::lit, "The sound of each track behind its fader, and of the master" };
    look::Button clock { "CLOCK", look::lit, "Play, tempo and the place in the song" };
    look::Button mixer { "MIXER", look::lit, "Volume, pan, mute, solo and record of each track" };
    look::Button notes { "MIDI", look::lit, "Notes, controllers and pitch bend of each MIDI track, from clips and played live" };
    look::Button tracks { {}, look::text, "Which tracks are sent" };
    look::Button install { "INSTALL PLUGIN", look::text, "Copies the plugins into the folder where TouchDesigner looks for it" };
    juce::String told;
    bool toldBad = false;

    void refresh();
    void chooseTracks();
    void installPlugin();
    juce::String status (bool& bad) const;
    void timerCallback() override       { refresh(); repaint(); }
};
