#pragma once
#include <juce_audio_formats/juce_audio_formats.h>

namespace nd
{
/** Plays one sound from notes: the instrument of a pad. Without anything of the engine, so that it can be tested by itself. */
class Sampler
{
public:
    struct Sound
    {
        juce::AudioBuffer<float> audio;
        double rate = 44100;
        juce::int64 first = 0, length = 0;      ///< the sample of the file with which "audio" begins, and how many the file has
        /** nullptr if it cannot be read. Of a very long file only what lies around the part from "start" to "end", 0 to 1, and no more than some minutes. */
        static std::shared_ptr<const Sound> read (const juce::File&, double start = 0, double end = 1);
        /** Whether everything between these two is in memory, or as much of it as there can be. */
        bool holds (double start, double end) const;
    };
    struct Settings
    {
        double gain = 1;                        ///< factor
        double semitones = 0;                   ///< at note 60 the sound is as it was recorded, plus this
        double start = 0, end = 1;              ///< of the whole sound
        double attack = 0, decay = 0.6, sustain = 1, release = 0.05;    ///< seconds, and the level
        double velocity = 0.5;                  ///< how much softer notes are quieter: 0 not at all, 1 down to nothing
        bool gate = false;                      ///< it lasts as long as the note. Otherwise to its end, however short the note
        /** From the knobs of the effect "sampler", each 0 to 1. */
        static Settings fromKnobs (const std::function<double (int)>& knob);
        bool operator== (const Settings&) const = default;
    };

    /** From the message thread. */
    void setSound (std::shared_ptr<const Sound>);
    void set (const Settings&);
    std::shared_ptr<const Sound> getSound() const           { return sound; }

    void prepare (double sampleRate);
    /** On the audio thread. */
    void handle (const juce::MidiMessage&);
    void render (juce::AudioBuffer<float>&, int start, int numSamples);
    /** Everything fades out within a few milliseconds. */
    void cut();
    int getNumVoices() const;

private:
    enum class Stage { off, attack, decay, release, cut };
    struct Voice
    {
        Stage stage = Stage::off;
        int note = 0;
        double at = 0, step = 1, level = 0, gain = 1;
        juce::uint32 age = 0;
    };
    std::array<Voice, 16> voices;
    double rate = 44100;
    juce::uint32 count = 0;

    std::shared_ptr<const Sound> sound;                     ///< the message thread's
    mutable juce::SpinLock lock;
    const Sound* playing = nullptr;                         ///< under the lock
    Settings settings, wanted;                              ///< the second under the lock
};
} // namespace nd
