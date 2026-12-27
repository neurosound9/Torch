#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>

/** The last steps of a render: how loud it is, a new level, the format of the file. */
namespace nd::finish
{
using juce::File;
using juce::String;

enum class Format { wav, flac, mp3 };
enum class Level { asIs, peak, loudness };

struct Settings
{
    Format format = Format::wav;
    int bits = 24;                      ///< 16, 24 or 32 (floating point). FLAC has 16 and 24
    int kbps = 320;                     ///< of an MP3
    bool dither = true;                 ///< when it becomes 16 bit
    bool mono = false;
    Level level = Level::asIs;
    double target = -1;                 ///< dB of the true peak, or LUFS
    String extension() const            { return format == Format::wav ? ".wav" : format == Format::flac ? ".flac" : ".mp3"; }
};

/** Loudness never raises the true peak above this. */
constexpr double ceiling = -1.0;
constexpr double silence = -150.0;

struct Measured
{
    double peak = silence;              ///< of the samples, in dB
    double truePeak = silence;          ///< between the samples as well
    double loudness = silence;          ///< integrated, in LUFS (ITU-R BS.1770)
    double seconds = 0;
};
/** "samples": how much of the file counts, or everything. */
Measured measure (juce::AudioFormatReader&, bool mono, juce::int64 samples = -1);

struct Result
{
    String error;
    Measured measured;                  ///< of the finished file
    double gain = 0;                    ///< that was needed for the level
    bool heldBack = false;              ///< it is quieter than asked for, because of the ceiling
    bool clipped = false;
};
/** Reads the raw render (32-bit WAV) and writes the finished file. "goOn" gets the progress; false stops it, and nothing is left behind. */
Result write (const File& raw, const File& target, const Settings&, juce::int64 samples = -1, const std::function<bool (double)>& goOn = {});
} // namespace nd::finish
