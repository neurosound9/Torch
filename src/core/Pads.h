#pragma once
#include "Document.h"
#include <juce_audio_basics/juce_audio_basics.h>

/** A Rack: a MIDI track ("rack") whose notes are played by the pads inside it, each of them a note.

    A pad is a MIDI track too, so it has inserts, sends, an output, a fader and a MIDI out of its own like any other. It only has
    no clips with notes: the engine gives it the notes of the rack. It can have playlists with its own sound as audio, see "live" in Document.cpp. Their pitch says which pad is meant, and its instrument gets "padKey" for that.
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

/** The pad whose instrument plays this one's notes too, or nullptr: it has its own. */
const Entity* hostOf (const Document&, const String& padId);
/** Those that play on the instrument of this pad, in the order of their notes. */
std::vector<const Entity*> linkedTo (const Document&, const String& padId);

/** The sounds of a pad: the insert of its sampler, and behind it its other layers. Empty if it has no sampler. */
std::vector<const Entity*> layersOf (const Document&, const String& padId);
constexpr int mostLayers = 8;

/** With WARP a sound can change its own tempo: from "at" on, 0 to 1 of the whole file, it is this one. Before the first mark it is "loopTempo". */
struct TempoMark
{
    double at = 0, bpm = 120;
};
constexpr int mostTempoMarks = 32;
constexpr double slowest = 20, fastest = 400;
/** What "tempoMarks" of an insert or a layer says, in order. Whatever makes no sense is left out. */
std::vector<TempoMark> tempoMarksOf (const String&);
String textOf (const std::vector<TempoMark>&);

/** The insert that plays the sound of a pad: its sampler or its plugin. nullptr: none yet. */
const Entity* instrumentOf (const Document&, const String& padId);

/** Others that are cut off when this pad is played. */
std::vector<const Entity*> chokedBy (const Document&, const Entity& pad);

/** What a pad gets when the rack is played, one message after the other. "keys": which notes of the rack it plays, and as what. */
std::vector<juce::MidiMessage> forPad (const std::map<int, int>& keys, bool choked, const juce::MidiMessage&);
inline std::vector<juce::MidiMessage> forPad (int note, int key, bool choked, const juce::MidiMessage& m)     { return forPad (std::map<int, int> { { note, key } }, choked, m); }
} // namespace nd::pads

namespace nd::edits
{
/** Empty if there is a pad for this note already. */
Changes addPad (const Document&, const String& rackId, int note, const String& name, String* newPadId = nullptr);
/** The sound of a pad, which gets a sampler if it has none. An instrument that is there makes way. */
Changes setSample (const Document&, const String& padId, const String& file, const String& soundName);
/** Another sound for one layer, which begins and ends where the sound does. "layer": as in pads::layersOf. */
Changes setLayerSound (const Document&, const String& layer, const String& file, const String& soundName);
/** One more sound on a pad. If it has none yet, this is its first. Empty if there is no room. */
Changes addLayer (const Document&, const String& padId, const String& file, const String& soundName);
/** What a clip plays of its file becomes the sound of the pad for this note, which is made if there is none. "seconds": how long the file is.
    "layer": only this one gets it. "more": it becomes one more layer. */
Changes clipOnPad (const Document&, const String& rackId, int note, const String& clipId, double seconds, bool more = false, const String& layer = {});
/** The last one cannot go. */
Changes deleteLayer (const Document&, const String& layer);
/** These pads play on the instrument of that one: what they had themselves goes. Each keeps a note of its own. Empty "host": they get their own again. */
Changes linkPads (const Document&, const std::vector<String>& padIds, const String& host);
/** A clip on the rack that plays its pads. Seconds from "beat" on. */
struct PadHit { int note = 0; double start = 0, length = 0.1; int velocity = 100; };
Changes clipOfHits (const Document&, const String& rackId, double beat, const std::vector<PadHit>&, const String& name, double length);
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
