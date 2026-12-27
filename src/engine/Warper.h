#pragma once
#include "../core/Draw.h"
#include "../core/Warp.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <atomic>
#include <functional>
#include <memory>

/** Makes the stretched sound of warped clips, in the background and ahead of time. The engine, the AAF export and
    everything else then play an ordinary WAV file. */
namespace nd::warp
{
using juce::File;

/** Blocks. Stops early, and returns false, when "stop" becomes true. */
bool make (const Recipe&, const File& source, const File& target, const std::atomic<bool>* stop = nullptr);

/** A copy of a file with what was drawn in it. Every other sample stays exactly as it is. */
bool makeDrawn (const std::vector<draw::Stroke>&, const File& source, const File& target);

/** Where the hits of a sound begin, in seconds. */
std::vector<double> findHits (const File&);
/** The tempo of a sound, or 0 if there is no beat in this part of it. */
double findTempo (const File&, double fromSeconds, double toSeconds);

class Warper : private juce::Timer, private juce::AsyncUpdater
{
public:
    /** fileFor gives the playable file for a shared name; it may not exist yet. "ready" is called on the message
        thread when a sound has been made. */
    Warper (File folder, std::function<File (const String&)> fileFor, std::function<void()> ready);
    ~Warper() override;
    /** Another project: what was being made is dropped. */
    void setFolder (const File&);
    /** Before the owner goes away. */
    void stop();

    /** Call after every change of the project. Makes what is missing as soon as nothing has changed for a moment. */
    void follow (const Document&);

    /** Where a made sound is. It may not exist yet. */
    File get (const String& name) const         { return folder.getChildFile (name); }
    /** Sounds that are still to be made. */
    int waiting() const                         { return (int) jobs.size() + (isTimerRunning() ? missing : 0); }

private:
    struct Job { std::atomic<bool> stop { false }, done { false }; };

    File folder;
    const std::function<File (const String&)> fileFor;
    const std::function<void()> ready;
    std::map<String, Recipe> wanted;
    struct Drawing { String file; std::vector<draw::Stroke> strokes; };
    std::map<String, Drawing> drawings;
    bool isWanted (const String& name) const    { return wanted.count (name) != 0 || drawings.count (name) != 0; }
    void start (const String& name, const String& sourceName, std::function<void (const File& source, const File& target, const std::atomic<bool>& stop)>);
    int missing = 0;
    std::map<String, std::shared_ptr<Job>> jobs;
    juce::ThreadPool pool { juce::ThreadPoolOptions().withThreadName ("Torch warp").withNumberOfThreads (juce::jlimit (1, 4, juce::SystemStats::getNumCpus() / 2)) };
    void timerCallback() override;
    void handleAsyncUpdate() override;
};
} // namespace nd::warp
