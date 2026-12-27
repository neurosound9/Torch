#include "People.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

//==============================================================================
ArmButton::ArmButton (Session& s, String id)
    : session (s), trackId (std::move (id))
{
    onClick = [this]
    {
        if (! rightClick)
            return session.toggleArmed (trackId);
        // their inputs are asked for each time, as sound cards come and go
        bool known = true;
        for (auto& o : session.client().getOthers())
        {
            known = known && ! session.inputsOf (o.id).empty();
            session.askInputsOf (o.id);
        }
        if (known)
            return showMenu();
        Timer::callAfterDelay (500, [safe = SafePointer<ArmButton> (this)] { if (safe != nullptr) safe->showMenu(); });
    };
}

void addRecordModes (PopupMenu& m, Session& session, const String& track)
{
    const WeakReference<Session> weak (&session);
    auto* t = session.doc().find (track);
    const bool midi = t != nullptr && t->str ("kind") == "midi", adding = midi && session.isAdding (track);
    for (bool merge : { false, true })
        m.addItem (merge ? "Merge: what is covered moves to a playlist" : midi ? "Overdub: a new clip, the old one stays in a playlist" : "Overdub: over the old clips",
                   true, ! adding && session.isMerging (track) == merge, [weak, track, merge] { if (weak != nullptr) weak->setMerging (track, merge); });
    if (midi)
        m.addItem ("Add: the notes go into the clips that are there", true, adding, [weak, track] { if (weak != nullptr) weak->setAdding (track, ! weak->isAdding (track)); });
    m.addItem ("QuickPunch", true, session.isQuickPunch (track), [weak, track] { if (weak != nullptr) weak->setQuickPunch (track, ! weak->isQuickPunch (track)); });
}

String recordModeText (const Session& session, const String& track)
{
    auto* t = session.doc().find (track);
    return String (t != nullptr && t->str ("kind") == "midi" && session.isAdding (track) ? "ADD" : session.isMerging (track) ? "MERGE" : "OVERDUB") + (session.isQuickPunch (track) ? " QUICKPUNCH" : "");
}

void ArmButton::showMenu()
{
    const WeakReference<Session> weak (&session);
    auto* t = session.doc().find (trackId);
    if (t == nullptr)
        return;
    const bool midi = t->str ("kind") == "midi";
    PopupMenu m;
    if (auto* o = session.client().ownerOf (trackId))
    {
        m.addItem ("Let go on " + o->name + "'s sound card", [weak, id = trackId, who = o->id] { if (weak != nullptr) weak->armAt (who, id, {}, false); });
        if (session.client().amHost())
            m.addItem ("Free this track from " + o->name, [weak, id = trackId] { if (weak != nullptr) weak->freeTrack (id); });
        return m.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
    }
    m.addSectionHeader ("HOW THIS TRACK RECORDS");
    m.addItem ("As the main record button", true, ! session.hasOwnRecordMode (trackId), [weak, id = trackId] { if (weak != nullptr) weak->forgetRecordMode (id); });
    addRecordModes (m, session, trackId);
    m.addSectionHeader ("RECORD WITH SOMEBODY ELSE'S " + String (midi ? "KEYBOARD" : "SOUND CARD"));
    for (auto& o : session.client().getOthers())
    {
        if (o.observer)
            continue;
        PopupMenu theirs;
        for (auto& i : session.inputsOf (o.id))
            if (i.midi == midi)
                theirs.addItem (i.name, [weak, id = trackId, who = o.id, input = i.id] { if (weak != nullptr) weak->armAt (who, id, input, true); });
        if (theirs.getNumItems() == 0)
            theirs.addItem (session.inputsOf (o.id).empty() ? "No answer yet. Try again" : midi ? "No MIDI device there" : "No input there", false, false, nullptr);
        m.addSubMenu (o.name, theirs);
    }
    if (session.client().getOthers().empty())
        m.addItem ("Nobody else is here", false, false, nullptr);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
}

void ArmButton::refresh()
{
    const auto* o = session.client().ownerOf (trackId);
    owner = o != nullptr ? o->name : String();
    setToggleState (session.isArmed (trackId), dontSendNotification);
    auto* t = session.doc().find (trackId);
    show ({ session.isMerging (trackId) && ! (t != nullptr && t->str ("kind") == "midi" && session.isAdding (trackId)), session.isQuickPunch (trackId) });
    const auto now = recordModeText (session, trackId).trim();
    setTooltip (owner.isEmpty() ? "Ready to record: this track takes the next recording from your sound card." + (now.isNotEmpty() ? " Now: " + now + "." : String()) + " Right-click: how it records, and from a colleague's sound card"
                                : owner + " records on this track. Right-click to let it go");
    repaint();
}

void ArmButton::paintButton (Graphics& g, bool over, bool down)
{
    if (owner.isEmpty())
        return look::RecordButton::paintButton (g, over, down);
    const auto r = getLocalBounds().toFloat().reduced (1);
    g.setColour (look::person (owner));
    g.drawRoundedRectangle (r, 4, 1.2f);
    g.fillPath (look::signPath (sign, getLocalBounds().toFloat().withSizeKeepingCentre ((float) getWidth(), 12.0f)));
}

//==============================================================================
MonitorButton::MonitorButton (Session& s, String id) : look::Button ("I", look::green), session (s), trackId (std::move (id))
{
    onClick = [this]
    {
        auto* t = session.doc().find (trackId);
        if (! rightClick || t == nullptr || t->str ("kind") != "midi")
            return session.toggleMonitored (trackId);
        PopupMenu m;
        m.addItem ("Stream MIDI to others", true, session.isStreaming (trackId), [weak = WeakReference<Session> (&session), id = trackId] { if (weak != nullptr) weak->toggleStreaming (id); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this));
    };
}

/** A dot in the corner: orange if my notes go out, or in the colour of somebody whose notes come in. */
void MonitorButton::paintButton (Graphics& g, bool over, bool down)
{
    look::Button::paintButton (g, over, down);
    const auto from = session.streamersOf (trackId);
    if (! session.isStreaming (trackId) && from.isEmpty())
        return;
    const auto dot = getLocalBounds().toFloat().removeFromRight (8).removeFromTop (8);
    g.setColour (look::background);
    g.fillEllipse (dot);
    g.setColour (session.isStreaming (trackId) ? look::orange : look::person (from[0]));
    g.fillEllipse (dot.reduced (1.2f));
}

void MonitorButton::refresh()
{
    auto* t = session.doc().find (trackId);
    setToggleState (session.isMonitored (trackId), dontSendNotification);
    const auto from = session.streamersOf (trackId);
    if (const int state = (session.isStreaming (trackId) ? 1 : 0) + 2 * from.size(); std::exchange (shown, state) != state)
        repaint();
    setTooltip (t != nullptr && t->str ("kind") == "midi" ? "Input monitoring: notes from your keyboard go through this track, to its instrument and to its MIDI output.\nRight-click: stream MIDI to others, who then hear what you play through the plugins on their own computers"
                                                              + (session.isStreaming (trackId) ? String ("\nThe others hear you now") : String()) + (from.isEmpty() ? String() : "\n" + from.joinIntoString (", ") + " plays here live")
                                                          : "Input monitoring: you hear your sound card's input through this track and its plugins, also without recording");
}

//==============================================================================
ListenButton::ListenButton (Session& s, String id) : look::Button ({}, look::green), session (s), trackId (std::move (id))
{
    onClick = [this]
    {
        if (remote)         session.toggleRemote (trackId);
        else if (! mine)    session.toggleListening (trackId);
    };
}

bool ListenButton::refresh()
{
    if (const auto r = session.remoteState (trackId); r.owner.isNotEmpty())
    {
        remote = ! r.mine;
        setVisible (remote);
        setToggleState (session.hearsRemote (trackId), dontSendNotification);
        setTooltip ("Hear what " + r.owner + " plays live. Switched off, nothing is sent to you");
        return remote;
    }
    const auto listeners = session.listenersOf (trackId);
    const auto* o = session.client().ownerOf (trackId);
    mine = ! listeners.isEmpty();
    setVisible (mine || o != nullptr);
    setToggleState (mine || session.isListening (trackId), dontSendNotification);
    look::tellsMore (*this, mine);
    setTooltip (mine ? listeners.joinIntoString (", ") + (listeners.size() == 1 ? " hears" : " hear") + " what you play into this track"
                     : o != nullptr ? "Hear what " + o->name + " plays into this track while they play, a little late. What is recorded lies exactly in its place" : String());
    repaint();
    return isVisible();
}

void ListenButton::paintButton (Graphics& g, bool over, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, {}, over, down);
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (14, 12);
    g.setColour (getToggleState() ? look::background : look::text);
    Path band;
    band.addCentredArc (r.getCentreX(), r.getY() + 7, 5.5f, 6.0f, 0, -MathConstants<float>::halfPi, MathConstants<float>::halfPi, true);
    g.strokePath (band, PathStrokeType (1.6f));
    for (auto x : { r.getX() + 0.2f, r.getRight() - 4.2f })
        g.fillRoundedRectangle (x, r.getY() + 6, 4, 6, 1.4f);
}

void paintOwner (Graphics& g, const Session& s, const String& track, Rectangle<float> r)
{
    const auto* o = const_cast<Session&> (s).client().ownerOf (track);
    if (o == nullptr)
        return;
    const auto colour = look::person (o->name);
    g.setColour (colour);
    g.drawRoundedRectangle (r.reduced (0.8f), 6, 1.6f);
    const auto font = look::font (9);
    const auto text = o->recording.contains (track) ? o->name + " REC" : o->name;
    const auto width = jmin (r.getWidth() - 12, 10.0f + GlyphArrangement::getStringWidth (font, text));
    const auto tag = Rectangle<float> (r.getRight() - width - 6, r.getY(), width, 12);
    g.setColour (o->recording.contains (track) ? look::red : colour);
    g.fillRoundedRectangle (tag, 3);
    g.setColour (look::background);
    g.setFont (font);
    g.drawText (text, tag, Justification::centred);
}

//==============================================================================
Pointers::Pointers (Session& s, Find f, Describe d) : session (s), find (std::move (f)), describe (std::move (d))
{
    setInterceptsMouseClicks (false, false);
    startTimerHz (60);
}

Rectangle<int> Pointers::Shown::area() const
{
    return pointerArea (name, at).getSmallestIntegerContainer();
}

void Pointers::timerCallback()
{
    if (auto* p = getParentComponent())
    {
        if (getBounds() != p->getLocalBounds())
            setBounds (p->getLocalBounds());
        // mine, for the others
        if (++ticks % 2 == 0 && ! session.client().getOthers().empty())
        {
            const auto at = p->getLocalPoint (nullptr, touch::place());
            const auto what = p->isMouseOver (true) && p->getLocalBounds().toFloat().contains (at) ? describe (at) : var();
            if (what.isObject())            session.pointAt (what);
            else if (wasHere)               session.pointAt ({});
            wasHere = what.isObject();
        }
    }

    for (auto i = shown.begin(); i != shown.end();)
    {
        if (session.pointers.count (i->first) != 0) { ++i; continue; }
        repaint (i->second.area());
        i = shown.erase (i);
    }
    for (auto& [id, pointer] : session.pointers)
    {
        const auto* person = session.client().personCalled (id);
        const auto to = pointer.where.isObject() && person != nullptr ? find (pointer.where) : std::nullopt;
        auto& s = shown[id];
        if (! to)
        {
            if (std::exchange (s.visible, false))
                repaint (s.area());
            continue;
        }
        const auto before = s.area();
        s.name = person->name;
        // glides, as there are fewer messages than pictures
        const auto next = s.visible && s.at.getDistanceFrom (*to) < 600 ? s.at + (*to - s.at) * 0.4f : *to;
        const bool moved = ! s.visible || next.getDistanceFrom (s.at) > 0.1f;
        s.at = next;
        s.visible = true;
        if (moved)
        {
            repaint (before);
            repaint (s.area());
        }
    }
}

void Pointers::paint (Graphics& g)
{
    for (auto& [id, s] : shown)
        if (s.visible)
            paintPointer (g, s.name, s.at);
}

Rectangle<float> pointerArea (const String& name, Point<float> at)
{
    return { at.x - 2, at.y - 2, 34 + GlyphArrangement::getStringWidth (look::font (10), name), 36 };
}

void paintPointer (Graphics& g, const String& name, Point<float> at)
{
    const auto colour = look::person (name);
    Path arrow;
    arrow.startNewSubPath (0, 0);
    for (auto p : { Point<float> (0, 15), { 3.8f, 11.6f }, { 6.4f, 17.2f }, { 8.8f, 16.1f }, { 6.3f, 10.6f }, { 11.2f, 10.4f } })
        arrow.lineTo (p);
    arrow.closeSubPath();
    arrow.applyTransform (AffineTransform::translation (at.x, at.y));
    g.setColour (colour);
    g.fillPath (arrow);
    g.setColour (look::background);
    g.strokePath (arrow, PathStrokeType (1));
    const Rectangle<float> tag (at.x + 11, at.y + 15, 12 + GlyphArrangement::getStringWidth (look::font (10), name), 16);
    g.setColour (colour);
    g.fillRoundedRectangle (tag, 4);
    g.setColour (look::background);
    g.setFont (look::font (10));
    g.drawText (name, tag, Justification::centred);
}

//==============================================================================
Wink::Wink (const String& from) : colour (look::person (from)), since (Time::getMillisecondCounterHiRes())
{
    if (! Process::isForegroundProcess())
        return;
    setInterceptsMouseClicks (false, false);
    setAlwaysOnTop (true);
    setSize (roundToInt (GlyphArrangement::getStringWidth (look::font (11), word)) + 10, 18);
    follow();
    addToDesktop (ComponentPeer::windowIsTemporary | ComponentPeer::windowIgnoresMouseClicks | ComponentPeer::windowIgnoresKeyPresses);
    setVisible (true);
    startTimerHz (60);
}

void Wink::follow()         { setTopLeftPosition (touch::place().roundToInt() + Point<int> (16, 4)); }

void Wink::timerCallback()
{
    if (Time::getMillisecondCounterHiRes() - since < 500)
        return follow();
    stopTimer();
    setVisible (false);
    removeFromDesktop();
}

void Wink::paint (Graphics& g)
{
    // readable on everything: with a dark edge
    GlyphArrangement glyphs;
    glyphs.addFittedText (look::font (11), word, 0, 0, (float) getWidth(), (float) getHeight(), Justification::centred, 1);
    Path p;
    glyphs.createPath (p);
    g.setColour (look::background);
    g.strokePath (p, PathStrokeType (3.0f, PathStrokeType::curved));
    g.setColour (colour);
    g.fillPath (p);
}

//==============================================================================
bool Veil::hitTest (int x, int y)
{
    for (auto* c : free)
        if (c->isVisible() && getLocalArea (c, c->getLocalBounds()).contains (x, y))
            return false;
    // whoever listens may also hear somebody play
    auto* parent = getParentComponent();
    for (int i = parent != nullptr ? parent->getNumChildComponents() : 0; --i >= 0;)
        if (auto* c = parent->getChildComponent (i); c != this && ! c->isAlwaysOnTop() && c->isVisible() && c->getBounds().contains (x, y))
            return dynamic_cast<ListenButton*> (c->getComponentAt (Point<int> (x, y) - c->getPosition())) == nullptr;
    return true;
}

//==============================================================================
QuantiseButton::QuantiseButton (Session& s, String id) : look::Button ("Q", look::orange, "What is recorded here goes onto a grid. Right click: which one, and how much"), session (s), trackId (std::move (id))
{
    onClick = [this]
    {
        if (rightClick)
            return showMenu();
        if (auto* t = session.doc().find (trackId))
            session.perform ({ Change::set (trackId, { { "inQuantise", ! t->flag ("inQuantise") } }) });
    };
}

void QuantiseButton::refresh()
{
    if (auto* t = session.doc().find (trackId))
        setToggleState (t->flag ("inQuantise"), dontSendNotification);
}

void QuantiseButton::showMenu()
{
    auto* t = session.doc().find (trackId);
    if (t == nullptr)
        return;
    const auto set = [this] (const char* key, double value)
    {
        return [&s = session, id = trackId, key, value] { s.perform ({ Change::set (id, { { key, value }, { "inQuantise", true } }) }); };
    };
    PopupMenu m;
    m.addSectionHeader ("GRID FOR RECORDING");
    for (auto& g : midi::grids())
        m.addItem (g.name, true, std::abs (t->num ("inGrid") - g.step) < 1.0e-6, set ("inGrid", g.step));
    m.addSectionHeader ("STRENGTH");
    for (int percent : { 100, 75, 50, 25 })
        m.addItem (String (percent) + " %", true, std::abs (t->num ("inStrength") * 100 - percent) < 0.5, set ("inStrength", percent / 100.0));
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (*this));
}
