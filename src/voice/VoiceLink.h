#pragma once
#include "../net/FileSync.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

struct OpusEncoder;
struct OpusDecoder;

namespace nd
{
/** Live sound over the network, without knowing about sound cards: the voice chat, what somebody plays into a track,
    or a remote track.

    48 kHz, Opus. The server passes it on. A TCP connection says who is who; the sound itself goes in datagrams to the same
    port where they get through, because one lost packet must not hold up those behind it. Where they do not, it takes
    the TCP connection.

    What arrives waits in a buffer that is as short as the network allows: it grows when it ran dry, and shrinks again
    slowly. It is led there by playing a little faster or slower, less than anybody can hear.

    write() and mix() are safe to call from real-time audio callbacks.
*/
class VoiceLink
{
public:
    static constexpr int sampleRate = 48000;

    struct Format
    {
        const char* role;       ///< what the server calls it
        int channels, bitrate;
        int packet;             ///< samples
        int margin;             ///< what is left in the buffer at the worst moment, in samples, when all goes well
        int tooMuch;            ///< with more than this above the margin, it skips ahead
        double bend;            ///< how much faster or slower it may play
        bool isMusic, urgent;   ///< urgent: in datagrams
    };
    static constexpr Format voice   { "voice", 1, 40000,  480, 480,   9600,  0.0050, false, true };
    /** What somebody plays into a track: as soon as possible. */
    static constexpr Format live    { "input", 2, 160000, 240, 120,   4800,  0.0025, true, true };
    /** Nothing may ever be missing, and it may take its time. */
    static constexpr Format quality { "input", 2, 256000, 960, 12000, 48000, 0.0005, true, false };

    /** The voice chat. "me" is my number in the session. */
    VoiceLink (ServerAddress, juce::String userName, int me = 0);
    /** What a person puts into a track, and who hears it there. Both ends have to choose the same quality. */
    static std::unique_ptr<VoiceLink> sendInput (ServerAddress, juce::String userName, int me, const juce::String& track, bool best = false);
    static std::unique_ptr<VoiceLink> hearInput (ServerAddress, juce::String userName, int from, const juce::String& track, int me, bool best = false);
    ~VoiceLink();

    void write (const float* samples, int numSamples);      ///< 48 kHz, channels interleaved
    /** Adds what arrives, 48 kHz, channels interleaved. "block": how much the sound card asks for at once, if this is a part of it. */
    void mix (float* samples, int numSamples, int block = 0);

    void setMuted (bool m)              { muted = m; }
    bool isMuted() const                { return muted; }
    bool isConnected() const            { return online; }
    /** The datagrams get through. */
    bool isDirect() const               { return online && air; }
    /** Loudness of what is written, 0..1. */
    float getInputLevel() const         { return inputLevel; }
    /** How loud somebody in the voice chat is here, by the number that the server gave their voice. */
    void setGain (juce::uint32 voice, float);
    /** 0 to 1: the loudest moment of a voice since the last call. */
    float takeLevel (juce::uint32 voice);

    /** For whoever sends: milliseconds that the sound is old when it is written. */
    void setAge (double ms)             { ownAge = ms; }
    /** From the microphone or instrument there until it leaves the buffer here, in ms. 0: nothing plays. */
    double getDelay() const             { return delay; }
    /** Packets that never came, or too late, and how often there was nothing to play. */
    int getLost() const                 { return lost; }
    int getGaps() const                 { return gaps; }
    /** All that came. */
    int getArrived() const              { return arrived; }

    /** For tests: this many of 100 packets get lost. */
    static std::atomic<int> losePercent;

private:
    /** One remote speaker. */
    struct Speaker
    {
        // network threads, under "receiving"
        juce::uint32 id = 0, last = 0;
        double lastPacket = 0;
        OpusDecoder* decoder = nullptr;

        juce::AbstractFifo fifo { sampleRate * 2 };
        std::vector<float> samples;
        std::atomic<juce::uint32> shownId { 0 };
        std::atomic<float> gain { 1.0f }, level { 0.0f }, age { 0.0f };

        // audio thread
        bool playing = false, startsSoftly = false;
        double place = 0, speed = 1;        // between two samples
        int margin = 0, low = 0, lowBefore = 0, counted = 0, calm = 0;
        static constexpr int taps = 16;
        float history[taps * 2] {};
    };

    VoiceLink (ServerAddress, juce::String userName, const Format&, int person, bool sends, juce::String track = {}, int listener = 0);

    const ServerAddress address;
    const juce::String name;
    const Format format;
    const int person;           // whose sound it is
    const bool sends;
    const juce::String track;
    const int listener;
    std::atomic<bool> muted { false }, online { false }, air { false };
    std::atomic<float> inputLevel { 0.0f };
    std::atomic<double> ownAge { 0 }, delay { 0 }, halfWay { 0 };
    std::atomic<int> lost { 0 }, gaps { 0 }, arrived { 0 };

    juce::AbstractFifo micFifo { sampleRate };
    std::vector<float> micSamples;
    juce::WaitableEvent written;
    std::array<Speaker, 16> speakers;
    std::vector<float> work;
    std::map<juce::uint32, float> gains;    // under "receiving"

    std::unique_ptr<juce::Thread> network;
    std::mutex lock, receiving;
    std::unique_ptr<FrameSocket> socket;

    class Network;
    void received (juce::uint32 voice, const unsigned char*, size_t);
    void play (Speaker&, float* out, int n, int block);
};
} // namespace nd
