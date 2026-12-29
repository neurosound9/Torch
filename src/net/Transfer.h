#pragma once
#include "ProjectFolder.h"
#include "Wire.h"

/** How a file goes from one computer to another, in both directions the same: data frames, each answered with how much has
    arrived. From the answers the sender knows how fast the line is and when it is filling up. */
namespace nd
{
/** How much may be on its way. What waits in the buffers of a router holds up everything else on the same line: the voices,
    the edits, the transport. So this fills the line, but slows down as soon as the answers take longer than they could.
    While people talk it also leaves as much of the line free as they really need. What the line can do is measured all the
    time, so what is left for files changes with it. Files always get a little, on any line. Times are in ms, sizes in bytes. */
class Pace
{
public:
    /** What is there already. Once, before the first piece. */
    void begin (juce::int64 offset)         { confirmed = offset; }
    /** Whether the next piece may go now. */
    bool maySend (double now, const Room&);
    /** How big it should be. */
    size_t piece() const;
    void sent (double now, juce::int64 end);
    /** Everything up to here has arrived. */
    void arrived (double now, juce::int64 end, const Room&);
    bool isAllThere() const                 { return onTheWay.empty(); }
    juce::int64 waiting() const             { return inFlight; }
    /** Bytes in a second, lately. */
    double getRate() const                  { return rate; }
    /** What files get on any line, however much there is to talk about. */
    static constexpr double always = 12000;

private:
    struct Piece { juce::int64 end; double at; };
    std::deque<Piece> onTheWay;
    std::deque<std::pair<double, double>> delays;       // (when, how long), of the last moment
    juce::int64 confirmed = 0, inFlight = 0;
    double window = 32768, rate = 0;
    double shortest = -1, shortestLately = -1, latelySince = 0;
    /** How much came in the last so many ms. */
    struct Came
    {
        double span;
        std::deque<std::pair<double, double>> parts;
        double bytes = 0;
        double add (double now, double n);              // gives back the bytes in a second
    };
    Came shortly { 250, {}, 0 }, longer { 2000, {}, 0 };
    double usually = 0;                                 // how long an answer takes, on average
    double usual = 0, top = 0;                          // over a second or two, and the most of that, slowly forgotten
    double lastCut = 0, lastFull = 0, lastShort = 0, lastStood = 0, lastTime = 0;
    double line = 0, before = 0, nextAt = 0;            // what the line can do with everything on it, as far as we know, and before it got worse. 0: it was never full
    double lateness = 0, gaveWay = 0;                   // on average, and for how many seconds the files have taken less because of it
    double stood = 0, excused = 0;                       // how late everything was before the files gave way, and what is late without them
    double yield = 1;                                   // less than its share, while something is held up that may be somebody else's
    double full = -10000;                               // when there was last more to send than could be on its way
    bool starting = true;

    double allowed (const Room&) const;
    void fill (double seconds, double best, bool wasFull, double bytes, bool known);
};

/** Gives a file, or what is there of it so far. */
struct Giving
{
    FrameSocket& socket;
    juce::int64 offset = 0, size = 0;
    /** Reads from this place on. -1: impossible, 0: not there yet. */
    std::function<int (juce::int64 at, void*, int most)> read;
    std::function<bool()> goOn;                         ///< false ends it, and with it the connection
    std::function<Room()> room;                         ///< what this computer needs. The other one tells its own
    std::function<void (int bytes, juce::int64 at)> moved;
    Pace pace;
    double busy = 0;                                    ///< ms in which there was something to send
    Room there;

    /** False if the connection cannot be used any more. */
    bool run();
};

/** Receives what "Giving" gives, and appends it to a file. */
struct Taking
{
    FrameSocket& socket;
    juce::File part;
    juce::int64 offset = 0, size = 0;
    std::function<bool (bool waits)> goOn;              ///< "waits": the other side has nothing to give at the moment
    std::function<void (int bytes, juce::int64 at)> moved;
    std::shared_ptr<ProjectFolder::Arriving> arriving;  ///< if others may have it before it is complete
    std::function<Room()> room;                         ///< what this side of the line has to keep free
    std::function<bool (const void*, size_t)> into;     ///< takes the bytes instead of the file

    bool run();
};

/** Reads a file of the project, also one that is still arriving. nullptr if it is not here. "size" and "place" are filled in. */
std::function<int (juce::int64, void*, int)> readerFor (ProjectFolder&, const juce::String& name, juce::int64& size, juce::String& place);
/** Whether the content of a file is the one its name says. A long one takes seconds: "goOn" can end that, and then it is false. */
bool isWhatItSays (const juce::File& content, const juce::String& name, const std::function<bool()>& goOn);
/** "until": only that far; 0 is all of it. "pace": what is known of this connection from before, if it is kept.
    Answers {"get"}: "missing", or "sending" and the file. False if the connection cannot be used any more. */
bool giveFile (FrameSocket&, ProjectFolder&, const juce::String& name, juce::int64 offset, const std::function<bool()>& goOn,
               const std::function<Room()>& room, const std::function<void (int bytes, juce::int64 at)>& moved, juce::int64 until = 0, Pace* pace = nullptr);
} // namespace nd
