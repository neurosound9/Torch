#pragma once
#include "Document.h"

/** Elastic audio clips, as in Pro Tools and Ableton.

    "start" of an audio clip is in beats of the song. Everything else in it ("length", "offset", the fades)
    is in clip seconds. Without warp these are simply seconds. With warp, they are seconds at the tempo the
    clip was made for, so the clip keeps its length in beats, and follows the tempo curve of the song.

    Pins tie a moment of the clip to a moment of the file. Between two pins the sound is stretched evenly,
    outside of them it runs at its own speed. Without pins, clip time and file time are the same.
*/
namespace nd::warp
{
struct Pin
{
    double time = 0, source = 0;    ///< clip seconds, seconds of the file
};
using Pins = std::vector<Pin>;

/** As it is kept in the document: microseconds, "time:source" with ";" between them. */
Pins parse (const String&);
String toText (const Pins&);

enum Mode { rhythmic, complex, repitch };
/** At least this much between two pins, in both times. */
constexpr double closest = 0.005;

bool isOn (const Entity& clip);
Pins pinsOf (const Entity& clip);                               ///< none if warp is off
double sourceAt (const Pins&, double time);
double timeAt (const Pins&, double source);
/** Where a moment of the clip is in the song, in real seconds, and the way back. */
double secondsAt (const Document&, const Entity& clip, double time);
double timeAtSeconds (const Document&, const Entity& clip, double seconds);
/** Clip time at which the file ends. */
double endOf (const Entity& clip);
double timeOfBeat (const Document&, const Entity& clip, double beat);
double beatOf (const Document&, const Entity& clip, double time);

/** How to make the sound of a warped clip. */
struct Recipe
{
    String file;
    int mode = rhythmic;
    double pitch = 0, scale = 1, from = 0, to = 0;      ///< from, to: clip seconds
    Pins pins;

    String name() const;            ///< "warp-....wav", the same for the same sound
};
bool needsRecipe (const Document&, const Entity& clip);
Recipe recipeOf (const Document&, const Entity& clip);

/** What the engine plays for a clip: the file itself or the one made from the recipe. */
struct Sound
{
    String file;
    double offset = 0;              ///< real seconds
};
Sound soundOf (const Document&, const Entity& clip);
inline bool isMade (const String& file)     { return file.startsWith ("warp-") || file.startsWith ("drawn-"); }

// ---- editing. Each is one undo step
Changes setOn (const Document&, const String& clip, bool);
Changes setTempo (const Document&, const String& clip, double bpm);
Changes setMode (const Document&, const String& clip, int mode);
Changes setPitch (const Document&, const String& clip, double semitones);
Changes addPin (const Document&, const String& clip, double beat);
Changes movePin (const Document&, const String& clip, int pin, double beat);
Changes deletePin (const Document&, const String& clip, int pin);
/** Pulls the hits in the visible part of the clip to the nearest line of the grid. "hits" are seconds of the file. */
Changes quantise (const Document&, const String& clip, const std::vector<double>& hits, double step);
} // namespace nd::warp
