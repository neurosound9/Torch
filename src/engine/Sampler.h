#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>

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
    /** What each of the sounds of a pad has for itself. */
    struct Layer
    {
        double gain = 1;                        ///< factor
        double semitones = 0;                   ///< at note 60 the sound is as it was recorded, plus this
        double start = 0, end = 1;              ///< of the whole sound
        double pan = 0;                         ///< -1 to 1
        bool reverse = false;
        bool warp = false;                      ///< it follows the tempo of the song and keeps its pitch
        double tempo = 0;                       ///< that of the sound, 0: not known, and then it does not follow
        struct Mark
        {
            double at = 0, tempo = 0;
            bool operator== (const Mark&) const = default;
        };
        static constexpr int mostMarks = 32;
        std::array<Mark, mostMarks> marks {};   ///< in order: from there on, 0 to 1 of the whole sound, it has this tempo
        int numMarks = 0;
        bool on = true;
        static Layer fromKnobs (const std::function<double (int)>& knob);
        bool operator== (const Layer&) const = default;
    };
    enum Play { together, byStrength, inTurn };
    static constexpr int mostLayers = 8;
    struct Settings : Layer                     ///< the first layer, and what counts for all of them
    {
        double attack = 0, decay = 0.6, sustain = 1, release = 0.05;    ///< seconds, and the level
        double fadeOut = 0;                     ///< seconds before the end of the sound
        double velocity = 0.5;                  ///< how much softer notes are quieter: 0 not at all, 1 down to nothing
        bool gate = false;                      ///< it lasts as long as the note. Otherwise to its end, however short the note
        bool mono = false;                      ///< a hit ends the one before
        double filter = 0;                      ///< -1 to 0 takes away from above, 0 to 1 from below
        int play = together;
        int layers = 1;
        std::array<Layer, mostLayers - 1> more; ///< the others
        const Layer& layer (int i) const        { return i == 0 ? *this : more[(size_t) i - 1]; }
        /** From the knobs of the effect "sampler", each 0 to 1. */
        static Settings fromKnobs (const std::function<double (int)>& knob);
        bool operator== (const Settings&) const = default;
    };

    Sampler();
    ~Sampler();
    /** From the message thread. */
    void setSound (std::shared_ptr<const Sound>, int layer = 0);
    void set (const Settings&);
    std::shared_ptr<const Sound> getSound (int layer = 0) const     { return sounds[(size_t) layer]; }
    /** Where the newest hit of a layer is, 0 to 1 of the whole sound. Below 0: it is silent. */
    double whereIs (int layer) const                                { return places[(size_t) layer]; }

    void prepare (double sampleRate);
    /** On the audio thread, before the block: the tempo of the song here. "constant": it is the same everywhere. */
    void setTempo (double bpm, bool constant);
    /** On the audio thread: the same as set(), for knobs that move by themselves. */
    void setHere (const Settings&);
    void handle (const juce::MidiMessage&);
    void render (juce::AudioBuffer<float>&, int start, int numSamples);
    /** Everything fades out within a few milliseconds. */
    void cut();
    int getNumVoices() const;

private:
    enum class Stage { off, attack, decay, release, cut };
    struct Stretcher;
    struct Pace;
    struct Voice
    {
        Stage stage = Stage::off;
        int note = 0, layer = 0;
        double at = 0, step = 1, level = 0, gain = 1;
        double left = 0, right = 0;             ///< how loud it was last
        juce::uint32 age = 0;
        Stretcher* stretcher = nullptr;
    };
    static constexpr int mostHits = 16;         ///< of one pad at once
    std::array<Voice, 160> voices;
    double rate = 44100, tempo = 120;
    bool constantTempo = true;
    juce::uint32 count = 0;
    int turn = 0;

    std::array<std::shared_ptr<const Sound>, mostLayers> sounds;            ///< the message thread's
    std::array<std::array<std::unique_ptr<Stretcher>, 2>, mostLayers> stretchers;   ///< made by the message thread, used under the lock
    std::array<std::atomic<float>, mostLayers> places;
    mutable juce::SpinLock lock;
    std::array<const Sound*, mostLayers> playing {};        ///< under the lock
    Settings settings, wanted;                              ///< the second under the lock

    juce::AudioBuffer<float> scratch;
    double filtered = 0;                                    ///< where the filter is on its way to
    struct { double a = 0, b = 0; } filterState[2];

    void makeStretchers();
    void start (int layer, int note, double gain);
    void begin (Voice&, const Sound&, double first, double last);
    void renderVoice (Voice&, juce::AudioBuffer<float>&, int start, int numSamples);
    void filter (juce::AudioBuffer<float>&, int numSamples);
};
} // namespace nd
