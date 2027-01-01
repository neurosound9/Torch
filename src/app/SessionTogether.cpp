#include "Session.h"
#include "../core/Routing.h"

/** What several people do at once: the modes, the shared picture, observers, pointers, clips in somebody's hand,
    who records where, and hearing each other while playing. */

using namespace juce;
using namespace nd;

//==============================================================================
var Session::Place::toVar() const
{
    StringArray clips;
    for (auto& c : keys.clips)
        clips.add (c);
    const auto notes = message ("keys", { { "open", keys.open }, { "clips", var (clips) }, { "active", keys.active }, { "zoom", keys.zoom }, { "first", keys.first },
                                          { "top", keys.top }, { "row", keys.row }, { "lanes", var (keys.lanes) }, { "laneHeight", keys.laneHeight } });
    return message ("place", { { "keys", notes }, { "zoom", zoom }, { "first", first }, { "waves", waves }, { "track", track }, { "offset", offset },
                               { "mixer", mixer }, { "strip", strip }, { "stripOffset", stripOffset } });
}

Session::Place Session::Place::fromVar (const var& v)
{
    Place p;
    p.zoom = jlimit (1.0, ViewState::closest, (double) v["zoom"]);
    p.first = jlimit (0.0, 100000.0, (double) v["first"]);
    p.waves = jlimit (1.0, 64.0, (double) v["waves"]);
    p.track = v["track"].toString();
    p.offset = jlimit (-10000, 10000, (int) v["offset"]);
    p.mixer = v["mixer"];
    p.strip = v["strip"].toString();
    p.stripOffset = jlimit (-10000, 10000, (int) v["stripOffset"]);
    const auto& k = v["keys"];
    p.keys.open = k["open"];
    if (auto* clips = k["clips"].getArray())
        for (int i = 0; i < jmin (200, clips->size()); ++i)
            p.keys.clips.insert (clips->getReference (i).toString());
    p.keys.active = k["active"].toString();
    p.keys.zoom = jlimit (2.0, 2000.0, (double) k["zoom"]);
    p.keys.first = jlimit (0.0, 100000.0, (double) k["first"]);
    p.keys.top = jlimit (0.0, 127.0, (double) k["top"]);
    p.keys.row = jlimit (6.0, 40.0, (double) k["row"]);
    if (auto* lanes = k["lanes"].getArray())
        for (int i = 0; i < jmin (6, lanes->size()); ++i)
            p.keys.lanes.addIfNotAlreadyThere (lanes->getReference (i).toString().substring (0, 16));
    if (p.keys.lanes.isEmpty())
        p.keys.lanes.add ("velocity");
    p.keys.laneHeight = jlimit (30, 240, (int) k["laneHeight"]);
    return p;
}

var Session::Modes::toVar() const       { return message ("modes", { { "returns", returns }, { "scroll", scroll }, { "pointer", pointer } }); }

Session::Modes Session::Modes::fromVar (const var& v)
{
    return { v["returns"], jlimit (0, 2, (int) v["scroll"]), v["pointer"] };
}

/** The part of the view that is not the place in the song. */
static var columnsOf (const ViewState& v)
{
    auto c = v.toVar();
    for (auto* key : { "zoom", "first", "waves" })
        c.getDynamicObject()->removeProperty (key);
    return c;
}

void Session::placeChanged()
{
    place.zoom = view.pixelsPerBeat;
    place.first = view.firstBeat;
    place.waves = view.waveZoom;
    if (! joined || isObserver())
        return;
    if (const auto now = place.toVar(); JSON::toString (now, true) != JSON::toString (shared->sharedPlace(), true))
        shared->sendPlace (now);
}

void Session::shareColumns()
{
    if (! sharesView() || isObserver())
        return;
    if (const auto now = columnsOf (view); JSON::toString (now, true) != JSON::toString (shared->sharedView(), true))
        shared->sendView (now);
}

void Session::viewCame()
{
    if (! sharesView())
        return;
    if (! shared->sharedView().isObject())
        return shareColumns();              // the first one here says what it looks like
    const auto before = view;
    view = ViewState::fromVar (shared->sharedView());
    view.pixelsPerBeat = before.pixelsPerBeat;
    view.firstBeat = before.firstBeat;
    view.waveZoom = before.waveZoom;
    viewWasChanged = true;
    sendChangeMessage();
}

void Session::placeCame()
{
    if (! joined)
        return;
    if (! shared->sharedPlace().isObject())
        return placeChanged();
    place = Place::fromVar (shared->sharedPlace());
    view.pixelsPerBeat = place.zoom;
    view.firstBeat = place.first;
    view.waveZoom = place.waves;
    ++placesCome;
    sendChangeMessage();
}

bool Session::leadsThePage() const
{
    if (! joined || shared->getOthers().empty())
        return true;
    if (isObserver())
        return false;
    // whoever pressed play turns the page for all, unless they are not here any more
    const auto& by = shared->transport().by;
    const auto& others = shared->getOthers();
    const bool there = std::any_of (others.begin(), others.end(), [&] (auto& o) { return o.name == by && ! o.alone && ! o.observer; });
    if (by == shared->userName() || there)
        return by == shared->userName();
    return std::none_of (others.begin(), others.end(), [&] (auto& o) { return ! o.alone && ! o.observer && o.id < shared->myId(); });
}

/** Somebody has pressed one of the buttons. */
void Session::changeModes (Modes m)
{
    useModes (m);
    setPreference ("onStop", m.returns ? "return" : "");
    setPreference ("scroll", String (m.scroll));
    setPreference ("pointer", m.pointer ? "on" : "");
    if (sharesModes())
        shared->sendModes (m.toVar());
}

void Session::useModes (Modes m)
{
    modes = m;
    if (! m.pointer)
    {
        pointerAt.reset();
        if (const auto l = std::exchange (loopLater, std::nullopt))
            setLoop (*l);
    }
    sendChangeMessage();
}

void Session::modesCame()
{
    if (! sharesModes())
        return;
    if (! shared->sharedModes().isObject())
    {
        if (! isObserver())
            shared->sendModes (modes.toVar());      // the first one here says what they are
        return;
    }
    if (const auto m = Modes::fromVar (shared->sharedModes()); m != modes)
        useModes (m);
}

/** After a change of what I share. */
void Session::followModes()
{
    if (std::exchange (modesShared, sharesModes()) == sharesModes())
        return;
    if (modesShared)
    {
        ownModes = modes;
        modesCame();
    }
    else if (ownModes)
        useModes (*std::exchange (ownModes, std::nullopt));
}

void Session::setTogether (bool on)
{
    if (! on && isObserver())
        return showMessage (observerText);
    if (std::exchange (offering.until, 0) > 0)
        shared->sendNote (0, "viewKept", {});
    if (offered && ! on)
    {
        shared->sendNote (offered->from, "viewNo", {});
        offered.reset();
    }
    join (on, false);
}

void Session::join (bool on, bool withMyView)
{
    if (on && ! joined)
        ownLook = Look { view, place };
    const bool leaves = joined && ! on;
    joined = on;
    coupled = false;
    followTransport (on || aloneShares ("Transport"));
    if (on && withMyView)
    {
        modesShared = true;
        ownModes = modes;
        shared->sendModes (modes.toVar());
        shareColumns();
        placeChanged();
    }
    else if (on)
    {
        viewCame();
        placeCame();
    }
    else if (leaves && ownLook)
    {
        // as it was before
        if (! sharesView())
            view = ownLook->view;
        view.pixelsPerBeat = ownLook->view.pixelsPerBeat;
        view.firstBeat = ownLook->view.firstBeat;
        view.waveZoom = ownLook->view.waveZoom;
        place = ownLook->place;
        ownLook.reset();
        viewWasChanged = true;
        ++placesCome;
    }
    if (! on && sharesView())
        viewCame();
    followModes();
    lastPresenceText = {};
    sendChangeMessage();
}

//==============================================================================
void Session::offerMyView()
{
    if (mayNot())
        return;
    if (joined)
        return showMessage ("IN FULL COOP EVERYBODY HAS YOUR VIEW ALREADY");
    offering = {};
    for (auto& o : shared->getOthers())
        if (! o.alone && ! o.observer)          // an observer goes along with whatever is there
            offering.waiting.insert (o.id);
    if (offering.waiting.empty())
    {
        join (true, true);
        return showMessage ("NOBODY WAS IN FULL COOP. YOUR VIEW IS THE ONE THERE NOW", 5000);
    }
    offering.until = monotonicMs() + offerTime + 1500;
    for (auto id : offering.waiting)
        shared->sendNote (id, "viewOffer", {});
    showMessage ("YOUR VIEW IS OFFERED. WAITING FOR THE ANSWERS, 30 SECONDS AT MOST", 6000);
    sendChangeMessage();
}

void Session::viewOffered (const Client::Note& n)
{
    if (n.what == "viewOffer" && joined && ! isObserver())
    {
        const auto* p = shared->personCalled (n.from);
        offered = Offer { n.from, p != nullptr ? p->name : String ("Somebody"), monotonicMs() + offerTime, false };
    }
    else if (n.what == "viewKept" || n.what == "viewDone")
    {
        if (offered && offered->from == n.from)
            offered.reset();
    }
    else if (n.what == "viewYes" || n.what == "viewNo")
        offering.waiting.erase (n.from);
    followOffers();
    sendChangeMessage();
}

void Session::answerOffer (bool take)
{
    if (! offered || offered->taken)
        return;
    if (! take)
        return setTogether (false);
    offered->taken = true;
    offered->until += 5000;             // it is up to the others now
    shared->sendNote (offered->from, "viewYes", {});
    sendChangeMessage();
}

void Session::followOffers()
{
    const auto now = monotonicMs();
    if (offered)
    {
        if (shared->personCalled (offered->from) == nullptr)
            offered.reset();
        else if (now > offered->until)
        {
            if (std::exchange (offered->taken, true))
                offered.reset();
            else
            {
                setTogether (false);
                showMessage ("NO ANSWER TO THE OFFERED VIEW, SO YOU ARE IN SOLO VIEW NOW", 6000);
            }
        }
    }
    if (offering.until <= 0)
        return;
    std::erase_if (offering.waiting, [this] (int id) { const auto* p = shared->personCalled (id); return p == nullptr || p->alone; });
    if (! offering.waiting.empty() && now < offering.until)
        return;
    offering = {};
    join (true, true);
    shared->sendNote (0, "viewDone", {});
    // somebody may just have scrolled, and then the host does not listen to anybody else for a moment
    Timer::callAfterDelay (900, [weak = WeakReference<Session> (this), mine = place, view = view]
    {
        if (weak == nullptr || ! weak->joined)
            return;
        weak->place = mine;
        weak->view.pixelsPerBeat = view.pixelsPerBeat;
        weak->view.firstBeat = view.firstBeat;
        weak->view.waveZoom = view.waveZoom;
        ++weak->placesCome;
        weak->placeChanged();
        weak->sendChangeMessage();
    });
    showMessage ("FULL COOP WITH YOUR VIEW", 4000);
}

void Session::setAloneShares (const String& what, bool on)
{
    setPreference ("alone" + what, on ? "shared" : "");
    if (joined)
        return;
    followTransport (aloneShares ("Transport"));
    followModes();
    if (sharesView())
        viewCame();
    sendChangeMessage();
}

bool Session::mayNot()
{
    if (! isObserver())
        return false;
    showMessage (observerText);
    return true;
}

void Session::peopleChanged()
{
    std::map<int, String> byArrival { { shared->myId(), shared->userName() } };
    for (auto& o : shared->getOthers())
        byArrival[o.id] = o.name;
    StringArray names;
    for (auto& [id, name] : byArrival)
        names.add (name);
    look::setPeople (names);

    if (shared->isHushed() && ! hushed)
        hushed = { talk->isRunning(), ! joined, armed };
    if (std::exchange (wasObserver, isObserver()) != isObserver())
    {
        if (isObserver())
        {
            if (hushed && hushed->voice)
                setVoice (false);
            if (recordWanted)
                audio->stopRecording();
            endRecording();
            if (! armed.empty())
            {
                armed.clear();
                applyArmed();
            }
            setTogether (true);
        }
        showMessage (shared->isHushed() ? "TEN SECONDS WITHOUT VOICE CHAT AND WITHOUT EDITING" : isObserver() ? observerText : "YOU CAN EDIT AGAIN", 6000);
    }
    if (hushed && ! shared->isHushed())
    {
        const auto was = *std::exchange (hushed, std::nullopt);
        if (was.voice)
            setVoice (true);
        if (! isObserver())
        {
            if (was.alone)
                setTogether (false);
            for (auto& t : was.armed)
                if (doc().find (t) != nullptr && armed.count (t) == 0)
                    toggleArmed (t);
        }
    }
    for (auto i = pointers.begin(); i != pointers.end();)
        i = shared->personCalled (i->first) != nullptr ? std::next (i) : pointers.erase (i);
    for (auto i = holding.begin(); i != holding.end();)
        if (shared->personCalled (i->first) != nullptr)
            ++i;
        else
        {
            i = holding.erase (i);
            handsMoved = true;
        }
    sendChangeMessage();
}

//==============================================================================
void Session::pointAt (const var& where)
{
    if (shared->getOthers().empty())
        return;
    const auto text = JSON::toString (where, true);
    if (text == lastPointer)
        return;
    lastPointer = text;
    shared->sendLive ("mouse", where);
}

void Session::showDrag (const Changes& changes)
{
    constexpr size_t tooMany = 4000;
    if (shared->getOthers().empty() || changes.size() > tooMany || isObserver())
        return;
    myDrag = Transaction { "drag", shared->userName(), changes, 0 }.toVar();
    shared->sendLive ("drag", myDrag);
    dragSentAt = monotonicMs();
}

void Session::endDrag()
{
    if (! myDrag.isObject())
        return;
    myDrag = var();
    shared->sendLive ("drag", {});
}

void Session::liveCame (int from, const String& key, const var& data)
{
    if (key == "mouse")
    {
        pointers[from] = { data, monotonicMs() };
        return;
    }
    if (key == "transfers")
    {
        auto& told = theirTransfers[from];
        told = { {}, monotonicMs() };
        if (auto* list = data.getArray())
            for (auto& v : *list)
                if (told.files.size() < 20)
                {
                    FileSync::Transfer t;
                    t.name = v["n"].toString().substring (0, 16);
                    t.up = v["up"];
                    t.state = (FileSync::Transfer::State) jlimit (0, 3, (int) v["s"]);
                    t.size = jmax ((int64) 0, (int64) v["size"]);
                    t.at = jlimit ((int64) 0, t.size, (int64) v["at"]);
                    t.speed = jmax (0.0, (double) v["v"]);
                    if (auto* givers = v["from"].getArray())
                        for (auto& g : *givers)
                            t.from.push_back (g);
                    told.files.push_back (t);
                }
        return ChangeBroadcaster::sendChangeMessage();
    }
    if (key.startsWith ("click:"))
    {
        const juce::Point<float> at ((float) (double) data["x"], (float) (double) data["y"]);
        const auto insert = data["insert"].toString();
        if (auto& waiting = pluginClicks[insert]; joined && doc().find (insert) != nullptr && juce::Rectangle<float> (1, 1).contains (at) && waiting.size() < 100)
            waiting.push_back ({ at, monotonicMs() });
        if (pluginClicks[insert].empty())
            pluginClicks.erase (insert);
        return;
    }
    if (key.startsWith ("wave:"))
        return waveCame (key.substring (5), data);
    if (key.startsWith ("notes:"))
        return notesCame (key.substring (6), data);
    if (key != "drag")
        return;
    Transaction t;
    if (data.isObject() && Transaction::fromVar (data, t))
    {
        auto& h = holding[from];
        h.changes = std::move (t.changes);
        h.at = monotonicMs();
    }
    else
        holding.erase (from);
    handsMoved = true;
    ++pictures;
    ChangeBroadcaster::sendChangeMessage();
}

const Document& Session::shownDoc() const
{
    if (holding.empty())
        return doc();
    if (std::exchange (handsMoved, false))
    {
        inHands = doc();
        for (auto& [id, h] : holding)
            inHands.apply ({ "drag", {}, h.changes });
    }
    return inHands;
}

int Session::whoHolds (const String& entity) const
{
    for (auto& [id, h] : holding)
        for (auto& c : h.changes)
            if (c.id == entity)
                return id;
    return 0;
}

std::vector<String> Session::heldBy (int person) const
{
    std::vector<String> out;
    if (const auto h = holding.find (person); h != holding.end())
        for (auto& c : h->second.changes)
            out.push_back (c.id);
    return out;
}

void Session::followHandsOfOthers()
{
    const auto now = monotonicMs();
    if (myDrag.isObject() && now - dragSentAt > 1000)
    {
        dragSentAt = now;
        shared->sendLive ("drag", myDrag);          // still held
    }
    bool gone = false;
    for (auto i = holding.begin(); i != holding.end();)
        if (now - i->second.at > 4000)
        {
            i = holding.erase (i);
            gone = true;
        }
        else ++i;
    if (gone)
    {
        handsMoved = true;
        sendChangeMessage();
    }
}

//==============================================================================
void Session::trackLost (const String& track, const String& by)
{
    if (armed.erase (track) == 0)
        return;
    applyArmed();
    auto* t = doc().find (track);
    const auto name = t != nullptr ? t->str ("name").toUpperCase() : String ("THIS TRACK");
    showMessage (by.isNotEmpty() ? by.toUpperCase() + " ALREADY RECORDS ON " + name : "THE HOST HAS FREED " + name);
}

void Session::freeTrack (const String& track)
{
    auto* o = shared->ownerOf (track);
    if (o == nullptr)
        return;
    if (! shared->amHost())
        return showMessage (o->name.toUpperCase() + " HAS THIS TRACK. ONLY THE HOST CAN FREE IT");
    if (o->recording.contains (track))
        return showMessage (o->name.toUpperCase() + " IS RECORDING ON IT NOW");
    shared->freeTrack (track);
}

bool Session::isMultiRec() const                { return doc().project().flag ("multiRec"); }

void Session::setMultiRec (bool on)
{
    if (mayNot())
        return;
    recordsWhere = {};
    perform ({ Change::set (Document::projectId, { { "multiRec", on } }) });
    showMessage (on ? "MULTI REC: ANY RECORD BUTTON RECORDS ON THE ARMED TRACKS OF EVERYBODY" : "THE RECORD BUTTON IS FOR YOUR OWN TRACKS", 4000);
}

void Session::setLatencyShift (bool on)
{
    if (mayNot())
        return;
    const auto me = shared->userName();
    perform ({ Change::set (Document::projectId, { { "listenAt", on ? me : String() } }) });
    showMessage (on ? "LATENCY SHIFT LOCAL: EVERYBODY IN THIS ROOM LISTENS TO THE COMPUTER OF " + me.toUpperCase() : "LATENCY SHIFT LOCAL IS OFF", 5000);
}

/** The place in the song that leaves my loudspeakers, less the clock that everybody shares. */
std::optional<double> Session::heardHere() const
{
    if (slow)
        return {};
    if (const auto a = audio->songAhead())
        return *a - (shared->serverNow() - monotonicMs());
    return {};
}

/** Compares while it records. What somebody plays fits what they hear from there, not what plays here. */
void Session::followRoom()
{
    if (! audio->isRecording())
        return;
    const auto name = listensAt();
    if (name.isEmpty() || name == shared->userName())
        return;
    const auto mine = heardHere();
    for (auto& o : shared->getOthers())
        if (o.name == name && o.sounds && mine && roomShifts.size() < 100000)
        {
            auto d = *mine - *o.sounds;
            if (const auto l = loop(); l.isActive())
                if (const auto length = inSeconds (doc().tempo(), l).length() * 1000; length > 1)
                    d -= std::round (d / length) * length;         // one of them has begun again already
            roomShifts.push_back (d);
        }
}

String Session::shiftToRoom (std::vector<EngineBridge::Recording>& all)
{
    auto shifts = std::exchange (roomShifts, {});
    const auto name = listensAt();
    if (name.isEmpty() || name == shared->userName() || all.empty())
        return {};
    if (shifts.size() < 5)
        return "LATENCY SHIFT LOCAL: " + name.toUpperCase() + " DID NOT PLAY ALONG, SO THE TAKE LIES AS IT WAS HEARD HERE";
    const auto middle = shifts.begin() + (std::ptrdiff_t) shifts.size() / 2;
    std::nth_element (shifts.begin(), middle, shifts.end());
    const auto by = *middle / 1000;
    if (std::abs (by) > 1)
        return "LATENCY SHIFT LOCAL: " + name.toUpperCase() + " PLAYED ANOTHER PLACE, SO THE TAKE LIES AS IT WAS HEARD HERE";
    const auto& t = doc().tempo();
    for (auto& r : all)
    {
        r.takes = shifted (r.takes, by, r.source);
        for (auto& n : r.notes)
        {
            const auto to = jmax (0.0, t.beatAt (jmax (0.0, t.secondsAt (n.start) - by)));
            n.start = to;
        }
        for (auto& c : r.controls)
            c.start = jmax (0.0, t.beatAt (jmax (0.0, t.secondsAt (c.start) - by)));
    }
    return "THE TAKE WAS MOVED BY " + String (-by * 1000, 1) + " MS TO WHAT IS HEARD FROM " + name.toUpperCase();
}

String Session::recordsAt() const
{
    const auto& others = shared->getOthers();
    return std::any_of (others.begin(), others.end(), [this] (auto& o) { return o.name == recordsWhere; }) ? recordsWhere : String();
}

void Session::setRecordsAt (const String& name)
{
    recordsWhere = name;
    if (name.isNotEmpty())
        showMessage ("THE RECORD BUTTON NOW RECORDS ON THE ARMED TRACKS OF " + name.toUpperCase() + " ONLY", 4000);
    sendChangeMessage();
}

/** Whether REC reaches somebody else who has a track ready. */
bool Session::startsForOthers()
{
    const auto where = recordsAt();
    if (where.isEmpty() && ! isMultiRec())
        return false;
    const auto& others = shared->getOthers();
    return std::any_of (others.begin(), others.end(), [&] (auto& o) { return ! o.observer && ! o.armed.empty() && (where.isEmpty() || o.name == where); });
}

/** Says it to those for whom my record button counts. */
void Session::tellRecording (bool on)
{
    const auto where = recordsAt();
    if (where.isEmpty() && ! isMultiRec())
        return;
    int to = 0;
    for (auto& o : shared->getOthers())
        if (o.name == where)
            to = o.id;
    shared->sendNote (to, "record", {}, on ? "on" : "off");
    ledRecording = on && ! recordWanted && ! counting.on;
}

/** Somebody in SOLO VIEW uses the shared transport for as long as this recording lasts, or it could not begin at the same moment everywhere. */
void Session::couple()
{
    coupledAt = monotonicMs();
    if (together)
        return;
    followTransport (true);
    coupled = true;
}

void Session::followMultiRec()
{
    if (recordLater)
    {
        const auto& t = shared->transport();
        if (! t.playing && std::abs (t.beat - *recordLater) < 1.0e-6)
        {
            recordLater.reset();
            toggleRecord();
        }
        else if (monotonicMs() - coupledAt > 3000)
        {
            recordLater.reset();
            showMessage ("THE HOST DOES NOT ANSWER");
        }
        return;
    }
    if (isPlaying() || recordWanted || counting.on || audio->isRecording() || monotonicMs() - coupledAt < 2000)
        return;
    if (std::exchange (ledRecording, false))
        sendChangeMessage();
    if (std::exchange (coupled, false))
        followTransport (joined || aloneShares ("Transport"));
}

void Session::recordingTold (bool on)
{
    if (isObserver() || on == recordWanted || (on && (! readyToRecord() || slow)))
        return;
    if (on)
        couple();
    if (! on)
    {
        if (counting.on)
            return cancelCounting();
        if (audio->isQuickPunching())
        {
            audio->punch (false);
            punches.push_back ({ recordedFrom, getBeat() });
        }
        else if (audio->isRecording())
            audio->stopRecording();
        return endRecording();
    }
    recordWanted = true;
    recordingToldAt = monotonicMs();
    recordedFrom = getBeat();
    if (audio->isQuickPunching())
        audio->punch (true);
    else if (audio->isPlaying())
        beginRecording();
    sendChangeMessage();                // otherwise it begins with the transport
}

//==============================================================================
void Session::toggleListening (const String& track)
{
    if (listening.erase (track) == 0)
        if (auto* o = shared->ownerOf (track))
        {
            listening[track] = o->name;
            showMessage ("YOU HEAR WHAT " + o->name.toUpperCase() + " PLAYS HERE, A LITTLE LATE", 4000);
        }
    followInputs();
    sendChangeMessage();
}

StringArray Session::listenersOf (const String& track) const
{
    StringArray names;
    if (isArmed (track))
        for (auto& o : shared->getOthers())
            if (o.listens.count (track) != 0)
                names.add (o.name);
    return names;
}

/** Sends what somebody wants to hear, and fetches what I want to hear. */
void Session::followInputs()
{
    const bool online = shared->getState() == Client::State::online;
    std::map<String, InputShare::Source> out;
    std::map<String, InputShare::Whose> in;
    std::set<String> tracks;
    if (online)
    {
        for (auto& t : armed)
            if (auto* e = doc().find (t); e != nullptr && e->str ("kind") == "audio" && ! listenersOf (t).isEmpty())
                if (auto channels = audio->channelsOf (inputOf (t).id); ! channels.empty())
                    out[t] = { std::move (channels) };
        for (auto i = listening.begin(); i != listening.end();)
        {
            auto* o = shared->ownerOf (i->first);
            if (doc().find (i->first) == nullptr || (o != nullptr && o->name != i->second))
            {
                i = listening.erase (i);
                continue;
            }
            if (o != nullptr)
            {
                in[i->first] = { o->id, false };
                tracks.insert (i->first);
            }
            ++i;
        }
        for (auto& [whose, k] : keysIn)
            tracks.insert (whose.second);
    }
    followStreams (out, in, tracks);
    inputShare->send (shared->myId(), out);
    inputShare->hear (shared->myId(), in);
    if (rendering == nullptr)
        audio->setFilled (tracks, *inputShare);
}

StringArray Session::streamersOf (const String& track) const
{
    StringArray names;
    for (auto& [whose, k] : keysIn)
        if (k.forAll && whose.second == track)
            names.add (nameOfPerson (whose.first));
    return names;
}

void Session::played (const std::vector<std::pair<String, MidiMessage>>& all)
{
    if (rendering != nullptr)
        return;
    for (auto& [track, m] : all)
        if (const auto k = keysOut.find (track); k != keysOut.end())
            k->second.feed (m);
    followKeys();
}

/** Sends what is played live on a MIDI track: to everybody, or to those who listen to an armed one. Ends the notes of whoever is heard no more. */
void Session::followKeys()
{
    const auto now = monotonicMs();
    const bool online = shared->getState() == Client::State::online;
    const auto isPlayable = [this] (const String& track) { auto* t = doc().find (track); return t != nullptr && t->str ("kind") == "midi"; };
    std::map<String, std::vector<int>> to;          // 0: everybody
    if (online && ! isObserver())
    {
        for (auto& t : armed)
            if (isPlayable (t) && streamed.count (t) == 0)
                for (auto& o : shared->getOthers())
                    if (o.listens.count (t) != 0)
                        to[t].push_back (o.id);
        for (auto& t : streamed)
            if (isPlayable (t))
                to[t] = { 0 };
    }
    for (auto k = keysOut.begin(); k != keysOut.end();)
    {
        if (to.count (k->first) != 0)
        {
            ++k;
            continue;
        }
        shared->sendNote (0, "keys", k->first, "end");
        k = keysOut.erase (k);
    }
    for (auto& [track, people] : to)
        if (const auto text = keysOut[track].take (now); text.isNotEmpty())
            for (auto person : people)
                shared->sendNote (person, "keys", track, (person == 0 ? "all|" : "one|") + text);

    for (auto k = keysIn.begin(); k != keysIn.end();)
    {
        const auto& [person, track] = k->first;
        const bool wanted = online && isPlayable (track) && (k->second.forAll || isListening (track)) && ! k->second.receiver.isGone (now);
        for (auto& m : wanted ? k->second.receiver.check (now) : k->second.receiver.end())
            audio->playNote (track, m);
        k = wanted ? std::next (k) : keysIn.erase (k);
    }
}

void Session::keysTold (int from, const String& track, const String& text)
{
    const auto key = std::pair (from, track);
    const auto known = keysIn.find (key);
    if (text == "end")
    {
        if (known != keysIn.end())
        {
            for (auto& m : known->second.receiver.end())
                audio->playNote (track, m);
            keysIn.erase (known);
            sendChangeMessage();
        }
        return;
    }
    const bool forAll = text.startsWith ("all|");
    const auto* t = doc().find (track);
    const auto* owner = shared->ownerOf (track);
    if (t == nullptr || t->str ("kind") != "midi" || (! forAll && (! isListening (track) || owner == nullptr || owner->id != from)))
        return;
    const bool fresh = known == keysIn.end();
    auto& k = keysIn[key];
    if (fresh || k.forAll != forAll)
    {
        k.forAll = forAll;
        followInputs();             // the track has to be ready for it
        if (forAll)
            showMessage (nameOfPerson (from).toUpperCase() + " PLAYS LIVE ON " + t->str ("name").toUpperCase());
        sendChangeMessage();
    }
    for (auto& m : k.receiver.receive (text.fromFirstOccurrenceOf ("|", false, false), monotonicMs()))
        audio->playNote (track, m);
}

//==============================================================================
void Session::setInternet (bool on)
{
    settings.setValue ("internet", on ? "yes" : "");
    if (! on || server == nullptr)
    {
        internet.reset();
        if (server != nullptr)
            server->setInternetId ({});
    }
    else if (internet == nullptr)
        internet = std::make_unique<InternetHost> (server->getPort(), settings.getFile().withFileExtension ("linkkey"));
    sendChangeMessage();
}

void Session::copyInvite()
{
    if (server == nullptr)
        return;
    if (! LinkProgram::isHere())
        showMessage ("INVITE COPIED. IT WORKS IN YOUR NETWORK ONLY: TORCHLINK IS GONE. HAS AN ANTIVIRUS PROGRAM REMOVED IT?", 8000);
    else if (internet == nullptr)
        setInternet (true);
    inviteWanted = monotonicMs();
    followInternet();
}

void Session::followInternet()
{
    if (internet != nullptr && server != nullptr && internet->getId().isNotEmpty() && std::exchange (internetTold, internet->getId()) != internet->getId())
        server->setInternetId (internet->getId());
    if (inviteWanted <= 0)
        return;
    const bool known = internet != nullptr && internet->getId().isNotEmpty();
    if (! known && LinkProgram::isHere() && monotonicMs() - inviteWanted < 6000)
        return showMessage ("ONE MOMENT...", 1000);
    inviteWanted = 0;
    SystemClipboard::copyTextToClipboard (makeInvite());
    if (known)
        showMessage ("INVITE COPIED. SEND ALL OF IT TO YOUR COLLEAGUE", 6000);
    else if (LinkProgram::isHere())
        showMessage ("INVITE COPIED, BUT IT WORKS IN YOUR NETWORK ONLY: THE WAY OVER THE INTERNET DID NOT START", 8000);
}

String Session::internetText() const
{
    if (internet == nullptr)
        return {};
    if (const auto e = internet->getError(); e.isNotEmpty())
        return "Internet: " + e;
    if (! internet->isNetUp())
        return "Internet: the meeting point cannot be reached. Is this computer online?";
    if (internet->getId().isEmpty())
        return "Internet: starting";
    String s ("Internet: ready");
    if (const int d = internet->getDirect(), r = internet->getRelayed(); d + r > 0)
        s << ", " << d << " direct" << (r > 0 ? ", " + String (r) + " through a relay (files are slow there)" : String());
    return s;
}

String Session::wayText() const
{
    if (server != nullptr)
        return {};
    const auto t = address.getTunnel();
    const auto hosts = address.hosts();
    if (t == nullptr || ! LinkProgram::isId (hosts[*address.good]))
        return {};
    return t->getWay() == InternetGuest::Way::direct ? "DIRECT" : t->getWay() == InternetGuest::Way::relay ? "RELAY, FILES ARE SLOW" : "";
}

//==============================================================================
Colour Session::Health::colour() const
{
    if (weak)                           return look::red;
    if (! known)                        return look::faint;
    if (ms > 200 || loss > 5)           return look::red;
    return ms > 90 || loss > 1.5 || way == "RELAY" ? look::warn : look::good;
}

String Session::speedText (double bytes)
{
    return bytes >= 1.0e6 ? String (bytes / 1.0e6, 1) + " MB/s" : String (roundToInt (bytes / 1000)) + " KB/s";
}

String Session::sizeText (int64 bytes)
{
    const auto n = (double) bytes;
    return n >= 1.0e9 ? String (n / 1.0e9, 2) + " GB" : n >= 1.0e7 ? String (roundToInt (n / 1.0e6)) + " MB" : n >= 1.0e5 ? String (n / 1.0e6, 1) + " MB" : String (jmax (1, roundToInt (n / 1000))) + " KB";
}

String Session::waitText (double seconds)
{
    if (seconds < 90)
        return String (jmax (1, seconds < 10 ? roundToInt (seconds) : 5 * roundToInt (seconds / 5))) + " s";
    const auto minutes = roundToInt (seconds / 60);
    return minutes < 60 ? String (minutes) + " min" : String (minutes / 60) + " h " + String (minutes % 60) + " min";
}

/** "Still sending 3 files: 63% done, 37% left", and how much and how long that is. */
static void addFiles (StringArray& lines, const String& doing, int files, int64 left, int64 all, double speed)
{
    if (files == 0)
        return;
    const auto done = all > 0 ? jlimit (0, 99, (int) (100 * (1.0 - (double) left / (double) all))) : 0;
    lines.add (doing + " " + String (files) + (files == 1 ? " file" : " files") + (all > 0 ? ": " + String (done) + "% done, " + String (100 - done) + "% left" : String()));
    if (all <= 0)
        return;
    lines.add (Session::sizeText (left) + " left" + (speed > 0 ? ", " + Session::speedText (speed) + ", about " + Session::waitText ((double) left / speed) : String()));
}

StringArray Session::Health::lines() const
{
    if (weak)
        return { "Weak connection: nothing has arrived from them for a moment", "They stay in the project. Changes and files follow by themselves" };
    if (! known)
        return { "Nothing is known yet" };
    StringArray s;
    s.add (host ? String ("The project runs on this computer") : "Ping " + String (ms) + " ms, to the host and back");
    if (! host)
        s.add (way == "DIRECT" ? "Direct connection over the internet" : way == "RELAY" ? "Through a relay: files are slow" : "In the same network");
    if (sound)
        s.add ("Lost sound packets: " + (loss < 0.05 ? String ("none") : String (loss, 1) + "%"));
    if (filesFirst)
        s.add ("Files sync priority mode: no voice chat until it is off");
    if (consolidates)
        s.add ("Renders what was consolidated");
    if (inSync())
        s.add ("All files are in sync");
    addFiles (s, "Still sending", toSend, upLeft, upAll, up);
    addFiles (s, "Still receiving", toGet, downLeft, downAll, down);
    return s;
}

var Session::Health::toVar() const
{
    return message ("health", { { "host", host }, { "ms", ms }, { "way", way }, { "loss", roundToInt (loss * 10) }, { "sound", sound }, { "send", toSend }, { "get", toGet }, { "filesFirst", filesFirst }, { "consolidates", consolidates }, { "leads", leads },
                                { "up", roundToInt (up / 1000) }, { "down", roundToInt (down / 1000) },
                                { "upLeft", upLeft }, { "upAll", upAll }, { "downLeft", downLeft }, { "downAll", downAll } });
}

Session::Health Session::Health::fromVar (const var& v)
{
    Health h;
    h.known = v.isObject();
    if (! h.known)
        return h;
    h.host = v["host"];
    h.ms = jlimit (0, 99999, (int) v["ms"]);
    h.way = v["way"].toString().substring (0, 10);
    h.loss = jlimit (0.0, 100.0, (double) v["loss"] / 10);
    h.sound = v["sound"];
    h.filesFirst = v["filesFirst"];
    h.consolidates = v["consolidates"];
    h.leads = v["leads"];
    h.toSend = jmax (0, (int) v["send"]);
    h.toGet = jmax (0, (int) v["get"]);
    h.upAll = jmax ((int64) 0, (int64) v["upAll"]);
    h.upLeft = jlimit ((int64) 0, h.upAll, (int64) v["upLeft"]);
    h.downAll = jmax ((int64) 0, (int64) v["downAll"]);
    h.downLeft = jlimit ((int64) 0, h.downAll, (int64) v["downLeft"]);
    h.up = jmax (0.0, (double) v["up"] * 1000);
    h.down = jmax (0.0, (double) v["down"] * 1000);
    return h;
}

Session::Health Session::healthOf (int person) const
{
    if (person == 0)
        return health;
    auto* p = shared->personCalled (person);
    if (p == nullptr)
        return {};
    auto h = Health::fromVar (p->health);
    h.weak = p->weak;
    return h;
}

void Session::measureHealth()
{
    lastHealth = monotonicMs();
    if (shared->getState() != Client::State::online)
    {
        health = {};
        return;
    }
    Health h;
    h.known = true;
    h.host = shared->amHost();
    h.ms = roundToInt (shared->getPing());
    const auto way = wayText();
    h.way = way.startsWith ("RELAY") ? String ("RELAY") : way;
    const auto files = shared->files().getProgress(), chat = shared->chatFiles().getProgress();
    h.toSend = files.uploads + chat.uploads;
    h.toGet = files.downloads + chat.downloads;
    h.up = files.up + chat.up;
    h.down = files.down + chat.down;
    h.upLeft = files.upLeft + chat.upLeft;
    h.upAll = files.upAll + chat.upAll;
    h.downLeft = files.downLeft + chat.downLeft;
    h.downAll = files.downAll + chat.downAll;
    // what live sound arrives here: the voice chat
    h.loss = health.loss;
    h.filesFirst = isFilesFirst();
    h.consolidates = consolidating > 0;
    h.leads = external;
    if (auto* l = talk->getLink())
    {
        const auto lost = l->getLost(), arrived = l->getArrived();
        const auto newLost = lost - std::exchange (lostBefore, lost), newArrived = arrived - std::exchange (arrivedBefore, arrived);
        h.sound = l->isConnected();
        if (newLost >= 0 && newArrived > 20)
            h.loss = health.loss * 0.5 + 50.0 * newLost / (newLost + newArrived);
        else if (newArrived <= 0)
            h.loss *= 0.5;
    }
    else
    {
        lostBefore = arrivedBefore = 0;
        h.loss = 0;
    }
    if (h.toVar() != health.toVar() && JSON::toString (h.toVar(), true) != JSON::toString (health.toVar(), true))
        ChangeBroadcaster::sendChangeMessage();
    health = h;
    if (transfersText().isNotEmpty())
        learnTitles();
    tellTransfers();
}

/** The others see what goes on here. */
void Session::tellTransfers()
{
    juce::Array<var> list;
    for (auto* sync : { &shared->files(), &shared->chatFiles() })
        for (auto& t : sync->getTransfers())
            if (list.size() < 12 && t.state != FileSync::Transfer::State::done)
            {
                Array<var> givers;
                for (auto g : t.from)
                    givers.add (g);
                list.add (message ("file", { { "n", t.name.substring (0, 12) }, { "up", t.up }, { "s", (int) t.state }, { "size", t.size }, { "at", t.at },
                                             { "v", roundToInt (t.speed) }, { "from", givers } }));
            }
    if (! list.isEmpty() || toldTransfers)
        shared->sendLive ("transfers", list);
    toldTransfers = ! list.isEmpty();
}

void Session::learnTitles()
{
    // a file is called what its clips are called
    for (auto& [id, e] : doc().all())
    {
        const auto name = [&] (const String& file, const String& title) { if (file.isNotEmpty()) titles[file.substring (0, 12)] = title; };
        if (e.type == "audio")
            name (e.str ("file"), e.str ("name"));
        else if (e.type == "track")
            name (e.str ("frozen"), e.str ("name") + ", frozen");
        else if (e.type == "insert")
            for (auto* key : { "state", "origin", "sample" })
                name (e.str (key), String (key) == "sample" && e.str ("title").isNotEmpty() ? e.str ("title") : "Settings of " + e.str ("name"));
        else if (e.type == "layer")
            name (e.str ("sample"), e.str ("title"));
    }
    for (auto& m : shared->chat())
        if (m.file.isNotEmpty())
            titles[m.file.substring (0, 12)] = m.title + " (chat)";
}

std::vector<Session::Transfer> Session::getTransfers() const
{
    int host = 0;
    for (auto& o : shared->getOthers())
        if (o.host)
            host = o.id;
    std::vector<Transfer> out;
    std::map<String, size_t> lines;             // one for each file
    const auto put = [&] (const FileSync::Transfer& t, int person, int me)
    {
        const int to = t.up ? host : person;
        std::vector<int> givers;
        if (t.up)
            givers.push_back (person);
        else
            for (auto g : t.from)
                givers.push_back (g == 0 ? host : g == me ? 0 : g);
        std::erase (givers, to);
        if (givers.empty())
            return;                             // the host's own copy goes nowhere
        const auto key = t.name.substring (0, 12);
        const auto [line, fresh] = lines.try_emplace (key, out.size());
        if (fresh)
        {
            const auto title = titles.find (key);
            const auto place = shared->folder().placeOf (t.name).fromLastOccurrenceOf ("/", false, false);
            out.push_back ({ title != titles.end() ? title->second : place.isNotEmpty() ? place : String ("A file that is no longer used"), {}, {}, t.state, 0, 0, 0 });
        }
        auto& all = out[line->second];
        const auto same = std::find_if (all.to.begin(), all.to.end(), [&] (auto& r) { return r.person == to; });
        auto& r = same != all.to.end() ? *same : all.to.emplace_back();
        if (same != all.to.end() && r.state <= t.state)
            return;                             // seen from both ends
        r = { to, std::move (givers), t.state, t.size, t.at, t.speed };
    };
    const auto me = shared->myId();
    for (auto* sync : { &shared->files(), &shared->chatFiles() })
        for (auto& t : sync->getTransfers())
            put (t, 0, me);
    for (auto& [person, told] : theirTransfers)
        if (monotonicMs() - told.at < 6000 && shared->personCalled (person) != nullptr)
            for (auto& t : told.files)
                put (t, person, me);
    for (auto& t : out)
    {
        int64 all = 0, at = 0;
        for (auto& r : t.to)
        {
            t.state = jmin (t.state, r.state);
            t.size = jmax (t.size, r.size);
        }
        for (auto& r : t.to)
        {
            all += t.size;
            at += r.state == Transfer::State::done ? t.size : r.at;
            t.speed += r.speed;
            // who waits does not know yet from whom it will come
            if (r.state == t.state)
                for (auto g : r.from)
                    if (std::find (t.from.begin(), t.from.end(), g) == t.from.end())
                        t.from.push_back (g);
        }
        t.part = all > 0 ? (double) at / (double) all : 0.0;
        t.left = all - at;
    }
    std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.state < b.state; });
    return out;
}

String Session::transfersText() const
{
    int files = 0;
    int64 left = 0, all = 0;
    double speed = 0, longest = 0;
    const auto add = [&] (const Health& h)
    {
        files += h.toSend + h.toGet;
        left += h.upLeft + h.downLeft;
        all += h.upAll + h.downAll;
        speed += h.up + h.down;
        if (h.up > 0)       longest = jmax (longest, (double) h.upLeft / h.up);
        if (h.down > 0)     longest = jmax (longest, (double) h.downLeft / h.down);
    };
    add (health);
    for (auto& o : shared->getOthers())
        add (healthOf (o.id));
    if (files == 0)
        return {};
    return String (files) + (files == 1 ? " file" : " files") + " to go"
         + (all > 0 ? ", " + String (jlimit (0, 99, (int) (100 * (1.0 - (double) left / (double) all)))) + "% done, " + sizeText (left) + " left" : String())
         + (speed > 0 ? ", " + speedText (speed) + ", about " + waitText (longest) : String());
}

/** The connection has gone, or is back. */
void Session::stateChanged()
{
    const auto state = shared->getState();
    if (state == Client::State::offline && offlineSince <= 0 && loaded)
    {
        offlineSince = monotonicMs();
        showMessage ("THE CONNECTION IS GONE. GO ON WORKING: EVERYTHING IS SENT WHEN IT IS BACK", 8000);
    }
    else if (state == Client::State::online && offlineSince > 0)
    {
        const auto seconds = roundToInt ((monotonicMs() - std::exchange (offlineSince, 0.0)) / 1000);
        showMessage ("CONNECTED AGAIN AFTER " + (seconds < 100 ? String (seconds) + " SECONDS" : String (seconds / 60) + " MINUTES") + ". EVERYTHING IS SENT", 6000);
    }
    measureHealth();
    sendChangeMessage();
}

//==============================================================================
void Session::tellTyping()
{
    if (shared->getOthers().empty() || monotonicMs() - toldTyping < 1500)
        return;
    toldTyping = monotonicMs();
    shared->sendNote (0, "typing", {});
}

StringArray Session::whoTypes() const
{
    StringArray names;
    for (auto& [person, at] : typing)
        if (auto* p = shared->personCalled (person))
            names.add (p->name);
    return names;
}

void Session::followTyping()
{
    for (auto i = typing.begin(); i != typing.end();)
        i = monotonicMs() - i->second > 3500 || shared->personCalled (i->first) == nullptr ? typing.erase (i) : std::next (i);
    if (std::exchange (seenTyping, (int) typing.size()) != (int) typing.size())
        ChangeBroadcaster::sendChangeMessage();
}

//============================================================================== another host
void Session::handOver (int person)
{
    const auto* p = shared->personCalled (person);
    if (server == nullptr || p == nullptr || handing.to != 0)
        return;
    const auto& others = shared->getOthers();
    if (recordWanted || audio->isRecording() || std::any_of (others.begin(), others.end(), [] (auto& o) { return ! o.recording.isEmpty(); }))
        return showMessage ("NOT WHILE SOMEBODY RECORDS");
    handing = {};
    handing.to = person;
    handing.since = monotonicMs();
    showMessage (p->name.toUpperCase() + " GETS READY TO BE THE HOST...", 20000);
    shared->sendNote (person, "becomeHost", {}, internet != nullptr ? "internet" : "");
}

void Session::handingTold (const Client::Note& n)
{
    const auto* p = shared->personCalled (n.from);
    if (p == nullptr)
        return;
    if (n.what == "becomeHost" && server == nullptr && p->host)
    {
        handing = {};
        handing.asked = n.from;
        handing.since = monotonicMs();
        handing.overInternet = n.text == "internet" && LinkProgram::isHere();
        // the port has to be known now, because it is part of the invite
        StreamingSocket probe;
        handing.port = probe.createListener (defaultPort) ? defaultPort : 0;
        if (handing.port == 0 && probe.createListener (0))
            handing.port = probe.getBoundPort();
        probe.close();
        if (handing.overInternet)
            soon = std::make_unique<InternetHost> (handing.port, settings.getFile().withFileExtension ("linkkey"));
    }
    else if (n.what == "readyToHost" && server != nullptr && n.from == handing.to)
    {
        ServerAddress a;
        const auto name = p->name;
        if (readInvite (n.text, a) != InviteProblem::none)
        {
            handing = {};
            return showMessage (name.toUpperCase() + " CANNOT BE THE HOST");
        }
        server->setClosing (true);          // what came until now reaches everybody before the next message
        shared->sendNote (0, "newHost", String (n.from), n.text);
        handing.moving = true;
        handing.to = 0;
        handingTo (name, a);
    }
    else if (n.what == "newHost" && server == nullptr && p->host)
    {
        ServerAddress a;
        if (n.track.getIntValue() == shared->myId())
        {
            if (handing.asked != n.from || copyFile == File())
                return;
            handing.moving = true;
            keepCopy (true);
            settings.setValue ("internet", handing.overInternet ? "yes" : settings.getValue ("internet"));
            Settings s;
            s.userName = shared->userName();
            s.hostFolder = copyFile.getParentDirectory();
            s.project = copyFile;
            s.address.password = settings.getValue ("hostPassword");
            s.address.port = std::abs (handing.port);
            soon.reset();
            showMessage ("YOU ARE THE HOST NOW. ONE MOMENT...", 20000);
            switchTo (s, 300);
        }
        else if (const auto* next = shared->personCalled (n.track.getIntValue()); next != nullptr && readInvite (n.text, a) == InviteProblem::none)
            handingTo (next->name, a);
    }
}

/** Goes to the new host, who needs a moment to open the project. */
void Session::handingTo (const String& name, const ServerAddress& a)
{
    showMessage (name.toUpperCase() + " IS THE HOST NOW. ONE MOMENT...", 20000);
    Settings s;
    s.userName = shared->userName();
    s.address = a;
    setPreference ("handedOver", server != nullptr ? shared->projectId() : String());
    switchTo (s, 2500);
}

void Session::switchTo (const Settings& s, int ms)
{
    if (talk->isRunning())
        setPreference ("voiceAgain", "yes");
    if (server == nullptr)
        keepCopy (true);
    Timer::callAfterDelay (ms, [weak = WeakReference<Session> (this), s] { if (weak != nullptr && weak->onSwitch) weak->onSwitch (s); });
}

void Session::followHanding()
{
    if (talkAgain && shared->getState() == Client::State::online)
    {
        talkAgain = false;
        setVoice (true);
    }
    const auto waited = monotonicMs() - handing.since;
    if (handing.to != 0 && (waited > 20000 || shared->personCalled (handing.to) == nullptr))
    {
        handing = {};
        return showMessage ("NO ANSWER, SO YOU STAY THE HOST", 6000);
    }
    if (handing.asked == 0 || handing.port <= 0 || shared->getNumUnsent() > 0 || copyFile == File())
        return;
    const auto id = soon != nullptr ? soon->getId() : String();
    if (handing.overInternet && id.isEmpty() && waited < 8000)
        return;
    if (settings.getValue ("hostPassword").isEmpty())
        settings.setValue ("hostPassword", randomChallenge().substring (0, 16));
    auto addresses = ownAddresses();
    if (addresses.isEmpty())
        addresses.add ("127.0.0.1");
    ServerAddress a { addresses[0], settings.getValue ("hostPassword"), handing.port };
    addresses.remove (0);
    if (id.isNotEmpty())
        addresses.add (id);
    a.more = addresses;
    a.computer = thisComputer();
    shared->sendNote (handing.asked, "readyToHost", {}, inviteFor (a));
    handing.port = -handing.port;        // told once
}
