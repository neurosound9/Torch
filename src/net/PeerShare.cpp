#include "PeerShare.h"

namespace nd
{
using juce::String;

std::atomic<int> PeerShare::slowness { 0 };
std::atomic<bool> PeerShare::faraway { false };

PeerShare::PeerShare (std::shared_ptr<ProjectFolder> f, String p, std::shared_ptr<Meter> m, bool overInternet, bool here)
    : juce::Thread ("Torch peers"), folder (std::move (f)), password (std::move (p)), meter (std::move (m)), onlyHere (here)
{
    if (! listener.createListener (0, onlyHere ? "127.0.0.1" : ""))
        return;
    if (overInternet && LinkProgram::isHere())
    {
        // a new id every time: the one of this computer belongs to the projects that are hosted here
        key = juce::File::createTempFile (".linkkey");
        internet = std::make_unique<InternetHost> (getPort(), key);
    }
    startThread();
}

PeerShare::~PeerShare()
{
    signalThreadShouldExit();
    listener.close();
    stopThread (5000);
    for (auto& v : visits)
        v->socket->close();
    for (auto& v : visits)
        v->thread.join();
    internet.reset();
    if (key != juce::File())
        key.deleteFile();
}

juce::StringArray PeerShare::getAddresses() const
{
    if (faraway)
        return {};
    return onlyHere ? juce::StringArray ("127.0.0.1") : ownAddresses();
}

void PeerShare::run()
{
    while (! threadShouldExit())
    {
        const auto ready = listener.waitUntilReady (true, 200);
        if (ready < 0)
            return;
        for (auto i = visits.begin(); i != visits.end();)
        {
            if (! (*i)->over)
            {
                ++i;
                continue;
            }
            (*i)->thread.join();
            i = visits.erase (i);
        }
        if (ready == 0)
            continue;
        std::unique_ptr<juce::StreamingSocket> s (listener.waitForNextConnection());
        if (s == nullptr || visits.size() >= 16)
            continue;
        auto v = std::make_unique<Visit>();
        v->socket = std::make_unique<FrameSocket> (std::move (s));
        v->thread = std::thread ([this, raw = v.get()]
        {
            serve (*raw->socket);
            raw->socket->close();
            raw->over = true;
        });
        visits.push_back (std::move (v));
    }
}

void PeerShare::serve (FrameSocket& socket)
{
    const auto challenge = randomChallenge();
    Frame f;
    if (! socket.write (message ("challenge", { { "challenge", challenge }, { "version", protocolVersion } })) || ! socket.read (f, 5000, 4096))
        return;
    const auto hello = f.json();
    if ((int) hello["version"] != protocolVersion || ! equalInConstantTime (hello["proof"].toString(), proofOf (password, challenge)))
    {
        juce::Thread::sleep (300);
        socket.write (message ("refused"));
        return;
    }
    if (! socket.write (message ("ready")))
        return;

    Pace pace;
    while (socket.read (f, 60000, 4096) && f.kind == FrameKind::json)
    {
        const auto m = f.json();
        const auto name = m["name"].toString();
        if (m["t"].toString() == "has" && Document::isValidSharedFile (name))
        {
            if (! socket.write (message ("has", { { "size", folder->isHere (name) ? folder->fileFor (name).getSize() : (juce::int64) 0 } })))
                return;
            continue;
        }
        if (m["t"].toString() != "get" || ! Document::isValidSharedFile (name))
            return;
        // who was sent here may be faster than what is to come here first
        for (int i = 0; i < 100 && ! threadShouldExit() && folder->arriving (name) == nullptr && ! folder->isHere (name); ++i)
            juce::Thread::sleep (30);
        double until = 0;
        if (! giveFile (socket, *folder, name, (juce::int64) m["offset"], [this] { return ! threadShouldExit(); }, [this] { return meter->room (Meter::up, talking, meter->filesFirst); },
                        [&] (int n, juce::int64)
                        {
                            given += n;
                            meter->addFile (Meter::up, (size_t) n);
                            if (const int most = slowness; most > 0)
                            {
                                until = juce::jmax (until, monotonicMs()) + n * 1000.0 / most;
                                while (monotonicMs() < until && ! threadShouldExit())
                                    juce::Thread::sleep (5);
                            }
                        }, (juce::int64) m["until"], &pace))
            return;
    }
}
} // namespace nd
