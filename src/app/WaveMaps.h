#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <map>
#include <atomic>

/** The overview of one sound: for each short block the lowest and the highest sample, and how loud it is on average.
    Coarser ones are made of it, so that a whole song is drawn as fast as a second of it. */
class Wave
{
public:
    struct Span { float low = 0, high = 0, rms = 0; };

    /** False until the file has been opened. */
    bool isOpen() const                 { return open.load (std::memory_order_acquire); }
    bool isReady() const                { return ready.load (std::memory_order_acquire); }
    int getNumChannels() const          { return channels; }
    double getSampleRate() const        { return rate; }

    /** What lies between two samples. Nothing where the file ends or has not been read yet. */
    Span look (int channel, double from, double to) const;

private:
    friend class WaveMaps;
    struct Part { juce::int16 low = 0, high = 0; juce::uint16 rms = 0; };
    static constexpr int block = 128, step = 4;

    int channels = 0;
    double rate = 0;
    juce::int64 length = 0;
    std::vector<std::vector<Part>> levels;          ///< each a quarter of the one before; the channels lie side by side
    std::atomic<bool> open { false }, ready { false };
    std::atomic<juce::int64> done { 0 };            ///< blocks of the first level

    void allocate (int numChannels, double sampleRate, juce::int64 samples);
    void makeCoarser();
};

/** The overviews of all sounds. They are read in the background and kept in a folder, so that a wave is read only once
    and not each time a project opens. Sends a change message when there is more to draw. */
class WaveMaps : public juce::ChangeBroadcaster
{
public:
    explicit WaveMaps (juce::AudioFormatManager& f) : formats (f) {}
    ~WaveMaps() override                { clear(); }

    /** Where they are kept from now on, and forgets the ones there are. Nothing is kept without a folder. */
    void setFolder (const juce::File&);

    /** By the shared name of the sound. Begins to read it if that is needed. */
    const Wave* get (const juce::String& name, const juce::File& source);
    bool has (const juce::String& name) const       { return waves.count (name) != 0; }
    bool isBusy() const;
    void forget (const std::function<bool (const juce::String& name)>& which);

private:
    juce::AudioFormatManager& formats;
    juce::File folder;
    std::map<juce::String, std::shared_ptr<Wave>> waves;
    juce::ThreadPool pool { 2 };
    std::atomic<bool> stop { false };

    void clear();
    void read (Wave&, const juce::File& source, const juce::File& kept);
    static bool load (Wave&, const juce::File&);
    static void save (const Wave&, const juce::File&);
};
