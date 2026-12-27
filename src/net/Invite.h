#pragma once
#include "Internet.h"

namespace nd
{
/** Where a project is hosted. One of the addresses may be an id for the way over the internet. A computer often has several addresses (cable, WLAN, Tailscale, virtual
    adapters), and only trying shows which of them leads there. */
struct ServerAddress
{
    juce::String host, password;
    int port = defaultPort;
    juce::StringArray more;             ///< other addresses of the same computer
    juce::String computer;              ///< its name, if known
    /** Which of hosts() worked last. All copies share it, so that files and voice go the way the session found. */
    std::shared_ptr<std::atomic<int>> good = std::make_shared<std::atomic<int>> (0);

    juce::StringArray hosts() const     { juce::StringArray a (host); a.addArray (more); return a; }
    /** The tunnel to the id, once it was needed. Shared like "good", and it closes with the last copy. */
    struct Tunnel
    {
        std::mutex lock;
        std::shared_ptr<InternetGuest> guest;
    };
    std::shared_ptr<Tunnel> tunnel = std::make_shared<Tunnel>();

    /** What goes over these connections and must not be late. */
    std::shared_ptr<Meter> meter = std::make_shared<Meter>();

    bool usesInternet() const;
    /** Starts looking for the host over the internet, if it has an id. Otherwise nullptr. */
    std::shared_ptr<InternetGuest> openTunnel() const;
    /** The one that is there already, or nullptr. */
    std::shared_ptr<InternetGuest> getTunnel() const;
    /** Over the internet it may take a while until the two have found each other. */
    std::unique_ptr<FrameSocket> connect (int index, int timeoutMs, const std::function<bool()>& cancelled) const;
    /** The way that worked last. */
    std::unique_ptr<FrameSocket> connect (int timeoutMs, const std::function<bool()>& cancelled) const     { return connect (*good, timeoutMs, cancelled); }
    static constexpr int longestSearch = 25000;
};

juce::String thisComputer();
/** The addresses others may reach this computer at, the likeliest first. */
juce::StringArray ownAddresses();

/** torch://COMPUTER@address,address:port/password#check */
juce::String inviteFor (const ServerAddress&);

enum class InviteProblem { none, notAnInvite, cutOff };
/** Finds the invite in what somebody pasted. Also takes address:port/password, as TorchServer and older versions have it. */
InviteProblem readInvite (const juce::String& pasted, ServerAddress&);
} // namespace nd
