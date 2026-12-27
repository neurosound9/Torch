#pragma once
#include "Session.h"

/** On a remote track, for the one who made it: opens the choice of what the others hear. */
class RouteButton : public look::Button
{
public:
    RouteButton (Session&, juce::String trackId);
    void refresh();

private:
    Session& session;
    const juce::String trackId;
};

/** The lane of a remote track in Edit: who plays there, and how late it is heard. */
void paintRemote (juce::Graphics&, const Session&, const juce::String& trackId, juce::Rectangle<float>, juce::Colour);

/** "43 MS", or nothing. */
juce::String delayText (const Session::RemoteState&);
