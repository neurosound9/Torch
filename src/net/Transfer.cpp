#include "Transfer.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
namespace
{
constexpr double calm = 150, calmWhileTalking = 60;     // ms that the line may be held up
constexpr double mostExcused = 120;                     // ms that it is late all by itself
constexpr double smallest = 8192, biggest = 32.0 * (1 << 20);
constexpr int idle = 60000;
constexpr size_t biggestFrame = 1 << 20;
}

size_t Pace::piece() const
{
    // a big one would hold up the line by itself
    const auto most = rate > 0 ? juce::jmin (window / 4, rate * 0.015) : window / 4;
    return (size_t) juce::jlimit (2048.0, 262144.0, most);
}

/** Bytes in a second for files, as long as others need the line too. */
double Pace::allowed (const Room& room) const
{
    // a reserve for what may begin at any moment, which is no use if it is most of a weak line
    const auto reserve = room.hurry ? juce::jmin (10.0e3, line * 0.1) : juce::jmin (0.3e6 / 8, line * 0.3);
    const auto kept = juce::jmax (1.25 * room.used, reserve, line * 0.03);          // nobody knows a fast line to a percent
    return juce::jmax (always, line * 0.2, (line - kept) * yield);
}

bool Pace::maySend (double now, const Room& room)
{
    const bool shares = room.talk && line > 0;          // in a hurry only the window counts, see fill()
    if (shares && now < nextAt)
        return false;
    if (inFlight > 0 && (double) inFlight + (double) piece() > window)
    {
        full = now;
        return false;
    }
    if (shares)
        nextAt = juce::jmax (now - 50, nextAt) + (double) piece() / allowed (room) * 1000;
    return true;
}

void Pace::sent (double now, juce::int64 end)
{
    onTheWay.push_back ({ end, now });
    inFlight = end - confirmed;
}

double Pace::Came::add (double now, double n)
{
    parts.push_back ({ now, n });
    bytes += n;
    while (parts.size() > 2 && now - parts[1].first > span)
    {
        bytes -= parts.front().second;
        parts.pop_front();
    }
    const auto since = now - parts.front().first;
    return since > 0 ? (bytes - parts.front().second) * 1000 / since : 0;           // the first one came before
}

/** The files come first: as much on its way as keeps the line full, however late the answers are. Everything else waits up to
    "queue" for it. More than the line has done lately is tried all the time, and if nothing more comes through, it stays at that. */
void Pace::fill (double seconds, double best, bool wasFull, double bytes, bool known)
{
    constexpr double queue = 400;
    const auto wanted = 1.25 * juce::jmax (top, usual) * (best + queue) / 1000;
    top *= 1 - 0.1 * seconds;               // it may have got worse
    if (starting)
    {
        if (wasFull)
            window += bytes;
        starting = ! known || window < 1.5 * wanted;
    }
    else
        window = juce::jmax (wanted, 16384.0);
    window = juce::jlimit (smallest, biggest, window);
}

void Pace::arrived (double now, juce::int64 end, const Room& room)
{
    double took = -1;
    while (! onTheWay.empty() && onTheWay.front().end <= end)
    {
        took = now - onTheWay.front().at;
        onTheWay.pop_front();
    }
    if (took < 0)
        return;
    const auto bytes = (double) (end - confirmed);
    const bool wasFull = (double) inFlight > window / 2, shares = room.talk || room.hurry;
    const auto waited = (double) inFlight;
    confirmed = end;
    inFlight = onTheWay.empty() ? 0 : onTheWay.back().end - end;
    const auto seconds = lastTime > 0 ? juce::jlimit (0.0, 1.0, (now - lastTime) / 1000) : 0.0;
    lastTime = now;

    if (const auto r = shortly.add (now, bytes); r > 0)
        rate = r;
    usual = longer.add (now, bytes);
    const bool known = now - longer.parts.front().first > 800;
    top *= 1 - 0.005 * seconds;
    if (known)
        top = juce::jmax (top, usual);

    // how long it takes at best: over the last minute or two, as the way may change
    if (shortestLately < 0 || now - latelySince > 60000)
    {
        shortest = shortestLately;
        shortestLately = took;
        latelySince = now;
    }
    shortestLately = juce::jmin (shortestLately, took);
    usually = usually > 0 ? usually + (took - usually) * juce::jmin (1.0, seconds * 2) : took;
    const auto best = shortest < 0 ? shortestLately : juce::jmin (shortest, shortestLately);

    if (room.hurry)
        return fill (seconds, best, wasFull, bytes, known);

    // single late answers mean nothing, a wireless network has them all the time
    delays.push_back ({ now, took });
    while (delays.size() > 1 && now - delays.front().first > 1000)
        delays.pop_front();
    auto lately = took, inASecond = took;
    for (auto& d : delays)
    {
        inASecond = juce::jmin (inASecond, d.second);
        if (now - d.first <= juce::jmax (100.0, best))
            lately = juce::jmin (lately, d.second);
    }
    const auto held = lately - best - excused, most = room.talk && ! room.hurry ? calmWhileTalking : calm;
    const bool late = held > most / 2, mayCut = now - lastCut > juce::jmax (400.0, lately);
    const bool stands = inASecond - best - excused > most / 2 && now - delays.front().first > 700;       // not a single answer was quick
    const auto others = shares ? room.used : 0.0;

    const bool keepsUp = shares && line > 0 && known && usual > 0.85 * allowed (room);
    if (line > 0)
    {
        // Perhaps it can do more by now. Back to what it could before goes faster: most of the time it was only a bad moment
        if (! late || (keepsUp && ! stands))
            line *= 1 + seconds * (line < before ? 0.25 : juce::jlimit (0.0, 0.3, (now - lastFull - 2000) / 1000 * 0.03));
        if (known)
            line = juce::jmax (line, usual + others);
        if (stands)
            lastStood = now;
        // All of it gets through, but nothing in time: a little more than the line can do. If less of it does not help, then the
        // files are not the reason. The line is like that, or somebody else fills it, and to starve would be of no use to anybody
        if (shares && stands && known && now - lastFull > 2000)
        {
            if (const auto lag = inASecond - best; stood > 0 && lag > stood * 0.85)
            {
                excused = juce::jmin (mostExcused, lag);
                stood = 0;
                line = juce::jmax (line, before);
            }
            else
            {
                stood = lag;
                before = juce::jmax (before, line);
                line = juce::jmin (line, juce::jmax ((usual + others) * 0.88, top * 0.8 + others));
            }
            lastFull = now;
        }
        else if (stood > 0 && now - lastStood > 1000)
        {
            stood = 0;
            before = juce::jmin (before, line / 0.88);          // it did help, so that is what it can do
        }
        // The same if it is late most of the time, however little the files take
        lateness += (lately - best - lateness) * juce::jmin (1.0, seconds);
        gaveWay = shares && yield < 0.65 ? gaveWay + (now - lastShort > 2000 ? seconds : 0) : juce::jmax (0.0, gaveWay - 2 * seconds);
        if (gaveWay > 4)
        {
            gaveWay = 0;
            excused = juce::jmin (mostExcused, juce::jmax (excused, lateness));
            line = juce::jmax (line, juce::jmin (before, line * 1.5));
        }
        excused = shares ? excused * (1 - 0.01 * seconds) : 0;
        before *= 1 - 0.02 * seconds;
        yield = room.hurry ? 1.0 : juce::jlimit (0.6, 1.0, yield + (late ? -0.25 : 0.15) * seconds);
    }

    /*  Late answers alone do not say that the line is full. A wireless network or a tunnel is late all by itself, and to
        take what the files get just now for all that the line can do would leave them less after each bad moment, until
        there is nothing. It is full if less comes through than the files were allowed to send. */
    if (late && rate > 0 && mayCut)
    {
        const bool first = line <= 0;
        if (first || ! shares || (known && ! keepsUp && (now - full < 500 || waited > usual * (best + most) / 1000 + 3.0 * (double) piece())))
        {
            lastFull = lastShort = now;
            before = juce::jmax (before, line);
            top = juce::jmax (usual, top * 0.8);
            line = first ? rate + others : juce::jmax (usual + others, line * 0.7);
        }
        lastCut = now;
        starting = false;
        window *= held > most ? 0.6 : 0.85;
    }
    else if (starting)
    {
        if (wasFull)
            window += bytes;
    }
    else if (wasFull || held > most)
        window += juce::jlimit (-1.0, 1.0, (most - held) / most) * bytes / window * juce::jmax (4096.0, window / 8);

    // never less on its way than half of what the line has shown it can carry
    auto least = top * 0.5 * (best + 40);
    if (shares && line > 0)         // "allowed" says how fast it goes. The answers may take as long as they usually do
        least = juce::jmax (least, allowed (room) * juce::jmin (usually * 1.5, best + calm) + 3000.0 * (double) piece());
    window = juce::jlimit (juce::jmin (biggest, juce::jmax (smallest, least / 1000)), biggest, window);
}

//==============================================================================
bool Giving::run()
{
    juce::HeapBlock<char> buffer (1 << 18);
    pace.begin (offset);
    auto lastWord = monotonicMs(), lastAnswer = lastWord;
    const auto keep = [&] { return room().with (there); };
    const auto listen = [&] (int ms)
    {
        while (socket.isWaiting (ms))
        {
            ms = 0;
            Frame f;
            if (! socket.read (f, 10000, 64) || f.kind != FrameKind::data || f.payload.getSize() != 16)
                return false;
            const auto* what = static_cast<const char*> (f.payload.getData()) + 8;
            there.used = (double) juce::ByteOrder::littleEndianInt (what);
            const auto flags = juce::ByteOrder::littleEndianInt (what + 4);
            there.talk = (flags & 1) != 0;
            there.hurry = (flags & 2) != 0;
            pace.arrived (monotonicMs(), (juce::int64) juce::ByteOrder::littleEndianInt64 (f.payload.getData()), keep());
            lastAnswer = monotonicMs();
            if (offset >= size && pace.isAllThere())
                break;                  // what comes now is the next request
        }
        return socket.isOpen();
    };

    while (offset < size)
    {
        if (! goOn() || ! listen (0))
            return false;
        const auto now = monotonicMs();
        if (pace.isAllThere())
            lastAnswer = now;
        else if (now - lastAnswer > idle)
            return false;
        if (! pace.maySend (now, keep()))
        {
            if (! listen (2))
                return false;
            busy += monotonicMs() - now;
            continue;
        }
        const auto n = read (offset, buffer, (int) juce::jmin ((juce::int64) pace.piece(), size - offset));
        if (n < 0)
            return false;
        if (n == 0)
        {
            if (now - lastWord > 500)
            {
                lastWord = now;
                if (! socket.write (message ("waiting")))
                    return false;
            }
            if (! listen (10))
                return false;
            continue;
        }
        offset += n;
        pace.sent (now, offset);
        if (! socket.write (FrameKind::data, buffer, (size_t) n))
            return false;
        moved (n, offset);
        busy += monotonicMs() - now;
        lastWord = now;
    }
    while (! pace.isAllThere())
    {
        const auto now = monotonicMs();
        if (! goOn() || now - lastAnswer > idle || ! listen (20))
            return false;
        busy += monotonicMs() - now;
    }
    return true;
}

bool Taking::run()
{
    std::unique_ptr<juce::FileOutputStream> out;
    if (into == nullptr)
    {
        out = std::make_unique<juce::FileOutputStream> (part, 16);      // appends, and writes at once
        if (out->failedToOpen())
            return false;
    }
    auto last = monotonicMs();
    while (offset < size)
    {
        if (! socket.isWaiting (50))
        {
            if (! goOn (false) || ! socket.isOpen() || monotonicMs() - last > idle)
                return false;
            continue;
        }
        Frame f;
        if (! socket.read (f, idle, biggestFrame))
            return false;
        last = monotonicMs();
        if (f.kind == FrameKind::json)
        {
            if (! goOn (true))
                return false;
            continue;
        }
        const auto n = f.payload.getSize();
        if (n == 0 || offset + (juce::int64) n > size)
            return false;
        // in small parts: on a removable disk Windows waits for the disk with every write of 64 KB or more
        constexpr size_t part32 = 32768;
        if (out == nullptr && ! into (f.payload.getData(), n))
            return false;
        for (size_t done = 0; out != nullptr && done < n; done += part32)
            if (! out->write (static_cast<const char*> (f.payload.getData()) + done, juce::jmin (part32, n - done)))
                return false;
        offset += (juce::int64) n;
        if (arriving != nullptr)
            arriving->reached (offset);
        moved ((int) n, offset);
        char answer[16];
        const auto until = juce::ByteOrder::swapIfBigEndian (offset);
        const auto here = room();
        const auto needs = juce::ByteOrder::swapIfBigEndian ((juce::uint32) juce::jlimit (0.0, 1.0e9, here.used));
        const auto flags = juce::ByteOrder::swapIfBigEndian ((juce::uint32) ((here.talk ? 1 : 0) | (here.hurry ? 2 : 0)));
        std::memcpy (answer, &until, 8);
        std::memcpy (answer + 8, &needs, 4);
        std::memcpy (answer + 12, &flags, 4);
        if (! socket.write (FrameKind::data, answer, sizeof (answer)) || ! goOn (false))
            return false;
    }
    if (out == nullptr)
        return true;
    out->flush();
    return ! out->getStatus().failed();
}

//==============================================================================
std::function<int (juce::int64, void*, int)> readerFor (ProjectFolder& folder, const juce::String& name, juce::int64& size, juce::String& place)
{
    if (auto a = folder.arriving (name))
    {
        size = a->size;
        place = a->place;
        return [a] (juce::int64 at, void* to, int most) { return a->read (at, to, most); };
    }
    auto in = std::make_shared<juce::FileInputStream> (folder.fileFor (name));
    if (in->failedToOpen())
        return {};
    size = in->getTotalLength();
    place = folder.placeOf (name);
    return [in] (juce::int64 at, void* to, int most)
    {
        if (in->getPosition() != at)
            in->setPosition (at);
        const auto n = in->read (to, most);
        return n > 0 ? n : -1;
    };
}

bool isWhatItSays (const juce::File& content, const juce::String& name, const std::function<bool()>& goOn)
{
    struct Stoppable : juce::FileInputStream
    {
        Stoppable (const juce::File& f, const std::function<bool()>& g) : juce::FileInputStream (f), goOn (g) {}
        int read (void* to, int most) override      { return goOn() ? juce::FileInputStream::read (to, most) : 0; }
        bool isExhausted() override                 { return ! goOn() || juce::FileInputStream::isExhausted(); }
        const std::function<bool()>& goOn;
    } in (content, goOn);
    return in.openedOk() && juce::SHA256 (in).toHexString() == name.upToFirstOccurrenceOf (".", false, false) && goOn();
}

bool giveFile (FrameSocket& socket, ProjectFolder& folder, const juce::String& name, juce::int64 offset, const std::function<bool()>& goOn,
               const std::function<Room()>& room, const std::function<void (int, juce::int64)>& moved, juce::int64 until, Pace* pace)
{
    juce::int64 size = 0;
    juce::String place;
    const auto read = readerFor (folder, name, size, place);
    if (! read)
        return socket.write (message ("missing"));
    if (offset < 0 || offset > size)
        offset = 0;
    if (! socket.write (message ("sending", { { "size", size }, { "offset", offset }, { "place", place } })))
        return false;
    Giving g { socket, offset, until > offset ? juce::jmin (until, size) : size, read, goOn, room, moved, pace != nullptr ? *pace : Pace(), 0, {} };
    const bool whole = g.run();
    if (pace != nullptr)
        *pace = g.pace;
    return whole;
}
} // namespace nd
