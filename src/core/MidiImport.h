#pragma once
#include "Edits.h"

namespace nd
{
/** The notes of a MIDI file, a part for each track of it, or for each channel if they all lie in one track. */
struct MidiPart
{
    String name;
    std::vector<edits::PlayedNote> notes;           ///< beats from the start of the file
    std::vector<edits::PlayedControl> controls;
    double length = 0;                              ///< beats, up to the end of the last note
};

bool isMidiFile (const juce::File&);
/** Empty if it cannot be read or holds no notes. "bpm" is only needed for files that count in frames. */
std::vector<MidiPart> readMidiFile (const juce::File&, double bpm);

/** Writes these MIDI clips, each track as one of the file, with tempo and metre. "fromStart": the file begins with the song, and otherwise
    with the first of the clips. Notes past the end of their clip are not heard, and so they are not written either. */
bool writeMidiFile (const Document&, const std::vector<String>& clips, bool fromStart, const juce::File&);

namespace edits
{
/** The first part goes onto the given MIDI track, every other one, and all of them without such a track, onto a new one.
    "added" gets the clips. */
Changes addMidiParts (const Document&, const std::vector<MidiPart>&, const String& trackId, double beat, std::set<String>* added = nullptr);
}
} // namespace nd
