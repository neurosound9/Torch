#pragma once
#include "Session.h"

/** Plays one file, or a part of it, where the master plays. */
class Listen : public juce::AudioIODeviceCallback
{
public:
    explicit Listen (Session& s) : session (s)          { reading.startThread(); }
    ~Listen() override                                  { stop(); }

    void play (const juce::String& id, const juce::File& file, double from, double seconds)
    {
        stop();
        auto r = nd::aiff::open (file);
        if (r == nullptr)
            return;
        const auto rate = r->sampleRate;
        mono = r->numChannels == 1;
        const auto first = (juce::int64) (from * rate), many = juce::jmin (r->lengthInSamples - first, (juce::int64) (seconds * rate));
        if (many <= 0)
            return;
        source = std::make_unique<juce::AudioFormatReaderSource> (new juce::AudioSubsectionReader (r.release(), first, many, true), true);
        transport.setSource (source.get(), 65536, &reading, rate, 2);

        pair = 0;
        const auto outputs = session.engine().getOutputs();
        for (size_t i = 0; i < outputs.size(); ++i)
            if (outputs[i].id == session.engine().getMasterOutput().id)
                pair = (int) i;
        playing = id;
        transport.start();
        session.engine().devices().addAudioCallback (this);
    }

    void stop()
    {
        session.engine().devices().removeAudioCallback (this);
        transport.setSource (nullptr);      // not stop(): without the callback it would wait a second for the end
        source.reset();
        playing = {};
    }

    bool isOver() const         { return playing.isNotEmpty() && ! transport.isPlaying(); }
    juce::String playing;

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int channels, int samples, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < channels; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], samples);
        if (channels == 0 || samples > stereo.getNumSamples())
            return;
        juce::AudioSourceChannelInfo info (&stereo, 0, samples);
        transport.getNextAudioBlock (info);
        const int first = pair * 2 < channels ? pair * 2 : 0;
        for (int c = 0; c < juce::jmin (2, channels - first); ++c)
            if (out[first + c] != nullptr)
                juce::FloatVectorOperations::copy (out[first + c], stereo.getReadPointer (mono ? 0 : c), samples);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        stereo.setSize (2, juce::jmax (8192, d->getCurrentBufferSizeSamples()));
        transport.prepareToPlay (d->getCurrentBufferSizeSamples(), d->getCurrentSampleRate());
    }
    void audioDeviceStopped() override                  { transport.releaseResources(); }

private:
    Session& session;
    juce::TimeSliceThread reading { "TORCH listen" };
    std::unique_ptr<juce::AudioFormatReaderSource> source;
    juce::AudioTransportSource transport;
    juce::AudioBuffer<float> stereo { 2, 8192 };
    int pair = 0;
    bool mono = false;
};
