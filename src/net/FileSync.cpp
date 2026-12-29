#include "FileSync.h"
#include "Pieces.h"
#include "Transfer.h"
#include "../core/Document.h"
#include <juce_cryptography/juce_cryptography.h>
#include <thread>

namespace nd
{
using juce::DynamicObject;
using juce::File;
using juce::String;
using juce::var;

namespace
{
constexpr int replyTimeout = 60000;
constexpr size_t maxFrame = 64u << 20;
constexpr juce::int64 worthSharing = 1 << 20;   // less than that comes from one person
constexpr size_t mostGivers = 6;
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
            if (socket != nullptr)
                socket->close();
            for (auto& [who, p] : peers)
                if (p->socket != nullptr)
                    p->socket->close();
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
            out.push_back ({ String (i.first), uploads, state, i.second.size, i.second.at, state == State::active ? getSpeed() : 0.0, state == State::active ? givers : std::vector<int> { 0 } });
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
    std::vector<int> givers { 0 };              // who sends it, under the lock
    std::unique_ptr<FrameSocket> socket;        // replaced under the lock, used only by this thread

    /** Another guest who gives us files. */
    struct Peer
    {
        int person = 0;
        ServerAddress address;
        std::unique_ptr<FrameSocket> socket;
        double used = 0, failed = -1.0e9;
        double speed = 0;                       ///< bytes in a second
    };
    std::map<int, std::unique_ptr<Peer>> peers;     // the map under the lock
    double hostSpeed = 0;
    std::mutex counting;

    std::atomic<double> speed { 0 }, lastMoved { -1.0e9 };
    double counted = 0, countedSince = 0;

    /** So much has gone through, and that is how far the file is. */
    void moved (double bytes, juce::int64 at, juce::int64 size)
    {
        const std::lock_guard<std::mutex> c (counting);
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
                        givers = { 0 };
                        break;
                    }

                if (name.isEmpty())
                {
                    wake.wait_for (l, std::chrono::milliseconds (250));
                    // the server ends idle connections, so close them first
                    if (socket != nullptr && monotonicMs() - lastUse > 20000)
                        socket.reset();
                    forgetPeers (l);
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
    std::unique_ptr<FrameSocket> open (const ServerAddress& a, int index, int timeout, const std::function<bool()>& isOver = {}) const
    {
        // the connection outlives what it was opened for
        const auto opening = std::make_shared<std::function<bool()>> (isOver);
        auto s = a.connect (index, timeout, [this, opening] { return threadShouldExit() || (*opening && (*opening)()); });
        const juce::ScopeGuard opened { [&] { *opening = {}; } };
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
    /** Those who have given nothing for a while. */
    void forgetPeers (std::unique_lock<std::mutex>& l)
    {
        for (auto i = peers.begin(); i != peers.end();)
        {
            if (i->second->socket == nullptr || monotonicMs() - i->second->used < 50000)
            {
                ++i;
                continue;
            }
            auto old = std::move (i->second->socket);
            auto way = std::exchange (i->second->address, ServerAddress());
            l.unlock();
            old.reset();            // its tunnel takes a moment to close
            way = {};
            l.lock();
            i = peers.begin();
        }
    }

    Peer& peerFor (int person)
    {
        const std::lock_guard<std::mutex> l (lock);
        auto& p = peers[person];
        if (p == nullptr)
            p = std::make_unique<Peer>();
        p->person = person;
        return *p;
    }

    /** The likeliest first: the same network, then over the internet, then the rest. */
    bool connectedTo (Peer& peer, const var& where, const std::function<bool()>& isOver = {})
    {
        peer.used = monotonicMs();
        if (peer.socket != nullptr && peer.socket->isOpen())
            return true;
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
        for (int i = 0; i < peer.address.hosts().size() && i < 6 && ! threadShouldExit() && ! (isOver && isOver()); ++i)
            if (auto s = open (peer.address, i, 700, isOver))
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
        }, c.arriving, [this] { return room (Meter::down); }, {} };
        return t.run();
    }

    /** From another guest. True if all of it is here. Otherwise "speed" is what they can do, if that was the reason, or 0. */
    bool fetchFromPeer (const var& where, const String& name, Coming& c, double& speed)
    {
        speed = 0;
        Frame f;
        auto& peer = peerFor ((int) where["person"]);
        if (! connectedTo (peer, where))
            return false;
        const juce::ScopeGuard used { [&] { peer.used = monotonicMs(); } };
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

    //==============================================================================
    /** One piece from one person. False if this connection cannot be used any more. */
    bool takePiece (FrameSocket& from, const Pieces::Job& job, Pieces& pieces, const String& name, juce::int64 size, double& speed)
    {
        Frame f;
        if (! from.write (message ("get", { { "name", name }, { "offset", job.from }, { "until", job.to } })) || ! from.read (f, 10000, maxFrame)
            || f.json()["t"].toString() != "sending" || (juce::int64) f.json()["offset"] != job.from || (juce::int64) f.json()["size"] != size)
        {
            pieces.failed (job.id);
            return false;
        }
        const auto began = monotonicMs();
        auto last = began;
        Taking t { from, {}, job.from, job.to, [&] (bool) { return isWanted (name) && ! pieces.isOver() && monotonicMs() - last < 15000; }, [&] (int n, juce::int64)
        {
            address.meter->addFile (Meter::down, (size_t) n);
            moved (n, pieces.has(), size);
        }, nullptr, [this] { return room (Meter::down); }, [&] (const void* data, size_t n)
        {
            last = monotonicMs();
            return pieces.arrived (job.id, data, n, last);
        } };
        const bool whole = t.run();
        if (! whole)
            pieces.failed (job.id);
        if (const auto took = monotonicMs() - began; last > began)
        {
            const auto now = (double) (juce::jmax (job.from, t.offset) - job.from) * 1000 / juce::jmax (2.0, took);
            speed = speed > 0 ? speed * 0.4 + now * 0.6 : now;
        }
        return whole;
    }

    /** From everybody who has all of it, at the same time. False: nobody else has it, or it did not get to the end. "lost": the connection to the host is gone. */
    bool fetchFromAll (const String& name, Coming& c, bool& lost)
    {
        lost = false;
        DynamicObject::Ptr speeds = new DynamicObject();
        {
            const std::lock_guard<std::mutex> l (lock);
            for (auto& [who, p] : peers)
                if (p->speed > 0)
                    speeds->setProperty (String (who), p->speed);
        }
        Frame f;
        if (! socket->write (message ("who", { { "name", name }, { "person", person->load() }, { "speeds", var (speeds.get()) } })) || ! socket->read (f, replyTimeout, maxFrame))
        {
            lost = true;
            return false;
        }
        const auto reply = f.json();
        c.size = (juce::int64) reply["size"];
        c.place = reply["place"].toString();
        if (c.size - c.part.getSize() < worthSharing)
            return false;
        std::vector<var> doors;
        if (auto* a = reply["people"].getArray())
            for (auto& d : *a)
                if (monotonicMs() - peerFor (d["person"]).failed > 60000)
                    doors.push_back (d);
        std::stable_sort (doors.begin(), doors.end(), [] (auto& a, auto& b) { return (double) a["speed"] > (double) b["speed"]; });
        if (doors.size() > mostGivers)
            doors.resize (mostGivers);
        if (doors.empty())
            return false;

        // a stream of its own for each of them. They ask first, and then wait until it is said that it begins
        std::unique_ptr<Pieces> pieces;
        std::unique_ptr<juce::FileOutputStream> out;
        std::atomic<int> state { 0 }, asking { (int) doors.size() }, have { 0 };       // 1: go, 2: it is over
        const auto together = [&]
        {
            const std::lock_guard<std::mutex> l (lock);
            double all = hostSpeed;
            for (auto g : givers)
                if (const auto p = peers.find (g); g != 0 && p != peers.end())
                    all += p->second->speed;
            return all;
        };
        std::vector<std::thread> threads;
        for (auto& door : doors)
            threads.emplace_back ([&, door]
            {
                auto& peer = peerFor (door["person"]);
                const auto isOver = [&] { return state == 2; };
                const auto lose = [&]
                {
                    peer.failed = monotonicMs();
                    const std::lock_guard<std::mutex> l (lock);
                    peer.socket.reset();
                };
                bool there = connectedTo (peer, door, isOver);
                if (! there && state != 2)
                    peer.failed = monotonicMs();
                if (there)
                {
                    Frame g;
                    there = peer.socket->write (message ("has", { { "name", name } }));
                    for (int i = 0; there && ! peer.socket->isWaiting (50); ++i)
                        there = i < 100 && state != 2 && ! threadShouldExit() && peer.socket->isOpen();
                    there = there && peer.socket->read (g, 1000, maxFrame);
                    if (! there)
                        lose();
                    there = there && (juce::int64) g.json()["size"] == c.size;
                }
                if (there)
                    ++have;
                --asking;
                while (there && state == 0 && ! threadShouldExit())
                    juce::Thread::sleep (5);
                if (! there || state != 1)
                    return;
                {
                    const std::lock_guard<std::mutex> l (lock);
                    givers.push_back (peer.person);
                }
                while (state == 1 && ! pieces->isOver() && isWanted (name))
                {
                    const auto job = pieces->take (peer.speed, together(), monotonicMs());
                    if (! job)
                    {
                        juce::Thread::sleep (20);
                        continue;
                    }
                    if (! takePiece (*peer.socket, *job, *pieces, name, c.size, peer.speed))
                    {
                        if (! pieces->isOver())
                            lose();
                        else
                        {
                            const std::lock_guard<std::mutex> l (lock);
                            peer.socket.reset();
                        }
                        break;
                    }
                }
                peer.used = monotonicMs();
                const std::lock_guard<std::mutex> l (lock);
                std::erase (givers, peer.person);
            });
        const juce::ScopeGuard end { [&]
        {
            state = 2;
            for (auto& t : threads)
                t.join();
            const std::lock_guard<std::mutex> l (lock);
            givers = { 0 };
        } };

        for (const auto until = monotonicMs() + 1500; asking > 0 && monotonicMs() < until && ! threadShouldExit() && ! (have > 0 && monotonicMs() > until - 1200);)
            juce::Thread::sleep (5);
        if (have == 0 || ! isWanted (name))
            return false;

        c.arriving = folder->beginArriving (name, c.part, c.size, c.place);
        if (c.arriving == nullptr)
            return false;
        out = std::make_unique<juce::FileOutputStream> (c.part, 16);
        if (out->failedToOpen())
            return false;
        auto written = c.part.getSize();
        pieces = std::make_unique<Pieces> (written, c.size, [&] (const void* data, size_t n)
        {
            constexpr size_t part32 = 32768;            // see Taking
            for (size_t done = 0; done < n; done += part32)
                if (! out->write (static_cast<const char*> (data) + done, juce::jmin (part32, n - done)))
                    return false;
            written += (juce::int64) n;
            c.arriving->reached (written);
            return true;
        });
        state = 1;
        // the host is one of them, and does alone what the others do not manage
        while (! pieces->isOver() && isWanted (name))
        {
            const auto job = pieces->take (hostSpeed, together(), monotonicMs());
            if (! job)
                juce::Thread::sleep (20);
            else if (! takePiece (*socket, *job, *pieces, name, c.size, hostSpeed))
            {
                // what is still on its way in there belongs to nobody
                {
                    const std::lock_guard<std::mutex> l (lock);
                    socket.reset();
                }
                if (! connected())
                {
                    lost = true;
                    break;
                }
            }
        }
        const bool whole = pieces->isDone();
        state = 2;
        for (auto& t : threads)
            t.join();
        threads.clear();
        out->flush();
        const bool good = ! out->getStatus().failed();
        out.reset();
        lost = lost && ! whole;
        return whole && good;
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
        bool lost = false;
        const bool fromAll = fetchFromAll (name, c, lost);
        if (lost)
            return Outcome::connectionLost;
        if (! fromAll && ! isWanted (name))
            return Outcome::later;
        while (! fromAll)
        {
            Frame f;
            if (! socket->write (message ("get", { { "name", name }, { "offset", c.part.getSize() }, { "person", person->load() }, { "tried", tried }, { "speed", speed } }))
                || ! socket->read (f, replyTimeout, maxFrame))
                return Outcome::connectionLost;
            const auto reply = f.json();
            const auto what = reply["t"].toString();
            if (what == "elsewhere" && tried == 0)
            {
                {
                    const std::lock_guard<std::mutex> l (lock);
                    givers = { (int) reply["person"] };
                }
                if (fetchFromPeer (reply, name, c, speed))
                    break;
                {
                    const std::lock_guard<std::mutex> l (lock);
                    givers = { 0 };
                }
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
