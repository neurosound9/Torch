#include "InputShare.h"

namespace nd
{
void InputShare::Lane::prepare (double from, double to, double newRate)
{
    rate = newRate;
    const auto space = (int) (piece * 2 * juce::jmax (1.0, from / to, to / from)) + 64;
    for (auto& c : changers)
        c.prepare (from, to, space);
    one.assign ((size_t) space, 0.0f);
    interleaved.assign ((size_t) space * 2, 0.0f);
}

const InputShare::Lane* InputShare::find (const Lanes& all, const juce::String& track)
{
    for (auto& l : all)
        if (l->track == track)
            return l.get();
    return nullptr;
}

/** What stays goes on without a gap; closing the others takes a moment, so that happens outside the lock. */
void InputShare::replace (Lanes& lanes, Lanes fresh, const std::function<bool (const Lane&)>& stays)
{
    Lanes gone;
    {
        const juce::SpinLock::ScopedLockType l (lock);
        for (auto& old : lanes)
            (stays (*old) ? fresh : gone).push_back (std::move (old));
        lanes.swap (fresh);
    }
}

void InputShare::send (int me, const std::map<juce::String, Source>& wanted)
{
    const auto stays = [&] (const Lane& l) { const auto w = wanted.find (l.track); return w != wanted.end() && w->second == l.source && l.me == me; };
    Lanes fresh;
    bool same = wanted.size() == sending.size();
    for (auto& [track, source] : wanted)
    {
        if (auto* have = find (sending, track); have != nullptr && stays (*have))
            continue;
        same = false;
        auto& l = fresh.emplace_back (std::make_unique<Lane>());
        l->track = track;
        l->me = me;
        l->source = source;
        l->link = VoiceLink::sendInput (address, name, me, track, source.best);
    }
    if (! same)
        replace (sending, std::move (fresh), stays);
}

void InputShare::hear (int me, const std::map<juce::String, Whose>& wanted)
{
    const auto stays = [&] (const Lane& l) { const auto w = wanted.find (l.track); return w != wanted.end() && w->second == l.whose && l.me == me; };
    Lanes fresh;
    bool same = wanted.size() == hearing.size();
    for (auto& [track, whose] : wanted)
    {
        if (auto* have = find (hearing, track); have != nullptr && stays (*have))
            continue;
        same = false;
        auto& l = fresh.emplace_back (std::make_unique<Lane>());
        l->track = track;
        l->me = me;
        l->whose = whose;
        l->link = VoiceLink::hearInput (address, name, whose.person, track, me, whose.best);
    }
    if (! same)
        replace (hearing, std::move (fresh), stays);
}

bool InputShare::isSending (const juce::String& track) const        { return find (sending, track) != nullptr; }

bool InputShare::isConnected (const juce::String& track) const
{
    for (auto* all : { &sending, &hearing })
        if (auto* l = find (*all, track); l != nullptr && l->link->isConnected())
            return true;
    return false;
}

float InputShare::takeLevel (const juce::String& track)
{
    for (auto* all : { &hearing, &sending })
        for (auto& l : *all)
            if (l->track == track)
                return l->level.exchange (0.0f);
    return 0;
}

float InputShare::getRms (const juce::String& track) const
{
    auto* l = find (sending, track);
    return l != nullptr ? l->loudness.dB() : -100.0f;
}

double InputShare::getDelay (const juce::String& track) const
{
    auto* l = find (hearing, track);
    return l != nullptr ? l->link->getDelay() : 0;
}

bool InputShare::isDirect (const juce::String& track) const
{
    for (auto* all : { &sending, &hearing })
        if (auto* l = find (*all, track))
            return l->link->isDirect();
    return false;
}

void InputShare::Lane::write (const float* left, const float* right, int numSamples, double at)
{
    if (std::abs (rate - at) > 0.5)
        prepare (at, VoiceLink::sampleRate, at);
    const float* both[] { left, right };
    loudness.add (both, 2, 0, numSamples, at);
    for (int start = 0; start < numSamples; start += piece)
    {
        const auto n = juce::jmin (piece, numSamples - start);
        int made = 0;
        for (int c = 0; c < 2; ++c)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (both[c] + start, n);
            if (const auto loud = juce::jmax (-range.getStart(), range.getEnd()); loud > level)
                level = loud;
            changers[c].push (both[c] + start, n);
            made = juce::jmin (changers[c].ready(), (int) one.size());
            changers[c].pull (one.data(), made);
            for (int i = 0; i < made; ++i)
                interleaved[(size_t) (i * 2 + c)] = one[(size_t) i];
        }
        link->write (interleaved.data(), made);
    }
}

void InputShare::take (const float* const* in, int numIn, int numSamples, double rate)
{
    const juce::SpinLock::ScopedTryLockType guard (lock);
    if (! guard.isLocked() || rate <= 0)
        return;
    for (auto& l : sending)
    {
        if (l->source.channels.empty())
            continue;
        const auto channel = [&] (size_t i) { const auto n = l->source.channels[juce::jmin (i, l->source.channels.size() - 1)];
                                              return juce::isPositiveAndBelow (n, numIn) ? in[n] : nullptr; };
        if (auto* left = channel (0), *right = channel (1); left != nullptr && right != nullptr)
            l->write (left, right, numSamples, rate);
    }
}

void InputShare::stream (const juce::String& track, const juce::AudioBuffer<float>& b, int numSamples, double rate, double age)
{
    const juce::SpinLock::ScopedTryLockType guard (lock);
    if (! guard.isLocked() || rate <= 0)
        return;
    for (auto& l : sending)
        if (l->source.channels.empty() && l->track == track)
        {
            l->link->setAge (age);
            l->write (b.getReadPointer (0), b.getReadPointer (1), numSamples, rate);
        }
}

void InputShare::fill (const juce::String& track, juce::AudioBuffer<float>& b, int start, int numSamples, double rate)
{
    const juce::SpinLock::ScopedTryLockType guard (lock);
    if (! guard.isLocked() || rate <= 0)
        return;
    for (auto& l : hearing)
    {
        if (l->track != track)
            continue;
        if (std::abs (l->rate - rate) > 0.5)
            l->prepare (VoiceLink::sampleRate, rate, rate);
        for (int at = 0; at < numSamples; at += piece)
        {
            const auto n = juce::jmin (piece, numSamples - at);
            const auto missing = juce::jmin (l->changers[0].missingFor (n), (int) l->one.size());
            juce::FloatVectorOperations::clear (l->interleaved.data(), missing * 2);
            l->link->mix (l->interleaved.data(), missing, (int) (numSamples * VoiceLink::sampleRate / rate));
            for (int c = 0; c < 2; ++c)
                l->changers[c].push (l->interleaved.data() + c, missing, 2);
            for (int c = 0; c < 2; ++c)
            {
                l->changers[c].pull (l->one.data(), n);
                const auto range = juce::FloatVectorOperations::findMinAndMax (l->one.data(), n);
                if (const auto loud = juce::jmax (-range.getStart(), range.getEnd()); loud > l->level)
                    l->level = loud;
                if (c < b.getNumChannels())
                    juce::FloatVectorOperations::add (b.getWritePointer (c, start + at), l->one.data(), n);
            }
        }
    }
}
} // namespace nd
