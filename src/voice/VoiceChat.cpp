#include "VoiceChat.h"

namespace nd
{
VoiceChat::VoiceChat (ServerAddress a, juce::String n) : address (std::move (a)), name (std::move (n))
{
    deviceManager.addChangeListener (this);
}

VoiceChat::~VoiceChat()
{
    stop();
    deviceManager.removeChangeListener (this);
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();
}

juce::String VoiceChat::start (const juce::XmlElement* saved, int me)
{
    if (isRunning())
        return {};

    const auto error = open (saved);
    number = me;
    setLink (std::make_unique<VoiceLink> (address, name, me));
    return error;
}

void VoiceChat::renumber (int me)
{
    if (! isRunning() || me == number)
        return;
    number = me;
    const bool muted = link->isMuted();
    auto fresh = std::make_unique<VoiceLink> (address, name, me);
    fresh->setMuted (muted);
    setLink (std::move (fresh));
}

void VoiceChat::stop()
{
    if (! isRunning())
        return;
    setLink (nullptr);
    close();
}

void VoiceChat::setLink (std::unique_ptr<VoiceLink> l)
{
    deviceManager.removeAudioCallback (this);
    std::swap (link, l);
    deviceManager.addAudioCallback (this);
    steady.check (false);
}

juce::String VoiceChat::open (const juce::XmlElement* saved)
{
    if (users++ > 0)
        return {};
    const auto error = steady.open (saved);
    deviceManager.addAudioCallback (this);
    steady.check (false);
    return error;
}

void VoiceChat::close()
{
    if (users == 0 || --users > 0)
        return;
    listening = false;
    deviceManager.removeAudioCallback (this);
    steady.close();
}

void VoiceChat::beginListening()
{
    listening = false;
    heard.resize ((size_t) (VoiceLink::sampleRate * longest));
    numHeard = 0;
    loudness = 0;
    listening = true;
}

std::vector<float> VoiceChat::endListening()
{
    listening = false;
    // the audio thread may be in the middle of a block
    const juce::ScopedLock l (deviceManager.getAudioCallbackLock());
    std::vector<float> out (heard.begin(), heard.begin() + numHeard);
    heard = {};
    return out;
}

void VoiceChat::take (float* samples, int n)
{
    if (listening)
    {
        const auto at = numHeard.load();
        const auto count = juce::jmin (n, (int) heard.size() - at);
        if (count > 0)
        {
            std::copy (samples, samples + count, heard.begin() + at);
            numHeard = at + count;
        }
        double sum = 0;
        for (int i = 0; i < n; ++i)
            sum += samples[i] * samples[i];
        if (const auto rms = n > 0 ? (float) std::sqrt (sum / n) : 0.0f; rms > loudness)
            loudness = rms;
        juce::FloatVectorOperations::clear (samples, n);        // meant for the computer, not for the others
    }
    if (link != nullptr)
    {
        cleaner.process (samples, n);
        link->write (samples, n);
    }
}

void VoiceChat::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    steady.doubt();             // until it is clear that this is the chosen one
    deviceRate = juce::jmax (8000.0, device->getCurrentSampleRate());
    const auto block = (size_t) juce::jmax (8192, device->getCurrentBufferSizeSamples() * 2);
    const auto scaled = (size_t) (block * juce::jmax (1.0, VoiceLink::sampleRate / deviceRate)) + 64;
    const auto space = (int) juce::jmax (block, scaled) * 2;

    mono.assign (block, 0.0f);
    converted.assign (scaled, 0.0f);
    toNetwork.prepare (deviceRate, VoiceLink::sampleRate, space);
    fromNetwork.prepare (VoiceLink::sampleRate, deviceRate, space);
}

void VoiceChat::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int numSamples,
                                                  const juce::AudioIODeviceCallbackContext&)
{
    for (int c = 0; c < numOut; ++c)
        if (out[c] != nullptr)
            juce::FloatVectorOperations::clear (out[c], numSamples);

    if (! steady.isRight() || numSamples > (int) mono.size() || (link == nullptr && ! listening))
        return;

    // microphone: every open input, mixed to mono
    int used = 0;
    juce::FloatVectorOperations::clear (mono.data(), numSamples);
    for (int c = 0; c < numIn; ++c)
        if (in[c] != nullptr)
        {
            juce::FloatVectorOperations::add (mono.data(), in[c], numSamples);
            ++used;
        }

    const bool sameRate = std::abs (deviceRate - VoiceLink::sampleRate) < 0.5;

    if (used > 0)
    {
        if (sameRate)
        {
            take (mono.data(), numSamples);
        }
        else
        {
            toNetwork.push (mono.data(), numSamples);
            const auto made = juce::jmin (toNetwork.ready(), (int) converted.size());
            toNetwork.pull (converted.data(), made);
            take (converted.data(), made);
        }
    }

    if (link == nullptr)
        return;

    // everybody else
    juce::FloatVectorOperations::clear (mono.data(), numSamples);
    if (sameRate)
    {
        link->mix (mono.data(), numSamples);
    }
    else
    {
        const auto missing = juce::jmin (fromNetwork.missingFor (numSamples), (int) converted.size());
        juce::FloatVectorOperations::clear (converted.data(), missing);
        link->mix (converted.data(), missing);
        fromNetwork.push (converted.data(), missing);
        fromNetwork.pull (mono.data(), numSamples);
    }

    for (int c = 0; c < numOut; ++c)
        if (out[c] != nullptr)
            juce::FloatVectorOperations::copy (out[c], mono.data(), numSamples);
}
} // namespace nd
