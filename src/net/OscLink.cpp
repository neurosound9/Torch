#include "OscLink.h"
#include "Wire.h"
#include <juce_osc/juce_osc.h>

namespace nd
{
struct OscLink::Impl : juce::OSCReceiver::Listener<juce::OSCReceiver::MessageLoopCallback>
{
    explicit Impl (OscLink& o) : owner (o)      { in.addListener (this); }
    ~Impl() override                            { in.removeListener (this); }

    void oscMessageReceived (const juce::OSCMessage& m) override
    {
        const auto parts = juce::StringArray::fromTokens (m.getAddressPattern().toString(), "/", {});      // "", "torch", ...
        if (parts.size() < 3 || parts[1] != "torch" || owner.onWish == nullptr)
            return;
        Wish w;
        if (parts[2] == "track" && parts.size() == 5)
        {
            w.track = juce::URL::removeEscapeChars (parts[3]);
            w.what = parts[4];
        }
        else if (parts[2] == "master" && parts.size() == 4)
        {
            w.track = "master";
            w.what = parts[3];
        }
        else if (parts.size() == 3)
            w.what = parts[2];
        else
            return;
        if (! m.isEmpty())
        {
            const auto& a = m[0];
            w.hasValue = a.isFloat32() || a.isInt32();
            w.value = a.isFloat32() ? (double) a.getFloat32() : a.isInt32() ? (double) a.getInt32() : 0.0;
            if (a.isString())
            {
                w.hasValue = true;
                w.value = a.getString().getDoubleValue();
            }
        }
        if (! std::isfinite (w.value))
            return;
        if (w.what == "refresh")
            owner.sent.clear();
        else
            owner.onWish (w);
    }
    void oscBundleReceived (const juce::OSCBundle& b) override
    {
        for (auto& e : b)
            if (e.isMessage())
                oscMessageReceived (e.getMessage());
            else
                oscBundleReceived (e.getBundle());
    }

    /** Alone: two programs on one port would take the messages away from each other. */
    bool listen (int port)
    {
        socket = std::make_unique<juce::DatagramSocket>();
        socket->setEnablePortReuse (false);
        return socket->bindToPort (port) && in.connectToSocket (*socket);
    }

    OscLink& owner;
    std::unique_ptr<juce::DatagramSocket> socket;
    juce::OSCReceiver in { "Torch OSC" };
    juce::OSCSender out;
};

OscLink::OscLink() : impl (std::make_unique<Impl> (*this)) {}
OscLink::~OscLink() = default;

void OscLink::setSettings (const Settings& s)
{
    const auto was = std::exchange (now, s);
    juce::StringArray problems;
    if (was.receives != s.receives || was.portIn != s.portIn || wrong.isNotEmpty())
    {
        impl->in.disconnect();
        impl->socket.reset();
        if (s.receives && ! impl->listen (s.portIn))
            problems.add ("Another program has port " + String (s.portIn) + ". Choose another one.");
    }
    if (was.sends != s.sends || was.portOut != s.portOut || was.address != s.address || wrong.isNotEmpty())
    {
        impl->out.disconnect();
        if (s.sends && ! impl->out.connect (s.address, s.portOut))
            problems.add ("Nothing can be sent to " + s.address + ".");
    }
    wrong = problems.joinIntoString (" ");
    sent.clear();
}

void OscLink::send (const std::vector<ShowFeed::Entry>& tracks, const ShowFeed::Clock& clock, ShowFeed& feed)
{
    if (! now.sends)
        return;
    const auto t = monotonicMs();
    // a packet can get lost, and somebody may begin to listen later
    if (t - allAt > 3000)
    {
        allAt = t;
        sent.clear();
    }
    const auto tell = [&] (const String& address, double value)
    {
        const auto v = (float) value;
        if (const auto s = sent.find (address); s != sent.end() && s->second == v)
            return;
        sent[address] = v;
        impl->out.send (juce::OSCAddressPattern (address), v);
    };
    if (now.clock)
    {
        tell ("/torch/play", clock.playing);
        tell ("/torch/record", clock.recording);
        tell ("/torch/bpm", clock.bpm);
        if (t - clockAt > 15)
        {
            clockAt = t;
            tell ("/torch/beat", clock.beat);
            tell ("/torch/seconds", clock.seconds);
            tell ("/torch/bar", 1 + std::floor (juce::jmax (0.0, clock.beat) / clock.beatsInBar() + 1.0e-9));
        }
    }
    const bool levels = now.levels && t - levelsAt > 45;
    if (levels)
        levelsAt = t;
    std::map<String, String> places;
    int number = 0;
    for (auto& e : tracks)
    {
        const bool master = e.kind == 3;
        const auto place = master ? String ("/torch/master/") : "/torch/track/" + String (++number) + "/";
        places[e.id] = place;
        if (now.mixer)
        {
            if (const auto key = place + "name#" + e.name; ! master && sent.count (key) == 0)
            {
                sent[key] = 0;
                impl->out.send (juce::OSCAddressPattern (place + "name"), e.name);
            }
            tell (place + "volume", e.volume);
            if (! master)
            {
                tell (place + "pan", e.pan);
                tell (place + "mute", e.mute);
                tell (place + "solo", e.solo);
                tell (place + "rec", e.armed);
            }
        }
        if (levels)
            tell (place + "level", juce::Decibels::gainToDecibels (feed.takePeak (e.id), -100.0f));
    }
    if (now.notes)
        for (auto& n : feed.takeNotes (t + 4))
            if (const auto place = places.find (n.track); place != places.end())
            {
                const auto& m = n.message;
                const auto two = [&] (const char* what, int a, int b) { impl->out.send (juce::OSCAddressPattern (place->second + what), a, b); };
                if (m.isNoteOnOrOff())                              two ("note", m.getNoteNumber(), m.isNoteOn() ? m.getVelocity() : 0);
                else if (m.isAllNotesOff() || m.isAllSoundOff())    two ("note", -1, 0);
                else if (m.isController())                          two ("cc", m.getControllerNumber(), m.getControllerValue());
                else if (m.isPitchWheel())                          impl->out.send (juce::OSCAddressPattern (place->second + "bend"), (float) (m.getPitchWheelValue() - 8192) / 8192.0f);
            }
}
} // namespace nd
