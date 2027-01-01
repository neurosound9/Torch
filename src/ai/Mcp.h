#pragma once
#include "Tools.h"
#include <atomic>
#include <memory>

namespace nd::ai
{
/** The other way round: a program outside, such as Claude Code, uses the tools itself. It speaks the "Model Context Protocol" over HTTP.

    Only programs on this computer reach it, and only with the key: whoever has it can do whatever the assistant can. Another computer
    comes in through a tunnel (ssh -L). The tools run on the message thread, one after the other, and each call is one step for undo.
*/
class Mcp : private juce::Thread
{
public:
    static constexpr int usualPort = 8613;

    struct Manner
    {
        bool oneRequest = false;        ///< everything is one step for undo, which began before, and "introduction" stays away
        bool otherProjects = false;     ///< they may be looked into
    };
    /** Begins at once. With port 0 it takes a free one. The desk has to outlive this. "told" gets the answer of each tool that did
        something or could not, on the message thread. */
    Mcp (Desk&, const String& key, int port, std::function<void (const String& answer)> told, Manner);
    Mcp (Desk& d, const String& k, int wanted = usualPort, std::function<void (const String& answer)> t = {}) : Mcp (d, k, wanted, std::move (t), Manner()) {}
    ~Mcp() override;

    /** False if the port belongs to somebody else, such as a second TORCH. */
    bool isRunning() const              { return port > 0; }
    String address() const              { return "http://127.0.0.1:" + String (port) + "/mcp"; }

    static String newKey();

    // ---- the parts that can be looked at without a network
    struct Request
    {
        String method, path, origin, authorisation, body;
        String host;
    };
    struct Reply
    {
        int status = 200;
        String body;                    ///< JSON, or nothing
    };
    /** On any thread but the message thread, which has to be free for the tools. */
    Reply answer (const Request&);

private:
    void run() override;
    void serve (juce::StreamingSocket&);
    /** The result of "tools/call". */
    var call (const String& tool, const var& arguments);
    struct Job;
    /** On the message thread. The next tool only comes when this one has really ended, so that each of them is a step of its own for undo. */
    void end (std::shared_ptr<Job>, const String& answer);

    Desk& desk;
    const String key;
    const std::function<void (const String&)> told;
    const Manner manner;
    juce::StreamingSocket listener;
    int port = 0;
    juce::WeakReference<Mcp> self;      ///< made on the message thread, copied on the other

    JUCE_DECLARE_WEAK_REFERENCEABLE (Mcp)
};
} // namespace nd::ai
