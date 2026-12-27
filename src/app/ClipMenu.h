#pragma once
#include "Session.h"
#include "../core/Fade.h"

/** What can be done with one audio clip: the CLIP menu and the right mouse button show the same. */
void addClipMenu (juce::PopupMenu&, Session&, const juce::String& clip);
/** The curves of a fade or crossfade, each with a picture. */
void addFadeMenu (juce::PopupMenu&, Session&, const nd::fades::Spot&);
void addWarpMenu (juce::PopupMenu&, Session&, const juce::String& clip);

/** Transposing means all selected clips if this is one of them. In MIDI clips the notes move. */
bool canTranspose (const Session&, const juce::String& clip);
void transpose (Session&, const juce::String& clip, int semitones);
/** Of this clip and the others that are selected with it. They stay in their places and are not heard. */
void toggleClipMute (Session&, const juce::String& clip);
/** Of the selected clip, for the menu at the top. */
juce::PopupMenu transposeMenu (Session&);
