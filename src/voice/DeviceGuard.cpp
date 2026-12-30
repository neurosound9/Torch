#include "DeviceGuard.h"
#include <thread>

namespace nd
{
using juce::String;
using juce::File;
using juce::var;

std::function<void (juce::OwnedArray<juce::AudioIODeviceType>&)> DeviceGuard::more;
int DeviceGuard::patience = 7000;

DeviceGuard& DeviceGuard::get()
{
    static DeviceGuard one;
    return one;
}

//==============================================================================
static var toVar (const DeviceGuard::Pair& p)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", p.type);
    o->setProperty ("out", p.out);
    o->setProperty ("in", p.in);
    return o;
}

static DeviceGuard::Pair pairOf (const var& v)      { return { v["type"].toString(), v["out"].toString(), v["in"].toString() }; }

std::vector<DeviceGuard::Device> DeviceGuard::remember (const File& f)
{
    const juce::ScopedLock l (lock);
    file = f;
    out.clear();
    std::vector<Device> fresh;
    const auto v = juce::JSON::parse (f);
    if (auto* a = v["leftOut"].getArray())
        for (auto& x : *a)
            out.insert ({ x["type"].toString(), x["name"].toString() });
    if (v["opening"].isObject())
    {
        // it never came back from there
        const auto p = pairOf (v["opening"]);
        for (auto& name : p.isEmpty() ? juce::StringArray { String() } : juce::StringArray { p.out, p.in })
            if ((p.isEmpty() || name.isNotEmpty()) && out.insert ({ p.type, name }).second)
                fresh.push_back ({ p.type, name });
        write();
    }
    return fresh;
}

void DeviceGuard::write() const
{
    if (file == File())
        return;
    auto* o = new juce::DynamicObject();
    const var v (o);
    juce::Array<var> all;
    for (auto& d : out)
    {
        auto* x = new juce::DynamicObject();
        x->setProperty ("type", d.type);
        x->setProperty ("name", d.name);
        all.add (x);
    }
    o->setProperty ("leftOut", all);
    if (isOpening)
        o->setProperty ("opening", toVar (opening));
    file.getParentDirectory().createDirectory();
    file.replaceWithText (juce::JSON::toString (v));
}

std::set<DeviceGuard::Device> DeviceGuard::leftOut() const
{
    const juce::ScopedLock l (lock);
    return out;
}

bool DeviceGuard::isLeftOut (const Pair& p) const
{
    const juce::ScopedLock l (lock);
    return out.count ({ p.type, {} }) != 0 || (p.out.isNotEmpty() && out.count ({ p.type, p.out }) != 0) || (p.in.isNotEmpty() && out.count ({ p.type, p.in }) != 0);
}

void DeviceGuard::leaveOut (const Device& d)
{
    const juce::ScopedLock l (lock);
    if (out.insert (d).second)
        write();
}

void DeviceGuard::retry()
{
    const juce::ScopedLock l (lock);
    out.clear();
    good.clear();
    write();
}

void DeviceGuard::begin (const Pair& p)
{
    const juce::ScopedLock l (lock);
    opening = p;
    isOpening = true;
    write();
}

void DeviceGuard::end()
{
    const juce::ScopedLock l (lock);
    isOpening = false;
    write();
}

//==============================================================================
/** Starts the second copy. "p" becomes what it has really opened. */
DeviceGuard::Outcome DeviceGuard::run (Pair& p)
{
    const juce::TemporaryFile order (".json");
    order.getFile().replaceWithText (juce::JSON::toString (toVar (p)));
    juce::ChildProcess child;
    if (! child.start (juce::StringArray { File::getSpecialLocation (File::currentExecutableFile).getFullPathName(), option, order.getFile().getFullPathName() }, 0))
        return Outcome::fine;               // nothing is known about it then, and it is opened as ever
    const auto since = juce::Time::getMillisecondCounter();
    while (child.isRunning() && (int) (juce::Time::getMillisecondCounter() - since) < patience)
        juce::Thread::sleep (15);
    const auto said = juce::JSON::parse (order.getFile());
    if (child.isRunning())
        child.kill();
    if (const auto what = pairOf (said["trying"]); said["trying"].isObject())
        p = what;
    return said["done"] ? Outcome::fine : Outcome::broken;
}

bool DeviceGuard::checkNow (Pair p)
{
    {
        const juce::ScopedLock l (lock);
        if (good.count (p) != 0)
            return true;
    }
    if (isLeftOut (p))
        return false;
    const auto asked = p;
    if (run (p) == Outcome::fine)
    {
        const juce::ScopedLock l (lock);
        for (auto& x : { asked, p, Pair { p.type, p.out, {} }, Pair { p.type, {}, p.in } })
            good.insert (x);
        return true;
    }
    if (p.isEmpty())
    {
        leaveOut ({ p.type, {} });          // it did not get as far as opening one
        return false;
    }
    // which of the two is it?
    bool found = false;
    if (p.out.isNotEmpty() && p.in.isNotEmpty() && p.out != p.in)
        for (auto half : { Pair { p.type, p.out, {} }, Pair { p.type, {}, p.in } })
            if (auto h = half; run (h) == Outcome::broken)
            {
                leaveOut ({ p.type, half.out + half.in });
                found = true;
            }
    if (! found)
        for (auto& name : { p.out, p.in })
            if (name.isNotEmpty())
                leaveOut ({ p.type, name });
    return false;
}

void DeviceGuard::check (Pair p, std::function<void (bool)> done)
{
    {
        const juce::ScopedLock l (lock);
        if (good.count (p) != 0)
            return done (true);
    }
    if (isLeftOut (p))
        return done (false);
    std::thread ([p, done = std::move (done)]
    {
        const bool ok = get().checkNow (p);
        juce::MessageManager::callAsync ([done, ok] { done (ok); });
    }).detach();
}

namespace
{
struct Silence : juce::AudioIODeviceCallback
{
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int n, int samples, const juce::AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < n; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear (out[c], samples);
    }
    void audioDeviceAboutToStart (juce::AudioIODevice*) override    {}
    void audioDeviceStopped() override                              {}
};
} // namespace

bool DeviceGuard::runHelper (const juce::StringArray& args)
{
    const auto at = args.indexOf (option);
    if (at < 0 || at + 1 >= args.size())
        return false;
    const File report (args[at + 1]);
    auto p = pairOf (juce::JSON::parse (report));
    const auto say = [&report] (const Pair& now, bool done)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("trying", toVar (now));
        o->setProperty ("done", done);
        report.replaceWithText (juce::JSON::toString (var (o)));
    };

    juce::OwnedArray<juce::AudioIODeviceType> types;
    juce::AudioDeviceManager().createAudioDeviceTypes (types);
    if (more)
        more (types);
    const bool any = p.isEmpty();
    for (auto* t : types)
    {
        if (! any && t->getTypeName() != p.type)
            continue;
        say ({ t->getTypeName(), {}, {} }, false);
        t->scanForDevices();
        if (any)
        {
            const auto usual = [t] (bool input) { const auto names = t->getDeviceNames (input); return names[juce::jmax (0, t->getDefaultDeviceIndex (input))]; };
            p = { t->getTypeName(), usual (false), usual (true) };
            if (p.isEmpty())
                continue;
        }
        say (p, false);
        if (const std::unique_ptr<juce::AudioIODevice> d { t->createDevice (p.out, p.in) })
        {
            juce::BigInteger ins, outs;
            ins.setRange (0, p.in.isEmpty() ? 0 : 1, true);
            outs.setRange (0, p.out.isEmpty() ? 0 : 2, true);
            const auto rates = d->getAvailableSampleRates();
            const auto rate = rates.contains (48000.0) ? 48000.0 : rates.contains (44100.0) || rates.isEmpty() ? 44100.0 : rates[0];
            if (d->open (ins, outs, rate, d->getDefaultBufferSize()).isEmpty())
            {
                Silence nothing;
                d->start (&nothing);
                juce::Thread::sleep (250);
                d->stop();
                d->close();
            }
        }
        break;
    }
    say (p, true);
    return true;
}

//==============================================================================
struct DeviceGuard::WrappedDevice : juce::AudioIODevice
{
    WrappedDevice (std::unique_ptr<juce::AudioIODevice> d, Pair p, bool t) : AudioIODevice (d->getName(), d->getTypeName()), card (std::move (d)), names (std::move (p)), tried (t) {}

    String open (const juce::BigInteger& in, const juce::BigInteger& outs, double rate, int block) override
    {
        failed = get().isLeftOut (names) || (tried && ! get().checkNow (names));
        if (failed)
            return error;
        get().begin (names);
        const auto e = card->open (in, outs, rate, block);
        get().end();
        return e;
    }
    void start (juce::AudioIODeviceCallback* c) override
    {
        if (failed)
            return;
        get().begin (names);
        card->start (c);
        get().end();
    }
    String getLastError() override                                  { return failed ? String (error) : card->getLastError(); }
    void close() override                                           { if (! failed) card->close(); }
    bool isOpen() override                                          { return ! failed && card->isOpen(); }
    void stop() override                                            { if (! failed) card->stop(); }
    bool isPlaying() override                                       { return ! failed && card->isPlaying(); }
    juce::StringArray getOutputChannelNames() override              { return card->getOutputChannelNames(); }
    juce::StringArray getInputChannelNames() override               { return card->getInputChannelNames(); }
    std::optional<juce::BigInteger> getDefaultOutputChannels() const override   { return card->getDefaultOutputChannels(); }
    std::optional<juce::BigInteger> getDefaultInputChannels() const override    { return card->getDefaultInputChannels(); }
    juce::Array<double> getAvailableSampleRates() override          { return card->getAvailableSampleRates(); }
    juce::Array<int> getAvailableBufferSizes() override             { return card->getAvailableBufferSizes(); }
    int getDefaultBufferSize() override                             { return card->getDefaultBufferSize(); }
    int getCurrentBufferSizeSamples() override                      { return card->getCurrentBufferSizeSamples(); }
    double getCurrentSampleRate() override                          { return card->getCurrentSampleRate(); }
    int getCurrentBitDepth() override                               { return card->getCurrentBitDepth(); }
    juce::BigInteger getActiveOutputChannels() const override       { return card->getActiveOutputChannels(); }
    juce::BigInteger getActiveInputChannels() const override        { return card->getActiveInputChannels(); }
    int getOutputLatencyInSamples() override                        { return card->getOutputLatencyInSamples(); }
    int getInputLatencyInSamples() override                         { return card->getInputLatencyInSamples(); }
    juce::AudioWorkgroup getWorkgroup() const override              { return card->getWorkgroup(); }
    bool hasControlPanel() const override                           { return card->hasControlPanel(); }
    bool showControlPanel() override                                { return card->showControlPanel(); }
    bool setAudioPreprocessingEnabled (bool on) override            { return card->setAudioPreprocessingEnabled (on); }
    int getXRunCount() const noexcept override                      { return card->getXRunCount(); }

    std::unique_ptr<juce::AudioIODevice> card;
    const Pair names;
    const bool tried;
    bool failed = false;
};

struct DeviceGuard::WrappedType : juce::AudioIODeviceType, private juce::AudioIODeviceType::Listener
{
    WrappedType (std::unique_ptr<juce::AudioIODeviceType> t, bool first) : AudioIODeviceType (t->getTypeName()), type (std::move (t)), tried (first)     { type->addListener (this); }
    ~WrappedType() override                                         { type->removeListener (this); }

    void scanForDevices() override
    {
        const Pair all { getTypeName(), {}, {} };
        listed = ! get().isLeftOut (all);
        if (! listed)
            return;
        get().begin (all);
        type->scanForDevices();
        get().end();
    }
    juce::StringArray getDeviceNames (bool inputs) const override   { return listed ? type->getDeviceNames (inputs) : juce::StringArray(); }
    int getDefaultDeviceIndex (bool input) const override           { return listed ? type->getDefaultDeviceIndex (input) : -1; }
    bool hasSeparateInputsAndOutputs() const override               { return type->hasSeparateInputsAndOutputs(); }
    int getIndexOfDevice (juce::AudioIODevice* d, bool input) const override
    {
        auto* mine = dynamic_cast<WrappedDevice*> (d);
        return listed ? type->getIndexOfDevice (mine != nullptr ? mine->card.get() : d, input) : -1;
    }
    juce::AudioIODevice* createDevice (const String& output, const String& input) override
    {
        const Pair names { getTypeName(), output, input };
        if (! listed || names.isEmpty())
            return nullptr;
        // some drivers are loaded here already
        if (get().isLeftOut (names) || (tried && ! get().checkNow (names)))
            return nullptr;
        get().begin (names);
        std::unique_ptr<juce::AudioIODevice> d (type->createDevice (output, input));
        get().end();
        return d != nullptr ? new WrappedDevice (std::move (d), names, tried) : nullptr;
    }
    void audioDeviceListChanged() override                          { callDeviceChangeListeners(); }

    std::unique_ptr<juce::AudioIODeviceType> type;
    const bool tried;
    bool listed = false;
};

std::unique_ptr<juce::AudioIODeviceType> DeviceGuard::wrap (std::unique_ptr<juce::AudioIODeviceType> t, bool tried)
{
    return std::make_unique<WrappedType> (std::move (t), tried);
}

void DeviceGuard::Manager::createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& to)
{
    juce::OwnedArray<juce::AudioIODeviceType> all;
    AudioDeviceManager::createAudioDeviceTypes (all);
    while (! all.isEmpty())
    {
        std::unique_ptr<juce::AudioIODeviceType> t (all.removeAndReturn (0));
        const bool asio = t->getTypeName() == "ASIO";       // the DAW may be using it, and many drivers only serve one program
        to.add (wrap (std::move (t), ! asio).release());
    }
}
} // namespace nd
