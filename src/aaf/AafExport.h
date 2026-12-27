#pragma once
#include "../core/Document.h"
#include <functional>

/** Writes a project as an AAF file, which Pro Tools, Media Composer, Nuendo and others open.

    The file holds the sound itself. Audio tracks arrive with their clips, fades, clip gains and the
    volume of the track. AAF knows only single channels, so a stereo track becomes two, ".L" and ".R".
    It knows no MIDI either: the caller renders such tracks to sound beforehand.
*/
namespace nd::aaf
{
struct Input
{
    std::function<juce::File (const String&)> fileFor;          ///< the sound behind a clip's "file"
    std::map<String, juce::File> rendered;                      ///< MIDI tracks as sound from the start of the song, volume included
};

/** Returns an empty text, or what went wrong. */
String write (const Document&, const Input&, const juce::File& target);
} // namespace nd::aaf
