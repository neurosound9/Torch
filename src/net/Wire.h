#pragma once
#include <functional>
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

/** Length-prefixed frames over TCP: [u32 size][u8 kind][payload], little endian. */
namespace nd
{
constexpr int protocolVersion = 27;
constexpr auto versionName = "0.36.2";        ///< the first TORCH that speaks it
constexpr int defaultPort = 47800;

enum class FrameKind : juce::uint8 { json = 1, data = 2 };

struct Frame
{
    FrameKind kind = FrameKind::json;
    juce::MemoryBlock payload;

    juce::var json() const          { return juce::JSON::parse (payload.toString()); }
};

/** Blocking read and write of single frames. One reader and one writer may work at the same time. */
class FrameSocket
{
public:
    explicit FrameSocket (std::unique_ptr<juce::StreamingSocket>);
    ~FrameSocket()                  { close(); }

    static std::unique_ptr<FrameSocket> connect (const juce::String& host, int port, int timeoutMs);
    /** Comes back at once when "cancelled" says so, although the system cannot be told to give up.
        The socket goes on asking it while it waits for something to read. */
    static std::unique_ptr<FrameSocket> connect (const juce::String& host, int port, int timeoutMs, const std::function<bool()>& cancelled);

    /** False on a closed connection, silence longer than the timeout, or a frame over the limit. */
    bool read (Frame&, int timeoutMs, size_t maxBytes);
    bool write (FrameKind, const void* data, size_t size);
    bool write (const juce::var& message);

    /** Whether something to read comes within this time. Belongs to the thread that reads. */
    bool isWaiting (int timeoutMs);

    void close();
    bool isOpen() const             { return open; }
    juce::String peerAddress() const    { return socket->getHostName(); }
    int peerPort() const                { return socket->getPort(); }

private:
    std::unique_ptr<juce::StreamingSocket> socket;
    std::atomic<bool> open { true };
    std::function<bool()> giveUp;

    bool readBytes (void* dest, size_t size, int timeoutMs);
    bool writeBytes (const void* src, size_t size);
};

/** What one end of a line wants to be kept free of files. */
struct Room
{
    bool talk = false;          ///< live sound or pictures go over it
    bool hurry = false;         ///< somebody wants the files first. Only the edits and the transport still need a little
    double used = 0;            ///< what everything but the files takes, in bytes a second

    /** What both ends need. In a hurry it is the line of that person that everything waits for. */
    Room with (const Room& other) const
    {
        if (hurry != other.hurry)
            return hurry ? *this : other;
        if (talk != other.talk)
            return talk ? *this : other;
        return { talk, hurry, juce::jmax (used, other.used) };
    }
};

/** Counts what goes through the line of this computer, so that files know how much of it they have to leave free. */
class Meter
{
public:
    enum Way { up, down };
    std::atomic<bool> filesFirst { false };     ///< see Room::hurry, wanted on this computer

    void add (Way, size_t bytes);
    void addFile (Way, size_t bytes);
    /** What to keep free on this line. "talk": live sound or pictures are going around. That counts for nothing on a line that has shown it can do far more
        than all that goes through it now: then it is somebody else's line that is full. */
    Room room (Way, bool talk, bool hurry = false) const;

private:
    static constexpr double step = 250;
    static constexpr size_t steps = 16;
    struct Count { juce::int64 at = 0; double bytes = 0; };
    using Counts = std::array<Count, steps>;
    mutable std::mutex lock;
    std::array<Counts, 2> others {}, files {};
    mutable std::array<double, 2> most {};      ///< what went through at best

    static void count (Counts&, double bytes);
    static std::pair<double, double> lately (const Counts&);
};

/** Writes frames on its own thread, so that a slow peer never blocks the caller. */
class SendQueue : private juce::Thread
{
public:
    /** What goes out is counted there too. Set it before anything is sent. */
    std::shared_ptr<Meter> meter;

    /** With a drop limit, the oldest frames are thrown away once more bytes than that are
        waiting (live voice). Without one, a hopelessly slow peer is disconnected. */
    explicit SendQueue (FrameSocket&, size_t dropLimit = 0);
    ~SendQueue() override;

    void send (const juce::var& message)        { send (toText (message)); }
    /** Waits until everything has been handed to the system, but not for longer than this. */
    void finish (int timeoutMs);
    void send (std::shared_ptr<const std::string>, FrameKind = FrameKind::json);

    static std::shared_ptr<const std::string> toText (const juce::var&);

private:
    FrameSocket& socket;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<std::pair<FrameKind, std::shared_ptr<const std::string>>> queue;
    const size_t dropLimit;
    size_t queuedBytes = 0;
    bool writing = false;

    void run() override;
};

/** For what is only worth something while it is new: pointers, clips being dragged, the scroll position.
    A few are on their way at a time, each answered with "got". What comes meanwhile waits, and a newer one
    under the same key takes the place of the older. So a slow connection shows fewer steps, not late ones. */
class LiveLane
{
public:
    std::function<void (const juce::var&)> send;

    void put (const juce::String& key, const juce::var& message)
    {
        if (onTheWay < atOnce)
        {
            ++onTheWay;
            send (message);
            return;
        }
        for (auto& w : waiting)
            if (w.first == key)
            {
                w.second = message;
                return;
            }
        waiting.push_back ({ key, message });
    }
    void got()
    {
        onTheWay = juce::jmax (0, onTheWay - 1);
        if (waiting.empty())
            return;
        const auto next = std::move (waiting.front().second);
        waiting.pop_front();
        ++onTheWay;
        send (next);
    }
    void reset()            { onTheWay = 0; waiting.clear(); }

private:
    static constexpr int atOnce = 6;
    int onTheWay = 0;
    std::deque<std::pair<juce::String, juce::var>> waiting;
};

juce::var message (const char* type, std::initializer_list<std::pair<const char*, juce::var>> = {});

/** HMAC-SHA256(password, challenge): the password itself never crosses the network. */
juce::String proofOf (const juce::String& password, const juce::String& challenge);
juce::String randomChallenge();
bool equalInConstantTime (const juce::String&, const juce::String&);

double monotonicMs();
} // namespace nd
