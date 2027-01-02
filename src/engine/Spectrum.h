#pragma once
#include <juce_audio_formats/juce_audio_formats.h>

/** Where the energy of a sound lies. Nothing of this runs while the song plays: it is asked for, and then a finished file is read. */
namespace nd
{
struct Spectrum
{
    struct Band { double from = 0, to = 0, level = -150; };
    std::vector<Band> bands;            ///< about an octave each, in dB: a sine at full level has 0
    std::vector<std::pair<double, double>> peaks;       ///< the strongest places, Hz and dB, the loudest first
    double together = 1;                ///< of left and right: 1 the same, 0 nothing in common, -1 turned over
    /** In words for the assistant. */
    juce::String text() const;
};
Spectrum spectrumOf (juce::AudioFormatReader&);
} // namespace nd
