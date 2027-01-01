#include "Session.h"
#include "../net/Invite.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

/*  Inputs, outputs, input monitoring and solo of each track, as they are on this computer. They lie in the folder of the project,
    in Data/Setup, one file for each computer. */

File Session::setupFile() const
{
    return shared->folder().data().getChildFile ("Setup").getChildFile (File::createLegalFileName (thisComputer()).trim() + ".json");
}

/** As soon as the tracks are known. */
void Session::readSetup()
{
    setupRead = true;
    lent.clear();
    setup = Setup::fromVar (JSON::parse (setupFile()));
    const auto known = JSON::parse (settings.getValue ("outputs"));
    if (! setupFile().existsAsFile())
    {
        // up to 0.34 these were kept for all projects together
        const auto each = [this] (const char* key, auto f)
        {
            if (const auto v = JSON::parse (settings.getValue (key)); auto* o = v.getDynamicObject())
                for (auto& p : o->getProperties())
                    if (doc().find (p.name.toString()) != nullptr)
                        f (p.name.toString(), p.value);
        };
        each ("outputs", [this] (const String& t, const var& v)         { setup.outputs[t] = v.toString(); });
        each ("midiOutputs", [this] (const String& t, const var& v)     { setup.midi[t] = { v["device"].toString(), jlimit (1, 16, (int) v["channel"]) }; });
        each ("routes", [this] (const String& t, const var& v)
        {
            if (auto* a = v["tracks"].getArray())
                for (auto& x : *a)
                    setup.routes[t].insert (x.toString());
        });
    }
    if (const auto main = known[Document::masterId].toString(); main.isNotEmpty() && setup.outputs.count (Document::masterId) == 0)
        setup.outputs[Document::masterId] = main;       // a new project plays where the last one did
    tidySetup();
    if (rendering == nullptr)
        audio->setSolo (solo);
    connectPorts();
    readOscRows();
    applyInputs (true);
    sync();
    sendChangeMessage();
}

/** What belongs to tracks that are gone goes too: a solo that nobody sees would silence everything. */
void Session::tidySetup()
{
    const auto before = solo.size();
    setup.keepOnly ([this] (const String& t) { return t == Document::masterId || doc().find (t) != nullptr; });
    if (solo.size() != before && rendering == nullptr)
        audio->setSolo (solo);
}

void Session::keepSetup()
{
    if (! setupRead || ! folder().isOpen())
        return;
    auto mine = setup;
    for (auto& [track, l] : lent)           // somebody else is recording there, only for now
        if (l.before)   mine.inputs[track] = *l.before;
        else            mine.inputs.erase (track);
    mine.keepOnly ([this] (const String& t) { return t == Document::masterId || doc().find (t) != nullptr; });
    if (mine == keptSetup && setupFile() == keptAt)
        return;
    setupFile().getParentDirectory().createDirectory();
    if (setupFile().replaceWithText (JSON::toString (mine.toVar())))
    {
        keptSetup = std::move (mine);
        keptAt = setupFile();
    }
}

/** Tells the engine which of the chosen outputs are here now. A device may be plugged in later, or again. */
void Session::connectPorts()
{
    std::map<String, String> out;
    const auto cards = audio->getOutputs();
    for (auto& [track, id] : setup.outputs)
        if (const int i = setup.find (id, cards); i >= 0)
        {
            out[track] = cards[(size_t) i].id;
            setup.names[id] = cards[(size_t) i].name;
        }
    std::map<String, std::vector<EngineBridge::MidiTarget>> to;
    if (! setup.midi.empty() || ! setup.parallelOut.empty())
    {
        const auto all = audio->getMidiDevices (true);
        std::set<String> tracks;
        for (auto& x : setup.midi)          tracks.insert (x.first);
        for (auto& x : setup.parallelOut)   tracks.insert (x.first);
        for (auto& track : tracks)
            for (auto& p : portsOf (track, true))
                if (const int i = setup.find (p.device, all); i >= 0)
                {
                    for (int c = 1; c <= 16; ++c)
                        if (p.channels == 0 || ((p.channels >> (c - 1)) & 1) != 0)
                            to[track].push_back ({ all[(size_t) i].id, c });
                    setup.names[p.device] = all[(size_t) i].name;
                }
    }
    if (out == toldOutputs && to == toldMidi)
        return;
    audio->setOutputs (toldOutputs = std::move (out));
    audio->setMidiTargets (toldMidi = std::move (to));
    sync();
    sendChangeMessage();
}

void Session::followSetup()
{
    if (! setupRead)
    {
        if (folder().isOpen() && shared->getState() == Client::State::online)
            readSetup();
        return;
    }
    if (const auto now = monotonicMs(); now - lastSetup > 1000)
    {
        lastSetup = now;
        connectPorts();
        String here;
        for (auto* all : { &armed, &monitored, &streamed })
            for (auto& t : *all)
            {
                here << t << inputOf (t).id << "\n";
                for (auto& p : portsOf (t, false))
                    here << p.device << p.channels;
            }
        for (auto* t : doc().tracks())          // somebody else may have marked a pad
            if (isCaught (t->id))
                here << t->id << (int) recordsInput (t->id) << (int) (pads::instrumentOf (doc(), t->id) != nullptr);
        if (std::exchange (inputsHere, here) != here)
            applyInputs();
        keepSetup();
    }
}

//==============================================================================
EngineBridge::Input Session::inputOf (const String& id) const
{
    auto* t = doc().find (id);
    if (t == nullptr)
        return {};
    const bool midi = t->str ("kind") == "midi" && ! recordsInput (id);
    if (const auto chosen = setup.inputs.find (id); chosen != setup.inputs.end() && chosen->second == Setup::noInput)
        return { {}, {}, midi, false };
    if (const auto p = setup.parallelIn.find (id); p != setup.parallelIn.end() && midi)
    {
        // the first of them that is here stands for all
        const auto here = audio->getInputs();
        for (auto& port : p->second)
            if (const int i = setup.find (port.device, here); i >= 0)
                return here[(size_t) i];
        return { {}, p->second.empty() ? String() : setup.nameOf (p->second.front().device), midi, false };
    }
    std::vector<EngineBridge::Input> all;
    for (auto& i : audio->getInputs())
        if (i.midi == midi)
            all.push_back (i);
    if (const auto chosen = setup.inputs.find (id); chosen != setup.inputs.end())
    {
        if (const int i = setup.find (chosen->second, all); i >= 0)
            return all[(size_t) i];
        if (const auto name = setup.nameOf (chosen->second); name.isNotEmpty())
            return { {}, name, midi, false };
    }
    return all.empty() ? EngineBridge::Input() : all.front();
}

void Session::setInput (const String& track, const String& input, int channel)
{
    lent.erase (track);
    chosenThere.erase (track);
    setup.parallelIn.erase (track);
    setup.inputs[track] = input;
    if (channel >= 0)
        setup.channels[track] = jlimit (0, 16, channel);
    for (auto& i : audio->getInputs())
        if (i.id == input)
            setup.names[input] = i.name;
    applyArmed();
}

EngineBridge::Output Session::outputOf (const String& track) const
{
    const auto master = audio->getMasterOutput();
    if (track == Document::masterId)
        return master;
    const auto all = audio->getOutputs();
    if (const auto chosen = setup.outputs.find (track); chosen != setup.outputs.end())
        if (const int i = setup.find (chosen->second, all); i >= 0 && all[(size_t) i].id != master.id)
            return all[(size_t) i];
    return {};
}

/** The ports of the program that a project comes from. Those that are not here keep their names, and the device can come later. */
void Session::connectImported (const ImportedProject::Places& places)
{
    if (places.ports.empty())
        return;
    for (auto& [track, ports] : places.ports)
    {
        if (const auto in = ports.audioIn.isNotEmpty() ? ports.audioIn : ports.midiIn; in.isNotEmpty())
        {
            setup.inputs[track] = Setup::called (in);
            setup.channels[track] = ports.channelIn;
        }
        if (ports.audioOut.isNotEmpty())
            setup.outputs[track] = Setup::called (ports.audioOut);
        if (ports.midiOut.isNotEmpty())
            setup.midi[track] = { Setup::called (ports.midiOut), ports.channelOut };
        if (ports.monitored)
            monitored.insert (track);
    }
    connectPorts();
    applyInputs (true);
    sync();
    sendChangeMessage();
}

String Session::missingOutput (const String& track) const
{
    const auto chosen = setup.outputs.find (track);
    return chosen != setup.outputs.end() && setup.find (chosen->second, audio->getOutputs()) < 0 ? setup.nameOf (chosen->second) : String();
}

void Session::setOutput (const String& track, const String& output)
{
    if (output.isEmpty())   setup.outputs.erase (track);
    else                    setup.outputs[track] = output;
    if (track == Document::masterId)
    {
        // where the next new project plays. The others in there wait for projects that were last open in 0.34
        auto all = JSON::parse (settings.getValue ("outputs"));
        if (! all.isObject())
            all = var (new DynamicObject());
        all.getDynamicObject()->setProperty (Document::masterId, output);
        settings.setValue ("outputs", JSON::toString (all, true));
    }
    connectPorts();
    sync();
    sendChangeMessage();
}

//==============================================================================
EngineBridge::MidiTarget Session::midiTargetOf (const String& track) const
{
    const auto m = setup.midi.find (track);
    const auto told = toldMidi.find (track);
    if (const auto p = setup.parallelOut.find (track); p != setup.parallelOut.end())
        return told != toldMidi.end() && ! told->second.empty() ? told->second.front() : EngineBridge::MidiTarget { p->second.empty() ? String() : p->second.front().device, 1 };
    if (m == setup.midi.end())
        return {};
    return { told != toldMidi.end() && ! told->second.empty() ? told->second.front().device : m->second.device, m->second.channel };
}

String Session::midiTargetName (const String& track) const
{
    if (const auto all = portsOf (track, true); isParallel (track, true) && all.size() != 1)
        return all.empty() ? String() : "MIDI x" + String ((int) all.size());
    else if (isParallel (track, true))
        return setup.nameOf (all.front().device) + "  " + channelsText (all.front());
    const auto m = setup.midi.find (track);
    if (m == setup.midi.end())
        return {};
    const auto name = setup.nameOf (m->second.device);
    const auto channel = "  " + String (m->second.channel);
    return toldMidi.count (track) != 0 ? name + channel : name.isEmpty() ? String ("NOT HERE") : "NOT HERE: " + name + channel;
}

void Session::setMidiTarget (const String& track, EngineBridge::MidiTarget target)
{
    setup.parallelOut.erase (track);
    if (target.device.isEmpty())    setup.midi.erase (track);
    else                            setup.midi[track] = { target.device, target.channel };
    if (target.device.isNotEmpty() && audio->midiOuts().open (target.device) < 0)
        showMessage ("THIS MIDI OUTPUT CANNOT BE OPENED. ANOTHER PROGRAM MAY HAVE IT", 7000);
    connectPorts();
    sync();
    sendChangeMessage();
}

//==============================================================================
std::vector<Setup::Port> Session::portsOf (const String& track, bool out) const
{
    const auto& all = out ? setup.parallelOut : setup.parallelIn;
    if (const auto i = all.find (track); i != all.end())
        return i->second;
    if (out)
    {
        const auto m = setup.midi.find (track);
        return m == setup.midi.end() ? std::vector<Setup::Port>() : std::vector<Setup::Port> { { m->second.device, 1 << (m->second.channel - 1) } };
    }
    const auto now = inputOf (track);
    const auto chosen = setup.inputs.find (track);
    const auto id = now.id.isNotEmpty() ? now.id : chosen != setup.inputs.end() && chosen->second != Setup::noInput ? chosen->second : String();
    const int channel = inputChannel (track);
    return id.isEmpty() ? std::vector<Setup::Port>() : std::vector<Setup::Port> { { id, channel > 0 ? 1 << (channel - 1) : 0 } };
}

void Session::setParallel (const String& track, bool out, bool on)
{
    if (isParallel (track, out) == on)
        return;
    const auto now = portsOf (track, out);
    if (on)
    {
        (out ? setup.parallelOut : setup.parallelIn)[track] = now;
        for (auto& i : audio->getInputs())
            if (! now.empty() && i.id == now.front().device)
                setup.names[i.id] = i.name;
        if (! out && setup.inputs.count (track) != 0 && setup.inputs.at (track) == Setup::noInput)
            setup.inputs.erase (track);
    }
    else
    {
        int first = 0;
        for (int c = 16; now.empty() == false && c >= 1; --c)
            if (((now.front().channels >> (c - 1)) & 1) != 0)
                first = c;
        if (out)                setMidiTarget (track, now.empty() ? EngineBridge::MidiTarget() : EngineBridge::MidiTarget { now.front().device, jmax (1, first) });
        else if (now.empty())   setNoInput (track);
        else                    setInput (track, now.front().device, first);
        return;
    }
    connectPorts();
    applyInputs (true);
    sendChangeMessage();
}

void Session::togglePort (const String& track, bool out, const String& device, int channel)
{
    auto& all = (out ? setup.parallelOut : setup.parallelIn)[track];
    auto i = std::find_if (all.begin(), all.end(), [&] (auto& p) { return p.device == device; });
    const int bit = channel > 0 ? 1 << (channel - 1) : 0;
    if (i == all.end())
    {
        if (out && audio->midiOuts().open (device) < 0)
            return showMessage ("THIS MIDI OUTPUT CANNOT BE OPENED. ANOTHER PROGRAM MAY HAVE IT", 7000);
        all.push_back ({ device, bit });
    }
    else if (channel == 0)
    {
        if (i->channels == 0)   all.erase (i);
        else                    i->channels = 0;
    }
    else if (i->channels == 0)
        i->channels = bit;              // only this one of all
    else if ((i->channels ^= bit) == 0)
        all.erase (i);
    if (out)
    {
        for (auto& o : audio->getMidiDevices (true))
            if (o.id == device)
                setup.names[device] = o.name;
    }
    else
    {
        chosenThere.erase (track);
        for (auto& o : audio->getInputs())
            if (o.id == device)
                setup.names[device] = o.name;
    }
    connectPorts();
    applyInputs (true);
    sendChangeMessage();
}

String Session::channelsText (const Setup::Port& p)
{
    if (p.channels == 0)
        return "ALL";
    StringArray all;
    for (int c = 1; c <= 16; ++c)
        if (((p.channels >> (c - 1)) & 1) != 0)
            all.add (String (c));
    return all.size() > 3 ? "x" + String (all.size()) : all.joinIntoString (",");
}

void Session::setNoInput (const String& track)
{
    setInput (track, Setup::noInput, 0);
    bool changed = monitored.erase (track) != 0;
    if (auto* t = doc().find (track); (t == nullptr || ! routing::isRack (*t)) && armed.erase (track) != 0)
        changed = true;
    if (changed)
        applyArmed();
}

//==============================================================================
bool Session::isCaught (const String& pad) const
{
    auto* t = doc().find (pad);
    return t != nullptr && t->flag ("catch") && pads::isPad (doc(), pad) && pads::hostOf (doc(), pad) == nullptr;
}

bool Session::isCatching (const String& pad) const
{
    return isCaught (pad) && isArmed (pads::rackOf (doc(), pad)->id) && (pads::instrumentOf (doc(), pad) != nullptr || inputOf (pad).id.isNotEmpty());
}

bool Session::recordsInput (const String& pad) const
{
    return isCaught (pad) && pads::instrumentOf (doc(), pad) == nullptr && (setup.midi.count (pad) != 0 || setup.parallelOut.count (pad) != 0);
}

void Session::toggleCatch (const String& pad)
{
    auto* t = doc().find (pad);
    if (t == nullptr || recordWanted || mayNot())
        return;
    if (pads::hostOf (doc(), pad) != nullptr)
        return showMessage ("THIS PAD PLAYS ON ANOTHER ONE. ITS NOTES ARE RECORDED THERE");
    const bool on = ! t->flag ("catch");
    Changes c { Change::set (pad, { { "catch", on } }) };
    for (auto& x : edits::livePlaylist (doc(), pad))
        c.push_back (x);
    perform (c);
    applyInputs();
}
