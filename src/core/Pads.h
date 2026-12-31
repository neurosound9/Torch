#pragma once
#include "Document.h"
#include <juce_audio_basics/juce_audio_basics.h>

/** A NeuroRack: a MIDI track ("rack") whose notes are played by the pads inside it, each of them a note.

    A pad is a MIDI track too, so it has inserts, sends, an output, a fader and a MIDI out of its own like any other. It only has
    no clips: the engine gives it the notes of the rack. Their pitch says which pad is meant, and its instrument gets "padKey" for that.
    The sound of the pads comes together in the rack, as in a folder.
*/
namespace nd::pads
{
constexpr const char* sampler = "sampler";      ///< the built-in instrument that plays one sound, see Effects.h

/** The rack that this track is a pad of, or nullptr. */
const Entity* rackOf (const Document&, const String& trackId);
bool isPad (const Document&, const String& trackId);
/** By note. If two have the same one, both sound, and this is the first. */
std::map<int, const Entity*> of (const Document&, const String& rackId);
/** All of them, in the order of the notes. */
std::vector<const Entity*> all (const Document&, const String& rackId);
int noteOf (const Entity& pad);
/** "C2" for 36: the way notes are called everywhere in TORCH, where the middle C is C4. */
String nameOfNote (int note);
/** What this note plays there, or nothing. */
String nameAt (const Document&, const String& rackId, int note);
/** From this one on, the first note without a pad. -1: there is none. */
int freeNote (const Document&, const String& rackId, int from);

/** The insert that plays the sound of a pad: its sampler or its plugin. nullptr: none yet. */
const Entity* instrumentOf (const Document&, const String& padId);

/** Others that are cut off when this pad is played. */
std::vector<const Entity*> chokedBy (const Document&, const Entity& pad);

/** What a pad gets when the rack is played, one message after the other. */
std::vector<juce::MidiMessage> forPad (int note, int key, bool choked, const juce::MidiMessage&);
} // namespace nd::pads

namespace nd::edits
{
/** Empty if there is a pad for this note already. */
Changes addPad (const Document&, const String& rackId, int note, const String& name, String* newPadId = nullptr);
/** The sound of a pad, which gets a sampler if it has none. An instrument that is there makes way. */
Changes setSample (const Document&, const String& padId, const String& file, const String& soundName);
/** Each of these files on a pad of its own, from this note on, where there is room. */
Changes samplesToPads (const Document&, const String& rackId, int note, const std::vector<std::pair<String, String>>& filesAndNames);
/** Each on the pad of its note, which is made if there is none. Those that choke cut each other off, such as an open and a closed hi-hat. */
struct PadSound { int note = 0; String file, name; bool chokes = false; };
Changes soundsOnPads (const Document&, const String& rackId, const std::vector<PadSound>&);
/** To another note. The pad that is there comes here. */
Changes movePad (const Document&, const String& padId, int note);
/** With all it has, to a note of the same rack. The pad that is there makes way. */
Changes copyPad (const Document&, const String& padId, int note);
} // namespace nd::edits
