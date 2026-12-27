#pragma once
#include "Wire.h"
#include <juce_events/juce_events.h>
#include <map>

/** Live sound in datagrams, beside the TCP connection that says who is who. Over TCP one lost packet holds up everything
    behind it until it has been sent again; here it is simply missing, and the next one is on time.

    To the host:  [8 bytes ticket][sound]. Without sound it asks whether the way is open: [ticket]["?"][8 bytes time].
    To the guest: [8 bytes ticket][u32 voice][sound], or the question back, unchanged.
    The ticket is given out over the TCP connection. */
namespace nd
{
class AirClient : private juce::Thread
{
public:
    /** "onSound" is called on a thread of its own. */
    AirClient (const juce::String& host, int port, const juce::String& ticket, std::function<void (juce::uint32 voice, const unsigned char*, size_t)> onSound);
    ~AirClient() override;

    /** Call this often: asks now and then. */
    void keepOpen();
    /** The host has answered lately. */
    bool isOpen() const;
    double getRoundTrip() const                 { return roundTrip; }
    void send (const void*, size_t);
    /** For tests: as if a router let nothing through. */
    static std::atomic<bool> blocked;

private:
    const juce::String host;
    const int port;
    juce::uint8 ticket[8] {};
    std::function<void (juce::uint32, const unsigned char*, size_t)> onSound;
    juce::DatagramSocket socket { false };
    std::atomic<double> answered { -1.0e9 }, roundTrip { 0 };
    double asked = -1.0e9;
    std::mutex sending;
    void run() override;
};

class AirServer : private juce::Thread
{
public:
    AirServer();
    ~AirServer() override;

    /** False if the port is taken. Then everything goes over TCP. */
    bool start (int port, const juce::String& localAddress);
    void stop();

    /** What comes with this ticket is given to "onSound", on the thread of this object. */
    juce::String open (std::function<void (const unsigned char*, size_t)> onSound);
    /** Afterwards onSound is not called any more. */
    void close (const juce::String& ticket);
    /** False if nothing has been heard from there lately: then it has to go over TCP. */
    bool send (const juce::String& ticket, const void*, size_t);
    /** Held while onSound is called. Take it first where another lock is taken around send(). */
    std::recursive_mutex& mutex()               { return lock; }

private:
    struct Guest
    {
        std::function<void (const unsigned char*, size_t)> onSound;
        juce::String address;
        int port = 0;
        double seen = -1.0e9;
    };
    std::unique_ptr<juce::DatagramSocket> socket;
    std::recursive_mutex lock;
    std::map<juce::uint64, Guest> guests;
    void run() override;
};
} // namespace nd
