#pragma once
#include "../core/Automation.h"
#include "../core/Edits.h"
#include "../core/ExternalClock.h"
#include "PluginLibrary.h"
#include "Metronome.h"
#include "MidiOuts.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <map>
#include <set>

namespace nd
{
/** Takes what goes out over remote tracks. */
struct StreamSink
{
    virtual ~StreamSink() = default;
    /** On the audio thread, in stereo. "age": how many ms ago it was played. */
    virtual void stream (const String& remote, const juce::AudioBuffer<float>&, int numSamples, double sampleRate, double age) = 0;
};

/** Gets what single tracks play, for other programs. */
struct ShowSink
{
    virtual ~ShowSink() = default;
    /** On the audio thread: a track or the master behind its fader. "due": monotonicMs() when its beginning is heard. */
    virtual void sound (const String& track, const juce::AudioBuffer<float>&, int numSamples, double sampleRate, double due) = 0;
    /** On any of the audio threads: a note or controller, from a clip or played live. An allNotesOff when the song jumps. */
    virtual void note (const String& track, const juce::MidiMessage&, double due) = 0;
};

/** Adds sound to a track from outside, before its plugins. */
struct TrackFiller
{
    virtual ~TrackFiller() = default;
    /** On the audio thread. */
    virtual void fill (const String& track, juce::AudioBuffer<float>&, int start, int numSamples, double sampleRate) = 0;
};

/** Makes the audio engine play the shared document.

    The engine's own project is never edited directly. After every change of the
    document sync() brings it into line, touching only what differs.
*/
class EngineBridge
{
public:
    /** fileFor gives the local path of a shared audio file. */
    EngineBridge (std::function<juce::File (const String&)> fileFor, bool openAudioDevice, const PluginLibrary* = nullptr);
    ~EngineBridge();

    void sync (const Document&);
    /** The quick way when only volume and pan of these tracks have changed. */
    void turnFaders (const Document&, const std::set<String>& tracks);
    /** From the next sync() on the clips stop here, and only what still sounds is heard. 0: nothing stops. */
    void endAt (double seconds);

    /** Solo is personal: it changes what I hear and nobody else. */
    void setSolo (std::set<String> trackIds);

    void play (double beat);
    void stop();
    bool isPlaying() const;
    double getBeat() const;
    void setBeat (double beat);
    /** In beats. Counts for what plays or starts from now on; a recording that runs keeps the loop it began with. */
    void setLoop (const Loop&);

    // ---- recording

    /** Something to record from: an input of the sound card, a pair of them, or the MIDI keyboards. */
    struct Input
    {
        String id, name;
        bool midi = false;
        bool stereo = false;
    };
    std::vector<Input> getInputs();
    /** The id of the computer keyboard among them. What is played on it comes in here, from any thread. */
    static constexpr const char* computerKeys = "torch-computer-keyboard";
    void playKeys (const juce::MidiMessage&);

    /** What each MIDI device may say, whether its clock counts, and which of them are led. By the id of the device. */
    struct MidiDevice { String id, name; };
    std::vector<MidiDevice> getMidiDevices (bool outputs) const;
    /** "anyLeads": the clock of every input counts, whichever comes first. */
    void setMidiRules (std::map<String, MidiRules> inputs, std::map<String, MidiRules> outputs, bool anyLeads = false);

    /** What this person does with the input of a track. Everybody records with their own sound card. */
    struct TrackInput
    {
        String id;                  ///< of getInputs()
        int channel = 0;            ///< MIDI only: 1 to 16, 0 for all
        /** MIDI only: several devices at once, each with channels of its own. If there are any they count, and not the two above. */
        struct Source
        {
            String id;
            int channels = 0;       ///< bit 0 for channel 1, and so on. 0: all of them
            bool lets (int channel) const                       { return channels == 0 || ((channels >> (channel - 1)) & 1) != 0; }
            bool operator== (const Source&) const = default;
        };
        bool armed = false;
        /** Heard through the plugins and the fader of the track, and then its clips are not. Notes are heard on an armed track anyway. */
        bool monitored = false;
        /** Goes only to the others: audio through the plugins into the streams, notes through onPlayed. It is not heard here. */
        bool onlyOthers = false;
        std::vector<Source> sources {};
        bool operator== (const TrackInput&) const = default;
    };
    /** "again": also if nothing is different, because the sound card is. */
    void setInputs (std::map<String, TrackInput>, bool again = true);

    /** 0 to 1: the loudest since the last call at the input of a track, whether it is heard or not. */
    float takeInputLevel (const String& track);
    /** The wave of what is being recorded, as it comes in: for each piece of it the lowest and highest sample, left and right. */
    struct LivePeak { float time = 0; float low[2] {}, high[2] {}; };
    std::vector<LivePeak> takeLivePeaks (const String& track);
    static constexpr int livePeakSize = 256;    ///< samples

    /** The notes that have come in since the recording began, where they will be. One that is still held grows. */
    struct LiveNote { int pitch = 60; double start = 0, length = 0; bool held = false; };
    std::vector<LiveNote> getLiveNotes (const String& track);

    /** What goes to the others over a remote track, mixed together. */
    struct Stream
    {
        std::set<String> tracks;    ///< as they sound behind their faders
        bool master = false;
        bool urgent = true;         ///< then nothing is made ahead
        bool operator== (const Stream&) const = default;
    };
    /** The sink has to outlive this. */
    void setStreams (std::map<String, Stream>, StreamSink&);
    /** The sink has to outlive this, or is taken away with nullptr. */
    void setShow (std::set<String> soundOf, std::set<String> notesOf, ShowSink*);
    /** These tracks go straight to the output of the master, past its plugins and its fader. */
    void setPastMaster (std::set<String> tracks);
    /** If there are any, nothing else is heard. Like a solo, beside that of the person. */
    void setOnly (std::set<String> tracks);

    /** Synthesizers outside. A track that has one plays there too; without an instrument of its own only there. Counts from the next sync() on. */
    struct MidiTarget
    {
        String device;
        int channel = 1;
        bool operator== (const MidiTarget&) const = default;
    };
    static std::vector<MidiTarget> getMidiOutputs (juce::StringArray& names);
    void setMidiTargets (std::map<String, std::vector<MidiTarget>>);
    MidiOuts& midiOuts();

    /** On the audio thread: what the sound card records, as long as a track is armed. Set it before there is a sound card. */
    void setInputListener (std::function<void (const float* const* in, int numIn, int numSamples, double rate)>);
    /** Where an input of getInputs() is in that. */
    std::vector<int> channelsOf (const String& inputId) const;
    /** These tracks get something from outside from now on. The filler has to outlive this. Then nothing is made ahead. */
    void setFilled (std::set<String> tracks, TrackFiller&);
    /** As if it came from a keyboard here, on this track only. */
    /** Every note that still sounds ends, also one whose end was lost on the way. No track: all of them. */
    void endNotes (const String& track = {});
    void playNote (const String& track, const juce::MidiMessage&);

    /** While a pad is held it is played again and again, at this distance in beats. 0: not. Counts for what is pressed from now on.
        With playNote() it is said for each note. */
    void setRepeat (double beats);
    void playRepeated (const String& rack, const juce::MidiMessage&, double beats);

    /** The sound of these pads is recorded whenever something is recorded: behind the instrument, before effects and fader.
        What comes of it arrives with the other recordings. Counts from the next recording on. */
    void setCaught (std::set<String> pads);
    /** Where each layer of a pad's sampler is just now, 0 to 1 of the sound, below 0: silent. */
    std::vector<double> samplerPlaces (const String& insertId);

    /** Pairs of outputs of the sound card, as far as they are switched on. The master plays on the first one if nothing else was chosen. */
    struct Output { String id, name; };
    std::vector<Output> getOutputs() const;
    /** Tracks and buses that go straight to other outputs here, past the master. Personal, as sound cards differ.
        They count from the next sync() on. Tracks whose output does not exist go where the project says. */
    void setOutputs (std::map<String, String> trackToOutput);
    /** Where the master plays: what setOutputs says for its id, if that is there. */
    Output getMasterOutput() const;

    struct Recording
    {
        String track;
        double start = 0, length = 0;       ///< seconds; for MIDI, the whole time that was recorded
        juce::File file;                    ///< audio only: a temporary WAV
        std::vector<edits::PlayedNote> notes;   ///< MIDI only
        std::vector<edits::PlayedControl> controls;
        double source = 0;                  ///< audio only: how long the file is
        std::vector<Take> takes;            ///< audio only: what of it goes into the song. More than one after a loop or several punches
        bool punched = false;               ///< with QuickPunch
    };

    /** Like play(), and the armed tracks record. While playing already, they start recording now.
        False if nothing could be started. With "quickPunch" everything is recorded from here on, but only what
        lies between punching in and out goes into the song. */
    /** With "countIn" it starts so many beats earlier, before the song begins if need be: the click counts them, and what is
        recorded begins at "beat". */
    bool record (double beat, bool quickPunch = false, double countIn = 0);
    static constexpr double longestCountIn = 32;
    void punch (bool in);
    bool isQuickPunching() const;
    /** A loop has to be this long to be recorded in, in seconds. */
    static constexpr double shortestRecordedLoop = 2.05;
    /** Ends the recording but goes on playing. stop() ends both. */
    void stopRecording();
    bool isRecording() const;
    /** Where unfinished recordings are written. */
    void setRecordingFolder (const juce::File&);
    /** Called once for each recording, when it has ended. */
    std::function<void (std::vector<Recording>)> onRecorded;

    void setClick (bool on);
    bool isClickOn() const;
    void setClickSettings (const ClickSettings&);
    const ClickSettings& clickSettings() const;

    /** Peak level of a track or the master since the last call, in dB. */
    float getTrackLevel (const String& trackId);
    /** RMS level over about 300 ms, in dB: of a track or the master, and at the input of an armed track. */
    float getTrackRms (const String& trackId) const;
    float getInputRms (const String& trackId) const;
    /** The velocity of the hardest note on a MIDI track since the last call, 0 to 1. */
    float takeHardestNote (const String& trackId);

    /** Ableton Link with other programs on the local network. Switching it on gives them this
        project's tempo; after that a tempo change on either side reaches the other. */
    void setLink (bool on);
    /** Where the song is that leaves the loudspeakers, in ms, less monotonicMs(). It stays the same while the song runs straight on. */
    std::optional<double> songAhead() const;
    bool isLinkOn() const;
    int getNumLinkPeers() const;
    std::function<void (double bpm)> onLinkTempo;
    /** Now and then: tells Link the tempo at the playhead when it changes along the song. */
    void followTempo();
    std::function<void (bool playing)> onLinkPlay;

    /** Another machine that leads over MIDI. It always listens; what comes of it is up to the caller. */
    ExternalClock& externalClock();
    /** The same for the devices that start and stop the song. They may be others. */
    ExternalClock& externalStarter();
    /** Seconds from the place where the engine is to what is heard: plugins and sound card. */
    double soundDelay() const;
    /** Plays faster or slower by some percent, tape-like, to keep up with it. */
    void setSpeed (double percent);

    /** Everything that comes from the MIDI controllers of this computer, a moment later on the message thread. */
    std::function<void (const juce::MidiMessage&)> onMidi;
    /** What is played now into the tracks that have a MIDI input, in this order. On the message thread. */
    std::function<void (const std::vector<std::pair<String, juce::MidiMessage>>&)> onPlayed;

    /** Renders the song, or one track of it, to a 24-bit WAV. Blocks. */
    bool render (const juce::File&, double lengthSeconds, const String& onlyTrack = {});

    /** The same for everything there is, piece by piece, so that it can run on another thread. */
    struct Rendering
    {
        virtual ~Rendering() = default;
        virtual bool next() = 0;                ///< true when there is nothing left to do
        virtual bool finished() const = 0;      ///< it got to the end without an error
        virtual float getProgress() const = 0;
    };
    /** After "seconds" it goes on until everything has faded away, but not longer than the tail.
        Nothing else may be done with this object while the rendering exists. */
    std::unique_ptr<Rendering> beginRendering (const juce::File&, double seconds, double tail, double sampleRate);

    struct Part
    {
        double from = 0, to = 0, tail = 0;      ///< seconds
        double sampleRate = 0;                  ///< 0: that of the sound card
        int bits = 24;                          ///< 32: floating point
        String only;                            ///< one track or bus: with its plugins and fader, without what comes after it, also if it is muted
        bool master = false;                    ///< the mix as it is heard: with the master, and without what is muted
    };
    /** Nothing if there is no track to render. */
    std::unique_ptr<Rendering> beginRendering (const juce::File&, const Part&);

    /** The plugins of a track that are switched on in the project but not on this computer: their names. */
    juce::StringArray missingOn (const Document&, const String& trackId) const;
    /** Whether the finished sound that somebody else has made is heard instead of the track. */
    bool isFrozen (const String& trackId) const;

    juce::AudioDeviceManager& devices();

    /** The engine works a little ahead of the sound card, so that a slow moment of a plugin is not heard, see Ahead.
        Not while a track is armed or Link is on, and not while this is set. */
    void setLive (bool);
    /** Everything at half speed and an octave lower, as with a tape. Not while recording: say it before play(). */
    void setHalfSpeed (bool);
    /** Seconds it is ahead. */
    double getStock() const;
    /** How often the sound card got nothing in time while something played. */
    int getDropouts() const;
    /** For sound cards that are added to devices(). */
    std::unique_ptr<juce::AudioIODeviceType> wrapped (std::unique_ptr<juce::AudioIODeviceType>);

    /** Stands in for a sound card: hands over the input and gets the output back in the same buffer. For the tests. */
    void process (juce::AudioBuffer<float>&, juce::MidiBuffer&, double sampleRate, int outputLatency = 0);

    // ---- plugins

    /** The plugin behind an insert, or nullptr if this computer does not have it. */
    juce::AudioPluginInstance* pluginFor (const String& insertId);

    /** By how many samples a plugin delays what goes through it. The engine makes up for that everywhere else, also while
        the plugin is bypassed, so that nothing jumps. */
    int delayOf (const String& insertId) const;
    /** Whether another track can feed a sidechain input of it. */
    bool hasSidechain (const String& insertId) const;
    /** What it is working at now. */
    double sampleRate() const;

    /** Whether a plugin reads the clips of its track itself (ARA) instead of hearing the track. */
    bool isAra (const String& insertId) const;
    /** Its window has just opened: shows it what there is to edit. */
    void showAra (const String& insertId);
    /** An ARA plugin wants the song to go on from another place. */
    std::function<void (double beat)> onAraPosition;

    /** Called just before a plugin goes away, so that its window can close first. */
    std::function<void (const String& insertId)> onPluginRemoved;

    /** While sync() opens plugins, which can take long: the name of the next one, and how many there are.
        At the end with done == all. Not the place to change anything. */
    std::function<void (const String& name, int done, int all)> onOpening;

    /** What a control is called and what a value of it means, for people. */
    String nameOf (const automation::Target&);
    String textOf (const automation::Target&, double value);
    /** The knobs of a plugin that can be automated: key and name. */
    std::vector<std::pair<String, String>> knobsOf (const String& insertId);
    /** The value a control stands at by itself, without points. */
    double restingValue (const Document&, const automation::Target&);

    /** While somebody moves an automated control, its line is out of the way and this is heard.
        For a plugin's knob the value is ignored, because the plugin has it already. */
    void hold (const automation::Target&, double value);
    void release (const Document&, const automation::Target&);
    /** Automated knobs that are being held in the plugin's own window, and where they stand. */
    std::map<String, double> heldKnobs (const String& insertId);

    /** Whether a parameter of a plugin is something a person sets. */
    static bool isKnob (const juce::AudioProcessorParameter&);

    /** Turns a knob of a plugin that is automated or about to be. The others are set through the document. */
    void setKnob (const automation::Target&, double value);

    /** Knobs that were turned in the plugin itself since the last call or sync. */
    std::vector<std::pair<String, double>> takeTurnedKnobs (const String& insertId);

    /** The plugin's complete state, if something in it other than knobs has changed since the last call or
        sync: a preset, a sequence, a loaded sample. Otherwise an empty block. */
    juce::MemoryBlock takeChangedState (const String& insertId);
    /** Knobs go back to where they were at the last call or sync, and whatever else has changed is nobody's edit. */
    void putBack (const String& insertId);
    /** The state from takeChangedState() is now shared under this name. */
    void stateShared (const String& insertId, const String& fileName);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace nd
