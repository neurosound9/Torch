#pragma once
#include "EngineBridge.h"
#include <atomic>
#include <map>

namespace torchshare { class Mapping; }

namespace nd
{
/** What this TORCH plays, for other programs: into a piece of memory for the plugin in TouchDesigner, and in small for OSC. */
class ShowFeed : public ShowSink
{
public:
    explicit ShowFeed (const String& nameSuffix = {});
    ~ShowFeed() override;

    struct Entry
    {
        String id, name;
        int kind = 0;                       ///< torchshare::Kind
        double volume = 0, pan = 0;
        bool mute = false, solo = false, armed = false;
        bool sound = false, notes = false;  ///< whether they are sent
        bool operator== (const Entry&) const = default;
    };
    struct Clock
    {
        double beat = 0, seconds = 0, bpm = 120;
        bool playing = false, recording = false;
        int numerator = 4, denominator = 4;
        double beatsInBar() const           { return 4.0 * numerator / juce::jmax (1, denominator); }
    };

    /** Opens the memory or lets it go. */
    void setShared (bool);
    bool isShared() const                   { return memory != nullptr; }
    /** Another TORCH on this computer sends already. */
    bool isTaken() const                    { return taken; }
    /** How many tracks there is room for, the master too. */
    static int mostTracks();

    /** On the message thread, many times a second. No clock: it is not sent. */
    void update (const std::vector<Entry>&, bool mixer, const Clock*);
    /** The loudest sample of a track since the last call, 0 to 1 and more. */
    float takePeak (const String& track);

    struct Note { String track; juce::MidiMessage message; double due = 0; };
    /** Those that are heard until now. Only while they are wanted. */
    std::vector<Note> takeNotes (double untilMs);
    void setNotesWanted (bool);

    void sound (const String& track, const juce::AudioBuffer<float>&, int numSamples, double sampleRate, double due) override;
    void note (const String& track, const juce::MidiMessage&, double due) override;

private:
    const String suffix;
    std::unique_ptr<torchshare::Mapping> memory;
    const juce::uint64 me;
    bool taken = false;
    double tried = -1.0e9;

    juce::SpinLock lock;                    ///< the audio threads hold it only for a moment
    std::map<String, int> slots;
    std::vector<Entry> shown;
    bool mixerShown = false;
    std::vector<float> peaks;

    juce::SpinLock noteLock;
    bool notesWanted = false;
    std::vector<Note> waiting;

    void clean();
};
} // namespace nd
