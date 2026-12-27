#pragma once
#include "../core/Document.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace nd
{
/** The equaliser that every audio clip has: six bands. In the document it is one line of text, empty while nothing was ever set. */
struct ClipEq
{
    enum Kind { lowCut, lowShelf, bell1, bell2, highShelf, highCut, numBands };
    struct Band
    {
        bool on;
        double freq, gain, q;
        bool operator== (const Band&) const = default;
    };
    static constexpr double lowest = 20, highest = 20000, most = 18;

    bool on = true;
    std::array<Band, numBands> bands = standard();
    bool operator== (const ClipEq&) const = default;

    static std::array<Band, numBands> standard();
    /** Whatever the text is, the numbers are possible ones. */
    static ClipEq read (const String&);
    /** Empty if it does nothing and nothing was moved. */
    String toText() const;

    static bool isCut (int band)            { return band == lowCut || band == highCut; }
    /** Whether the band changes the sound. */
    bool works (int band) const;
    bool doesNothing() const;
    juce::IIRCoefficients filter (int band, double rate) const;
    /** Of all bands together, whether it is on or not. */
    double decibelsAt (double freq, double rate = 48000) const;
};

/** Plays one clip through it. "set" from the message thread, the rest from the audio thread. */
class ClipEqualiser
{
public:
    void prepare (double rate);
    void set (const ClipEq&);
    void process (juce::AudioBuffer<float>&, int start, int count);
    double sampleRate() const       { return rate; }

private:
    ClipEq now;
    double rate = 0;
    std::array<std::array<juce::IIRFilter, ClipEq::numBands>, 2> filters;
    std::array<std::atomic<bool>, ClipEq::numBands> active {};
    void apply();
};
} // namespace nd
