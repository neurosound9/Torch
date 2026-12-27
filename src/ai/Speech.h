#pragma once
#include "../core/Document.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <functional>

struct whisper_context;

namespace nd::ai
{
/** Notices when somebody has finished speaking. */
class Pause
{
public:
    enum class State { waiting, speaking, finished, nothing };
    /** The loudness (0..1) since the last call, and how long that was in seconds. */
    State add (float level, double seconds);
    State state() const         { return now; }

private:
    State now = State::waiting;
    float loudest = 0, quietest = 1;
    double spoken = 0, silent = 0, total = 0;
};

/** Turns speech into text on this computer, with Whisper. Nothing of it goes over the network.

    The model is large, so it is not part of the program: the person downloads it once.
*/
class Speech : public juce::ChangeBroadcaster, private juce::Timer
{
public:
    static constexpr const char* source = "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin";
    static constexpr const char* fingerprint = "e050f7970618a659205450ad97eb95a18d69c9ee";     ///< SHA-1
    static constexpr int sampleRate = 16000, megabytes = 547;

    explicit Speech (juce::File folder, String source = Speech::source, String sha1 = fingerprint);
    ~Speech() override;

    /** Whether this processor is new enough. */
    static bool isPossible();
    bool isHere() const                     { return model.existsAsFile(); }

    void download();
    void stopDownload();
    bool isDownloading() const              { return downloading; }
    double progress() const                 { return done; }
    String error() const                    { return trouble; }

    /** Mono at 16 kHz. "language" is "ru", "en"... or empty: it is recognised. "hint": words that may occur. */
    void recognise (std::vector<float> samples, const String& language, const String& hint, int threads,
                    std::function<void (String text, String error)>);
    bool isRecognising() const              { return working > 0; }

    /** From 48 kHz, without what 16 kHz can't hold. */
    static std::vector<float> to16k (const std::vector<float>& at48k);
    static String sha1Of (const juce::File&);
    /** Without what Whisper writes for noises: "[Music]", "(coughs)". */
    static String cleaned (const String&);

private:
    const juce::File model;
    const String address, sha1;
    std::atomic<bool> downloading { false }, stop { false };
    std::atomic<double> done { 0 };
    std::atomic<int> working { 0 };
    String trouble;
    whisper_context* context = nullptr;     ///< only the worker touches it
    double lastUse = 0;
    juce::ThreadPool worker { juce::ThreadPoolOptions().withThreadName ("Torch speech").withNumberOfThreads (1).withDesiredThreadPriority (juce::Thread::Priority::low) };
    juce::ThreadPool loader { juce::ThreadPoolOptions().withThreadName ("Torch download").withNumberOfThreads (1) };
    juce::CriticalSection streamLock;
    juce::WebInputStream* stream = nullptr;

    String fetch();
    void timerCallback() override;

    JUCE_DECLARE_WEAK_REFERENCEABLE (Speech)
};
} // namespace nd::ai
