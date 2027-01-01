#include "Client.h"

namespace nd
{
namespace
{
constexpr size_t maxMessage = 512u << 20;
constexpr int silenceTimeout = 40000;
constexpr double aliveInterval = 2000, forgetOthersAfter = 60000;
constexpr double pingInterval = 2000;

/** The shared files an entity cannot do without. */
juce::StringArray filesOf (const Entity& e)
{
    juce::StringArray out;
    if (e.type == "audio")          out = { e.str ("file") };
    else if (e.type == "insert")    out = { e.str ("state"), e.str ("origin"), e.str ("sample") };
    else if (e.type == "layer")     out = { e.str ("sample") };
    else if (e.type == "track")     out = { e.str ("frozen") };
    out.removeEmptyStrings();
    out.removeDuplicates (false);
    return out;
}
}

/** The network side: connects, signs in, reconnects, and leaves messages for pump(). */
class Client::Link : private juce::Thread
{
public:
    Link (ServerAddress a, String userName, String key)
        : juce::Thread ("Torch session"), address (std::move (a)), name (std::move (userName)), hostKey (std::move (key))
    {
        startThread();
    }

    ~Link() override
    {
        signalThreadShouldExit();
        {
            const std::lock_guard<std::mutex> l (lock);
            if (sender != nullptr)
            {
                // so that the others do not wait for us to come back
                sender->send (message ("bye"));
                sender->finish (300);
            }
            if (socket != nullptr)
                socket->close();
        }
        notify();
        stopThread (10000);
    }

    /** Messages are dropped while offline; whatever matters is sent again after "welcome". */
    void send (const var& m)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (sender != nullptr)
            sender->send (m);
    }

    std::vector<var> takeInbox()
    {
        const std::lock_guard<std::mutex> l (lock);
        return std::exchange (inbox, {});
    }

    std::atomic<int> attempts { 0 };

private:
    const ServerAddress address;
    const String name, hostKey;
    const String key = randomChallenge();           ///< tells the server that we are the same as before
    bool wasIn = false;
    std::mutex lock;
    std::vector<var> inbox;
    std::unique_ptr<FrameSocket> socket;
    std::unique_ptr<SendQueue> sender;

    void post (var m)
    {
        const std::lock_guard<std::mutex> l (lock);
        inbox.push_back (std::move (m));
    }

    void run() override
    {
        int delay = 500;
        while (! threadShouldExit())
        {
            if (anySession())
            {
                delay = 500;
                attempts = 0;
            }
            else
                ++attempts;
            if (threadShouldExit())
                return;
            post (message ("offline"));
            wait (delay);
            delay = juce::jmin (delay * 2, 5000);
        }
    }

    /** Tries the address that worked last, then the others. True if we were signed in. */
    bool anySession()
    {
        const auto hosts = address.hosts();
        const int good = *address.good;
        const auto tunnel = address.openTunnel();           // looks for the host while the others are tried
        var refused;
        std::vector<int> order;
        for (int n = 0; n < hosts.size(); ++n)
            order.push_back ((good + n) % hosts.size());
        for (size_t n = 0; n < order.size() && ! threadShouldExit(); ++n)
        {
            // the way over the internet is there already: no need to go through the rest
            if (n > 0 && tunnel != nullptr && tunnel->isThrough())
                std::stable_partition (order.begin() + (std::ptrdiff_t) n, order.end(), [&] (int k) { return LinkProgram::isId (hosts[k]); });
            const auto i = order[n];
            var no;
            if (session (i, hosts.size() > 1 && attempts == 0 ? 1500 : 4000, no))
                return true;
            // Behind one of the addresses may be somebody else's Torch, so a "no" counts only when nobody says yes.
            // Later on, only the host we know can turn us away.
            if (no.isObject() && (! wasIn || i == good) && (refused.isVoid() || no["reason"].toString() == "version"))
                refused = no;
        }
        if (refused.isObject() && ! threadShouldExit())
        {
            post (refused);
            signalThreadShouldExit();   // trying again would not help
        }
        return false;
    }

    bool session (int index, int timeout, var& refused)
    {
        auto s = address.connect (index, timeout, [this] { return threadShouldExit(); });
        Frame f;
        if (s == nullptr || ! s->read (f, 5000, maxMessage))
            return false;

        auto* raw = s.get();
        if (! raw->write (message ("hello", { { "version", protocolVersion }, { "role", "session" }, { "name", name }, { "hostKey", hostKey }, { "key", key },
                                              { "proof", proofOf (address.password, f.json()["challenge"].toString()) } }))
            || ! raw->read (f, 30000, maxMessage))
            return false;

        auto first = f.json();
        if (first["t"].toString() == "refused")
        {
            refused = first;
            return false;
        }
        *address.good = index;
        wasIn = true;

        {
            const std::lock_guard<std::mutex> l (lock);
            if (threadShouldExit())
                return false;
            socket = std::move (s);
            sender = std::make_unique<SendQueue> (*raw);
            sender->meter = address.meter;
            inbox.push_back (first);
        }

        // signs of life come from here, as the program may be busy for a while, with loading for example
        auto heard = monotonicMs(), told = heard;
        while (! threadShouldExit() && raw->isOpen())
        {
            if (monotonicMs() - told > aliveInterval)
            {
                told = monotonicMs();
                send (message ("alive"));
            }
            if (! raw->isWaiting (200))
            {
                if (monotonicMs() - heard > silenceTimeout)
                    break;
                continue;
            }
            if (! raw->read (f, silenceTimeout, maxMessage) || f.kind != FrameKind::json)
                break;
            heard = monotonicMs();
            // the clock needs the moment of arrival, not the moment pump() gets to it
            const auto arrived = monotonicMs();
            auto m = f.json();
            if (auto* o = m.getDynamicObject())
                o->setProperty ("arrived", arrived);
            post (m);
        }

        std::unique_ptr<SendQueue> oldSender;
        std::unique_ptr<FrameSocket> oldSocket;
        {
            const std::lock_guard<std::mutex> l (lock);
            oldSender = std::move (sender);
            oldSocket = std::move (socket);
        }
        oldSender.reset();      // before the socket it writes to
        return true;
    }
};

//==============================================================================
Client::Client (ServerAddress a, String userName, std::shared_ptr<ProjectFolder> f, String hostKey)
    : address (a), name (userName.trim().substring (0, 40)), projectFolder (std::move (f)), fileSync (a, projectFolder), attachments (a, projectFolder), hosts (hostKey.isNotEmpty())
{
    link = std::make_unique<Link> (address, name, hostKey);
    lane.send = [this] (const var& m) { link->send (m); };
}

Client::~Client() = default;

int Client::getAttempts() const     { return link->attempts; }

void Client::setState (State s)
{
    if (state != s)
    {
        state = s;
        if (onState) onState();
    }
}

void Client::pump()
{
    for (auto& m : link->takeInbox())
        handle (m);

    if (state == State::online && monotonicMs() - lastPing > pingInterval)
    {
        lastPing = monotonicMs();
        link->send (message ("ping", { { "sent", lastPing } }));
        // how large what is still to come is
        auto names = fileSync.sizesWanted (100);
        names.addArray (attachments.sizesWanted (100 - names.size()));
        if (! names.isEmpty())
            link->send (message ("sizes", { { "names", names } }));
    }

    if (offlineSince > 0 && ! others.empty() && monotonicMs() - offlineSince > forgetOthersAfter)
    {
        others.clear();
        if (onPeople) onPeople();
    }
    followPeers();

    for (auto i = wantedFiles.begin(); i != wantedFiles.end();)
    {
        if (fileSync.isHere (*i))
        {
            const auto file = *i;
            i = wantedFiles.erase (i);
            if (onFile) onFile (file);
        }
        else ++i;
    }
}

void Client::handle (const var& m)
{
    const auto type = m["t"].toString();

    if (type == "tx")
    {
        Transaction t;
        if (! Transaction::fromVar (m["tx"], t))
            return;

        lastSeq = t.seq;
        if (onEdits) onEdits (confirmed, t);
        auto touched = confirmed.apply (t);

        if (! pending.empty() && pending.front().uid == t.uid)
        {
            // Our own, in the order we sent them, so the view shows it already. Unless it
            // comes back with more in it: then a guest's edit was cancelled in favour of ours.
            const bool same = pending.front().changes.size() == t.changes.size();
            pending.pop_front();
            if (! same)
                rebuildView();
        }
        else if (pending.empty())
        {
            view.apply (t);
            changed (touched);
        }
        else
        {
            rebuildView();
        }

        bool lost = false;
        if (auto* uids = m["overruled"].getArray())
            for (auto& uid : *uids)
                if (recentUids.erase (uid.toString()) != 0)
                {
                    history.forget (uid.toString());
                    lost = true;
                }
        if (lost && onOverruled) onOverruled();
    }
    else if (type == "rejected")
    {
        const auto uid = m["uid"].toString();
        history.forget (uid);
        if (! pending.empty() && pending.front().uid == uid)
        {
            pending.pop_front();
            rebuildView();
        }
        if (onOverruled) onOverruled();
    }
    else if (type == "known")
    {
        // sent before the connection broke, and it did arrive
        if (! pending.empty() && pending.front().uid == m["uid"].toString())
        {
            pending.pop_front();
            rebuildView();
        }
    }
    else if (type == "welcome")
    {
        Document d;
        if (! Document::fromVar (m["entities"], d))
            return;

        me = m["you"];
        offlineSince = 0;
        doorTold.clear();
        fileSync.setPerson (me);
        attachments.setPerson (me);
        title = m["title"].toString();
        if (const auto id = m["project"].toString(); id != project)
        {
            if (project.isNotEmpty())
            {
                // the host has opened another project meanwhile: what was meant for the last one does not belong here
                pending.clear();
                history = {};
                messages.clear();
                log.close();
                wantedFiles.clear();
                recentUids.clear();
                seenFiles.clear();
                droppedUploads.clear();
                fileSync.forgetAll();
                attachments.forgetAll();
            }
            project = id;
            if (onProject) onProject();
            openLog();
        }
        confirmed = std::move (d);
        lastSeq = m["seq"];
        clockSamples.clear();
        clockOffset = (double) m["now"] - monotonicMs();    // refined by the pings
        lastPing = 0;

        for (auto& t : pending)
            link->send (message ("tx", { { "tx", t.toVar() } }));

        setState (State::online);
        rebuildView();

        // The server may have missed files: it checks by name, so asking costs nothing.
        for (auto& [id, e] : view.all())
            for (auto& f : filesOf (e))
                if (fileSync.isHere (f))
                    fileSync.upload (f);

        std::set<String> known;
        if (auto* list = m["chat"].getArray())
            for (auto& c : *list)
            {
                known.insert (c["id"].toString());
                said (c, false);
            }
        // what the host has not got: from when my copy was open alone, or the host's folder is another one
        juce::Array<var> missing;
        const auto remind = [&] { if (! missing.isEmpty()) link->send (message ("remind", { { "chat", missing } })); missing.clear(); };
        for (auto& c : log.all())
            if (known.count (c["id"].toString()) == 0)
            {
                missing.add (c);
                if (const auto file = c["file"].toString(); file.isNotEmpty() && attachments.isHere (file))
                    attachments.upload (file);
                if (missing.size() >= 200)
                    remind();
            }
        remind();
        for (auto& c : messages)
            if (c.time == 0)
                link->send (message ("say", { { "id", c.id }, { "text", c.text }, { "to", c.to }, { "file", c.file }, { "title", c.title }, { "size", c.size } }));

        lane.reset();
        if (presence.isObject())
            lane.put ("presence", presence);
        if (! armed.empty())
            sendArmed (armed);
        seenView = m["view"];
        seenPlace = m["place"];
        seenModes = m["modes"];
        windows.clear();
        if (auto* list = m["windows"].getArray())
            for (auto& w : *list)
                windows.insert (w.toString());
        if (onView) onView();
        if (onPlace) onPlace();
        if (onModes) onModes();
        for (auto& w : windows)
            if (onWindow) onWindow (w, true);

        handle (m["transport"]);
    }
    else if (type == "transport")
    {
        shared.playing = m["playing"];
        shared.beat = m["beat"];
        shared.at = m["at"];
        shared.by = m["by"].toString();
        shared.loop = { m["loopFrom"], m["loopTo"], m["loop"] };
        if (onTransport) onTransport();
    }
    else if (type == "pong")
    {
        // The sample with the shortest round trip has the least queueing in it, so trust that one.
        const auto now = (double) m["arrived"], roundTrip = now - (double) m["sent"];
        clockSamples.push_back ({ roundTrip, (double) m["now"] + roundTrip / 2 - now });
        if (clockSamples.size() > 30)
            clockSamples.pop_front();
        const auto best = *std::min_element (clockSamples.begin(), clockSamples.end());
        bestRoundTrip = best.first;
        recentRoundTrip = clockSamples.size() == 1 ? roundTrip : recentRoundTrip * 0.6 + roundTrip * 0.4;
        // A better sample may say something else by many ms, and then it was the line, not the clock. So it goes there in small steps
        const auto wrong = best.second - clockOffset;
        clockOffset += clockSamples.size() < 6 || std::abs (wrong) > 200 ? wrong : juce::jlimit (-1.5, 1.5, wrong);
    }
    else if (type == "people")
    {
        std::vector<Person> now;
        const auto ids = [] (const var& a) { std::set<String> s; if (auto* l = a.getArray()) for (auto& id : *l) s.insert (id.toString()); return s; };
        if (auto* list = m["people"].getArray())
            for (auto& p : *list)
            {
                if ((int) p["id"] == me)
                {
                    host = p["host"];
                    observer = p["observer"];
                    hushedUntil = (double) p["hush"] > 0 ? monotonicMs() + (double) p["hush"] : 0.0;
                    continue;
                }
                Person x;
                for (auto& o : others)
                    if (o.id == (int) p["id"])
                        x = o;
                x.id = p["id"];
                x.name = p["name"].toString();
                x.host = p["host"];
                x.voice = (juce::uint32) (int) p["voice"];
                x.observer = (bool) p["observer"] || (double) p["hush"] > 0;
                x.weak = p["weak"];
                x.armed = ids (p["armed"]);
                x.listens = ids (p["listens"]);
                x.videos.clear();
                if (auto* videos = p["videos"].getArray())
                    for (auto& v : *videos)
                        x.videos.push_back ({ v["slot"], v["title"].toString(), v["screen"] });
                now.push_back (x);
            }
        others = std::move (now);
        bool talking = false;
        if (auto* list = m["people"].getArray())
            for (auto& p : *list)
                talking = talking || (int) p["voice"] != 0 || (p["videos"].isArray() && p["videos"].size() > 0) || ! ids (p["listens"]).empty();
        fileSync.setTalking (talking);
        attachments.setTalking (talking);
        if (peers != nullptr)
            peers->setTalking (talking);
        if (onPeople) onPeople();
    }
    else if (type == "presence")
    {
        link->send (message ("got"));
        for (auto& o : others)
            if (o.id == (int) m["id"])
            {
                o.beat = m["beat"];
                o.speed = juce::jlimit (0.0, 4.0, (double) m["speed"]);
                o.at = m["at"];
                o.sounds = m["sounds"].isDouble() ? std::optional<double> ((double) m["sounds"]) : std::nullopt;
                o.track = m["track"].toString();
                o.selected = m["selected"].toString();
                o.recording = juce::StringArray::fromTokens (m["recording"].toString(), " ", {});
                o.recording.removeEmptyStrings();
                o.since = m["since"];
                o.alone = m["alone"];
                o.health = m["health"];
                if (onPeople) onPeople();
            }
    }
    else if (type == "view")
    {
        seenView = m["view"];
        if (onView) onView();
    }
    else if (type == "modes")
    {
        seenModes = m["modes"];
        if (onModes) onModes();
    }
    else if (type == "place")
    {
        link->send (message ("got"));
        seenPlace = m["place"];
        if (onPlace) onPlace();
    }
    else if (type == "live")
    {
        link->send (message ("got"));
        if (onLive) onLive (m["from"], m["key"].toString(), m["data"]);
    }
    else if (type == "got")
    {
        lane.got();
    }
    else if (type == "window")
    {
        const auto id = m["id"].toString();
        if (m["open"])      windows.insert (id);
        else                windows.erase (id);
        if (onWindow) onWindow (id, m["open"]);
    }
    else if (type == "taken" || type == "freed")
    {
        const auto track = m["track"].toString();
        armed.erase (track);
        if (onTrackLost) onTrackLost (track, m["by"].toString());
    }
    else if (type == "note")
    {
        if (onNote) onNote ({ m["from"], m["what"].toString(), m["track"].toString(), m["text"].toString() });
    }
    else if (type == "said")
    {
        said (m, true);
    }
    else if (type == "remind")
    {
        if (auto* list = m["chat"].getArray())
            for (auto& c : *list)
                said (c, false);
    }
    else if (type == "sizes")
    {
        if (auto* list = m["files"].getArray())
            for (auto& f : *list)
            {
                for (auto* sync : { &fileSync, &attachments })
                    sync->setSize (f["name"].toString(), f["size"]);
                if (const auto place = f["place"].toString(); place.isNotEmpty())
                    placesThere[f["name"].toString()] = place;
            }
    }
    else if (type == "file")
    {
        attachments.announced (m["name"].toString());
        fileSync.announced (m["name"].toString());
    }
    else if (type == "offline")
    {
        if (state != State::connecting)
            setState (State::offline);
        if (offlineSince <= 0)
            offlineSince = monotonicMs();
        for (auto& o : others)
            o.weak = true;
        if (onPeople) onPeople();
    }
    else if (type == "refused")
    {
        refusal = m["reason"].toString();
        setState (State::refused);
    }
}

void Client::rebuildView()
{
    auto next = confirmed;
    for (auto& t : pending)
        next.apply (t);

    std::set<String> touched;
    for (auto& [id, e] : next.all())
        if (auto* old = view.find (id); old == nullptr || ! (*old == e))
            touched.insert (id);
    for (auto& [id, e] : view.all())
        if (next.find (id) == nullptr)
            touched.insert (id);

    view = std::move (next);
    if (! touched.empty())
        changed (touched);
}

void Client::changed (const std::set<String>& ids)
{
    requestFiles (ids);
    dropUnused();
    if (onDocument) onDocument (ids);
}

void Client::requestFiles (const std::set<String>& ids)
{
    for (auto& id : ids)
        if (auto* e = view.find (id))
            for (auto& f : filesOf (*e))
            {
                seenFiles.insert (f);
                if (droppedUploads.erase (f) != 0)
                    fileSync.upload (f);
                if (e->type != "track")
                    fetch (f);
            }
}

/** What has gone from the project does not have to go to the others any more, and neither has the rest of it to come here.
    If it comes back, by undo for example, it goes on where it stopped. */
void Client::dropUnused()
{
    const auto up = fileSync.uploading(), down = fileSync.downloading();
    if (up.empty() && down.empty())
        return;
    std::set<String> used;
    for (auto& [id, e] : view.all())
        for (auto& f : filesOf (e))
            used.insert (f);
    for (auto* list : { &up, &down })
        for (auto& f : *list)
            if (used.count (f) == 0 && seenFiles.count (f) != 0)
            {
                if (list == &up)
                    droppedUploads.insert (f);
                wantedFiles.erase (f);
                fileSync.drop (f);
            }
}

/** With two guests or more, they give files to each other. */
void Client::followPeers()
{
    if (hosts || state != State::online)
        return;
    if (peers == nullptr)
    {
        const auto guests = std::count_if (others.begin(), others.end(), [] (auto& o) { return ! o.host; });
        if (guests == 0)
            return;
        const auto way = address.hosts()[*address.good];
        peers = std::make_unique<PeerShare> (projectFolder, address.password, address.meter, address.usesInternet(), way.startsWith ("127.") && ! address.usesInternet());
    }
    const auto id = peers->getInternetId();
    if (peers->getPort() <= 0 || (doorTold.isNotEmpty() && doorTold == String (peers->getPort()) + id))
        return;
    doorTold = String (peers->getPort()) + id;
    juce::Array<var> addresses;
    for (auto& a : peers->getAddresses())
        addresses.add (a);
    link->send (message ("door", { { "port", peers->getPort() }, { "addresses", addresses }, { "internet", id } }));
}

void Client::fetch (const String& file)
{
    if (! fileSync.isHere (file) && wantedFiles.insert (file).second)
        fileSync.download (file);
}

//==============================================================================
void Client::submit (Transaction t)
{
    // exactly what the others will read, so that nobody ends up with another rounding
    Transaction clean;
    if (! Transaction::fromVar (juce::JSON::parse (juce::JSON::toString (t.toVar(), true)), clean))
        return;

    recentUids.insert (clean.uid);
    const auto touched = view.apply (clean);
    pending.push_back (clean);
    if (state == State::online)
        link->send (message ("tx", { { "tx", clean.toVar() } }));
    changed (touched);
}

void Client::perform (Changes changes, const String& mergeKey)
{
    if (changes.empty())
        return;
    Transaction t { newId(), name, std::move (changes), lastSeq };
    history.record (view, t, mergeKey);
    submit (std::move (t));
}

void Client::performQuietly (Changes changes)
{
    if (! changes.empty())
        submit ({ newId(), name, std::move (changes), lastSeq });
}

void Client::undo()     { if (auto c = history.undo (view, name); ! c.empty()) submit ({ newId(), name, std::move (c), lastSeq }); }
void Client::redo()     { if (auto c = history.redo (view, name); ! c.empty()) submit ({ newId(), name, std::move (c), lastSeq }); }

void Client::sendView (const var& v)
{
    seenView = v;
    if (state == State::online)
        link->send (message ("view", { { "view", v } }));
}

void Client::sendModes (const var& v)
{
    seenModes = v;
    if (state == State::online)
        link->send (message ("modes", { { "modes", v } }));
}

void Client::sendPlace (const var& v)
{
    seenPlace = v;
    if (state == State::online)
        lane.put ("place", message ("place", { { "place", v } }));
}

void Client::sendWindow (const String& id, bool open)
{
    if ((windows.count (id) != 0) == open)
        return;
    if (open)   windows.insert (id);
    else        windows.erase (id);
    if (state == State::online)
        link->send (message ("window", { { "id", id }, { "open", open } }));
}

void Client::sendLive (const String& key, const var& data)
{
    if (state == State::online && ! others.empty())
        lane.put (key, message ("live", { { "key", key }, { "data", data } }));
}

void Client::sendArmed (const std::set<String>& tracks)
{
    armed = tracks;
    juce::Array<var> list;
    for (auto& t : tracks)
        list.add (t);
    if (state == State::online)
        link->send (message ("arm", { { "tracks", list } }));
}

void Client::hush (int person)                       { link->send (message ("hush", { { "id", person } })); }
bool Client::isHushed() const                        { return hushedUntil > monotonicMs(); }
void Client::setObserver (int person, bool on)      { link->send (message ("observe", { { "id", person }, { "on", on } })); }
void Client::freeTrack (const String& track)        { link->send (message ("free", { { "track", track } })); }

const Client::Person* Client::personCalled (int id) const
{
    const auto i = std::find_if (others.begin(), others.end(), [&] (auto& o) { return o.id == id; });
    return i != others.end() ? &*i : nullptr;
}

const Client::Person* Client::ownerOf (const String& track) const
{
    const auto i = std::find_if (others.begin(), others.end(), [&] (auto& o) { return o.armed.count (track) != 0; });
    return i != others.end() ? &*i : nullptr;
}

void Client::sendNote (int to, const String& what, const String& track, const String& text)
{
    if (state == State::online)
        link->send (message ("note", { { "to", to }, { "what", what }, { "track", track }, { "text", text } }));
}

void Client::say (const String& text, const String& file, const String& title, juce::int64 size, const String& to)
{
    ChatMessage c;
    c.id = newId();
    c.from = name;
    c.text = text.trim();
    c.to = c.text.startsWith (to) ? to : String();
    c.file = file;
    c.title = title;
    c.size = size;
    if (c.text.isEmpty() && c.file.isEmpty())
        return;
    if (file.isNotEmpty())
        attachments.upload (file);
    messages.push_back (c);
    if (state == State::online)
        link->send (message ("say", { { "id", c.id }, { "text", c.text }, { "to", c.to }, { "file", c.file }, { "title", c.title }, { "size", c.size } }));
    if (onChat) onChat (c, false);
}

/** What was said here before, also while the host was somebody else, or nobody. */
void Client::openLog()
{
    if (hosts || projectFolder->root() == juce::File())
        return;
    log.open (projectFolder->data().getChildFile ("chat.jsonl"));
    const auto before = log.all();
    for (auto& m : before)
        said (m, false);
}

void Client::said (const var& m, bool isNew)
{
    ChatMessage c;
    c.id = m["id"].toString();
    c.from = m["from"].toString();
    c.text = m["text"].toString();
    c.to = c.text.startsWith (m["to"].toString()) ? m["to"].toString() : String();
    c.time = m["time"];
    c.file = m["file"].toString();
    c.title = m["title"].toString();
    c.size = m["size"];
    if (c.id.isEmpty() || (c.file.isNotEmpty() && ! Document::isValidSharedFile (c.file)))
        return;

    const auto mine = std::find_if (messages.begin(), messages.end(), [&] (auto& o) { return o.id == c.id; });
    if (mine != messages.end())
    {
        if (mine->time != 0)
            return;                 // seen before the connection broke
        messages.erase (mine);
        isNew = false;
    }
    // what is not sent yet stays below
    const auto place = std::find_if (messages.begin(), messages.end(), [&] (auto& o) { return o.time == 0 || o.time > c.time; });
    messages.insert (place, c);
    if (log.isOpen())
        log.add (m);
    if (onChat) onChat (c, isNew);
}

String Client::addFile (const juce::File& source, ProjectFolder::Kind kind, const String& called)
{
    const auto file = projectFolder->import (source, kind, called);
    if (file.isNotEmpty())
        fileSync.upload (file);
    return file;
}

String Client::addState (const juce::MemoryBlock& data, const String& called)
{
    const juce::TemporaryFile temp (".state");
    // the dot would be taken for the beginning of an extension
    return temp.getFile().replaceWithData (data.getData(), data.getSize())
             ? addFile (temp.getFile(), ProjectFolder::Kind::plugins, (called.isNotEmpty() ? called : String ("Plugin")) + ".state") : String();
}

void Client::setTransport (bool playing, double beat, const Loop& loop)
{
    if (state == State::online)
    {
        link->send (message ("transport", { { "playing", playing }, { "beat", beat }, { "loop", loop.on }, { "loopFrom", loop.from }, { "loopTo", loop.to } }));
    }
    else
    {
        shared = { playing, beat, serverNow(), name, loop };
        if (onTransport) onTransport();
    }
}

void Client::setLoop (double beat, const Loop& loop)
{
    if (state != State::online)
        return setTransport (shared.playing, beat, loop);
    link->send (message ("transport", { { "beat", beat }, { "at", serverNow() }, { "loop", loop.on }, { "loopFrom", loop.from }, { "loopTo", loop.to } }));
    // already here, because what is sent next has to carry the new loop and not the old one
    shared.beat = beat;
    shared.at = serverNow();
    shared.loop = loop;
}

double Client::sharedBeat (double late) const
{
    if (! shared.playing)
        return shared.beat;
    return beatAfter (view.tempo(), shared.beat, juce::jmax (0.0, serverNow() - shared.at - late) / 1000, shared.loop);
}

double Client::beatOf (const Person& o) const
{
    if (o.beat < 0)
        return sharedBeat();
    // they say it again several times a second. If they fall silent, their line does not run away
    return o.speed <= 0 ? o.beat : beatAfter (view.tempo(), o.beat, juce::jlimit (0.0, 1.0, (serverNow() - o.at) / 1000) * o.speed, {});
}

void Client::sendPresence (double beat, const String& track, const String& selected, const juce::StringArray& recording, double since, bool alone, const var& health, double speed, std::optional<double> sounds)
{
    presence = message ("presence", { { "beat", beat }, { "track", track }, { "selected", selected }, { "recording", recording.joinIntoString (" ") }, { "since", since }, { "alone", alone }, { "health", health }, { "speed", speed }, { "at", serverNow() } });
    if (sounds)
        presence.getDynamicObject()->setProperty ("sounds", *sounds);
    if (state == State::online)
        lane.put ("presence", presence);
}
} // namespace nd
