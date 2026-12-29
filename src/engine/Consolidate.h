#pragma once
#include "../core/Edits.h"
#include "../net/ProjectFolder.h"

/** One new file out of a stretch of a track: fades, crossfades, clip gain, warp and the Clip EQ are in it, plugins, fader and automation are not.

    Everybody makes the same file from the same recipe, so it does not have to be sent. Files have the name of their content:
    whoever gets another name out of it loads the file instead.
*/
namespace nd::consolidate
{
struct Piece
{
    String sound;                           ///< a file of the project, or one that everybody made already, see warp::soundOf
    double at = 0, offset = 0, length = 0;  ///< seconds: in the new file, below 0 if it begins before it, and in the sound
    double gain = 0;                        ///< dB
    double fadeIn = 0, fadeOut = 0, centreIn = 0.5, centreOut = 0.5;
    int curveIn = 0, curveOut = 0;
    String eq;
    int side = 0;                           ///< 1, 2: only this channel of the sound
};
struct Recipe
{
    double seconds = 0;
    String title;
    std::vector<Piece> pieces;
    String toText() const;
    /** Nothing in it if it is not one. */
    static Recipe read (const String&);
};

/** What lies in this stretch of a playlist and can be heard. */
Recipe recipeFor (const Document&, const String& playlist, edits::Span);

/** Takes its time. "files": where the sounds are. Puts the file into the project and returns its name, or nothing.
    With "wanted" only if it is exactly that file. */
String make (const Recipe&, const std::map<String, juce::File>& files, ProjectFolder&, const String& wanted, const std::function<bool()>& goOn);

/** One clip with that file instead of everything in the stretch. "clip": the id of the new one. */
Changes replace (const Document&, const String& playlist, edits::Span, const String& file, const String& title, const String& clip);
/** MIDI clips become one, without any file. Muted ones go, as they cannot be heard. */
Changes joinNotes (const Document&, const String& lane, edits::Span, String& clip);
} // namespace nd::consolidate
