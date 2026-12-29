#pragma once
#include "../core/Document.h"

namespace nd
{
/** Another TORCH project, to take something out of it. It is only read: nothing in its folder changes. */
struct StoredProject
{
    juce::File file;
    Document doc;
    std::map<String, juce::File> files;         ///< by shared name, those that are there

    static juce::Result read (const juce::File& projectFile, StoredProject&);
};

/** The state a copy of a project had on this computer just before somebody else's session took its place. */
namespace ownVersion
{
/** Beside the older states, but not one of those that go after a while. */
juce::File fileFor (const juce::File& projectFile);
/** Before the copy is overwritten. "edited": something was done in it without the others. Such a state only gives way to another one. */
void keep (const juce::File& projectFile, bool edited);
}

/** What is to be taken over from a track. */
struct Part
{
    bool clips = true, plugins = true, mix = true, automation = true;
    bool any() const        { return clips || plugins || mix || automation; }
};
struct TrackWish
{
    String track;           ///< in the other project
    String onto;            ///< here, of the same kind. Empty: a new track
    Part part;
};

namespace edits
{
struct Wishes
{
    std::vector<TrackWish> tracks;
    bool markers = false, tempo = false;
};

/** The files that these wishes need. */
std::set<String> filesFor (const Document& from, const std::vector<TrackWish>&);

/** Takes tracks over from another project, in the order they have there. "names" says how its files are called here.
    Onto an existing track clips come as a new playlist, or in a MIDI track in place of what lies there. Plugins, sends and automation
    take the place of those that are there. Folders and buses that are not taken over are looked for by their name.
    Without its tempo, audio stays where it is in time, and MIDI where it is in the bars. */
Changes takeOver (const Document& here, const Document& from, const Wishes&, const std::map<String, String>& names);
}
} // namespace nd
