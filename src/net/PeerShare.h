#pragma once
#include "Invite.h"
#include "Transfer.h"
#include <thread>

namespace nd
{
/** Where a guest gives files on to other guests, see Server::serveFiles. It only gives files, and only to those who know the
    password of the project. */
class PeerShare : private juce::Thread
{
public:
    /** With "internet" it can also be reached from elsewhere. */
    PeerShare (std::shared_ptr<ProjectFolder>, juce::String password, std::shared_ptr<Meter>, bool internet, bool onlyThisComputer);
    ~PeerShare() override;

    int getPort() const                     { return listener.getBoundPort(); }
    juce::StringArray getAddresses() const;
    /** Empty until it is known. */
    juce::String getInternetId() const      { return internet != nullptr ? internet->getId() : juce::String(); }
    void setTalking (bool b)                { talking = b; }
    /** Bytes that were given on, for tests. */
    juce::int64 getGiven() const            { return given; }
    /** For tests: so many bytes in a second at most. 0: no limit. */
    static std::atomic<int> slowness;
    /** For tests: as if this computer were in another network, and where its tunnel begins. */
    static std::atomic<bool> faraway;
    juce::String getInternetSocket() const  { return internet != nullptr ? internet->getSocket() : juce::String(); }

private:
    struct Visit
    {
        std::unique_ptr<FrameSocket> socket;
        std::thread thread;
        std::atomic<bool> over { false };
    };
    const std::shared_ptr<ProjectFolder> folder;
    const juce::String password;
    const std::shared_ptr<Meter> meter;
    const bool onlyHere;
    juce::StreamingSocket listener;
    juce::File key;
    std::unique_ptr<InternetHost> internet;
    std::vector<std::unique_ptr<Visit>> visits;         // only used by this thread, and at the end
    std::atomic<bool> talking { false };
    std::atomic<juce::int64> given { 0 };

    void run() override;
    void serve (FrameSocket&);
};
} // namespace nd
