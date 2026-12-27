#pragma once
#include "Wire.h"
#include <functional>

namespace nd
{
/** The way over the internet without a server, a VPN or an open port in the router.

    A small program, TorchLink (tools/link), finds the other computer by its id and carries connections to it,
    encrypted from end to end. Torch only ever speaks to 127.0.0.1. TorchLink lies beside Torch. If it got lost
    there, the copy that Torch carries inside is put into the folder of the settings and started from there.
*/
class LinkProgram : private juce::Thread
{
public:
    ~LinkProgram() override;

    /** Whether there is a TorchLink to start, beside this program or from inside it. */
    static bool isHere();
    /** The copy inside this program: a zip with one file, and where it may be put. Before anything else here is used. */
    static void carry (const void* zip, size_t size, const juce::File& folder);
    /** That copy, ready to be started. Nothing if there is none. */
    static juce::File fromInside();
    /** Of a computer: 64 hexadecimal digits. */
    static bool isId (const juce::String&);
    /** Given to every one of them, for tests. TORCH_LINK_HOST and TORCH_LINK_JOIN do the same from outside. */
    static juce::StringArray hostOptions, joinOptions;

    /** False: this computer does not reach the meeting point, so it has no internet, or something blocks it. */
    bool isNetUp() const                { return net != 0; }
    /** Why it does not run, or empty. */
    juce::String getError() const;

protected:
    LinkProgram() : juce::Thread ("Torch link") {}
    void begin (juce::StringArray arguments);
    void finish();
    virtual void line (const juce::StringArray& words) = 0;
    /** It has ended by itself and is started again. */
    virtual void ended() {}

    mutable std::mutex lock;

private:
    juce::StringArray arguments;
    juce::ChildProcess process;
    std::atomic<int> net { -1 };        ///< -1: not known yet
    juce::String error;
    void run() override;
};

/** Makes the project that runs on "port" reachable under an id that stays the same for this computer. */
class InternetHost : public LinkProgram
{
public:
    InternetHost (int port, const juce::File& key);
    ~InternetHost() override            { finish(); }

    /** Empty until it is known, a moment after the start. */
    juce::String getId() const;
    int getDirect() const               { return direct; }
    int getRelayed() const              { return relayed; }
    /** Where it listens itself, for tests. */
    juce::String getSocket() const;

private:
    juce::String id, socket;
    std::atomic<int> direct { 0 }, relayed { 0 };
    void line (const juce::StringArray&) override;
    void ended() override               { direct = relayed = 0; }
};

/** Leads to a host with this id. */
class InternetGuest : public LinkProgram
{
public:
    explicit InternetGuest (const juce::String& id);
    ~InternetGuest() override           { finish(); }

    enum class Way { looking, failed, relay, direct };
    Way getWay() const                  { return way; }
    bool isThrough() const              { return way == Way::relay || way == Way::direct; }
    /** Of 127.0.0.1. 0 until it runs. */
    int getPort() const                 { return port; }
    int getMs() const                   { return ms; }
    /** False if it did not get through within this time, or cannot. */
    bool waitUntilThrough (int timeoutMs, const std::function<bool()>& cancelled) const;

private:
    std::atomic<Way> way { Way::looking };
    std::atomic<int> port { 0 }, ms { 0 }, failures { 0 };
    void line (const juce::StringArray&) override;
    void ended() override               { way = Way::looking; port = 0; }
};
} // namespace nd
