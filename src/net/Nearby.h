#pragma once
#include "Invite.h"

/** Finding projects in the same network by name, and asking their host to be let in. */
namespace nd
{
constexpr int nearbyPort = 47801;

/** While a project is open, answers those who ask who is there. It never speaks up by itself. */
class NearbyHost : private juce::Thread
{
public:
    NearbyHost (const juce::String& title, const juce::String& person, int serverPort, int askedAt = nearbyPort);
    ~NearbyHost() override;

private:
    juce::DatagramSocket socket { true };
    std::string answer;
    void run() override;
};

struct NearbyProject
{
    juce::String id, title, person, computer, host;
    int port = 0, version = 0;
    double seen = 0;
};

/** Asks around for as long as it lives. The answers come to a port that this program asked from,
    so the firewall of a guest has nothing to ask. */
class NearbyList : private juce::Thread
{
public:
    explicit NearbyList (int askAt = nearbyPort);
    ~NearbyList() override;
    std::vector<NearbyProject> get() const;     ///< by title

private:
    const int port;
    juce::DatagramSocket socket { true };
    mutable std::mutex lock;
    std::vector<NearbyProject> found;
    void run() override;
    void ask();
    void answered (const juce::var&, const juce::String& from);
};

/** Asks a host to be let in, and waits for their answer. */
class Knock : private juce::Thread
{
public:
    enum class State { asking, letIn, declined, wrongVersion, failed };

    Knock (const NearbyProject&, const juce::String& myName);
    ~Knock() override;
    State getState() const                      { return state; }
    ServerAddress getAddress() const            { return address; }     ///< once let in
    const NearbyProject project;

    /** The password for whoever holds the private half of this key. Empty if the key is not one of ours. */
    static juce::String seal (const juce::String& password, const juce::String& publicKey);
    static juce::String unseal (const juce::String& sealed, const juce::String& privateKey);
    static std::pair<juce::String, juce::String> makeKeys();            ///< public, private

private:
    const juce::String name;
    std::atomic<State> state { State::asking };
    ServerAddress address;
    std::mutex lock;
    std::unique_ptr<FrameSocket> socket;
    void run() override;
    State ask();
};
} // namespace nd
