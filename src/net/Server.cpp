#include "Server.h"
#include "LineTest.h"
#include "InFlight.h"
#include "Nearby.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
std::atomic<int> Server::slowness { 0 };

using juce::String;
using juce::var;
using juce::File;

namespace
{
constexpr size_t maxHello = 4096, maxMessage = 64u << 20;
constexpr juce::int64 maxFileSize = (juce::int64) 8 << 30;
constexpr int helloTimeout = 5000, silenceTimeout = 40000, fileIdleTimeout = 60000;
constexpr size_t maxVoicePacket = 4096, voiceBacklog = 6000, inputBacklog = 24000;   // backlogs: about a second
constexpr size_t maxPicture = 4 << 20;
constexpr int videosEach = 2;
constexpr size_t rememberedUids = 20000;
constexpr int maxConnections = 64;
constexpr double weakAfter = 6000;      // ms without a sign of life
constexpr double comesBackWithin = 60000;       // ms in which somebody whose connection broke is still one of us
constexpr double decidesAfter = 300;    // ms to see who else wants a file, before it is decided who gets it from whom
constexpr juce::int64 worthPassingOn = 1 << 20;
constexpr double tryAgainAfter = 300000;         // ms until somebody is asked again who could not be reached
constexpr double usualUpload = 300000;  // bytes in a second, as long as nothing is known
constexpr double placeRest = 700;       // ms until somebody else can move what all of them see
constexpr double startDelayMs = 300;    // time for "play" to reach everyone before playback starts
}

struct Server::Connection
{
    explicit Connection (std::unique_ptr<juce::StreamingSocket> s) : socket (std::move (s)) {}

    ~Connection()
    {
        socket.close();
        if (thread.joinable())
            thread.join();
    }

    FrameSocket socket;
    std::unique_ptr<SendQueue> sender;      // only for session connections
    std::thread thread;
    std::atomic<bool> finished { false };
    int personId = 0;                       // 0 until signed in to the session
    juce::uint32 voiceId = 0;               // 0 unless this carries live sound
    int soundOf = 0;                        // who sends what it carries; 0 for the voice chat
    String soundTrack;                      // where: a track they are armed on, or their remote track
    String ticket;                          // for datagrams, see Air.h
    int listener = 0;                       // who hears it there
    bool sendsSound = false;
    bool onThisComputer = false;            // the sound of the host's own program, which does not go over the line
    int videoOf = 0, videoSlot = 0;         // 0 unless this carries video: whose it is, and which of theirs
    bool sendsVideo = false;
    String videoTitle;
    bool isScreen = false;
    InFlight flight;                        // to somebody who watches
    bool needsKey = false;                  // they missed something, or have only just come
    String name;
    bool hasHostKey = false;
    bool observer = false;
    std::atomic<bool> hushed { false };     // for some seconds they may only listen, see Server::hush
    String key;                             // tells the server who comes back
    bool leaves = false;                    // they said so, or are here again already
    bool weak = false;                      // nothing has been heard for a while
    std::atomic<double> heard { 0 };
    std::set<String> armed;                 // tracks that belong to them for recording
    var presence;
    LiveLane lane;
};

Server::Server (Options o) : juce::Thread ("Torch server"), options (std::move (o))
{
    transport = message ("transport", { { "playing", false }, { "beat", 0.0 }, { "at", 0.0 } });
}

Server::~Server()       { stop(); }

juce::Result Server::start()
{
    if (options.password.isEmpty())
        return juce::Result::fail ("A password is required");

    projectFile = options.project != File() ? options.project : ProjectFolder::projectFileIn (options.folder);
    if (projectFile == File())
    {
        if (options.folder.getChildFile ("project.json").existsAsFile())
            return juce::Result::fail ("This project was made with an older TORCH. Start a new one in another folder");
        projectFile = options.folder.getChildFile (options.folder.getFileName() + ProjectFolder::extension);
    }
    if (auto r = options.folder.createDirectory(); r.failed())
        return r;
    files->open (options.folder);
    if (auto r = load(); r.failed())
        return r;

    if (! listener.createListener (options.port, options.localAddress))
        return juce::Result::fail ("Port " + String (options.port) + " is already in use");

    air.start (options.port != 0 ? options.port : listener.getBoundPort(), options.localAddress);        // without it the sound goes over TCP
    startThread();
    return juce::Result::ok();
}

void Server::stop()
{
    signalThreadShouldExit();
    listener.close();
    stopThread (5000);

    decltype (connections) old;
    {
        const std::lock_guard<std::mutex> l (lock);
        old.swap (connections);
    }
    for (auto& c : old)
        c->socket.close();
    old.clear();                // joins their threads
    air.stop();

    const std::lock_guard<std::mutex> l (lock);
    if (journal != nullptr)
    {
        saveSnapshot();
        journal.reset();
    }
}

int Server::getNumPeople()
{
    const std::lock_guard<std::mutex> l (lock);
    int n = 0;
    for (auto& c : connections)
        n += c->personId != 0 && ! c->finished;
    return n;
}

String Server::fingerprint()
{
    const std::lock_guard<std::mutex> l (lock);
    return document.fingerprint();
}

//==============================================================================
juce::Result Server::load()
{
    const auto log = journalFile();

    if (projectFile.existsAsFile())
    {
        const auto v = juce::JSON::parse (projectFile);
        if ((int) v["version"] > protocolVersion)
            return juce::Result::fail ("This project was made with a newer TORCH: " + projectFile.getFullPathName());
        if (! Document::fromVar (v["entities"], document))
            return juce::Result::fail ("This project is damaged. Older states of it are in Backups: " + projectFile.getFullPathName());
        projectId = v["id"].toString();
        ProjectFolder::keepOld (projectFile, log);
        ProjectFolder::backUp (projectFile);
        if (auto* a = v["uids"].getArray())
            for (auto& u : *a)
                rememberUid (u.toString());
        lastSeq = v["seq"];
        hostRule.fromVar (v["host"]);
    }

    chat.open (chatFile());

    if (log.existsAsFile())
    {
        juce::StringArray lines;
        lines.addLines (log.loadFileAsString());
        for (auto& line : lines)
        {
            // a crash can leave half a line at the end; it was never confirmed to anyone
            Transaction t;
            const auto v = line.isNotEmpty() ? juce::JSON::parse (line) : var();
            if (v.isObject() && Transaction::fromVar (v, t) && knownUids.count (t.uid.toStdString()) == 0)
            {
                hostRule.remember (document, t, v["host"]);
                document.apply (t);
                lastSeq = t.seq;
                rememberUid (t.uid);
            }
        }
    }

    if (projectId.isEmpty())
        projectId = newId();
    backedUpAt = lastSeq;
    lastBackup = monotonicMs();
    backupMinutes = options.backupMinutes;
    if (! saveSnapshot())
        return juce::Result::fail ("Cannot write to " + options.folder.getFullPathName());
    return juce::Result::ok();
}

bool Server::saveSnapshot()
{
    juce::Array<var> uids;
    for (auto& u : uidOrder)
        uids.add (String (u));

    journal.reset();

    // the snapshot is swapped in atomically, and only then is the journal emptied
    const bool saved = ProjectFolder::write (projectFile, document, projectId, message ("project", { { "version", protocolVersion },
                                                                                                     { "seq", lastSeq },
                                                                                                     { "host", hostRule.toVar() },
                                                                                                     { "uids", uids } }));
    const auto log = journalFile();
    if (saved)
        log.deleteFile();

    journal = std::make_unique<juce::FileOutputStream> (log);
    if (journal->failedToOpen())
    {
        journal.reset();
        return false;
    }
    if (journal->getPosition() > 0)
        journal->writeByte ('\n');
    journalStart = journal->getPosition();
    return saved;
}

void Server::backUpNowAndThen()
{
    if (monotonicMs() - lastBackup < backupMinutes * 60000)
        return;
    lastBackup = monotonicMs();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (lastSeq == backedUpAt || ! saveSnapshot())
            return;
        backedUpAt = lastSeq;
    }
    ProjectFolder::backUp (projectFile);
}

void Server::rememberUid (const String& uid)
{
    const auto s = uid.toStdString();
    if (! knownUids.insert (s).second)
        return;
    uidOrder.push_back (s);
    if (uidOrder.size() > rememberedUids)
    {
        knownUids.erase (uidOrder.front());
        uidOrder.pop_front();
    }
}

//==============================================================================
void Server::run()
{
    while (! threadShouldExit())
    {
        const auto ready = listener.waitUntilReady (true, 200);
        if (ready < 0)
            break;

        std::vector<std::shared_ptr<Connection>> gone;      // destroyed outside the lock
        {
            const std::lock_guard<std::mutex> l (lock);
            for (auto i = connections.begin(); i != connections.end();)
            {
                if ((*i)->finished)     { gone.push_back (*i); i = connections.erase (i); }
                else                    ++i;
            }
        }
        gone.clear();
        backUpNowAndThen();
        lookAfterPeople();
        lookAfterHushes();

        if (ready == 0)
            continue;

        std::unique_ptr<juce::StreamingSocket> s (listener.waitForNextConnection());
        if (s == nullptr)
            continue;

        const std::lock_guard<std::mutex> l (lock);
        if (threadShouldExit() || connections.size() >= (size_t) maxConnections)
            continue;

        auto c = std::make_shared<Connection> (std::move (s));
        connections.push_back (c);
        c->thread = std::thread ([this, raw = c.get()]
        {
            serve (*raw);
            raw->socket.close();
            {
                const std::lock_guard<std::mutex> l (lock);
                if (raw->personId != 0 && ! raw->leaves && raw->key.isNotEmpty() && ! threadShouldExit())
                    away.push_back ({ raw->key, raw->name, raw->personId, raw->hasHostKey, raw->armed, raw->presence, monotonicMs() + comesBackWithin });
                raw->finished = true;
            }
            if (raw->videoOf != 0 && ! raw->sendsVideo)
                tellWatching (raw->videoOf, raw->videoSlot);
            if (raw->personId != 0 || raw->voiceId != 0 || raw->sendsVideo)
                broadcastPeople();
        });
    }
}

/** Who has not been heard for a while, and who does not come back. */
void Server::lookAfterPeople()
{
    bool changed = false;
    {
        const auto now = monotonicMs();
        const std::lock_guard<std::mutex> l (lock);
        for (auto& c : connections)
            if (c->personId != 0 && ! c->finished)
                if (const bool weak = now - c->heard > weakAfter; std::exchange (c->weak, weak) != weak)
                    changed = true;
        for (auto i = away.begin(); i != away.end();)
        {
            if (now < i->until)
            {
                ++i;
                continue;
            }
            doors.erase (i->id);
            i = away.erase (i);
            changed = true;
        }
        for (auto i = routes.begin(); i != routes.end();)
            i = now - i->second.began > 3600000 ? routes.erase (i) : std::next (i);
    }
    if (changed)
        broadcastPeople();
}

void Server::serve (Connection& c)
{
    const auto challenge = randomChallenge();
    if (! c.socket.write (message ("challenge", { { "challenge", challenge }, { "version", protocolVersion } })))
        return;

    Frame f;
    if (! c.socket.read (f, helloTimeout, maxHello) || f.kind != FrameKind::json)
        return;

    const auto hello = f.json();
    String problem;
    if ((int) hello["version"] != protocolVersion)
        problem = "version";
    else if (hello["role"].toString() == "knock")
        return serveKnock (c, hello);
    else if (! equalInConstantTime (hello["proof"].toString(), proofOf (options.password, challenge)))
        problem = "password";

    if (problem.isNotEmpty())
    {
        juce::Thread::sleep (300);      // slows down guessing
        c.socket.write (message ("refused", { { "reason", problem } }));
        return;
    }

    const auto role = hello["role"].toString();
    if (role == "files")
        serveFiles (c);
    else if (role == "voice" || role == "input")
        serveVoice (c, hello);
    else if (role == "video")
        serveVideo (c, hello);
    else
        serveSession (c, hello);
}

std::vector<Server::Visitor> Server::getVisitors()
{
    const std::lock_guard<std::mutex> l (lock);
    return visitors;
}

void Server::answerVisitor (int id, bool letIn)
{
    const std::lock_guard<std::mutex> l (lock);
    if (std::any_of (visitors.begin(), visitors.end(), [&] (auto& v) { return v.id == id; }))
        answers[id] = letIn;
}

void Server::setInternetId (const String& id)
{
    const std::lock_guard<std::mutex> l (lock);
    internetId = id;
}

void Server::serveKnock (Connection& c, const var& hello)
{
    Visitor v;
    bool full = true;
    {
        const std::lock_guard<std::mutex> l (lock);
        if (options.hasDoor && visitors.size() < 4)
        {
            full = false;
            v = { nextPersonId++, hello["name"].toString().substring (0, 40), hello["computer"].toString().substring (0, 40) };
            visitors.push_back (v);
        }
    }

    bool letIn = false, answered = full;
    for (int i = 0; i < 120 * 5 && ! answered && ! threadShouldExit(); ++i)
    {
        if (i % 5 == 0 && ! c.socket.write (message ("wait")))
            break;                          // they have gone
        juce::Thread::sleep (200);
        const std::lock_guard<std::mutex> l (lock);
        if (const auto a = answers.find (v.id); a != answers.end())
        {
            answered = true;
            letIn = a->second;
        }
    }
    if (! full)
    {
        const std::lock_guard<std::mutex> l (lock);
        visitors.erase (std::remove (visitors.begin(), visitors.end(), v), visitors.end());
        answers.erase (v.id);
    }

    if (letIn)
    {
        juce::Array<var> addresses;
        for (auto& a : ownAddresses())
            addresses.add (a);
        {
            const std::lock_guard<std::mutex> l (lock);
            if (internetId.isNotEmpty())
                addresses.add (internetId);
        }
        c.socket.write (message ("letin", { { "sealed", Knock::seal (options.password, hello["key"].toString()) }, { "addresses", addresses } }));
    }
    else
        c.socket.write (message ("refused", { { "reason", "no" } }));
}

void Server::serveSession (Connection& c, const var& hello)
{
    {
        // Snapshot and registration under one lock: no transaction can fall in between.
        const std::lock_guard<std::mutex> l (lock);
        c.name = hello["name"].toString().substring (0, 40);
        c.hasHostKey = options.hostKey.isNotEmpty() && equalInConstantTime (hello["hostKey"].toString(), options.hostKey);
        c.observer = ! c.hasHostKey && observers.count (c.name) != 0;
        c.hushed = hushes.count (c.name) != 0;
        c.key = hello["key"].toString().substring (0, 64);
        c.heard = monotonicMs();
        int before = 0;
        if (c.key.isNotEmpty())
        {
            for (auto& old : connections)
                if (old.get() != &c && old->personId != 0 && ! old->finished && old->key == c.key && old->name == c.name)
                {
                    // the old connection has not noticed yet that it is broken
                    before = old->personId;
                    c.armed = old->armed;
                    c.presence = old->presence;
                    old->leaves = true;
                    old->personId = 0;
                    old->socket.close();
                }
            for (auto i = away.begin(); i != away.end(); ++i)
                if (i->key == c.key && i->name == c.name)
                {
                    before = i->id;
                    c.armed = i->armed;
                    c.presence = i->presence;
                    away.erase (i);
                    break;
                }
        }
        c.sender = std::make_unique<SendQueue> (c.socket);
        if (! c.hasHostKey)
            c.sender->meter = line;
        c.lane.send = [q = c.sender.get()] (const var& m) { q->send (m); };
        juce::Array<var> windows;
        for (auto& w : openWindows)
            windows.add (w);
        const auto id = before != 0 ? before : nextPersonId++;
        juce::Array<var> said;
        for (auto& m : chat.all())
            said.add (m);
        c.sender->send (message ("welcome", { { "you", id },
                                              { "project", projectId },
                                              { "title", projectFile.getFileNameWithoutExtension() },
                                              { "chat", said },
                                              { "entities", document.toVar() },
                                              { "seq", lastSeq },
                                              { "transport", transport },
                                              { "view", sharedView },
                                              { "place", sharedPlace },
                                              { "modes", sharedModes },
                                              { "windows", windows },
                                              { "now", monotonicMs() } }));
        c.personId = id;
    }
    broadcastPeople();
    {
        const std::lock_guard<std::mutex> l (lock);
        for (auto& other : connections)
            if (other.get() != &c && other->personId != 0 && ! other->finished && other->presence.isObject())
                c.lane.put ("presence" + String (other->personId), other->presence);
        for (auto& other : away)
            if (other.presence.isObject())
                c.lane.put ("presence" + String (other.id), other.presence);
    }

    Frame f;
    while (c.socket.read (f, silenceTimeout, maxMessage) && f.kind == FrameKind::json)
    {
        const auto m = f.json();
        const auto type = m["t"].toString();
        c.heard = monotonicMs();

        if (type == "bye")
        {
            const std::lock_guard<std::mutex> l (lock);
            c.leaves = true;
            doors.erase (c.personId);
            break;
        }
        if (type == "alive")
        {
            c.sender->send (message ("alive"));
            continue;
        }
        if (type == "door")
        {
            Door d { m["port"], {}, m["internet"].toString() };
            if (auto* list = m["addresses"].getArray())
                for (auto& a : *list)
                    if (d.addresses.size() < 9)
                        d.addresses.add (a.toString().substring (0, 64));
            const std::lock_guard<std::mutex> l (lock);
            doors[c.personId] = d;
            continue;
        }

        if (type == "live" || type == "place" || type == "presence")
            c.sender->send (message ("got"));
        else if (type == "got")
        {
            const std::lock_guard<std::mutex> l (lock);
            c.lane.got();
            continue;
        }

        if (c.observer || c.hushed)
        {
            if (type == "tx")
            {
                c.sender->send (message ("rejected", { { "uid", m["tx"]["uid"] } }));
                continue;
            }
            if (type == "transport" || type == "view" || type == "place" || type == "modes" || type == "window" || type == "arm" || (type == "live" && m["key"].toString() != "mouse" && m["key"].toString() != "transfers"))
                continue;
        }

        if (type == "ping")
        {
            c.sender->send (message ("pong", { { "sent", m["sent"] }, { "now", monotonicMs() } }));
        }
        else if (type == "sizes")
        {
            // of files that they still wait for
            juce::Array<var> files;
            const auto place = folder();
            if (auto* names = m["names"].getArray())
                for (auto& n : *names)
                    if (const auto file = n.toString(); files.size() < 100 && Document::isValidSharedFile (file))
                    {
                        const auto coming = place->arriving (file);
                        if (const auto size = coming != nullptr ? coming->size : place->fileFor (file).getSize(); size > 0)
                            files.add (message ("size", { { "name", file }, { "size", size }, { "place", coming != nullptr ? coming->place : place->placeOf (file) } }));
                    }
            c.sender->send (message ("sizes", { { "files", files } }));
        }
        else if (type == "tx")
        {
            commit (c, m["tx"]);
        }
        else if (type == "say")
        {
            say (c, m);
        }
        else if (type == "remind")
        {
            remind (m["chat"]);
        }
        else if (type == "transport")
        {
            const auto within = [] (double beat) { return std::isfinite (beat) ? juce::jlimit (0.0, 1.0e5, beat) : 0.0; };
            const auto now = monotonicMs();
            const std::lock_guard<std::mutex> l (lock);
            // with a time in it, it is only about the loop: whoever plays goes on playing
            const bool goesOn = m.hasProperty ("at");
            const bool playing = goesOn ? transport["playing"] : m["playing"];
            const auto at = goesOn ? juce::jlimit (now - 1000.0, now, std::isfinite ((double) m["at"]) ? (double) m["at"] : now)
                                   : now + (playing ? startDelayMs : 0.0);
            transport = message ("transport", { { "playing", playing },
                                                { "beat", within (m["beat"]) },
                                                { "at", at },
                                                { "loop", (bool) m["loop"] },
                                                { "loopFrom", within (m["loopFrom"]) },
                                                { "loopTo", within (m["loopTo"]) },
                                                { "by", c.name } });
            broadcast (transport);
        }
        else if (type == "presence")
        {
            const std::lock_guard<std::mutex> l (lock);
            c.presence = message ("presence", { { "id", c.personId },
                                                { "beat", m["beat"] },
                                                { "speed", m["speed"] },
                                                { "at", m["at"] },
                                                { "track", m["track"] },
                                                { "selected", m["selected"] },
                                                { "alone", m["alone"] },
                                                { "recording", m["recording"] },
                                                { "since", m["since"] },
                                                { "health", m["health"] } });
            if (m["sounds"].isDouble())
                c.presence.getDynamicObject()->setProperty ("sounds", m["sounds"]);
            broadcastLive ("presence" + String (c.personId), c.presence, &c);
        }
        else if (type == "note")
        {
            // from one person's program to another's, or to everybody else's
            const auto to = (int) m["to"];
            const auto text = SendQueue::toText (message ("note", { { "from", c.personId }, { "what", m["what"] },
                                                                    { "track", m["track"] }, { "text", m["text"] } }));
            const std::lock_guard<std::mutex> l (lock);
            for (auto& other : connections)
                if (other->personId != 0 && ! other->finished && other.get() != &c && (to == 0 || other->personId == to))
                    other->sender->send (text);
        }
        else if (type == "view")
        {
            const std::lock_guard<std::mutex> l (lock);
            sharedView = m["view"];
            broadcast (message ("view", { { "view", sharedView } }), &c);
        }
        else if (type == "modes")
        {
            const std::lock_guard<std::mutex> l (lock);
            sharedModes = m["modes"];
            broadcast (message ("modes", { { "modes", sharedModes } }), &c);
        }
        else if (type == "place")
        {
            placeCame (c, m["place"]);
        }
        else if (type == "live")
        {
            const auto key = m["key"].toString();
            const std::lock_guard<std::mutex> l (lock);
            broadcastLive (key + String (c.personId), message ("live", { { "from", c.personId }, { "key", key }, { "data", m["data"] } }), &c);
        }
        else if (type == "window")
        {
            const auto id = m["id"].toString();
            const bool open = m["open"];
            const std::lock_guard<std::mutex> l (lock);
            for (auto i = openWindows.begin(); i != openWindows.end();)
                i = document.find (*i) != nullptr ? std::next (i) : openWindows.erase (i);
            if (open && document.find (id) != nullptr)      openWindows.insert (id);
            else                                            openWindows.erase (id);
            broadcast (message ("window", { { "id", id }, { "open", openWindows.count (id) != 0 } }), &c);
        }
        else if (type == "arm")         arm (c, m["tracks"]);
        else if (type == "observe")     observe (c, m["id"], m["on"]);
        else if (type == "hush")        hush (c, m["id"]);
        else if (type == "free")        freeTrack (c, m["track"].toString());
    }
}

/** Two who scroll at once would pull the picture back and forth, so it follows whoever began until they rest. */
void Server::placeCame (Connection& c, const var& place)
{
    const std::lock_guard<std::mutex> l (lock);
    const auto now = monotonicMs();
    if (placeHolder != c.personId && now < placeHeldUntil)
        return c.lane.put ("place", message ("place", { { "place", sharedPlace } }));
    placeHolder = c.personId;
    placeHeldUntil = now + placeRest;
    sharedPlace = place;
    broadcastLive ("place", message ("place", { { "place", place } }), &c);
}

/** A track belongs to whoever arms it first. */
void Server::arm (Connection& c, const var& tracks)
{
    {
        const std::lock_guard<std::mutex> l (lock);
        std::set<String> granted;
        if (auto* list = tracks.getArray())
            for (auto& t : *list)
            {
                const auto id = t.toString();
                auto* e = document.find (id);
                if (e == nullptr || e->type != "track" || granted.size() >= 500)
                    continue;
                const auto taken = std::find_if (connections.begin(), connections.end(), [&] (auto& o)
                                                 { return o.get() != &c && o->personId != 0 && ! o->finished && o->armed.count (id) != 0; });
                const auto kept = std::find_if (away.begin(), away.end(), [&] (auto& o) { return o.armed.count (id) != 0; });
                if (taken == connections.end() && kept == away.end())
                    granted.insert (id);
                else
                    c.sender->send (message ("taken", { { "track", id }, { "by", kept != away.end() ? kept->name : (*taken)->name } }));
            }
        if (granted == c.armed)
            return;
        c.armed = std::move (granted);
    }
    broadcastPeople();
}

std::shared_ptr<Server::Connection> Server::personCalled (int id) const
{
    for (auto& c : connections)
        if (c->personId == id && id != 0 && ! c->finished)
            return c;
    return {};
}

void Server::observe (Connection& c, int person, bool on)
{
    {
        const std::lock_guard<std::mutex> l (lock);
        const auto who = personCalled (person);
        if (! isHost (c) || who == nullptr || who.get() == &c || who->hasHostKey)
            return;
        if (on)     observers.insert (who->name);
        else        observers.erase (who->name);
        who->observer = on;
        if (on)
            who->armed.clear();
    }
    broadcastPeople();
}

/** A joke among friends: whoever is meant is out of the voice chat and only watches, and then everything is as it was. */
void Server::hush (Connection& c, int person)
{
    const std::lock_guard<std::mutex> l (lock);
    if (const auto who = personCalled (person); who != nullptr && who.get() != &c && hushes.count (who->name) == 0)
        wantsHush.insert (who->name);
}

double Server::hushLeft (const String& name) const
{
    const auto h = hushes.find (name);
    return h != hushes.end() ? juce::jmax (0.0, h->second - monotonicMs()) : 0.0;
}

/** Begins once nobody's take would suffer, and ends by itself. */
void Server::lookAfterHushes()
{
    bool changed = false;
    {
        const std::lock_guard<std::mutex> l (lock);
        const auto now = monotonicMs();
        for (auto& c : connections)
            if (c->personId != 0 && ! c->finished && wantsHush.count (c->name) != 0 && c->presence["recording"].toString().isEmpty())
            {
                wantsHush.erase (c->name);
                hushes[c->name] = now + hushedFor;
                c->hushed = changed = true;
            }
        for (auto h = hushes.begin(); h != hushes.end();)
        {
            if (now < h->second)
            {
                ++h;
                continue;
            }
            for (auto& c : connections)
                if (c->name == h->first)
                    c->hushed = false;
            h = hushes.erase (h);
            changed = true;
        }
    }
    if (changed)
        broadcastPeople();
}

void Server::freeTrack (Connection& c, const String& track)
{
    {
        const std::lock_guard<std::mutex> l (lock);
        if (! isHost (c))
            return;
        for (auto& o : away)
            o.armed.erase (track);
        for (auto& o : connections)
            if (o->personId != 0 && ! o->finished && o->armed.count (track) != 0)
            {
                if (juce::StringArray::fromTokens (o->presence["recording"].toString(), " ", {}).contains (track))
                    return;                 // not in the middle of a take
                o->armed.erase (track);
                o->sender->send (message ("freed", { { "track", track } }));
            }
    }
    broadcastPeople();
}

void Server::broadcastLive (const String& key, const var& m, const Connection* except)
{
    for (auto& c : connections)
        if (c->personId != 0 && ! c->finished && c.get() != except)
            c->lane.put (key, m);
}

void Server::commit (Connection& c, const var& v)
{
    Transaction t;
    if (! Transaction::fromVar (v, t))
        return;
    t.author = c.name;

    const std::lock_guard<std::mutex> l (lock);

    if (knownUids.count (t.uid.toStdString()) != 0)
    {
        c.sender->send (message ("known", { { "uid", t.uid } }));
        return;
    }

    if (closing)
    {
        c.sender->send (message ("rejected", { { "uid", t.uid } }));
        return;
    }
    const bool fromHost = isHost (c);
    const auto verdict = hostRule.judge (document, t, fromHost);

    if (! verdict.accepted)
    {
        rememberUid (t.uid);
        c.sender->send (message ("rejected", { { "uid", t.uid } }));
        return;
    }

    if (! verdict.takeBackFirst.empty())
    {
        t.changes.insert (t.changes.begin(), verdict.takeBackFirst.begin(), verdict.takeBackFirst.end());
        hostRule.forget (verdict.overruled);
    }
    t.seq = ++lastSeq;

    // On disk first, then to the people: what others have seen survives a restart.
    auto record = t.toVar();
    record.getDynamicObject()->setProperty ("host", fromHost);
    if (journal == nullptr || ! journal->writeText (juce::JSON::toString (record, true) + "\n", false, false, nullptr))
    {
        --lastSeq;
        c.sender->send (message ("error", { { "reason", "disk" } }));
        return;
    }
    journal->flush();

    hostRule.remember (document, t, fromHost);
    document.apply (t);
    rememberUid (t.uid);

    juce::Array<var> overruled;
    for (auto& uid : verdict.overruled)
        overruled.add (uid);
    broadcast (message ("tx", { { "tx", t.toVar() }, { "overruled", overruled } }));

    if (journal->getPosition() - journalStart > (8 << 20))
        saveSnapshot();
}

void Server::say (Connection& c, const var& m)
{
    const std::lock_guard<std::mutex> l (lock);
    const auto said = ChatLog::checked (message ("said", { { "id", m["id"] }, { "from", c.name }, { "time", juce::Time::currentTimeMillis() }, { "text", m["text"] }, { "to", m["to"] },
                                                           { "file", m["file"] }, { "title", m["title"] }, { "size", m["size"] } }));
    if (chat.add (said))            // otherwise it was sent again after the connection broke
        broadcast (said);
}

/** Somebody still has messages that are missing here: written while they had their copy open alone, or here in another copy. */
void Server::remind (const var& messages)
{
    auto* list = messages.getArray();
    if (list == nullptr)
        return;
    juce::Array<var> fresh;
    const auto now = juce::Time::currentTimeMillis();
    const std::lock_guard<std::mutex> l (lock);
    for (auto& v : *list)
        if (const auto m = ChatLog::checked (v); m.isObject() && (juce::int64) m["time"] <= now + 24 * 3600 * 1000 && chat.add (m))
            fresh.add (m);
    if (! fresh.isEmpty())
        broadcast (message ("remind", { { "chat", fresh } }));
}

bool Server::isHost (const Connection& c) const
{
    if (options.hostKey.isNotEmpty())
        return c.hasHostKey;

    return std::none_of (connections.begin(), connections.end(), [&] (auto& o)
                         { return o->personId != 0 && ! o->finished && o->personId < c.personId; });
}

void Server::broadcast (const var& m, const Connection* except)
{
    const auto text = SendQueue::toText (m);
    for (auto& c : connections)
        if (c->personId != 0 && ! c->finished && c.get() != except)
            c->sender->send (text);
}

void Server::broadcastPeople()
{
    const std::lock_guard<std::mutex> l (lock);
    std::map<int, juce::uint32> voices;
    for (auto& c : connections)
        if (c->voiceId != 0 && c->soundOf == 0 && ! c->finished)
            voices[c->listener] = c->voiceId;
    talking = std::any_of (connections.begin(), connections.end(), [] (auto& c) { return (c->voiceId != 0 || c->sendsVideo) && ! c->finished; });

    const auto listed = [] (const std::set<String>& ids) { juce::Array<var> a; for (auto& id : ids) a.add (id); return var (a); };
    juce::Array<var> people;
    for (auto& c : connections)
        if (c->personId != 0 && ! c->finished)
        {
            std::set<String> listens;
            for (auto& o : connections)
                if (o->voiceId != 0 && ! o->finished && ! o->sendsSound && o->soundTrack.isNotEmpty() && o->listener == c->personId)
                    listens.insert (o->soundTrack);
            juce::Array<var> videos;
            for (int slot = 1; slot <= videosEach; ++slot)
                for (auto& o : connections)
                    if (o->sendsVideo && ! o->finished && o->videoOf == c->personId && o->videoSlot == slot)
                    {
                        videos.add (message ("video", { { "slot", slot }, { "title", o->videoTitle }, { "screen", o->isScreen } }));
                        break;
                    }
            people.add (message ("person", { { "id", c->personId }, { "name", c->name }, { "host", isHost (*c) }, { "observer", c->observer }, { "hush", hushLeft (c->name) },
                                             { "armed", listed (c->armed) }, { "listens", listed (listens) }, { "weak", c->weak }, { "videos", videos },
                                             { "voice", voices.count (c->personId) != 0 ? (int) voices[c->personId] : 0 } }));
        }
    for (auto& a : away)
        people.add (message ("person", { { "id", a.id }, { "name", a.name }, { "host", false }, { "observer", observers.count (a.name) != 0 },
                                         { "armed", listed (a.armed) }, { "listens", listed ({}) }, { "weak", true },
                                         { "voice", voices.count (a.id) != 0 ? (int) voices[a.id] : 0 } }));
    broadcast (message ("people", { { "people", people } }));
}

//==============================================================================
void Server::serveVoice (Connection& c, const var& hello)
{
    // The server only passes the packets on: [u32 speaker][sound], see VoiceLink. An empty one is a sign of life.
    // Voices go to everybody in the chat. What somebody plays into a track goes to those who asked for it.
    const bool isInput = hello["role"].toString() == "input";
    const auto track = isInput ? hello["track"].toString().substring (0, 64) : String();
    if (isInput && (track.isEmpty() || (int) hello["person"] <= 0))
        return;
    const bool sends = ! isInput || (bool) hello["sends"];
    const auto ticket = air.open ([this, &c, sends] (const unsigned char* d, size_t n) { if (sends) passOn (c, d, n); });
    const juce::ScopeGuard noMoreAir { [&] { air.close (ticket); } };
    if (! c.socket.write (message ("ready", { { "air", ticket } })))
        return;
    {
        const std::lock_guard<std::mutex> l (lock);
        c.name = hello["name"].toString().substring (0, 40);
        c.sender = std::make_unique<SendQueue> (c.socket, isInput ? inputBacklog : voiceBacklog);
        c.voiceId = (juce::uint32) nextPersonId++;
        c.soundOf = isInput ? (int) hello["person"] : 0;
        c.soundTrack = track;
        c.listener = isInput ? (int) hello["listener"] : (int) hello["person"];
        const auto whose = personCalled (c.listener > 0 ? c.listener : (int) hello["person"]);
        c.onThisComputer = whose != nullptr && whose->hasHostKey;
        c.sendsSound = isInput && sends;
        c.ticket = ticket;
    }
    broadcastPeople();

    Frame f;
    while (c.socket.read (f, silenceTimeout, maxVoicePacket) && f.kind == FrameKind::data)
        if (sends && f.payload.getSize() > 0)
        {
            const std::lock_guard<std::recursive_mutex> l (air.mutex());
            passOn (c, static_cast<const unsigned char*> (f.payload.getData()), f.payload.getSize());
        }

    if (c.sendsSound)
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            c.sendsSound = false;
        }
        broadcastPeople();
    }
}

void Server::passOn (Connection& c, const unsigned char* sound, size_t size)
{
    juce::MemoryOutputStream packet;
    packet.writeInt ((int) c.voiceId);
    packet.write (sound, size);
    std::shared_ptr<const std::string> shared;

    const std::lock_guard<std::mutex> l (lock);
    if (c.voiceId == 0 || c.finished)
        return;
    if (! c.onThisComputer)
        line->add (Meter::down, size);
    for (auto& other : connections)
    {
        if (other->voiceId == 0 || other->finished || other.get() == &c || other->soundOf != c.soundOf || other->soundTrack != c.soundTrack || other->sendsSound)
            continue;
        if (! other->onThisComputer)
            line->add (Meter::up, packet.getDataSize());
        if (! air.send (other->ticket, packet.getData(), packet.getDataSize()))
        {
            if (shared == nullptr)
                shared = std::make_shared<const std::string> (static_cast<const char*> (packet.getData()), packet.getDataSize());
            other->sender->send (shared, FrameKind::data);
        }
    }
}

//==============================================================================
/** Video is passed on only to those who watch it. Whoever cannot keep up leaves some of it out and begins again with a picture that can be
    understood alone; the one who sends hears about it and sends less. */
void Server::serveVideo (Connection& c, const var& hello)
{
    const auto person = (int) hello["person"], slot = (int) hello["slot"];
    if (person <= 0 || slot < 1 || slot > videosEach || ! c.socket.write (message ("ready")))
        return;
    const bool sends = hello["sends"];
    {
        const std::lock_guard<std::mutex> l (lock);
        const auto whose = personCalled (sends ? person : (int) hello["listener"]);
        c.onThisComputer = whose != nullptr && whose->hasHostKey;
        c.name = hello["name"].toString().substring (0, 40);
        c.sender = std::make_unique<SendQueue> (c.socket);
        c.videoTitle = hello["title"].toString().substring (0, 100);
        c.isScreen = hello["screen"];
        c.needsKey = true;
        if (sends)
            for (auto& o : connections)
                if (o->sendsVideo && o->videoOf == person && o->videoSlot == slot)
                    o->socket.close();              // that one was lost
        c.videoOf = person;
        c.videoSlot = slot;
        c.sendsVideo = sends;
    }
    if (sends)
        broadcastPeople();
    tellWatching (person, slot);

    Frame f;
    if (sends)
    {
        while (c.socket.read (f, silenceTimeout, maxPicture) && f.kind == FrameKind::data)
            if (f.payload.getSize() > 5)
                showOn (c, f.payload);
        return;
    }
    while (c.socket.read (f, silenceTimeout, maxHello) && f.kind == FrameKind::json)
        if (const auto m = f.json(); m["t"].toString() == "got")
        {
            const std::lock_guard<std::mutex> l (lock);
            c.flight.got ((juce::uint32) (juce::int64) m["n"], monotonicMs());
            const bool slow = c.flight.takeSlow(), again = c.needsKey && c.flight.isEmpty();
            if (slow || again)
                for (auto& o : connections)
                    if (o->sendsVideo && ! o->finished && o->videoOf == c.videoOf && o->videoSlot == c.videoSlot)
                        o->sender->send (message (again ? "key" : "slow"));
        }
}

void Server::showOn (Connection& c, const juce::MemoryBlock& picture)
{
    const auto* d = static_cast<const char*> (picture.getData());
    const bool isKey = d[0] == 1;
    const auto number = juce::ByteOrder::littleEndianInt (d + 1);
    const auto shared = std::make_shared<const std::string> (d, picture.getSize());
    const auto now = monotonicMs();
    const std::lock_guard<std::mutex> l (lock);
    if (! c.onThisComputer)
        line->add (Meter::down, picture.getSize());
    c.sender->send (message ("got", { { "n", (juce::int64) number } }));
    for (auto& o : connections)
    {
        if (o->videoOf != c.videoOf || o->videoSlot != c.videoSlot || o->sendsVideo || o->finished || (o->needsKey && ! isKey))
            continue;
        if (o->flight.isFull (now))
        {
            if (! std::exchange (o->needsKey, true))
                c.sender->send (message ("slow"));
            continue;
        }
        o->needsKey = false;
        o->flight.sent (number, now);
        o->sender->send (shared, FrameKind::data);
        if (! o->onThisComputer)
            line->add (Meter::up, picture.getSize());
    }
}

/** Nobody has to make pictures that nobody sees. */
void Server::tellWatching (int person, int slot)
{
    const std::lock_guard<std::mutex> l (lock);
    int n = 0;
    bool needsKey = false;
    for (auto& o : connections)
        if (o->videoOf == person && o->videoSlot == slot && ! o->sendsVideo && ! o->finished)
        {
            ++n;
            needsKey = needsKey || o->needsKey;
        }
    for (auto& o : connections)
        if (o->sendsVideo && ! o->finished && o->videoOf == person && o->videoSlot == slot)
        {
            o->sender->send (message ("watching", { { "n", n } }));
            if (needsKey)
                o->sender->send (message ("key"));
        }
}

//==============================================================================
/** Files go from one to the next: whoever gets one from here gives it to the next person while it is still arriving, and so on.
    So it leaves this computer once, not once for everybody. A guest asks here first and is sent to somebody else, or gets it
    from here: if there is nobody to get it from, if it did not work out there, or if it would be slower. */
void Server::serveFiles (Connection& c)
{
    if (! c.socket.write (message ("ready")))
        return;

    Frame f;
    Pace pace;
    while (c.socket.read (f, fileIdleTimeout, maxMessage) && f.kind == FrameKind::json)
    {
        const auto m = f.json();
        const auto type = m["t"].toString();

        if (type == "ping")
        {
            if (! c.socket.write (message ("pong")))
                return;
            continue;
        }

        if (type == "share")
        {
            const std::lock_guard<std::mutex> l (lock);
            if (! c.socket.write (message ("share", { { "share", (ownUpload > 0 ? ownUpload : usualUpload) / (giving + 1) } })))
                return;
            continue;
        }

        if (const auto usable = lineTest::answer (c.socket, m, [this] { return ! threadShouldExit(); }))
        {
            if (! *usable)
                return;
            continue;
        }

        // the name is also a path on this disk, so nothing but "<hash>.<ext>" gets through
        if (! Document::isValidSharedFile (m["name"].toString()))
            return;

        if (type == "put"       && ! receiveFile (c, m))    return;
        if (type == "get"       && ! sendFile (c, m, pace)) return;
        if (type == "who"       && ! c.socket.write (whoGives (m)))     return;
    }
}

bool Server::receiveFile (Connection& c, const var& m)
{
    const auto name = m["name"].toString(), place = m["place"].toString();
    const auto size = (juce::int64) m["size"];
    if (files->isHere (name))
        return c.socket.write (message ("have"));

    if (size <= 0 || size > maxFileSize || size > options.folder.getBytesFreeOnVolume())
        return c.socket.write (message ("no", { { "reason", "size" } }));

    // Partial files belong to one connection at a time: two people may upload the same
    // file at once, and each then writes a separate part.
    File part;
    for (int i = 0; i < maxConnections; ++i)
    {
        part = files->partFor (name, "." + String (i));
        const std::lock_guard<std::mutex> l (lock);
        if (uploading.insert (part.getFullPathName().toStdString()).second)
            break;
        part = File();
    }
    if (part == File())
        return false;

    const juce::ScopeGuard release { [&]
    {
        const std::lock_guard<std::mutex> l (lock);
        uploading.erase (part.getFullPathName().toStdString());
    } };

    if (part.getSize() > size)
        part.deleteFile();

    const auto offset = part.getSize();
    if (! c.socket.write (message ("send", { { "offset", offset } })))
        return false;

    // the others can have the beginning already
    const auto arriving = files->beginArriving (name, part, size, place);
    const juce::ScopeGuard over { [&] { files->endArriving (name, arriving); } };
    if (arriving != nullptr)
    {
        const std::lock_guard<std::mutex> l (lock);
        broadcast (message ("file", { { "name", name } }));
    }

    const auto began = monotonicMs();
    Taking t { c.socket, part, offset, size, [this] (bool) { return ! threadShouldExit(); }, [this] (int n, juce::int64) { line->addFile (Meter::down, (size_t) n); }, arriving, [this] { return room (Meter::down); } };
    if (! t.run())
        return false;
    if (const auto took = monotonicMs() - began; size - offset > worthPassingOn && took > 0)
    {
        const std::lock_guard<std::mutex> l (lock);
        upload[(int) m["person"]] = (double) (size - offset) * 1000 / took;
    }

    if (! isWhatItSays (part, name, [this] { return ! threadShouldExit(); }))
    {
        if (threadShouldExit())
            return false;
        part.deleteFile();
        return c.socket.write (message ("no", { { "reason", "damaged" } }));
    }

    if (! files->keep (name, part, place))
        return false;

    {
        const std::lock_guard<std::mutex> l (lock);
        broadcast (message ("file", { { "name", name } }));
    }
    return c.socket.write (message ("have"));
}

void Server::gave (int bytes)
{
    const std::lock_guard<std::mutex> l (lock);
    const auto now = monotonicMs();
    if (now - givenSince > 5000)
    {
        given = 0;
        givenSince = now;
    }
    given += bytes;
    if (now - givenSince > 1000)
    {
        ownUpload = juce::jmax (ownUpload * 0.98, given * 1000 / (now - givenSince));
        given = 0;
        givenSince = now;
    }
}

/** Whoever sends fastest comes first, so that the slowest one has nobody behind them. */
void Server::plan (Route& r)
{
    const auto speed = [this] (int person) { const auto i = upload.find (person); return i != upload.end() ? i->second : usualUpload; };
    const auto isBlocked = [this] (int who, int other) { const auto i = noWay.find ({ who, other }); return i != noWay.end() && monotonicMs() - i->second < tryAgainAfter; };
    std::stable_sort (r.waiting.begin(), r.waiting.end(), [&] (int a, int b) { return speed (a) > speed (b); });
    for (const auto person : r.waiting)
    {
        int best = 0;
        for (auto& [other, source] : r.from)
        {
            if (other == person || doors.count (other) == 0 || isBlocked (person, other))
                continue;
            // they may be waiting for it themselves, and for this very person in the end
            int above = other;
            for (size_t steps = 0; above != 0 && above != person && steps <= r.from.size(); ++steps)
                above = r.from.count (above) != 0 ? r.from[above] : 0;
            if (above != 0)
                continue;
            // everybody gives it to one other person only
            if (std::any_of (r.from.begin(), r.from.end(), [o = other] (auto& f) { return f.second == o; }))
                continue;
            if (upload.count (other) != 0 && upload[other] < ownUpload / (giving + 1))
                continue;                       // from here it is faster
            if (best == 0 || speed (other) > speed (best))
                best = other;
        }
        r.from[person] = best;
    }
    r.waiting.clear();
}

/** 0: from here. */
int Server::sourceFor (const String& file, int person, bool direct)
{
    std::unique_lock<std::mutex> l (lock);
    if (person <= 0)
        return 0;
    auto& r = routes[file];
    if (direct)
    {
        r.from[person] = 0;
        return 0;
    }
    // asked again: what was planned may have gone
    for (auto i = r.from.begin(); i != r.from.end();)
        i = i->first == person || doors.count (i->first) == 0 ? r.from.erase (i) : std::next (i);
    if (doors.size() < 2 && r.from.empty())
    {
        r.from[person] = 0;
        return 0;
    }
    if (r.waiting.empty())
        r.began = monotonicMs();
    r.waiting.push_back (person);
    while (monotonicMs() - routes[file].began < decidesAfter && ! threadShouldExit())
    {
        l.unlock();
        juce::Thread::sleep (10);
        l.lock();
    }
    auto& now = routes[file];
    if (now.from.count (person) == 0)
        plan (now);
    const auto i = now.from.find (person);
    return i != now.from.end() ? i->second : 0;
}

/** Where else a file may be, for somebody who takes it from several people at once. Whether they have it, they say themselves. */
var Server::whoGives (const var& m)
{
    const auto name = m["name"].toString();
    const auto person = (int) m["person"];
    juce::Array<var> people;
    const bool here = files->isHere (name);
    const std::lock_guard<std::mutex> l (lock);
    if (auto* o = m["speeds"].getDynamicObject())           // what they have seen lately
        for (auto& s : o->getProperties())
            if (const int who = s.name.toString().getIntValue(); who > 0 && (double) s.value > 0)
                upload[who] = s.value;
    for (auto& [who, d] : doors)
        if (who != person)
        {
            juce::Array<var> addresses;
            for (auto& a : d.addresses)
                addresses.add (a);
            const auto speed = upload.find (who);
            people.add (message ("door", { { "person", who }, { "port", d.port }, { "addresses", addresses }, { "internet", d.internet }, { "speed", speed != upload.end() ? speed->second : 0.0 } }));
        }
    return message ("who", { { "size", here ? files->fileFor (name).getSize() : (juce::int64) 0 }, { "place", files->placeOf (name) }, { "people", people } });
}

bool Server::sendFile (Connection& c, const var& m, Pace& pace)
{
    const auto until = (juce::int64) m["until"];
    const auto name = m["name"].toString();
    const auto person = (int) m["person"], tried = (int) m["tried"];
    if (tried != 0)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (const double speed = m["speed"]; speed > 0)
            upload[tried] = speed;
        else
            noWay[{ person, tried }] = monotonicMs();
    }

    juce::int64 size = 0;
    String place;
    if (! readerFor (*files, name, size, place))
        return c.socket.write (message ("missing"));

    if (const auto from = until > 0 ? 0 : sourceFor (name, person, tried != 0 || size - (juce::int64) m["offset"] < worthPassingOn); from != 0)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (const auto d = doors.find (from); d != doors.end())
        {
            juce::Array<var> addresses;
            for (auto& a : d->second.addresses)
                addresses.add (a);
            return c.socket.write (message ("elsewhere", { { "person", from }, { "port", d->second.port }, { "addresses", addresses }, { "internet", d->second.internet } }));
        }
    }

    {
        const std::lock_guard<std::mutex> l (lock);
        ++giving;
    }
    const auto began = monotonicMs();
    double sent = 0;
    const juce::ScopeGuard done { [&]
    {
        const std::lock_guard<std::mutex> l (lock);
        --giving;
        if (const auto took = monotonicMs() - began; sent > (double) worthPassingOn && took > 50)
            ownUpload = juce::jmax (ownUpload * 0.98, sent * 1000 / took);
    } };
    return giveFile (c.socket, *files, name, (juce::int64) m["offset"], [this] { return ! threadShouldExit(); },
                     [this] { return room (Meter::up); }, [&] (int n, juce::int64)
    {
        sent += n;
        line->addFile (Meter::up, (size_t) n);
        gave (n);
        if (const int most = slowness; most > 0)
            while (sent * 1000 / most > monotonicMs() - began && ! threadShouldExit())
                juce::Thread::sleep (5);
    }, until, &pace);
}
} // namespace nd
