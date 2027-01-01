#pragma once
#include "Program.h"
#include <functional>
#include <thread>

namespace nd::ai
{
using juce::String;
using juce::var;

/** Claude Code as the person has installed it, unchanged and signed in by themselves: TORCH neither sees nor keeps that account.
    One request is one run without a window, and the conversation goes on from the one before.

    It gets the tools of TORCH and nothing else: no files, no commands, nothing from the web, and none of the person's settings,
    notes and extensions. Should it come with anything more, the run is ended before the model has been asked.
*/
class ClaudeCode
{
public:
    /** The program, or nothing. Only the usual places and PATH. */
    static juce::File find();
    /** Opens its own window, where the person signs in with their browser. TORCH only starts it and hears nothing from there. */
    static bool openToSignIn (const juce::File& program, const juce::File& folder);
    /** Asks the program whether somebody is signed in. Takes a moment. */
    static bool isSignedIn (const juce::File& program);

    struct Order
    {
        juce::File program, folder;             ///< the folder is empty and only for this
        String request, instructions;
        String address, key;                    ///< where the tools are
        String model;                           ///< or the usual one
        String conversation;                    ///< the one that goes on, or a new one
    };
    static juce::StringArray arguments (const Order&, const juce::File& instructions);

    struct Event
    {
        enum class Kind { begun, newText, text, tool, toolAnswer, done, failed };
        Kind kind = Kind::begun;
        String text;                            ///< begun: the conversation. tool: its name. failed: why
        String model;                           ///< begun
        bool paidByUse = false;                 ///< begun: with a key for the API and not with a subscription
    };
    /** One line of what it writes. */
    static std::vector<Event> read (const String& line);

    /** "told" comes on the message thread, and exactly one "done" or "failed" is the last, unless this is deleted before. */
    ClaudeCode (const Order&, std::function<void (const Event&)> told);
    ~ClaudeCode();

private:
    void run (const Order&);
    void tell (const Event&);

    std::function<void (const Event&)> told;
    std::unique_ptr<Program> program;
    juce::CriticalSection lock;
    std::atomic<bool> leaving { false };
    juce::WeakReference<ClaudeCode> self;       ///< made on the message thread, copied on the other
    std::thread thread;

    JUCE_DECLARE_WEAK_REFERENCEABLE (ClaudeCode)
    JUCE_DECLARE_NON_COPYABLE (ClaudeCode)
};
} // namespace nd::ai
