#pragma once
#include "StoredProject.h"

/** A preset of a NeuroRack: one file with its pads, their effects and their sounds, so that it works on any computer. */
namespace nd::rackFile
{
constexpr const char* extension = ".neurorack";

/** "fileFor" says where the files of the project are. Those that are not there are left out, and counted. */
juce::Result write (const juce::File& target, const Document&, const String& rackId, const std::function<juce::File (const String&)>& fileFor, int* missing = nullptr);
/** Its files go into this folder, which has to stay as long as they are needed. */
juce::Result read (const juce::File&, const juce::File& folder, StoredProject&);
/** The rack in it, or nothing. */
String rackIn (const Document&);
}

/** A template of a track: one file with its plugins, their settings, its place in the mix and, for a NeuroRack, its pads. Without its clips. */
namespace nd::trackFile
{
constexpr const char* extension = ".torchtrack";

juce::Result write (const juce::File& target, const Document&, const String& trackId, const std::function<juce::File (const String&)>& fileFor, int* missing = nullptr);
/** Its files go into this folder, as above. */
juce::Result read (const juce::File&, const juce::File& folder, StoredProject&);
/** The track in it, or nothing. */
String trackIn (const Document&);
}

namespace nd::edits
{
/** "added" would bring a new rack. Instead its pads and effects take the place of those of the rack that is there. The rack keeps its fader,
    its outputs and its clips. Its name changes if it was only a number so far. Empty if there is no rack in it. */
Changes intoRack (const Document&, const Changes& added, const String& rackId);
}
