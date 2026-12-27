#pragma once
#include "Edits.h"

/** Cuts the places without sound out of audio clips, like Strip Silence in Pro Tools.

    It works on the loudness of a clip in short steps: for each step the highest sample. All times here are
    seconds of the clip's file.
*/
namespace nd::silence
{
struct Settings
{
    double threshold = -48;     ///< dB: quieter than this is silence
    double shortest = 0.3;      ///< silence is only cut if it is at least this long
    double before = 0.02, after = 0.12;     ///< what stays around the sound
    bool operator== (const Settings&) const = default;
};

/** What stays. "peaks": the highest sample of each step, 0 to 1. "from": where the first step begins. */
std::vector<edits::Span> loudParts (const std::vector<float>& peaks, double from, double step, const Settings&);

/** Between the noise of the room and the music, dB. */
double suggestedThreshold (const std::vector<float>& peaks);

/** The pieces stay where they are in the song and get short fades at the new edges. The first one keeps the id of the clip.
    A clip without any sound goes. Empty if there is nothing to cut. "pieces" gets the ids of what is there afterwards. */
Changes strip (const Document&, const String& clip, const std::vector<edits::Span>& loud, std::set<String>* pieces = nullptr);
constexpr double fade = 0.004;
} // namespace nd::silence
