#pragma once
#include "Document.h"

/** What was drawn with the pencil: single samples of a sound file, and shapes for automation.

    The file itself never changes. Each stroke is an entity that holds the new samples, everybody makes the
    same changed copy from them, and all clips of the file play that. So a stroke is small on its way to the
    others and can be undone.
*/
namespace nd::draw
{
struct Stroke
{
    juce::int64 at = 0;             ///< first sample in the file
    int channel = 0;
    std::vector<float> values;
};
/** At most this many samples in one stroke. */
constexpr int longest = 48000;

/** 24 bits for each sample, as text. */
String toText (const std::vector<float>&);
std::vector<float> parse (const String&);

/** In the order they were made: the later ones count where they overlap. */
std::vector<Stroke> strokesOf (const Document&, const String& file);
/** The sound that is played for a file: itself, or "drawn-....wav" if somebody has drawn in it. */
String soundOf (const Document&, const String& file);
inline bool isDrawn (const String& name)        { return name.startsWith ("drawn-"); }
/** Puts the strokes into samples that begin at "start". */
void apply (const std::vector<Stroke>&, int channel, juce::int64 start, float* samples, int count);

Changes add (const Document&, const String& file, const Stroke&);
/** Back to the sound as it was recorded. */
Changes restore (const Document&, const String& file);

// ---- shapes for lines: values over beats
struct Dot { double beat = 0, value = 0; };
/** A wave around "centre" that begins at the first beat. "length": beats of one round. */
std::vector<Dot> wave (double from, double to, double centre, double height, double length);
/** The same with straight sides. */
std::vector<Dot> triangle (double from, double to, double centre, double height, double length);
/** What both do in one round, -1 to 1. "turns": how many rounds have gone. */
double waveAt (double turns), triangleAt (double turns);
} // namespace nd::draw
