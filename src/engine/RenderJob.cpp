#include "RenderJob.h"
#include "../core/Effects.h"

namespace nd
{
namespace
{
constexpr double shortestTail = 2.0, longestTail = 20.0;        // echoes have gaps
constexpr double renderShare = 0.85;                            // of the time, roughly

/** How much of a raw render is needed: up to the end of the range, or as long as something can be heard. */
juce::int64 soundingLength (const juce::File& raw, juce::int64 least)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> in (wav.createReaderFor (raw.createInputStream().release(), true));
    if (in == nullptr)
        return least;
    juce::AudioBuffer<float> b (2, 4096);
    for (auto end = in->lengthInSamples; end > least;)
    {
        const int count = (int) juce::jmin ((juce::int64) b.getNumSamples(), end - least);
        in->read (&b, 0, count, end - count, true, true);
        if (b.getMagnitude (0, count) > 0.00003f)               // -90 dB
            return end;
        end -= count;
    }
    return least;
}

/** All effects are off, and frozen tracks play from their clips again: the finished sound has the effects in it. */
Document withoutEffects (const Document& d)
{
    const auto plays = [] (const String& effect) { const auto p = PluginRef::parse (effect); return p && p->instrument; };
    Transaction t;
    t.uid = "dry";
    for (auto& [id, e] : d.all())
    {
        if (e.type == "insert" && ! plays (e.str ("effect")))
            t.changes.push_back (Change::set (id, { { "on", false } }));
        if (e.type == "track" && e.flag ("freeze"))
            t.changes.push_back (Change::set (id, { { "freeze", false } }));
    }
    auto dry = d;
    dry.apply (t);
    return dry;
}
}

RenderJob::RenderJob (EngineBridge& e, const Document& d, Order o, std::function<void (const std::vector<Outcome>&)> whenDone)
    : juce::Thread ("Torch render"), engine (e), order (std::move (o)), document (order.plugins ? d : withoutEffects (d)), done (std::move (whenDone)),
      raw (juce::File::createTempFile (".wav"))
{
    if (order.tail)
        engine.endAt (order.to);
    if (order.tail || ! order.plugins)
        engine.sync (document);
    begin();
    startTimer (40);
}

RenderJob::~RenderJob()
{
    stopTimer();
    stopThread (20000);
    rendering.reset();
    raw.deleteFile();
    // the effects come back with the next sync of whoever owns the engine
    if (order.tail)
    {
        engine.endAt (0);
        engine.sync (document);
    }
}

void RenderJob::begin()
{
    EngineBridge::Part p;
    p.from = order.from;
    p.to = order.to + (order.tail ? shortestTail : 0.0);
    p.tail = order.tail ? longestTail : 0.0;
    p.sampleRate = order.sampleRate;
    p.bits = 32;
    p.only = order.items[current].track;
    p.master = p.only.isEmpty();
    finishing = false;
    finished = 0;
    rendering = engine.beginRendering (raw, p);
    if (rendering != nullptr)
        startThread();
}

float RenderJob::getProgress() const
{
    const double here = finishing ? renderShare + (1 - renderShare) * finished : rendering != nullptr ? renderShare * rendering->getProgress() : 0.0;
    return (float) (((double) current + here) / (double) order.items.size());
}

void RenderJob::run()
{
    if (! finishing)
    {
        while (! threadShouldExit() && ! rendering->next()) {}
        return;
    }
    const auto& item = order.items[current];
    const auto least = (juce::int64) std::llround ((order.to - order.from) * order.sampleRate);
    static_cast<finish::Result&> (outcomes.back()) = finish::write (raw, item.file, order.finish, order.tail ? soundingLength (raw, least) : least,
                                                                    [this] (double p) { finished = p; return ! threadShouldExit(); });
}

void RenderJob::timerCallback()
{
    if (isThreadRunning())
        return;
    if (! finishing)
    {
        const bool worked = rendering != nullptr && rendering->finished() && raw.existsAsFile();
        rendering.reset();
        Outcome o;
        o.name = order.items[current].name;
        o.file = order.items[current].file;
        outcomes.push_back (o);
        if (worked)
        {
            finishing = true;
            startThread();
            return;
        }
        outcomes.back().error = "there is nothing to hear in it";
    }
    raw.deleteFile();
    if (++current < order.items.size())
        return begin();

    current = order.items.size() - 1;
    stopTimer();
    const auto tell = done;                 // it may delete this object
    const auto all = outcomes;
    tell (all);
}
} // namespace nd
