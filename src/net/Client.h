#pragma once
#include "../core/Loop.h"
#include "ChatLog.h"
#include "FileSync.h"
#include "PeerShare.h"
#include "../core/History.h"
#include <functional>
#include <vector>

namespace nd
{
/** One person's side of a session.

    Edits show at once and are sent to the server. Until the server confirms them
    they are kept as pending and re-applied on top of whatever arrives from others.
    An edit that collides with the host's is cancelled and the host's version shows.
    While the connection is down one can go on working; everything is sent on return.

    All public functions belong to one thread (the message thread in the app), and
    callbacks only come out of pump().
*/
class Client
{
public:
    enum class State { connecting, online, offline, refused };

    struct Person
    {
        int id = 0;
        String name;
        bool host = false;
        double beat = -1;                   ///< of their own transport, below 0 while they follow the shared one
        double speed = 0, at = 0;           ///< how fast it goes on, 1 as usual, and when it was there, by the server's clock in ms
        String track, selected;
        juce::uint32 voice = 0;             ///< the number of their voice in the voice chat, 0 if they are not there
        juce::StringArray recording;        ///< tracks they are recording on at this moment
        std::optional<double> sounds;       ///< what is heard there: the place in the song less the server's clock, in ms. Only if somebody needs it
        double since = 0;                   ///< the beat where that began
        bool alone = false;                 ///< they do not follow what the others see
        bool weak = false;                  ///< nothing has come from them for a while, or their connection broke. They may be back
        bool observer = false;              ///< may only listen, watch and point
        var health;                         ///< how their connection and their files are, see Session::Health
        std::set<String> armed;             ///< tracks that belong to them for recording
        struct Video { int slot = 0; String title; bool isScreen = false; bool operator== (const Video&) const = default; };
        std::vector<Video> videos;          ///< what they show at the moment
        std::set<String> listens;           ///< tracks where they hear what somebody else plays into them
    };

    struct Transport
    {
        bool playing = false;
        double beat = 0;        ///< position at time "at"
        double at = 0;          ///< server clock, ms
        String by;
        Loop loop;
    };

    /** The host key is what makes the person who started the session the host. */
    Client (ServerAddress, String userName, std::shared_ptr<ProjectFolder>, String hostKey = {});
    Client (ServerAddress a, String userName, const juce::File& folder, String hostKey = {})
        : Client (std::move (a), std::move (userName), std::make_shared<ProjectFolder> (folder), std::move (hostKey)) {}
    ~Client();

    /** Handles everything that arrived. Call often. */
    void pump();

    const Document& document() const                { return view; }
    const String& userName() const                  { return name; }
    State getState() const                          { return state; }
    String getRefusal() const                       { return refusal; }
    /** How often every address of the host was tried in vain since the last time one worked. */
    int getAttempts() const;
    int getNumUnsent() const                        { return (int) pending.size(); }
    const std::vector<Person>& getOthers() const    { return others; }
    bool amHost() const                             { return host; }
    int myId() const                                { return me; }
    int getRoundTripMs() const                      { return juce::roundToInt (bestRoundTrip); }
    /** How long it takes at the moment, where the other one is the best of the last minute. */
    double getPing() const                          { return recentRoundTrip; }
    /** "Audio/Vocal 1.flac", or nothing if the host has not said so. */
    String placeAtHost (const String& file) const   { const auto i = placesThere.find (file); return i != placesThere.end() ? i->second : String(); }
    FileSync& files()                               { return fileSync; }
    ProjectFolder& folder()                         { return *projectFolder; }
    /** What this computer gives on to other guests, for tests. nullptr: nothing yet. */
    const PeerShare* sharing() const                { return peers.get(); }
    /** The number and the name of the project, once we are signed in. */
    String projectId() const                        { return project; }
    String projectTitle() const                     { return title; }
    juce::int64 sequence() const                    { return lastSeq; }
    /** Signed in to this project for the first time, or to another one than before: the folder has to be opened
        now, if it is not open yet. */
    std::function<void()> onProject;

    void perform (Changes, const String& mergeKey = {});
    /** An edit made by the program, not by the person: undo skips it. */
    void performQuietly (Changes);
    void undo();
    void redo();
    bool canUndo() const                            { return history.canUndo(); }
    bool canRedo() const                            { return history.canRedo(); }
    /** What can be undone, kept with the project by whoever owns this. */
    const History& undoHistory() const              { return history; }
    void setUndoHistory (History h)                 { history = std::move (h); }

    /** Imports a file and shares it. Returns its shared name, or an empty string. */
    String addFile (const juce::File&, ProjectFolder::Kind, const String& title = {});
    String addAudioFile (const juce::File& f)       { return addFile (f, ProjectFolder::Kind::audio); }
    /** Shares the state of a plugin as a file, called like the plugin. Returns its shared name, or an empty string. */
    String addState (const juce::MemoryBlock&, const String& title = {});

    /** Fetches a file that is not fetched by itself: the finished sound of a track. */
    void fetch (const String& file);

    void setTransport (bool playing, double beat, const Loop& = {});
    /** A new loop while it plays: nobody stops for it. "beat": where the transport is now, or should go on. */
    void setLoop (double beat, const Loop&);
    const Transport& transport() const              { return shared; }
    /** Files before everything else on the line of this computer, see Room. */
    void setFilesFirst (bool b)                     { address.meter->filesFirst = b; }
    bool isFilesFirst() const                       { return address.meter->filesFirst; }
    /** Where the shared transport is at this moment, in beats. */
    /** For whoever is "late" by some milliseconds. */
    double sharedBeat (double late = 0) const;
    /** Where the playhead of somebody is at this moment, whether they follow the shared transport or have their own. */
    double beatOf (const Person&) const;
    double serverNow() const                        { return monotonicMs() + clockOffset; }

    void sendPresence (double beat, const String& track, const String& selected, const juce::StringArray& recording, double since = 0, bool alone = false, const var& health = {}, double speed = 0, std::optional<double> sounds = {});
    const Person* personCalled (int id) const;
    /** Whoever has this track for recording, if it is not me. */
    const Person* ownerOf (const String& track) const;

    std::function<void (const std::set<String>& ids)> onDocument;
    /** What somebody did, also this person here, in the order of the server. The document is as it was before. */
    std::function<void (const Document& before, const Transaction&)> onEdits;
    std::function<void()> onTransport, onPeople, onState;
    /** One of my edits collided with the host's and was cancelled. */
    std::function<void()> onOverruled;
    // ---- what those who work together see. The last state of all three is kept here, for whoever joins them later
    /** The columns, heights and hidden tracks changed. */
    std::function<void()> onView;
    /** Scrolled or zoomed, or the mixer opened. */
    std::function<void()> onPlace;
    std::function<void (const String& insert, bool open)> onWindow;
    void sendView (const var&);
    void sendPlace (const var&);
    /** What the playback line does, for all whose transport is the shared one. */
    std::function<void()> onModes;
    void sendModes (const var&);
    const var& sharedModes() const                  { return seenModes; }
    void sendWindow (const String& insert, bool open);
    const var& sharedView() const                   { return seenView; }
    const var& sharedPlace() const                  { return seenPlace; }
    const std::set<String>& openWindows() const     { return windows; }

    /** Something that is only worth seeing now, such as a clip in somebody's hand. A newer one under the same key
        replaces what has not been sent yet. */
    void sendLive (const String& key, const var&);
    std::function<void (int from, const String& key, const var&)> onLive;

    // ---- who records where
    /** All of my tracks. The first who arms one has it. */
    void sendArmed (const std::set<String>& tracks);
    /** Somebody had it before me ("by"), or the host has taken it away from me (nobody). */
    std::function<void (const String& track, const String& by)> onTrackLost;
    /** For the host. */
    void setObserver (int person, bool);
    /** For ten seconds that person is out of the voice chat and an observer, after a recording that goes on. */
    void hush (int person);
    bool isHushed() const;
    void freeTrack (const String& track);
    bool amObserver() const                         { return observer || isHushed(); }

    /** A word from somebody's program to mine. */
    struct Note
    {
        int from = 0;
        String what, track, text;
    };
    std::function<void (const Note&)> onNote;
    /** To one person, or with 0 to everybody else. */
    void sendNote (int to, const String& what, const String& track, const String& text = {});

    // ---- the text chat
    struct ChatMessage
    {
        String id, from, text;
        juce::int64 time = 0;               ///< ms since 1970, by the server's clock. 0: not sent yet
        String file, title;                 ///< an attachment: its shared name, and what it was called
        juce::int64 size = 0;
        String to;                          ///< whom it is addressed to: the text begins with this name
    };
    const std::vector<ChatMessage>& chat() const    { return messages; }
    /** While offline it waits. */
    void say (const String& text, const String& file = {}, const String& title = {}, juce::int64 size = 0, const String& to = {});
    /** Attachments have connections of their own, so that a long video does not hold up the audio. */
    FileSync& chatFiles()                           { return attachments; }
    /** Something new, or an old one that has been sent now. */
    std::function<void (const ChatMessage&, bool isNew)> onChat;

    std::function<void (const String& name)> onFile;    ///< a file is now in the local folder

private:
    class Link;

    const ServerAddress address;
    const String name;
    const std::shared_ptr<ProjectFolder> projectFolder;
    FileSync fileSync, attachments;
    String project, title;
    std::vector<ChatMessage> messages;
    void said (const var&, bool isNew);
    ChatLog log;                        ///< my own copy. The host has the one of the server
    void openLog();

    const bool hosts;                   ///< it runs on this computer
    std::unique_ptr<PeerShare> peers;
    String doorTold;
    double offlineSince = 0;
    std::set<String> seenFiles;         ///< that were in the project at some time
    std::set<String> droppedUploads;
    void followPeers();
    void dropUnused();

    Document confirmed, view;
    std::deque<Transaction> pending;
    History history;
    State state = State::connecting;
    String refusal;
    int me = 0;
    bool host = false, observer = false;
    double hushedUntil = 0;                         // it ends here too when the host has gone meanwhile
    var seenView, seenPlace, seenModes, presence;
    std::set<String> windows, armed;
    LiveLane lane;
    juce::int64 lastSeq = 0;
    std::set<String> recentUids;        // of my own edits, to recognise them when they are overruled
    std::vector<Person> others;
    Transport shared;

    double clockOffset = 0, bestRoundTrip = 0, recentRoundTrip = 0, lastPing = 0;
    std::deque<std::pair<double, double>> clockSamples;     // (round trip, offset)
    std::set<String> wantedFiles;
    std::map<String, String> placesThere;       ///< what files that are still to come are called at the host

    std::unique_ptr<Link> link;

    void handle (const var&);
    void submit (Transaction);
    void rebuildView();
    void changed (const std::set<String>&);
    void requestFiles (const std::set<String>&);
    void setState (State);
};
} // namespace nd
