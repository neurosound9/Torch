#pragma once
#include "Document.h"

/** Where the sound of a track goes, and how tracks belong together.

    Aux tracks, folders and the master are buses: they have no clips and play what is sent to them.
    A track's "output" names a bus. Without one its sound goes to the folder that it is in, or to the
    master. A folder's fader and inserts therefore work on everything inside.

    Two people can make changes at the same time that only together form a circle. resolve() then
    leaves the later connection out, the same one on every computer.
*/
namespace nd::routing
{
/** What somebody sends to the others live. Its owner chooses what goes in; for the others it is a channel without an input. */
bool isRemote (const Entity& track);
bool isBus (const Entity& track);
/** A MIDI track: it holds clips with notes. */
bool playsNotes (const Entity& track);
/** A MIDI track whose notes are played by the pads inside it, see Pads.h. It sums them like a folder. */
bool isRack (const Entity& track);
/** Whether there are tracks inside: a folder or a rack. */
bool holds (const Entity& track);
/** Silent and without its plugins, by itself or with a folder around it. */
bool isInactive (const Document&, const String& trackId);

/** The folder a track is in, or nothing. */
String folderOf (const Document&, const String& trackId);

struct Place
{
    const Entity* track;
    int depth;
};
/** The tracks in the order they are shown: every folder is followed by what is in it. */
std::vector<Place> tree (const Document&);
/** Everything inside a folder, at any depth, in the order shown. */
std::vector<String> inside (const Document&, const String& folderId);

struct Graph
{
    std::map<String, String> output;        ///< track -> bus. The master itself is not in it
    std::vector<const Entity*> sends;       ///< those that lead somewhere
    std::vector<const Entity*> keyed;       ///< inserts whose sidechain input is fed by another track, "keyFrom"

    /** Whether the sound of one track arrives at the other one. */
    bool reaches (const String& from, const String& to) const;
};
Graph resolve (const Document&);

/** What has to sound while these tracks are soloed: they, the buses behind them, and whatever feeds a soloed bus. */
std::set<String> audible (const Graph&, const std::set<String>& solo);

/** The active group of a track, if it links this ("mix" or "edit"), and the tracks in it. Always with the track itself. */
std::vector<String> linked (const Document&, const String& trackId, const char* what);
/** The clips that belong to this one in an edit group: at the same place and as long. Without itself. */
std::vector<String> partners (const Document&, const String& clipId);
} // namespace nd::routing

namespace nd::edits
{
constexpr int maxSends = 20;

/** The sound of this track, behind its inserts and its fader, feeds the sidechain input of an insert. Its own mute does not matter.
    Nothing as the track: its input is free again. Empty if it would lead in a circle. */
Changes setSidechain (const Document&, const String& insertId, const String& trackId);
/** Whether a plugin on this track listens to another track. */
bool isKeyed (const Document&, const String& trackId);

/** "master" is written down as well, so that a track in a folder can go past it. Nothing: the folder it is in. */
Changes setOutput (const Document&, const String& trackId, const String& busId);
/** Empty if the send is there already or would lead in a circle. */
/** The same send, with its level and its automation, to another bus. */
Changes moveSend (const Document&, const String& sendId, const String& busId);
Changes addSend (const Document&, const String& trackId, const String& busId, String* newSendId = nullptr);
/** The same as placeInsert. Empty if the track sends there already. */
Changes placeSend (const Document&, const String& sendId, const String& trackId, int before, bool copy);

/** Moves tracks to just before another one, or to the end, into a folder or out of it.
    Impossible moves, such as a folder into itself, are left out. */
Changes moveTracks (const Document&, std::vector<String> tracks, const String& before, const String& folder);
/** A folder around tracks, where the first of them was. */
Changes putInFolder (const Document&, const std::vector<String>& tracks, const String& name, String* newFolderId = nullptr);
/** Deletes tracks. What was in a deleted folder moves up to where the folder was. */
Changes deleteTracks (const Document&, const std::vector<String>& tracks);
/** With clips, playlists, plugins, sends and automation, next to the original. */
Changes duplicateTracks (const Document&, const std::vector<String>& tracks);

/** The files of an audio track's clips, in all its playlists. */
std::set<String> filesOf (const Document&, const String& trackId);
/** Two tracks for one with stereo files, below it: the left channel, heard on the left, and the right one. They sound as loud as
    the original without its plugins, which stay there. The original is muted. The clips play one channel of the same files, so nothing has to be made or sent.
    Files in "mono" have only one channel anyway. */
Changes splitToMono (const Document&, const String& trackId, const std::set<String>& mono);

Changes groupTracks (const Document&, const std::vector<String>& tracks, const String& name);
/** Takes tracks out of their groups. Groups that have less than two tracks then go away. */
Changes ungroup (const Document&, const std::vector<String>& tracks);

/** Carries a change of clips over to their partners in the edit group. A track without a partner takes part with its clip that
    begins or ends at the same place, for fades and crossfades. */
Changes forPartners (const Document&, const Changes&);
/** The same for clips that are moved, trimmed, muted or deleted. On tracks without a partner it goes by the place in the song, as in
    Pro Tools: whatever lies there is cut out and moves too, or goes.
    @param copying  the clips stay where they are and copies of them go there: then this has the copies of what has no partner */
Changes forGroup (const Document&, const Changes&, bool copying = false);
/** The lanes that are edited together with that of a clip, which have no partner for it. */
std::vector<String> lanesWithout (const Document&, const String& clipId);
/** These clips with their partners, and what lies beside them on tracks without: "scratch" gets the cuts that this needs. */
std::set<String> withMates (Document& scratch, const std::set<String>& clips);
} // namespace nd::edits
