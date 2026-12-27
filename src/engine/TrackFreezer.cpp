#include "TrackFreezer.h"

namespace nd
{
namespace
{
constexpr int settleTime = 1500;                    // some plugins load a model or samples after they were set up
constexpr double minimumTail = 1.0, longestTail = 20.0;

double lengthOf (const Document& d)
{
    double end = 0;
    for (auto& [id, e] : d.all())
        if (e.type == "audio" || e.type == "midi")
            end = juce::jmax (end, edits::spanOf (d, e).end);
    return end;
}
}

TrackFreezer::TrackFreezer (const Document& d, double sampleRate, const PluginLibrary* library,
                            std::function<juce::File (const String&)> fileFor, std::function<void (juce::File)> whenDone)
    : juce::Thread ("Torch freeze"), engine (std::move (fileFor), false, library),
      target (juce::File::createTempFile (".wav")), seconds (lengthOf (d)), rate (sampleRate), done (std::move (whenDone))
{
    engine.sync (d);
    startTimer (settleTime);
}

TrackFreezer::~TrackFreezer()
{
    stopTimer();
    stopThread (20000);
    rendering.reset();
}

float TrackFreezer::getProgress() const     { return rendering != nullptr ? rendering->getProgress() : 0.0f; }

void TrackFreezer::timerCallback()
{
    if (rendering == nullptr)
    {
        rendering = engine.beginRendering (target, seconds + minimumTail, longestTail, rate);
        startThread (juce::Thread::Priority::low);
        startTimer (50);
        return;
    }
    if (isThreadRunning())
        return;

    stopTimer();
    const bool worked = seconds > 0 && rendering->finished() && target.existsAsFile();
    if (! worked)
        target.deleteFile();
    const auto tell = done;             // it may delete this object
    tell (worked ? target : juce::File());
}

void TrackFreezer::run()
{
    while (! threadShouldExit() && ! rendering->next()) {}
}
} // namespace nd
