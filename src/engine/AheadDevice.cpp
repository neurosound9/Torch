#include "AheadDevice.h"
#include "../voice/DeviceGuard.h"
#include <numeric>
#include <vector>

namespace nd
{
using namespace juce;

namespace
{
double nowMs()          { return Time::getMillisecondCounterHiRes(); }
/** Puts a new sample between each two. */
class Halver
{
public:
    void prepare (int channels, int block)
    {
        line.setSize (jmax (1, channels), block + taps);
        out.setSize (jmax (1, channels), block * 2);
        line.clear();
        for (int i = 0; i < taps; ++i)          // half way between two samples lies a windowed sinc
        {
            const auto x = i - (taps - 1) / 2.0;
            const auto window = 0.42 + 0.5 * std::cos (MathConstants<double>::twoPi * x / taps) + 0.08 * std::cos (2 * MathConstants<double>::twoPi * x / taps);
            weights[i] = (float) (std::sin (MathConstants<double>::pi * x) / (MathConstants<double>::pi * x) * window);
        }
        const auto sum = std::accumulate (std::begin (weights), std::end (weights), 0.0f);
        for (auto& w : weights)
            w /= sum;
    }
    void forget()           { line.clear(); }

    const AudioBuffer<float>& process (const AudioBuffer<float>& in, int n)
    {
        for (int c = 0; c < in.getNumChannels(); ++c)
        {
            auto* l = line.getWritePointer (c);
            auto* o = out.getWritePointer (c);
            FloatVectorOperations::copy (l + taps, in.getReadPointer (c), n);
            for (int i = 0; i < n; ++i)
            {
                float between = 0;
                for (int k = 0; k < taps; ++k)
                    between += l[i + 1 + k] * weights[k];
                o[i * 2] = l[i + taps / 2];
                o[i * 2 + 1] = between;
            }
            std::memmove (l, l + n, sizeof (float) * taps);
        }
        return out;
    }

private:
    static constexpr int taps = 48;
    float weights[taps];
    AudioBuffer<float> line, out;
};

constexpr int softEdge = 128;           // samples: how fast sound goes away that is not played to its end
}

//==============================================================================
struct Ahead::Device : AudioIODevice, private AudioIODeviceCallback, private Thread
{
    Device (Ahead& a, std::unique_ptr<AudioIODevice> d)
        : AudioIODevice (d->getName(), d->getTypeName()), Thread ("Torch ahead"), owner (a), card (std::move (d)) {}

    ~Device() override      { close(); }

    // the sound card itself
    StringArray getOutputChannelNames() override                            { return card->getOutputChannelNames(); }
    StringArray getInputChannelNames() override                             { return card->getInputChannelNames(); }
    std::optional<BigInteger> getDefaultOutputChannels() const override     { return card->getDefaultOutputChannels(); }
    std::optional<BigInteger> getDefaultInputChannels() const override      { return card->getDefaultInputChannels(); }
    Array<double> getAvailableSampleRates() override                        { return card->getAvailableSampleRates(); }
    Array<int> getAvailableBufferSizes() override                           { return card->getAvailableBufferSizes(); }
    int getDefaultBufferSize() override                                     { return card->getDefaultBufferSize(); }
    String open (const BigInteger& i, const BigInteger& o, double r, int b) override    { return card->open (i, o, r, b); }
    void close() override                                                   { stop(); card->close(); }
    bool isOpen() override                                                  { return card->isOpen(); }
    bool isPlaying() override                                               { return card->isPlaying(); }
    String getLastError() override                                          { return card->getLastError(); }
    int getCurrentBufferSizeSamples() override                              { return card->getCurrentBufferSizeSamples(); }
    double getCurrentSampleRate() override                                  { return card->getCurrentSampleRate(); }
    int getCurrentBitDepth() override                                       { return card->getCurrentBitDepth(); }
    BigInteger getActiveOutputChannels() const override                     { return card->getActiveOutputChannels(); }
    BigInteger getActiveInputChannels() const override                      { return card->getActiveInputChannels(); }
    int getOutputLatencyInSamples() override                                { return card->getOutputLatencyInSamples(); }
    int getInputLatencyInSamples() override                                 { return card->getInputLatencyInSamples(); }
    AudioWorkgroup getWorkgroup() const override                            { return card->getWorkgroup(); }
    bool hasControlPanel() const override                                   { return card->hasControlPanel(); }
    bool showControlPanel() override                                        { return card->showControlPanel(); }
    bool setAudioPreprocessingEnabled (bool on) override                    { return card->setAudioPreprocessingEnabled (on); }
    int getXRunCount() const noexcept override                              { return card->getXRunCount(); }

    void start (AudioIODeviceCallback* c) override
    {
        engine = c;
        card->start (c != nullptr ? this : nullptr);
    }

    void stop() override
    {
        card->stop();
        endThread();
        engine = nullptr;
    }

    //==============================================================================
    void audioDeviceAboutToStart (AudioIODevice*) override
    {
        endThread();
        rate = jmax (1.0, card->getCurrentSampleRate());
        block = jmax (1, card->getCurrentBufferSizeSamples());
        ins = card->getActiveInputChannels().countNumberOfSetBits();
        outs = card->getActiveOutputChannels().countNumberOfSetBits();
        size = roundToInt (rate * 0.5) + block * 4;
        ring.setSize (jmax (1, outs), size);
        ring.clear();
        made.setSize (jmax (1, outs), block);
        nothing.setSize (jmax (1, ins), block);
        nothing.clear();
        halver.prepare (outs, block);
        wasHalf = false;
        old.setSize (jmax (1, outs), softEdge);
        notes.assign ((size_t) (size / block + 8), {});
        written = taken = notesMade = 0;
        skipTo = 0;
        noteAt = 0;
        silent = true;
        lastPlace = {};
        suits = false;
        owner.knowsPlace = false;
        engine->audioDeviceAboutToStart (this);
        startRealtimeThread (RealtimeOptions().withPriority (8).withApproximateAudioProcessingTime (block, rate));
    }

    void audioDeviceStopped() override
    {
        endThread();
        owner.knowsPlace = false;
        if (engine != nullptr)
            engine->audioDeviceStopped();
    }

    void audioDeviceError (const String& e) override
    {
        if (engine != nullptr)
            engine->audioDeviceError (e);
    }

    void endThread()
    {
        signalThreadShouldExit();
        room.signal();
        stopThread (4000);
    }

    /** The sound card wants n samples. */
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n, const AudioIODeviceCallbackContext& context) override
    {
        suits = numIn == ins && numOut == outs && n <= block;
        const bool ahead = suits && isThreadRunning() && owner.stock > 0;
        if (! ahead)
        {
            const ScopedLock l (making);
            skipOld();
            oldLeft = 0;
            const int left = numOut == outs ? take (out, numOut, 0, n) : 0;
            const auto began = nowMs();
            if (left < n)
                callEngine (in, numIn, out, numOut, left, n - left, context);
            if (nowMs() - began > 1000.0 * n / rate && owner.madePlaying)
                ++owner.dropouts;
            if (left == 0)
                owner.knowsPlace = false;           // the engine is where it says it is
            silent = false;
            return;
        }

        // what is being made at the moment may still come in time
        const auto deadline = nowMs() + 800.0 * n / rate;
        skipOld();
        while (written - taken < n)
        {
            const auto wait = deadline - nowMs();
            if (wait <= 0)
                break;
            room.signal();                  // it may be asleep
            ready.wait (wait);
            skipOld();
        }

        const int got = take (out, numOut, 0, n);
        if (got < n)
        {
            for (int c = 0; c < numOut; ++c)
                if (out[c] != nullptr)
                {
                    FloatVectorOperations::clear (out[c] + got, n - got);
                    const int edge = jmin (got, softEdge);
                    for (int i = 0; i < edge; ++i)
                        out[c][got - 1 - i] *= (float) i / (float) edge;
                }
            if (heardMusic())
                ++owner.dropouts;
            silent = true;
        }
        else if (std::exchange (silent, false))
        {
            for (int c = 0; c < numOut; ++c)
                if (out[c] != nullptr)
                    for (int i = 0; i < jmin (n, softEdge); ++i)
                        out[c][i] *= (float) i / (float) softEdge;
        }
        for (int i = 0; i < oldLeft; ++i)
            for (int c = 0; c < numOut; ++c)
                if (out[c] != nullptr && i < n)
                    out[c][i] += old.getSample (c, i) * (1.0f - (float) i / (float) oldLeft);
        oldLeft = 0;
        room.signal();
    }

    bool heardMusic() const     { Place p; return owner.heard (p) && p.playing; }

    /** After a jump the stock from before is of no use. */
    void skipOld()
    {
        const auto to = skipTo.load();
        const auto at = taken.load();
        if (to <= at)
            return;
        oldLeft = (int) jmin ((int64) softEdge, written - at);
        for (int c = 0; c < outs; ++c)
            for (int i = 0; i < oldLeft; ++i)
                old.setSample (c, i, ring.getSample (c, (int) ((at + i) % size)));
        taken = to;
    }

    /** Out of the stock. */
    int take (float* const* out, int numOut, int at, int n)
    {
        const auto from = taken.load();
        const int k = (int) jmin ((int64) n, written.load() - from);
        if (k <= 0)
            return 0;
        for (int done = 0; done < k;)
        {
            const int pos = (int) ((from + done) % size), m = jmin (k - done, size - pos);
            for (int c = 0; c < numOut; ++c)
                if (out[c] != nullptr)
                    FloatVectorOperations::copy (out[c] + at + done, ring.getReadPointer (c, pos), m);
            done += m;
        }
        // where that is in the song
        const auto count = notesMade.load();
        while (noteAt + 1 < count && noteOf (noteAt + 1).from <= from)
            ++noteAt;
        if (count > 0)
        {
            const auto& note = noteOf (noteAt);
            owner.heardTime = note.place.time + (note.place.playing ? (double) (from + k - note.from) / rate * note.speed : 0.0);
            owner.heardPlaying = note.place.playing;
            owner.knowsPlace = true;
        }
        taken = from + k;
        return k;
    }

    void callEngine (const float* const* in, int numIn, float* const* out, int numOut, int at, int n, const AudioIODeviceCallbackContext& context)
    {
        if (owner.called && owner.onBlock)
            owner.onBlock (at == 0 ? in : nullptr, at == 0 ? numIn : 0, n, rate, at / rate);
        if (at == 0)
        {
            engine->audioDeviceIOCallbackWithContext (in, numIn, out, numOut, n, context);
            if (owner.called && owner.onBlockDone)
                owner.onBlockDone (out, numOut, n, rate);
            return;
        }
        constexpr int most = 256;
        const float* i[most];
        float* o[most];
        numIn = jmin (most, numIn);
        numOut = jmin (most, numOut);
        for (int c = 0; c < numIn; ++c)     i[c] = in[c] != nullptr ? in[c] + at : nullptr;
        for (int c = 0; c < numOut; ++c)    o[c] = out[c] != nullptr ? out[c] + at : nullptr;
        engine->audioDeviceIOCallbackWithContext (i, numIn, o, numOut, n, context);
        if (owner.called && owner.onBlockDone)
            owner.onBlockDone (o, numOut, n, rate);
    }

    //==============================================================================
    void run() override
    {
        while (! threadShouldExit())
        {
            if (! suits || written - taken >= (int64) jmin ((double) (size - 2 * block), owner.stock * rate))
            {
                room.wait (20);
                continue;
            }
            {
                const ScopedLock l (making);
                if (owner.stock > 0 && ! threadShouldExit())
                    makeOne();
            }
            ready.signal();
        }
    }

    void makeOne()
    {
        owner.setPlace ({});                // the engine says nothing while it is being rebuilt
        if (owner.called && owner.onBlock)
            owner.onBlock (nullptr, 0, block, rate, (double) jmax ((int64) 0, written - taken) / rate);
        engine->audioDeviceIOCallbackWithContext (nothing.getArrayOfReadPointers(), ins, made.getArrayOfWritePointers(), outs, block, {});
        if (owner.called && owner.onBlockDone)
            owner.onBlockDone (made.getArrayOfWritePointers(), outs, block, rate);
        const auto from = written.load();
        const Place place { owner.madeTime, owner.madePlaying };

        // told to jump, and here it did
        const bool jumped = place.playing != lastPlace.playing || (place.playing && std::abs (place.time - lastPlace.time - block / rate) > 0.002);
        const bool wanted = jumped && nowMs() < owner.jumpUntil;
        lastPlace = place;

        const bool half = owner.half;
        if (half && ! std::exchange (wasHalf, half))
            halver.forget();
        wasHalf = half;
        const auto& sound = half ? halver.process (made, block) : made;
        const int length = half ? block * 2 : block;
        for (int done = 0; done < length;)
        {
            const int pos = (int) ((from + done) % size), m = jmin (length - done, size - pos);
            for (int c = 0; c < outs; ++c)
                ring.copyFrom (c, pos, sound, c, done, m);
            done += m;
        }
        const auto count = notesMade.load();
        notes[(size_t) count % notes.size()] = { from, place, half ? 0.5 : 1.0 };
        notesMade = count + 1;
        written = from + length;
        if (wanted)
        {
            owner.jumpUntil = 0;
            skipTo = from;
        }
    }

    struct Note { int64 from = 0; Place place; double speed = 1; };
    const Note& noteOf (int64 i) const      { return notes[(size_t) i % notes.size()]; }

    Ahead& owner;
    std::unique_ptr<AudioIODevice> card;
    AudioIODeviceCallback* engine = nullptr;
    CriticalSection making;                 // only one of the two threads asks the engine
    WaitableEvent ready, room;
    AudioBuffer<float> ring, made, nothing, old;
    std::vector<Note> notes;
    std::atomic<int64> written { 0 }, taken { 0 }, skipTo { 0 }, notesMade { 0 };
    std::atomic<bool> suits { false };
    int64 noteAt = 0;
    Place lastPlace;
    Halver halver;
    bool wasHalf = false;
    double rate = 44100;
    int block = 512, size = 1, ins = 0, outs = 0, oldLeft = 0;
    bool silent = true;
};

//==============================================================================
struct Ahead::Type : AudioIODeviceType, private AudioIODeviceType::Listener
{
    Type (Ahead& a, std::unique_ptr<AudioIODeviceType> t) : AudioIODeviceType (t->getTypeName()), owner (a), type (std::move (t))   { type->addListener (this); }
    ~Type() override                                                        { type->removeListener (this); }

    void scanForDevices() override                                          { type->scanForDevices(); }
    StringArray getDeviceNames (bool inputs) const override                 { return type->getDeviceNames (inputs); }
    int getDefaultDeviceIndex (bool input) const override                   { return type->getDefaultDeviceIndex (input); }
    bool hasSeparateInputsAndOutputs() const override                       { return type->hasSeparateInputsAndOutputs(); }
    int getIndexOfDevice (AudioIODevice* d, bool input) const override
    {
        auto* mine = dynamic_cast<Device*> (d);
        return type->getIndexOfDevice (mine != nullptr ? mine->card.get() : d, input);
    }
    AudioIODevice* createDevice (const String& output, const String& input) override
    {
        std::unique_ptr<AudioIODevice> d (type->createDevice (output, input));
        return d != nullptr ? new Device (owner, std::move (d)) : nullptr;
    }
    void audioDeviceListChanged() override                                  { callDeviceChangeListeners(); }

    Ahead& owner;
    std::unique_ptr<AudioIODeviceType> type;
};

//==============================================================================
Ahead::Ahead() = default;
Ahead::~Ahead() = default;

std::unique_ptr<AudioIODeviceType> Ahead::wrap (std::unique_ptr<AudioIODeviceType> t)      { return std::make_unique<Type> (*this, std::move (t)); }

void Ahead::addDeviceTypes (AudioDeviceManager& to)
{
    OwnedArray<AudioIODeviceType> all;
    AudioDeviceManager().createAudioDeviceTypes (all);
    while (! all.isEmpty())
        to.addAudioDeviceType (wrap (DeviceGuard::wrap (std::unique_ptr<AudioIODeviceType> (all.removeAndReturn (0)), false)));
}

void Ahead::setStock (double seconds)       { stock = jlimit (0.0, 0.4, seconds); }
void Ahead::willJump()                      { jumpUntil = nowMs() + 500; }

bool Ahead::heard (Place& p) const
{
    if (! knowsPlace)
        return false;
    p = { heardTime, heardPlaying };
    return true;
}
} // namespace nd
