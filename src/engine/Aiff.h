#pragma once
#include <juce_audio_formats/juce_audio_formats.h>

namespace nd::aiff
{
/** AIFF and AIFF-C come in more kinds than JUCE reads: 24 and 32 bit little endian, 64 bit, A-law, mu-law. And some files are only
    called .aif and hold something else. */

bool is (const juce::File&);
/** From one of Ableton's own packs: they are encrypted, and only Live opens them. */
bool isProtected (const juce::File&);
/** A reader for any sound that TORCH knows, by what is in the file and not only by its name. nullptr: nobody can read it. */
std::unique_ptr<juce::AudioFormatReader> open (const juce::File&);
/** The file itself if the usual readers understand it, otherwise a WAV of it in "folder". Nothing if neither works. */
juce::File usual (const juce::File&, const juce::File& folder);
} // namespace nd::aiff
