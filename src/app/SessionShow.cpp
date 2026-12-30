#include "Session.h"
#include "../../touchdesigner/TorchShare.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

/** What other programs get from here, and what they want: TouchDesigner and OSC. */
void Session::startShow()
{
    feed = std::make_unique<ShowFeed>();
    osc = std::make_unique<OscLink>();
    net = std::make_unique<ShowNet>();
    osc->onWish = [this] (const OscLink::Wish& w) { oscWish (w); };
    osc->onControl = [this] (const OscRow& r, const OscLink::Wish& w) { oscControl (r.target, w); };
    const auto v = JSON::parse (settings.getValue ("show"));
    const auto flag = [] (const var& o, const char* key, bool usual) { return o.hasProperty (key) ? (bool) o[key] : usual; };
    const auto& t = v["td"];
    show.on = flag (t, "on", false);
    show.sound = flag (t, "sound", true);
    show.notes = flag (t, "notes", true);
    show.clock = flag (t, "clock", true);
    show.mixer = flag (t, "mixer", true);
    show.network = flag (t, "network", false);
    if (auto* a = t["without"].getArray())
        for (auto& id : *a)
            show.without.insert (id.toString());
    startOsc (v["osc"]);
}

void Session::saveShow()
{
    Array<var> without;
    for (auto& id : show.without)
        without.add (id);
    settings.setValue ("show", JSON::toString (message ("show", {
        { "td", message ("td", { { "on", show.on }, { "sound", show.sound }, { "notes", show.notes }, { "clock", show.clock }, { "mixer", show.mixer }, { "network", show.network }, { "without", without } }) } }), true));
}

void Session::setShow (const ShowSettings& s)
{
    show = s;
    saveShow();
    lastShow = 0;
    followShow();
}

void Session::seeTouch (bool on)
{
    seesTouch = on;
    net->set (show.on || seesTouch, show.network);
}

bool Session::isShowing() const                     { return feed->isShared(); }
bool Session::showIsTaken() const                   { return feed->isTaken(); }

/** Without the master, in their order. */
std::vector<ShowFeed::Entry> Session::tracksForOthers() const
{
    std::vector<ShowFeed::Entry> out;
    for (auto* t : doc().tracks())
    {
        ShowFeed::Entry e;
        e.id = t->id;
        e.name = t->str ("name");
        e.kind = routing::isBus (*t) ? torchshare::bus : t->str ("kind") == "midi" ? torchshare::midi : torchshare::audio;
        e.volume = t->num ("volume");
        e.pan = t->num ("pan");
        e.mute = t->flag ("mute");
        e.solo = solo.count (t->id) != 0;
        e.armed = isArmed (t->id);
        out.push_back (std::move (e));
    }
    return out;
}

void Session::followShow()
{
    osc->pump();
    net->set (show.on || seesTouch, show.network);
    const auto& rows = osc->rows();
    const bool sends = osc->isOn() && std::any_of (rows.begin(), rows.end(), [] (auto& r) { return ! r.in; });
    const bool everything = sends && std::any_of (rows.begin(), rows.end(), [] (auto& r) { return ! r.in && r.kind == OscRow::everything; });
    const bool wanted = show.on || sends;
    if (! wanted)
    {
        if (std::exchange (shows, false))
        {
            audio->setShow ({}, {}, nullptr);
            feed->setShared (false);
        }
        return;
    }
    shows = true;
    feed->setShared (show.on);
    feed->setNotesWanted (everything);

    const auto now = monotonicMs();
    if (now - lastShow > 30)
    {
        lastShow = now;
        shownNow = tracksForOthers();
        if (shownNow.size() > (size_t) ShowFeed::mostTracks() - 1)
            shownNow.resize ((size_t) ShowFeed::mostTracks() - 1);
        ShowFeed::Entry master;
        master.id = Document::masterId;
        master.name = "Master";
        master.kind = torchshare::master;
        master.volume = doc().master().num ("volume");
        shownNow.push_back (master);

        std::set<String> sound, notes;
        for (auto& e : shownNow)
        {
            const bool in = show.on && show.without.count (e.id) == 0, isMidi = e.kind == torchshare::midi && ! pads::isPad (doc(), e.id);
            e.sound = in && show.sound;
            e.notes = in && show.notes && isMidi;
            if (e.sound || everything)
                sound.insert (e.id);
            if (e.notes || (everything && isMidi))
                notes.insert (e.id);
        }
        audio->setShow (std::move (sound), std::move (notes), feed.get());
    }

    ShowFeed::Clock c;
    c.beat = getBeat();
    c.seconds = doc().tempo().secondsAt (c.beat);
    c.bpm = doc().tempo().bpmAt (c.beat);
    c.playing = isPlaying();
    c.recording = isRecording();
    c.numerator = jmax (1, roundToInt (doc().project().num ("sigNum")));
    c.denominator = jmax (1, roundToInt (doc().project().num ("sigDen")));
    if (show.on && show.without.empty())
        feed->update (shownNow, show.mixer, show.clock ? &c : nullptr);
    else
    {
        // those that are left out have no mixer either, but OSC still counts them
        auto some = shownNow;
        if (! everything)
            std::erase_if (some, [this] (auto& e) { return show.without.count (e.id) != 0; });
        feed->update (some, show.mixer, show.clock ? &c : nullptr);
    }
    osc->send (shownNow, c, *feed, [this] (auto& t) { return oscStands (t); });
}

/** Somebody turns something outside. */
void Session::oscWish (const OscLink::Wish& w)
{
    const bool on = ! w.hasValue || w.value > 0.5;
    if (w.track.isEmpty())
    {
        if (w.what == "play")           { if (on != isPlaying()) { if (on) play(); else stop(); } }
        else if (w.what == "stop")      { if (on) stop(); }
        else if (w.what == "record")    { if (on != isRecording()) toggleRecord(); }
        else if (! w.hasValue)          return;
        else if (w.what == "beat")      locate (jlimit (0.0, 1.0e6, w.value));
        else if (w.what == "seconds")   locate (edits::secondsToBeats (doc(), jlimit (0.0, 1.0e6, w.value)));
        else if (w.what == "bar")
        {
            const auto length = 4.0 * jmax (1.0, doc().project().num ("sigNum")) / jmax (1.0, doc().project().num ("sigDen"));
            locate (jlimit (0.0, 1.0e6, (w.value - 1) * length));
        }
        else if (w.what == "bpm" && canChangeTempo() && doc().tempoPoints().size() < 2)
            perform ({ Change::set (Document::projectId, { { "bpm", jlimit (20.0, 400.0, w.value) } }) }, oscStep ("bpm"));
        return;
    }

    String id;
    if (w.track == "master")
        id = Document::masterId;
    else
    {
        const auto all = doc().tracks();
        const auto plain = [] (const String& s) { return s.replaceCharacter ('_', ' ').toLowerCase(); };
        for (auto* t : all)
            if (id.isEmpty() && plain (t->str ("name")) == plain (w.track))
                id = t->id;
        if (const int n = w.track.getIntValue(); id.isEmpty() && w.track.containsOnly ("0123456789") && n >= 1 && n <= (int) all.size())
            id = all[(size_t) n - 1]->id;
    }
    if (id.isEmpty())
        return;
    if (w.what == "volume" && w.hasValue)
        perform ({ Change::set (id, { { "volume", jlimit (-60.0, 6.0, w.value) } }) }, oscStep (id + "volume"));
    else if (id == Document::masterId)
        return;
    else if (w.what == "pan" && w.hasValue)
        perform ({ Change::set (id, { { "pan", jlimit (-1.0, 1.0, w.value) } }) }, oscStep (id + "pan"));
    else if (w.what == "mute")
    {
        if (on != doc().find (id)->flag ("mute"))
            perform ({ Change::set (id, { { "mute", on } }) });
    }
    else if (w.what == "solo")          { if (on != (solo.count (id) != 0)) toggleSolo (id); }
    else if (w.what == "rec")           { if (on != isArmed (id)) toggleArmed (id); }
}

/** A fader that moves is one step for undo, until it rests for a second. */
String Session::oscStep (const String& what)
{
    const auto now = monotonicMs();
    if (what != oscMoves.first || now - oscMoves.second.first > 1000)
        oscMoves = { what, { now, "osc " + newId() } };
    oscMoves.second.first = now;
    return oscMoves.second.second;
}

//==============================================================================
/*  The lines in Routing > OSC. Those for controls of a project lie beside it, see Setup; the others are the same in every project. */

void Session::startOsc (const var& old)
{
    std::vector<OscRow> rows;
    if (const auto v = JSON::parse (settings.getValue ("oscRows")); auto* a = v.getArray())
    {
        for (auto& x : *a)
            rows.push_back (OscRow::fromVar (x));
    }
    else
    {
        // up to 0.34 it was all or nothing, in and out
        const auto port = [&] (const char* key, int usual) { const int p = old[key]; return p > 0 && p < 65536 ? p : usual; };
        if (old["in"])
            rows.push_back ({ newId(), true, OscRow::everything, {}, {}, {}, port ("portIn", 9000) });
        if (old["out"])
            rows.push_back ({ newId(), false, OscRow::everything, {}, {}, old["address"].toString(), port ("portOut", 9001) });
    }
    const auto on = settings.getValue ("oscOn");
    osc->setRows (on.isEmpty() ? ! rows.empty() : on == "yes", std::move (rows));
}

bool Session::isOscOn() const                                   { return osc->isOn(); }
const std::vector<OscRow>& Session::oscRows() const             { return osc->rows(); }
String Session::oscProblem (const OscRow& r) const              { return osc->problem (r); }

void Session::setOscOn (bool on)
{
    settings.setValue ("oscOn", on ? "yes" : "no");
    osc->setRows (on, osc->rows());
    lastShow = 0;
    lookWhoLeads();
    sendChangeMessage();
}

void Session::setOscRows (std::vector<OscRow> rows)
{
    Array<var> forAll, here;
    for (auto& r : rows)
    {
        // what goes on belongs to the line it comes from
        const auto from = std::find_if (rows.begin(), rows.end(), [&] (auto& x) { return x.id == r.from; });
        (r.isForAll() && (from == rows.end() || from->isForAll()) ? forAll : here).add (r.toVar());
    }
    settings.setValue ("oscRows", JSON::toString (forAll, true));
    setup.osc = here.isEmpty() ? String() : JSON::toString (here, true);
    osc->setRows (osc->isOn(), std::move (rows));
    lastShow = 0;
    lookWhoLeads();
    sendChangeMessage();
}

/** When another project was opened. */
void Session::readOscRows()
{
    auto rows = osc->rows();
    std::erase_if (rows, [] (auto& r) { return ! r.isForAll(); });
    std::erase_if (rows, [&] (auto& r) { return r.from.isNotEmpty() && std::none_of (rows.begin(), rows.end(), [&] (auto& x) { return x.id == r.from; }); });
    if (const auto v = JSON::parse (setup.osc); auto* a = v.getArray())
        for (auto& x : *a)
            rows.push_back (OscRow::fromVar (x));
    osc->setRows (osc->isOn(), std::move (rows));
}

/** The one another line has for this control already, or a new one. */
String Session::oscAddressFor (const automation::Target& t) const
{
    const auto& rows = osc->rows();
    for (auto& r : rows)
        if (r.kind == OscRow::control && r.target == t && r.address.isNotEmpty())
            return r.address;
    StringArray parts { "torch" };
    const auto add = [&] (const String& name, const String& other) { const auto p = OscLink::part (name); parts.add (p.isNotEmpty() ? p : other); };
    if (auto* e = doc().find (t.parent))
    {
        const auto* track = e->type == "send" || e->type == "insert" ? doc().find (e->parent()) : e;
        if (track != nullptr)
            add (track->str ("name"), "track");
        if (e->type == "send")
            add ("send " + (doc().find (e->str ("to")) != nullptr ? doc().find (e->str ("to"))->str ("name") : String()), "send");
        if (e->type == "insert")
        {
            const auto whole = nameOfControl (t), plugin = e->str ("name").isNotEmpty() ? e->str ("name") : effectName (e->str ("effect"));
            add (plugin, "plugin");
            add (whole.startsWith (plugin) ? whole.substring (plugin.length()) : whole, t.key);
        }
        else
            add (t.key, "x");
    }
    else
        add (t.key, "x");
    const auto first = "/" + parts.joinIntoString ("/");
    auto address = first;
    for (int n = 2; std::any_of (rows.begin(), rows.end(), [&] (auto& r) { return r.address == address; }); ++n)
        address = first + "_" + String (n);
    return address;
}

String Session::nameOfOsc (const OscRow& r) const
{
    if (r.kind == OscRow::clock)            return "CLOCK";
    if (r.kind == OscRow::everything)       return "EVERYTHING";
    if (r.kind == OscRow::nothing)          return {};
    if (r.target.parent.isNotEmpty() && doc().find (r.target.parent) == nullptr)
        return "NOT HERE ANY MORE";
    auto* e = doc().find (r.target.parent);
    auto* track = e != nullptr && (e->type == "send" || e->type == "insert") ? doc().find (e->parent()) : nullptr;
    return ((e != nullptr && e->type == "insert" && track != nullptr ? track->str ("name") + ": " : String()) + nameOfControl (r.target)).toUpperCase();
}

double Session::oscStands (const automation::Target& t) const
{
    if (! ControlMap::isButton (t))
        return standsAt (t);
    if (t.parent.isEmpty())
        return t.key == "play" ? isPlaying() : t.key == "stop" ? ! isPlaying() : t.key == "record" ? isRecording() : t.key == "loop" ? loop().isActive() : t.key == "click" ? audio->isClickOn() : -1.0;
    auto* e = doc().find (t.parent);
    if (e == nullptr)
        return -1;
    return t.key == "solo" ? solo.count (t.parent) != 0 : t.key == "arm" ? isArmed (t.parent) : e->flag (t.key.toRawUTF8());
}

/** 1 and 0 say how a button shall be; without a value it is pressed. */
void Session::oscControl (const automation::Target& t, const OscLink::Wish& w)
{
    if (rendering != nullptr || isObserver() || (t.parent.isNotEmpty() && doc().find (t.parent) == nullptr))
        return;
    if (! ControlMap::isButton (t))
    {
        if (w.hasValue)
            turn (t, jlimit (0.0, 1.0, w.value));
    }
    else if (t.key == "stop" || t.key == "start")
    {
        if (! w.hasValue || w.value > 0.5)
            press (t);
    }
    else if (! w.hasValue || (oscStands (t) > 0.5) != (w.value > 0.5))
        press (t);
}
