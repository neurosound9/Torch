#include "Mixer.h"
#include "../core/Pads.h"
#include "TrackTools.h"
#include "MapOverlay.h"
#include "People.h"
#include "../core/Routing.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

String volumeText (double db)       { if (std::abs (db) < 0.05) db = 0; return db <= -60 ? "-inf" : (db > 0 ? "+" : "") + String (db, 1); }
String panText (double p)           { return std::abs (p) < 0.005 ? "C" : (p < 0 ? "L" : "R") + String (roundToInt (std::abs (p) * 100)); }

//==============================================================================
namespace
{
/** The knobs of one effect, in a call-out. Follows changes by others while it is open. */
class EffectPanel : public Component, private ChangeListener
{
public:
    EffectPanel (Session& s, String id) : session (s), insertId (std::move (id))
    {
        auto* e = session.doc().find (insertId);
        effect = e != nullptr ? Effect::find (e->str ("effect")) : nullptr;
        if (effect == nullptr)
            return;

        for (size_t i = 0; i < effect->knobs.size(); ++i)
        {
            auto& k = effect->knobs[i];
            auto* knob = knobs.add (new look::LabelledKnob (k.label, look::lit, [&k] (double p) { return k.text (p); }));
            knob->slider.setRange (0, 1);
            knob->slider.setDoubleClickReturnValue (true, k.toProportion (k.initial));
            knob->slider.getProperties().set ("centred", k.low == -k.high);
            knob->slider.onDragStart = [this] { gesture = newId(); };
            knob->slider.onValueChange = [this, i, knob]
            {
                session.perform ({ Change::set (insertId, { { "p" + String (i), knob->slider.getValue() } }) }, gesture);
                knob->repaint();
            };
            setMidiTarget (*knob, { insertId, "p" + String (i) });
            addAndMakeVisible (knob);
        }

        remove.onClick = [this]
        {
            session.perform ({ Change::del (insertId) });
            closeBox();
        };
        on.onClick = [this] { session.perform ({ Change::set (insertId, { { "on", ! on.getToggleState() } }) }); };
        addAndMakeVisible (remove);
        addAndMakeVisible (on);
        addChildComponent (key);
        const auto columns = jmin (4, knobs.size());
        const auto rows = (knobs.size() + columns - 1) / columns;
        setSize (columns * 84 + 24, rows * 100 + 50);
        session.addChangeListener (this);
        refresh();
    }

    ~EffectPanel() override         { session.removeChangeListener (this); }

    void paint (Graphics& g) override
    {
        g.setColour (look::lit);
        g.fillEllipse (14, 18, 6, 6);
        g.setColour (look::text);
        g.setFont (look::font (12));
        if (effect != nullptr)
            g.drawText (effect->name, 28, 10, 120, 22, Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        auto top = r.removeFromTop (24);
        remove.setBounds (top.removeFromRight (70));
        top.removeFromRight (6);
        on.setBounds (top.removeFromRight (44));
        top.removeFromRight (6);
        key.setBounds (top.removeFromRight (110));
        r.removeFromTop (6);
        const auto columns = jmax (1, jmin (4, knobs.size()));
        for (int i = 0; i < knobs.size(); ++i)
            knobs[i]->setBounds (r.getX() + (i % columns) * 84, r.getY() + (i / columns) * 100, 84, 96);
    }

private:
    Session& session;
    const String insertId;
    const Effect* effect = nullptr;
    OwnedArray<look::LabelledKnob> knobs;
    look::Button on { "ON", look::lit }, remove { "REMOVE" };
    SidechainButton key { session, insertId };
    String gesture;
    MapOverlay map { session, *this };

    void closeBox()
    {
        if (auto* box = findParentComponentOfClass<CallOutBox>())
            box->dismiss();
    }

    void changeListenerCallback (ChangeBroadcaster*) override       { refresh(); }

    void refresh()
    {
        auto* e = session.doc().find (insertId);
        if (e == nullptr)
            return closeBox();          // somebody removed it

        on.setToggleState (e->flag ("on"), dontSendNotification);
        key.refresh();
        for (int i = 0; i < knobs.size(); ++i)
        {
            knobs[i]->slider.setValue (e->num (("p" + String (i)).toRawUTF8()), dontSendNotification);
            knobs[i]->repaint();
        }
    }
};
} // namespace

InsertSlots::InsertSlots (Session& s, String id) : session (s), trackId (std::move (id))
{
    keepDuringMapping (*this);
    setTooltip ("Inserts. Click an empty slot to add an effect. Click a plugin to open it, its dot to replace, remove or bypass it. Right-click bypasses it. Drag it to move it, with Alt to copy it");
}

void slots::carry (Component& from, const char* what, const String& id, Rectangle<int> cell)
{
    if (auto* container = DragAndDropContainer::findParentDragContainerFor (&from); container != nullptr && ! container->isDragAndDropActive())
    {
        const auto offset = cell.getPosition() - from.getLocalPoint (nullptr, touch::place()).roundToInt();
        container->startDragging (String (what) + ":" + id, &from, ScaledImage (from.createComponentSnapshot (cell, true, 2.0f), 2.0), true, &offset);
    }
}

String slots::carried (const var& description, const char* what)
{
    const auto s = description.toString();
    return s.startsWith (String (what) + ":") ? s.fromFirstOccurrenceOf (":", false, false) : String();
}

void SlotGrid::paintDrop (Graphics& g, int before) const
{
    if (before < 0)
        return;
    g.setColour (look::lit);
    if (used == 0)
        return g.drawRoundedRectangle (cell (0).toFloat().reduced (0.5f), look::corner, 1.2f);
    const auto r = cell (jlimit (0, jmax (0, shown - 1), before < shown ? before : shown - 1));
    g.fillRect (Rectangle<int> (r.getX(), before < shown ? jmax (0, r.getY() - 2) : r.getBottom(), r.getWidth(), 2));
}

void SlotGrid::paintRest (Graphics& g) const
{
    g.setColour (look::panelDark);
    for (int i = used; i < count(); ++i)
        g.fillRoundedRectangle (cell (i).toFloat(), look::corner);
    if (const auto r = more(); ! r.isEmpty())
    {
        g.fillRoundedRectangle (r.toFloat(), look::corner);
        g.setColour (look::lit);
        g.drawText ("+" + String (hidden()), r, Justification::centred);
    }
    if (const auto r = add(); ! r.isEmpty())
    {
        if (used == count())
            g.fillRoundedRectangle (r.toFloat(), look::corner);
        g.setColour (used == 0 ? look::dim : look::faint);
        g.drawText ("+", r, Justification::centred);
    }
}

void InsertSlots::paint (Graphics& g)
{
    const auto inserts = session.doc().insertsOf (trackId);
    const SlotGrid grid ((int) inserts.size(), edits::maxInserts, getWidth(), getHeight());
    g.setFont (look::font (grid.isNarrow() ? 10.5f : 12.0f));
    const bool resting = session.freezeOf (trackId) == Session::Freeze::frozen;
    for (int i = 0; i < grid.shown; ++i)
    {
        const auto r = grid.cell (i);
        g.setColour (look::control);
        g.fillRoundedRectangle (r.toFloat(), look::corner);
        if (inserts[(size_t) i]->id == session.selectedInsert)
        {
            g.setColour (look::lit);
            g.drawRoundedRectangle (r.toFloat().reduced (0.5f), look::corner, 1);
        }

        auto& insert = *inserts[(size_t) i];
        const auto effect = insert.str ("effect");
        const bool here = resting || ! PluginRef::parse (effect) || session.engine().pluginFor (insert.id) != nullptr;
        const bool on = insert.flag ("on") && here && ! resting;
        if (session.doc().find (insert.str ("keyFrom")) != nullptr)
        {
            // an arrow into it from the side: another track controls it
            Path p;
            const auto x = (float) r.getRight() - 4, y = (float) r.getCentreY();
            p.addTriangle (x, y - 3.5f, x, y + 3.5f, x - 5, y);
            g.setColour (on ? look::lit : look::faint);
            g.fillPath (p);
        }
        g.setColour (on ? look::lit : look::faint);
        g.fillRect ((float) r.getX() + (grid.isNarrow() ? 3 : 6), (float) r.getCentreY() - 2.5f, 5.0f, 5.0f);
        g.setColour (on ? look::text : look::faint);
        g.drawFittedText (effectName (effect) + (here ? "" : " ?"), r.withTrimmedLeft (grid.dotWidth()).withTrimmedRight (grid.isNarrow() ? 1 : 2),
                          Justification::centredLeft, 1, grid.isNarrow() ? 0.7f : 0.8f);
    }
    grid.paintRest (g);
    grid.paintDrop (g, drop);
}

void InsertSlots::open (const String& id, Rectangle<int> area)
{
    auto* insert = session.doc().find (id);
    if (insert == nullptr)
        return;
    if (session.freezeOf (trackId) == Session::Freeze::frozen)
        return session.showMessage ("THIS TRACK IS FROZEN. UNFREEZE IT FIRST");
    if (PluginRef::parse (insert->str ("effect")))
        return session.openPlugin (id);
    CallOutBox::launchAsynchronously (std::make_unique<EffectPanel> (session, id), area, nullptr);
}

String InsertSlots::getTooltip()
{
    const auto inserts = session.doc().insertsOf (trackId);
    const auto i = SlotGrid ((int) inserts.size(), edits::maxInserts, getWidth(), getHeight()).at (getMouseXYRelative());
    return i < 0 ? SettableTooltipClient::getTooltip() : effectName (inserts[(size_t) i]->str ("effect")) + ". The dot: replace, remove, bypass";
}

void InsertSlots::mouseDown (const MouseEvent& e)
{
    done = e.mods.isPopupMenu();
    if (! done)
        return;
    const auto inserts = session.doc().insertsOf (trackId);
    if (const auto i = SlotGrid ((int) inserts.size(), edits::maxInserts, getWidth(), getHeight()).at (e.getPosition()); i >= 0)
        session.perform ({ Change::set (inserts[(size_t) i]->id, { { "on", ! inserts[(size_t) i]->flag ("on") } }) });
}

void InsertSlots::mouseDrag (const MouseEvent& e)
{
    if (done || e.getDistanceFromDragStart() < 5)
        return;
    done = true;
    const auto inserts = session.doc().insertsOf (trackId);
    const SlotGrid grid ((int) inserts.size(), edits::maxInserts, getWidth(), getHeight());
    if (const auto i = grid.at (e.getMouseDownPosition()); i >= 0)
        slots::carry (*this, "insert", inserts[(size_t) i]->id, grid.cell (i));
}

bool InsertSlots::isInterestedInDragSource (const SourceDetails& s)     { return slots::carried (s.description, "insert").isNotEmpty(); }

void InsertSlots::itemDragMove (const SourceDetails& s)
{
    drop = SlotGrid ((int) session.doc().insertsOf (trackId).size(), edits::maxInserts, getWidth(), getHeight()).before (s.localPosition);
    repaint();
}

void InsertSlots::itemDragExit (const SourceDetails&)
{
    drop = -1;
    repaint();
}

void InsertSlots::itemDropped (const SourceDetails& s)
{
    itemDragMove (s);
    const auto before = std::exchange (drop, -1);
    repaint();
    const auto id = slots::carried (s.description, "insert");
    auto* insert = session.doc().find (id);
    if (insert == nullptr)
        return;
    const auto c = edits::placeInsert (session.doc(), id, trackId, before, slots::copies());
    if (! c.empty())
        session.perform (c);
    else if (insert->parent() != trackId || slots::copies())
        session.showMessage ("THIS PLUGIN CAN'T GO THERE. INSTRUMENTS NEED A MIDI TRACK, AND A TRACK HAS ONE");
}

void InsertSlots::mouseUp (const MouseEvent& e)
{
    if (std::exchange (done, false))
        return;
    const auto inserts = session.doc().insertsOf (trackId);
    const SlotGrid grid ((int) inserts.size(), edits::maxInserts, getWidth(), getHeight());
    if (const auto i = grid.at (e.getPosition()); i >= 0)
    {
        auto* insert = inserts[(size_t) i];
        session.selectInsert (insert->id);
        if (e.x < grid.cell (i).getX() + grid.dotWidth())
            showInsertMenu (insert->id, localAreaToGlobal (grid.cell (i)));
        else
            open (insert->id, localAreaToGlobal (grid.cell (i)));
    }
    else if (grid.more().contains (e.getPosition()))
    {
        const auto area = localAreaToGlobal (grid.more());
        PopupMenu m;
        for (auto n = (size_t) grid.shown; n < inserts.size(); ++n)
        {
            PopupMenu one;
            one.addItem ("Open", [this, area, id = inserts[n]->id] { open (id, area); });
            one.addSeparator();
            addInsertItems (one, inserts[n]->id, area);
            m.addSubMenu (effectName (inserts[n]->str ("effect")), one);
        }
        m.addSeparator();
        m.addItem ("Add a plugin...", grid.canAdd, false, [this, area] { showPlugins (area); });
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withDeletionCheck (*this));
    }
    else if (grid.canAdd && grid.hidden() == 0)
        showPlugins (localAreaToGlobal (grid.add()));
}

void InsertSlots::showInsertMenu (const String& id, Rectangle<int> area)
{
    PopupMenu m;
    addInsertItems (m, id, area);
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withDeletionCheck (*this));
}

void InsertSlots::addInsertItems (PopupMenu& m, const String& id, Rectangle<int> area)
{
    auto* insert = session.doc().find (id);
    if (insert == nullptr)
        return;
    if (session.freezeOf (trackId) == Session::Freeze::frozen)
        return m.addItem ("This track is frozen. Unfreeze it first", false, false, nullptr);
    m.addSubMenu ("Replace", pluginMenu (area, id));
    m.addItem ("Remove", [this, id] { session.perform ({ Change::del (id) }); });
    m.addItem ("Bypass", true, ! insert->flag ("on"), [this, id]
    {
        if (auto* i = session.doc().find (id))
            session.perform ({ Change::set (id, { { "on", ! i->flag ("on") } }) });
    });
    if (session.engine().hasSidechain (id) || insert->str ("keyFrom").isNotEmpty())
        m.addSubMenu ("Sidechain from", tracks::sidechainMenu (session, id));
}

void InsertSlots::showPlugins (Rectangle<int> area)
{
    pluginMenu (area, {}).showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withMaximumNumColumns (2));
}

/** To put one in, or in the place of another one. */
PopupMenu InsertSlots::pluginMenu (Rectangle<int> area, const String& instead)
{
    const auto add = [this, area, instead] (const String& id)
    {
        return [this, area, instead, effect = id]
        {
            String insert;
            session.perform (instead.isEmpty() ? edits::addInsert (session.doc(), trackId, effect, &insert)
                                               : edits::replaceInsert (session.doc(), instead, effect, &insert));
            if (session.doc().find (insert) != nullptr)
            {
                session.selectInsert (insert);
                open (insert, area);
            }
        };
    };

    auto* old = session.doc().find (instead);
    const bool instrument = old != nullptr && isInstrument (old->str ("effect"));
    const bool midi = old != nullptr ? instrument : routing::playsNotes (*session.doc().find (trackId)) && ! routing::isRack (*session.doc().find (trackId));
    PopupMenu m;
    const auto fill = [&] (PopupMenu& into, bool wantInstruments)
    {
        std::map<String, PopupMenu, std::less<>> makers;
        int count = 0;
        for (auto& p : session.library().all())
            if (p.ref.instrument == wantInstruments)
            {
                makers[p.maker.isEmpty() ? String ("Other") : p.maker].addItem (p.ref.name, add (p.ref.toString()));
                ++count;
            }
        for (auto& [maker, menu] : makers)
            into.addSubMenu (maker, menu);
        return count;
    };

    if (midi)
    {
        m.addSectionHeader ("INSTRUMENTS");
        fill (m, true);
        m.addItem ("NEURORACK SAMPLER", add (pads::sampler));
    }
    if (! instrument)
    {
        m.addSectionHeader ("EFFECTS");
        fill (m, false);
    }
    m.addSeparator();
    m.addItem (session.library().isScanning() ? "Looking for plugins..." : "Look for new plugins", ! session.library().isScanning(), false, [this] { session.library().scan(); });
    return m;
}

//==============================================================================
SyncButton::SyncButton (Session& s, String id) : look::Button ("SYNC", look::lit), session (s), trackId (std::move (id))
{
    onClick = [this]
    {
        switch (session.freezeOf (trackId))
        {
            case Session::Freeze::freezing:
            case Session::Freeze::frozen:   return session.setFrozen ({ trackId }, false);
            case Session::Freeze::thawed:   return session.setFrozen ({ trackId }, true);
            default:                        return session.askForSound (trackId);
        }
    };
    setVisible (false);
}

void SyncButton::refresh()
{
    using F = Session::Freeze;
    look::tellsMore (*this);
    const auto state = session.freezeOf (trackId);
    setVisible (state != F::notNeeded);
    if (state == F::notNeeded)
        return;

    if (state == F::freezing || state == F::frozen || state == F::thawed)
    {
        setButtonText (state == F::freezing ? "WAIT" : "FROZEN");
        setColour (buttonOnColourId, look::lit);
        setToggleState (state != F::freezing, dontSendNotification);
        setInterceptsMouseClicks (true, false);
        return setTooltip (state == F::freezing ? "The track is being frozen. Click to stop that"
                         : state == F::frozen   ? "This track plays its finished sound and its plugins rest. Volume, pan, mute and sends still work. Click to unfreeze it"
                                                : "Something changed, so the plugins play again. Click to freeze it anew, or unfreeze it in the menu of the track");
    }

    const auto missing = session.engine().missingOn (session.doc(), trackId).joinIntoString (" and ");
    setButtonText (state == F::waiting ? "WAIT" : state == F::playing ? "SYNCED" : "SYNC");
    setColour (buttonOnColourId, look::lit);
    setToggleState (state != F::waiting, dontSendNotification);
    setInterceptsMouseClicks (state == F::wanted || state == F::outdated, false);
    setTooltip (state == F::wanted   ? "You do not have " + missing + ". Click to get this track's finished sound from a colleague who does"
              : state == F::outdated ? "The plugins were changed since. Click to get the new sound"
              : state == F::waiting  ? "The finished sound is on its way"
                                     : "You hear the finished sound with " + missing + ". Volume, pan and mute still work");
}

//==============================================================================
TrackSlider::TrackSlider (Session& s, String id, const char* p, SliderStyle style)
    : Slider (style, NoTextBox), session (s), trackId (std::move (id)), property (p)
{
    const bool pan = String (property) == "pan";
    setMidiTarget (*this, target());
    setWantsKeyboardFocus (false);
    setScrollWheelEnabled (false);          // it scrolls the mixer or the tracks and must not touch the mix
    setDoubleClickReturnValue (true, 0.0, {});
    if (pan)
    {
        setRange (-1, 1);
        getProperties().set ("centred", true);
        textFromValueFunction = panText;
    }
    else
    {
        setRange (-60, 6);
        setSkewFactorFromMidPoint (-12);
        textFromValueFunction = volumeText;
    }
    setTooltip (pan ? "Pan. Alt+click or double-click for the centre, with Ctrl it turns slowly" : "Volume. Alt+click or double-click for 0 dB, with Ctrl it moves slowly");
    setSliderSnapsToMousePosition (false);          // where one takes hold of it, it stays
    setVelocityModeParameters (1.0, 1, 0.0, false);
    setPopupDisplayEnabled (true, false, nullptr);

    onDragStart = [this] { gesture = newId(); };
    onDragEnd   = [this]
    {
        gesture = {};
        session.letGo (target());
    };
    onValueChange = [this]
    {
        if (! session.isAutomated (target()))
            return session.moveFader (trackId, property, getValue(), gesture);

        session.touch (target(), target().key == "volume" ? automation::faderOf (getValue()) : (getValue() + 1) / 2);
        if (gesture.isEmpty())          // a double-click, which has no end
            session.letGo (target());
    };
    refresh();
}

void TrackSlider::mouseDown (const MouseEvent& e)
{
    pulling = false;
    if (e.mods.isPopupMenu())
        return;
    if (e.mods.isAltDown())
        return setValue (0, sendNotificationSync);
    Slider::mouseDown (e);
    pulling = true;
    place = valueToProportionOfLength (getValue());
    last = e.position;
}

/** By the way the mouse has gone since the last time, so that Ctrl can be pressed and let go on the way. */
void TrackSlider::mouseDrag (const MouseEvent& e)
{
    if (! pulling)
        return;
    const auto way = e.position - std::exchange (last, e.position);
    const bool upright = getSliderStyle() == LinearVertical, lying = getSliderStyle() == LinearHorizontal;
    // a short fader needs more way than it is long, or a pixel would be more than a dB
    const auto length = jmax (upright ? 160.0 : lying ? 140.0 : 170.0, upright ? getHeight() - 18.0 : lying ? getWidth() - 12.0 : 0.0);
    const bool fine = e.mods.isCtrlDown() || e.mods.isCommandDown();
    if (e.source.isMouse())
        e.source.enableUnboundedMouseMovement (true, true);         // the edge of the screen is no end
    place = jlimit (0.0, 1.0, place + (upright ? -way.y : lying ? way.x : way.x - way.y) / length * (fine ? 0.1 : 1.0));
    const auto v = proportionOfLengthToValue (place);
    setValue (pan_() ? std::round (v * 100) / 100 : v <= -59.9 ? -60.0 : std::round (v * (fine ? 100 : 10)) / (fine ? 100 : 10), sendNotificationSync);
}

void TrackSlider::mouseUp (const MouseEvent& e)
{
    if (! std::exchange (pulling, false))
        return;
    if (e.source.isMouse())
        e.source.enableUnboundedMouseMovement (false);
    Slider::mouseUp (e);
}

void TrackSlider::refresh()
{
    auto* t = session.doc().find (trackId);
    if (t == nullptr)
        return;
    setColour (rotarySliderFillColourId, look::track ((int) t->num ("colour")));

    const bool follows = session.isAutomated (target());
    if (follows && ! isTimerRunning())          startTimerHz (25);
    else if (! follows && isTimerRunning())     stopTimer();

    if (follows)    timerCallback();
    else            setValue (t->num (property), dontSendNotification);
}

/** An automated fader moves with its line. */
void TrackSlider::timerCallback()
{
    if (gesture.isNotEmpty() || session.doc().find (trackId) == nullptr)
        return;
    const auto v = session.automatedValue (target());
    const auto before = getValue();
    setValue (target().key == "volume" ? automation::decibelsOf (v) : v * 2 - 1, dontSendNotification);
    if (auto* p = getParentComponent(); p != nullptr && getValue() != before)
        p->repaint (getBounds().expanded (12, 14));     // the number beside it
}

void showAutomationMenu (Session& s, const String& trackId, Component& button)
{
    const auto toggle = [&s] (automation::Target t) { return [&s, t] { s.showLine (t, ! s.isLineShown (t)); }; };
    PopupMenu m;
    m.addSectionHeader ("AUTOMATION");
    for (auto* key : { "volume", "pan" })
        m.addItem (s.engine().nameOf ({ trackId, key }), true, s.isLineShown ({ trackId, key }), toggle ({ trackId, key }));

    for (auto* i : s.doc().childrenOfType (trackId, "send"))
        m.addItem (s.engine().nameOf ({ i->id, "level" }), true, s.isLineShown ({ i->id, "level" }), toggle ({ i->id, "level" }));

    for (auto* i : s.doc().insertsOf (trackId))
    {
        const auto knobs = s.engine().knobsOf (i->id);
        if (knobs.empty())
            continue;

        std::set<String> touched;
        for (auto* p : s.doc().childrenOf (i->id))
            touched.insert (p->str ("key"));

        PopupMenu all, one;
        for (auto& [key, name] : knobs)
        {
            const automation::Target t { i->id, key };
            if (touched.count (key) != 0)       // most likely one of these is meant
                one.addItem (name, true, s.isLineShown (t), toggle (t));
            all.addItem (name, true, s.isLineShown (t), toggle (t));
        }
        if (one.getNumItems() > 0)
        {
            one.addSeparator();
            one.addSubMenu ("All knobs", all);
        }
        m.addSubMenu (effectName (i->str ("effect")), one.getNumItems() > 0 ? one : all);
    }
    m.addSeparator();
    m.addItem ("Show all that is used", [&s, trackId]
    {
        for (auto& t : automation::targetsOf (s.doc(), trackId))
            s.showLine (t, true);
    });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (button));
}

void PhaseButton::paintButton (Graphics& g, bool over, bool down)
{
    look::Button::paintButton (g, over, down);
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (9, 9);
    g.setColour (findColour (getToggleState() ? TextButton::textColourOnId : TextButton::textColourOffId));
    g.drawEllipse (r.reduced (0.5f), 1.3f);
    g.drawLine (r.getX() - 1, r.getBottom() + 1, r.getRight() + 1, r.getY() - 1, 1.3f);
}

TrackMeter::TrackMeter (Session& s, String id) : session (s), trackId (std::move (id))      { startTimerHz (25); }

void TrackMeter::timerCallback()
{
    const auto now = jlimit (-60.0f, 0.0f, session.getTrackLevel (trackId));
    const auto next = jmax (-60.0f, now, shown - 2.0f);
    const auto time = Time::getMillisecondCounterHiRes();
    auto top = peak;
    if (now >= peak)                    { top = now; peakAt = time; }
    else if (time - peakAt > 500)       top = -60;
    const auto average = jlimit (-60.0f, 0.0f, session.getTrackRms (trackId));
    const bool over = session.clipped.count (trackId) != 0;
    const auto played = jmax (session.getNoteLevel (trackId), note - 0.06f, 0.0f);
    if (std::exchange (note, played) != played)
        repaint();
    if (std::abs (next - shown) < 0.05f && top == peak && over == clipped && std::abs (average - rms) < 0.05f && withPeak == session.view.mixPeak && withRms == session.view.mixRms)
        return;
    withPeak = session.view.mixPeak;
    withRms = session.view.mixRms;
    rms = average;
    shown = next;
    peak = top;
    if (std::exchange (clipped, over) != over)
        look::tellsMore (*this, over);
        setTooltip (over ? "This was too loud. Click to put the light out, with Alt all of them" : String());
    repaint();
}

void TrackMeter::mouseDown (const MouseEvent& e)
{
    session.forgetPeak (trackId, e.mods.isAltDown());
}

double TrackMeter::placeOf (double db)
{
    // the loud part, where one looks, takes half of it. IEC goes down to -70, here it ends at -60
    static constexpr double at[][2] { { -60, 0 }, { -50, 0.055 }, { -40, 0.13 }, { -30, 0.28 }, { -20, 0.48 }, { 0, 1 } };
    for (size_t i = 1; i < std::size (at); ++i)
        if (db <= at[i][0])
            return jmax (0.0, at[i - 1][1] + (at[i][1] - at[i - 1][1]) * (db - at[i - 1][0]) / (at[i][0] - at[i - 1][0]));
    return 1;
}

bool TrackMeter::hasNotes() const
{
    auto* t = session.doc().find (trackId);
    return t != nullptr && routing::playsNotes (*t);
}

/** Without an instrument, and with a synthesizer outside, there are only notes. */
bool TrackMeter::hasSound() const
{
    if (! hasNotes() || session.doc().find (trackId)->flag ("rack") || session.midiTargetOf (trackId).device.isEmpty())
        return true;
    const auto inserts = session.doc().insertsOf (trackId);
    return std::any_of (inserts.begin(), inserts.end(), [] (auto* i) { return isInstrument (i->str ("effect")); });
}

void TrackMeter::paint (Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    if (hasNotes())
    {
        const auto n = hasSound() ? r.removeFromLeft (4) : r;
        r.removeFromLeft (1);
        g.setColour (look::background);
        g.fillRoundedRectangle (n, look::corner);
        g.setColour (look::warn);
        g.fillRoundedRectangle (n.withTop (n.getBottom() - n.getHeight() * note), look::corner);
        if (! hasSound())
            return;
    }
    const auto top = r.removeFromTop (light).withTrimmedBottom (1);
    g.setColour (clipped ? look::red : look::background);
    g.fillRect (top);
    g.setColour (look::background);
    g.fillRect (r);
    const auto fill = [&] (float db, float strength)
    {
        const auto bar = r.withTop (yOf (db));
        if (bar.getHeight() <= 1)
            return;
        g.setColour (look::background.interpolatedWith (look::good, strength));
        g.fillRect (bar);
        if (const auto y = yOf (-6); y > bar.getY())
        {
            g.setColour (look::background.interpolatedWith (look::warn, strength));
            g.fillRect (bar.withBottom (y));
        }
    };
    if (withPeak)   fill (shown, withRms ? 0.42f : 1.0f);
    if (withRms)    fill (rms, 1);
    if (withPeak && peak > -59)
    {
        g.setColour (peak > -0.0001f ? look::red : peak > -6 ? look::warn : look::good);
        g.fillRect (r.withTop (jmin (yOf (peak), r.getBottom() - 2)).withHeight (2));
    }
}

/** The highest level of a channel so far, in dBFS. */
class PeakText : public Component, public SettableTooltipClient, private Timer
{
public:
    PeakText (Session& s, String id) : session (s), trackId (std::move (id))
    {
        setTooltip ("The highest level so far, in dBFS. Click to measure anew, with Alt all channels");
        startTimerHz (10);
    }
    void paint (Graphics& g) override
    {
        const bool over = level > -0.0001f;
        if (over)
        {
            g.setColour (look::red);
            g.fillRect (getLocalBounds().reduced (0, 1));
        }
        g.setColour (over ? look::textOn (look::red) : level > -6 ? look::warn : level > -99 ? look::text : look::faint);
        g.setFont (look::mono (9.5f));
        const auto db = std::abs (level) < 0.05f ? 0.0f : level;
        g.drawText (level <= -99 ? String ("-inf") : (db > 0 ? "+" : "") + String (db, 1), getLocalBounds(), Justification::centred, false);
    }
    void mouseDown (const MouseEvent& e) override       { session.forgetPeak (trackId, e.mods.isAltDown()); timerCallback(); }

private:
    Session& session;
    const String trackId;
    float level = -100;
    void timerCallback() override
    {
        const auto p = session.peaks.find (trackId);
        if (const auto now = p != session.peaks.end() ? p->second : -100.0f; std::exchange (level, now) != now)
            repaint();
    }
};

//==============================================================================
/** Opens and closes a folder. */
class FoldButton : public look::Button
{
public:
    FoldButton() : look::Button ("", look::text, "") {}
    void setClosed (bool c)         { if (std::exchange (closed, c) != c) repaint(); }
    bool isClosed() const           { return closed; }
    void paintButton (Graphics& g, bool over, bool) override
    {
        const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (9, 9);
        Path p;
        if (closed)     p.addTriangle (r.getX() + 1, r.getY(), r.getX() + 1, r.getBottom(), r.getRight(), r.getCentreY());
        else            p.addTriangle (r.getX(), r.getY() + 1, r.getRight(), r.getY() + 1, r.getCentreX(), r.getBottom());
        g.setColour (over ? look::lit : look::text);
        g.fillPath (p);
    }
private:
    bool closed = false;
};

/** By how many samples the plugins of a channel delay it. */
class DelayText : public Component, public SettableTooltipClient, private Timer
{
public:
    DelayText (Session& s, String id) : session (s), trackId (std::move (id))       { startTimer (500); timerCallback(); }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds();
        g.setFont (look::tech (8.5f));
        g.setColour (look::dim);
        g.drawText ("DELAY", r, Justification::centredLeft);
        g.setColour (samples > 0 ? look::text : look::faint);
        g.setFont (look::mono (9.5f));
        g.drawText (String (samples), r, Justification::centredRight);
    }

private:
    Session& session;
    const String trackId;
    int samples = 0;

    /** Some plugins change it while one turns their knobs. */
    void timerCallback() override
    {
        int all = 0;
        StringArray lines;
        const auto rate = session.engine().sampleRate();
        const auto text = [rate] (int n) { return String (n) + " samples" + (rate > 0 && n > 0 ? ", " + String (1000.0 * n / rate, 1) + " ms" : String()); };
        for (auto* i : session.doc().insertsOf (trackId))
            if (const auto n = session.engine().delayOf (i->id); n > 0)
            {
                all += n;
                lines.add (effectName (i->str ("effect")) + ": " + text (n));
            }
        if (lines.isEmpty())
            lines.add ("Nothing here delays the sound");
        else
            lines.insert (0, "The plugins delay this channel by " + text (all));
        lines.add ("TORCH shifts the other channels to match, so everything stays in time. Also while a plugin is bypassed");
        look::tellsMore (*this);
        setTooltip (lines.joinIntoString ("\n"));
        if (std::exchange (samples, all) != all)
            repaint();
    }
};

class Mixer::Strip : public Component, public SettableTooltipClient
{
public:
    Strip (Session& s, String id)
        : trackId (std::move (id)), session (s), kind (s.doc().find (trackId)->str ("kind")), inserts (s, trackId), sends (s, trackId), routing (s, trackId),
          comment (s, trackId), arm (s, trackId), monitor (s, trackId), listen (s, trackId), route (s, trackId), pan (s, trackId, "pan", Slider::RotaryHorizontalVerticalDrag),
          volume (s, trackId, "volume", Slider::LinearVertical), meter (s, trackId), sync (s, trackId), delay (s, trackId), peak (s, trackId)
    {
        addChildComponent (sync);
        addChildComponent (peak);
        addChildComponent (delay);
        for (auto* c : std::initializer_list<Component*> { &inserts, &sends, &routing, &comment, &pan, &volume, &meter, &mute, &soloButton, &arm, &monitor, &listen, &route, &open, &phase, &input, &padsButton })
            addChildComponent (c);
        padsButton.setToggleState (true, dontSendNotification);
        padsButton.onClick = [this] { if (session.openPads) session.openPads (trackId); };
        input.onClick = [this] { tracks::showInputs (session, trackId, input); };
        volume.setVisible (true);
        meter.setVisible (true);
        pan.setVisible (true);
        mute.setVisible (! isMaster());
        soloButton.setVisible (! isMaster());
        open.setVisible (holds());
        mute.onClick = [this] { session.toggleMute (trackId); };
        soloButton.onClick = [this] { session.toggleSolo (trackId); };
        phase.onClick = [this] { session.togglePhase (trackId); };
        setMidiTarget (phase, { trackId, "phase" });
        setMidiTarget (mute, { trackId, "mute" });
        setMidiTarget (soloButton, { trackId, "solo" });
        setMidiTarget (arm, { trackId, "arm" });
        open.onClick = [this] { session.toggleFolder (trackId); };
        setTooltip (holds() ? "Folder: fader, inserts and mute work on everything inside" : String());
        refresh();
    }

    bool isMaster() const       { return kind == "master"; }
    bool holds() const          { auto* t = session.doc().find (trackId); return t != nullptr && routing::holds (*t); }
    bool isSending() const      { return kind == "remote" && session.isMyRemote (trackId); }

    void refresh()
    {
        auto* t = session.doc().find (trackId);
        if (t == nullptr)
            return;
        auto& v = session.view;
        // my own remote track only sends: it is heard elsewhere
        const bool sending = isSending(), source = (kind == "audio" || kind == "midi") && ! pads::isPad (session.doc(), trackId);
        inserts.setVisible (v.mixInserts && ! sending);
        padsButton.setVisible (inserts.isVisible() && routing::isRack (*t));
        sends.setVisible (v.mixSends && ! isMaster() && ! sending);
        routing.show (v.mixOutput && ! sending, v.mixGroup && ! isMaster() && ! sending);
        comment.setVisible (v.mixComments);
        delay.setVisible (v.mixDelay && ! sending);
        peak.setVisible (v.mixPeak);
        phase.setVisible (v.mixPhase && ! isMaster() && ! sending);
        for (auto* c : std::initializer_list<Component*> { &pan, &volume })
            c->setVisible (! sending);
        for (auto* c : std::initializer_list<Component*> { &mute, &soloButton })
            c->setVisible (! isMaster() && ! sending);
        arm.setVisible (source && v.mixArm);
        monitor.setVisible (source && v.mixMonitor && session.client().ownerOf (trackId) == nullptr);
        monitor.refresh();
        input.setVisible (source && v.mixInput && session.client().ownerOf (trackId) == nullptr);
        input.setButtonText (tracks::inputText (session, trackId));
        route.setVisible (sending);
        route.refresh();
        phase.setToggleState (t->flag ("phase"), dontSendNotification);
        pan.refresh();
        volume.refresh();
        sync.refresh();
        routing.refresh();
        comment.refresh();
        mute.setToggleState (t->flag ("mute"), dontSendNotification);
        soloButton.setToggleState (session.solo.count (trackId) != 0, dontSendNotification);
        arm.refresh();
        listen.refresh();
        open.setClosed (session.isClosed (*t));
        const auto within = holds() ? routing::inside (session.doc(), trackId).size() : 0;
        open.setTooltip (open.isClosed() ? "Show the " + String (within) + " tracks of this folder" : String ("Hide the tracks of this folder"));
        around.clear();
        for (auto f = routing::folderOf (session.doc(), trackId); f.isNotEmpty() && around.size() < 4; f = routing::folderOf (session.doc(), f))
            if (auto* e = session.doc().find (f))
                around.insert (around.begin(), look::track ((int) e->num ("colour")));
        resized();
        repaint();
    }

    void paintOverChildren (Graphics& g) override       { tracks::paintInactive (g, session, trackId, getLocalBounds().toFloat()); }

    void refreshLevels()
    {
        const auto v = volume.getValue(), p = pan.getValue();
        volume.refresh();
        pan.refresh();
        if (v != volume.getValue() || p != pan.getValue() || shownLevels != std::pair (v, p))
            repaint();
    }

    void paint (Graphics& g) override
    {
        auto* t = session.doc().find (trackId);
        if (t == nullptr)
            return;
        shownLevels = { volume.getValue(), pan.getValue() };
        const auto colour = isMaster() ? look::text : look::track ((int) t->num ("colour"));
        const bool chosen = session.selectedTracks.count (trackId) != 0;
        g.fillAll (chosen ? look::raised : look::panel);
        g.setColour (chosen ? look::lit : look::outline);
        g.drawRect (getLocalBounds(), 1);
        g.setColour (colour);
        g.fillRect (0, 0, 3, getHeight());
        paintOwner (g, session, trackId, getLocalBounds().toFloat());
        // a line for each folder that it is in runs along the top of all its strips, and begins at the folder
        auto lines = around;
        if (holds())
            lines.push_back (colour);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            const bool begins = holds() && i + 1 == lines.size();
            g.setColour (lines[i]);
            g.fillRect (begins ? 8.0f : 0.0f, 1.0f + (float) i * 3, (float) getWidth(), 2.0f);
        }

        g.setFont (look::tech (8.5f));
        g.setColour (look::dim);
        const auto heading = [&] (const Component& c, const String& text) { if (c.isVisible()) g.drawText (text, c.getX(), c.getY() - 13, c.getWidth(), 12, Justification::left); };
        heading (inserts, sync.isVisible() ? "INS" : "INSERTS");
        heading (sends, "SENDS");
        heading (routing, ! session.view.mixGroup || isMaster() ? "OUTPUT" : session.view.mixOutput ? "VCA GROUP, OUT" : "VCA GROUP");
        g.setColour (look::text);
        g.setFont (look::mono (9.5f));
        if (pan.isVisible())
            g.drawText (panText (pan.getValue()), 0, pan.getBottom() - 2, getWidth(), 13, Justification::centred);
        paintScale (g);
        g.setColour (look::text);
        g.setFont (look::mono (9.5f));
        if (volume.isVisible())
            g.drawText (volumeText (volume.getValue()), volume.getX(), volume.getBottom(), volume.getWidth(), 14, Justification::centred);
        if (kind == "remote")
        {
            const auto state = session.remoteState (trackId);
            g.setColour (state.streaming ? look::good : look::dim);
            g.setFont (look::font (9));
            const auto text = isSending() ? (state.listeners.isEmpty() ? String ("NOBODY LISTENS") : "HEARD BY " + state.listeners.joinIntoString (", ").toUpperCase())
                                          : state.streaming ? "LIVE  " + delayText (state) : String ("NOT PLAYING");
            g.drawFittedText (text, isSending() ? Rectangle<int> (6, route.getBottom() + 6, getWidth() - 12, 24) : remoteText, Justification::centred, 2);
        }

        auto name = getLocalBounds().removeFromBottom (24).withTrimmedLeft (3);
        g.setColour (look::outline);
        g.fillRect (name.removeFromTop (1));
        name.reduce (6, 0);
        if (holds())
            name.removeFromLeft (17);
        if (number > 0)
        {
            g.setColour (look::dim);
            g.setFont (look::thin (number > 99 ? 9.0f : 11.0f));
            g.drawText (String (number).paddedLeft ('0', 2), name.removeFromLeft (19), Justification::centredLeft, false);
        }
        g.setColour (look::text);
        g.setFont (look::font (11));
        g.drawFittedText (isMaster() ? String ("MASTER") : t->str ("name"), name, isMaster() ? Justification::centred : Justification::centredLeft, 1);
    }

    int number = 0;                         ///< the same as beside the timeline

    void mouseDown (const MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu() || session.selectedTracks.count (trackId) == 0)
            session.selectTrack (trackId, e.mods);
        if (e.mods.isPopupMenu() && ! isMaster())
            tracks::showMenu (session, trackId);
    }
    void mouseDoubleClick (const MouseEvent& e) override        { if (e.y > getHeight() - 24) tracks::rename (session, trackId); }

    void resized() override
    {
        auto& v = session.view;
        auto r = getLocalBounds().reduced (8, 0);
        r.removeFromTop (5);
        const auto part = [&] (Component& c, bool shown, int height)
        {
            if (! shown)
                return;
            auto head = r.removeFromTop (14);
            if (&c == &inserts)
                sync.setBounds (head.removeFromRight (46).withHeight (15));
            c.setBounds (r.removeFromTop (height));
            r.removeFromTop (6);
        };
        if (! v.mixInserts)
            sync.setBounds (r.removeFromTop (18).removeFromRight (46));
        part (inserts, v.mixInserts, lines ("insert") * SlotGrid::slotHeight);
        if (padsButton.isVisible())
        {
            // in place of the first slot. Its effects follow below
            auto slots = inserts.getBounds();
            padsButton.setBounds (slots.removeFromTop (SlotGrid::slotHeight).withTrimmedBottom (2));
            inserts.setBounds (slots);
        }
        part (sends, v.mixSends, lines ("send") * SlotGrid::slotHeight);
        if (v.mixInput)
            input.setBounds (r.removeFromTop (inputHeight).withTrimmedBottom (4));
        part (routing, v.mixOutput || v.mixGroup, RoutingSlots::heightFor (v.mixOutput, v.mixGroup) + (v.mixOutput && RoutingSlots::hasTwo (session, trackId) ? twoOutputs : 0));
        if (v.mixDelay)
            delay.setBounds (r.removeFromTop (16).withTrimmedBottom (2));
        const auto knob = r.removeFromTop (44);
        pan.setBounds (knob.withSizeKeepingCentre (44, 44));
        phase.setBounds (knob.getX(), knob.getY() + 1, 17, 17);
        r.removeFromTop (16);
        auto buttons = r.removeFromTop (20);
        route.setBounds (buttons);
        std::vector<Component*> row;
        for (auto* c : std::initializer_list<Component*> { &mute, &soloButton, &arm, &monitor, &listen })
            if (c->isVisible())
                row.push_back (c);
        const auto gap = row.size() > 4 ? 2 : 4;
        remoteText = {};
        if (kind == "remote" && row.size() == 3)
            remoteText = Rectangle<int> (4, buttons.getBottom() + 1, getWidth() - 8, 12);
        for (size_t i = 0; i < row.size(); ++i)
        {
            const auto left = (int) (row.size() - i);
            row[i]->setBounds (buttons.removeFromLeft ((buttons.getWidth() - gap * (left - 1)) / left));
            buttons.removeFromLeft (gap);
        }
        r.removeFromBottom (24);
        open.setBounds (6, getHeight() - 21, 20, 18);
        if (v.mixComments)
            comment.setBounds (r.removeFromBottom (40));
        r.removeFromBottom (16);
        r.removeFromTop (kind == "remote" ? 14 : 12);
        const auto level = r.removeFromRight (meter.widthFor (8));
        volume.setBounds (r.withTrimmedRight (scaleWidth));
        meter.setBounds (level.withTop (roundToInt (yOfLevel (6))).withBottom (roundToInt (yOfLevel (-60))));
        peak.setBounds (Rectangle<int> (volume.getRight() - 4, volume.getBottom(), getWidth() - volume.getRight(), 14));
    }

    /** The parts of the strip from top to bottom. The fader lasts from +6 to -60 dB. */
    struct Section { const char* name; float top, bottom; };
    std::vector<Section> sections() const
    {
        std::vector<Section> out;
        const auto add = [&] (const char* name, const Component& c)
        {
            if (c.isVisible() && ! c.getBounds().isEmpty())
                out.push_back ({ name, (float) c.getY(), (float) c.getBottom() });
        };
        add ("inserts", inserts);
        add ("sends", sends);
        add ("input", input);
        add ("routing", routing);
        add ("delay", delay);
        add ("pan", pan);
        add ("buttons", route.isVisible() ? (const Component&) route : mute);
        out.push_back ({ "fader", yOfLevel (6), yOfLevel (-60) });
        add ("comment", comment);
        out.push_back ({ "name", (float) getHeight() - 24, (float) getHeight() });
        return out;
    }

    static constexpr int inputHeight = 22;
    static constexpr int stripWidth = 112, scaleWidth = 22, twoOutputs = RoutingSlots::slotHeight + 4;

    /** Where a level stands beside the fader and the meter. */
    float yOfLevel (double db) const        { return (float) volume.getY() + volume.getPositionOfValue (db); }

    /** Left of the fader what it does in dB, left of the meter what is measured in dBFS. Where there is little room, only the numbers that matter most. */
    void paintScale (Graphics& g) const
    {
        const auto scale = [&g] (std::initializer_list<int> all, int mostImportant, float right, auto&& yOf)
        {
            g.setFont (look::mono (8.0f));
            std::vector<float> taken;
            for (auto db : all)
            {
                const auto y = (float) yOf (db);
                if (std::any_of (taken.begin(), taken.end(), [&] (float other) { return std::abs (other - y) < 9; }))
                    continue;
                taken.push_back (y);
                g.setColour (db == mostImportant ? look::text : look::dim);
                g.fillRect (right - 3, y - 0.5f, 3.0f, 1.0f);
                g.drawText (db > 0 ? "+" + String (db) : String (db), Rectangle<float> (right - 24, y - 6, 20, 12), Justification::centredRight, false);
            }
        };
        if (volume.isVisible())
            scale ({ 0, 6, -60, -12, -24, -6, -36 }, 0, (float) volume.getX() + 20, [this] (int db) { return yOfLevel (db); });
        scale ({ 0, -60, -12, -24, -6, -40, -3, -18, -9, -30, -50 }, 0, (float) meter.getX() - 1, [this] (int db) { return (float) meter.getY() + meter.yOf (db); });
        g.setColour (look::dim);
        g.setFont (look::tech (7.5f));
        g.drawText ("dBFS", Rectangle<int> (meter.getRight() - 40, meter.getY() - 11, 40, 10), Justification::centredRight, false);
    }
    int lines (const char* what) const      { return SlotGrid::rowsFor ((int) session.doc().childrenOfType (trackId, what).size()); }
    /** How much higher than the others this strip is, because of more than ten effects or sends. */
    static int extraOf (const Session& s, const String& id)
    {
        const auto more = [&] (const char* what) { return SlotGrid::rowsFor ((int) s.doc().childrenOfType (id, what).size()) - SlotGrid::single; };
        return SlotGrid::slotHeight * ((s.view.mixInserts ? more ("insert") : 0) + (s.view.mixSends && id != Document::masterId ? more ("send") : 0)) + (s.view.mixOutput && RoutingSlots::hasTwo (s, id) ? twoOutputs : 0);
    }
    /** Everything in a strip with a short fader. */
    static int heightOfParts (const ViewState& v)
    {
        return (v.mixInserts ? 20 + SlotGrid::single * SlotGrid::slotHeight : 18) + (v.mixSends ? 20 + SlotGrid::single * SlotGrid::slotHeight : 0)
             + (v.mixOutput || v.mixGroup ? 20 + RoutingSlots::heightFor (v.mixOutput, v.mixGroup) : 0) + (v.mixComments ? 40 : 0) + (v.mixDelay ? 16 : 0) + (v.mixInput ? inputHeight : 0) + 190;
    }

    const String trackId;

private:
    Session& session;
    std::pair<double, double> shownLevels;
    const String kind;
    InsertSlots inserts;
    SendSlots sends;
    RoutingSlots routing;
    CommentBox comment;
    ArmButton arm;
    MonitorButton monitor;
    look::Button input { {}, look::text, "What this track records from" };
    ListenButton listen;
    RouteButton route;
    TrackSlider pan, volume;
    TrackMeter meter;
    SyncButton sync;
    DelayText delay;
    PeakText peak;
    look::Button mute { "M", look::red, "Mute, for everybody" }, soloButton { "S", look::warn, "Solo, only for you" };
    PhaseButton phase;
    look::Button padsButton { "PADS", look::lit, "The pads of this NeuroRack: their sounds, instruments, outputs" };
    FoldButton open;
    Rectangle<int> remoteText;
    std::vector<Colour> around;             ///< the folders that this strip is in, the outer one first
};

Mixer::Mixer (Session& s) : session (s)
{
    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, true);
    viewport.onScroll = [this]
    {
        masterContent.setTopLeftPosition (0, content.getY());
        if (! placing)
            tellPlace();
    };
    addAndMakeVisible (viewport);
    view.onClick = [this] { showViewPanel (session, view, true); };
    dock.onClick = [this] { if (onDock) onDock(); };
    close.onClick = [this] { if (onClose) onClose(); };
    for (auto* c : { &view, &dock, &close })
    {
        addAndMakeVisible (c);
        keepDuringMapping (*c);
    }
    master = std::make_unique<Strip> (session, Document::masterId);
    addAndMakeVisible (masterPlace);
    masterPlace.addAndMakeVisible (masterContent);
    masterContent.addAndMakeVisible (*master);
    for (auto* c : { &masterPlace, &masterContent })
        c->setInterceptsMouseClicks (false, true);
    session.addChangeListener (this);
    setDocked (false);
}

void Mixer::setDocked (bool on)
{
    docked = on;
    // inside the Edit window, its own overlay covers this as well
    map.reset (on ? nullptr : new MapOverlay (session, *this));
    dock.setButtonText (on ? "WINDOW" : "DOCK");
    dock.setTooltip (on ? "Its own window. Dragging the row to the left of this out does the same" : "Back to the bottom of the Edit window");
    close.setVisible (on);
    refresh();
}

void Mixer::mouseMove (const MouseEvent& e)
{
    setMouseCursor (docked && e.y < 5 ? MouseCursor::UpDownResizeCursor : e.y < topHeight + 4 ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor);
}

void Mixer::mouseDown (const MouseEvent& e)
{
    held = docked && e.y < 5 ? Held::edge : e.y < topHeight + 4 ? Held::row : Held::nothing;
    pulled = false;
    grip = e.getPosition();
    lastY = e.getScreenY();
}

void Mixer::mouseDrag (const MouseEvent& e)
{
    if (held == Held::edge && onStretch)
    {
        const auto by = lastY - e.getScreenY();
        lastY = e.getScreenY();
        onStretch (by);
    }
    // it holds on a little before it comes off
    else if (held == Held::row && onPull && (pulled || e.getDistanceFromDragStart() > (docked ? 24 : 3)))
    {
        pulled = true;
        onPull (e.getScreenPosition(), grip);
    }
}

void Mixer::mouseUp (const MouseEvent& e)
{
    if (std::exchange (pulled, false) && onDrop)
        onDrop (e.getScreenPosition());
    held = Held::nothing;
}

Mixer::~Mixer()     { map.reset(); session.removeChangeListener (this); }

int Mixer::heightFor (const ViewState& v)
{
    constexpr int part = 20 + SlotGrid::single * SlotGrid::slotHeight;
    return 450 + (v.mixInserts ? 0 : -part) + (v.mixSends ? part : 0) + (v.mixOutput || v.mixGroup ? 20 + RoutingSlots::heightFor (v.mixOutput, v.mixGroup) : 0) + (v.mixComments ? 40 : 0) + (v.mixDelay ? 16 : 0) + topHeight;
}

int Mixer::lowestFor (const ViewState& v)      { return Strip::heightOfParts (v) + 10 + topHeight + 16 + 10; }

int Mixer::extraFor (const Session& s)
{
    auto extra = Strip::extraOf (s, Document::masterId);
    for (auto& t : s.shownTracks())
        extra = jmax (extra, Strip::extraOf (s, t.track->id));
    return extra;
}

void Mixer::changeListenerCallback (ChangeBroadcaster*)
{
    if (std::exchange (seenPicture, session.picture()) != session.picture())
        return refresh();
    for (auto* s : strips)
        s->refreshLevels();
    master->refreshLevels();
}

void Mixer::tellPlace()
{
    const auto x = viewport.getViewPositionX();
    for (auto* s : strips)
        if (s->getRight() > x)
        {
            session.place.strip = s->trackId;
            session.place.stripOffset = x - s->getX();
            return session.placeChanged();
        }
}

/** By the part of the strip, because faders and slots are not as long for everybody: a mixer can be docked or a window. */
var Mixer::placeOf (Point<float> p) const
{
    const auto in = [&] (const Strip& s) -> var
    {
        const auto at = s.getLocalPoint (this, p);
        if (! s.getLocalBounds().toFloat().contains (at))
            return {};
        // inside of a part as a share of it, between two of them as a distance from the nearer one
        const auto distance = [&] (const Strip::Section& c) { return jmax (0.0f, c.top - at.y, at.y - c.bottom); };
        const auto all = s.sections();
        const auto& c = *std::min_element (all.begin(), all.end(), [&] (auto& a, auto& b) { return distance (a) < distance (b); });
        return message ("p", { { "in", "mix" }, { "track", s.trackId }, { "x", at.x }, { "part", c.name },
                               { "share", jlimit (0.0f, 1.0f, (at.y - c.top) / jmax (1.0f, c.bottom - c.top)) }, { "beside", at.y < c.top ? at.y - c.top : jmax (0.0f, at.y - c.bottom) } });
    };
    if (masterPlace.getBounds().toFloat().contains (p))
        return in (*master);
    if (viewport.getBounds().toFloat().contains (p))
        for (auto* s : strips)
            if (const auto v = in (*s); v.isObject())
                return v;
    return message ("p", { { "in", "mix" }, { "x", p.x }, { "top", p.y } });
}

std::optional<Point<float>> Mixer::pointFor (const var& v) const
{
    if (v["in"].toString() != "mix")
        return {};
    const auto track = v["track"].toString();
    if (track.isEmpty())
        return Point<float> (jmin ((float) getWidth(), (float) (double) v["x"]), jmin ((float) getHeight(), (float) (double) v["top"]));
    const auto on = [&] (const Strip& s, Rectangle<int> seen) -> std::optional<Point<float>>
    {
        const auto all = s.sections();
        const auto c = std::find_if (all.begin(), all.end(), [&] (auto& one) { return v["part"].toString() == one.name; });
        if (c == all.end())
            return {};
        const auto y = c->top + (c->bottom - c->top) * jlimit (0.0f, 1.0f, (float) (double) v["share"]) + jlimit (-200.0f, 200.0f, (float) (double) v["beside"]);
        const auto at = getLocalPoint (&s, Point<float> ((float) (double) v["x"], y));
        return seen.toFloat().contains (at) ? std::optional (at) : std::nullopt;
    };
    if (track == Document::masterId)
        return on (*master, masterPlace.getBounds());
    for (auto* s : strips)
        if (s->trackId == track)
            return on (*s, viewport.getBounds());
    return {};
}

void Mixer::refresh()
{
    const ScopedValueSetter<bool> guard (placing, true);
    const auto tracks = session.shownTracks();
    const bool same = std::equal (tracks.begin(), tracks.end(), strips.begin(), strips.end(), [] (auto& t, auto* s) { return t.track->id == s->trackId; });
    if (! same)
    {
        strips.clear();
        for (auto& t : tracks)
            content.addAndMakeVisible (strips.add (new Strip (session, t.track->id)));
    }
    resized();
    const auto numbers = session.trackNumbers();
    for (auto* s : strips)
    {
        const auto n = numbers.find (s->trackId);
        s->number = n != numbers.end() ? n->second : 0;
        s->refresh();
    }
    master->refresh();
    repaint();
}

void Mixer::paint (Graphics& g)
{
    g.fillAll (look::background);
    if (docked)
    {
        g.setColour (look::outline);
        g.drawHorizontalLine (0, 0, (float) getWidth());
    }
    g.setColour (look::faint);
    for (int i = 0; i < 6; ++i)
        g.fillEllipse (12.0f + (float) (i / 2) * 5, 14.0f + (float) (i % 2) * 5, 2.4f, 2.4f);
    g.setColour (look::dim);
    g.setFont (look::font (11));
    g.drawText ("MIX", 32, 8, 60, topHeight - 6, Justification::centredLeft);
    if (strips.isEmpty())
    {
        g.setColour (look::faint);
        g.setFont (look::font (13));
        g.drawText (session.doc().tracks().empty() ? "NO TRACKS YET" : "ALL TRACKS ARE HIDDEN", viewport.getBounds(), Justification::centred);
    }
}

void Mixer::resized()
{
    const ScopedValueSetter<bool> guard (placing, true);
    auto r = getLocalBounds().reduced (8);
    constexpr int gap = 6;
    auto top = r.removeFromTop (topHeight).withTrimmedBottom (6);
    if (docked)
    {
        close.setBounds (top.removeFromRight (24));
        top.removeFromRight (4);
    }
    dock.setBounds (top.removeFromRight (64));
    top.removeFromRight (4);
    view.setBounds (top.withTrimmedLeft (62).withWidth (54));

    constexpr auto width = Strip::stripWidth;
    auto right = r.removeFromRight (width + gap);
    viewport.setBounds (r);
    // the bar below always has its place, so that the strips do not change their height
    const auto visible = r.getHeight() - viewport.getScrollBarThickness(), extra = extraFor (session);
    const auto height = jmax (visible, Strip::heightOfParts (session.view) + 10 + extra);
    const bool first = content.getHeight() != height;
    content.setSize (strips.size() * (width + gap), height);
    // the faders stand in one line. A strip with more in it is higher than the others
    const auto place = [&] (Strip& s, int x)
    {
        const auto h = height - extra + Strip::extraOf (session, s.trackId);
        s.setBounds (x, height - h, width, h);
        s.resized();
    };
    for (int i = 0; i < strips.size(); ++i)
        place (*strips[i], i * (width + gap));
    masterPlace.setBounds (right.withTrimmedLeft (gap));
    masterContent.setSize (width, height);
    place (*master, 0);
    if (first)
        viewport.setViewPosition (viewport.getViewPositionX(), height);       // the faders are what one needs most
    if (std::exchange (seenPlace, session.placesCome) != session.placesCome)
        for (auto* s : strips)
            if (s->trackId == session.place.strip)
                viewport.setViewPosition (s->getX() + session.place.stripOffset, viewport.getViewPositionY());
    viewport.onScroll();
}
