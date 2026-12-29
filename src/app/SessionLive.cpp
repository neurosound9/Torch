#include "Session.h"
#include "../core/Pads.h"
#include "PluginWindow.h"
#include "../core/Routing.h"

/** What is played live: input monitoring, remote tracks, synthesizers outside, recording with a colleague's sound card,
    the wave while it is recorded, and the voices of the chat. */

using namespace juce;
using namespace nd;

//==============================================================================
void Session::readLiveSettings()
{
    const auto each = [this] (const char* key, auto f)
    {
        if (const auto v = JSON::parse (settings.getValue (key)); auto* o = v.getDynamicObject())
            for (auto& p : o->getProperties())
                f (p.name.toString(), p.value);
    };
    each ("midiOutputs", [this] (const String& t, const var& v)
    {
        midiTargets[t] = { v["device"].toString(), jlimit (1, 16, (int) v["channel"]) };
    });
    each ("routes", [this] (const String& remote, const var& v)
    {
        if (auto* a = v["tracks"].getArray())
            for (auto& x : *a)
                routes[remote].insert (x.toString());
    });
    audio->setMidiTargets (midiTargets);
    each ("midiIn",  [this] (const String& d, const var& v) { midiIn[d] = MidiRules::fromVar (v); });
    each ("midiOut", [this] (const String& d, const var& v) { midiOut[d] = MidiRules::fromVar (v); });
    audio->setMidiRules (midiIn, midiOut);
    talk->cleaner.gain = (float) jlimit (0.0, 4.0, settings.getDoubleValue ("ownVoice", 1.0));
    talk->cleaner.removesNoise = settings.getValue ("voiceNoise") != "stays";
}

void Session::saveMap (const char* key, const var& v)       { settings.setValue (key, JSON::toString (v, true)); }

//==============================================================================
void Session::toggleMonitored (const String& id)
{
    auto* t = doc().find (id);
    if (t == nullptr || routing::isBus (*t) || routing::isRemote (*t) || pads::isPad (doc(), id))
        return;
    if (monitored.erase (id) == 0)
    {
        if (auto* owner = shared->ownerOf (id))
            return showMessage (owner->name.toUpperCase() + " RECORDS ON THIS TRACK. THE HEADPHONES LET YOU HEAR THEM");
        if (inputOf (id).id.isEmpty())
            return showMessage ("NO INPUT. CHOOSE A SOUND CARD IN SETTINGS > AUDIO DEVICES");
        monitored.insert (id);
    }
    applyInputs();
    sync();
    sendChangeMessage();
}

void Session::toggleStreaming (const String& id)
{
    auto* t = doc().find (id);
    if (t == nullptr || t->str ("kind") != "midi")
        return;
    if (streamed.erase (id) == 0)
    {
        if (mayNot())
            return;
        if (inputOf (id).id.isEmpty())
            return showMessage ("NO MIDI INPUT");
        streamed.insert (id);
        if (shared->ownerOf (id) == nullptr && ! isArmed (id))
            monitored.insert (id);              // or the only one who does not hear it is the one who plays
        showMessage ("THE OTHERS HEAR WHAT YOU PLAY INTO " + t->str ("name").toUpperCase());
    }
    applyInputs();
    sync();
    sendChangeMessage();
}

void Session::setInputChannel (const String& track, int channel)
{
    inputChannels[track] = jlimit (0, 16, channel);
    applyArmed();
}

/** Tells the engine what to do with the inputs. */
void Session::applyInputs (bool again)
{
    const auto routedToSomebody = [this] (const String& track)
    {
        return std::any_of (routes.begin(), routes.end(), [&] (auto& r) { return r.second.count (track) != 0 && isMyRemote (r.first) && ! remoteState (r.first).listeners.isEmpty(); });
    };
    std::map<String, EngineBridge::TrackInput> wanted;
    auto all = armed;
    all.insert (monitored.begin(), monitored.end());
    all.insert (streamed.begin(), streamed.end());
    for (auto& t : all)
        if (const auto i = inputOf (t); i.id.isNotEmpty())
        {
            const bool heard = monitored.count (t) != 0;
            wanted[t] = { i.id, i.midi ? inputChannel (t) : 0, armed.count (t) != 0, heard, ! heard && (i.midi ? armed.count (t) == 0 : routedToSomebody (t)) };
        }
    audio->setInputs (wanted, again);
    followPiano();
}

//==============================================================================
EngineBridge::MidiTarget Session::midiTargetOf (const String& track) const
{
    const auto t = midiTargets.find (track);
    return t != midiTargets.end() ? t->second : EngineBridge::MidiTarget();
}

String Session::midiTargetName (const String& track) const
{
    const auto target = midiTargetOf (track);
    if (target.device.isEmpty())
        return {};
    StringArray names;
    const auto all = EngineBridge::getMidiOutputs (names);
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].device == target.device)
            return names[(int) i] + "  " + String (target.channel);
    return "NOT HERE";
}

void Session::setMidiTarget (const String& track, EngineBridge::MidiTarget target)
{
    if (target.device.isEmpty())    midiTargets.erase (track);
    else                            midiTargets[track] = target;
    DynamicObject::Ptr all = new DynamicObject();
    for (auto& [t, m] : midiTargets)
        all->setProperty (t, message ("out", { { "device", m.device }, { "channel", m.channel } }));
    saveMap ("midiOutputs", all.get());
    if (target.device.isNotEmpty() && audio->midiOuts().open (target.device) < 0)
        showMessage ("THIS MIDI OUTPUT CANNOT BE OPENED. ANOTHER PROGRAM MAY HAVE IT", 7000);
    audio->setMidiTargets (midiTargets);
    sync();
    sendChangeMessage();
}

//==============================================================================
bool Session::isMyRemote (const String& id) const
{
    auto* t = doc().find (id);
    return t != nullptr && routing::isRemote (*t) && t->str ("owner") == shared->userName();
}

void Session::addRemote()
{
    int count = 1;
    for (auto* t : doc().tracks())
        count += routing::isRemote (*t) && t->str ("owner") == shared->userName() ? 1 : 0;
    String id;
    auto c = edits::addTrack (doc(), "remote", shared->userName() + (count > 1 ? " remote " + String (count) : " remote"), &id);
    c.front().props["owner"] = shared->userName();
    perform (c);
    if (doc().find (id) != nullptr)
        select (id, {});
}

const Session::Route& Session::routeOf (const String& remote) const
{
    static const Route none;
    const auto r = routes.find (remote);
    return r != routes.end() ? r->second : none;
}

void Session::setRoute (const String& remote, Route route)
{
    routes[remote] = std::move (route);
    DynamicObject::Ptr all = new DynamicObject();
    for (auto& [id, r] : routes)
    {
        if (r.empty())
            continue;
        Array<var> tracks;
        for (auto& t : r)
            tracks.add (t);
        all->setProperty (id, message ("route", { { "tracks", tracks } }));
    }
    saveMap ("routes", all.get());
    applyInputs();
    sendChangeMessage();
}

void Session::setRemoteMaster (const String& remote, bool on)       { perform ({ Change::set (remote, { { "master", on } }) }); }
void Session::setRemoteQuality (const String& remote, bool best)    { perform ({ Change::set (remote, { { "quality", best } }) }); }

bool Session::isLive (const String& id) const
{
    auto* t = doc().find (id);
    if (t == nullptr)
        return false;
    if (! routing::isBus (*t))
        return (isMonitored (id) || isArmed (id)) && t->str ("kind") != "remote";
    // a bus: whether something that is played live runs into it
    const auto graph = routing::resolve (doc());
    std::set<String> into { id };
    for (size_t before = 0; before != into.size();)
    {
        before = into.size();
        for (auto& [from, to] : graph.output)
            if (into.count (to) != 0)
                into.insert (from);
        for (auto* s : graph.sends)
            if (s->flag ("on") && into.count (s->str ("to")) != 0)
                into.insert (s->parent());
    }
    return std::any_of (into.begin(), into.end(), [&] (auto& i) { return i != id && isMonitored (i); });
}

void Session::toggleRemote (const String& remote)
{
    if (deaf.erase (remote) == 0)
        deaf.insert (remote);
    followInputs();
    sendChangeMessage();
}

Session::RemoteState Session::remoteState (const String& remote) const
{
    RemoteState s;
    auto* t = doc().find (remote);
    if (t == nullptr || ! routing::isRemote (*t))
        return s;
    s.owner = t->str ("owner");
    s.mine = s.owner == shared->userName();
    s.here = s.mine;
    for (auto& o : shared->getOthers())
    {
        s.here = s.here || o.name == s.owner;
        if (s.mine && o.listens.count (remote) != 0)
            s.listeners.add (o.name);
    }
    s.direct = inputShare->isDirect (remote);
    if (s.mine)
        s.streaming = inputShare->isSending (remote) && inputShare->isConnected (remote);
    else if (const auto d = inputShare->getDelay (remote); d > 0)
    {
        s.streaming = true;
        auto* card = audio->devices().getCurrentAudioDevice();
        s.delay = d + (card != nullptr ? 1000.0 * card->getOutputLatencyInSamples() / jmax (1.0, card->getCurrentSampleRate()) : 0.0);
    }
    return s;
}

/** My remote tracks go to whoever listens, and I listen to those of the others. */
void Session::followStreams (std::map<String, InputShare::Source>& out, std::map<String, InputShare::Whose>& in, std::set<String>& tracks)
{
    const bool online = shared->getState() == Client::State::online;
    std::map<String, EngineBridge::Stream> streams;
    std::set<String> pastMaster, only;
    bool iSendMaster = false, heardMaster = false;
    std::vector<const Entity*> theirs;
    if (online)
        for (auto* t : doc().tracks())
        {
            if (! routing::isRemote (*t))
                continue;
            if (t->str ("owner") != shared->userName())
            {
                theirs.push_back (t);
                continue;
            }
            if (remoteState (t->id).listeners.isEmpty())
                continue;
            EngineBridge::Stream s;
            s.master = t->flag ("master");
            s.urgent = ! t->flag ("quality");
            for (auto& id : routeOf (t->id))
                if (isLive (id))
                    s.tracks.insert (id);
            iSendMaster = iSendMaster || s.master;
            if (s.master || ! s.tracks.empty())
            {
                out[t->id] = { {}, t->flag ("quality") };
                streams[t->id] = std::move (s);
            }
        }

    for (auto* t : theirs)
    {
        const Client::Person* owner = nullptr;
        for (auto& o : shared->getOthers())
            if (o.name == t->str ("owner"))
                owner = &o;
        if (owner == nullptr || ! hearsRemote (t->id))
            continue;
        in[t->id] = { owner->id, t->flag ("quality") };
        tracks.insert (t->id);
        // it has been through their master already, and mine would send it back to them
        if (t->flag ("master") || iSendMaster)
            pastMaster.insert (t->id);
        if (t->flag ("master") && inputShare->getDelay (t->id) > 0)
            heardMaster = true;
        only.insert (t->id);
    }

    // who hears somebody's master does not want the same song from here at the same time
    const auto now = monotonicMs();
    if (heardMaster)
        onlySince = now;
    if (onlySince > 0 && now - onlySince < 1500)
    {
        only.insert (monitored.begin(), monitored.end());
        for (auto& t : armed)
            if (auto* e = doc().find (t); e != nullptr && e->str ("kind") == "midi")
                only.insert (t);
        for (auto& [t, who] : listening)
            only.insert (t);
    }
    else
        only.clear();

    if (rendering != nullptr)
        return;
    applyInputs();
    audio->setPastMaster (pastMaster);
    audio->setOnly (only);
    audio->setStreams (streams, *inputShare);
}

//==============================================================================
void Session::askInputsOf (int person)          { shared->sendNote (person, "inputs?", {}); }

const std::vector<EngineBridge::Input>& Session::inputsOf (int person) const
{
    static const std::vector<EngineBridge::Input> none;
    const auto i = theirInputs.find (person);
    return i != theirInputs.end() ? i->second : none;
}

void Session::armAt (int person, const String& track, const String& input, bool on)
{
    if (mayNot())
        return;
    auto* p = shared->personCalled (person);
    if (p == nullptr)
        return;
    if (p->observer)
        return showMessage (p->name.toUpperCase() + " IS AN OBSERVER AND CANNOT RECORD");
    if (on && isArmed (track))
        return showMessage ("THIS TRACK IS ARMED HERE. LET IT GO FIRST");
    shared->sendNote (person, "arm", track, JSON::toString (message ("arm", { { "input", input }, { "on", on } }), true));
    if (on)
        showMessage ("ASKED " + p->name.toUpperCase() + (p->alone ? "'S TORCH. THEY WORK IN SOLO VIEW, SO THEIR OWN REC BUTTON STARTS THEIR RECORDING" : "'S TORCH"), 5000);
}

void Session::armWished (const Client::Note& n)
{
    auto* p = shared->personCalled (n.from);
    if (p == nullptr)
        return;
    const auto name = p->name;
    if (n.what == "inputs?")
    {
        Array<var> list;
        for (auto& i : inputs())
            list.add (message ("input", { { "id", i.id }, { "name", i.name }, { "midi", i.midi }, { "stereo", i.stereo } }));
        return shared->sendNote (n.from, "inputs", {}, JSON::toString (var (list), true));
    }
    if (n.what == "inputs")
    {
        auto& known = theirInputs[n.from];
        known.clear();
        if (const auto v = JSON::parse (n.text); auto* a = v.getArray())
            for (auto& i : *a)
                if (known.size() < 256)
                    known.push_back ({ i["id"].toString(), i["name"].toString().substring (0, 60), (bool) i["midi"], (bool) i["stereo"] });
        if (onInputsKnown)
            onInputsKnown (n.from);
        return;
    }
    if (n.what == "armNo")
        return showMessage (name.toUpperCase() + (n.text.isNotEmpty() ? " " + n.text.toUpperCase() : String (" DID NOT ALLOW THAT")), 7000);
    if (n.what == "armYes")
        return showMessage (name.toUpperCase() + "'S SOUND CARD IS READY TO RECORD ON THIS TRACK", 5000);
    if (n.what != "arm" || p->observer)
        return;

    const auto wish = JSON::parse (n.text);
    const auto input = wish["input"].toString();
    const bool on = wish["on"];
    auto* t = doc().find (n.track);
    if (t == nullptr || isObserver())
        return shared->sendNote (n.from, "armNo", n.track, "cannot do that now");
    if (! on)
    {
        if (mayArm.count (n.from) == 0)
            shared->sendNote (n.from, "armNo", n.track, "armed this track themselves");
        else if (isArmed (n.track))
            toggleArmed (n.track);
        return;
    }
    const auto doIt = [this, from = n.from, name, track = n.track, input]
    {
        const auto known = inputs();
        const bool there = input.isEmpty() || std::any_of (known.begin(), known.end(), [&] (auto& i) { return i.id == input; });
        if (! there || recordWanted)
            return shared->sendNote (from, "armNo", track, there ? "is recording now" : "has no such input any more");
        const auto chosen = chosenInputs.find (track);
        Lent mine { from, chosen != chosenInputs.end() ? std::optional (chosen->second) : std::nullopt };
        if (const auto before = lent.find (track); before != lent.end())
            mine.before = before->second.before;
        chosenThere.erase (track);
        if (input.isNotEmpty())
            chosenInputs[track] = input;
        lent.erase (track);
        if (isArmed (track))
            applyArmed();
        else
            toggleArmed (track);
        if (isArmed (track))
            lent[track] = std::move (mine);         // my own input comes back when it is let go
        else if (mine.before)
            chosenInputs[track] = *mine.before;
        else
            chosenInputs.erase (track);
        shared->sendNote (from, isArmed (track) ? "armYes" : "armNo", track);
        if (isArmed (track))
            showMessage (name.toUpperCase() + " HAS ARMED " + doc().find (track)->str ("name").toUpperCase() + " ON YOUR SOUND CARD", 7000);
    };
    askForCard (n.from, n.track, input, doIt);
}

/** Does it if this person may use my sound card, and asks me the first time. */
void Session::askForCard (int from, const String& track, const String& input, std::function<void()> then)
{
    auto* p = shared->personCalled (from);
    auto* t = doc().find (track);
    if (p == nullptr || (t == nullptr && track != Document::masterId))
        return;
    if (mayArm.count (from) != 0)
        return then();
    String name;
    for (auto& i : inputs())
        if (i.id == (input.isEmpty() ? inputOf (track).id : input))
            name = i.name;
    for (auto& o : audio->getOutputs())
        if (o.id == input)
            name = o.name;
    if (onArmWish)
        onArmWish (p->name, t != nullptr ? t->str ("name") : String ("Master"), name, [this, weak = WeakReference<Session> (this), from, track, then] (bool yes)
        {
            if (weak == nullptr)
                return;
            if (! yes)
                return shared->sendNote (from, "armNo", track);
            mayArm.insert (from);
            if (track == Document::masterId || doc().find (track) != nullptr)
                then();
        });
}

/** What was changed for somebody else's recording goes back as soon as the track is let go. */
void Session::giveBackInputs()
{
    for (auto i = lent.begin(); i != lent.end();)
    {
        if (armed.count (i->first) != 0)
        {
            ++i;
            continue;
        }
        if (i->second.before)   chosenInputs[i->first] = *i->second.before;
        else                    chosenInputs.erase (i->first);
        i = lent.erase (i);
    }
}

void Session::setTheirInput (const String& track, const TheirInput& i)
{
    if (isArmed (track))
        toggleArmed (track);
    chosenThere[track] = i;
    sendChangeMessage();
}

void Session::armThere (int person, const String& track)
{
    auto* p = shared->personCalled (person);
    const auto* there = theirInput (track);
    armAt (person, track, p != nullptr && there != nullptr && there->person == p->name ? there->input : String(), true);
}

//==============================================================================
void Session::connectAt (int person, const String& track, bool output, const String& id)
{
    if (mayNot())
        return;
    shared->sendNote (person, "connect", track, JSON::toString (message ("connect", { { "output", output }, { "id", id } }), true));
    // seen at once, and put right by the answer
    if (const auto c = theirCards.find (person); c != theirCards.end())
        (output ? c->second.out : c->second.in)[track] = id;
}

StringArray Session::allowedHere() const
{
    StringArray names;
    for (auto& o : shared->getOthers())
        if (mayArm.count (o.id) != 0)
            names.add (o.name);
    return names;
}

void Session::allowNoLonger (const String& name)
{
    for (auto& o : shared->getOthers())
        if (o.name == name && mayArm.erase (o.id) != 0)
        {
            std::vector<String> theirs;
            for (auto& [track, l] : lent)
                if (l.to == o.id)
                    theirs.push_back (track);
            for (auto& t : theirs)
                if (isArmed (t))
                    toggleArmed (t);
            showMessage (name.toUpperCase() + " CAN NO LONGER USE YOUR SOUND CARD");
        }
    sendChangeMessage();
}

void Session::cardTold (const Client::Note& n)
{
    auto* p = shared->personCalled (n.from);
    if (p == nullptr)
        return;
    const auto answer = [this, from = n.from]
    {
        Array<var> in, out;
        for (auto& i : inputs())
            in.add (message ("input", { { "id", i.id }, { "name", i.name }, { "midi", i.midi }, { "stereo", i.stereo } }));
        for (auto& o : audio->getOutputs())
            out.add (message ("output", { { "id", o.id }, { "name", o.name } }));
        DynamicObject::Ptr from1 = new DynamicObject(), to = new DynamicObject();
        for (auto* t : doc().tracks())
        {
            if (! routing::isBus (*t) && ! routing::isRemote (*t) && ! pads::isPad (doc(), t->id))
                from1->setProperty (t->id, inputOf (t->id).id);
            if (const auto o = outputOf (t->id).id; o.isNotEmpty())
                to->setProperty (t->id, o);
        }
        shared->sendNote (from, "card", {}, JSON::toString (message ("card", { { "inputs", in }, { "outputs", out }, { "master", audio->getMasterOutput().id },
                                                                              { "in", var (from1.get()) }, { "out", var (to.get()) } }), true));
    };
    if (n.what == "card?")
        return answer();
    if (n.what == "card")
    {
        const auto v = JSON::parse (n.text);
        Card c;
        c.master = v["master"].toString();
        if (auto* a = v["inputs"].getArray())
            for (auto& i : *a)
                if (c.inputs.size() < 256)
                    c.inputs.push_back ({ i["id"].toString(), i["name"].toString().substring (0, 60), (bool) i["midi"], (bool) i["stereo"] });
        if (auto* a = v["outputs"].getArray())
            for (auto& o : *a)
                if (c.outputs.size() < 256)
                    c.outputs.push_back ({ o["id"].toString(), o["name"].toString().substring (0, 60) });
        for (auto [name, to] : { std::pair ("in", &c.in), std::pair ("out", &c.out) })
            if (auto* o = v[name].getDynamicObject())
                for (auto& x : o->getProperties())
                    (*to)[x.name.toString()] = x.value.toString();
        theirCards[n.from] = std::move (c);
        if (onCard)
            onCard (n.from);
        return;
    }
    if (p->observer || isObserver())
        return shared->sendNote (n.from, "armNo", n.track, "cannot do that now");
    const auto wish = JSON::parse (n.text);
    const bool output = wish["output"];
    const auto id = wish["id"].toString();
    askForCard (n.from, n.track, id, [this, from = n.from, name = p->name, track = n.track, output, id, answer]
    {
        const auto known = inputs();
        const auto cards = audio->getOutputs();
        const bool there = output ? id.isEmpty() || std::any_of (cards.begin(), cards.end(), [&] (auto& o) { return o.id == id; })
                                  : std::any_of (known.begin(), known.end(), [&] (auto& i) { return i.id == id; });
        if (! there || recordWanted)
            shared->sendNote (from, "armNo", track, there ? "is recording now" : "has no such connection any more");
        else
        {
            if (output) setOutput (track, id);
            else        setInput (track, id);
            const auto* t = doc().find (track);
            showMessage (name.toUpperCase() + " HAS CHANGED THE " + (output ? "OUTPUT" : "INPUT") + " OF " + (t != nullptr ? t->str ("name").toUpperCase() : String ("THE MASTER")) + " ON YOUR SOUND CARD", 5000);
        }
        answer();
    });
}

//==============================================================================
/** Collects the wave of what I record, and shows it to the others. */
void Session::followLiveWaves()
{
    const auto now = monotonicMs();
    if (now - lastRemotes > 400)
    {
        lastRemotes = now;
        String states;
        for (auto* t : doc().tracks())
            if (routing::isRemote (*t))
            {
                const auto s = remoteState (t->id);
                states << t->id << (int) s.here << (int) s.streaming << (int) s.direct << roundToInt (s.delay / 3) << s.listeners.joinIntoString (",");
            }
        if (std::exchange (seenRemotes, states) != states)
        {
            ++pictures;
            sendChangeMessage();
        }
    }
    const bool sends = now - lastWave > 150 && ! shared->getOthers().empty();
    if (sends)
        lastWave = now;
    bool grew = false;
    for (auto& t : armed)
    {
        const auto fresh = audio->takeLivePeaks (t);
        if (fresh.empty() || ! recordWanted)
            continue;
        grew = true;
        auto& w = liveWaves[t];
        const auto begins = doc().tempo().secondsAt (recordedFrom);
        for (auto& p : fresh)
        {
            const auto n = (int) std::floor (p.time * LiveWave::perSecond);
            if (p.time < begins - 0.02)
                continue;                                   // still counting
            if (w.pieces.empty() || n < w.first + (int) w.pieces.size() - 3 || n > w.first + (int) w.pieces.size() + LiveWave::perSecond)
            {
                w.pieces.clear();                           // the loop has begun again
                w.first = n;
            }
            while (n >= w.first + (int) w.pieces.size())
                w.pieces.push_back ({ 127, -128 });
            auto& to = w.pieces[(size_t) jmax (0, n - w.first)];
            to[0] = jmin (to[0], (int8) jlimit (-127.0f, 127.0f, jmin (p.low[0], p.low[1]) * 127));
            to[1] = jmax (to[1], (int8) jlimit (-127.0f, 127.0f, jmax (p.high[0], p.high[1]) * 127));
        }
        w.at = now;
        if (! sends)
            continue;
        const auto count = jmin ((int) w.pieces.size(), LiveWave::perSecond * 3);
        const auto from = (int) w.pieces.size() - count;
        shared->sendLive ("wave:" + t, message ("wave", { { "first", w.first + from }, { "begin", w.first },
                                                         { "data", Base64::toBase64 (w.pieces.data() + from, (size_t) count * 2) } }));
    }
    for (auto i = liveWaves.begin(); i != liveWaves.end();)
        if (now - i->second.at > 1500 && ! (recordWanted && isArmed (i->first)))
        {
            i = liveWaves.erase (i);
            grew = true;
        }
        else ++i;
    if (grew)
        ++pictures;
}

/** The same for notes. For the others only what has changed lately, and now and then all of it. */
void Session::followLiveNotes()
{
    const auto now = monotonicMs();
    if (now - lastNotes < 50)
        return;
    lastNotes = now;
    const bool all = now - allNotesSent > 2000, sends = ! shared->getOthers().empty();
    if (all)
        allNotesSent = now;
    bool changed = false;
    for (auto& t : armed)
    {
        const auto* track = doc().find (t);
        if (! recordWanted || track == nullptr || track->str ("kind") != "midi")
            continue;
        auto notes = audio->getLiveNotes (t);
        if (notes.empty() && liveNotes.count (t) == 0)
            continue;
        auto& mine = liveNotes[t];
        mine.notes = std::move (notes);
        mine.began = recordedFrom;
        mine.at = now;
        changed = true;
        if (! sends)
            continue;
        // whole notes, so nothing is lost if one of these messages is
        String text;
        constexpr size_t most = 300;
        const auto from = mine.notes.size() > most ? mine.notes.size() - most : 0;
        const auto heard = audio->getBeat() - 8;
        for (auto i = from; i < mine.notes.size(); ++i)
            if (auto& n = mine.notes[i]; all || n.held || n.start + n.length > heard || loop().isActive())
                text << n.pitch << (n.held ? "+" : ",") << String (n.start, 3) << "," << String (n.length, 3) << " ";
        shared->sendLive ("notes:" + t, message ("notes", { { "began", recordedFrom }, { "data", text.trimEnd() } }));
    }
    for (auto i = liveNotes.begin(); i != liveNotes.end();)
        if (now - i->second.at > 700 && ! (recordWanted && isArmed (i->first)))
        {
            i = liveNotes.erase (i);
            changed = true;
        }
        else ++i;
    if (changed)
    {
        ++pictures;
        sendChangeMessage();
    }
}

void Session::notesCame (const String& track, const var& v)
{
    const auto text = v["data"].toString();
    const auto* t = doc().find (track);
    if (isArmed (track) || t == nullptr || t->str ("kind") != "midi" || text.length() > 20000)
        return;
    auto& l = liveNotes[track];
    if (const double began = v["began"]; std::abs (began - l.began) > 1.0e-6 || monotonicMs() - l.at > 3000)
    {
        l.notes.clear();
        l.began = began;
    }
    l.at = monotonicMs();
    for (auto& word : StringArray::fromTokens (text, " ", {}))
    {
        const bool held = word.containsChar ('+');
        const auto parts = StringArray::fromTokens (word.replaceCharacter ('+', ','), ",", {});
        if (parts.size() != 3)
            continue;
        const EngineBridge::LiveNote n { jlimit (0, 127, parts[0].getIntValue()), jmax (0.0, parts[1].getDoubleValue()), jlimit (0.0, 100000.0, parts[2].getDoubleValue()), held };
        const auto known = std::find_if (l.notes.rbegin(), l.notes.rend(), [&] (auto& k) { return k.pitch == n.pitch && std::abs (k.start - n.start) < 0.002; });
        if (known != l.notes.rend())
            *known = n;
        else if (l.notes.size() < 20000)
            l.notes.push_back (n);
    }
    ++pictures;
    ChangeBroadcaster::sendChangeMessage();
}

//==============================================================================
MidiRules Session::midiRules (bool output, const String& device) const
{
    auto& all = output ? midiOut : midiIn;
    const auto r = all.find (device);
    return r != all.end() ? r->second : MidiRules();
}

void Session::setMidiRules (bool output, const String& device, const MidiRules& rules)
{
    auto& all = output ? midiOut : midiIn;
    if (! output && rules.sync)
        for (auto& [id, r] : all)
            r.sync = false;                 // only one can lead
    all[device] = rules;
    std::erase_if (all, [] (auto& r) { return r.second.isUsual(); });
    DynamicObject::Ptr o = new DynamicObject();
    for (auto& [id, r] : all)
        o->setProperty (id, r.toVar());
    saveMap (output ? "midiOut" : "midiIn", o.get());
    if (output && rules.sync && audio->midiOuts().open (device) < 0)
        showMessage ("THIS MIDI OUTPUT CANNOT BE OPENED. ANOTHER PROGRAM MAY HAVE IT", 7000);
    audio->setMidiRules (midiIn, midiOut);
    sendChangeMessage();
}

/** The computer keyboard plays while a track wants it. */
void Session::followPiano()
{
    const auto wants = [this] (const std::set<String>& tracks) { return std::any_of (tracks.begin(), tracks.end(), [this] (auto& t) { return inputOf (t).id == EngineBridge::computerKeys; }); };
    const bool on = wants (armed) || wants (monitored) || wants (streamed);
    if (on && piano == nullptr)
    {
        piano = std::make_unique<KeyPiano> ([a = audio.get()] (auto& m) { a->playKeys (m); }, [this] (auto& text) { showMessage (text); });
        piano->pluginInFront = [] { return dynamic_cast<PluginWindow*> (TopLevelWindow::getActiveTopLevelWindow()) != nullptr; };
    }
    if (piano == nullptr || piano->isOn() == on)
        return;
    piano->setOn (on);
    if (on)
        showMessage ("THE COMPUTER KEYBOARD PLAYS NOTES: A TO K, OCTAVE Z X, VELOCITY C V", 4000);
}

void Session::waveCame (const String& track, const var& v)
{
    MemoryOutputStream data;
    const auto first = (int) v["first"], begin = (int) v["begin"];
    if (isArmed (track) || doc().find (track) == nullptr || ! Base64::convertFromBase64 (data, v["data"].toString())
        || data.getDataSize() > 4096 || first < begin || first - begin > 100 * 3600 * 4)
        return;
    auto& w = liveWaves[track];
    const auto count = (int) data.getDataSize() / 2;
    if (w.pieces.empty() || w.first != begin)
    {
        w.pieces.clear();
        w.first = begin;
    }
    w.pieces.resize ((size_t) (first - begin + count), { 0, 0 });
    std::memcpy (w.pieces.data() + (first - begin), data.getData(), (size_t) count * 2);
    w.at = monotonicMs();
    ++pictures;
    ChangeBroadcaster::sendChangeMessage();
}

//==============================================================================
float Session::voiceGain (const String& name) const
{
    return (float) jlimit (0.0, 2.0, settings.getDoubleValue ("voice " + name, 1.0));
}

void Session::setVoiceGain (const String& name, float g)
{
    if (name.isEmpty())
        return;
    settings.setValue ("voice " + name, jlimit (0.0f, 2.0f, g));
    followVoices();
}

void Session::setOwnVoiceGain (float g)
{
    talk->cleaner.gain = jlimit (0.0f, 4.0f, g);
    settings.setValue ("ownVoice", (double) talk->cleaner.gain.load());
}

void Session::setVoiceClean (bool on)
{
    talk->cleaner.removesNoise = on;
    settings.setValue ("voiceNoise", on ? "" : "stays");
    sendChangeMessage();
}

/** The numbers of the voices change whenever somebody comes back. */
void Session::followVoices()
{
    if (! talk->isRunning())
        return;
    if (shared->getState() == Client::State::online)
        talk->renumber (shared->myId());
    for (auto& o : shared->getOthers())
        if (o.voice != 0)
            talk->getLink()->setGain (o.voice, voiceGain (o.name));
}
