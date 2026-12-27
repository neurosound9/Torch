#pragma once
#include "../core/Document.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>

namespace nd
{
/** How the click sounds and what it counts. Personal: everybody hears their own. */
struct ClickSettings
{
    String sound = "Classic";               ///< one of ClickSounds::names(), or the path of an own file
    String accentSound;                     ///< for the first beat; empty: the same sound, higher
    double volume = 0;                      ///< dB, all of it
    int beats = 0;                          ///< in a bar; 0: as in the project
    int unit = 4;                           ///< with an own number of beats: what one of them is, 8 for 7/8
    int division = 1;                       ///< clicks in a beat: 1, 2, 3, 4 or 6
    double accent = 0, beat = -5, between = -14;    ///< dB of the first beat, the others and what lies between; -60: silent
    String pattern;                         ///< for each beat of a bar: '2' accent, '1' beat, '0' silent. Empty or shorter: as usual

    /** 2, 1 or 0. */
    int kindOf (int beatInBar) const;
    juce::var toVar() const;
    static ClickSettings fromVar (const juce::var&);
    bool operator== (const ClickSettings&) const = default;
};

struct ClickSounds
{
    static juce::StringArray names();
    /** Mono, at this rate. "high" is the variant for the accent. Built in or read from a file; empty if it can't be read. */
    static juce::AudioBuffer<float> make (const String& sound, bool high, double sampleRate);
};

/** The beats before a recording: from here to there it clicks even if it is off, and before that never. */
struct CountIn { double from = -1.0e9, to = -1.0e9; };

/** Adds the click to a piece of sound. The place in the song is given with every piece, so it can never drift. */
class Metronome
{
public:
    /** Not on the audio thread. */
    /** Beats and unit are the project's: 7 and 8 for 7/8. */
    void set (const ClickSettings&, double beats, double unit, bool on);
    void prepare (double sampleRate);
    /** On the audio thread. */
    void process (juce::AudioBuffer<float>&, int start, int count, double beatAtStart, double beatsPerSample, bool playing, CountIn = {});

private:
    struct Setup
    {
        ClickSettings settings;
        double beatsInBar = 4, unit = 4;
        bool on = false;
        std::array<juce::AudioBuffer<float>, 2> sounds;      ///< beat, accent
    };
    void rebuild();

    juce::CriticalSection building;
    ClickSettings wanted;
    double wantedBar = 4, wantedUnit = 4, rate = 0;
    bool wantedOn = false;

    juce::SpinLock lock;
    std::shared_ptr<const Setup> setup;     ///< exchanged as a whole, under the lock
    std::vector<std::shared_ptr<const Setup>> kept;     ///< so that the audio thread never has to delete one

    struct Voice { std::shared_ptr<const Setup> from; int sound = 0, position = 0; float gain = 0; };
    std::array<Voice, 4> voices;
    double lastTick = -1.0e9;
    bool wasPlaying = false;
};
} // namespace nd
