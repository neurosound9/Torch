#include "EngineBridge.h"
#include "../core/Loudness.h"
#include "Sampler.h"
#include "../core/Pads.h"
#include "ClockOut.h"
#include "../core/LiveKeys.h"
#include "../core/Warp.h"
#include "../core/ControlMap.h"
#include "../core/Effects.h"
#include "../core/Fade.h"
#include "../core/Freeze.h"
#include "../core/Routing.h"
#include "PluginState.h"
#include "AheadDevice.h"
#include "Ara.h"
#include "ClipEq.h"
#include "../net/Client.h"
#include <juce_cryptography/juce_cryptography.h>
#include <tracktion_engine/tracktion_engine.h>
#include <tracktion_graph/tracktion_graph.h>

namespace te = tracktion;

namespace nd
{
namespace
{
struct Behaviour : te::EngineBehaviour
{
    explicit Behaviour (bool d) : openDevice (d) {}

    // the engine's own limits would leave out effects without a word: only four on the master, click and meter included
    te::EditLimits getEditLimits() override
    {
        te::EditLimits l;
        l.maxPluginsOnTrack = l.maxNumMasterPlugins = 100;
        return l;
    }

    // the bridge does that itself, with something in between, see Ahead
    bool autoInitialiseDeviceManager() override         { return false; }
    bool addSystemAudioIODeviceTypes() override         { return false; }

    /** Not the second half of each core: the window and the plugins' own threads need some room, too. */
    int getNumberOfCPUsToUseForAudio() override         { return juce::jlimit (1, juce::jmax (1, juce::SystemStats::getNumCpus()), juce::SystemStats::getNumPhysicalCpus()); }
    bool shouldOpenAudioInputByDefault() override       { return true; }

    // Every input on its own and every pair of neighbours; outputs in pairs. The sound card
    // hands over only the channels that are switched on, so those are the ones that are counted.
    //
    // The engine also asks this while it reads audio, and would then play mono files on the left
    // only. It reads on its own threads, or on this one while rendering.
    bool isDescriptionOfWaveDevicesSupported() override     { return ! rendering && juce::MessageManager::existsAndIsCurrentThread(); }
    std::atomic<bool> rendering { false };
    void describeWaveDevices (std::vector<te::WaveDeviceDescription>& list, juce::AudioIODevice& device, bool isInput) override
    {
        const auto active = isInput ? device.getActiveInputChannels() : device.getActiveOutputChannels();
        const auto count = active.countNumberOfSetBits();
        std::vector<int> number;            // as printed on the sound card
        for (int i = 0; i <= active.getHighestBit(); ++i)
            if (active[i])
                number.push_back (i + 1);

        const String prefix = isInput ? "IN " : "OUT ";
        if (isInput)
            for (int i = 0; i < count; ++i)
                list.push_back ({ prefix + String (number[(size_t) i]), i, -1, true });
        for (int i = 0; i + 1 < count; i += 2)
            list.push_back ({ prefix + String (number[(size_t) i]) + "+" + String (number[(size_t) i + 1]), i, i + 1, true });
        if (! isInput && count % 2 == 1)
            list.push_back ({ prefix + String (number.back()), count - 1, -1, true });
    }

    // the document decides where clips are, so the engine must not move them with the tempo
    bool areAudioClipsRemappedWhenTempoChanges() override       { return false; }
    bool areAutoTempoClipsRemappedWhenTempoChanges() override   { return false; }
    /** What is on the track already is silent while something new is recorded over it. */
    bool muteTrackContentsWhilstRecording() override            { return ! quickPunch; }
    bool quickPunch = false;

    bool areMidiClipsRemappedWhenTempoChanges() override        { return false; }

    /** A track that is not heard is not heard in the reverb either. */
    bool shouldProcessAuxSendWhenTrackIsMuted (te::AuxSendPlugin&) override     { return false; }

    const bool openDevice;
};

struct NoteData
{
    int pitch, velocity;
    double start, length;
    bool operator== (const NoteData&) const = default;
};

struct ControlData
{
    String key;
    double start, value;
    bool operator== (const ControlData&) const = default;
};

/** Everything about a clip that the engine needs to know. */
struct ClipData
{
    String track, name, file, eq;
    String rack;                ///< these are the notes of a pad, and this is the track that they stand on
    double start = 0, length = 0, offset = 0, gain = 0, fadeIn = 0, fadeOut = 0;
    int curveIn = 0, curveOut = 0;
    double centreIn = 0.5, centreOut = 0.5;
    int side = 0;               ///< 1, 2: only this channel of the file, on both sides
    bool muted = false;
    /** The engine knows the plain ones, the others are done here. */
    bool shapedIn() const       { return fadeIn > 0 && (curveIn != 0 || centreIn != 0.5); }
    bool shapedOut() const      { return fadeOut > 0 && (curveOut != 0 || centreOut != 0.5); }
    /** What the fades leave of it, at a place in the song. */
    double fadedAt (double t) const
    {
        auto g = 1.0;
        if (fadeIn > 0)     g *= fades::gainAt ((t - start) / fadeIn, curveIn, centreIn);
        if (fadeOut > 0)    g *= fades::gainAt ((start + length - t) / fadeOut, curveOut, centreOut);
        return g;
    }
    std::vector<NoteData> notes;
    std::vector<ControlData> controls;
    bool operator== (const ClipData&) const = default;
};

/** What the document says about the inside of a plugin. */
struct PluginData
{
    String state;                       ///< shared file, may be empty
    String origin;                      ///< another one, with the settings it came with
    std::map<String, double> knobs;     ///< only those that were ever touched
    bool operator== (const PluginData&) const = default;
};

/** The tempo for the audio threads. They may not ask the engine for it: after a change it works the tempo out anew when it is asked, and
    for that it waits for the sound card, which waits for them. */
struct TempoNow
{
    std::shared_ptr<const TempoMap> get() const
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        return map;
    }
    void set (const TempoMap& t)
    {
        if (t == *map)
            return;
        std::shared_ptr<const TempoMap> next = std::make_shared<TempoMap> (t);
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            std::swap (map, next);
        }
        kept.push_back (std::move (next));      // so that the audio thread never has to delete one
        if (kept.size() > 8)
            kept.erase (kept.begin());
    }
private:
    mutable juce::SpinLock lock;
    std::shared_ptr<const TempoMap> map = std::make_shared<TempoMap>();
    std::vector<std::shared_ptr<const TempoMap>> kept;
};

/** The metronome, behind the inserts of the master. */
struct ClickPlugin : te::Plugin
{
    explicit ClickPlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~ClickPlugin() override                                                     { notifyListenersOfDeletion(); }
    static constexpr const char* xmlTypeName = "torchClick";
    static const char* getPluginName()                                          { return "Click"; }

    String getName() const override                                             { return "Click"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Click"; }
    int getNumOutputChannelsGivenInputs (int) override                          { return 2; }
    bool takesAudioInput() override                                             { return true; }
    bool producesAudioWhenNoAudioInput() override                               { return true; }
    void initialise (const te::PluginInitialisationInfo& i) override            { rate = i.sampleRate; metronome.prepare (rate); }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.isRendering)
            return;
        if (onBlock != nullptr)
            onBlock (c.editTime.getStart().inSeconds(), c.bufferNumSamples / rate, c.isPlaying);
        const auto tempo = tempoNow->get();
        const auto start = c.editTime.getStart().inSeconds();
        if (onSong != nullptr)
            onSong (*tempo, start, c.bufferNumSamples / rate, c.isPlaying, c.bufferNumSamples);
        if (c.destBuffer == nullptr)
            return;
        const auto from = tempo->beatAt (start), to = tempo->beatAt (start + c.bufferNumSamples / rate);
        metronome.process (*c.destBuffer, c.bufferStartSample, c.bufferNumSamples, from, (to - from) / juce::jmax (1, c.bufferNumSamples), c.isPlaying, { countFrom, countTo });
    }
    Metronome metronome;
    std::shared_ptr<TempoNow> tempoNow = std::make_shared<TempoNow>();
    double rate = 44100;
    std::atomic<double> countFrom { -1.0e9 }, countTo { -1.0e9 };       ///< beats that are counted before a recording
    std::function<void (double seconds, double length, bool playing)> onBlock;         ///< audio thread. Set it before anything plays
    std::function<void (const TempoMap&, double seconds, double length, bool playing, int samples)> onSong;     ///< the same
};

te::TimeRange rangeOf (const ClipData& c)
{
    return { te::TimePosition::fromSeconds (c.start), te::TimeDuration::fromSeconds (c.length) };
}
}

/** Passes MIDI on to the message thread. */
/** Turns the phase of a track over. Behind the inserts, before everything that is sent or mixed.
    With 0 it lets nothing through, which a render of single tracks needs. */
struct PhasePlugin : te::Plugin
{
    explicit PhasePlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~PhasePlugin() override                                                     { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Phase"; }
    static constexpr const char* xmlTypeName = "torchphase";
    String getName() const override                                             { return "Phase"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Phase"; }
    void initialise (const te::PluginInitialisationInfo&) override              { now = wanted.load(); }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        const auto to = wanted.load();
        if (c.destBuffer != nullptr && (to < 1 || now < 1))
            c.destBuffer->applyGainRamp (c.bufferStartSample, c.bufferNumSamples, now, to);     // no click when it changes
        now = to;
    }
    std::atomic<float> wanted { 1.0f };

private:
    float now = 1;
};

/** What is played here during one block of the engine. */
struct LiveBlock
{
    juce::AudioBuffer<float> card;      ///< as it came
    int channels = 0, cardCount = 0;
    /** The same for the engine. While it runs a little faster or slower it makes more or fewer samples than the card asks for, and
        these are drawn out or pushed together to fit. */
    juce::AudioBuffer<float> audio;
    int count = 0;
    juce::uint32 serial = 0;            ///< goes up with every block
    double made = 0;                    ///< monotonicMs() when it is made
    double due = 0;                     ///< and when it is heard, behind the plugins and the sound card
    double rate = 0;

    /** From "card" to "audio". Always two samples late, so that nothing jumps when the speed changes. */
    void fit (int wanted)
    {
        count = wanted;
        if (audio.getNumChannels() < channels || audio.getNumSamples() < wanted)
            audio.setSize (juce::jmax (channels, audio.getNumChannels()), juce::jmax (wanted, audio.getNumSamples()));
        if ((int) before.size() < channels)
            before.resize ((size_t) channels);
        const auto step = (double) cardCount / juce::jmax (1, wanted);
        for (int c = 0; c < channels; ++c)
        {
            auto& old = before[(size_t) c];
            const auto* in = card.getReadPointer (c);
            auto* out = audio.getWritePointer (c);
            const auto at = [&] (int i) { return i < 0 ? old[(size_t) (i + history)] : in[juce::jmin (i, cardCount - 1)]; };
            for (int i = 0; i < wanted; ++i)
            {
                const auto place = i * step - 2;
                const auto whole = (int) std::floor (place);
                const auto x = (float) (place - whole);
                if (x < 1.0e-6f)
                {
                    out[i] = at (whole);
                    continue;
                }
                const auto a = at (whole - 1), b = at (whole), d = at (whole + 1), e = at (whole + 2);
                out[i] = b + 0.5f * x * (d - a + x * (2 * a - 5 * b + 4 * d - e + x * (3 * (b - d) + e - a)));
            }
            std::array<float, history> last;
            for (int i = 0; i < history; ++i)
                last[(size_t) i] = at (cardCount - history + i);
            old = last;
        }
    }
private:
    static constexpr int history = 4;
    std::vector<std::array<float, history>> before;
};

/** The engine may take a block in several parts. */
struct BlockPlace
{
    int next (const LiveBlock& b, int n)
    {
        if (std::exchange (serial, b.serial) != b.serial)
            at = 0;
        return std::exchange (at, at + n);
    }
private:
    juce::uint32 serial = 0;
    int at = 0;
};

/** Marks notes that went to a synthesizer outside at the moment they were played. */
static te::MPESourceID alreadyOut()
{
    static const auto id = te::createUniqueMPESourceID();
    return id;
}

/** And all the others that are played live: clips that lie there as sound do not keep them out. */
static te::MPESourceID playedLive()
{
    static const auto id = te::createUniqueMPESourceID();
    return id;
}

/** A place in the song where a pad is heard as it was recorded, and so not played. In seconds. */
using Quiet = std::vector<std::pair<double, double>>;

/** What is known while the sound of a pad is recorded. */
struct Capture
{
    juce::File file;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    double rate = 44100;
    std::atomic<bool> begun { false };
    double first = 0;                           ///< where in the song the file begins
    juce::int64 samples = 0;
    float peak = 0;
    std::atomic<double> lag { 0 };              ///< how long after the place where it is noted a key that is played live is heard
    std::atomic<int> live { 0 }, repeated { 0 };
    // to be seen while it is recorded
    std::array<EngineBridge::LivePeak, 2048> peaks;
    juce::AbstractFifo fifo { 2048 };
    EngineBridge::LivePeak now;
    int inNow = 0;
    void look (const float* const* in, int count, double time)
    {
        for (int i = 0; i < count; ++i)
        {
            if (inNow == 0)
            {
                now = {};
                now.time = (float) (time + i / rate);
            }
            for (int side = 0; side < 2; ++side)
            {
                now.low[side] = juce::jmin (now.low[side], in[side][i]);
                now.high[side] = juce::jmax (now.high[side], in[side][i]);
            }
            if (++inNow >= EngineBridge::livePeakSize)
            {
                inNow = 0;
                fifo.write (1).forEach ([&] (int at) { peaks[(size_t) at] = now; });
            }
        }
    }
};

/** At the beginning of a track: what is played into it, here or by somebody else. */
struct FillPlugin : te::Plugin
{
    explicit FillPlugin (te::PluginCreationInfo info) : te::Plugin (info)    { waiting.reserve (4096); }
    ~FillPlugin() override                                                      { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Input"; }
    static constexpr const char* xmlTypeName = "torchinput";
    String getName() const override                                             { return "Input"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Input"; }
    void initialise (const te::PluginInitialisationInfo& i) override            { rate = i.sampleRate; }
    void deinitialise() override                                                {}
    int getNumOutputChannelsGivenInputs (int n) override                        { return juce::jmax (2, n); }
    bool producesAudioWhenNoAudioInput() override                               { return true; }
    bool takesMidiInput() override                                              { return midi; }
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.isRendering)
            return;
        repeat (c);
        if (c.destBuffer != nullptr && filler != nullptr && fromOthers)
            filler->fill (track, *c.destBuffer, c.bufferStartSample, c.bufferNumSamples, rate);
        if (block == nullptr)
            return;
        const auto at = place.next (*block, c.bufferNumSamples);
        if (const int n = juce::jmin (c.bufferNumSamples, block->count - at); c.destBuffer != nullptr && n > 0)
            for (int side = 0; side < juce::jmin (2, c.destBuffer->getNumChannels()); ++side)
                if (const int from = card[side]; juce::isPositiveAndBelow (from, block->channels))
                    c.destBuffer->addFrom (side, c.bufferStartSample, block->audio, from, at, n);
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (sl.isLocked() && c.bufferForMidiMessages != nullptr && ! waiting.empty())
        {
            // a block late, but every note in its place: at the beginning of the next block they would all stumble
            const auto perMs = juce::jmax (1.0, block->rate) / 1000;
            size_t n = 0;
            for (; n < waiting.size(); ++n)
            {
                auto& w = waiting[n];
                const auto sample = (w.at - block->made) * perMs + block->count - at;
                if (sample >= c.bufferNumSamples && at + c.bufferNumSamples < block->count)
                    break;                                  // in a later part of this block
                const auto where = juce::jlimit (0.0, juce::jmax (0.0, c.bufferNumSamples - 1.0), sample);
                c.bufferForMidiMessages->addMidiMessage (w.message, where / juce::jmax (1.0, rate), w.out ? alreadyOut() : playedLive());
                if (w.noted > -1 && w.message.isNoteOn() && c.isPlaying && capture != nullptr && capture->live++ == 0)
                    capture->lag = c.editTime.getStart().inSeconds() + where / juce::jmax (1.0, rate) - w.noted;
            }
            waiting.erase (waiting.begin(), waiting.begin() + (std::ptrdiff_t) n);
        }
    }
    /** From a MIDI thread. What goes to a synthesizer outside is sent at once: it need not wait for the sound card. */
    void play (const juce::MidiMessage& m, double noted = -2)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        take (m, noted);
    }

    /** A pad that is held and played again and again. The places of its hits are known only to the engine. */
    struct Repeat
    {
        int note = 0, key = 60, velocity = 100; ///< in the rack, and for the instrument
        double step = 0.25;                     ///< beats
        double wait = 0;                        ///< samples to the next one, while the song stands
        double last = -1;                       ///< beat of the last hit
        double off = 0;                         ///< samples until it is let go. 0: it is
    };
    /** "hit": for everything else that has to know, with the place in the song, or below 0 if it stands. */
    std::function<void (int note, const juce::MidiMessage&, double seconds)> onRepeat;
    void beginRepeat (int note, int key, int velocity, double step)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        for (auto& r : repeats)
            if (r.step <= 0 || r.note == note)
            {
                r = { note, key, velocity, step, -1, -1, -1 };
                return;
            }
    }
    void endRepeat (int note)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        for (auto& r : repeats)
            if (r.note == note)
                r.step = 0;
    }
    void setCapture (Capture* c)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        capture = c;
    }
    /** Ends all that sounds. */
    void silence()
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        waiting.clear();
        for (auto& r : repeats)
            r.step = 0;
        for (auto& m : sounding.leadingTo ({}))
            take (m);
    }
    /** What ends all that sounds, for whoever takes this out before it can do so itself. */
    std::vector<juce::MidiMessage> ends()
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        return sounding.leadingTo ({});
    }
    /** The synthesizers outside: number and channel. */
    using Outside = std::vector<std::pair<int, int>>;
    void setOutside (MidiOuts* o, Outside to)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        if (outside == to && outs == o)
            return;
        if (outs != nullptr)
            for (auto m : sounding.leadingTo ({}))
                send (m, monotonicMs());
        outs = o;
        outside.swap (to);
    }
    TrackFiller* filler = nullptr;
    const LiveBlock* block = nullptr;
    std::atomic<bool> fromOthers { false };
    std::atomic<int> card[2] { -1, -1 };        ///< channels that are heard
    bool midi = false;
    String track;

private:
    double rate = 0;
    BlockPlace place;
    juce::SpinLock lock;
    struct Waiting { juce::MidiMessage message; double at = 0; bool out = false; double noted = -2; };
    std::vector<Waiting> waiting;
    playing::Held sounding;
    MidiOuts* outs = nullptr;
    Outside outside;
    std::array<Repeat, 16> repeats { []
    {
        std::array<Repeat, 16> none;
        for (auto& r : none)
            r.step = 0;
        return none;
    }() };
    Capture* capture = nullptr;
public:
    std::shared_ptr<TempoNow> tempoNow = std::make_shared<TempoNow>();
private:

    void send (juce::MidiMessage m, double due)
    {
        if (m.getChannel() != 0)
            for (auto& [device, channel] : outside)
            {
                m.setChannel (channel);
                outs->push (device, m, due);
            }
    }

    void take (const juce::MidiMessage& m, double noted = -2)
    {
        const auto now = monotonicMs();
        const bool out = ! outside.empty() && outs != nullptr && m.getChannel() != 0;
        sounding.follow (m);
        if (out)
            send (m, now);
        if (waiting.size() < waiting.capacity())
            waiting.push_back ({ m, now, out, noted });
    }

    /** The hits that fall into this block. They lie on the grid of the song while it runs; otherwise they follow the first one. */
    void repeat (const te::PluginRenderContext& c)
    {
        struct Told { int note; juce::MidiMessage message; double at; };
        std::array<Told, 64> told;
        size_t count = 0;
        if (c.bufferForMidiMessages == nullptr || c.bufferNumSamples <= 0)
            return;
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (! sl.isLocked())
                return;
            const auto perSecond = juce::jmax (1.0, rate);
            const auto map = tempoNow->get();
            const auto start = c.editTime.getStart();
            const auto from = map->beatAt (start.inSeconds()), to = map->beatAt (start.inSeconds() + c.bufferNumSamples / perSecond);
            const auto beatsPerSample = (to - from) / c.bufferNumSamples;
            const auto put = [&] (Repeat& r, bool on, double sample)
            {
                const auto m = on ? juce::MidiMessage::noteOn (1, r.key, (juce::uint8) r.velocity) : juce::MidiMessage::noteOff (1, r.key);
                sounding.follow (m);
                c.bufferForMidiMessages->addMidiMessage (m, sample / perSecond, playedLive());
                if (count < told.size())
                {
                    auto outer = m;
                    outer.setNoteNumber (r.note);
                    told[count++] = { r.note, outer, c.isPlaying ? start.inSeconds() + sample / perSecond : -1.0 };
                }
                if (on && capture != nullptr)
                    ++capture->repeated;
            };
            for (auto& r : repeats)
            {
                if (r.step <= 0 || beatsPerSample <= 0)
                    continue;
                const auto stepSamples = r.step / beatsPerSample;
                if (r.wait < 0)                 // the first one is played like any other note. This counts from there
                {
                    r.wait = stepSamples;
                    r.off = stepSamples / 2;
                    r.last = from;
                }
                if (r.off > 0)
                {
                    if (r.off < c.bufferNumSamples)
                        put (r, false, r.off);
                    r.off = juce::jmax (0.0, r.off - c.bufferNumSamples);
                }
                if (c.isPlaying)
                {
                    for (auto beat = std::ceil (from / r.step - 1.0e-6) * r.step; beat < to - 1.0e-9; beat += r.step)
                    {
                        if (beat - r.last < r.step * 0.3 && beat >= r.last)
                            continue;           // it was pressed just before
                        const auto sample = juce::jlimit (0.0, c.bufferNumSamples - 1.0, (beat - from) / beatsPerSample);
                        put (r, true, sample);
                        r.last = beat;
                        r.off = sample + stepSamples / 2;
                        if (r.off < c.bufferNumSamples)
                            put (r, false, r.off);
                        r.off = juce::jmax (0.0, r.off - c.bufferNumSamples);
                    }
                    r.wait = stepSamples;
                }
                else
                {
                    while (r.wait < c.bufferNumSamples)
                    {
                        put (r, true, r.wait);
                        r.off = r.wait + stepSamples / 2;
                        if (r.off < c.bufferNumSamples)
                            put (r, false, r.off);
                        r.off = juce::jmax (0.0, r.off - c.bufferNumSamples);
                        r.wait += stepSamples;
                    }
                    r.wait -= c.bufferNumSamples;
                }
            }
        }
        for (size_t i = 0; i < count; ++i)
            if (onRepeat)
                onRepeat (told[i].note, told[i].message, told[i].at);
    }
};

/** Behind the clips of a MIDI track, before its instrument: sends its notes to a synthesizer outside too. */
struct MidiOutPlugin : te::Plugin
{
    explicit MidiOutPlugin (te::PluginCreationInfo info) : te::Plugin (info)    {}
    ~MidiOutPlugin() override                                                   { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "MIDI out"; }
    static constexpr const char* xmlTypeName = "torchmidiout";
    String getName() const override                                             { return "MIDI out"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "MIDI out"; }
    void initialise (const te::PluginInitialisationInfo&) override              {}
    void deinitialise() override                                                {}
    bool takesMidiInput() override                                              { return true; }
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.bufferForMidiMessages == nullptr)
            return;
        keepQuiet (c);
        if (c.isRendering || block == nullptr)
            return;
        for (auto& m : *c.bufferForMidiMessages)
            if (m.isNoteOn() && m.getChannel() != 0)
                hardest = juce::jmax (hardest.load(), m.getFloatVelocity());
        const auto began = block->due + 1000.0 * place.next (*block, c.bufferNumSamples) / juce::jmax (1.0, block->rate);
        {
            const juce::SpinLock::ScopedTryLockType sl (showLock);
            if (sl.isLocked() && show != nullptr)
            {
                if (c.bufferForMidiMessages->isAllNotesOff)
                    show->note (track, juce::MidiMessage::allNotesOff (1), began);
                for (auto& m : *c.bufferForMidiMessages)
                    if (m.getChannel() != 0)
                        show->note (track, m, began + 1000.0 * juce::jmax (0.0, m.getTimeStamp() + c.midiBufferOffset));
            }
        }
        const juce::SpinLock::ScopedTryLockType sl (targetsLock);
        if (! sl.isLocked())
            return;
        for (auto& [to, on] : targets)
        {
            if (c.bufferForMidiMessages->isAllNotesOff)
                outs->push (to, juce::MidiMessage::allNotesOff (on), began);
            for (auto& m : *c.bufferForMidiMessages)
            {
                if (m.getChannel() == 0 || m.mpeSourceID == alreadyOut())
                    continue;
                juce::MidiMessage copy (m);
                copy.setChannel (on);
                outs->push (to, copy, began + 1000.0 * juce::jmax (0.0, m.getTimeStamp() + c.midiBufferOffset));
            }
        }
    }
    /** True if they are others than before. */
    bool setTargets (FillPlugin::Outside t)
    {
        const juce::SpinLock::ScopedLockType sl (targetsLock);
        if (t == targets)
            return false;
        targets.swap (t);
        return true;
    }
    FillPlugin::Outside getTargets() const      { return targets; }
    /** Where a pad lies as sound, what its clips say is not played. */
    void setQuiet (Quiet q)
    {
        const juce::SpinLock::ScopedLockType sl (targetsLock);
        quiet.swap (q);
    }
    MidiOuts* outs = nullptr;
    const LiveBlock* block = nullptr;
    std::atomic<bool> recording { false };      ///< then it is played everywhere, because this is what is recorded
    std::atomic<float> hardest { 0 };           ///< the note since somebody looked, 0 to 1

    void setShow (const String& id, ShowSink* s)
    {
        const juce::SpinLock::ScopedLockType sl (showLock);
        track = id;
        show = s;
    }

private:
    BlockPlace place;
    juce::SpinLock targetsLock;
    FillPlugin::Outside targets;
    Quiet quiet;
    void keepQuiet (const te::PluginRenderContext& c)
    {
        if (recording || ! c.isPlaying)
            return;
        const juce::SpinLock::ScopedTryLockType sl (targetsLock);
        if (! sl.isLocked() || quiet.empty())
            return;
        auto& all = *c.bufferForMidiMessages;
        for (int i = all.size(); --i >= 0;)
            if (auto& m = all[i]; m.isNoteOn() && m.mpeSourceID != alreadyOut() && m.mpeSourceID != playedLive())
            {
                const auto at = c.editTime.getStart().inSeconds() + m.getTimeStamp() + c.midiBufferOffset;
                if (std::any_of (quiet.begin(), quiet.end(), [at] (auto& q) { return at >= q.first - 0.0005 && at < q.second - 0.0005; }))
                    all.remove (i);
            }
    }
    juce::SpinLock showLock;
    String track;
    ShowSink* show = nullptr;
};

/** What one remote track sends, collected from several places during a block. */
/** The instrument of a pad: plays one sound. */
struct SamplerPlugin : te::Plugin
{
    explicit SamplerPlugin (te::PluginCreationInfo info) : te::Plugin (info)
    {
        const auto& all = Effect::find (pads::sampler)->knobs;
        for (int i = 0; i < (int) all.size(); ++i)
            if (isAutomatable (i))
                knobs[(size_t) i] = addParam ("p" + String (i), all[(size_t) i].label, { 0.0f, 1.0f });
    }
    /** Not the switches. */
    static bool isAutomatable (int i)           { using namespace SamplerKnob; return i != gate && i != reverse && i != mono && i != SamplerKnob::warp; }
    ~SamplerPlugin() override                                                   { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Sampler"; }
    static constexpr const char* xmlTypeName = "torchsampler";
    String getName() const override                                             { return "Sampler"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Sampler"; }
    void initialise (const te::PluginInitialisationInfo& i) override            { sampler.prepare (i.sampleRate); }
    void deinitialise() override                                                {}
    int getNumOutputChannelsGivenInputs (int n) override                        { return juce::jmax (2, n); }
    bool producesAudioWhenNoAudioInput() override                               { return true; }
    bool takesMidiInput() override                                              { return true; }
    bool isSynth() override                                                     { return true; }
    double getTailLength() const override                                       { return 5; }
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr)
            return;
        follow();
        const auto tempo = tempoNow->get();
        sampler.setTempo (tempo->bpmAt (tempo->beatAt (c.editTime.getStart().inSeconds())), tempoStays == nullptr || *tempoStays);
        int done = 0;
        const auto upTo = [&] (int n)
        {
            if (n > done)
                sampler.render (*c.destBuffer, c.bufferStartSample + done, n - done);
            done = juce::jmax (done, n);
        };
        if (c.bufferForMidiMessages != nullptr)
        {
            if (c.bufferForMidiMessages->isAllNotesOff)
                sampler.cut();
            for (auto& m : *c.bufferForMidiMessages)
            {
                upTo (juce::jlimit (0, juce::jmax (0, c.bufferNumSamples - 1), juce::roundToInt ((m.getTimeStamp() + c.midiBufferOffset) * sampleRate)));
                sampler.handle (m);
            }
        }
        upTo (c.bufferNumSamples);
    }
    /** From the document. "moves": whether a knob stands where its line says, and not where it is there. */
    void apply (const Document& d, const Entity& e, const std::function<bool (int)>& moves)
    {
        const auto at = [] (const Entity& x) { return [&x] (int i) { return x.num (("p" + String (i)).toRawUTF8()); }; };
        auto s = Sampler::Settings::fromKnobs (at (e));
        std::vector<const Entity*> all { &e };
        for (auto* l : d.childrenOfType (e.id, "layer"))
            if ((int) all.size() < Sampler::mostLayers)
                all.push_back (l);
        const bool anySolo = std::any_of (all.begin(), all.end(), [] (auto* l) { return l->flag ("layerSolo"); });
        s.layers = (int) all.size();
        s.play = juce::roundToInt (e.num ("layerPlay"));
        for (size_t i = 0; i < all.size(); ++i)
        {
            auto& l = i == 0 ? static_cast<Sampler::Layer&> (s) : s.more[i - 1];
            if (i > 0)
                l = Sampler::Layer::fromKnobs (at (*all[i]));
            l.tempo = all[i]->num ("loopTempo");
            l.numMarks = 0;
            for (auto& m : pads::tempoMarksOf (all[i]->str ("tempoMarks")))
                l.marks[(size_t) l.numMarks++] = { m.at, m.bpm };
            l.on = ! all[i]->flag ("layerMute") && (! anySolo || all[i]->flag ("layerSolo"));
        }
        sampler.set (s);
        std::array<float, numKnobs> values {};
        for (int i = 0; i < numKnobs; ++i)
        {
            values[(size_t) i] = (float) at (e) (i);
            if (auto* p = knobs[(size_t) i]; p != nullptr && ! moves (i))
                p->setParameter (values[(size_t) i], juce::sendNotificationSync);
            else if (p != nullptr)
                values[(size_t) i] = -1;        // so that the line is looked at
        }
        const juce::SpinLock::ScopedLockType sl (lock);
        base = s;
        seen = values;
    }
    Sampler sampler;
    std::array<String, Sampler::mostLayers> files;      ///< the ones that are loaded
    const std::atomic<bool>* tempoStays = nullptr;
    std::shared_ptr<TempoNow> tempoNow = std::make_shared<TempoNow>();
    static constexpr int numKnobs = SamplerKnob::pan + 1;
    std::array<te::AutomatableParameter*, numKnobs> knobs {};

private:
    juce::SpinLock lock;
    Sampler::Settings base;
    std::array<float, numKnobs> seen {};

    /** On the audio thread: what has moved since the last block. */
    void follow()
    {
        const juce::SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked())
            return;
        bool moved = false;
        for (int i = 0; i < numKnobs; ++i)
            if (auto* p = knobs[(size_t) i])
                if (const auto v = p->getCurrentValue(); std::abs (v - seen[(size_t) i]) > 1.0e-6f)
                {
                    seen[(size_t) i] = v;
                    moved = true;
                }
        if (! moved)
            return;
        // the switches are not among them, and they stay as they are
        const auto& all = Effect::find (pads::sampler)->knobs;
        const auto now = Sampler::Settings::fromKnobs ([&] (int i) { return knobs[(size_t) i] != nullptr ? (double) seen[(size_t) i] : all[(size_t) i].toProportion (all[(size_t) i].initial); });
        auto s = base;
        s.gain = now.gain;          s.semitones = now.semitones;    s.start = now.start;    s.end = now.end;        s.pan = now.pan;
        s.attack = now.attack;      s.decay = now.decay;            s.sustain = now.sustain; s.release = now.release; s.fadeOut = now.fadeOut;
        s.velocity = now.velocity;  s.filter = now.filter;
        base = s;
        sampler.setHere (s);
    }
};

/** What lies on a pad as sound goes around its instrument, which might not let it through: one plugin before it takes it away,
    and the one behind it brings it back, as late as the instrument is. */
struct Carried
{
    juce::AudioBuffer<float> ring { 2, 1 << 17 };
    juce::int64 written = 0;
    std::atomic<int> delay { 0 };
    int quiet = 1 << 20;                        ///< samples since anything was in it
};

struct CarryPlugin : te::Plugin
{
    explicit CarryPlugin (te::PluginCreationInfo info) : te::Plugin (info)      {}
    ~CarryPlugin() override                                                     { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Carry"; }
    static constexpr const char* xmlTypeName = "torchcarry";
    String getName() const override                                             { return "Carry"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Carry"; }
    void initialise (const te::PluginInitialisationInfo&) override              {}
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr || carried == nullptr)
            return;
        auto& r = carried->ring;
        const int size = r.getNumSamples(), n = juce::jmin (c.bufferNumSamples, size / 2);
        const bool nothing = c.destBuffer->getMagnitude (c.bufferStartSample, n) == 0;
        carried->quiet = nothing ? juce::jmin (1 << 20, carried->quiet + n) : 0;
        if (carried->quiet < size)
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto from = juce::jmin (ch, c.destBuffer->getNumChannels() - 1);
                const int at = (int) (carried->written % size), one = juce::jmin (n, size - at);
                r.copyFrom (ch, at, *c.destBuffer, from, c.bufferStartSample, one);
                if (one < n)
                    r.copyFrom (ch, 0, *c.destBuffer, from, c.bufferStartSample + one, n - one);
            }
        carried->written += n;
        c.destBuffer->clear (c.bufferStartSample, n);
    }
    std::shared_ptr<Carried> carried;
};

struct CatchPlugin : te::Plugin
{
    explicit CatchPlugin (te::PluginCreationInfo info) : te::Plugin (info)      {}
    ~CatchPlugin() override                                                     { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Catch"; }
    static constexpr const char* xmlTypeName = "torchcatch";
    String getName() const override                                             { return "Catch"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Catch"; }
    void initialise (const te::PluginInitialisationInfo&) override              {}
    void deinitialise() override                                                {}
    int getNumOutputChannelsGivenInputs (int n) override                        { return juce::jmax (2, n); }
    bool producesAudioWhenNoAudioInput() override                               { return true; }
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr || carried == nullptr)
            return;
        auto& out = *c.destBuffer;
        const int channels = juce::jmin (2, out.getNumChannels());
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (sl.isLocked() && capture != nullptr && c.isPlaying && ! c.isRendering && channels > 0)
            {
                if (! capture->begun)
                {
                    capture->first = c.editTime.getStart().inSeconds();
                    capture->begun = true;
                }
                const float* in[2] { out.getReadPointer (0, c.bufferStartSample), out.getReadPointer (channels - 1, c.bufferStartSample) };
                if (capture->writer->write (in, c.bufferNumSamples))
                    capture->samples += c.bufferNumSamples;
                capture->look (in, c.bufferNumSamples, c.editTime.getStart().inSeconds());
                capture->peak = juce::jmax (capture->peak, out.getMagnitude (c.bufferStartSample, c.bufferNumSamples));
            }
        }
        auto& r = carried->ring;
        const int size = r.getNumSamples(), n = juce::jmin (c.bufferNumSamples, size / 2), late = juce::jlimit (0, size / 2 - 1, carried->delay.load());
        if (carried->quiet > late + n || carried->written < n + late)
            return;
        const int at = (int) ((carried->written - n - late) % size), one = juce::jmin (n, size - at);
        for (int ch = 0; ch < channels; ++ch)
        {
            out.addFrom (ch, c.bufferStartSample, r, ch, at, one);
            if (one < n)
                out.addFrom (ch, c.bufferStartSample + one, r, ch, 0, n - one);
        }
    }
    void setCapture (Capture* c)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        capture = c;
    }
    std::shared_ptr<Carried> carried;

private:
    juce::SpinLock lock;
    Capture* capture = nullptr;
};

struct StreamMix
{
    String remote;
    juce::SpinLock lock;                        // tracks are played on several threads
    juce::AudioBuffer<float> audio { 2, 8192 };
    void add (const juce::AudioBuffer<float>& b, int from, int at, int n, float gain)
    {
        n = juce::jmin (n, audio.getNumSamples() - at);
        if (n <= 0 || b.getNumChannels() == 0)
            return;
        const juce::SpinLock::ScopedLockType sl (lock);
        for (int c = 0; c < 2; ++c)
            audio.addFrom (c, at, b, juce::jmin (c, b.getNumChannels() - 1), from, n, gain);
    }
};

/** At the very end of a track or the master: hands over to the streams what comes out there, and can keep it from being heard here. */
struct TapPlugin : te::Plugin
{
    explicit TapPlugin (te::PluginCreationInfo info) : te::Plugin (info)        {}
    ~TapPlugin() override                                                       { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Tap"; }
    static constexpr const char* xmlTypeName = "torchtap";
    String getName() const override                                             { return "Tap"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Tap"; }
    void initialise (const te::PluginInitialisationInfo&) override              { now = silent ? 0.0f : 1.0f; }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.isRendering || c.destBuffer == nullptr || block == nullptr)
            return;
        const auto at = place.next (*block, c.bufferNumSamples);
        {
            const juce::SpinLock::ScopedTryLockType sl (lock);
            if (sl.isLocked() && open)
                for (auto& m : into)
                    m->add (*c.destBuffer, c.bufferStartSample, at, c.bufferNumSamples, fader != nullptr ? juce::Decibels::decibelsToGain (fader->getVolumeDb()) : 1.0f);
        }
        const auto to = silent ? 0.0f : 1.0f;
        if (now < 1 || to < 1)
            c.destBuffer->applyGainRamp (c.bufferStartSample, c.bufferNumSamples, now, to);
        now = to;
    }
    void set (std::vector<std::shared_ptr<StreamMix>> m)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        into.swap (m);
    }
    const LiveBlock* block = nullptr;
    te::VolumeAndPanPlugin* fader = nullptr;    ///< the one that comes after it: only on the master
    std::atomic<bool> silent { false }, open { true };      ///< not open: the track is muted

private:
    BlockPlace place;
    juce::SpinLock lock;
    std::vector<std::shared_ptr<StreamMix>> into;
    float now = 1;
};

/** The meter at the end of a track, in place of the engine's own one, which measures either the peak or the RMS level. */
struct MeterPlugin : te::Plugin
{
    explicit MeterPlugin (te::PluginCreationInfo info) : te::Plugin (info)      {}
    ~MeterPlugin() override                                                     { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Meter"; }
    static constexpr const char* xmlTypeName = "torchmeter";
    String getName() const override                                             { return "Meter"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Meter"; }
    int getNumOutputChannelsGivenInputs (int n) override                        { return juce::jmin (n, 2); }
    bool canBeDisabled() override                                               { return false; }
    void initialise (const te::PluginInitialisationInfo&) override              { peak = 0; loudness.reset(); }
    void deinitialise() override                                                { peak = 0; loudness.reset(); }
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr)
            return;
        const auto channels = juce::jmin (2, c.destBuffer->getNumChannels());
        for (int i = 0; i < channels; ++i)
            if (const auto loud = c.destBuffer->getMagnitude (i, c.bufferStartSample, c.bufferNumSamples); loud > peak)
                peak = loud;
        loudness.add (c.destBuffer->getArrayOfReadPointers(), channels, c.bufferStartSample, c.bufferNumSamples, sampleRate);
    }
    std::atomic<float> peak { 0 };              ///< the loudest since somebody read it
    Loudness loudness;
};

/** The equaliser of one clip. */
struct ClipEqPlugin : te::Plugin
{
    explicit ClipEqPlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~ClipEqPlugin() override                                                    { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Clip EQ"; }
    static constexpr const char* xmlTypeName = "torchclipeq";
    String getName() const override                                             { return "Clip EQ"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Clip EQ"; }
    void initialise (const te::PluginInitialisationInfo& i) override            { eq.prepare (i.sampleRate); }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer != nullptr)
            eq.process (*c.destBuffer, c.bufferStartSample, c.bufferNumSamples);
    }
    ClipEqualiser eq;
};

/** Fades with a curve or a centre of their own. */
/** One channel of a clip takes the place of the other. */
static void takeSide (juce::AudioBuffer<float>& b, int from, int count, int side)
{
    if (side > 0 && b.getNumChannels() > 1 && count > 0)
        b.copyFrom (2 - side, from, b, side - 1, from, count);
}

struct ClipFadePlugin : te::Plugin
{
    explicit ClipFadePlugin (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~ClipFadePlugin() override                                                  { notifyListenersOfDeletion(); }
    static const char* getPluginName()                                          { return "Clip fade"; }
    static constexpr const char* xmlTypeName = "torchclipfade";
    String getName() const override                                             { return "Clip fade"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Clip fade"; }
    void initialise (const te::PluginInitialisationInfo& i) override            { rate = i.sampleRate; }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr)
            return;
        takeSide (*c.destBuffer, c.bufferStartSample, c.bufferNumSamples, clip.side);
        if (! clip.shapedIn() && ! clip.shapedOut())
            return;                 // the engine does the fades
        const auto start = c.editTime.getStart().inSeconds();
        if (const auto end = start + c.bufferNumSamples / rate; start > clip.start + clip.fadeIn && end < clip.start + clip.length - clip.fadeOut)
            return;
        for (int i = 0; i < c.bufferNumSamples; ++i)
        {
            const auto g = (float) clip.fadedAt (start + i / rate);
            for (int ch = 0; ch < c.destBuffer->getNumChannels(); ++ch)
                c.destBuffer->getWritePointer (ch)[c.bufferStartSample + i] *= g;
        }
    }
    ClipData clip;              ///< set before it plays, and then it stays: another fade is another clip for the engine

private:
    double rate = 44100;
};

/** Gain, equaliser and fades of the clips of a track, where an ARA plugin plays them. */
struct AraFader : te::Plugin
{
    explicit AraFader (te::PluginCreationInfo info) : te::Plugin (info) {}
    ~AraFader() override                                                        { notifyListenersOfDeletion(); }

    static const char* getPluginName()                                          { return "Clip gain"; }
    static constexpr const char* xmlTypeName = "torchclipgain";
    String getName() const override                                             { return "Clip gain"; }
    String getPluginType() override                                             { return xmlTypeName; }
    String getSelectableDescription() override                                  { return "Clip gain"; }
    void initialise (const te::PluginInitialisationInfo& i) override            { rate = i.sampleRate; }
    void deinitialise() override                                                {}
    void applyToBuffer (const te::PluginRenderContext& c) override
    {
        if (c.destBuffer == nullptr || ! c.isPlaying)
            return;
        std::shared_ptr<const std::vector<Piece>> now;
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            now = pieces;
        }
        const auto start = c.editTime.getStart().inSeconds() - late;
        const auto end = start + c.bufferNumSamples / rate;
        for (auto& p : *now)
        {
            if (p.start >= end || p.end <= start || (p.gain == 1.0f && p.fadeIn <= 0 && p.fadeOut <= 0 && p.eq == nullptr && p.side == 0))
                continue;
            const auto from = juce::jmax (0, (int) std::ceil ((p.start - start) * rate));
            const auto to = juce::jmin (c.bufferNumSamples, (int) std::ceil ((p.end - start) * rate));
            if (p.eq != nullptr && p.eq->sampleRate() != rate)
                p.eq->prepare (rate);
            if (p.eq != nullptr && to > from)
                p.eq->process (*c.destBuffer, c.bufferStartSample + from, to - from);
            takeSide (*c.destBuffer, c.bufferStartSample + from, to - from, p.side);
            for (int i = from; i < to; ++i)
            {
                const auto t = start + i / rate;
                auto g = (double) p.gain;
                if (p.fadeIn > 0)   g *= fades::gainAt ((t - p.start) / p.fadeIn, p.curveIn, p.centreIn);
                if (p.fadeOut > 0)  g *= fades::gainAt ((p.end - t) / p.fadeOut, p.curveOut, p.centreOut);
                for (int ch = 0; ch < c.destBuffer->getNumChannels(); ++ch)
                    c.destBuffer->getWritePointer (ch)[c.bufferStartSample + i] *= (float) g;
            }
        }
    }

    struct Piece { double start, end; float gain; double fadeIn, fadeOut; std::shared_ptr<ClipEqualiser> eq; int curveIn = 0, curveOut = 0; double centreIn = 0.5, centreOut = 0.5; int side = 0; };
    void set (std::vector<Piece> p)
    {
        auto next = std::make_shared<const std::vector<Piece>> (std::move (p));
        const juce::SpinLock::ScopedLockType sl (lock);
        std::swap (pieces, next);
    }
    std::atomic<double> late { 0 };         ///< seconds that the plugin before it takes to answer

private:
    juce::SpinLock lock;
    std::shared_ptr<const std::vector<Piece>> pieces = std::make_shared<const std::vector<Piece>>();
    double rate = 44100;
};

/** Hears one input: a machine that leads, a keyboard or a controller. */
struct ClockEar : te::PhysicalMidiInputDevice::Listener
{
    ClockEar (ExternalClock& c, ExternalClock& s, int n, std::function<void (const juce::MidiMessage&)> f) : clock (c), starter (s), number (n), onNote (std::move (f)) {}
    void handleIncomingMidiMessage (const juce::MidiMessage& m) override
    {
        const auto now = monotonicMs();
        if (leads)
            clock.feed (number, m, now);
        if (starts)
            starter.feed (number, m, now);
        if (m.getChannel() == 0 || ! MidiRules::lets (passes, m))
            return;
        {
            const juce::ScopedLock sl (lock);
            held.follow (m);
        }
        onNote (m);
    }
    /** What is held and may not come in any more is let go. */
    void setPasses (int now)
    {
        if (passes.exchange (now) == now)
            return;
        std::vector<juce::MidiMessage> ends;
        {
            const juce::ScopedLock sl (lock);
            for (auto& m : held.leadingTo ({}))
                if (! MidiRules::lets (now, m))
                {
                    held.follow (m);
                    ends.push_back (m);
                }
        }
        for (auto& m : ends)
            onNote (m);
    }
    std::atomic<bool> leads { false }, starts { false };
    std::atomic<te::PhysicalMidiInputDevice*> device { nullptr };        ///< null: it is not there now
    ExternalClock& clock;
    ExternalClock& starter;
    const int number;
    const std::function<void (const juce::MidiMessage&)> onNote;
private:
    std::atomic<int> passes { MidiRules::everything };
    juce::CriticalSection lock;
    playing::Held held;
};

struct MidiEar : te::PhysicalMidiInputDevice::Listener, private juce::AsyncUpdater
{
    explicit MidiEar (EngineBridge& b) : owner (b) {}
    ~MidiEar() override         { cancelPendingUpdate(); }

    void handleIncomingMidiMessage (const juce::MidiMessage& m) override
    {
        if (! ControlMap::sourceOf (m))
            return;
        {
            const juce::ScopedLock sl (lock);
            // a fader sends more than anybody can look at: only the newest place counts
            if (m.isController() && ! waiting.empty() && waiting.back().isController() && waiting.back().getChannel() == m.getChannel()
                && waiting.back().getControllerNumber() == m.getControllerNumber() && (waiting.back().getControllerValue() < 64) == (m.getControllerValue() < 64))
                waiting.back() = m;
            else if (waiting.size() < 1000)
                waiting.push_back (m);
        }
        triggerAsyncUpdate();
    }

private:
    EngineBridge& owner;
    juce::CriticalSection lock;
    std::vector<juce::MidiMessage> waiting;

    void handleAsyncUpdate() override
    {
        std::vector<juce::MidiMessage> now;
        {
            const juce::ScopedLock sl (lock);
            now.swap (waiting);
        }
        for (auto& m : now)
            if (owner.onMidi)
                owner.onMidi (m);
    }
};

struct EngineBridge::Impl : private te::AbletonLink::Listener, private te::TransportControl::Listener, private juce::ChangeListener
{
    Impl (EngineBridge& b, std::function<juce::File (const String&)> f, bool openDevice, const PluginLibrary* l)
        : owner (b), fileFor (std::move (f)), library (l),
          engine (openDevice ? "Torch" : "Torch background", nullptr, std::make_unique<Behaviour> (openDevice)), deviceOpen (openDevice && openTheDevice()),
          edit (te::Edit::createEdit ({ engine, te::createEmptyEdit (engine), te::ProjectItemID::createNewID (0) }))
    {
        for (auto* t : te::getAudioTracks (*edit))
            edit->deleteTrack (t);
        edit->getMasterVolumePlugin()->setVolumeDb (0.0f);
        edit->getAbletonLink().addListener (this);
        edit->getTransport().addListener (this);
        edit->setCountInMode (te::Edit::CountIn::none);
        edit->clickTrackEnabled = false;            // it has its own, with more to choose from
        engine.getPluginManager().createBuiltInType<ClickPlugin>();
        engine.getPluginManager().createBuiltInType<AraFader>();
        engine.getPluginManager().createBuiltInType<PhasePlugin>();
        engine.getPluginManager().createBuiltInType<ClipEqPlugin>();
        engine.getPluginManager().createBuiltInType<FillPlugin>();
        engine.getPluginManager().createBuiltInType<MidiOutPlugin>();
        engine.getPluginManager().createBuiltInType<TapPlugin>();
        engine.getPluginManager().createBuiltInType<MeterPlugin>();
        engine.getPluginManager().createBuiltInType<SamplerPlugin>();
        engine.getPluginManager().createBuiltInType<CarryPlugin>();
        engine.getPluginManager().createBuiltInType<CatchPlugin>();
        engine.getPluginManager().createBuiltInType<ClipFadePlugin>();
        juce::ValueTree v (te::IDs::PLUGIN);
        v.setProperty (te::IDs::type, ClickPlugin::xmlTypeName, nullptr);
        clickPlugin = edit->getPluginCache().createNewPlugin (v);
        static_cast<ClickPlugin&> (*clickPlugin).tempoNow = tempoNow;
        static_cast<ClickPlugin&> (*clickPlugin).onBlock = [this] (double t, double length, bool on) { ahead.setPlace ({ t, on }, length); };
        static_cast<ClickPlugin&> (*clickPlugin).onSong = [this] (auto& map, double t, double length, bool on, int samples) { leadOthers (map, t, length, on, samples); };
        edit->getMasterPluginList().insertPlugin (clickPlugin, -1, nullptr);
        ahead.onBlock = [this] (auto in, int n, int samples, double r, double early) { blockBegins (in, n, samples, r, early); };
        ahead.onBlockDone = [this] (auto out, int n, int samples, double r) { blockEnds (out, n, samples, r); };
        ahead.ready();
        applyAhead();
        if (openDevice)
        {
            engine.getDeviceManager().addChangeListener (this);
            hearMidi();
        }
    }

    bool openTheDevice()
    {
        auto& dm = engine.getDeviceManager();
        ahead.addDeviceTypes (dm.deviceManager);
        dm.initialise (te::DeviceManager::defaultNumChannelsToOpen, te::DeviceManager::defaultNumChannelsToOpen);
        dm.setCpuLimitBeforeMuting (1000);      // it would answer to one late block with a long silence
        return true;
    }

    /** Who plays an instrument, sings, or shares the beat with another program has to be heard at once. */
    void applyAhead()       
    {
        ahead.setHalf (half);
        ahead.setStock (! half && (live || ! inputs.empty() || ! filled.empty() || std::any_of (streams.begin(), streams.end(), [] (auto& s) { return s.second.urgent; }) || edit->getAbletonLink().isEnabled()) ? 0.0 : stockWanted);
    }
    bool half = false;
    static constexpr double stockWanted = 0.15;

    /** Also for a keyboard that is plugged in later. */
    void hearMidi()
    {
        for (int i = 0; i < engine.getDeviceManager().getNumMidiOutDevices(); ++i)
            if (auto* o = engine.getDeviceManager().getMidiOutDevice (i); o->isEnabled())
                o->setEnabled (false);          // Windows lets only one open it, and that is MidiOuts
        for (auto& [id, ear] : clockEars)
            ear->device = nullptr;
        for (auto& m : engine.getDeviceManager().getMidiInDevices())
        {
            if (! m->isEnabled())
                m->setEnabled (true);
            if (auto* p = dynamic_cast<te::PhysicalMidiInputDevice*> (m.get()))
            {
                auto& c = clockEars[p->getDeviceID()];
                if (c == nullptr)
                    c = std::make_unique<ClockEar> (external, starter, (int) clockEars.size(), [this, &mine = c, id = p->getDeviceID()] (const juce::MidiMessage& m)
                    {
                        // the driver tells the time of the computer; the engine adds the same to what it records
                        const auto at = m.getTimeStamp() == 0 || ! engine.getEngineBehaviour().isMidiDriverUsedForIncommingMessageTiming() ? juce::Time::getMillisecondCounterHiRes() * 0.001 : m.getTimeStamp();
                        auto* const from = mine->device.load();         // the same device can come back as another object
                        notePlayed (id, m.withTimeStamp (at + (from != nullptr ? from->getAdjustSecs() : 0.0)));
                        ear.handleIncomingMidiMessage (m);
                    });
                c->device = p;
                p->addListener (c.get());
            }
        }
    }
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { hearMidi(); applyMidiRules(); }

    //==============================================================================
    std::map<String, MidiRules> inRules, outRules;
    bool anyLeads = false;                      ///< every input may lead, not only the one with SYNC
    struct Led
    {
        String id;
        int device = -1;
        double offset = 0;
        ClockOut clock;
    };
    juce::SpinLock ledLock;
    std::vector<Led> led;                       ///< machines that follow the song
    BlockPlace ledPlace;

    void applyMidiRules()
    {
        for (auto& [id, ear] : clockEars)
        {
            const auto r = inRules.find (id);
            auto rules = r != inRules.end() ? r->second : MidiRules();
            rules.sync = rules.sync || anyLeads;
            rules.start = rules.start || anyLeads;
            if (ear->leads.exchange (rules.sync) != rules.sync)
                external.reset();
            if (ear->starts.exchange (rules.start) != rules.start)
                starter.reset();
            ear->setPasses (rules.passes);
        }

        std::map<String, int> passes;
        std::vector<Led> now;
        for (auto& [id, r] : outRules)
        {
            passes[id] = r.passes;
            if (r.sync || r.start)
                if (const int device = midiOuts.open (id); device >= 0)
                {
                    now.push_back ({ id, device, r.offset, {} });
                    now.back().clock.sendsClock = r.sync;
                    now.back().clock.sendsStart = r.start;
                }
        }
        midiOuts.setPasses (std::move (passes));
        const juce::SpinLock::ScopedLockType sl (ledLock);
        for (auto& was : led)
        {
            const auto still = std::find_if (now.begin(), now.end(), [&] (auto& l) { return l.id == was.id; });
            if (still != now.end() && still->clock.sendsStart == was.clock.sendsStart)
            {
                const bool clock = still->clock.sendsClock;
                still->clock = was.clock;
                still->clock.sendsClock = clock;
            }
            else
                was.clock.stop (monotonicMs(), [&] (auto& m, double due) { midiOuts.push (was.device, m, due); });
        }
        led.swap (now);
    }

    static constexpr double notPlaying = -1.0e15;
    std::atomic<double> songAhead { notPlaying };       ///< ms: the place in the song that is heard, less monotonicMs()

    /** On the audio thread. */
    void leadOthers (const TempoMap& map, double seconds, double length, bool playing, int samples)
    {
        const auto due = liveBlock.due + 1000.0 * ledPlace.next (liveBlock, samples) / juce::jmax (1.0, liveBlock.rate);
        songAhead = playing ? seconds * 1000 - due : notPlaying;
        const juce::SpinLock::ScopedTryLockType sl (ledLock);
        if (sl.isLocked())
            for (auto& l : led)
            {
                l.clock.bar = barBeats;
                l.clock.until = loopEnd;
                l.clock.room = due - monotonicMs() - 1;
                l.clock.block (map, seconds, length, playing, due, l.offset, [&] (auto& m, double when) { midiOuts.push (l.device, m, when); });
            }
    }
    std::atomic<double> barBeats { 4 }, loopEnd { 1.0e12 };         ///< for the machines that follow: beats, seconds

    ~Impl() override
    {
        dropCaptures();
        engine.getDeviceManager().removeChangeListener (this);
        for (auto& m : engine.getDeviceManager().getMidiInDevices())
            if (auto* p = dynamic_cast<te::PhysicalMidiInputDevice*> (m.get()))
            {
                if (auto c = clockEars.find (p->getDeviceID()); c != clockEars.end())
                    p->removeListener (c->second.get());
            }
        edit->getAbletonLink().removeListener (this);
        edit->getTransport().stop (true, true);
        edit->getTransport().removeListener (this);
        for (auto& [id, t] : tracks)
            t.meter = nullptr;
        masterMeter = nullptr;
        clickPlugin = nullptr;
        for (auto& [id, t] : tracks)
            for (auto& i : t.inserts)
                retire (i);
        clips.clear();
        tracks.clear();
        edit.reset();
        engine.getDeviceManager().deviceManager.closeAudioDevice();     // it asks for blocks to the end, and what they are made of goes before the engine does
    }

    EngineBridge& owner;
    MidiEar ear { owner };
    ExternalClock external, starter;
    std::map<String, std::unique_ptr<ClockEar>> clockEars;      ///< by input
    std::function<juce::File (const String&)> fileFor;
    const PluginLibrary* library;
    /** ARA plugins that were taken out. The engine deletes a plugin when it likes, at the latest together
        with itself, and what the plugin knows of the song has to outlive it. */
    struct Retired
    {
        std::unique_ptr<AraTrack> ara;
        te::SafeSelectable<te::Plugin> plugin;
        bool leaving = false;
    };
    std::vector<std::shared_ptr<Retired>> retired;
    Ahead ahead;
    bool live = false;                          ///< see setLive()
    te::Engine engine;
    const bool deviceOpen;
    std::unique_ptr<te::Edit> edit;

    struct ClipEntry
    {
        ClipData data;
        te::Clip::Ptr clip;
    };
    /** Notices which knobs are being held in a plugin's window. */
    struct Hands : juce::AudioProcessorParameter::Listener
    {
        explicit Hands (juce::AudioPluginInstance& p) : plugin (p)      { for (auto* x : plugin.getParameters()) x->addListener (this); }
        ~Hands() override                                               { for (auto* x : plugin.getParameters()) x->removeListener (this); }
        void parameterValueChanged (int, float) override                {}
        void parameterGestureChanged (int index, bool starts) override
        {
            const juce::ScopedLock sl (lock);
            if (starts)     held.insert (index);
            else            held.erase (index);
        }
        std::set<int> get() const                                       { const juce::ScopedLock sl (lock); return held; }

        juce::AudioPluginInstance& plugin;
        juce::CriticalSection lock;
        std::set<int> held;
    };
    struct InsertEntry
    {
        Entity data;
        te::Plugin::Ptr plugin;             ///< nullptr: this computer does not have it

        // plugins only
        juce::AudioPluginInstance* instance = nullptr;
        std::unique_ptr<AraTrack> ara;      ///< if it reads the clips itself
        te::Plugin::Ptr fader;              ///< then clip gain and fades come after it

        void saveTo (juce::MemoryBlock& m) const
        {
            m.reset();
            if (ara != nullptr)     m = ara->getState();
            else                    instance->getStateInformation (m);
        }
        void load (const juce::MemoryBlock& m)
        {
            const auto plain = AraTrack::pluginPart (m);
            if (ara != nullptr)     ara->setState (m);
            else                    instance->setStateInformation (plain.getData(), (int) plain.getSize());
        }
        /** Everything in a state except the knobs. */
        String restOf (const juce::MemoryBlock& m, bool* isReadable = nullptr) const
        {
            if (ara == nullptr)
                return stateWithoutKnobs (m, isReadable);
            juce::MemoryBlock clips;
            const auto plain = AraTrack::pluginPart (m, &clips);
            return stateWithoutKnobs (plain, isReadable) + juce::SHA256 (clips).toHexString();
        }
        PluginData applied;
        std::unique_ptr<Hands> hands;
        double lookedAt = -1;               ///< beat at the last look at the state
        juce::MemoryBlock pristine;         ///< the state it starts with
        std::map<String, float> untouched;  ///< and its knobs then. A state does not always hold all of them
        std::map<String, float> known;      ///< every knob, as last seen or set here
        String knownRest;                   ///< everything in the state except the knobs
        juce::MemoryBlock lastState;
        double createdAt = 0;
        double setAt = 0;                   ///< when the document last changed it
        bool readable = false;              ///< its state shows which parts of it are knobs
    };
    struct SendEntry
    {
        te::Plugin::Ptr plugin;
        bool pre = false;
        bool on = true;
        int bus = 0;
        te::AuxSendPlugin& get() const          { return static_cast<te::AuxSendPlugin&> (*plugin); }
    };
    struct TrackEntry
    {
        te::AudioTrack::Ptr track;          ///< nullptr: this is the master
        std::vector<InsertEntry> inserts;
        std::map<String, SendEntry> sends;
        te::Plugin::Ptr arrivals;           ///< on buses: where the sends come out
        int bus = 0;
        te::Plugin::Ptr phase;
        te::Plugin::Ptr fill;               ///< while something comes from outside: before all the others
        te::Plugin::Ptr midiOut;            ///< a synthesizer outside
        te::Plugin::Ptr synth;              ///< the simple built-in one, when a MIDI track has neither an instrument nor one outside
        te::Plugin::Ptr tap;                ///< at the very end, while it feeds a stream
        te::Plugin::Ptr meter;
        te::Plugin::Ptr carry, caught;      ///< on pads: before and behind the instrument
    };
    std::map<String, TrackEntry> tracks;
    std::map<String, ClipEntry> clips;
    std::set<String> midiTracks;            ///< whose notes may have to be ended
    std::set<String> solo;
    routing::Graph graph;
    std::set<String> muted;                 ///< in the project, also because of a folder around them
    std::set<String> mutedItself;
    std::map<String, String> outputs;       ///< as the engine has them
    std::map<String, String> straight;      ///< track -> output of the sound card
    double end = 1.0e9;                     ///< no clips after this
    bool rendering = false;                 ///< then everything goes where the project says
    te::Plugin::Ptr masterMeter, clickPlugin;
    ClickSettings click;
    bool clickOn = false;
    double bar = 4, unit = 4;           // as in 7/8

    void applyClick()
    {
        auto& c = static_cast<ClickPlugin&> (*clickPlugin);
        tempoNow->set (tempo);
        c.metronome.set (click, bar, unit, clickOn && only.empty());
    }

    /** The engine counts the blocks of its playhead and those of the inputs separately. When it was set up between two of them, the
        playhead is one ahead, and everything recorded would lie one block too early. */
    void alignInputs()
    {
        auto& t = edit->getTransport();
        t.ensureContextAllocated();
        auto& dm = engine.getDeviceManager();
        const juce::ScopedLock l (dm.deviceManager.getAudioCallbackLock());         // now both have finished the same block
        auto* c = t.getCurrentPlaybackContext();
        auto* head = c != nullptr ? c->getNodePlayHead() : nullptr;
        const auto rate = c != nullptr ? c->getSampleRate() : 0.0;
        if (head == nullptr || rate <= 0)
            return;
        const auto now = dm.getCurrentStreamTime();
        if (std::abs ((double) head->getReferenceSampleRange().getEnd() - now * rate) > 1.5)
            c->resyncToGlobalStreamTime ({ now - dm.getBlockSize() / rate, now }, rate);
    }

    /** The engine can roll in from 4 or 8 beats before, and half a beat more. What it counts is said by the metre of its own
        project, which nothing else uses. */
    void setCountIn (double beat, double beats)
    {
        auto& c = static_cast<ClickPlugin&> (*clickPlugin);
        const bool on = beats > 0;
        c.countFrom = on ? beat - beats : -1.0e9;
        c.countTo = on ? beat : -1.0e9;
        const int whole = on ? (int) std::ceil (beats - 1.0e-6) : 4;
        if (auto* sig = edit->tempoSequence.getTimeSig (0); sig != nullptr && sig->numerator != whole)
            sig->numerator = whole;
        edit->setCountInMode (on ? te::Edit::CountIn::oneBar : te::Edit::CountIn::none);
    }
    int lastBus = 0;
    TempoMap tempo;

    te::PluginList& listOf (const TrackEntry& t)            { return t.track != nullptr ? t.track->pluginList : edit->getMasterPluginList(); }
    te::VolumeAndPanPlugin* volumeOf (const TrackEntry& t)  { return t.track != nullptr ? t.track->getVolumePlugin() : edit->getMasterVolumePlugin().get(); }

    /** Marks this thread as one that reads audio, until the result is destroyed. See Behaviour. */
    std::shared_ptr<void> readingAudio()
    {
        auto& r = static_cast<Behaviour&> (engine.getEngineBehaviour()).rendering;
        r = true;
        return { nullptr, [&r] (void*) { r = false; } };
    }

    static ClipData describe (const Document& d, const Entity& c, const String& track)
    {
        const auto span = edits::spanOf (d, c);
        ClipData x;
        x.track = track;
        x.name = c.str ("name");
        x.start = span.start;
        x.length = span.length();
        x.muted = c.flag ("muted");

        if (c.type == "audio")
        {
            const auto sound = warp::soundOf (d, c);
            const auto from = c.num ("offset"), to = from + c.num ("length");
            x.file = sound.file;
            x.offset = sound.offset;
            x.side = juce::roundToInt (c.num ("side"));
            x.gain = c.num ("gain");
            x.eq = c.str ("eq");
            x.fadeIn = warp::secondsAt (d, c, from + c.num ("fadeIn")) - span.start;
            x.fadeOut = span.end - warp::secondsAt (d, c, to - c.num ("fadeOut"));
            if (x.fadeIn > 0)
            {
                x.curveIn = juce::roundToInt (c.num ("curveIn"));
                x.centreIn = c.num ("centreIn");
            }
            if (x.fadeOut > 0)
            {
                x.curveOut = juce::roundToInt (c.num ("curveOut"));
                x.centreOut = c.num ("centreOut");
            }
        }
        else
        {
            for (auto* n : d.childrenOfType (c.id, "cc"))
                x.controls.push_back ({ n->str ("key"), n->num ("start"), n->num ("value") });
            for (auto* n : d.childrenOfType (c.id, "note"))
                x.notes.push_back ({ juce::roundToInt (n->num ("pitch")), juce::roundToInt (n->num ("velocity")),
                                     n->num ("start"), n->num ("length") });
        }
        return x;
    }

    /** The notes of the rack that a pad plays, and as what: also those of the pads that play on its instrument. */
    static std::map<int, int> keysOf (const Document& d, const Entity& pad)
    {
        if (pads::hostOf (d, pad.id) != nullptr)
            return {};
        std::map<int, int> out { { pads::noteOf (pad), juce::roundToInt (pad.num ("padKey")) } };
        for (auto* p : pads::linkedTo (d, pad.id))
            if (! p->flag ("mute") && ! p->flag ("inactive"))
                out.emplace (pads::noteOf (*p), juce::roundToInt (p->num ("padKey")));
        return out;
    }

    /** What a clip of a rack holds for one of its pads. */
    static ClipData forPad (const Document& d, const Entity& c, const Entity& rack, const Entity& pad)
    {
        auto x = describe (d, c, pad.id);
        x.rack = rack.id;
        const auto keys = keysOf (d, pad);
        std::set<int> cutBy;
        for (auto* other : pads::chokedBy (d, pad))
        {
            cutBy.insert (pads::noteOf (*other));
            for (auto* linked : pads::linkedTo (d, other->id))
                cutBy.insert (pads::noteOf (*linked));
        }
        std::vector<NoteData> mine;
        for (auto& n : x.notes)
            if (const auto k = keys.find (n.pitch); k != keys.end())
            {
                mine.push_back (n);
                mine.back().pitch = k->second;
            }
        for (auto& n : x.notes)
            if (cutBy.count (n.pitch) != 0 && std::none_of (mine.begin(), mine.end(), [&] (auto& m) { return std::abs (m.start - n.start) < 0.001; }))
            {
                x.controls.push_back ({ "120", n.start, 0 });
                // and what it still held goes with it, for instruments that do not know this message
                for (auto& m : mine)
                    if (m.start < n.start && m.start + m.length > n.start)
                        m.length = n.start - m.start;
            }
        x.notes = std::move (mine);
        return x;
    }

    /** The filter comes with the first change that can be heard, and then it stays: taking it out would interrupt the sound. */
    void applyEq (te::Clip& clip, const String& text)
    {
        auto* list = clip.getPluginList();
        if (list == nullptr)
            return;
        const auto wanted = ClipEq::read (text);
        auto* have = list->findFirstPluginOfType<ClipEqPlugin>();
        if (have == nullptr)
        {
            if (wanted.doesNothing())
                return;
            auto made = edit->getPluginCache().createNewPlugin (ClipEqPlugin::xmlTypeName, {});
            have = static_cast<ClipEqPlugin*> (made.get());
            have->eq.set (wanted);
            list->insertPlugin (made, 0, nullptr);
        }
        have->eq.set (wanted);
    }

    te::Clip::Ptr create (te::AudioTrack& t, const ClipData& c)
    {
        if (c.file.isNotEmpty())
        {
            const auto file = fileFor (c.file);
            if (! file.existsAsFile())
                return {};      // still on its way; sync() runs again when it is here

            auto clip = t.insertWaveClip (c.name, file, { rangeOf (c), te::TimeDuration::fromSeconds (c.offset) }, false);
            if (clip == nullptr)
                return {};
            clip->setUsesProxy (false);
            clip->setAutoTempo (false);
            clip->setGainDB ((float) c.gain);
            const bool shaped = c.shapedIn() || c.shapedOut();
            clip->setFadeIn (te::TimeDuration::fromSeconds (shaped ? 0 : c.fadeIn));
            clip->setFadeOut (te::TimeDuration::fromSeconds (shaped ? 0 : c.fadeOut));
            applyEq (*clip, c.eq);
            if (auto* list = clip->getPluginList(); (shaped || c.side > 0) && list != nullptr)
            {
                auto made = edit->getPluginCache().createNewPlugin (ClipFadePlugin::xmlTypeName, {});
                static_cast<ClipFadePlugin&> (*made).clip = c;
                list->insertPlugin (made, -1, nullptr);
            }
            return clip.get();
        }

        auto clip = t.insertMIDIClip (c.name, rangeOf (c), nullptr);
        if (clip != nullptr)
        {
            for (auto& x : c.controls)
            {
                const bool bend = x.key == "bend";
                clip->getSequence().addControllerEvent (te::BeatPosition::fromBeats (x.start),
                                                        bend ? (int) te::MidiControllerEvent::pitchWheelType : x.key == "pressure" ? (int) te::MidiControllerEvent::channelPressureType : x.key.getIntValue(),
                                                        bend ? juce::jlimit (0, 16383, juce::roundToInt (x.value * 16384)) : juce::jlimit (0, 127, juce::roundToInt (x.value * 127)) << 7, nullptr);
            }
            for (auto& n : c.notes)
                clip->getSequence().addNote (n.pitch, te::BeatPosition::fromBeats (n.start),
                                             te::BeatDuration::fromBeats (n.length), n.velocity, 0, nullptr);
        }
        return clip.get();
    }

    std::set<String> frozen;                    // tracks that play the finished sound

    juce::StringArray missingOn (const Document& d, const String& trackId) const
    {
        juce::StringArray names;
        for (auto* i : d.insertsOf (trackId))
            if (const auto ref = PluginRef::parse (i->str ("effect")); ref && i->flag ("on"))
                if (library == nullptr || failed.count (i->str ("effect")) != 0 || library->find (*ref) == nullptr)
                    names.add (ref->name);
        return names;
    }

    bool canUseFrozen (const Document& d, const Entity& t) const
    {
        const auto file = t.str ("frozen");
        return file.isNotEmpty() && t.num ("frozenLength") > 0
            && (t.flag ("freeze") || ! missingOn (d, t.id).isEmpty())
            && ! (inputs.count (t.id) != 0 && t.str ("kind") == "midi")      // somebody wants to play on it
            && fileFor (file).existsAsFile()
            && freeze::clipsKey (d, t.id) == t.str ("frozenClips");
    }

    void turnFader (const Entity& t)
    {
        const auto entry = tracks.find (t.id);
        auto* volume = entry != tracks.end() ? volumeOf (entry->second) : nullptr;
        if (volume == nullptr)
            return;
        const auto free = [&] (const char* key) { return lines.count ({ t.id, key }) == 0 && held.count ({ t.id, key }) == 0; };
        if (free ("volume"))
            volume->setVolumeDb (t.num ("volume") <= -60.0 ? -100.0f : (float) t.num ("volume"));
        if (free ("pan"))
            volume->setPan ((float) t.num ("pan"));
    }

    void sync (const Document& d)
    {
        const bool tempoChanged = ! (d.tempo() == tempo);
        if (tempoChanged)
        {
            tempo = d.tempo();
            auto& s = edit->tempoSequence;
            for (int i = s.getNumTempos(); --i > 0;)
                s.removeTempo (i, false);
            s.getTempo (0)->set ({}, tempo.steps().front().bpm, 1.0f, false);
            for (size_t i = 1; i < tempo.steps().size(); ++i)       // a curve of 1 holds up to the next one
                s.insertTempo (te::BeatPosition::fromBeats (tempo.steps()[i].beat), tempo.steps()[i].bpm, 1.0f);
            s.toBeats (te::TimePosition());         // worked out here and now, before an audio thread asks for it
            tempoStays = tempo.isConstant();
            tellLink();
        }

        bar = d.project().num ("sigNum");
        unit = juce::jmax (1.0, d.project().num ("sigDen"));
        applyClick();
        if (tempoChanged)
            applyLoop();

        barBeats = juce::jmax (1.0, d.project().num ("sigNum")) * 4 / juce::jmax (1.0, d.project().num ("sigDen"));

        // what should be there
        std::map<String, ClipData> wanted;
        std::set<String> wantedTracks { Document::masterId };
        for (auto* t : d.tracks())
        {
            wantedTracks.insert (t->id);
            if (routing::isInactive (d, t->id))
            {
                frozen.erase (t->id);
                continue;
            }
            if (canUseFrozen (d, *t))
            {
                frozen.insert (t->id);
                ClipData all;
                all.track = t->id;
                all.name = "Frozen";
                all.file = t->str ("frozen");
                all.length = t->num ("frozenLength");
                wanted["frozen " + t->id] = all;
                continue;
            }
            frozen.erase (t->id);
            const bool audio = t->str ("kind") == "audio";
            auto* playlist = d.activePlaylist (t->id);
            const auto holder = audio ? (playlist != nullptr ? playlist->id : String()) : t->id;

            if (auto* rack = pads::rackOf (d, t->id))
            {
                for (auto* c : d.childrenOfType (rack->id, "midi"))
                    if (! routing::isInactive (d, rack->id) && pads::hostOf (d, t->id) == nullptr)
                        wanted[c->id + " " + t->id] = forPad (d, *c, *rack, *t);
                if (playlist != nullptr)
                    for (auto* c : d.childrenOfType (playlist->id, "audio"))
                        if (c->str ("file").isNotEmpty())
                            wanted[c->id] = describe (d, *c, t->id);
                continue;
            }
            for (auto* c : d.childrenOf (holder))
                if (audio == (c->type == "audio") && (! audio || c->str ("file").isNotEmpty()))
                    wanted[c->id] = describe (d, *c, t->id);
        }
        for (auto i = wanted.begin(); i != wanted.end();)
        {
            auto& c = i->second;
            if (c.start + c.length > end)
            {
                c.length = end - c.start;
                c.fadeOut = c.file.isNotEmpty() ? juce::jmin (0.002, c.length / 2) : 0;
                c.curveOut = 0;
                c.centreOut = 0.5;
            }
            i = c.length > 0.0005 ? std::next (i) : wanted.erase (i);
        }

        // clips that are gone or different
        for (auto i = clips.begin(); i != clips.end();)
        {
            auto w = wanted.find (i->first);
            if (w != wanted.end() && ! tempoChanged && i->second.clip != nullptr)
            {
                // the clip itself stays, so these two can be changed while it plays
                auto& now = i->second.data;
                auto other = now;
                other.eq = w->second.eq;
                other.muted = w->second.muted;
                if (other == w->second && ! (other == now))
                {
                    if (other.eq != now.eq)
                        applyEq (*i->second.clip, other.eq);
                    now = other;
                    i->second.clip->setMuted (isClipSilent (now));
                }
            }
            if (w == wanted.end() || tempoChanged || i->second.clip == nullptr || ! (w->second == i->second.data))
            {
                if (i->second.clip != nullptr)
                    i->second.clip->removeFromParent();
                i = clips.erase (i);
            }
            else ++i;
        }

        for (auto i = tracks.begin(); i != tracks.end();)
        {
            if (wantedTracks.count (i->first) == 0)
            {
                {
                    const juce::SpinLock::ScopedLockType sl (playersLock);
                    players.erase (i->first);
                    padsOf.all.erase (i->first);
                }
                for (auto& insert : i->second.inserts)
                {
                    pluginGoes (insert);
                    retire (insert);
                }
                for (auto s = lines.begin(); s != lines.end();)
                    s = i->second.sends.count (s->first.parent) != 0 ? lines.erase (s) : std::next (s);
                edit->deleteTrack (i->second.track.get());
                outputs.clear();            // the engine counts tracks, and now they count differently
                i = tracks.erase (i);
            }
            else ++i;
        }

        opening = {};
        for (auto* t : d.tracksAndMaster())
            if (! (t->flag ("freeze") && frozen.count (t->id) != 0) && ! routing::isInactive (d, t->id))
                for (auto* i : d.insertsOf (t->id))
                    if (const auto ref = PluginRef::parse (i->str ("effect")); ref && findInsert (i->id) == nullptr && failed.count (i->str ("effect")) == 0
                                                                               && library != nullptr && library->find (*ref) != nullptr)
                        ++opening.all;

        for (auto* t : d.tracksAndMaster())
        {
            auto& entry = tracks[t->id];
            auto& track = entry.track;
            const bool isMaster = t->id == Document::masterId;
            if (isMaster && masterMeter == nullptr)
            {
                masterMeter = edit->getPluginCache().createNewPlugin (MeterPlugin::xmlTypeName, {});
                edit->getMasterPluginList().insertPlugin (masterMeter, edit->getMasterPluginList().indexOf (clickPlugin.get()), nullptr);
                entry.meter = masterMeter;
            }
            if (track == nullptr && ! isMaster)
            {
                outputs.clear();
                track = edit->insertNewAudioTrack (te::TrackInsertPoint (nullptr, nullptr), nullptr);
                // its own meter in place of the usual one
                if (auto* usual = track->getLevelMeterPlugin())
                    if (auto own = edit->getPluginCache().createNewPlugin (MeterPlugin::xmlTypeName, {}))
                    {
                        const auto place = track->pluginList.indexOf (usual);
                        usual->deleteFromParent();
                        track->pluginList.insertPlugin (own, place, nullptr);
                        entry.meter = own;
                    }
            }

            if (track != nullptr && track->getName() != t->str ("name"))
                track->setName (t->str ("name"));

            turnFader (*t);
            syncInserts (d, *t, entry);
            if (entry.midiOut != nullptr)
            {
                Quiet quiet;
                if (padsOf.isPad (t->id))
                    for (auto& [id, c] : wanted)
                        if (c.track == t->id && c.file.isNotEmpty() && ! c.muted)
                            quiet.push_back ({ c.start, c.start + c.length });
                static_cast<MidiOutPlugin&> (*entry.midiOut).setQuiet (std::move (quiet));
            }
        }
        if (opening.all > 0 && owner.onOpening)
            owner.onOpening ({}, opening.all, opening.all);
        syncAra (d, wanted);
        syncRouting (d);

        for (auto& [id, data] : wanted)
            if (clips.count (id) == 0)
            {
                clips[id] = { data, create (*tracks.at (data.track).track, data) };
                if (auto& c = clips[id].clip; c != nullptr && isClipSilent (clips[id].data))
                    c->setMuted (true);
            }

        syncAutomation (d, tempoChanged);
        applyArmed();
        applyStreams();

        // the engine would only do this a moment later
        edit->updateMuteSoloStatuses();
    }

    void applySidechains()
    {
        std::map<String, te::EditItemID> wanted;
        for (auto* i : graph.keyed)
            if (const auto from = tracks.find (i->str ("keyFrom")); from != tracks.end() && from->second.track != nullptr)
                wanted[i->id] = from->second.track->itemID;
        for (auto& [id, entry] : tracks)
            for (auto& i : entry.inserts)
            {
                if (i.plugin == nullptr || i.ara != nullptr)
                    continue;
                const auto w = wanted.find (i.data.id);
                const auto from = w != wanted.end() && i.plugin->canSidechain() ? w->second : te::EditItemID();
                if (i.plugin->getSidechainSourceID() == from)
                    continue;
                i.plugin->setSidechainSourceID (from);
                if (from.isValid() && i.plugin->getNumWires() == 0)
                    i.plugin->guessSidechainRouting();
                if (auto* comp = dynamic_cast<te::CompressorPlugin*> (i.plugin.get()))
                    comp->useSidechainTrigger = from.isValid();
            }
    }

    void syncRouting (const Document& d)
    {
        graph = routing::resolve (d);

        std::map<String, std::map<String, const Entity*>> sends;
        for (auto* s : graph.sends)
            sends[s->parent()][s->id] = s;

        for (auto& [id, entry] : tracks)
        {
            if (entry.track == nullptr)
                continue;
            auto& wanted = sends[id];
            for (auto i = entry.sends.begin(); i != entry.sends.end();)
            {
                const auto w = wanted.find (i->first);
                if (w == wanted.end() || w->second->flag ("pre") != i->second.pre || tracks.at (w->second->str ("to")).bus != i->second.bus)
                {
                    for (auto l = lines.begin(); l != lines.end();)
                        l = l->first.parent == i->first ? lines.erase (l) : std::next (l);
                    i->second.plugin->deleteFromParent();
                    i = entry.sends.erase (i);
                }
                else ++i;
            }
            for (auto& [sendId, s] : wanted)
            {
                auto& have = entry.sends[sendId];
                if (have.plugin == nullptr)
                {
                    have.pre = s->flag ("pre");
                    have.bus = tracks.at (s->str ("to")).bus;
                    have.plugin = edit->getPluginCache().createNewPlugin (te::AuxSendPlugin::xmlTypeName, {});
                    have.get().busNumber = have.bus;
                    auto& list = entry.track->pluginList;
                    const auto fader = list.indexOf (entry.track->getVolumePlugin());
                    list.insertPlugin (have.plugin, have.pre ? fader : fader + 1, nullptr);
                }
                if (lines.count ({ sendId, "level" }) == 0 && held.count ({ sendId, "level" }) == 0)
                    have.get().gain->setParameter ((float) automation::faderOf (s->num ("level")), juce::sendNotificationSync);
                have.on = s->flag ("on");
                have.plugin->setEnabled (have.on && ! (inputs.count (id) != 0 && inputs.at (id).onlyOthers));
            }
        }

        applyOutputs();
        applySidechains();

        muted.clear();
        mutedItself.clear();
        for (auto* t : d.tracks())
            if (t->flag ("mute") || t->flag ("inactive"))
            {
                muted.insert (t->id);
                mutedItself.insert (t->id);
                if (routing::holds (*t))
                    for (auto& i : routing::inside (d, t->id))
                        muted.insert (i);
            }
        applyMutes();
    }

    void applyOutputs()
    {
        // where everything really goes: to a bus, or to other outputs of this sound card
        auto& dm = engine.getDeviceManager();
        const auto cards = owner.getOutputs();
        const auto master = owner.getMasterOutput().id;
        if (! cards.empty() && dm.getDefaultWaveOutDeviceID() != master)
            dm.setDefaultWaveOutDevice (master);
        auto wantedOutputs = graph.output;
        for (auto* w : dm.getWaveOutputDevices())
            if (w->getDeviceID() == master)
                for (int c = 0; c < 2; ++c)
                    if (const auto& channels = w->getChannels(); ! channels.empty())
                        masterChannels[c] = channels[(size_t) juce::jmin (c, (int) channels.size() - 1)].indexInDevice;
        if (! rendering)
            for (auto& [track, card] : straight)
                if (wantedOutputs.count (track) != 0 && card != master && std::any_of (cards.begin(), cards.end(), [&c = card] (auto& x) { return x.id == c; }))
                    wantedOutputs[track] = "> " + card;

        // The engine knows the target of an output by its number in the list, so a change can touch any of them.
        if (outputs != wantedOutputs)
        {
            for (auto& [id, entry] : tracks)
                if (const auto was = outputs.find (id); entry.track != nullptr && (was == outputs.end() || was->second != wantedOutputs[id]))
                    entry.track->getOutput().setOutputToDefaultDevice (false);
            for (auto& [id, entry] : tracks)
                if (const auto to = wantedOutputs[id]; entry.track != nullptr && to.startsWith ("> "))
                    entry.track->getOutput().setOutputToDeviceID (to.substring (2));
                else if (entry.track != nullptr && to != Document::masterId)
                    entry.track->getOutput().setOutputToTrack (tracks.at (to).track.get());
            outputs = wantedOutputs;
        }
    }

    /** The engine's own solo knows nothing of sends, so solo is done by muting the others. */
    void applyMutes()
    {
        std::set<String> present;
        for (auto& id : solo)
            if (tracks.count (id) != 0)
                present.insert (id);
        const auto heardNow = routing::audible (graph, present);
        std::set<String> allowed;
        for (auto& id : only)
            if (tracks.count (id) != 0)
                allowed.insert (id);
        const auto lets = routing::audible (graph, allowed);
        for (auto& [id, t] : tracks)
            if (t.track != nullptr)
            {
                const bool off = muted.count (id) != 0 || (! present.empty() && heardNow.count (id) == 0) || (! allowed.empty() && lets.count (id) == 0);
                t.track->setMute (off);
                if (t.tap != nullptr)
                    static_cast<TapPlugin&> (*t.tap).open = ! off;
            }
    }

    //==============================================================================
    bool hosted = false;
    std::map<String, TrackInput> inputs;
    bool isArmed (const String& t) const        { const auto i = inputs.find (t); return i != inputs.end() && i->second.armed; }
    /** Then the track plays what comes in, and not its clips. */
    bool playsInput (const String& t) const     { const auto i = inputs.find (t); return i != inputs.end() && (i->second.monitored || i->second.onlyOthers); }
    juce::File recordingFolder { juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Torch Recordings") };
    std::vector<Recording> finished;

    Loop loop;                                  ///< in beats, as asked for
    /** What is being recorded, in seconds that run on without the loop. */
    struct
    {
        bool quickPunch = false, in = false;
        Loop loop;
        double began = 0;
        std::vector<std::pair<double, double>> punches;
    } running;

    Loop loopInSeconds() const      { return inSeconds (tempo, loop); }

    double unlooped() const
    {
        auto* c = edit->getTransport().getCurrentPlaybackContext();
        return c != nullptr ? c->getUnloopedPosition().inSeconds() : edit->getTransport().getPosition().inSeconds();
    }

    void applyLoop()
    {
        auto& t = edit->getTransport();
        const auto l = loopInSeconds();
        if (l.isActive())
        {
            const te::TimeRange range { te::TimePosition::fromSeconds (l.from), te::TimePosition::fromSeconds (l.to) };
            if (t.getLoopRange() != range)
                t.setLoopRange (range);
        }
        if (t.looping != l.isActive())
            t.looping = l.isActive();
        loopEnd = l.isActive() ? l.to : 1.0e12;
        if (auto* c = t.getCurrentPlaybackContext(); c != nullptr && t.isPlaying())
            if (auto* head = c->getNodePlayHead())
                head->setLoopRange (l.isActive(), l.isActive() ? te::toSamples (t.getLoopRange(), c->getSampleRate()) : juce::Range<int64_t>());
    }

    /** The engine would cut a recording in a loop into files of its own, unless its inputs are stopped as if there were none. */
    void endLoopedRecording()
    {
        auto* c = edit->getTransport().getCurrentPlaybackContext();
        if (c == nullptr || ! edit->getTransport().isRecording() || ! running.loop.isActive())
            return;
        te::InputDeviceInstance::StopRecordingParameters p;
        p.unloopedTimeToEndRecording = c->getUnloopedPosition();
        p.isLooping = false;
        p.markedRange = edit->getTransport().getLoopRange();
        p.discardRecordings = false;
        const auto inputs = edit->getAllInputDevices();
        for (auto* i : inputs)
            i->prepareToStopRecording ({});
        for (auto* i : inputs)
            (void) i->stopRecording (p);
    }

    /** While somebody is punched in, what was there before is silent. Also where the input is heard instead. */
    bool isClipSilent (const ClipData& c) const     { return c.muted || (c.file.isNotEmpty() && captures.count (c.track) != 0) || (running.in && isArmed (c.rack.isNotEmpty() ? c.rack : c.track)) || (c.file.isNotEmpty() && playsInput (c.track)); }
    void muteClips()
    {
        for (auto& [id, c] : clips)
            if (c.clip != nullptr && c.clip->isMuted() != isClipSilent (c.data))
                c.clip->setMuted (isClipSilent (c.data));
    }

    //==============================================================================
    std::set<String> caughtPads;                ///< whose sound is to be recorded
    std::map<String, std::unique_ptr<Capture>> captures;        ///< during a recording
    juce::TimeSliceThread writing { "Torch catch" };

    void beginCatching()
    {
        dropCaptures();
        const auto rate = engine.getDeviceManager().getSampleRate();
        for (auto& id : caughtPads)
        {
            const auto t = tracks.find (id);
            if (t == tracks.end() || t->second.caught == nullptr)
                continue;
            auto c = std::make_unique<Capture>();
            c->rate = rate;
            c->file = recordingFolder.getNonexistentChildFile ("catch_" + id.substring (0, 8), ".wav", false);
            auto stream = std::make_unique<juce::FileOutputStream> (c->file);
            if (! stream->openedOk())
                continue;
            auto* w = juce::WavAudioFormat().createWriterFor (stream.get(), rate, 2, 24, {}, 0);
            if (w == nullptr)
                continue;
            stream.release();
            writing.startThread();
            c->writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w, writing, 1 << 17);
            auto* p = c.get();
            captures[id] = std::move (c);
            if (t->second.fill != nullptr)
                static_cast<FillPlugin&> (*t->second.fill).setCapture (p);
            static_cast<CatchPlugin&> (*t->second.caught).setCapture (p);
            if (t->second.midiOut != nullptr)
                static_cast<MidiOutPlugin&> (*t->second.midiOut).recording = true;
        }
        muteClips();
    }

    void letGo()
    {
        for (auto& [id, c] : captures)
            if (const auto t = tracks.find (id); t != tracks.end())
            {
                if (t->second.fill != nullptr)
                    static_cast<FillPlugin&> (*t->second.fill).setCapture (nullptr);
                if (t->second.caught != nullptr)
                    static_cast<CatchPlugin&> (*t->second.caught).setCapture (nullptr);
                if (t->second.midiOut != nullptr)
                    static_cast<MidiOutPlugin&> (*t->second.midiOut).recording = false;
            }
    }

    void dropCaptures()
    {
        letGo();
        for (auto& [id, c] : captures)
        {
            c->writer = nullptr;
            c->file.deleteFile();
        }
        captures.clear();
    }

    /** What was caught becomes recordings like all the others. */
    void endCatching()
    {
        letGo();
        auto all = std::exchange (captures, {});
        muteClips();
        for (auto& [id, c] : all)
        {
            c->writer = nullptr;                // writes what is left
            const auto t = tracks.find (id);
            const auto length = (double) c->samples / c->rate;
            if (! c->begun || c->peak < 1.0e-5f || length < 0.05 || t == tracks.end())
            {
                c->file.deleteFile();
                continue;
            }
            const auto& loop = running.loop;
            const auto lasts = loop.isActive() ? loop.length() : 1.0;
            const auto first = loop.isActive() ? c->first + std::round ((running.began - c->first) / lasts) * lasts : c->first;
            // while it was counted in, nothing belongs to the song
            const auto skip = juce::jmax (0.0, running.began - first);
            // the notes of clips are as late as the instrument is. What was played live is also as late as it was heard
            auto late = t->second.inserts.empty() || t->second.inserts.front().plugin == nullptr ? 0.0 : t->second.inserts.front().plugin->getLatencySeconds();
            if (c->live > c->repeated)
            {
                auto lag = c->lag.load();
                if (loop.isActive())
                    lag -= std::round (lag / lasts) * lasts;
                late += lag + pluginsLate;
            }
            Recording r;
            r.track = id;
            r.start = first + skip;
            r.length = r.source = length;
            r.file = c->file;
            r.punched = running.quickPunch;
            r.takes = shifted (takesOf (first + skip, length - skip, loop, running.quickPunch, running.punches), skip + juce::jlimit (-0.5, 2.0, late), length);
            if (r.takes.empty())
                c->file.deleteFile();
            else
                finished.push_back (std::move (r));
        }
    }

    /** Sound also runs through the plugins while nothing plays: many take a turned knob over only then, and echoes ring out. */
    void keepPluginsRunning()
    {
        measureDelays();
        if (std::any_of (outRules.begin(), outRules.end(), [] (auto& r) { return r.second.sync; }))
            edit->getTransport().ensureContextAllocated();              // the clock goes on while the song stands
        for (auto& [id, t] : tracks)
            for (auto& i : t.inserts)
                if (i.instance != nullptr)
                    return edit->getTransport().ensureContextAllocated();
    }

    /** Connects the armed tracks to their inputs. */
    void applyArmed()
    {
        auto& transport = edit->getTransport();
        if (transport.isRecording())
            return;                     // the inputs can't be moved now; done afterwards
        if (! inputs.empty())
            transport.ensureContextAllocated();

        for (auto* instance : edit->getAllInputDevices())
        {
            auto& device = instance->getInputDevice();
            const auto id = device.getDeviceID();
            std::set<te::EditItemID> wanted;
            for (auto& [track, input] : inputs)
                if (auto t = tracks.find (track); input.armed && (input.id == computerKeys || input.sources.size() > 1 ? allMidi : input.id) == id && t != tracks.end())
                    wanted.insert (t->second.track->itemID);

            for (auto target : instance->getTargets())
                if (wanted.count (target) == 0)
                    (void) instance->removeTarget (target, nullptr);

            if (wanted.empty())
                continue;

            if (auto* wave = dynamic_cast<te::WaveInputDevice*> (&device))
                wave->setFilenameMask (recordingFolder.getChildFile ("%track%_%take%").getFullPathName());
            device.setMonitorMode (te::InputDevice::MonitorMode::off);       // FillPlugin does that, for each track by itself

            const auto have = instance->getTargets();
            for (auto target : wanted)
            {
                if (! have.contains (target) && ! instance->setTarget (target, false, nullptr, 0))
                    continue;
                if (! instance->isRecordingEnabled (target))
                    instance->setRecordingEnabled (target, true);
            }
        }
    }

    /** The engine would put new notes into a clip that is there already, and not say so. While it records, this stays on,
        or it would not play what is on the track. */
    void recordingAboutToStop (te::InputDeviceInstance& input, te::EditItemID) override
    {
        if (auto* m = dynamic_cast<te::MidiInputDevice*> (&input.getInputDevice()))
            m->mergeRecordings = false;
        if (auto* c = edit->getTransport().getCurrentPlaybackContext())
        {
            stoppedAt = c->getUnloopedPosition().inSeconds();
            pluginsLate = c->getLatencySamples() / juce::jmax (1.0, engine.getDeviceManager().getSampleRate());
        }
    }
    double stoppedAt = 0, pluginsLate = 0;

    /** The engine puts what it recorded into its own project. It is taken out again, because
        only the shared document decides what is there; it comes back from there in a moment. */
    void recordingFinished (te::InputDeviceInstance& input, te::EditItemID target, const juce::ReferenceCountedArray<te::Clip>& recorded) override
    {
        if (auto* m = dynamic_cast<te::MidiInputDevice*> (&input.getInputDevice()))
            m->mergeRecordings = true;
        String track;
        for (auto& [id, t] : tracks)
            if (t.track != nullptr && t.track->itemID == target)
                track = id;

        for (auto* clip : recorded)
        {
            const juce::ScopeGuard gone { [clip] { clip->removeFromParent(); } };
            Recording r;
            r.track = track;
            const auto position = clip->getPosition();
            r.start = position.getStart().inSeconds();
            r.length = position.getLength().inSeconds();
            if (r.start + r.length <= running.began + 0.01)     // stopped while it was still counting
            {
                if (auto* wave = dynamic_cast<te::WaveAudioClip*> (clip))
                    wave->getOriginalFile().deleteFile();
                continue;
            }

            const auto& loop = running.loop;
            r.punched = running.quickPunch;
            if (auto* wave = dynamic_cast<te::WaveAudioClip*> (clip))
            {
                r.file = wave->getOriginalFile();
                r.source = wave->getAudioFile().getLength();
                if (loop.isActive() || r.source < r.length)
                    r.length = r.source;
                const auto began = loop.isActive() ? r.start + std::round ((running.began - r.start) / loop.length()) * loop.length() : r.start;
                r.takes = takesOf (began, r.length, loop, running.quickPunch, running.punches);
                if (r.takes.empty())
                {
                    r.file.deleteFile();
                    continue;
                }
            }
            else if (dynamic_cast<te::MidiClip*> (clip) != nullptr)
            {
                for (auto& n : recordedNotes (track, loop.isActive() ? running.began : r.start, stoppedAt))
                    r.notes.push_back (n);
                for (auto c : playedControls (track, loop.isActive() ? running.began : r.start))
                {
                    const auto at = tempo.secondsAt (c.start);
                    if (running.quickPunch && std::none_of (running.punches.begin(), running.punches.end(), [&] (auto& p) { return at >= p.first && at < p.second; }))
                        continue;
                    if (loop.isActive())
                        c.start = tempo.beatAt (loop.wrap (at));
                    r.controls.push_back (c);
                }
                if (r.notes.empty() && r.controls.empty())
                    continue;
                if (loop.isActive())
                {
                    r.start = loop.from;
                    r.length = loop.length();
                }
                else if (running.quickPunch)
                {
                    r.start = running.punches.front().first;
                    r.length = running.punches.back().second - r.start;
                }
            }
            finished.push_back (std::move (r));
        }
    }

    void recordingStopped (te::SyncPoint, bool) override
    {
        juce::MessageManager::callAsync ([this, alive = std::weak_ptr<int> (alive)]
        {
            if (alive.expired())
                return;
            hearsRecording = edit->getTransport().isRecording();
            if (! hearsRecording)
                endCatching();
            applyArmed();
            if (! finished.empty() && owner.onRecorded)
                owner.onRecorded (std::exchange (finished, {}));
            finished.clear();
        });
    }
    std::shared_ptr<int> alive = std::make_shared<int> (0);

    //==============================================================================
    static const char* engineTypeOf (const String& effect)
    {
        return effect == pads::sampler ? SamplerPlugin::xmlTypeName
             : effect == "eq"    ? te::EqualiserPlugin::xmlTypeName
             : effect == "comp"  ? te::CompressorPlugin::xmlTypeName
             : effect == "delay" ? te::DelayPlugin::xmlTypeName
                                 : te::ReverbPlugin::xmlTypeName;
    }

    void syncInserts (const Document& d, const Entity& t, TrackEntry& entry)
    {
        const bool resting = (t.flag ("freeze") && frozen.count (t.id) != 0) || routing::isInactive (d, t.id);         // then the plugins are not even loaded
        const auto wanted = resting ? decltype (d.insertsOf (t.id))() : d.insertsOf (t.id);
        auto& have = entry.inserts;

        // Everything that stays is left alone: a plugin keeps sounding, and its window stays open.
        for (auto i = have.begin(); i != have.end();)
        {
            if (std::none_of (wanted.begin(), wanted.end(), [&] (auto* e) { return e->id == i->data.id; }))
            {
                remove (*i);
                i = have.erase (i);
            }
            else ++i;
        }

        bool instrument = false;
        for (auto* i : wanted)
            instrument = instrument || isInstrument (i->str ("effect"));
        syncPads (d, t);
        if (t.str ("kind") == "midi")
            midiTracks.insert (t.id);
        syncFill (entry, t.id);
        syncMidiOut (entry, t.id);
        syncSynth (entry, t.str ("kind") == "midi" && ! instrument && ! t.flag ("rack") && ! padsOf.isPad (t.id) && ! playsOutside (entry) && frozen.count (t.id) == 0 && ! routing::isInactive (d, t.id));

        if (entry.track != nullptr && routing::isBus (t) && entry.arrivals == nullptr)
        {
            entry.bus = ++lastBus;
            entry.arrivals = edit->getPluginCache().createNewPlugin (te::AuxReturnPlugin::xmlTypeName, {});
            static_cast<te::AuxReturnPlugin&> (*entry.arrivals).busNumber = entry.bus;
            entry.track->pluginList.insertPlugin (entry.arrivals, 0, nullptr);
        }

        if (entry.track != nullptr)
        {
            if (entry.phase == nullptr)
            {
                entry.phase = edit->getPluginCache().createNewPlugin (PhasePlugin::xmlTypeName, {});
                auto& list = entry.track->pluginList;
                list.insertPlugin (entry.phase, list.indexOf (entry.track->getVolumePlugin()), nullptr);
            }
            static_cast<PhasePlugin&> (*entry.phase).wanted = t.flag ("phase") ? -1.0f : 1.0f;
        }

        const int before = (entry.synth != nullptr || entry.arrivals != nullptr ? 1 : 0) + (entry.fill != nullptr ? 1 : 0) + (entry.midiOut != nullptr ? 1 : 0);
        const bool carries = entry.track != nullptr && instrument && padsOf.isPad (t.id);
        if (! carries && entry.carry != nullptr)
        {
            if (const auto c = captures.find (t.id); c != captures.end())
                static_cast<CatchPlugin&> (*entry.caught).setCapture (nullptr);
            entry.carry->deleteFromParent();
            entry.caught->deleteFromParent();
            entry.carry = entry.caught = nullptr;
        }
        else if (carries && entry.carry == nullptr)
        {
            auto carried = std::make_shared<Carried>();
            entry.carry = edit->getPluginCache().createNewPlugin (CarryPlugin::xmlTypeName, {});
            entry.caught = edit->getPluginCache().createNewPlugin (CatchPlugin::xmlTypeName, {});
            static_cast<CarryPlugin&> (*entry.carry).carried = carried;
            static_cast<CatchPlugin&> (*entry.caught).carried = carried;
            entry.track->pluginList.insertPlugin (entry.carry, before, nullptr);
            // the instrument comes between them in a moment. Effects that are there already stay behind
            entry.track->pluginList.insertPlugin (entry.caught, before + 1 + (! have.empty() && have.front().plugin != nullptr && isInstrument (have.front().data.str ("effect")) ? 1 : 0), nullptr);
        }
        const int first = before + (carries ? 1 : 0);
        // An ARA plugin takes the place of the clips, so in the engine it comes before everything else.
        const auto hasAra = [&] { return std::any_of (have.begin(), have.end(), [] (auto& i) { return i.ara != nullptr; }); };
        int position = first + (hasAra() ? 2 : 0);
        for (size_t n = 0; n < wanted.size(); ++n)
        {
            auto& e = *wanted[n];
            const auto ref = PluginRef::parse (e.str ("effect"));
            const bool appeared = n < have.size() && have[n].plugin == nullptr && ref && library != nullptr
                                  && failed.count (e.str ("effect")) == 0 && library->find (*ref) != nullptr;     // found by a search meanwhile
            if (n >= have.size() || have[n].data.id != e.id || appeared)
            {
                // new here, or moved: then the old one goes and this is a fresh copy with the same settings
                for (auto i = have.begin(); i != have.end(); ++i)
                    if (i->data.id == e.id)
                    {
                        position -= i->ara != nullptr ? 2 : 0;
                        remove (*i);
                        have.erase (i);
                        break;
                    }
                have.insert (have.begin() + (std::ptrdiff_t) n, create (e));
                if (have[n].plugin != nullptr && have[n].instance != nullptr && t.str ("kind") == "audio" && ! hasAra())
                    openAra (have[n]);
                if (have[n].ara != nullptr)
                {
                    listOf (entry).insertPlugin (have[n].plugin, first, nullptr);
                    listOf (entry).insertPlugin (have[n].fader, first + 1, nullptr);
                    position += 2;
                }
                else if (auto& plugin = have[n].plugin)
                {
                    listOf (entry).insertPlugin (plugin, position, nullptr);
                    if (have[n].instance == nullptr)
                        applyKnobs (d, *plugin, e);
                }
            }

            auto& insert = have[n];
            if (carries && n == 0)
                ++position;             // the one that catches its sound
            if (insert.plugin == nullptr)
                continue;
            if (insert.ara == nullptr)
                ++position;

            if (insert.instance != nullptr)
            {
                if (insert.ara == nullptr)
                    syncPlugin (d, insert);         // otherwise when it knows its clips
            }
            else if (auto* s = dynamic_cast<SamplerPlugin*> (insert.plugin.get()); s != nullptr || ! (e == insert.data))
                applyKnobs (d, *insert.plugin, e);      // a sampler has layers, which are not in here
            if (auto* s = dynamic_cast<SamplerPlugin*> (insert.plugin.get()))
            {
                s->tempoStays = &tempoStays;
                loadSound (*s, 0, e.str ("sample"), e);
                const auto layers = d.childrenOfType (e.id, "layer");
                for (int i = 1; i < Sampler::mostLayers; ++i)
                    if (i <= (int) layers.size())
                        loadSound (*s, i, layers[(size_t) i - 1]->str ("sample"), *layers[(size_t) i - 1]);
                    else if (s->sampler.getSound (i) != nullptr)
                    {
                        s->sampler.setSound ({}, i);
                        s->files[(size_t) i] = {};
                    }
            }
            insert.data = e;
            // while it is armed, an ARA track plays what comes in
            const bool on = e.flag ("on") && frozen.count (t.id) == 0 && (insert.ara == nullptr || inputs.count (t.id) == 0);
            insert.plugin->setEnabled (on);
            if (insert.fader != nullptr)
                insert.fader->setEnabled (on);
        }
        if (carries && ! have.empty() && have.front().plugin != nullptr)
            static_cast<CatchPlugin&> (*entry.caught).carried->delay = juce::roundToInt (have.front().plugin->getLatencySeconds() * engine.getDeviceManager().getSampleRate());
    }
    std::atomic<bool> tempoStays { true };
    const std::shared_ptr<TempoNow> tempoNow = std::make_shared<TempoNow>();

    /** Tells the ARA plugins which clips there are. */
    void syncAra (const Document& d, const std::map<String, ClipData>& wanted)
    {
        for (auto& r : retired)
            if (r->plugin == nullptr && ! std::exchange (r->leaving, true))
                juce::Timer::callAfterDelay (5000, [this, r, a = std::weak_ptr<int> (alive)]        // by then the engine has let go of the rest
                {
                    if (! a.expired())
                        retired.erase (std::remove (retired.begin(), retired.end(), r), retired.end());
                });

        for (auto& [trackId, t] : tracks)
            for (auto& i : t.inserts)
            {
                if (i.ara == nullptr)
                    continue;
                std::vector<const std::pair<const String, ClipData>*> mine;
                for (auto& c : wanted)
                    if (frozen.count (trackId) == 0 && c.second.track == trackId && c.second.file.isNotEmpty() && fileFor (c.second.file).existsAsFile())
                        mine.push_back (&c);
                std::sort (mine.begin(), mine.end(), [] (auto* a, auto* b) { return a->second.start < b->second.start; });

                std::vector<AraTrack::Clip> sounding;
                std::vector<AraFader::Piece> pieces;
                for (size_t n = 0; n < mine.size(); ++n)
                {
                    auto& c = mine[n]->second;
                    auto start = c.start, end = c.start + c.length;
                    auto in = c.fadeIn, out = c.fadeOut;
                    // The plugin mixes its clips, so they can't fade into each other: one ends where the next begins.
                    constexpr double touch = 0.004;
                    if (n > 0)
                        if (const auto before = mine[n - 1]->second.start + mine[n - 1]->second.length; before > start + 1.0e-6)
                        {
                            start = juce::jmin (end, (start + juce::jmin (before, end)) / 2);
                            in = touch;
                        }
                    if (n + 1 < mine.size())
                        if (const auto next = mine[n + 1]->second.start; next < end - 1.0e-6)
                        {
                            end = juce::jmax (start, (next + juce::jmin (end, next + mine[n + 1]->second.length)) / 2);
                            out = touch;
                        }
                    if (end - start < 0.001)
                        continue;
                    sounding.push_back ({ mine[n]->first, c.name, c.file, fileFor (c.file), start, end - start, c.offset + start - c.start });
                    pieces.push_back ({ start, end, juce::Decibels::decibelsToGain ((float) c.gain), in, out, equaliserFor (mine[n]->first, c.eq), c.curveIn, c.curveOut, c.centreIn, c.centreOut, c.side });
                }
                auto* track = d.find (trackId);
                i.ara->set ({ track->str ("name"), tempo, juce::roundToInt (bar), juce::roundToInt (unit) }, std::move (sounding));
                auto& fader = static_cast<AraFader&> (*i.fader);
                fader.set (std::move (pieces));
                fader.late = i.plugin->getLatencySeconds();
                syncPlugin (d, i);
            }
    }

    std::map<String, std::shared_ptr<ClipEqualiser>> equalisers;     ///< by clip, where an ARA plugin plays

    std::shared_ptr<ClipEqualiser> equaliserFor (const String& clip, const String& text)
    {
        const auto wanted = ClipEq::read (text);
        auto it = equalisers.find (clip);
        if (it == equalisers.end())
        {
            if (wanted.doesNothing())
                return {};
            it = equalisers.emplace (clip, std::make_shared<ClipEqualiser>()).first;
        }
        it->second->set (wanted);
        return it->second;
    }

    void retire (InsertEntry& i)
    {
        if (i.ara == nullptr)
            return;
        i.ara->onPlay = nullptr;
        i.ara->onPosition = nullptr;
        i.ara->set ({}, {});
        retired.push_back (std::make_shared<Retired> (Retired { std::move (i.ara), i.plugin.get() }));
    }

    /** The order at the beginning of a track: what is played live, the synthesizer outside, the built-in one or what arrives from others. */
    void syncSynth (TrackEntry& entry, bool wanted)
    {
        if (wanted == (entry.synth != nullptr))
            return;
        if (! wanted)
        {
            entry.synth->deleteFromParent();
            entry.synth = nullptr;
        }
        else if ((entry.synth = edit->getPluginCache().createNewPlugin (te::FourOscPlugin::xmlTypeName, {})))
        {
            setUpSynth (*entry.synth);
            entry.track->pluginList.insertPlugin (entry.synth, (entry.fill != nullptr ? 1 : 0) + (entry.midiOut != nullptr ? 1 : 0), nullptr);
        }
    }

    /** Another machine has the notes of this track, or this one shows them. */
    static bool playsOutside (const TrackEntry& e)      { return e.midiOut != nullptr && ! static_cast<MidiOutPlugin&> (*e.midiOut).getTargets().empty(); }
    std::set<String> showSound, showNotes;
    ShowSink* show = nullptr;

    std::map<String, std::vector<MidiTarget>> midiTargets;
    void syncMidiOut (TrackEntry& entry, const String& id)
    {
        FillPlugin::Outside to;
        if (const auto target = midiTargets.find (id); entry.track != nullptr && target != midiTargets.end())
            for (auto& t : target->second)
                if (const int device = midiOuts.open (t.device); device >= 0)
                    to.push_back ({ device, t.channel });
        const bool shown = show != nullptr && entry.track != nullptr && showNotes.count (id) != 0;
        if (to.empty() && ! shown && (entry.track == nullptr || midiTracks.count (id) == 0))        // those have a meter for their notes
        {
            if (entry.midiOut != nullptr)
                entry.midiOut->deleteFromParent();
            entry.midiOut = nullptr;
            return tieOutside (entry);
        }
        if (entry.midiOut == nullptr)
        {
            if ((entry.midiOut = edit->getPluginCache().createNewPlugin (MidiOutPlugin::xmlTypeName, {})) == nullptr)
                return;
            auto& o = static_cast<MidiOutPlugin&> (*entry.midiOut);
            o.outs = &midiOuts;
            o.block = &liveBlock;
            entry.track->pluginList.insertPlugin (entry.midiOut, entry.fill != nullptr ? 1 : 0, nullptr);
        }
        auto& o = static_cast<MidiOutPlugin&> (*entry.midiOut);
        o.setShow (id, shown ? show : nullptr);
        if (o.setTargets (std::move (to)))
            midiOuts.silence();
        tieOutside (entry);
    }

    /** What is played live goes to the synthesizer outside without the way through the engine. */
    void tieOutside (TrackEntry& entry)
    {
        if (entry.fill == nullptr)
            return;
        auto* o = static_cast<MidiOutPlugin*> (entry.midiOut.get());
        static_cast<FillPlugin&> (*entry.fill).setOutside (&midiOuts, o != nullptr ? o->getTargets() : FillPlugin::Outside());
    }

    std::set<String> filled;
    TrackFiller* filler = nullptr;
    /** The engine puts its tracks together anew when something is taken out, and what is on its way just then may be lost: so once more a little later. */
    void endLater (const String& track, std::vector<juce::MidiMessage> ends)
    {
        if (ends.empty())
            return;
        const auto play = [this, track, ends = std::move (ends)]
        {
            if (const auto t = tracks.find (track); t != tracks.end() && t->second.track != nullptr)
                for (auto& m : ends)
                    t->second.track->injectLiveMidiMessage (m, {});
        };
        play();
        juce::Timer::callAfterDelay (250, [play, alive = std::weak_ptr<int> (alive)] { if (! alive.expired()) play(); });
    }

    void syncFill (TrackEntry& entry, const String& id)
    {
        const auto input = inputs.find (id);
        const bool others = filler != nullptr && filled.count (id) != 0;
        const bool here = input != inputs.end() && (input->second.monitored || input->second.onlyOthers || isMidi (input->second.id));
        const bool pad = padsOf.isPad (id);             // it can be tapped at any time
        const bool wanted = entry.track != nullptr && (others || here || pad);
        if (! wanted)
        {
            if (entry.fill == nullptr)
                return;
            {
                const juce::SpinLock::ScopedLockType sl (playersLock);
                players.erase (id);
                padsOf.setPlugin (id, nullptr);
            }
            endLater (id, static_cast<FillPlugin&> (*entry.fill).ends());
            entry.fill->deleteFromParent();
            entry.fill = nullptr;
            return;
        }
        const bool fresh = entry.fill == nullptr;
        if (fresh)
        {
            if ((entry.fill = edit->getPluginCache().createNewPlugin (FillPlugin::xmlTypeName, {})) == nullptr)
                return;
            auto& f = static_cast<FillPlugin&> (*entry.fill);
            f.track = id;
            f.block = &liveBlock;
            f.tempoNow = tempoNow;
            f.midi = midiTracks.count (id) != 0;
            f.onRepeat = [this, id] (int note, const juce::MidiMessage& m, double at) { repeated (id, note, m, at); };
            if (const auto c = captures.find (id); c != captures.end())
                f.setCapture (c->second.get());
        }
        auto& f = static_cast<FillPlugin&> (*entry.fill);
        f.filler = filler;
        f.fromOthers = others;
        const auto channels = here ? owner.channelsOf (input->second.id) : std::vector<int>();
        f.card[0] = channels.empty() ? -1 : channels.front();
        f.card[1] = channels.empty() ? -1 : channels.back();
        tieOutside (entry);
        {
            const juce::SpinLock::ScopedLockType sl (playersLock);
            players.erase (id);
            if (here && isMidi (input->second.id))
            {
                auto& in = input->second;
                players[id] = { in.sources.empty() ? std::vector<TrackInput::Source> { { in.id, in.channel > 0 ? 1 << (in.channel - 1) : 0 } } : in.sources, &f, in.armed, ! in.onlyOthers };
            }
            if (pad)
                padsOf.setPlugin (id, &f);
        }
        if (fresh)
        {
            entry.track->pluginList.insertPlugin (entry.fill, 0, nullptr);
            edit->getTransport().ensureContextAllocated();
        }
    }

    //==============================================================================
    // what is played here
    LiveBlock liveBlock;
    MidiOuts midiOuts;

    bool isMidi (const String& input) const
    {
        if (input == computerKeys)
            return true;
        for (auto& m : engine.getDeviceManager().getMidiInDevices())
            if (m->getDeviceID() == input)
                return true;
        return false;
    }

    /** The pads of all racks, for what is played live. Under playersLock, but for isPad(). */
    struct PadsOf
    {
        struct Pad { String rack; std::map<int, int> keys; std::map<int, double> repeats; int choke = 0; FillPlugin* plugin = nullptr; };
        std::map<String, Pad> all;
        bool isPad (const String& id) const                     { return all.count (id) != 0; }
        void setPlugin (const String& id, FillPlugin* p)        { if (const auto i = all.find (id); i != all.end()) i->second.plugin = p; }
        /** "noted": where it lies in the recording. "held": pads with REPEAT go on while it is. "but": this pad has it already. */
        void play (const String& rack, const juce::MidiMessage& m, double noted = -2, bool held = false, const String& but = {})
        {
            int cuts = 0;
            if (m.isNoteOn())
                for (auto& [id, p] : all)
                    if (p.rack == rack && p.keys.count (m.getNoteNumber()) != 0)
                        cuts = p.choke;
            for (auto& [id, p] : all)
                if (p.rack == rack && p.plugin != nullptr && id != but)
                {
                    for (auto& mine : pads::forPad (p.keys, cuts > 0 && p.choke == cuts, m))
                        p.plugin->play (mine, noted);
                    if (const auto k = p.keys.find (m.isNoteOnOrOff() ? m.getNoteNumber() : -1); k != p.keys.end())
                    {
                        if (m.isNoteOff())
                            p.plugin->endRepeat (k->first);
                        else if (const auto r = p.repeats.find (k->first); held && r != p.repeats.end())
                            p.plugin->beginRepeat (k->first, k->second, m.getVelocity(), r->second);
                    }
                }
        }
    } padsOf;

    /** Who is a pad, and of what. Before its input is made. */
    void syncPads (const Document& d, const Entity& t)
    {
        const juce::SpinLock::ScopedLockType sl (playersLock);
        if (auto* rack = pads::rackOf (d, t.id))
        {
            auto& p = padsOf.all[t.id];
            p.rack = rack->id;
            p.keys = keysOf (d, t);
            p.repeats.clear();                      // also of the pads that play the instrument of this one
            for (auto& [note, pad] : pads::of (d, rack->id))
                if (p.keys.count (note) != 0 && pad->flag ("repeat"))
                    p.repeats[note] = pad->num ("repeatStep");
            p.choke = juce::roundToInt (t.num ("choke"));
        }
        else
            padsOf.all.erase (t.id);
    }

    struct Player { std::vector<TrackInput::Source> inputs; FillPlugin* plugin = nullptr; bool armed = false, heard = true; };
    juce::SpinLock playersLock;
    std::map<String, Player> players;           ///< MIDI tracks that can be played now
    struct Played { String track; juce::MidiMessage message; double at; bool exact = false; };
    std::vector<Played> played;                 ///< during a recording: into which track, and when, as if the loop did not go back. Under playersLock
    String allMidi;                             ///< the input that stands for all of them. Set before anything can play

    /** Where in the song something lies that is played at this time of the engine's stream. Only during a recording, else -1. */
    double placeOf (double streamTime) const
    {
        if (hearsRecording)
            if (auto* c = edit->getTransport().getCurrentPlaybackContext())
                // the engine adds the delay of the card. But what is heard at that moment is what it made that much earlier
                return c->globalStreamTimeToEditTimeUnlooped (streamTime).inSeconds() - 2 * engine.getDeviceManager().getOutputLatencySeconds();
        return -1;
    }
    void playHere (const String& track, const juce::MidiMessage&, bool held);

    /** On a MIDI thread, or on the audio thread. The message has the time of the engine's stream. */
    void notePlayed (const String& input, const juce::MidiMessage& m)
    {
        const double at = placeOf (m.getTimeStamp());
        const juce::SpinLock::ScopedLockType sl (playersLock);
        for (auto& [id, p] : players)
            if (std::any_of (p.inputs.begin(), p.inputs.end(), [&] (auto& s) { return (s.id == input || (s.id == allMidi && input != computerKeys)) && s.lets (m.getChannel()); }))
            {
                if (p.heard)
                {
                    p.plugin->play (m);
                    padsOf.play (id, m, at, true);
                }
                if (at > -1 && p.armed && played.size() < 200000)
                    played.push_back ({ id, m, at });
                toOthers.push (id, m);
            }
    }

    /** On an audio thread: a pad that is held was played once more. */
    void repeated (const String& pad, int note, const juce::MidiMessage& m, double at)
    {
        juce::ignoreUnused (note);
        const juce::SpinLock::ScopedLockType sl (playersLock);
        const auto i = padsOf.all.find (pad);
        if (i == padsOf.all.end())
            return;
        const auto& rack = i->second.rack;
        // the others only have to know whether it cuts them off
        if (m.isNoteOn() && i->second.choke > 0)
            padsOf.play (rack, m, -2, false, pad);
        const auto p = players.find (rack);
        if (p == players.end())
            return;
        if (hearsRecording && at >= 0 && p->second.armed && played.size() < 200000)
        {
            if (auto* c = edit->getTransport().getCurrentPlaybackContext(); c != nullptr && running.loop.isActive())
            {
                const auto length = running.loop.length();      // this place as if the loop did not go back
                at += std::round ((c->getUnloopedPosition().inSeconds() - at) / length) * length;
            }
            played.push_back ({ rack, m, at, true });
        }
        toOthers.push (rack, m);
    }

    /** Hands over on the message thread what is played into the tracks. */
    struct ToOthers : private juce::AsyncUpdater
    {
        explicit ToOthers (EngineBridge& b) : owner (b)     {}
        ~ToOthers() override                                { cancelPendingUpdate(); }
        void push (const String& track, const juce::MidiMessage& m)
        {
            {
                const juce::ScopedLock sl (lock);
                if (waiting.size() < 10000)
                    waiting.emplace_back (track, m);
            }
            triggerAsyncUpdate();
        }
    private:
        EngineBridge& owner;
        juce::CriticalSection lock;
        std::vector<std::pair<String, juce::MidiMessage>> waiting;
        void handleAsyncUpdate() override
        {
            std::vector<std::pair<String, juce::MidiMessage>> now;
            {
                const juce::ScopedLock sl (lock);
                now.swap (waiting);
            }
            if (owner.onPlayed && ! now.empty())
                owner.onPlayed (now);
        }
    };
    ToOthers toOthers { owner };
    std::atomic<bool> hearsRecording { false };

    std::vector<Played> playedInto (const String& track)
    {
        std::vector<Played> out;
        const juce::SpinLock::ScopedLockType sl (playersLock);
        std::copy_if (played.begin(), played.end(), std::back_inserter (out), [&] (auto& p) { return p.track == track; });
        for (auto& p : out)
            if (! p.exact)
                p.at -= pluginsLate;
        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.at < b.at; });
        return out;
    }

    struct NoteSoFar : edits::PlayedNote { bool held = false; };
    /** The same, but only what is recorded, and where it lies in the song. */
    std::vector<NoteSoFar> recordedNotes (const String& track, double began, double ended)
    {
        std::vector<NoteSoFar> out;
        const auto& loop = running.loop;
        for (auto n : playedNotes (track, began, ended))
        {
            const auto from = tempo.secondsAt (n.start), lasts = tempo.secondsAt (n.start + n.length) - from;
            if (running.quickPunch && std::none_of (running.punches.begin(), running.punches.end(), [&] (auto& p) { return from >= p.first && from < p.second; }))
                continue;
            if (loop.isActive())
            {
                const auto at = loop.wrap (from);
                n.start = tempo.beatAt (at);
                n.length = tempo.beatAt (juce::jmin (at + lasts, loop.to)) - n.start;
            }
            out.push_back (n);
        }
        return out;
    }

    /** What was played into a track from there to the end of the recording. A key that was down already begins there. */
    std::vector<NoteSoFar> playedNotes (const String& track, double began, double ended)
    {
        std::vector<NoteSoFar> out;
        const auto add = [&] (const Played& on, double to, bool held)
        {
            const auto from = juce::jmax (began, on.at);
            to = juce::jmin (to, ended);
            if (on.at <= ended && to > began)
                out.push_back ({ { on.message.getNoteNumber(), on.message.getVelocity(), tempo.beatAt (from), juce::jmax (0.02, tempo.beatAt (to) - tempo.beatAt (from)) }, held });
        };
        std::map<std::pair<int, int>, Played> down;
        for (auto& p : playedInto (track))
        {
            if (! p.message.isNoteOnOrOff())
                continue;
            const std::pair key { p.message.getChannel(), p.message.getNoteNumber() };
            if (const auto on = down.find (key); on != down.end())      // the same key again ends it, too
            {
                add (on->second, p.at, false);
                down.erase (on);
            }
            if (p.message.isNoteOn())
                down.emplace (key, p);
        }
        for (auto& [key, on] : down)
            add (on, ended, true);
        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.start < b.start; });
        return out;
    }

    std::vector<edits::PlayedControl> playedControls (const String& track, double began)
    {
        std::vector<edits::PlayedControl> out;
        for (auto& p : playedInto (track))
        {
            if (p.at < began || p.at > stoppedAt)
                continue;
            auto& m = p.message;
            const auto beat = tempo.beatAt (p.at);
            if (m.isPitchWheel())                                               out.push_back ({ "bend", beat, m.getPitchWheelValue() / 16384.0 });
            else if (m.isChannelPressure())                                     out.push_back ({ "pressure", beat, m.getChannelPressureValue() / 127.0 });
            else if (m.isController() && m.getControllerNumber() < 120)         out.push_back ({ String (m.getControllerNumber()), beat, m.getControllerValue() / 127.0 });
        }
        return out;
    }

    /** The input of a track that is armed or heard: how loud it is, and its wave while it is recorded. */
    struct InputLane
    {
        String track;
        std::vector<int> channels;
        std::atomic<float> level { 0 };
        Loudness loudness;
        juce::AbstractFifo fifo { 4096 };
        std::vector<LivePeak> peaks = std::vector<LivePeak> (4096);
        LivePeak now;
        int count = 0;
    };
    juce::SpinLock lanesLock;
    std::vector<std::shared_ptr<InputLane>> lanes;
    std::map<String, Stream> streams;
    StreamSink* sink = nullptr;
    struct Outgoing { std::shared_ptr<StreamMix> mix; double age = 0; bool shown = false; };
    std::vector<Outgoing> outgoing;             ///< under lanesLock
    double dueNext = 0;

    void applyInputs()
    {
        std::vector<std::shared_ptr<InputLane>> fresh;
        for (auto& [track, input] : inputs)
            if (auto channels = owner.channelsOf (input.id); ! channels.empty())
            {
                const auto old = std::find_if (lanes.begin(), lanes.end(), [&t = track, &channels] (auto& l) { return l->track == t && l->channels == channels; });
                if (old != lanes.end())
                    fresh.push_back (*old);
                else
                {
                    fresh.push_back (std::make_shared<InputLane>());
                    fresh.back()->track = track;
                    fresh.back()->channels = std::move (channels);
                }
            }
        const juce::SpinLock::ScopedLockType sl (lanesLock);
        lanes.swap (fresh);
    }

    void blockBegins (const float* const* in, int numIn, int n, double r, double early)
    {
        // when this will be heard. Blocks are made in bursts, so that is smoothed
        const auto now = monotonicMs() + early * 1000;
        dueNext += 1000.0 * liveBlock.cardCount / juce::jmax (1.0, liveBlock.rate);
        dueNext = std::abs (now - dueNext) > 30 ? now : dueNext + (now - dueNext) * 0.05;

        auto& b = liveBlock;
        if (b.card.getNumChannels() < numIn || b.card.getNumSamples() < n)
            b.card.setSize (juce::jmax (numIn, b.card.getNumChannels()), juce::jmax (n, b.card.getNumSamples()));
        b.channels = in != nullptr ? numIn : 0;
        for (int c = 0; c < b.channels; ++c)
            if (in[c] != nullptr)
                b.card.copyFrom (c, 0, in[c], n);
            else
                b.card.clear (c, 0, n);
        b.cardCount = n;
        // the same sum as in the engine, see EditPlaybackContext::updateReferenceSampleRange
        const double percent = speed;
        b.fit (percent != 0 ? juce::roundToInt (n * (1.0 + percent * 0.01)) : n);
        b.rate = r;
        b.made = dueNext;
        b.due = dueNext + soundDelay * 1000;
        ++b.serial;
        {
            const juce::SpinLock::ScopedLockType sl (straightIn->lock);
            straightIn->audio.clear();
        }

        const juce::SpinLock::ScopedTryLockType sl (lanesLock);
        if (sl.isLocked())
        {
            for (auto& l : lanes)
                measure (*l, n, r);
            for (auto& o : outgoing)
            {
                o.mix->audio.clear();
                o.age = 1000.0 * n / r;
            }
        }
        if (in == nullptr)
            return;
        const juce::SpinLock::ScopedTryLockType ll (listenerLock);
        if (ll.isLocked() && listener)
            listener (in, numIn, n, r);
    }
    juce::SpinLock listenerLock;
    std::function<void (const float* const*, int, int, double)> listener;
    std::atomic<double> cardDelay { 0 };        ///< seconds from the instrument to the program
    std::atomic<double> soundDelay { 0 };       ///< seconds from the program through plugins and card to the loudspeaker
    std::atomic<double> speed { 0 };            ///< percent, see setSpeed()
    void measureDelays()
    {
        auto* d = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
        const auto rate = juce::jmax (1.0, d != nullptr ? d->getCurrentSampleRate() : 1.0);
        cardDelay = d != nullptr ? d->getInputLatencyInSamples() / rate : 0.0;
        auto* c = edit->getTransport().getCurrentPlaybackContext();
        soundDelay = d != nullptr ? (d->getOutputLatencyInSamples() + (c != nullptr ? c->getLatencySamples() : 0)) / rate : 0.0;
    }

    void measure (InputLane& l, int n, double r)
    {
        const auto began = ahead.madeUpTo() - cardDelay;
        const float* both[2] {};
        for (size_t c = 0; c < 2; ++c)
            if (const auto from = l.channels[juce::jmin (c, l.channels.size() - 1)]; from < liveBlock.channels)
                both[c] = liveBlock.card.getReadPointer (from);
        l.loudness.add (both, 2, 0, n, r);
        for (int i = 0; i < n; ++i)
        {
            for (size_t c = 0; c < 2; ++c)
            {
                const auto from = l.channels[juce::jmin (c, l.channels.size() - 1)];
                const auto x = from < liveBlock.channels ? liveBlock.card.getSample (from, i) : 0.0f;
                l.now.low[c] = l.count == 0 ? x : juce::jmin (l.now.low[c], x);
                l.now.high[c] = l.count == 0 ? x : juce::jmax (l.now.high[c], x);
                if (std::abs (x) > l.level)
                    l.level = std::abs (x);
            }
            if (++l.count < livePeakSize)
                continue;
            l.count = 0;
            l.now.time = (float) (began + (i + 1 - livePeakSize) / r);
            if (! hearsRecording)
                continue;
            const auto w = l.fifo.write (1);
            w.forEach ([&] (int at) { l.peaks[(size_t) at] = l.now; });
        }
    }

    void blockEnds (float* const* out, int numOut, int n, double r)
    {
        {
            const juce::SpinLock::ScopedLockType sl (straightIn->lock);
            for (int c = 0; c < 2; ++c)
                if (const int to = masterChannels[c]; to >= 0 && to < numOut && out[to] != nullptr)
                    juce::FloatVectorOperations::add (out[to], straightIn->audio.getReadPointer (c), juce::jmin (n, straightIn->audio.getNumSamples()));
        }
        const juce::SpinLock::ScopedTryLockType sl (lanesLock);
        if (sl.isLocked())
            for (auto& o : outgoing)
                if (o.shown)
                    show->sound (o.mix->remote, o.mix->audio, juce::jmin (n, o.mix->audio.getNumSamples()), r, liveBlock.due);
        if (sl.isLocked() && sink != nullptr)
            for (auto& o : outgoing)
                if (! o.shown)
                    sink->stream (o.mix->remote, o.mix->audio, juce::jmin (n, o.mix->audio.getNumSamples()), r, o.age + cardDelay * 1000);
    }

    /** What tracks past the master play. */
    std::shared_ptr<StreamMix> straightIn = [] { auto m = std::make_shared<StreamMix>(); m->audio.clear(); return m; }();
    std::atomic<int> masterChannels[2] { { 0 }, { 1 } };
    bool goesPast (const String& id) const
    {
        const auto own = straight.find (id);
        return pastMaster.count (id) != 0 && (own == straight.end() || own->second == owner.getMasterOutput().id);
    }

    /** The taps at the ends of the tracks, and what they feed. */
    te::Plugin::Ptr masterTap;
    void applyStreams()
    {
        std::vector<Outgoing> fresh;
        std::map<String, std::vector<std::shared_ptr<StreamMix>>> fed;
        for (auto& [remote, s] : streams)
        {
            Outgoing o;
            o.mix = std::make_shared<StreamMix>();
            o.mix->remote = remote;
            o.mix->audio.clear();
            for (auto& t : s.tracks)
                if (const auto i = inputs.find (t); ! s.master || (i != inputs.end() && i->second.onlyOthers))      // otherwise the master has it already
                    fed[t].push_back (o.mix);
            if (s.master)
                fed[Document::masterId].push_back (o.mix);
            fresh.push_back (std::move (o));
        }
        if (show != nullptr)
            for (auto& id : showSound)
                if (tracks.count (id) != 0)
                {
                    Outgoing o;
                    o.mix = std::make_shared<StreamMix>();
                    o.mix->remote = id;
                    o.mix->audio.clear();
                    o.shown = true;
                    fed[id].push_back (o.mix);
                    fresh.push_back (std::move (o));
                }
        for (auto& [id, entry] : tracks)
        {
            const auto input = inputs.find (id);
            const bool past = goesPast (id), silent = past || (input != inputs.end() && input->second.onlyOthers);
            if (past)
                fed[id].push_back (straightIn);
            auto& tap = entry.track == nullptr ? masterTap : entry.tap;
            const bool wanted = fed.count (id) != 0 || silent;
            if (wanted && tap == nullptr)
            {
                if ((tap = edit->getPluginCache().createNewPlugin (TapPlugin::xmlTypeName, {})) == nullptr)
                    continue;
                auto& t = static_cast<TapPlugin&> (*tap);
                t.block = &liveBlock;
                t.fader = entry.track == nullptr ? edit->getMasterVolumePlugin().get() : nullptr;
                t.silent = silent;
                listOf (entry).insertPlugin (tap, -1, nullptr);
            }
            if (tap == nullptr)
                continue;
            auto& t = static_cast<TapPlugin&> (*tap);
            t.set (wanted ? fed[id] : std::vector<std::shared_ptr<StreamMix>>());
            t.silent = silent;
            if (! wanted)
            {
                tap->deleteFromParent();
                tap = nullptr;
            }
            for (auto& [sendId, s] : entry.sends)
                if (s.plugin != nullptr)
                    s.plugin->setEnabled (s.on && ! silent);
        }
        if (! fresh.empty())
            edit->getTransport().ensureContextAllocated();
        const juce::SpinLock::ScopedLockType sl (lanesLock);
        outgoing.swap (fresh);
    }

    void applyLive()
    {
        applyInputs();
        for (auto& [id, entry] : tracks)
            syncFill (entry, id);
        applyStreams();
        muteClips();
        applyAhead();
        measureDelays();
    }
    std::set<String> pastMaster, only;

    void pluginGoes (InsertEntry& i)
    {
        i.hands = nullptr;
        for (auto l = lines.begin(); l != lines.end();)
            l = l->first.parent == i.data.id ? lines.erase (l) : std::next (l);
        if (i.instance != nullptr && owner.onPluginRemoved)
            owner.onPluginRemoved (i.data.id);
    }

    void remove (InsertEntry& i)
    {
        pluginGoes (i);
        retire (i);
        if (i.fader != nullptr)
            i.fader->deleteFromParent();
        if (i.plugin != nullptr)
            i.plugin->deleteFromParent();
    }

    //==============================================================================
    std::map<automation::Target, automation::Line> lines;       ///< the automation that the engine has now
    std::set<automation::Target> held;                          ///< controls that somebody here is moving

    /** A knob of the built-in sampler, which are called p0, p1 and so on. */
    std::pair<SamplerPlugin*, int> samplerKnob (const automation::Target& t)
    {
        auto* i = findInsert (t.parent);
        auto* s = i != nullptr ? dynamic_cast<SamplerPlugin*> (i->plugin.get()) : nullptr;
        const int knob = t.key.startsWithChar ('p') ? t.key.substring (1).getIntValue() : -1;
        if (s == nullptr || ! juce::isPositiveAndBelow (knob, SamplerPlugin::numKnobs) || s->knobs[(size_t) knob] == nullptr)
            return { nullptr, -1 };
        return { s, knob };
    }

    te::AutomatableParameter* parameterFor (const automation::Target& t)
    {
        if (auto track = tracks.find (t.parent); track != tracks.end())
        {
            auto* v = volumeOf (track->second);
            return v == nullptr ? nullptr : t.key == "volume" ? v->volParam.get() : v->panParam.get();
        }
        for (auto& [id, track] : tracks)
            if (const auto s = track.sends.find (t.parent); s != track.sends.end())
                return s->second.get().gain.get();
        if (auto* i = findInsert (t.parent); i != nullptr && i->instance != nullptr)
            for (auto* p : i->instance->getParameters())
                if (keyOf (*p) == t.key)
                    return i->plugin->getAutomatableParameterByID (String (p->getParameterIndex())).get();      // the engine's name for it
        if (const auto [s, knob] = samplerKnob (t); s != nullptr)
            return s->knobs[(size_t) knob];
        return nullptr;
    }

    /** The document counts from 0 to 1, the engine's pan from -1 to 1. */
    static float toEngine (const automation::Target& t, double value, bool ofTrack)
    {
        return (float) (ofTrack && t.key == "pan" ? value * 2 - 1 : value);
    }

    void syncAutomation (const Document& d, bool tempoChanged)
    {
        auto wanted = automation::allLines (d);
        for (auto& t : held)
            wanted.erase (t);

        for (auto i = lines.begin(); i != lines.end();)
        {
            if (wanted.count (i->first) != 0)
            {
                ++i;
                continue;
            }
            const auto target = i->first;
            i = lines.erase (i);
            if (auto* p = parameterFor (target))
            {
                p->getCurve().clear();
                p->updateStream();
                if (held.count (target) == 0)
                    p->setParameter (toEngine (target, resting (d, target), tracks.count (target.parent) != 0), juce::sendNotificationSync);
            }
        }

        for (auto& [target, line] : wanted)
        {
            const auto has = lines.find (target);
            if (has != lines.end() && has->second == line && ! tempoChanged)
                continue;
            auto* p = parameterFor (target);
            if (p == nullptr)
                continue;           // the plugin is not on this computer
            auto& curve = p->getCurve();
            curve.clear();
            for (auto& point : line)
                curve.addPoint (timeOf (point.beat), toEngine (target, point.value, tracks.count (target.parent) != 0), 0);
            p->updateStream();          // now, not in a moment
            lines[target] = line;
        }
    }

    double resting (const Document& d, const automation::Target& t)
    {
        if (const auto v = automation::restingValue (d, t))
            return *v;
        if (auto* i = findInsert (t.parent))
            if (const auto u = i->untouched.find (t.key); u != i->untouched.end())
                return u->second;
        return 0;
    }

    juce::AudioProcessorParameter* knobFor (const automation::Target& t)
    {
        if (auto* i = findInsert (t.parent); i != nullptr && i->instance != nullptr)
            for (auto* p : i->instance->getParameters())
                if (keyOf (*p) == t.key)
                    return p;
        return nullptr;
    }

    //==============================================================================
    struct { int done = 0, all = 0; } opening;  // plugins in this sync()
    std::set<String> failed;                    // plugins that could not be opened

    InsertEntry create (const Entity& e)
    {
        InsertEntry i;
        i.data = e;
        const auto effect = e.str ("effect");

        const auto ref = PluginRef::parse (effect);
        if (! ref)
        {
            if (Effect::find (effect) != nullptr)
            {
                i.plugin = edit->getPluginCache().createNewPlugin (engineTypeOf (effect), {});
                if (auto* s = dynamic_cast<SamplerPlugin*> (i.plugin.get()))
                    s->tempoNow = tempoNow;
            }
            return i;
        }

        const auto description = library != nullptr ? library->find (*ref) : nullptr;
        if (description == nullptr || failed.count (effect) != 0)
            return i;
        engine.getPluginManager().knownPluginList.addType (*description);
        if (owner.onOpening && opening.done < opening.all)
            owner.onOpening (description->name, opening.done++, opening.all);

        i.plugin = edit->getPluginCache().createNewPlugin (te::ExternalPlugin::xmlTypeName, *description);
        if (auto* external = dynamic_cast<te::ExternalPlugin*> (i.plugin.get()))
        {
            external->initialiseFully();
            i.instance = external->getAudioPluginInstance();
        }
        if (i.instance == nullptr)
        {
            i.plugin = nullptr;
            failed.insert (effect);     // not again and again
            return i;
        }
        startFrom (i);
        i.createdAt = monotonicMs();
        i.hands = std::make_unique<Hands> (*i.instance);
        return i;
    }

    static void startFrom (InsertEntry& i)
    {
        i.saveTo (i.pristine);
        remember (i);
        i.untouched = i.known;
    }

    void openAra (InsertEntry& i)
    {
        i.ara = AraTrack::open (*i.instance);
        if (i.ara == nullptr)
            return;
        juce::ValueTree v (te::IDs::PLUGIN);
        v.setProperty (te::IDs::type, AraFader::xmlTypeName, nullptr);
        i.fader = edit->getPluginCache().createNewPlugin (v);
        startFrom (i);
        i.ara->onPlay = [this] (bool on) { juce::MessageManager::callAsync ([this, on, a = std::weak_ptr<int> (alive)] { if (! a.expired() && owner.onLinkPlay) owner.onLinkPlay (on); }); };
        i.ara->onPosition = [this] (double t) { juce::MessageManager::callAsync ([this, t, a = std::weak_ptr<int> (alive)] { if (! a.expired() && owner.onAraPosition) owner.onAraPosition (juce::jmax (0.0, tempo.beatAt (t))); }); };
    }

    static String keyOf (const juce::AudioProcessorParameter& p)
    {
        auto* h = dynamic_cast<const juce::HostedAudioProcessorParameter*> (&p);
        return h != nullptr ? h->getParameterID() : String (p.getParameterIndex());
    }

    /** Takes what the plugin has now as the starting point for noticing changes. */
    static void remember (InsertEntry& i)
    {
        for (auto* p : i.instance->getParameters())
            i.known[keyOf (*p)] = p->getValue();
        i.saveTo (i.lastState);
        i.knownRest = i.restOf (i.lastState, &i.readable);
    }

    void syncPlugin (const Document& d, InsertEntry& i)
    {
        PluginData want;
        want.state = d.find (i.data.id)->str ("state");
        want.origin = d.find (i.data.id)->str ("origin");
        for (auto* p : d.childrenOf (i.data.id))
            if (p->type == "param")
                want.knobs[p->str ("key")] = p->num ("value");
        if (want == i.applied)
            return;

        // What it came with is its beginning, not what the plugin would start with by itself.
        // The file may still be on its way; sync() runs again when it is here.
        bool otherStart = false;
        if (want.origin != i.applied.origin)
        {
            juce::MemoryBlock chunk;
            if (want.origin.isNotEmpty() && fileFor (want.origin).loadFileAsData (chunk) && ! chunk.isEmpty())
            {
                i.load (chunk);
                i.setAt = monotonicMs();
                startFrom (i);
                otherStart = true;
            }
            else
                want.origin = i.applied.origin;
        }

        // An undo can take back the first touch of a knob. What it was before is only in the state.
        const bool released = std::any_of (i.applied.knobs.begin(), i.applied.knobs.end(), [&] (auto& k) { return want.knobs.count (k.first) == 0; });
        const bool otherState = otherStart ? want.state != want.origin : want.state != i.applied.state;
        std::map<String, double> back;

        if (released || otherState)
        {
            const bool here = want.state.isEmpty() || fileFor (want.state).existsAsFile();
            if (! here)
                want.state = i.applied.state;

            if (here || released)
            {
                juce::MemoryBlock chunk;
                if (want.state.isEmpty() || ! fileFor (want.state).loadFileAsData (chunk) || chunk.isEmpty())
                    chunk = i.pristine;
                i.load (chunk);
                i.setAt = monotonicMs();
                remember (i);
                // Every knob that anybody turned is in the document. The others are where they were at the start,
                // even if the state was taken while they were not.
                for (auto* p : i.instance->getParameters())
                    if (i.readable || isKnob (*p))
                        back[keyOf (*p)] = i.untouched[keyOf (*p)];
            }
        }

        for (auto* p : i.instance->getParameters())
        {
            const auto key = keyOf (*p);
            if (lines.count ({ i.data.id, key }) != 0)
                continue;               // it follows its line
            const auto& from = want.knobs.count (key) != 0 ? want.knobs : back;
            if (const auto k = from.find (key); k != from.end() && std::abs (i.known[key] - (float) k->second) > smallestTurn)
            {
                p->setValue ((float) k->second);
                i.setAt = monotonicMs();
                i.known[key] = p->getValue();
            }
        }
        i.applied = want;
    }

    static constexpr float smallestTurn = 2.0e-6f;      // the document keeps six decimals

    InsertEntry* findInsert (const String& id)
    {
        for (auto& [trackId, t] : tracks)
            for (auto& i : t.inserts)
                if (i.data.id == id)
                    return &i;
        return nullptr;
    }

    /** Several pads may play the same file, and it may not be here yet: then this runs again when it is. */
    void loadSound (SamplerPlugin& s, int layer, const String& name, const Entity& e)
    {
        const auto& knobs = Effect::find (pads::sampler)->knobs;
        const auto from = knobs[SamplerKnob::start].toValue (e.num (("p" + String ((int) SamplerKnob::start)).toRawUTF8())) / 100,
                   to = knobs[SamplerKnob::end].toValue (e.num (("p" + String ((int) SamplerKnob::end)).toRawUTF8())) / 100;
        auto& loaded = s.files[(size_t) layer];
        if (loaded == name && (s.sampler.getSound (layer) == nullptr || s.sampler.getSound (layer)->holds (from, to)))
            return;
        std::shared_ptr<const Sampler::Sound> sound;
        if (name.isNotEmpty())
        {
            auto& known = sounds[name];
            for (auto& k : known)
                if (const auto there = k.lock(); there != nullptr && there->holds (from, to))
                    sound = there;
            if (sound == nullptr)
            {
                if (const auto file = fileFor (name); file.existsAsFile())
                    sound = Sampler::Sound::read (file, from, to);
                if (sound != nullptr)
                    known.push_back (sound);
            }
        }
        s.sampler.setSound (sound, layer);
        for (auto& [n, parts] : sounds)
            std::erase_if (parts, [] (auto& x) { return x.expired(); });
        std::erase_if (sounds, [] (auto& x) { return x.second.empty(); });
        loaded = sound != nullptr ? name : String();
    }
    std::map<String, std::vector<std::weak_ptr<const Sampler::Sound>>> sounds;      ///< of a long file there may be several parts

    void applyKnobs (const Document& d, te::Plugin& p, const Entity& e)
    {
        if (auto* s = dynamic_cast<SamplerPlugin*> (&p))
        {
            s->apply (d, e, [&] (int i) { const automation::Target t { e.id, "p" + String (i) }; return lines.count (t) != 0 || held.count (t) != 0; });
            return p.setEnabled (e.flag ("on"));
        }
        auto& knobs = Effect::find (e.str ("effect"))->knobs;
        const auto value = [&] (int i) { return (float) knobs[(size_t) i].toValue (e.num (("p" + String (i)).toRawUTF8())); };
        const auto set = [] (te::AutomatableParameter& parameter, float v) { parameter.setParameter (v, juce::sendNotificationSync); };

        if (auto* eq = dynamic_cast<te::EqualiserPlugin*> (&p))
        {
            eq->setLowGain (value (0));     eq->setLowFreq (value (1));
            eq->setMidGain1 (value (2));    eq->setMidFreq1 (value (3));
            eq->setHighGain (value (4));    eq->setHighFreq (value (5));
        }
        else if (auto* comp = dynamic_cast<te::CompressorPlugin*> (&p))
        {
            set (*comp->thresholdGain.parameter, juce::Decibels::decibelsToGain (value (0)));
            set (*comp->ratio.parameter, 1.0f / value (1));       // the engine wants the slope
            set (*comp->attackMs.parameter, value (2));
            set (*comp->releaseMs.parameter, value (3));
            set (*comp->outputDb.parameter, value (4));
        }
        else if (auto* delay = dynamic_cast<te::DelayPlugin*> (&p))
        {
            delay->lengthMs = juce::roundToInt (value (0));
            set (*delay->feedbackDb, value (1));
            set (*delay->mixProportion, value (2) / 100.0f);
        }
        else if (auto* reverb = dynamic_cast<te::ReverbPlugin*> (&p))
        {
            reverb->setRoomSize (value (0) / 100.0f);
            reverb->setDamp (value (1) / 100.0f);
            reverb->setWidth (value (2) / 100.0f);
            reverb->setWet (value (3) / 100.0f);
            reverb->setDry (1.0f - value (3) / 100.0f);
        }
        p.setEnabled (e.flag ("on"));
    }

    //==============================================================================
    void linkRequestedStartStopChange (bool playing) override   { if (owner.onLinkPlay) owner.onLinkPlay (playing); }
    void linkConnectionChanged() override                       {}

    void linkRequestedTempoChange (double newBpm) override
    {
        // with a tempo curve the others follow Torch
        if (tempo.isConstant() && std::abs (newBpm - tempo.bpmAt (0)) > 0.001 && owner.onLinkTempo)
            owner.onLinkTempo (newBpm);
    }

    double beatNow() const
    {
        Ahead::Place p;
        const bool known = edit->getTransport().isPlaying() && ahead.heard (p) && p.playing;
        return tempo.beatAt (known ? p.time : edit->getTransport().getPosition().inSeconds());
    }

    /** The tempo at the playhead, for the other programs. */
    void tellLink()
    {
        auto& link = edit->getAbletonLink();
        if (const auto now = tempo.bpmAt (beatNow()); link.isEnabled() && std::abs (now - toldLink) > 0.02)
            link.requestTempoChange (toldLink = now);
    }
    double toldLink = 0;

    void linkRequestedPositionChange (te::BeatDuration adjustment) override     // audio thread
    {
        if (auto* context = edit->getTransport().getCurrentPlaybackContext())
        {
            auto& map = edit->tempoSequence;
            context->postPosition (map.toTime (map.toBeats (context->getPosition()) + adjustment));
        }
    }

    static void setUpSynth (te::Plugin& p)
    {
        // a plain, soft sound; the default envelope leaves a click at the end of notes
        if (auto* synth = dynamic_cast<te::FourOscPlugin*> (&p))
        {
            synth->oscParams[0]->waveShapeValue = 3;
            synth->ampAttack->setParameter (0.004f, juce::dontSendNotification);
            synth->ampRelease->setParameter (0.08f, juce::dontSendNotification);
            synth->masterLevel->setParameter (-9.0f, juce::dontSendNotification);
        }
    }

    te::TimePosition timeOf (double beat) const     { return te::TimePosition::fromSeconds (tempo.secondsAt (juce::jmax (0.0, beat))); }
};

EngineBridge::EngineBridge (std::function<juce::File (const String&)> f, bool openAudioDevice, const PluginLibrary* library)
    : impl (std::make_unique<Impl> (*this, std::move (f), openAudioDevice, library)) {}

EngineBridge::~EngineBridge() = default;

void EngineBridge::turnFaders (const Document& d, const std::set<String>& ids)
{
    for (auto& id : ids)
        if (auto* t = d.find (id))
            impl->turnFader (*t);
}

void EngineBridge::sync (const Document& d)
{
    impl->sync (d);
    impl->keepPluginsRunning();
}

void EngineBridge::endAt (double seconds)        { impl->end = seconds > 0 ? seconds : 1.0e9; }

void EngineBridge::setSolo (std::set<String> ids)
{
    impl->solo = std::move (ids);
    impl->applyMutes();
    impl->edit->updateMuteSoloStatuses();
}

void EngineBridge::play (double beat)
{
    auto& t = impl->edit->getTransport();
    impl->ahead.willJump();
    impl->midiOuts.silence();
    if (t.isPlaying())
        t.stop (false, false);
    impl->applyLoop();
    impl->setCountIn (0, 0);
    t.setPosition (impl->timeOf (impl->loop.contain (beat)));
    t.play (false);
}

void EngineBridge::setLoop (const Loop& l)
{
    if (l == impl->loop)
        return;
    impl->loop = l;
    if (isPlaying() && ! isRecording())
        impl->applyLoop();
}

bool EngineBridge::record (double beat, bool quickPunch, double countIn)
{
    auto& t = impl->edit->getTransport();
    const bool playing = t.isPlaying();
    if (! playing)
        impl->applyLoop();
    const auto loop = t.looping ? impl->loopInSeconds() : Loop();
    if (loop.isActive() && loop.length() < shortestRecordedLoop)
        return false;
    impl->recordingFolder.createDirectory();
    static_cast<Behaviour&> (impl->engine.getEngineBehaviour()).quickPunch = quickPunch;
    impl->applyArmed();
    if (! playing)
        t.setPosition (impl->timeOf (beat));
    impl->alignInputs();
    {
        const juce::SpinLock::ScopedLockType sl (impl->playersLock);
        impl->played.clear();
        impl->played.reserve (4096);
    }
    for (auto& l : impl->lanes)
        l->fifo.read (l->fifo.getNumReady()).forEach ([] (int) {});
    impl->hearsRecording = true;
    impl->running = { quickPunch, false, loop, playing ? impl->unlooped() : loop.isActive() ? loop.from : impl->timeOf (beat).inSeconds(), {} };
    if (! playing)
        impl->setCountIn (loop.isActive() ? impl->tempo.beatAt (loop.from) : juce::jmax (0.0, beat), juce::jmin (longestCountIn, countIn));
    impl->beginCatching();
    t.record (false);
    impl->hearsRecording = t.isRecording();
    if (! impl->hearsRecording)
    {
        impl->dropCaptures();
        impl->muteClips();
    }
    return t.isRecording();
}

void EngineBridge::punch (bool in)
{
    auto& r = impl->running;
    if (! isRecording() || ! r.quickPunch || r.in == in)
        return;
    r.in = in;
    const auto now = impl->unlooped();
    if (in)
        r.punches.push_back ({ r.punches.empty() && now - r.began < 0.1 ? r.began : now, 1.0e12 });
    else
        r.punches.back().second = now;
    impl->muteClips();
}

bool EngineBridge::isQuickPunching() const          { return isRecording() && impl->running.quickPunch; }
void EngineBridge::stopRecording()
{
    punch (false);
    impl->endLoopedRecording();
    impl->edit->getTransport().stopRecording (false);
}
bool EngineBridge::isRecording() const              { return impl->edit->getTransport().isRecording(); }
void EngineBridge::setRecordingFolder (const juce::File& f)     { impl->recordingFolder = f; }
void EngineBridge::setClick (bool on)               { impl->clickOn = on; impl->applyClick(); }
bool EngineBridge::isClickOn() const                { return impl->clickOn; }
const ClickSettings& EngineBridge::clickSettings() const        { return impl->click; }
void EngineBridge::setClickSettings (const ClickSettings& s)    { impl->click = s; impl->applyClick(); }

void EngineBridge::setInputs (std::map<String, TrackInput> i, bool again)
{
    if (! again && i == impl->inputs)
        return;
    // a key that is held while the track stops listening would sound for ever
    for (auto& [track, was] : impl->inputs)
        if (const auto now = i.find (track); impl->isMidi (was.id) && (now == i.end() || now->second.id != was.id || now->second.channel != was.channel || ! (now->second.sources == was.sources)))
            endNotes (track);
    impl->inputs = std::move (i);
    if (impl->allMidi.isEmpty())
        for (auto& m : impl->engine.getDeviceManager().getMidiInDevices())
            if (dynamic_cast<te::VirtualMidiInputDevice*> (m.get()) != nullptr)
                impl->allMidi = m->getDeviceID();
    impl->applyArmed();
    impl->applyLive();
}

float EngineBridge::takeInputLevel (const String& track)
{
    for (auto& l : impl->lanes)
        if (l->track == track)
            return l->level.exchange (0.0f);
    return 0;
}

std::vector<EngineBridge::LivePeak> EngineBridge::takeLivePeaks (const String& track)
{
    std::vector<LivePeak> out;
    for (auto& l : impl->lanes)
        if (l->track == track)
            l->fifo.read (l->fifo.getNumReady()).forEach ([&] (int i) { out.push_back (l->peaks[(size_t) i]); });
    if (const auto c = impl->captures.find (track); c != impl->captures.end())
        c->second->fifo.read (c->second->fifo.getNumReady()).forEach ([&] (int i) { out.push_back (c->second->peaks[(size_t) i]); });
    return out;
}

void EngineBridge::setStreams (std::map<String, Stream> s, StreamSink& to)
{
    if (s == impl->streams && impl->sink == &to)
        return;
    {
        const juce::SpinLock::ScopedLockType sl (impl->lanesLock);
        impl->sink = &to;
    }
    impl->streams = std::move (s);
    impl->applyStreams();
    impl->applyAhead();
}

void EngineBridge::setShow (std::set<String> sound, std::set<String> notes, ShowSink* to)
{
    if (sound == impl->showSound && notes == impl->showNotes && to == impl->show)
        return;
    {
        const juce::SpinLock::ScopedLockType sl (impl->lanesLock);
        impl->outgoing.clear();                 // until applyStreams() is done
        impl->show = to;
    }
    impl->showSound = std::move (sound);
    impl->showNotes = std::move (notes);
    impl->applyStreams();
    for (auto& [id, entry] : impl->tracks)
        impl->syncMidiOut (entry, id);
}

void EngineBridge::setPastMaster (std::set<String> t)
{
    if (t == impl->pastMaster)
        return;
    impl->pastMaster = std::move (t);
    impl->applyStreams();
    impl->applyMutes();
}

void EngineBridge::setOnly (std::set<String> t)
{
    if (t == impl->only)
        return;
    impl->only = std::move (t);
    impl->applyClick();
    impl->applyMutes();
    impl->edit->updateMuteSoloStatuses();
}

std::vector<EngineBridge::MidiTarget> EngineBridge::getMidiOutputs (juce::StringArray& names)
{
    std::vector<MidiTarget> out;
    for (auto& d : MidiOuts::available())
    {
        out.push_back ({ d.identifier, 1 });
        names.add (d.name);
    }
    return out;
}

void EngineBridge::setMidiTargets (std::map<String, std::vector<MidiTarget>> t)      { impl->midiTargets = std::move (t); }
MidiOuts& EngineBridge::midiOuts()                                      { return impl->midiOuts; }

void EngineBridge::setInputListener (std::function<void (const float* const*, int, int, double)> f)
{
    const juce::SpinLock::ScopedLockType sl (impl->listenerLock);
    impl->listener.swap (f);
}

std::vector<int> EngineBridge::channelsOf (const String& id) const
{
    std::vector<int> out;
    for (auto* w : impl->engine.getDeviceManager().getWaveInputDevices())
        if (w->getDeviceID() == id)
            for (auto& c : w->getChannels())
                out.push_back (c.indexInDevice);
    return out;
}

void EngineBridge::setFilled (std::set<String> tracks, TrackFiller& f)
{
    if (impl->filled == tracks)
        return;
    impl->filled = std::move (tracks);
    impl->filler = &f;
    for (auto& [id, entry] : impl->tracks)
        impl->syncFill (entry, id);
    impl->applyStreams();
    impl->applyAhead();
}

void EngineBridge::playNote (const String& track, const juce::MidiMessage& m)      { impl->playHere (track, m, false); }
void EngineBridge::playHeld (const String& rack, const juce::MidiMessage& m)       { impl->playHere (rack, m, true); }

void EngineBridge::Impl::playHere (const String& track, const juce::MidiMessage& m, bool held)
{
    const auto t = tracks.find (track);
    if (t == tracks.end() || t->second.track == nullptr)
        return;
    const double at = held ? placeOf (juce::Time::getMillisecondCounterHiRes() * 0.001) : -1;
    {
        const juce::SpinLock::ScopedLockType sl (playersLock);
        padsOf.play (track, m, at > -1 ? at : -2, held);
        // what REPEAT adds to it is recorded and heard by the others, so this is too
        if (const auto p = players.find (track); held && p != players.end())
        {
            if (at > -1 && p->second.armed && played.size() < 200000)
                played.push_back ({ track, m, at });
            toOthers.push (track, m);
        }
    }
    if (t->second.fill != nullptr)          // it does not lose anything when the engine puts its tracks together anew
        static_cast<FillPlugin&> (*t->second.fill).play (m);
    else
        t->second.track->injectLiveMidiMessage (m, {});
}

void EngineBridge::setCaught (std::set<String> pads)        { impl->caughtPads = std::move (pads); }

std::vector<double> EngineBridge::samplerPlaces (const String& id)
{
    std::vector<double> out;
    if (auto* i = impl->findInsert (id))
        if (auto* s = dynamic_cast<SamplerPlugin*> (i->plugin.get()))
            for (int n = 0; n < Sampler::mostLayers; ++n)
                out.push_back (s->sampler.whereIs (n));
    return out;
}

void EngineBridge::endNotes (const String& track)
{
    impl->midiOuts.silence();
    for (auto& [id, t] : impl->tracks)
    {
        const auto pad = impl->padsOf.all.find (id);
        const bool ofIt = pad != impl->padsOf.all.end() && pad->second.rack == track;
        if (t.track == nullptr || (track.isNotEmpty() ? id != track && ! ofIt : ! impl->midiTracks.count (id)))
            continue;
        if (t.fill != nullptr)
            static_cast<FillPlugin&> (*t.fill).silence();
        // many instruments don't know "all notes off", but every one of them knows the end of a note
        for (int channel = 1; channel <= 16; ++channel)
        {
            t.track->injectLiveMidiMessage (juce::MidiMessage::controllerEvent (channel, 64, 0), {});
            t.track->injectLiveMidiMessage (juce::MidiMessage::allNotesOff (channel), {});
        }
        for (int pitch = 0; pitch < 128; ++pitch)
            t.track->injectLiveMidiMessage (juce::MidiMessage::noteOff (1, pitch), {});
    }
}

std::vector<EngineBridge::Input> EngineBridge::getInputs()
{
    std::vector<Input> out;
    auto& dm = impl->engine.getDeviceManager();
    for (auto* w : dm.getWaveInputDevices())
        out.push_back ({ w->getDeviceID(), w->getName(), false, w->isStereoPair() });
    for (auto& m : dm.getMidiInDevices())
        if (auto* all = dynamic_cast<te::VirtualMidiInputDevice*> (m.get()))
            out.insert (out.begin() + (std::ptrdiff_t) dm.getWaveInputDevices().size(), { all->getDeviceID(), "ALL MIDI", true });
        else
            out.push_back ({ m->getDeviceID(), m->getName(), true });
    out.push_back ({ computerKeys, "Computer keyboard", true });
    return out;
}

void EngineBridge::playKeys (const juce::MidiMessage& message)
{
    for (auto& m : impl->engine.getDeviceManager().getMidiInDevices())
        if (auto* all = dynamic_cast<te::VirtualMidiInputDevice*> (m.get()))
        {
            const auto now = message.withTimeStamp (juce::Time::getMillisecondCounterHiRes() * 0.001);
            // the engine only records what comes from a device of its own. Which track it is for is known here
            static_cast<te::MidiInputDevice*> (all)->handleIncomingMidiMessage (now, all->getMPESourceID());
            impl->notePlayed (computerKeys, now.withTimeStamp (now.getTimeStamp() + all->getAdjustSecs()));
            return;
        }
}

std::vector<EngineBridge::MidiDevice> EngineBridge::getMidiDevices (bool outputs) const
{
    std::vector<MidiDevice> out;
    if (outputs)
        for (auto& d : MidiOuts::available())
            out.push_back ({ d.identifier, d.name });
    else
        for (auto& m : impl->engine.getDeviceManager().getMidiInDevices())
            if (dynamic_cast<te::PhysicalMidiInputDevice*> (m.get()) != nullptr)
                out.push_back ({ m->getDeviceID(), m->getName() });
    return out;
}

void EngineBridge::setMidiRules (std::map<String, MidiRules> in, std::map<String, MidiRules> out, bool anyLeads)
{
    impl->anyLeads = anyLeads;
    impl->inRules = std::move (in);
    impl->outRules = std::move (out);
    impl->applyMidiRules();
}

std::vector<EngineBridge::LiveNote> EngineBridge::getLiveNotes (const String& track)
{
    std::vector<LiveNote> out;
    if (impl->hearsRecording)
        for (auto& n : impl->recordedNotes (track, impl->running.began, impl->unlooped()))
            out.push_back ({ n.pitch, n.start, n.length, n.held });
    return out;
}

std::vector<EngineBridge::Output> EngineBridge::getOutputs() const
{
    std::vector<Output> out;
    for (auto* w : impl->engine.getDeviceManager().getWaveOutputDevices())
        if (w->isEnabled())
            out.push_back ({ w->getDeviceID(), w->getName() });
    return out;
}

void EngineBridge::setOutputs (std::map<String, String> o)     { impl->straight = std::move (o); }

EngineBridge::Output EngineBridge::getMasterOutput() const
{
    const auto cards = getOutputs();
    if (const auto chosen = impl->straight.find (Document::masterId); chosen != impl->straight.end())
        for (auto& c : cards)
            if (c.id == chosen->second)
                return c;
    return cards.empty() ? Output() : cards.front();
}

void EngineBridge::process (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, double sampleRate, int outputLatency)
{
    auto& host = impl->engine.getDeviceManager().getHostedAudioDeviceInterface();
    if (! impl->hosted)
    {
        impl->hosted = true;
        te::HostedAudioDeviceInterface::Parameters p;
        p.sampleRate = sampleRate;
        p.blockSize = audio.getNumSamples();
        p.inputChannels = p.outputChannels = audio.getNumChannels();
        p.outputLatencyNumSamples = outputLatency;
        host.initialise (p);
        host.prepareToPlay (sampleRate, audio.getNumSamples());
        impl->engine.getDeviceManager().dispatchPendingUpdates();
        for (auto& m : impl->engine.getDeviceManager().getMidiInDevices())
            m->setEnabled (true);
        impl->engine.getDeviceManager().dispatchPendingUpdates();
        impl->applyArmed();
        impl->keepPluginsRunning();
    }
    String keys;
    for (auto& m : impl->engine.getDeviceManager().getMidiInDevices())
        if (dynamic_cast<te::VirtualMidiInputDevice*> (m.get()) == nullptr)
            keys = m->getDeviceID();
    for (const auto m : midi)
    {
        impl->ear.handleIncomingMidiMessage (m.getMessage());
        if (m.getMessage().getChannel() > 0)
            impl->notePlayed (keys, m.getMessage().withTimeStamp (impl->engine.getDeviceManager().getCurrentStreamTime() + m.samplePosition / sampleRate));
    }
    const auto reading = impl->readingAudio();
    impl->blockBegins (audio.getArrayOfReadPointers(), audio.getNumChannels(), audio.getNumSamples(), sampleRate, 0);
    host.processBlock (audio, midi);
    impl->blockEnds (audio.getArrayOfWritePointers(), audio.getNumChannels(), audio.getNumSamples(), sampleRate);
}

void EngineBridge::stop()
{
    punch (false);
    impl->endLoopedRecording();
    impl->ahead.willJump();
    impl->edit->getTransport().stop (false, false);
    endNotes();
}
bool EngineBridge::isPlaying() const                { return impl->edit->getTransport().isPlaying(); }
double EngineBridge::getBeat() const                { return impl->beatNow(); }
void EngineBridge::setBeat (double beat)
{
    if (isPlaying())
    {
        impl->ahead.willJump();
        impl->midiOuts.silence();
    }
    impl->edit->getTransport().setPosition (impl->timeOf (beat));
}
ExternalClock& EngineBridge::externalClock()        { return impl->external; }
ExternalClock& EngineBridge::externalStarter()      { return impl->starter; }
double EngineBridge::soundDelay() const             { return impl->soundDelay; }
void EngineBridge::setSpeed (double percent)
{
    impl->speed = percent;
    if (auto* c = impl->edit->getTransport().getCurrentPlaybackContext())
        c->setSpeedCompensation (percent);
}
void EngineBridge::setLive (bool on)                { impl->live = on; impl->applyAhead(); }
void EngineBridge::setHalfSpeed (bool on)           { impl->half = on; impl->applyAhead(); }
double EngineBridge::getStock() const               { return impl->ahead.getStock(); }
int EngineBridge::getDropouts() const               { return impl->ahead.getDropouts(); }
std::unique_ptr<juce::AudioIODeviceType> EngineBridge::wrapped (std::unique_ptr<juce::AudioIODeviceType> t)    { return impl->ahead.wrap (std::move (t)); }
juce::AudioDeviceManager& EngineBridge::devices()   { return impl->engine.getDeviceManager().deviceManager; }

//==============================================================================
double EngineBridge::sampleRate() const     { return impl->engine.getDeviceManager().getSampleRate(); }

int EngineBridge::delayOf (const String& id) const
{
    auto* i = impl->findInsert (id);
    if (i == nullptr || i->plugin == nullptr)
        return 0;
    return i->instance != nullptr ? juce::jmax (0, i->instance->getLatencySamples()) : 0;
}

bool EngineBridge::hasSidechain (const String& id) const
{
    auto* i = impl->findInsert (id);
    return i != nullptr && i->plugin != nullptr && i->ara == nullptr && i->plugin->canSidechain();
}

juce::AudioPluginInstance* EngineBridge::pluginFor (const String& id)
{
    auto* i = impl->findInsert (id);
    return i != nullptr ? i->instance : nullptr;
}

bool EngineBridge::isAra (const String& id) const
{
    auto* i = impl->findInsert (id);
    return i != nullptr && i->ara != nullptr;
}

void EngineBridge::showAra (const String& id)
{
    if (auto* i = impl->findInsert (id); i != nullptr && i->ara != nullptr)
        i->ara->show();
}

bool EngineBridge::isKnob (const juce::AudioProcessorParameter& p)
{
    // Not meters, and not the choice of a program: that one turns all the other knobs, which are noticed anyway,
    // and doing it again on the other side would undo what was turned after it.
    return p.isAutomatable() && ! p.getName (64).equalsIgnoreCase ("Current Program");
}

std::vector<std::pair<String, double>> EngineBridge::takeTurnedKnobs (const String& id)
{
    std::vector<std::pair<String, double>> turned;
    if (auto* i = impl->findInsert (id); i != nullptr && i->instance != nullptr)
        for (auto* p : i->instance->getParameters())
        {
            if (! i->readable && ! isKnob (*p))
                continue;
            const auto key = Impl::keyOf (*p);
            if (impl->lines.count ({ id, key }) != 0 || impl->held.count ({ id, key }) != 0)
                continue;               // moved by its line, or by a hand that writes the line
            const auto now = p->getValue();
            if (std::abs (now - i->known[key]) > Impl::smallestTurn)
            {
                i->known[key] = now;
                turned.push_back ({ key, now });
            }
        }
    return turned;
}

juce::MemoryBlock EngineBridge::takeChangedState (const String& id)
{
    auto* i = impl->findInsert (id);
    if (i == nullptr || i->instance == nullptr)
        return {};

    juce::MemoryBlock now;
    i->saveTo (now);
    if (now == i->lastState)
        return {};
    i->lastState = now;

    const auto rest = i->restOf (now);
    if (rest == i->knownRest)
        return {};
    i->knownRest = rest;
    if (monotonicMs() - i->createdAt < 1500)
        return {};                      // it is still getting ready
    if (! i->readable && std::any_of (impl->lines.begin(), impl->lines.end(), [&] (auto& l) { return l.first.parent == id; }))
        if (const auto beat = getBeat(); std::exchange (i->lookedAt, beat) != beat)
            return {};                  // its automation has moved it
    // In an unreadable state a knob turned by somebody else looks like news. Sending it back would never end.
    if (! i->readable && monotonicMs() - i->setAt < 600)
        return {};
    return now;
}

void EngineBridge::putBack (const String& id)
{
    auto* i = impl->findInsert (id);
    if (i == nullptr || i->instance == nullptr)
        return;
    for (auto* p : i->instance->getParameters())
        if (const auto key = Impl::keyOf (*p); (i->readable || isKnob (*p)) && impl->lines.count ({ id, key }) == 0 && impl->held.count ({ id, key }) == 0)
            if (const auto was = i->known.find (key); was != i->known.end() && std::abs (p->getValue() - was->second) > Impl::smallestTurn)
                p->setValue (was->second);
    Impl::remember (*i);
}

String EngineBridge::nameOf (const automation::Target& t)
{
    if (impl->tracks.count (t.parent) != 0)
        return t.key == "volume" ? "Volume" : "Pan";
    for (auto& [id, track] : impl->tracks)
        if (const auto s = track.sends.find (t.parent); s != track.sends.end())
            for (auto& [busId, bus] : impl->tracks)
                if (bus.bus == s->second.bus)
                    return "Send to " + bus.track->getName();
    if (const auto knob = impl->samplerKnob (t).second; knob >= 0)
    {
        const auto name = String (Effect::find (pads::sampler)->knobs[(size_t) knob].label).toLowerCase();
        return name.substring (0, 1).toUpperCase() + name.substring (1);
    }
    auto* p = impl->knobFor (t);
    return p != nullptr ? p->getName (40) : t.key;
}

String EngineBridge::textOf (const automation::Target& t, double value)
{
    if (const auto knob = impl->samplerKnob (t).second; knob >= 0)
        return Effect::find (pads::sampler)->knobs[(size_t) knob].text (value);
    auto* p = impl->knobFor (t);
    if (p == nullptr)
        return String (value * 100, 0) + "%";
    auto text = p->getText ((float) value, 24).trim();
    if (text.containsOnly ("-0123456789.") && text.fromFirstOccurrenceOf (".", false, false).length() > 2)
        text = String (text.getDoubleValue(), std::abs (text.getDoubleValue()) < 10 ? 2 : 1);
    return (text + " " + p->getLabel()).trim();
}

std::vector<std::pair<String, String>> EngineBridge::knobsOf (const String& id)
{
    std::vector<std::pair<String, String>> out;
    if (auto* i = impl->findInsert (id); i != nullptr && i->instance != nullptr)
        for (auto* p : i->instance->getParameters())
            // the engine adds thousands of MIDI controllers, which are no knobs of the plugin
            if (isKnob (*p) && ! p->getName (64).startsWith ("MIDI CC ") && p->getName (64).isNotEmpty())
                out.push_back ({ Impl::keyOf (*p), p->getName (40) });
    for (int k = 0; k < SamplerPlugin::numKnobs; ++k)
        if (const automation::Target t { id, "p" + String (k) }; impl->samplerKnob (t).first != nullptr)
            out.push_back ({ t.key, nameOf (t) });
    return out;
}

double EngineBridge::restingValue (const Document& d, const automation::Target& t)     { return impl->resting (d, t); }

void EngineBridge::hold (const automation::Target& t, double value)
{
    auto* p = impl->parameterFor (t);
    if (p == nullptr)
        return;
    if (impl->held.insert (t).second)
    {
        p->getCurve().clear();
        p->updateStream();
        impl->lines.erase (t);
    }
    if (impl->knobFor (t) == nullptr)
        p->setParameter (Impl::toEngine (t, value, true), juce::sendNotificationSync);
}

void EngineBridge::setKnob (const automation::Target& t, double value)
{
    if (auto* knob = impl->knobFor (t))
        knob->setValue ((float) value);
}

void EngineBridge::release (const Document& d, const automation::Target& t)
{
    if (impl->held.erase (t) == 0)
        return;
    if (automation::pointsOf (d, t).empty() || automation::isMuted (d, t))
        impl->lines[t] = {};                // so that it goes back to where it stands by itself
    impl->syncAutomation (d, false);
}

std::map<String, double> EngineBridge::heldKnobs (const String& id)
{
    std::map<String, double> out;
    if (auto* i = impl->findInsert (id); i != nullptr && i->hands != nullptr)
        for (auto index : i->hands->get())
            if (auto* p = i->instance->getParameters()[index])
                out[Impl::keyOf (*p)] = p->getValue();
    return out;
}

void EngineBridge::stateShared (const String& id, const String& fileName)
{
    if (auto* i = impl->findInsert (id))
        i->applied.state = fileName;
}

float EngineBridge::getTrackLevel (const String& id)
{
    auto t = impl->tracks.find (id);
    if (t == impl->tracks.end() || t->second.meter == nullptr)
        return -100.0f;
    const auto level = juce::Decibels::gainToDecibels (static_cast<MeterPlugin&> (*t->second.meter).peak.exchange (0), -100.0f);
    // the master's meter comes before its fader
    return id == Document::masterId ? juce::jmax (-100.0f, level + impl->edit->getMasterVolumePlugin()->getVolumeDb()) : level;
}

float EngineBridge::getTrackRms (const String& id) const
{
    const auto t = impl->tracks.find (id);
    if (t == impl->tracks.end() || t->second.meter == nullptr)
        return -100.0f;
    const auto level = static_cast<MeterPlugin&> (*t->second.meter).loudness.dB();
    return id == Document::masterId ? juce::jmax (-100.0f, level + impl->edit->getMasterVolumePlugin()->getVolumeDb()) : level;
}

float EngineBridge::getInputRms (const String& track) const
{
    for (auto& l : impl->lanes)
        if (l->track == track)
            return l->loudness.dB();
    return -100.0f;
}

float EngineBridge::takeHardestNote (const String& id)
{
    const auto t = impl->tracks.find (id);
    return t != impl->tracks.end() && t->second.midiOut != nullptr ? static_cast<MidiOutPlugin&> (*t->second.midiOut).hardest.exchange (0) : 0.0f;
}

void EngineBridge::setLink (bool on)
{
    auto& link = impl->edit->getAbletonLink();
    if (on == link.isEnabled())
        return;
    if (on)
        link.requestTempoChange (impl->toldLink = impl->tempo.bpmAt (impl->beatNow()));
    link.enableStartStopSync (on);
    link.setEnabled (on);
    impl->applyAhead();
}

void EngineBridge::followTempo()             { if (! impl->tempo.isConstant()) impl->tellLink(); }
std::optional<double> EngineBridge::songAhead() const
{
    const double a = impl->songAhead;
    return a != Impl::notPlaying && isPlaying() ? std::optional<double> (a) : std::nullopt;
}
bool EngineBridge::isLinkOn() const         { return impl->edit->getAbletonLink().isEnabled(); }
int EngineBridge::getNumLinkPeers() const   { return isLinkOn() ? (int) impl->edit->getAbletonLink().getNumPeers() : 0; }

juce::StringArray EngineBridge::missingOn (const Document& d, const String& id) const    { return impl->missingOn (d, id); }
bool EngineBridge::isFrozen (const String& id) const                                     { return impl->frozen.count (id) != 0; }

namespace
{
/** Plugins learn only while they are being prepared that there is time to wait, and Tracktion says it afterwards, or never.
    Then a sampler such as Kontakt leaves out notes that are not read from the disk yet, as if somebody were playing. */
struct WithTimeToWait
{
    explicit WithTimeToWait (te::Edit& e) : edit (e)    { prepare (true); }
    ~WithTimeToWait()                                   { prepare (false); }

    void prepare (bool time)
    {
        for (auto* x : te::getAllPlugins (edit, true))
            if (auto* external = dynamic_cast<te::ExternalPlugin*> (x); external != nullptr && external->isEnabled())
                if (auto* plugin = external->getAudioPluginInstance(); plugin != nullptr && plugin->getSampleRate() > 0)
                {
                    const auto rate = plugin->getSampleRate();
                    const auto block = plugin->getBlockSize();
                    plugin->releaseResources();
                    plugin->setNonRealtime (time);
                    plugin->prepareToPlay (rate, block);
                }
    }

    te::Edit& edit;
};

struct PieceByPiece : EngineBridge::Rendering
{
    PieceByPiece (te::Edit& e, const te::Renderer::Parameters& p, std::shared_ptr<void> r)
        : edit (e), reading (std::move (r)), status (e, true), patience (e), task ("Freeze", p, nullptr, nullptr) {}

    bool next() override
    {
        if (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
            return false;
        atEnd = true;
        return true;
    }
    bool finished() const override          { return atEnd && task.errorMessage.isEmpty(); }
    float getProgress() const override      { return const_cast<te::Renderer::RenderTask&> (task).getCurrentTaskProgress(); }

    te::Edit& edit;
    std::shared_ptr<void> reading;
    const te::Edit::ScopedRenderStatus status;
    const WithTimeToWait patience;          // until the task is gone, and before anything plays again
    te::Renderer::RenderTask task;
    std::atomic<bool> atEnd { false };
};
}

std::unique_ptr<EngineBridge::Rendering> EngineBridge::beginRendering (const juce::File& file, double seconds, double tail, double sampleRate)
{
    return beginRendering (file, { 0, seconds, tail, sampleRate });
}

std::unique_ptr<EngineBridge::Rendering> EngineBridge::beginRendering (const juce::File& file, const Part& part)
{
    auto& edit = *impl->edit;
    te::TransportControl::stopAllTransports (impl->engine, false, true);
    te::Renderer::turnOffAllPlugins (edit);
    file.deleteFile();

    te::Renderer::Parameters p (edit);
    p.destFile = file;
    p.audioFormat = impl->engine.getAudioFileFormatManager().getWavFormat();
    p.bitDepth = part.bits;
    p.sampleRateForAudio = part.sampleRate > 0 ? part.sampleRate : impl->engine.getDeviceManager().getSampleRate();
    p.time = { te::TimePosition::fromSeconds (part.from), te::TimePosition::fromSeconds (part.to) };
    p.endAllowance = te::TimeDuration::fromSeconds (part.tail);
    p.canRenderInMono = false;
    p.useMasterPlugins = part.master;

    const auto reading = impl->readingAudio();
    impl->rendering = true;             // nothing goes to other outputs of the sound card
    impl->applyOutputs();
    std::vector<te::Plugin::Ptr> gates;
    const auto all = te::getAllTracks (edit);

    if (part.only.isEmpty())
    {
        // the renderer ignores mute and solo, it renders the tracks it is given
        for (int i = 0; i < all.size(); ++i)
            if (! part.master || all[i]->shouldBePlayed())
                p.tracksToDo.setBit (i);
    }
    else
    {
        // The track goes straight out, without what comes after it. A bus needs all that runs into it;
        // where such a track goes elsewhere as well, a gate at its end keeps that out.
        std::set<String> members { part.only };
        for (size_t before = 0; before != members.size();)
        {
            before = members.size();
            for (auto& [id, to] : impl->graph.output)
                if (members.count (to) != 0)
                    members.insert (id);
            for (auto* s : impl->graph.sends)
                if (s->flag ("on") && members.count (s->str ("to")) != 0)
                    members.insert (s->parent());
        }
        for (auto& id : members)
        {
            const auto t = impl->tracks.find (id);
            if (t == impl->tracks.end() || t->second.track == nullptr)
                continue;
            auto& track = *t->second.track;
            track.setMute (id != part.only && impl->mutedItself.count (id) != 0);
            if (id == part.only || members.count (impl->graph.output[id]) == 0)
                track.getOutput().setOutputToDefaultDevice (false);
            if (id != part.only && members.count (impl->graph.output[id]) == 0)
            {
                auto gate = edit.getPluginCache().createNewPlugin (PhasePlugin::xmlTypeName, {});
                static_cast<PhasePlugin&> (*gate).wanted = 0.0f;
                track.pluginList.insertPlugin (gate, -1, nullptr);
                gates.push_back (gate);
            }
            if (id == part.only || ! track.isMuted (false))
                p.tracksToDo.setBit (all.indexOf (&track));
        }
        edit.updateMuteSoloStatuses();
    }

    const std::shared_ptr<void> afterwards (nullptr, [i = impl.get(), reading, gates, stem = part.only.isNotEmpty()] (void*)
    {
        for (auto& g : gates)
            g->deleteFromParent();
        i->rendering = false;
        if (stem)
            i->outputs.clear();         // all of them are set again
        i->applyOutputs();
        if (stem)
        {
            i->applyMutes();
            i->edit->updateMuteSoloStatuses();
        }
    });
    if (p.tracksToDo.isZero())
        return {};
    return std::make_unique<PieceByPiece> (edit, p, afterwards);
}

bool EngineBridge::render (const juce::File& file, double seconds, const String& only)
{
    if (only.isNotEmpty() && (impl->tracks.count (only) == 0 || impl->tracks.at (only).track == nullptr))
        return false;
    Part part { 0, seconds };
    part.only = only;
    part.master = only.isEmpty();
    const auto rendering = beginRendering (file, part);
    if (rendering == nullptr)
        return false;
    while (! rendering->next()) {}
    return rendering->finished() && file.existsAsFile();
}
} // namespace nd
