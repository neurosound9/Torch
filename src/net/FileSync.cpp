#include "FileSync.h"
#include "Transfer.h"
#include "../core/Document.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
using juce::File;
using juce::String;
using juce::var;

namespace
{
constexpr int replyTimeout = 60000;
constexpr size_t maxFrame = 64u << 20;
}

class FileSync::Worker : private juce::Thread
{
public:
    Worker (const ServerAddress& a, std::shared_ptr<ProjectFolder> f, std::shared_ptr<std::atomic<int>> me, std::shared_ptr<std::atomic<bool>> talk, bool sends)
        : juce::Thread (sends ? "TORCH upload" : "TORCH download"), address (a), folder (std::move (f)), person (std::move (me)), talking (std::move (talk)), uploads (sends)
    {
        startThread();
    }

    ~Worker() override
    {
        signalThreadShouldExit();
        {
            const std::lock_guard<std::mutex> l (lock);
            for (auto* s : { &socket, &peer.socket })
                if (*s != nullptr)
                    (*s)->close();
        }
        wake.notify_all();
        stopThread (10000);
    }

    void add (const String& name)
    {
        const auto size = uploads && folder->isHere (name) ? folder->fileFor (name).getSize() : 0;
        {
            const std::lock_guard<std::mutex> l (lock);
            const auto n = name.toStdString();
            if (waiting.empty())
                finished.clear();
            if (waiting.count (n) == 0)
            {
                auto before = paused.find (n);
                waiting[n] = before != paused.end() ? before->second : Item { 0, size, 0 };
                waiting[n].when = 0;
            }
            paused.erase (n);
            finished.erase (n);
        }
        wake.notify_all();
    }

    void setSize (const String& name, juce::int64 size)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (auto i = waiting.find (name.toStdString()); i != waiting.end() && i->second.size == 0)
            i->second.size = size;
    }

    void retryNow (const String& name)
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            if (auto i = waiting.find (name.toStdString()); i != waiting.end())
                i->second.when = 0;
        }
        wake.notify_all();
    }

    void forgetAll()
    {
        const std::lock_guard<std::mutex> l (lock);
        for (auto* list : { &waiting, &paused, &finished })
            list->clear();
        held.clear();
    }

    void hold (const String& name, double ms)
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            if (ms > 0)     held[name.toStdString()] = monotonicMs() + ms;
            else            held.erase (name.toStdString());
        }
        wake.notify_all();
    }

    /** It came another way. */
    void cameOtherwise (const String& name)
    {
        const std::lock_guard<std::mutex> l (lock);
        for (auto* list : { &waiting, &paused })
            list->erase (name.toStdString());
    }

    void drop (const String& name)
    {
        const std::lock_guard<std::mutex> l (lock);
        if (auto i = waiting.find (name.toStdString()); i != waiting.end())
        {
            paused[i->first] = i->second;
            waiting.erase (i);
        }
    }

    std::set<String> names() const
    {
        const std::lock_guard<std::mutex> l (lock);
        std::set<String> out;
        for (auto& w : waiting)
            out.insert (String (w.first));
        return out;
    }

    /** How many files, and how many bytes of how many. */
    int remaining (juce::int64& left, juce::int64& all) const
    {
        const std::lock_guard<std::mutex> l (lock);
        left = all = 0;
        for (auto& [n, i] : waiting)
        {
            left += juce::jmax ((juce::int64) 0, i.size - i.at);
            all += i.size;
        }
        for (auto& [n, i] : finished)
            all += i.size;
        return (int) waiting.size();
    }

    void list (std::vector<Transfer>& out) const
    {
        using State = Transfer::State;
        const std::lock_guard<std::mutex> l (lock);
        const auto put = [&] (const std::pair<const std::string, Item>& i, State state)
        {
            out.push_back ({ String (i.first), uploads, state, i.second.size, i.second.at, state == State::active ? getSpeed() : 0.0, state == State::active ? giver.load() : 0 });
        };
        for (auto& i : waiting)     put (i, i.first == current ? State::active : State::queued);
        for (auto& i : paused)      put (i, State::paused);
        for (auto& i : finished)    put (i, State::done);
    }

    void withoutSize (juce::StringArray& out, int most) const
    {
        const std::lock_guard<std::mutex> l (lock);
        for (auto& [n, i] : waiting)
            if (i.size == 0 && out.size() < most)
                out.add (String (n));
    }

    Room room (Meter::Way w) const      { return address.meter->room (w, *talking, address.meter->filesFirst); }
    double getSpeed() const         { return monotonicMs() - lastMoved < 1500 ? speed.load() : 0.0; }

private:
    enum class Outcome { done, later, connectionLost };

    const ServerAddress address;
    const std::shared_ptr<ProjectFolder> folder;
    const std::shared_ptr<std::atomic<int>> person;
    const std::shared_ptr<std::atomic<bool>> talking;
    const bool uploads;

    mutable std::mutex lock;
    std::condition_variable wake;
    struct Item
    {
        double when = 0;                        // the earliest time to try
        juce::int64 size = 0, at = 0;
        bool moved = false;                     // it was not there already
    };
    std::map<std::string, Item> waiting, paused, finished;
    std::map<std::string, double> held;         // until when
    std::string current;                        // under way now
    std::atomic<int> giver { 0 };               // who sends it
    std::unique_ptr<FrameSocket> socket;        // replaced under the lock, used only by this thread

    /** Another guest who gives us files. */
    struct Peer
    {
        int person = 0;
        ServerAddress address;
        std::unique_ptr<FrameSocket> socket;
    };
    Peer peer;
    double peerUsed = 0;

    std::atomic<double> speed { 0 }, lastMoved { -1.0e9 };
    double counted = 0, countedSince = 0;

    /** So much has gone through, and that is how far the file is. */
    void moved (double bytes, juce::int64 at, juce::int64 size)
    {
        const auto now = monotonicMs();
        if (now - lastMoved > 1500)
        {
            counted = 0;
            countedSince = now;
            speed = 0;
        }
        lastMoved = now;
        {
            const std::lock_guard<std::mutex> l (lock);
            if (auto i = waiting.find (current); i != waiting.end())
            {
                i->second.at = at;
                i->second.size = size;
                i->second.moved = true;
            }
        }
        counted += bytes;
        if (now - countedSince > 500)
        {
            const auto fresh = counted * 1000 / (now - countedSince);
            speed = speed > 0 ? speed * 0.7 + fresh * 0.3 : fresh;
            counted = 0;
            countedSince = now;
        }
    }

    void run() override
    {
        double lastUse = 0;
        while (! threadShouldExit())
        {
            String name;
            {
                std::unique_lock<std::mutex> l (lock);
                for (auto& [n, item] : waiting)
                    if (const auto h = held.find (n); item.when <= monotonicMs() && (h == held.end() || h->second <= monotonicMs()))
                    {
                        name = n;
                        current = n;
                        giver = 0;
                        break;
                    }

                if (name.isEmpty())
                {
                    wake.wait_for (l, std::chrono::milliseconds (250));
                    // the server ends idle connections, so close them first
                    if (socket != nullptr && monotonicMs() - lastUse > 20000)
                        socket.reset();
                    if (peer.person != 0 && monotonicMs() - peerUsed > 50000)
                        forgetPeer (l);
                    continue;
                }
            }

            const auto outcome = ! connected()  ? Outcome::connectionLost
                               : uploads        ? send (name)
                                                : fetch (name);
            lastUse = monotonicMs();

            const std::lock_guard<std::mutex> l (lock);
            current.clear();
            if (auto i = waiting.find (name.toStdString()); i != waiting.end())
            {
                if (outcome == Outcome::done)
                {
                    i->second.at = i->second.size;
                    if (i->second.moved)
                        finished.insert (*i);
                    waiting.erase (i);
                }
                else
                    i->second.when = monotonicMs() + (outcome == Outcome::later ? 5000 : 1500);
            }

            if (outcome == Outcome::connectionLost)
                socket.reset();
        }
    }

    bool isWanted (const String& name) const
    {
        const std::lock_guard<std::mutex> l (lock);
        return ! threadShouldExit() && waiting.count (name.toStdString()) != 0;
    }

    /** Signs in where files are given. */
    std::unique_ptr<FrameSocket> open (const ServerAddress& a, int index, int timeout) const
    {
        auto s = a.connect (index, timeout, [this] { return threadShouldExit(); });
        Frame f;
        if (s == nullptr || ! s->read (f, 5000, maxFrame))
            return {};
        const auto challenge = f.json()["challenge"].toString();
        if (! s->write (message ("hello", { { "version", protocolVersion }, { "role", "files" }, { "proof", proofOf (address.password, challenge) } }))
            || ! s->read (f, 5000, maxFrame) || f.json()["t"].toString() != "ready")
            return {};
        return s;
    }

    bool connected()
    {
        if (socket != nullptr && socket->isOpen())
            return true;
        auto s = open (address, *address.good, 4000);
        const std::lock_guard<std::mutex> l (lock);
        socket = std::move (s);
        return socket != nullptr && ! threadShouldExit();
    }

    Outcome send (const String& name)
    {
        juce::int64 size = 0;
        String place;
        if (! folder->isHere (name))
            return Outcome::later;
        const auto read = readerFor (*folder, name, size, place);
        if (! read)
            return Outcome::later;

        Frame f;
        if (! socket->write (message ("put", { { "name", name }, { "size", size }, { "place", place }, { "person", person->load() } })) || ! socket->read (f, replyTimeout, maxFrame))
            return Outcome::connectionLost;

        const auto reply = f.json();
        if (reply["t"].toString() == "have")    return Outcome::done;
        if (reply["t"].toString() != "send")    return Outcome::later;

        Giving g { *socket, (juce::int64) reply["offset"], size, read, [&] { return isWanted (name); }, [this] { return room (Meter::up); },
                   [&] (int n, juce::int64 at) { address.meter->addFile (Meter::up, (size_t) n); moved (n, at, size); }, {}, 0, {} };
        // checking the hash of a long file takes the server a moment
        if (! g.run() || ! socket->read (f, replyTimeout * 5, maxFrame))
            return Outcome::connectionLost;
        return f.json()["t"].toString() == "have" ? Outcome::done : Outcome::later;
    }

    //==============================================================================
    void forgetPeer (std::unique_lock<std::mutex>& l)
    {
        auto old = std::move (peer);
        peer = {};
        l.unlock();
        old = {};                   // its tunnel takes a moment to close
        l.lock();
    }

    /** The likeliest first: the same network, then over the internet, then the rest. */
    bool connectedTo (const var& where)
    {
        const auto who = (int) where["person"];
        if (peer.person == who && peer.socket != nullptr && peer.socket->isOpen())
            return true;
        {
            std::unique_lock<std::mutex> l (lock);
            forgetPeer (l);
            peer.person = who;
        }
        const auto net = [] (const String& ip) { return ip.upToLastOccurrenceOf (".", true, false); };
        const auto mine = ownAddresses();
        juce::StringArray first, last;
        if (auto* list = where["addresses"].getArray())
            for (auto& a : *list)
            {
                const auto ip = a.toString();
                const bool close = ip.startsWith ("127.") || std::any_of (mine.begin(), mine.end(), [&] (auto& m) { return net (m) == net (ip); });
                (close ? first : last).add (ip);
            }
        const auto id = where["internet"].toString();
        if (LinkProgram::isId (id) && LinkProgram::isHere())
        {
            first.add (id);
            last.clear();
        }
        first.addArray (last);
        if (first.isEmpty())
            return false;
        peer.address = { first[0], address.password, (int) where["port"] };
        first.remove (0);
        peer.address.more = first;
        for (int i = 0; i < peer.address.hosts().size() && i < 6 && ! threadShouldExit(); ++i)
            if (auto s = open (peer.address, i, 700))
            {
                const std::lock_guard<std::mutex> l (lock);
                peer.socket = std::move (s);
                return ! threadShouldExit();
            }
        return false;
    }

    /** How far a file is that comes in, from wherever. */
    struct Coming
    {
        juce::File part;
        juce::int64 size = 0;
        String place;
        std::shared_ptr<ProjectFolder::Arriving> arriving;
        juce::int64 has = 0;                    ///< while it comes in
    };

    /** Receives what comes after "sending". "goOn" as in Taking. False if it did not get to the end. */
    bool take (FrameSocket& from, const var& reply, const String& name, Coming& c, const std::function<bool (bool)>& goOn)
    {
        c.size = (juce::int64) reply["size"];
        c.place = reply["place"].toString();
        const auto offset = (juce::int64) reply["offset"];
        if (offset != c.part.getSize())
        {
            folder->endArriving (name, c.arriving);
            c.arriving = {};
            c.part.deleteFile();
            if (offset != 0)
                return false;
        }
        if (c.arriving == nullptr)
            c.arriving = folder->beginArriving (name, c.part, c.size, c.place);
        Taking t { from, c.part, offset, c.size, goOn, [&] (int n, juce::int64 at)
        {
            c.has = at;
            address.meter->addFile (Meter::down, (size_t) n);
            moved (n, at, c.size);
        }, c.arriving, [this] { return room (Meter::down); } };
        return t.run();
    }

    /** From another guest. True if all of it is here. Otherwise "speed" is what they can do, if that was the reason, or 0. */
    bool fetchFromPeer (const var& where, const String& name, Coming& c, double& speed)
    {
        speed = 0;
        Frame f;
        if (! connectedTo (where))
            return false;
        const juce::ScopeGuard used { [this] { peerUsed = monotonicMs(); } };
        bool whole = false;
        if (peer.socket->write (message ("get", { { "name", name }, { "offset", c.part.getSize() } })) && peer.socket->read (f, 10000, maxFrame)
            && f.json()["t"].toString() == "sending")
        {
            // Slow is only what they could give and do not. While they wait for it themselves, it is not their fault.
            double share = 0, asked = -1.0e9;
            const auto from = c.part.getSize();
            auto began = monotonicMs(), lastPiece = began, waited = 0.0;
            auto had = from;
            whole = take (*peer.socket, f.json(), name, c, [&] (bool waits)
            {
                const auto now = monotonicMs();
                // not from the disk: Windows tells the size of a file only once it is closed
                if (c.has > had)
                {
                    had = c.has;
                    lastPiece = now;
                }
                if (waits)
                    waited += 500;
                const auto busy = now - began - waited;
                if (busy > 4000)
                {
                    const auto rate = (double) (had - from) * 1000 / busy;
                    if (now - asked > 4000)                 // how much the server would give me, which changes with what it does
                    {
                        asked = now;
                        if (Frame answer; socket->write (message ("share")) && socket->read (answer, 5000, maxFrame))
                            share = answer.json()["share"];
                        else if (! connected())
                            share = 0;
                    }
                    if (rate < share * 0.7)
                    {
                        speed = juce::jmax (1.0, rate);
                        return false;
                    }
                }
                return isWanted (name) && now - lastPiece < (waits ? 20000 : 8000);
            });
        }
        if (! whole)
        {
            const std::lock_guard<std::mutex> l (lock);
            peer.socket.reset();
        }
        return whole;
    }

    Outcome fetch (const String& name)
    {
        if (folder->isHere (name))
            return Outcome::done;
        if (! folder->isOpen() || folder->arriving (name) != nullptr)
            return Outcome::later;

        Coming c { folder->partFor (name), 0, {}, {}, 0 };
        const juce::ScopeGuard over { [&]
        {
            folder->endArriving (name, c.arriving);
            if (folder->isHere (name))
                c.part.deleteFile();            // found on this computer meanwhile
        } };
        int tried = 0;
        double speed = 0;
        for (;;)
        {
            Frame f;
            if (! socket->write (message ("get", { { "name", name }, { "offset", c.part.getSize() }, { "person", person->load() }, { "tried", tried }, { "speed", speed } }))
                || ! socket->read (f, replyTimeout, maxFrame))
                return Outcome::connectionLost;
            const auto reply = f.json();
            const auto what = reply["t"].toString();
            if (what == "elsewhere" && tried == 0)
            {
                giver = (int) reply["person"];
                if (fetchFromPeer (reply, name, c, speed))
                    break;
                giver = 0;
                if (! isWanted (name))
                    return Outcome::later;
                tried = reply["person"];
                // the server closes a connection where nothing happens
                if (! connected())
                    return Outcome::connectionLost;
                continue;
            }
            if (what != "sending")
                return Outcome::later;
            if (! take (*socket, reply, name, c, [&] (bool) { return isWanted (name); }))
                return Outcome::connectionLost;
            break;
        }

        if (! isWhatItSays (c.part, name, [this] { return ! threadShouldExit(); }))
        {
            if (threadShouldExit())
                return Outcome::later;          // it goes on from here next time
            c.part.deleteFile();
            return Outcome::later;
        }
        return folder->keep (name, c.part, c.place) ? Outcome::done : Outcome::later;
    }
};

//==============================================================================
FileSync::FileSync (ServerAddress a, std::shared_ptr<ProjectFolder> f) : address (std::move (a)), folder (std::move (f))
{
    uploader = std::make_unique<Worker> (address, folder, person, talking, true);
    downloader = std::make_unique<Worker> (address, folder, person, talking, false);
}

FileSync::~FileSync() = default;

void FileSync::forgetAll()
{
    uploader->forgetAll();
    downloader->forgetAll();
}

void FileSync::upload (const String& name)      { if (Document::isValidSharedFile (name)) uploader->add (name); }
void FileSync::download (const String& name)    { if (Document::isValidSharedFile (name) && ! isHere (name)) downloader->add (name); }
void FileSync::hold (const String& name, double ms)  { downloader->hold (name, ms); }
void FileSync::cameOtherwise (const String& name)   { downloader->cameOtherwise (name); }
void FileSync::drop (const String& name)        { uploader->drop (name); downloader->drop (name); }
std::set<String> FileSync::uploading() const    { return uploader->names(); }
std::set<String> FileSync::downloading() const  { return downloader->names(); }
void FileSync::announced (const String& name)   { downloader->retryNow (name); }

FileSync::Progress FileSync::getProgress() const
{
    Progress p;
    p.uploads = uploader->remaining (p.upLeft, p.upAll);
    p.downloads = downloader->remaining (p.downLeft, p.downAll);
    p.up = uploader->getSpeed();
    p.down = downloader->getSpeed();
    return p;
}

std::vector<FileSync::Transfer> FileSync::getTransfers() const
{
    std::vector<Transfer> out;
    uploader->list (out);
    downloader->list (out);
    std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.state < b.state; });
    return out;
}

juce::StringArray FileSync::sizesWanted (int most) const
{
    juce::StringArray out;
    downloader->withoutSize (out, most);
    return out;
}

void FileSync::setSize (const String& name, juce::int64 size)
{
    if (size > 0)
        downloader->setSize (name, size);
}
} // namespace nd
