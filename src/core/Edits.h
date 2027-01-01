#pragma once
#include "Document.h"
#include "Draw.h"
#include "Loop.h"

/** Editing commands. Each returns the changes that carry it out, as one undo step. */
namespace nd::edits
{
/** Where a clip is, in real seconds, for a given tempo. */
struct Span
{
    double start = 0, end = 0;
    double length() const { return end - start; }
};

/** A bar in beats, which are always quarter notes: 3.5 for 7/8. */
double barLength (const Document&);
/** Places in the song. How long something lasts depends on where it is: take the difference of two places. */
double beatsToSeconds (const Document&, double beats);
double secondsToBeats (const Document&, double seconds);
Span   spanOf (const Document&, const Entity& clip);
/** The only channel of its file that a clip plays, or -1 if it plays all of them. */
int    channelOf (const Entity& clip, int channels);

/** Smallest length of an audio clip in seconds. */
constexpr double shortest = 0.001;

Changes addTrack (const Document&, const String& kind, const String& name, String* newTrackId = nullptr);

/** A new empty playlist that becomes the active one. */
Changes newPlaylist (const Document&, const String& trackId);
/** The empty playlist with which a pad is only played. Nothing if it has one, or is no pad. */
Changes livePlaylist (const Document&, const String& padId);
/** The same, but only there: what is heard stays. */
Change addPlaylist (const Document&, const String& trackId, const String& newPlaylistId);
/** A copy of the active playlist that becomes the active one. */
Changes duplicatePlaylist (const Document&, const String& trackId);
/** Refuses (empty result) to delete a track's only playlist. */
Changes deletePlaylist (const Document&, const String& playlistId);
Changes activatePlaylist (const Document&, const String& playlistId);

/** Comping: puts what the source playlist holds in this range (seconds) into the
    track's active playlist, replacing what was there. */
Changes copyRangeToActive (const Document&, const String& sourcePlaylistId, Span range);

/** Removes everything of a playlist inside the range, trimming and splitting clips at its edges. */
Changes clearRange (const Document&, const String& playlistId, Span range);

/** Puts a new recording on an audio track. If something is there already it stays as it is in its
    playlist, and the recording goes into a copy of that playlist, which becomes the active one. */
Changes addTake (const Document&, const String& trackId, const String& file, double startSeconds, double lengthSeconds);
/** The same for several stretches of one file. Stretches that lie over each other each get their own playlist;
    the last whole one is heard. "source": the length of the file. */
Changes addTakes (const Document&, const String& trackId, const String& file, double source, const std::vector<Take>&);
/** The other way round: the recording goes into the active playlist, and what it covers there moves to a new playlist, at the
    same place in the song. Of several stretches over each other the last whole one is heard. */
Changes mergeTakes (const Document&, const String& trackId, const String& file, double source, const std::vector<Take>&);

struct PlayedNote
{
    int pitch = 60, velocity = 100;
    double start = 0, length = 0;       ///< beats of the project
    double was = -1, wasLength = -1;    ///< before it was quantised
};
/** One value of a controller, see "cc" in Document.cpp. */
struct PlayedControl
{
    String key;
    double start = 0, value = 0;        ///< beats of the project; 0 to 1
};
/** Puts played notes on a MIDI track: into the clip that is there, or into a new one that covers the range (beats).
    Controllers take the place of the same ones that are there already, as long as they moved. */
Changes addPlayed (const Document&, const String& trackId, double startBeat, double endBeat, const std::vector<PlayedNote>&, const std::vector<PlayedControl>& = {});
/** The same as a take of its own, like addTakes and mergeTakes for sound: a new clip that covers the range. Merging, what it covers
    moves to a new playlist; otherwise the playlist that was heard stays as it is, and the new clip lies in a copy. */
Changes addPlayedTake (const Document&, const String& trackId, double startBeat, double endBeat, const std::vector<PlayedNote>&, const std::vector<PlayedControl>&, bool merge);
/** Into a clip. Its start is counted from there. */
Change addNote (const String& clip, const PlayedNote&);
Change addControl (const String& clip, const PlayedControl&);

/** Cuts an audio or MIDI clip in two at a beat of the project. */
Changes split (const Document&, const String& clipId, double beat);

/** New edges for a clip, in project beats. Audio can't be pulled past its source file. */
Changes trim (const Document&, const String& clipId, double newStartBeat, double newEndBeat);

/** Adds crossfades where a clip overlaps its neighbours once the given changes are applied. */
Changes withCrossfades (const Document&, Changes, const String& clipId);

/** The fade at a joint that nobody asked for: just long enough that it doesn't click. Seconds. */
constexpr double microFade = 0.005;
/** What becomes of the audio that the given clips lie on once the changes are applied: it is cut away, and each joint gets a micro fade.
    Clips that lay over each other before and still do so in the same way keep their crossfade.
    @param trimmed  only edges were pulled: a crossfade that was there changes its length instead */
Changes placeOver (const Document&, Changes, const std::set<String>& clips, bool trimmed = false);
/** The clips whose place the changes set. */
std::set<String> movedBy (const Changes&);

/** A clip that was copied, with its notes and controllers. */
struct Clipping
{
    String type;
    Props props;
    std::vector<Props> notes;
    std::vector<String> ids;        ///< of the notes, because a repeat names the note that it repeats
};
Clipping copyClip (const Document&, const String& clipId);
/** Puts it on a track: audio goes into the active playlist. Empty if the kinds don't match. */
Changes paste (const Document&, const Clipping&, const String& trackId, double beat);
/** The same in a lane that is known to fit. */
Changes pasteInto (const Clipping&, const String& lane, double beat);

Changes duplicateClip (const Document&, const String& clipId);

/** Where clips would be moved to ("start", "parent"): puts copies there instead. "added" gets them. */
Changes copyTo (const Document&, const std::map<String, Props>& places, std::set<String>* added = nullptr);

/** Joins neighbours that a cut made out of one clip. Leaves alone what does not fit together. */
Changes heal (const Document&, const std::set<String>& clips);
/** Where two clips meet inside the range, both are pulled over the whole range and faded into each other.
    A single edge inside it gets a fade up to there. */
Changes fadeRange (const Document&, const String& lane, Span range);

/** Where a clip meets the next one (atEnd) or the one before: the time they share, or a point if they only touch. */
std::optional<Span> jointOf (const Document&, const Entity& clip, bool atEnd);
/** Makes the crossfade at a joint longer or shorter by this many seconds on each side of its middle.
    It ends where one of the clips has no more sound. */
Changes stretchJoint (const Document&, const Entity& clip, bool atEnd, double seconds);
/** Two clips that lie over each other here. */
struct Cross
{
    String first, second;
    Span span;                  ///< seconds
};
std::optional<Cross> crossAt (const Document&, const String& playlist, double seconds);
/** Where they lie over each other now. Nothing if they don't. */
std::optional<Span> crossOf (const Document&, const String& first, const String& second);
/** Takes a crossfade away: the two clips meet in its middle, without a fade. */
Changes removeCross (const Document&, const String& first, const String& second);
/** Moves a crossfade along the song, by seconds: one clip gets longer and the other shorter, and the sound stays where it is.
    The crossfade keeps its length. It ends where a clip has no more sound, or where its other fade begins. */
Changes moveCross (const Document&, const String& first, const String& second, double seconds);
/** The next beginning or end of a clip in these lanes, in beats. "direction" is 1 or -1. */
std::optional<double> nextEdge (const Document&, const std::vector<String>& lanes, double beat, int direction);

// ---- several clips, or a stretch of time on several tracks. A lane is a playlist, or a MIDI track itself
/** Cuts whatever is under this beat in a lane. */
Changes cutLane (const Document&, const String& lane, double beat);
/** Like clearRange, for MIDI as well. */
Changes clearLane (const Document&, const String& lane, Span range);

/** Several clips that were copied, and how they lie to each other. */
struct Block
{
    struct Part
    {
        int lane = 0;           ///< counted from the first track
        double start = 0;       ///< beats after the beginning of the block
        Clipping clip;
    };
    std::vector<Part> parts;
    double length = 0;          ///< beats
    bool isEmpty() const        { return parts.empty(); }
};
/** Where each track stands in the window, from the top: its lanes count from the first of these. */
using TrackOrder = std::vector<String>;
Block copyClips (const Document&, const std::set<String>& clips, const TrackOrder&);
Block copyRange (const Document&, const std::vector<String>& lanes, Span range, const TrackOrder&);
/** Puts a block on a track and those below it, in place of what is there. Skips tracks of the wrong kind.
    "added" gets the new clips. */
Changes paste (const Document&, const Block&, const String& trackId, double beat, const TrackOrder&, std::set<String>* added = nullptr);
// ---- the tempo curve
Changes addTempo (const Document&, double beat, double bpm, const String& id);
/** The last one leaves its tempo to the whole song. */
Changes deleteTempo (const Document&, const String& id);
Changes clearTempo (const Document&);
/** Replaces a part of the curve with a drawn one. Before and after, it stays as it was. */
Changes writeTempo (const Document&, const std::vector<draw::Dot>&);

/** The track that a lane belongs to. */
String trackOf (const Document&, const String& lane);
/** From the beginning of the first clip to the end of the last. */
Span extentOf (const Document&, const std::set<String>& clips);
} // namespace nd::edits
