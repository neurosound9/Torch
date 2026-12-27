#pragma once
#include "../core/Tempo.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <functional>
#include <memory>
#include <vector>

namespace nd
{
/** What an ARA plugin such as Melodyne gets to know about the track it is on.

    An ordinary plugin hears a track as it plays. An ARA plugin reads the audio files itself, knows where every
    clip lies, and plays the clips in place of the track. What is done to a file counts for every clip of the
    track that is cut from it, so clips can be moved, cut and trimmed without losing anything.
*/
class AraTrack
{
public:
    /** Has to come right after the plugin was opened. nullptr if it does not speak ARA. */
    static std::unique_ptr<AraTrack> open (juce::AudioPluginInstance&);
    /** Not before the plugin is gone. */
    ~AraTrack();

    struct Clip
    {
        juce::String id, name;
        juce::String source;            ///< the same for everybody: what the plugin knows is saved under this
        juce::File file;
        double start = 0, length = 0;   ///< seconds in the song
        double offset = 0;              ///< seconds in the file
        bool operator== (const Clip&) const = default;
    };
    struct Song
    {
        juce::String track;
        TempoMap tempo;
        int numerator = 4, denominator = 4;
        bool operator== (const Song&) const = default;
    };
    void set (const Song&, std::vector<Clip>);

    /** Everything the plugin saves, its part of the clips included. */
    juce::MemoryBlock getState();
    void setState (const juce::MemoryBlock&);
    /** What of a state the plugin would save without ARA. A state without a part for ARA is that by itself. */
    static juce::MemoryBlock pluginPart (const juce::MemoryBlock&, juce::MemoryBlock* araPart = nullptr);

    /** Now and then, on the message thread: hears what the plugin has to say. */
    void listen();

    /** Shows the clips of the track in the plugin's window. */
    void show();

    /** The plugin's own buttons for the transport. */
    std::function<void (bool)> onPlay;
    std::function<void (double seconds)> onPosition;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    explicit AraTrack (std::unique_ptr<Impl>);
};
} // namespace nd
