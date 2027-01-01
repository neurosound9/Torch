#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <memory>

namespace nd::ai
{
/** Another program that runs without a window and is listened to. juce::ChildProcess can't give it a folder, an environment or something
    to read. Nothing goes through a shell, and the program gets none of the files and connections that are open here. */
class Program
{
public:
    struct Order
    {
        juce::File file;
        juce::StringArray arguments;            ///< without the program itself
        juce::File folder;                      ///< where it works
        juce::StringPairArray environment;      ///< besides what it inherits
        juce::File input;                       ///< what it reads
        juce::File errors;                      ///< where its complaints go
    };
    /** Nothing if it could not be started. */
    static std::unique_ptr<Program> start (const Order&);
    /** Ends it, and everything it has started. */
    virtual ~Program() = default;

    /** What it has written. Waits for more; 0 at the end, or if it was stopped. */
    virtual int read (char* into, int most) = 0;
    /** From any thread. */
    virtual void stop() = 0;

    /** One text from which Windows programs make these arguments again. */
    static juce::String commandLine (const juce::StringArray&);
};
} // namespace nd::ai
