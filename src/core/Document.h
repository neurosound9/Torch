#pragma once
#include "Tempo.h"
#include <juce_core/juce_core.h>
#include <map>
#include <set>
#include <vector>

/** The shared project.

    A document is a flat set of entities (project, tracks,
    playlists, clips, notes, effects). Every
    participant and the server hold one, and they stay identical because they
    all apply the same transactions in the order chosen by the server.

    All values are normalised on the way in (types, ranges, six decimals), so a
    value that has travelled through JSON is bit-identical on every machine.
*/
namespace nd
{
using juce::String;
using juce::var;

using Props = std::map<String, var>;

struct Entity
{
    String id, type;
    String author;      ///< user who created it
    Props props;        ///< always complete: missing values are filled with defaults

    double num (const char* key) const;
    String str (const char* key) const;
    bool   flag (const char* key) const;
    String parent() const                       { return str ("parent"); }

    bool operator== (const Entity& o) const     { return id == o.id && type == o.type && author == o.author && props == o.props; }
};

/** An audio track, or a pad: its playlists hold audio. */
bool holdsAudio (const Entity& track);

struct Change
{
    enum class Kind { add, set, del };

    Kind kind = Kind::set;
    String id;
    String type;        ///< add only
    String author;      ///< add only. Empty means "whoever sends it"; kept when undo restores something
    Props props;        ///< add, set

    static Change add (String id, String type, Props);
    static Change set (String id, Props);
    static Change del (String id);

    var toVar() const;
    static bool fromVar (const var&, Change&);
};

using Changes = std::vector<Change>;

struct Transaction
{
    String uid;         ///< unique, used to recognise a transaction that is sent again after a reconnect
    String author;
    Changes changes;
    juce::int64 base = 0;   ///< number of the last transaction its author had seen
    juce::int64 seq = 0;    ///< its own number, given by the server

    var toVar() const;
    static bool fromVar (const var&, Transaction&);
};

class Document
{
public:
    static constexpr const char* projectId = "project";
    static constexpr const char* masterId = "master";       ///< the track that everything runs into. Always there

    Document();

    const Entity* find (const String& id) const;
    const std::map<String, Entity>& all() const         { return entities; }
    const Entity& project() const                       { return entities.at (projectId); }
    /** How beats and seconds belong together. */
    const TempoMap& tempo() const                       { return tempoMap; }
    /** What was drawn in a sound file, or nullptr. Draw.h says more. */
    struct Drawn
    {
        std::vector<String> ids;        ///< in the order they were made
        String sound;                   ///< the name of the changed copy
    };
    const Drawn* drawnIn (const String& file) const     { auto i = drawn.find (file); return i == drawn.end() ? nullptr : &i->second; }
    std::vector<const Entity*> tempoPoints() const;     ///< in the order of the song
    std::vector<const Entity*> tempoMarkers() const;    ///< the markers that change the tempo, in the order of the song

    std::vector<const Entity*> childrenOf (const String& parentId) const;
    std::vector<const Entity*> tracks() const;          ///< sorted by their "order", without the master
    std::vector<const Entity*> tracksAndMaster() const; ///< the same with the master at the end
    const Entity& master() const                        { return entities.at (masterId); }
    std::vector<const Entity*> playlistsOf (const String& trackId) const;
    std::vector<const Entity*> insertsOf (const String& trackId) const;
    std::vector<const Entity*> childrenOfType (const String& parentId, const char* type) const;     ///< sorted by "order"
    const Entity* activePlaylist (const String& trackId) const;     ///< audio tracks: the one with the clips that are heard, or nullptr
    /** Also of a MIDI track. There it is only the name of what lies on the track itself. */
    const Entity* heardPlaylist (const String& trackId) const;

    /** Applies a transaction. Changes that no longer make sense, such as an edit to
        something another person has deleted, are skipped in the same way everywhere.
        Returns the ids that were touched. */
    std::set<String> apply (const Transaction&);

    /** Changes that would put everything back after apply() of the given ones. */
    Changes inverseOf (const Transaction&) const;

    /** What turns this document into the other one. */
    Changes changesTo (const Document& other) const;

    /** Makes values canonical, drops unknown ones. Returns false if the type is unknown. */
    static bool normalise (const String& type, Props&, bool fillDefaults);

    var toVar() const;
    static bool fromVar (const var&, Document&);

    /** Text that is equal exactly when two documents are equal. */
    String fingerprint (const std::set<String>& without = {}) const;

    bool operator== (const Document& o) const           { return entities == o.entities; }

    static bool isValidFileName (const String&);        ///< "<sha256>.<ext>"
    /** Also pictures, videos and the like, which are sent in the chat. Never programs. */
    static bool isValidSharedFile (const String&);

private:
    Change settled (const Change&) const;

    std::map<String, Entity> entities;
    std::map<String, std::set<String>> children;
    TempoMap tempoMap;
    void readTempo();
    std::map<String, Drawn> drawn;
    void readDrawn();

    bool parentIsValid (const String& type, const String& parent) const;
    void collect (const String& id, std::vector<String>& out) const;
    void erase (const String& id);
};

String newId();
/** A "colour" below this is one of the usual ones, otherwise it is this plus 0xRRGGBB. */
constexpr int anyColour = 16;
/** The colours that new tracks get one after the other, as 0xRRGGBB. */
constexpr int numTrackColours = 24, numTrackShades = 6;
constexpr int trackPalette[numTrackColours]
{
    0xd2f45b, 0xa4ea82, 0x66e5b6, 0x5bdbe2, 0x8ea6f7, 0xb790f1, 0xef87cb, 0xff879b, 0xff9973, 0xffba67, 0xf9d673, 0xe9e87a,
    0xbbdd75, 0x95d493, 0x78cdb2, 0x75c5d6, 0x97a6dd, 0xae98d8, 0xd893bd, 0xe7909d, 0xeb9f86, 0xe9b580, 0xe5c981, 0xd5da89
};
/** One of them (0 to 23) as it is, with shade 0, or in one of its six other brightnesses, 1 (lightest) to 6 (darkest). 0xRRGGBB */
int trackShade (int base, int shade);
/** The "colour" of the track that was made as number 0, 1, ...: the palette, then all of it in the next brightness, and after all seven from the beginning. */
double trackColour (int number);
/** The number that the next track gets. It is counted on in the project, also when tracks are deleted. */
int nextTrackNumber (const Document&);
} // namespace nd
