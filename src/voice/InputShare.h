#pragma once
#include "../core/Loudness.h"
#include "../engine/EngineBridge.h"
#include "Rate.h"
#include "VoiceLink.h"

namespace nd
{
/** Lets somebody hear at once what a colleague plays into a track that is ready to record, and the other way round.
    Remote tracks travel the same way: there the engine mixes what is sent.

    Only what is asked for travels: a track is sent while somebody listens to it. It comes out in that track, before
    its plugins and fader. What is recorded has nothing to do with it and lies where it was played.
*/
class InputShare : public TrackFiller, public StreamSink
{
public:
    struct Source
    {
        std::vector<int> channels;          ///< of the sound card: one or two. None: it comes through stream()
        bool best = false;                  ///< without any loss, but later
        bool operator== (const Source&) const = default;
    };
    struct Whose
    {
        int person = 0;
        bool best = false;
        bool operator== (const Whose&) const = default;
    };

    InputShare (ServerAddress a, juce::String userName) : address (std::move (a)), name (std::move (userName)) {}

    /** All tracks of mine that somebody listens to now. */
    void send (int me, const std::map<juce::String, Source>&);
    /** All tracks where I want to hear somebody else, and who that is. */
    void hear (int me, const std::map<juce::String, Whose>&);
    void stop()                             { send (0, {}); hear (0, {}); }

    bool isSending (const juce::String& track) const;
    /** Whether the sound of this track could come in, or be sent. */
    bool isConnected (const juce::String& track) const;
    /** 0 to 1, the loudest since the last call: what comes in there, or goes out. */
    float takeLevel (const juce::String& track);
    /** RMS of what goes out, in dB. */
    float getRms (const juce::String& track) const;
    /** How old the sound is that is heard there, in ms, without the sound card here. 0: nothing comes. */
    double getDelay (const juce::String& track) const;
    /** Whether it goes in datagrams. */
    bool isDirect (const juce::String& track) const;

    /** On the audio thread: what the sound card records. */
    void take (const float* const* in, int numIn, int numSamples, double rate);
    void fill (const juce::String& track, juce::AudioBuffer<float>&, int start, int numSamples, double rate) override;
    void stream (const juce::String& track, const juce::AudioBuffer<float>&, int numSamples, double rate, double age) override;

private:
    static constexpr int piece = 512;
    struct Lane
    {
        juce::String track;
        int me = 0;
        Whose whose;
        Source source;
        std::unique_ptr<VoiceLink> link;
        double rate = 0;
        RateChanger changers[2];
        std::vector<float> one, interleaved;
        std::atomic<float> level { 0.0f };
        nd::Loudness loudness;
        void prepare (double from, double to, double newRate);
        void write (const float* left, const float* right, int numSamples, double rate);
    };
    using Lanes = std::vector<std::unique_ptr<Lane>>;

    const ServerAddress address;
    const juce::String name;
    // changed on the message thread under the lock; the audio thread only ever tries to take it
    juce::SpinLock lock;
    Lanes sending, hearing;

    void replace (Lanes&, Lanes fresh, const std::function<bool (const Lane&)>& stays);
    static const Lane* find (const Lanes&, const juce::String& track);
};
} // namespace nd
