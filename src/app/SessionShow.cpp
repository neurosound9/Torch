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
    osc->onWish = [this] (const OscLink::Wish& w) { oscWish (w); };
    const auto v = JSON::parse (settings.getValue ("show"));
    const auto flag = [] (const var& o, const char* key, bool usual) { return o.hasProperty (key) ? (bool) o[key] : usual; };
    const auto& t = v["td"];
    show.on = flag (t, "on", false);
    show.sound = flag (t, "sound", true);
    show.notes = flag (t, "notes", true);
    show.clock = flag (t, "clock", true);
    show.mixer = flag (t, "mixer", true);
    if (auto* a = t["without"].getArray())
        for (auto& id : *a)
            show.without.insert (id.toString());
    const auto& o = v["osc"];
    OscLink::Settings s;
    s.receives = flag (o, "in", false);
    s.sends = flag (o, "out", false);
    s.clock = flag (o, "clock", true);
    s.mixer = flag (o, "mixer", true);
    s.levels = flag (o, "levels", true);
    s.notes = flag (o, "notes", true);
    if (const int p = o["portIn"]; p > 0 && p < 65536)      s.portIn = p;
    if (const int p = o["portOut"]; p > 0 && p < 65536)     s.portOut = p;
    if (const auto a = o["address"].toString(); a.isNotEmpty())
        s.address = a;
    osc->setSettings (s);
}

void Session::saveShow()
{
    Array<var> without;
    for (auto& id : show.without)
        without.add (id);
    const auto s = osc->settings();
    settings.setValue ("show", JSON::toString (message ("show", {
        { "td", message ("td", { { "on", show.on }, { "sound", show.sound }, { "notes", show.notes }, { "clock", show.clock }, { "mixer", show.mixer }, { "without", without } }) },
        { "osc", message ("osc", { { "in", s.receives }, { "out", s.sends }, { "clock", s.clock }, { "mixer", s.mixer }, { "levels", s.levels }, { "notes", s.notes },
                                   { "portIn", s.portIn }, { "portOut", s.portOut }, { "address", s.address } }) } }), true));
}

void Session::setShow (const ShowSettings& s)
{
    show = s;
    saveShow();
    lastShow = 0;
    followShow();
}

OscLink::Settings Session::oscSettings() const      { return osc->settings(); }
String Session::oscProblem() const                  { return osc->problem(); }
bool Session::isShowing() const                     { return feed->isShared(); }
bool Session::showIsTaken() const                   { return feed->isTaken(); }

void Session::setOsc (const OscLink::Settings& s)
{
    if (s == osc->settings())
        return;
    osc->setSettings (s);
    saveShow();
    lastShow = 0;
}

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
    const auto& o = osc->settings();
    const bool wanted = show.on || o.sends;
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
    feed->setNotesWanted (o.sends && o.notes);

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
            if (e.sound || (o.sends && o.levels))
                sound.insert (e.id);
            if (e.notes || (o.sends && o.notes && isMidi))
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
        if (! o.sends)
            std::erase_if (some, [this] (auto& e) { return show.without.count (e.id) != 0; });
        feed->update (some, show.mixer, show.clock ? &c : nullptr);
    }
    osc->send (shownNow, c, *feed);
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
