#include "Nearby.h"
#include <juce_cryptography/juce_cryptography.h>
#include <random>

namespace nd
{
using juce::String;
using juce::var;

namespace
{
constexpr int maxPacket = 1200, keyBits = 1024, sealedBytes = 123;      // the last leaves the number below the key
constexpr double askEvery = 1500, forgetAfter = 6000;

String readFrom (juce::DatagramSocket& s, String& from, int& port)
{
    char data[maxPacket];
    const auto n = s.read (data, maxPacket, false, from, port);
    return n > 0 ? String::fromUTF8 (data, n) : String();
}
}

//==============================================================================
NearbyHost::NearbyHost (const String& title, const String& person, int serverPort, int askedAt) : juce::Thread ("Torch nearby")
{
    answer = juce::JSON::toString (message ("torch", { { "id", juce::Uuid().toString() }, { "title", title.substring (0, 80) },
                                                       { "person", person.substring (0, 40) }, { "computer", thisComputer() },
                                                       { "port", serverPort }, { "version", protocolVersion } }), true).toStdString();
    socket.setEnablePortReuse (true);       // two projects open on one computer
    if (socket.bindToPort (askedAt))
        startThread();
}

NearbyHost::~NearbyHost()
{
    signalThreadShouldExit();
    socket.shutdown();
    stopThread (2000);
}

void NearbyHost::run()
{
    while (! threadShouldExit())
    {
        const auto ready = socket.waitUntilReady (true, 300);
        if (ready < 0)
            wait (300);
        if (ready != 1)
            continue;
        String from;
        int port = 0;
        if (juce::JSON::parse (readFrom (socket, from, port))["t"].toString() == "who")
            socket.write (from, port, answer.data(), (int) answer.size());
    }
}

//==============================================================================
NearbyList::NearbyList (int askAt) : juce::Thread ("Torch nearby list"), port (askAt)
{
    if (socket.bindToPort (0))
        startThread();
}

NearbyList::~NearbyList()
{
    signalThreadShouldExit();
    socket.shutdown();
    stopThread (3000);
}

std::vector<NearbyProject> NearbyList::get() const
{
    const std::lock_guard<std::mutex> l (lock);
    return found;
}

void NearbyList::ask()
{
    const auto who = juce::JSON::toString (message ("who"), true).toStdString();
    juce::StringArray to { "127.0.0.1", "255.255.255.255" };
    for (auto& ip : ownAddresses())
    {
        const auto all = juce::IPAddress::getInterfaceBroadcastAddress (juce::IPAddress (ip)).toString();
        to.addIfNotAlreadyThere (all != "0.0.0.0" ? all : ip.upToLastOccurrenceOf (".", true, false) + "255");
    }
    for (auto& t : to)
        socket.write (t, port, who.data(), (int) who.size());
}

void NearbyList::run()
{
    double asked = -askEvery;
    while (! threadShouldExit())
    {
        if (monotonicMs() - asked >= askEvery)
        {
            asked = monotonicMs();
            ask();
        }
        const auto ready = socket.waitUntilReady (true, 200);
        if (ready < 0)
            wait (200);
        if (ready == 1)
        {
            String from;
            int fromPort = 0;
            if (const auto v = juce::JSON::parse (readFrom (socket, from, fromPort)); v["t"].toString() == "torch")
                answered (v, from);
        }
        const std::lock_guard<std::mutex> l (lock);
        const auto now = monotonicMs();
        found.erase (std::remove_if (found.begin(), found.end(), [&] (auto& p) { return now - p.seen > forgetAfter; }), found.end());
    }
}

void NearbyList::answered (const var& v, const String& from)
{
    NearbyProject p { v["id"].toString().substring (0, 40), v["title"].toString().substring (0, 80), v["person"].toString().substring (0, 40),
                      v["computer"].toString().substring (0, 40), from, (int) v["port"], (int) v["version"], monotonicMs() };
    if (p.id.isEmpty() || p.title.isEmpty() || p.port <= 0 || p.port > 65535)
        return;
    const std::lock_guard<std::mutex> l (lock);
    for (auto& f : found)
        if (f.id == p.id)
        {
            // the same project answers over every network the two share: stay with the first
            if (f.host != "127.0.0.1")
                p.host = f.host;
            f = p;
            return;
        }
    if (found.size() >= 50)
        return;
    found.push_back (p);
    std::sort (found.begin(), found.end(), [] (auto& a, auto& b) { return std::pair (a.title, a.id) < std::pair (b.title, b.id); });
}

//==============================================================================
std::pair<String, String> Knock::makeKeys()
{
    std::random_device random;
    int seeds[32];
    for (auto& s : seeds)
        s = (int) random();
    juce::RSAKey open, secret;
    juce::RSAKey::createKeyPair (open, secret, keyBits, seeds, 32);
    return { open.toString(), secret.toString() };
}

String Knock::seal (const String& password, const String& publicKey)
{
    juce::BigInteger modulus;
    modulus.parseString (publicKey.fromFirstOccurrenceOf (",", false, false), 16);
    const auto text = password.toStdString();
    if (publicKey.length() > 2 * keyBits / 4 + 8 || modulus.getHighestBit() < keyBits - 8 || text.empty() || text.size() > 80)
        return {};

    // [length][password][noise][1], so that the same password never looks the same
    std::random_device random;
    juce::uint8 bytes[sealedBytes];
    for (auto& b : bytes)
        b = (juce::uint8) random();
    bytes[0] = (juce::uint8) text.size();
    std::copy (text.begin(), text.end(), bytes + 1);
    bytes[sealedBytes - 1] = 1;
    juce::BigInteger value;
    value.loadFromMemoryBlock ({ bytes, sealedBytes });
    return juce::RSAKey (publicKey).applyToValue (value) ? value.toString (16) : String();
}

String Knock::unseal (const String& sealed, const String& privateKey)
{
    juce::BigInteger value;
    value.parseString (sealed.substring (0, keyBits / 4 + 4), 16);
    if (value.isZero() || ! juce::RSAKey (privateKey).applyToValue (value))
        return {};
    const auto bytes = value.toMemoryBlock();
    if (bytes.getSize() != sealedBytes || bytes[sealedBytes - 1] != 1 || (juce::uint8) bytes[0] > 80)
        return {};
    return String::fromUTF8 (static_cast<const char*> (bytes.getData()) + 1, (juce::uint8) bytes[0]);
}

Knock::Knock (const NearbyProject& p, const String& myName) : juce::Thread ("Torch knock"), project (p), name (myName)
{
    startThread();
}

Knock::~Knock()
{
    signalThreadShouldExit();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (socket != nullptr)
            socket->close();
    }
    stopThread (10000);
}

void Knock::run()       { state = ask(); }

Knock::State Knock::ask()
{
    if (project.version != protocolVersion)
        return State::wrongVersion;
    const auto [open, secret] = makeKeys();

    auto s = FrameSocket::connect (project.host, project.port, 4000, [this] { return threadShouldExit(); });
    if (s == nullptr)
        return State::failed;
    auto* raw = s.get();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (threadShouldExit())
            return State::failed;
        socket = std::move (s);
    }

    Frame f;
    if (! raw->read (f, 5000, 1 << 16)
        || ! raw->write (message ("hello", { { "version", protocolVersion }, { "role", "knock" }, { "name", name },
                                             { "computer", thisComputer() }, { "key", open } })))
        return State::failed;

    while (raw->read (f, 6000, 1 << 16) && f.kind == FrameKind::json)
    {
        const auto m = f.json();
        const auto type = m["t"].toString();
        if (type == "wait")
            continue;
        if (type == "refused")
            return m["reason"].toString() == "version" ? State::wrongVersion : State::declined;
        if (type != "letin")
            break;

        address.host = project.host;
        address.port = project.port;
        address.computer = project.computer;
        address.password = unseal (m["sealed"].toString(), secret);
        if (auto* a = m["addresses"].getArray())
            for (auto& v : *a)
                if (juce::IPAddress (v.toString()).toString() == v.toString() && v.toString() != project.host && address.more.size() < 8)
                    address.more.add (v.toString());
        return address.password.isNotEmpty() ? State::letIn : State::failed;
    }
    return State::failed;
}
} // namespace nd
