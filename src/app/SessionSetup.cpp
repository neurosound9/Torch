#include "Session.h"
#include "../net/Invite.h"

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
    std::map<String, EngineBridge::MidiTarget> to;
    if (! setup.midi.empty())
    {
        const auto all = audio->getMidiDevices (true);
        for (auto& [track, m] : setup.midi)
            if (const int i = setup.find (m.device, all); i >= 0)
            {
                to[track] = { all[(size_t) i].id, m.channel };
                setup.names[m.device] = all[(size_t) i].name;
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
                here << t << inputOf (t).id << "\n";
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
    const bool midi = t->str ("kind") == "midi";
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
    if (m == setup.midi.end())
        return {};
    const auto told = toldMidi.find (track);
    return { told != toldMidi.end() ? told->second.device : m->second.device, m->second.channel };
}

String Session::midiTargetName (const String& track) const
{
    const auto m = setup.midi.find (track);
    if (m == setup.midi.end())
        return {};
    const auto name = setup.nameOf (m->second.device);
    const auto channel = "  " + String (m->second.channel);
    return toldMidi.count (track) != 0 ? name + channel : name.isEmpty() ? String ("NOT HERE") : "NOT HERE: " + name + channel;
}

void Session::setMidiTarget (const String& track, EngineBridge::MidiTarget target)
{
    if (target.device.isEmpty())    setup.midi.erase (track);
    else                            setup.midi[track] = { target.device, target.channel };
    if (target.device.isNotEmpty() && audio->midiOuts().open (target.device) < 0)
        showMessage ("THIS MIDI OUTPUT CANNOT BE OPENED. ANOTHER PROGRAM MAY HAVE IT", 7000);
    connectPorts();
    sync();
    sendChangeMessage();
}
