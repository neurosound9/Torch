#pragma once
#include "Document.h"
#include <juce_audio_formats/juce_audio_formats.h>

/** Cuts the sound of a pad into pieces, each for a pad of its own. The file stays as it is: every piece plays another part of it. */
namespace nd::slices
{
using juce::int64;

/** Where something begins to sound between two samples of a file, in order. Without the beginning itself.
    "sensitivity": 0 only the strongest, 1 every small one. Pieces are never shorter than "shortest" seconds. */
std::vector<int64> attacks (juce::AudioFormatReader&, int64 from, int64 to, double sensitivity, double shortest = 0.05);
/** Every so many samples. */
std::vector<int64> every (int64 from, int64 to, double samples);
/** The same length for all of them. */
std::vector<int64> equal (int64 from, int64 to, int pieces);

/** The nearest sample where the wave crosses the middle, no further away than "reach". Cut there, it does not click. */
int64 zeroNear (juce::AudioFormatReader&, int64 at, int reach);

constexpr int mostPieces = 128;
} // namespace nd::slices

namespace nd::edits
{
/** "parts": beginning and end of each piece, 0 to 1 of the whole file. The first one stays on the pad, the others go onto the next free
    pads, each with everything the pad has. If there is no room for all, the last ones are left out. "made" gets the number of pieces. */
Changes slicePad (const Document&, const String& padId, const std::vector<std::pair<double, double>>& parts, int* made = nullptr);
}
