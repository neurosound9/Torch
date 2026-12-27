#include "Wire.h"
#if defined (_WIN32)
 #define NOMINMAX
 #include <winsock2.h>
#else
 #include <cerrno>
 #include <poll.h>
 #include <csignal>
#endif
#include <juce_cryptography/juce_cryptography.h>
#include <random>
#include <thread>

namespace nd
{
using juce::String;
using juce::var;

static bool wouldBlock()
{
   #if defined (_WIN32)
    return WSAGetLastError() == WSAEWOULDBLOCK;
   #else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
   #endif
}

/** Until there is room for more, or a moment has passed. On Windows a short sleep takes 16 ms, and with a buffer of 64 KB
    that alone would make 4 MB/s out of the fastest line. */
static void waitForRoom (int handle)
{
    constexpr int moment = 50;
    if (handle < 0)
        return;
   #if defined (_WIN32)
    fd_set one;
    FD_ZERO (&one);
    FD_SET ((SOCKET) handle, &one);
    const timeval most { 0, moment * 1000 };
    if (select (0, nullptr, &one, nullptr, &most) >= 0)
        return;
   #else
    pollfd one { handle, POLLOUT, 0 };
    if (poll (&one, 1, moment) >= 0)
        return;
   #endif
    juce::Thread::sleep (2);
}

FrameSocket::FrameSocket (std::unique_ptr<juce::StreamingSocket> s) : socket (std::move (s))
{
   #if ! defined (_WIN32)
    // a peer that vanishes must be a failed write, not a signal that ends the program
    static const auto once = std::signal (SIGPIPE, SIG_IGN);
    juce::ignoreUnused (once);
   #endif
}

std::unique_ptr<FrameSocket> FrameSocket::connect (const String& host, int port, int timeoutMs)
{
    auto s = std::make_unique<juce::StreamingSocket>();
    if (! s->connect (host, port, timeoutMs))
        return {};
    return std::make_unique<FrameSocket> (std::move (s));
}

std::unique_ptr<FrameSocket> FrameSocket::connect (const String& host, int port, int timeoutMs, const std::function<bool()>& cancelled)
{
    struct Attempt
    {
        std::mutex lock;
        std::condition_variable changed;
        std::unique_ptr<FrameSocket> socket;
        bool over = false;
    };
    const auto a = std::make_shared<Attempt>();
    std::thread ([a, host, port, timeoutMs]
    {
        auto s = connect (host, port, timeoutMs);
        const std::lock_guard<std::mutex> l (a->lock);
        a->socket = std::move (s);
        a->over = true;
        a->changed.notify_all();
    }).detach();

    std::unique_lock<std::mutex> l (a->lock);
    while (! a->over && ! cancelled())
        a->changed.wait_for (l, std::chrono::milliseconds (50));
    if (! a->over || a->socket == nullptr)
        return {};
    a->socket->giveUp = cancelled;
    return std::move (a->socket);
}

void FrameSocket::close()
{
    if (open.exchange (false))
        socket->close();
}

bool FrameSocket::isWaiting (int timeoutMs)
{
    return open && socket->waitUntilReady (true, timeoutMs) != 0;       // also when it is broken: reading tells
}

bool FrameSocket::readBytes (void* dest, size_t size, int timeoutMs)
{
    auto* p = static_cast<char*> (dest);
    const auto deadlineFrom = [&] { return monotonicMs() + timeoutMs; };
    auto deadline = deadlineFrom();

    while (size > 0)
    {
        if (! open || monotonicMs() > deadline || (giveUp != nullptr && giveUp()))
            return false;

        // short waits, so that close() from another thread is noticed quickly
        const auto ready = socket->waitUntilReady (true, 100);
        if (ready < 0)      return false;
        if (ready == 0)     continue;

        const auto n = socket->read (p, (int) juce::jmin (size, (size_t) 1 << 20), false);
        if (n <= 0)         return false;

        p += n;
        size -= (size_t) n;
        deadline = deadlineFrom();
    }
    return true;
}

bool FrameSocket::writeBytes (const void* src, size_t size)
{
    constexpr double giveUpAfterMs = 30000;
    auto* p = static_cast<const char*> (src);
    auto deadline = monotonicMs() + giveUpAfterMs;

    while (size > 0)
    {
        if (! open)
            return false;
        const auto n = socket->write (p, (int) juce::jmin (size, (size_t) 1 << 18));
        if (n <= 0)
        {
            // JUCE's non-blocking reads leave the socket non-blocking for writes as well, and
            // its waitUntilReady() must not run on two threads at once: so wait without it.
            if (n == 0 || ! wouldBlock() || monotonicMs() > deadline)
                return false;
            waitForRoom (socket->getRawSocketHandle());
            continue;
        }
        deadline = monotonicMs() + giveUpAfterMs;
        p += n;
        size -= (size_t) n;
    }
    return true;
}

bool FrameSocket::read (Frame& f, int timeoutMs, size_t maxBytes)
{
    juce::uint8 header[5];
    if (! readBytes (header, sizeof (header), timeoutMs))
        return false;

    const auto size = (size_t) juce::ByteOrder::littleEndianInt (header);
    if (size > maxBytes || (header[4] != 1 && header[4] != 2))
        return false;

    f.kind = (FrameKind) header[4];
    f.payload.setSize (size);
    return size == 0 || readBytes (f.payload.getData(), size, timeoutMs);
}

bool FrameSocket::write (FrameKind kind, const void* data, size_t size)
{
    // header and payload in one buffer: small messages leave in one packet
    juce::MemoryBlock buffer (size + 5);
    auto* p = static_cast<char*> (buffer.getData());
    const auto n = juce::ByteOrder::swapIfBigEndian ((juce::uint32) size);
    memcpy (p, &n, 4);
    p[4] = (char) kind;
    if (size > 0)
        memcpy (p + 5, data, size);

    if (writeBytes (p, buffer.getSize()))
        return true;

    open = false;
    return false;
}

bool FrameSocket::write (const var& m)
{
    const auto text = SendQueue::toText (m);
    return write (FrameKind::json, text->data(), text->size());
}

//==============================================================================
void Meter::count (Counts& counts, double bytes)
{
    const auto now = (juce::int64) (monotonicMs() / step);
    auto& c = counts[(size_t) now % steps];
    if (c.at != now)
        c = { now, 0 };
    c.bytes += bytes;
}

void Meter::add (Way w, size_t bytes)
{
    constexpr double around = 70;           // what every packet has around it, in a tunnel as well
    const std::lock_guard<std::mutex> l (lock);
    count (others[w], (double) bytes + around);
}

void Meter::addFile (Way w, size_t bytes)
{
    const std::lock_guard<std::mutex> l (lock);
    count (files[w], (double) bytes);
}

/** Bytes in a second: in the last one, and over all that is known. */
std::pair<double, double> Meter::lately (const Counts& counts)
{
    const auto now = (juce::int64) (monotonicMs() / step);
    double last = 0, all = 0;
    for (auto& c : counts)
        if (const auto age = now - c.at; age > 0 && age < (juce::int64) steps)
        {
            all += c.bytes;
            if (age <= 4)
                last += c.bytes;
        }
    return { last, all * 1000 / (step * (steps - 1)) };
}

Room Meter::room (Way w, bool talk, bool hurry) const
{
    const std::lock_guard<std::mutex> l (lock);
    const auto [last, longer] = lately (others[w]);
    const auto used = juce::jmax (last, longer), total = longer + lately (files[w]).second;
    most[w] = juce::jmax (most[w], total);
    if (total + juce::jmax (used, 50.0e3) < most[w] * 0.4)
        talk = false;
    return { talk && ! hurry, hurry, used };
}

//==============================================================================
SendQueue::SendQueue (FrameSocket& s, size_t limit)
    : juce::Thread ("Torch send"), socket (s), dropLimit (limit)
{
    startThread();
}

SendQueue::~SendQueue()
{
    signalThreadShouldExit();
    socket.close();
    wake.notify_all();
    stopThread (5000);
}

std::shared_ptr<const std::string> SendQueue::toText (const var& m)
{
    return std::make_shared<const std::string> (juce::JSON::toString (m, true).toStdString());
}

void SendQueue::send (std::shared_ptr<const std::string> text, FrameKind kind)
{
    constexpr size_t tooFarBehind = 128u << 20;
    {
        const std::lock_guard<std::mutex> l (lock);
        queuedBytes += text->size();

        if (queuedBytes > tooFarBehind)
        {
            socket.close();     // it will reconnect and get a fresh snapshot
            return;
        }
        queue.push_back ({ kind, std::move (text) });

        while (dropLimit > 0 && queuedBytes > dropLimit && queue.size() > 1)
        {
            queuedBytes -= queue.front().second->size();
            queue.pop_front();
        }
    }
    wake.notify_one();
}

void SendQueue::finish (int timeoutMs)
{
    const auto end = monotonicMs() + timeoutMs;
    while (monotonicMs() < end && socket.isOpen())
    {
        {
            const std::lock_guard<std::mutex> l (lock);
            if (queue.empty() && ! writing)
                return;
        }
        juce::Thread::sleep (2);
    }
}

void SendQueue::run()
{
    while (! threadShouldExit())
    {
        std::pair<FrameKind, std::shared_ptr<const std::string>> next;
        {
            std::unique_lock<std::mutex> l (lock);
            wake.wait_for (l, std::chrono::milliseconds (200), [this] { return ! queue.empty() || threadShouldExit(); });
            if (queue.empty())
                continue;
            next = std::move (queue.front());
            queue.pop_front();
            queuedBytes -= next.second->size();
            writing = true;
        }
        if (meter != nullptr)
            meter->add (Meter::up, next.second->size());
        if (! socket.write (next.first, next.second->data(), next.second->size()))
            return;
        const std::lock_guard<std::mutex> l (lock);
        writing = false;
    }
}

//==============================================================================
var message (const char* type, std::initializer_list<std::pair<const char*, var>> fields)
{
    auto* o = new juce::DynamicObject();
    var result (o);
    o->setProperty ("t", type);
    for (auto& [k, v] : fields)
        o->setProperty (k, v);
    return result;
}

String proofOf (const String& password, const String& challenge)
{
    constexpr size_t blockSize = 64;
    juce::MemoryBlock key (password.toRawUTF8(), password.getNumBytesAsUTF8());

    if (key.getSize() > blockSize)
        key = juce::SHA256 (key).getRawData();
    key.ensureSize (blockSize, true);

    juce::MemoryBlock inner, outer;
    for (size_t i = 0; i < blockSize; ++i)
    {
        const char a = (char) (key[i] ^ 0x36), b = (char) (key[i] ^ 0x5c);
        inner.append (&a, 1);
        outer.append (&b, 1);
    }
    inner.append (challenge.toRawUTF8(), challenge.getNumBytesAsUTF8());
    const auto innerHash = juce::SHA256 (inner).getRawData();
    outer.append (innerHash.getData(), innerHash.getSize());
    return juce::SHA256 (outer).toHexString();
}

String randomChallenge()
{
    std::random_device rd;
    String s;
    for (int i = 0; i < 8; ++i)
        s << String::toHexString ((int) rd()).paddedLeft ('0', 8);
    return s;
}

bool equalInConstantTime (const String& a, const String& b)
{
    const auto x = a.toStdString(), y = b.toStdString();
    if (x.size() != y.size())
        return false;
    int diff = 0;
    for (size_t i = 0; i < x.size(); ++i)
        diff |= x[i] ^ y[i];
    return diff == 0;
}

double monotonicMs()        { return juce::Time::getMillisecondCounterHiRes(); }
} // namespace nd
