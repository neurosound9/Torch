#pragma once
#include "Air.h"
#include "ChatLog.h"
#include "Transfer.h"
#include "Wire.h"
#include "../core/Conflict.h"
#include <thread>
#include <unordered_set>

namespace nd
{
/** Hosts one project.

    Puts everybody's transactions into one order, keeps them on disk, stores the
    audio files and passes on transport and presence. Runs inside the app of the
    person who hosts, or on its own as TorchServer. When two people collide,
    the host's edit stands (see HostRule).
*/
class Server : private juce::Thread
{
public:
    /** Somebody else becomes the host: no edits any more, or they would be lost with this server. */
    void setClosing (bool b)        { closing = b; }

    struct Options
    {
        juce::File folder;          ///< see ProjectFolder.h
        juce::String password;
        int port = defaultPort;     ///< 0 picks a free one
        juce::String localAddress;  ///< empty: all interfaces
        juce::String hostKey;       ///< whoever signs in with it is the host. Empty: whoever has been here longest
        juce::File project;         ///< one of several project files in the folder. Empty: the usual one, or a new one
        double backupMinutes = 5;
        bool hasDoor = false;       ///< somebody is there to answer those who knock (see Nearby.h)
    };

    explicit Server (Options);
    ~Server() override;

    /** Loads the project and starts listening. */
    juce::Result start();
    void stop();

    /** For the tests: bytes in a second that each connection gets of a file at most. 0: as many as there is room for. */
    static std::atomic<int> slowness;

    /** How often a copy of the project goes into its Backups folder, if something has been changed. */
    void setBackupMinutes (double m)    { backupMinutes = m; }

    int getPort() const                 { return listener.getBoundPort(); }
    int getNumPeople();
    juce::String fingerprint();
    std::shared_ptr<ProjectFolder> folder() const   { return files; }
    juce::File file() const             { return projectFile; }

    /** Somebody who asks to be let in without an invite. */
    struct Visitor
    {
        int id = 0;
        juce::String name, computer;
        bool operator== (const Visitor& o) const    { return id == o.id; }
    };
    std::vector<Visitor> getVisitors();
    void answerVisitor (int id, bool letIn);
    /** Files before everything else on the line of this computer, see Room. */
    void setFilesFirst (bool b)                     { line->filesFirst = b; }
    /** Whoever is let in can come back over the internet too. */
    void setInternetId (const juce::String&);

private:
    struct Connection;

    const Options options;
    const std::shared_ptr<ProjectFolder> files = std::make_shared<ProjectFolder>();
    juce::File projectFile;
    String projectId;
    juce::StreamingSocket listener;
    AirServer air;                      // has a lock of its own, always taken before the one below
    std::mutex lock;                    // guards everything below
    std::vector<std::shared_ptr<Connection>> connections;
    Document document;
    std::unordered_set<std::string> knownUids;
    std::deque<std::string> uidOrder;
    std::unique_ptr<juce::FileOutputStream> journal;
    juce::int64 journalStart = 0, backedUpAt = 0;       // backedUpAt: a number of a transaction
    double lastBackup = 0;
    std::atomic<double> backupMinutes { 5 };
    HostRule hostRule;
    juce::int64 lastSeq = 0;
    juce::var transport;
    int nextPersonId = 1;
    std::vector<Visitor> visitors;
    juce::String internetId;
    std::map<int, bool> answers;        // to visitors, by id

    /** Somebody whose connection broke. For a while they are still one of us, and get everything back when they return. */
    struct Away
    {
        String key, name;
        int id = 0;
        bool hasHostKey = false;
        std::set<String> armed;
        juce::var presence;
        double until = 0;
    };
    std::vector<Away> away;

    // ---- who gets a file from whom, see serveFiles
    struct Door                         ///< where a guest gives files to others
    {
        int port = 0;
        juce::StringArray addresses;
        String internet;
    };
    struct Route
    {
        double began = 0;
        std::vector<int> waiting;       ///< who asked while it was not decided yet
        std::map<int, int> from;        ///< person -> from whom. 0: from here
    };
    std::map<int, Door> doors;
    std::map<int, double> upload;       ///< how fast somebody can send, in bytes in a second, once it is known
    std::map<String, Route> routes;     ///< by file
    std::map<std::pair<int, int>, double> noWay;    ///< (who, from whom): did not work, and when
    double given = 0, givenSince = 0, ownUpload = 0;
    int giving = 0;                     ///< files that are going out from here at the moment
    const std::shared_ptr<Meter> line = std::make_shared<Meter>();      ///< of this computer, without what stays on it
    Room room (Meter::Way w) const                  { return line->room (w, talking, line->filesFirst); }
    std::atomic<bool> talking { false };            ///< live sound is going around: files leave room for it
    int sourceFor (const String& file, int person, bool direct);
    void plan (Route&);
    void gave (int bytes);
    std::set<std::string> uploading;    // partial files in use
    std::set<String> observers;         // by name: they may only listen, watch and point
    std::atomic<bool> closing { false };
    std::set<String> wantsHush;         // by name: soon the same for some seconds, see hush()
    std::map<String, double> hushes;    // until when
    static constexpr double hushedFor = 10000;
    void hush (Connection&, int person);
    double hushLeft (const String& name) const;
    void lookAfterHushes();
    juce::var sharedView, sharedPlace, sharedModes;  // of those who work together: what they see, and where they are
    std::set<String> openWindows;       // and the plugins that are open for all of them
    int placeHolder = 0;                // who moves it; the others have to wait until that hand rests
    double placeHeldUntil = 0;
    ChatLog chat;

    void run() override;
    void lookAfterPeople();
    void serve (Connection&);
    void serveSession (Connection&, const juce::var& hello);
    void serveFiles (Connection&);
    void serveKnock (Connection&, const juce::var& hello);
    void serveVoice (Connection&, const juce::var& hello);
    void passOn (Connection& from, const unsigned char* sound, size_t);
    void serveVideo (Connection&, const juce::var& hello);
    void showOn (Connection& from, const juce::MemoryBlock& picture);
    void tellWatching (int person, int slot);
    bool receiveFile (Connection&, const juce::var& request);
    bool sendFile (Connection&, const juce::var& request, Pace&);
    juce::var whoGives (const juce::var& request);

    juce::Result load();
    bool saveSnapshot();
    void backUpNowAndThen();
    juce::File journalFile() const      { return files->data().getChildFile (projectFile.getFileNameWithoutExtension() + ".journal"); }
    juce::File chatFile() const         { return files->data().getChildFile ("chat.jsonl"); }
    void commit (Connection&, const juce::var& tx);
    void say (Connection&, const juce::var& chatMessage);
    void remind (const juce::var& messages);
    bool isHost (const Connection&) const;
    void rememberUid (const juce::String&);
    void broadcast (const juce::var&, const Connection* except = nullptr);
    void broadcastPeople();
    /** What only matters now, see LiveLane. */
    void broadcastLive (const String& key, const juce::var&, const Connection* except);
    void placeCame (Connection&, const juce::var&);
    void arm (Connection&, const juce::var& tracks);
    /** From the host only. */
    void observe (Connection&, int person, bool on);
    void freeTrack (Connection&, const String& track);
    std::shared_ptr<Connection> personCalled (int id) const;
};
} // namespace nd
