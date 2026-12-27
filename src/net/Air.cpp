#include "Air.h"
#include <random>

namespace nd
{
namespace
{
constexpr size_t biggest = 1500, ticketSize = 8, questionSize = ticketSize + 1 + 8;
constexpr double forgetAfter = 3000;

juce::uint64 numberOf (const juce::String& ticket)     { return (juce::uint64) ticket.getHexValue64(); }
}

std::atomic<bool> AirClient::blocked { false };

AirClient::AirClient (const juce::String& h, int p, const juce::String& t, std::function<void (juce::uint32, const unsigned char*, size_t)> f)
    : juce::Thread ("Torch air"), host (h), port (p), onSound (std::move (f))
{
    const auto n = juce::ByteOrder::swapIfBigEndian (numberOf (t));
    std::memcpy (ticket, &n, sizeof (ticket));
    if (socket.bindToPort (0))
        startThread (juce::Thread::Priority::high);
}

AirClient::~AirClient()
{
    signalThreadShouldExit();
    socket.shutdown();
    stopThread (4000);
}

bool AirClient::isOpen() const      { return monotonicMs() - answered < forgetAfter; }

void AirClient::keepOpen()
{
    const auto now = monotonicMs();
    if (blocked || ! isThreadRunning() || now - asked < (isOpen() ? 500 : 200))
        return;
    asked = now;
    juce::uint8 q[questionSize];
    std::memcpy (q, ticket, ticketSize);
    q[ticketSize] = '?';
    std::memcpy (q + ticketSize + 1, &now, 8);
    const std::lock_guard<std::mutex> l (sending);
    socket.write (host, port, q, (int) sizeof (q));
}

void AirClient::send (const void* data, size_t size)
{
    juce::uint8 all[biggest];
    if (blocked || size + ticketSize > biggest)
        return;
    std::memcpy (all, ticket, ticketSize);
    std::memcpy (all + ticketSize, data, size);
    const std::lock_guard<std::mutex> l (sending);
    socket.write (host, port, all, (int) (size + ticketSize));
}

void AirClient::run()
{
    juce::uint8 in[biggest];
    while (! threadShouldExit())
    {
        const auto ready = socket.waitUntilReady (true, 100);
        if (ready < 0)
            wait (5);
        if (ready <= 0)
            continue;
        const auto n = socket.read (in, (int) sizeof (in), false);
        if (n <= 0)
        {
            wait (1);           // Windows tells here that nobody listens at the other end
            continue;
        }
        if (blocked || (size_t) n < ticketSize + 4 || std::memcmp (in, ticket, ticketSize) != 0)
            continue;
        if ((size_t) n == questionSize && in[ticketSize] == '?')
        {
            double then;
            std::memcpy (&then, in + ticketSize + 1, 8);
            const auto took = monotonicMs() - then;
            if (took >= 0 && took < 10000)
                roundTrip = roundTrip > 0 ? roundTrip * 0.8 + took * 0.2 : took;
            answered = monotonicMs();
            continue;
        }
        onSound ((juce::uint32) juce::ByteOrder::littleEndianInt (in + ticketSize), in + ticketSize + 4, (size_t) n - ticketSize - 4);
    }
}

//==============================================================================
AirServer::AirServer() : juce::Thread ("Torch air server") {}
AirServer::~AirServer()     { stop(); }

bool AirServer::start (int port, const juce::String& localAddress)
{
    stop();
    auto s = std::make_unique<juce::DatagramSocket> (false);
    if (! (localAddress.isNotEmpty() ? s->bindToPort (port, localAddress) : s->bindToPort (port)))
        return false;
    socket = std::move (s);
    return startThread (juce::Thread::Priority::high);
}

void AirServer::stop()
{
    signalThreadShouldExit();
    if (socket != nullptr)
        socket->shutdown();
    stopThread (4000);
    const std::lock_guard<std::recursive_mutex> l (lock);
    socket.reset();
}

juce::String AirServer::open (std::function<void (const unsigned char*, size_t)> f)
{
    const std::lock_guard<std::recursive_mutex> l (lock);
    if (socket == nullptr)
        return {};
    std::random_device random;
    const auto n = ((juce::uint64) random() << 32) | random() | 1;
    guests[n].onSound = std::move (f);
    return juce::String::toHexString ((juce::int64) n);
}

void AirServer::close (const juce::String& ticket)
{
    const std::lock_guard<std::recursive_mutex> l (lock);
    guests.erase (numberOf (ticket));
}

bool AirServer::send (const juce::String& ticket, const void* data, size_t size)
{
    const std::lock_guard<std::recursive_mutex> l (lock);
    const auto g = guests.find (numberOf (ticket));
    if (socket == nullptr || g == guests.end() || size + ticketSize > biggest || monotonicMs() - g->second.seen > forgetAfter)
        return false;
    juce::uint8 all[biggest];
    const auto n = juce::ByteOrder::swapIfBigEndian (g->first);
    std::memcpy (all, &n, ticketSize);
    std::memcpy (all + ticketSize, data, size);
    return socket->write (g->second.address, g->second.port, all, (int) (size + ticketSize)) > 0;
}

void AirServer::run()
{
    juce::uint8 in[biggest];
    while (! threadShouldExit())
    {
        const auto ready = socket->waitUntilReady (true, 100);
        if (ready < 0)
            wait (5);
        if (ready <= 0)
            continue;
        juce::String from;
        int port = 0;
        const auto n = socket->read (in, (int) sizeof (in), false, from, port);
        if (n < (int) ticketSize)
        {
            if (n <= 0)
                wait (1);
            continue;
        }
        juce::uint64 number;
        std::memcpy (&number, in, ticketSize);
        const std::lock_guard<std::recursive_mutex> l (lock);
        const auto g = guests.find (juce::ByteOrder::swapIfBigEndian (number));
        if (g == guests.end())
            continue;
        g->second.address = from;       // a router may give it another one at any time
        g->second.port = port;
        g->second.seen = monotonicMs();
        if ((size_t) n == questionSize && in[ticketSize] == '?')
            socket->write (from, port, in, n);
        else if ((size_t) n > ticketSize)
            g->second.onSound (in + ticketSize, (size_t) n - ticketSize);
    }
}
} // namespace nd
