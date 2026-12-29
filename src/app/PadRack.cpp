#include "PadRack.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int padWidth = 96, padHeight = 102, gap = 6, margin = 12, overviewWidth = 26, detailWidth = 392;
constexpr int gridWidth = 4 * padWidth + 3 * gap, gridHeight = 4 * padHeight + 3 * gap;

/** The sound of a pad with the part of it that is played. The two edges can be dragged. */
class SoundView : public Component, public SettableTooltipClient
{
public:
    SoundView (Session& s) : session (s)        { setTooltip ("What the pad plays. Drag the edges to begin later or to end earlier"); }
    void show (const String& id)
    {
        insert = id;
        auto* e = session.doc().find (insert);
        const auto now = e != nullptr ? e->str ("sample") : String();
        if (now != file || shape.empty())
        {
            file = now;
            read();
        }
        repaint();
    }
    std::function<void()> onClick;
    String nothing = "DROP A SOUND HERE";

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (look::background);
        g.fillRoundedRectangle (r, 5);
        if (shape.empty())
        {
            g.setColour (look::dim);
            g.setFont (look::font (12));
            return g.drawText (file.isNotEmpty() ? String ("THE SOUND IS ON ITS WAY") : nothing, r, Justification::centred);
        }
        const auto [from, to] = part();
        const auto middle = r.getCentreY(), half = r.getHeight() / 2 - 5;
        for (int x = 0; x < getWidth(); ++x)
        {
            const auto [low, high] = shape[(size_t) jlimit (0, (int) shape.size() - 1, x * (int) shape.size() / jmax (1, getWidth()))];
            const auto at = (double) x / getWidth();
            g.setColour (at >= from && at <= to ? look::orange : look::faint);
            g.drawVerticalLine (x, middle - high * half, jmax (middle - low * half, middle - high * half + 1));
        }
        g.setColour (look::text);
        for (const auto at : { from, to })
            g.fillRect ((float) jlimit (0.0, (double) getWidth() - 2, at * getWidth() - 1), 0.0f, 2.0f, r.getHeight());
    }

    void mouseMove (const MouseEvent& e) override       { setMouseCursor (shape.empty() ? MouseCursor::PointingHandCursor : edgeAt (e.x) >= 0 ? MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor); }
    void mouseDown (const MouseEvent& e) override
    {
        edge = shape.empty() ? -1 : edgeAt (e.x);
        gesture = newId();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (edge < 0)
            return;
        const auto [from, to] = part();
        const auto at = jlimit (edge == 0 ? 0.0 : from + 0.002, edge == 0 ? to - 0.002 : 1.0, (double) e.x / jmax (1, getWidth())) * 100;
        const int knob = edge == 0 ? SamplerKnob::start : SamplerKnob::end;
        session.perform ({ Change::set (insert, { { "p" + String (knob), Effect::find (pads::sampler)->knobs[(size_t) knob].toProportion (at) } }) }, gesture);
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (e.mouseWasClicked() && edge < 0 && onClick)
            onClick();
    }

private:
    Session& session;
    String insert, file, gesture;
    std::vector<std::pair<float, float>> shape;
    int edge = -1;

    std::pair<double, double> part() const
    {
        auto* e = session.doc().find (insert);
        const auto at = [&] (int knob) { return Effect::find (pads::sampler)->knobs[(size_t) knob].toValue (e->num (("p" + String (knob)).toRawUTF8())) / 100; };
        return e != nullptr ? std::pair (at (SamplerKnob::start), at (SamplerKnob::end)) : std::pair (0.0, 1.0);
    }
    int edgeAt (int x) const
    {
        const auto [from, to] = part();
        const auto a = std::abs (x - from * getWidth()), b = std::abs (x - to * getWidth());
        return jmin (a, b) > 7 ? -1 : a < b ? 0 : 1;
    }
    void read()
    {
        shape.clear();
        auto* r = file.isNotEmpty() ? session.samplesOf (file) : nullptr;
        if (r == nullptr || r->lengthInSamples <= 0)
            return;
        constexpr int points = 400;
        for (int i = 0; i < points; ++i)
        {
            const auto from = r->lengthInSamples * i / points, to = jmax (from + 1, r->lengthInSamples * (i + 1) / points);
            Range<float> both[2];
            r->readMaxLevels (from, to - from, both, jmin (2, (int) r->numChannels));
            const auto all = r->numChannels > 1 ? both[0].getUnionWith (both[1]) : both[0];
            shape.push_back ({ jlimit (-1.0f, 1.0f, all.getStart()), jlimit (-1.0f, 1.0f, all.getEnd()) });
        }
    }
};
}

//==============================================================================
/** Everything about one pad. */
class PadRack::Detail : public Component
{
public:
    Detail (PadRack& r, String pad) : rack (r), session (r.session), padId (std::move (pad)), wave (session), inserts (session, padId), sends (session, padId), routing (session, padId),
                                      volume (session, padId, "volume", Slider::LinearHorizontal), pan (session, padId, "pan", Slider::RotaryVerticalDrag), meter (session, padId)
    {
        name.setFont (look::font (15));
        name.setEditable (false, true);
        name.setTooltip ("Double-click to rename");
        name.onTextChange = [this] { session.perform ({ Change::set (padId, { { "name", name.getText().trim() } }) }); };
        wave.onClick = [this] { rack.load (rack.chosen); };
        loadSound.onClick = [this] { rack.load (rack.chosen); };
        open.onClick = [this]
        {
            if (auto* i = pads::instrumentOf (session.doc(), padId))
                session.openPlugin (i->id);
        };
        gate.onClick = [this] { setKnob (SamplerKnob::gate, gate.getToggleState() ? 0.0 : 1.0); };
        choke.onClick = [this]
        {
            PopupMenu m;
            const int now = number ("choke");
            m.addItem ("None", true, now == 0, [this] { session.perform ({ Change::set (padId, { { "choke", 0 } }) }); });
            for (int i = 1; i <= 16; ++i)
                m.addItem ("Group " + String (i), true, now == i, [this, i] { session.perform ({ Change::set (padId, { { "choke", i } }) }); });
            m.showMenuAsync (PopupMenu::Options().withTargetComponent (choke).withDeletionCheck (*this));
        };
        key.onClick = [this]
        {
            PopupMenu m;
            for (int octave = 0; octave < 11; ++octave)
            {
                PopupMenu notes;
                for (int n = octave * 12; n < jmin (128, octave * 12 + 12); ++n)
                    notes.addItem (pads::nameOfNote (n), true, number ("padKey") == n, [this, n] { session.perform ({ Change::set (padId, { { "padKey", n } }) }); });
                m.addSubMenu (pads::nameOfNote (octave * 12) + " ...", notes);
            }
            m.showMenuAsync (PopupMenu::Options().withTargetComponent (key).withDeletionCheck (*this));
        };
        const auto& all = Effect::find (pads::sampler)->knobs;
        for (int i = 0; i < SamplerKnob::gate; ++i)
        {
            auto& k = all[(size_t) i];
            auto* knob = knobs.add (new look::LabelledKnob (k.label, look::orange, [&k] (double p) { return k.text (p); }));
            knob->slider.setRange (0, 1);
            knob->slider.setDoubleClickReturnValue (true, k.toProportion (k.initial));
            knob->slider.getProperties().set ("centred", k.low == -k.high);
            knob->slider.onDragStart = [this] { gesture = newId(); };
            knob->slider.onValueChange = [this, i, knob] { setKnob (i, knob->slider.getValue(), gesture); knob->repaint(); };
            addChildComponent (knob);
        }
        for (auto* c : std::initializer_list<Component*> { &name, &wave, &loadSound, &choke, &key, &inserts, &sends, &routing, &volume, &pan, &meter })
            addAndMakeVisible (c);
        addChildComponent (gate);
        addChildComponent (open);
        refresh();
    }

    const String& getPad() const        { return padId; }

    void refresh()
    {
        auto* t = session.doc().find (padId);
        if (t == nullptr)
            return;
        if (! name.isBeingEdited())
            name.setText (t->str ("name"), dontSendNotification);
        auto* i = pads::instrumentOf (session.doc(), padId);
        const bool sampler = i != nullptr && i->str ("effect") == pads::sampler, plugin = i != nullptr && ! sampler;
        insert = sampler ? i->id : String();
        wave.nothing = plugin ? effectName (i->str ("effect")).toUpperCase() : String ("DROP A SOUND HERE, OR CLICK");
        wave.show (insert);
        open.setVisible (plugin);
        gate.setVisible (sampler);
        for (int k = 0; k < knobs.size(); ++k)
        {
            knobs[k]->setVisible (sampler);
            if (sampler && ! knobs[k]->slider.isMouseButtonDown())
                knobs[k]->slider.setValue (i->num (("p" + String (k)).toRawUTF8()), dontSendNotification);
            knobs[k]->repaint();
        }
        gate.setToggleState (sampler && i->num (("p" + String ((int) SamplerKnob::gate)).toRawUTF8()) >= 0.5, dontSendNotification);
        choke.setButtonText (number ("choke") > 0 ? "CHOKE " + String (number ("choke")) : String ("NO CHOKE"));
        choke.setToggleState (number ("choke") > 0, dontSendNotification);
        key.setButtonText ("PLAYS " + pads::nameOfNote (number ("padKey")));
        routing.show (true, false);
        routing.refresh();
        volume.refresh();
        pan.refresh();
        inserts.repaint();
        sends.repaint();
        resized();
        repaint();
    }

    void paint (Graphics& g) override
    {
        look::drawPanel (g, getLocalBounds().toFloat(), look::panel, 6);
        g.setColour (look::dim);
        g.setFont (look::font (9));
        for (auto& [c, text] : std::initializer_list<std::pair<Component*, const char*>> { { &inserts, "INSERTS" }, { &sends, "SENDS" }, { &routing, "OUTPUT AND MIDI OUT" } })
            g.drawText (text, c->getX(), c->getY() - 13, 160, 12, Justification::centredLeft);
        g.setColour (look::text);
        g.setFont (look::font (10));
        g.drawText (volumeText (volume.getValue()) + " dB", volume.getX(), volume.getBottom() - 1, volume.getWidth(), 12, Justification::centred);
        g.drawText (panText (pan.getValue()), pan.getX() - 6, pan.getBottom() - 2, pan.getWidth() + 12, 12, Justification::centred);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        auto top = r.removeFromTop (26);
        for (auto* c : { &loadSound, &open })
            if (c->isVisible())
            {
                c->setBounds (top.removeFromRight (62).reduced (0, 2));
                top.removeFromRight (4);
            }
        name.setBounds (top);
        r.removeFromTop (4);
        wave.setBounds (r.removeFromTop (74));
        r.removeFromTop (6);
        auto grid = r.removeFromTop (152);
        for (int i = 0; i < knobs.size(); ++i)
            knobs[i]->setBounds (grid.getX() + i % 5 * (grid.getWidth() / 5), grid.getY() + i / 5 * 76, grid.getWidth() / 5, 74);
        r.removeFromTop (6);
        auto row = r.removeFromTop (22);
        choke.setBounds (row.removeFromLeft (92));
        row.removeFromLeft (6);
        key.setBounds (row.removeFromLeft (92));
        row.removeFromLeft (6);
        gate.setBounds (row.removeFromLeft (60));
        r.removeFromTop (6);
        row = r.removeFromTop (50);
        meter.setBounds (row.removeFromRight (7));
        row.removeFromRight (8);
        pan.setBounds (row.removeFromRight (40).withHeight (38));
        row.removeFromRight (14);
        volume.setBounds (row.withHeight (24).translated (0, 8));
        r.removeFromTop (20);
        const auto half = (r.getWidth() - 12) / 2;
        inserts.setBounds (r.removeFromLeft (half).withHeight (SlotGrid::single * SlotGrid::slotHeight));
        r.removeFromLeft (12);
        sends.setBounds (r.removeFromTop (3 * SlotGrid::slotHeight));
        r.removeFromTop (18);
        routing.setBounds (r.removeFromTop (RoutingSlots::slotHeight));
    }

private:
    PadRack& rack;
    Session& session;
    const String padId;
    String insert, gesture;
    Label name;
    SoundView wave;
    look::Button loadSound { "LOAD...", look::text, "Another sound for this pad. Files can also be dropped on the pads" }, open { "OPEN", look::orange, "The window of its instrument" };
    look::Button gate { "GATE", look::orange, "Lit: it sounds only as long as the note. Otherwise to its end" };
    look::Button choke { {}, look::orange, "Pads of the same group cut each other off, like an open and a closed hi-hat" };
    look::Button key { {}, look::text, "The note that its instrument and its MIDI out get, whichever pad it lies on" };
    OwnedArray<look::LabelledKnob> knobs;
    InsertSlots inserts;
    SendSlots sends;
    RoutingSlots routing;
    TrackSlider volume, pan;
    TrackMeter meter;

    int number (const char* what) const
    {
        auto* t = session.doc().find (padId);
        return t != nullptr ? roundToInt (t->num (what)) : 0;
    }
    void setKnob (int k, double value, const String& g = {})
    {
        if (insert.isNotEmpty())
            session.perform ({ Change::set (insert, { { "p" + String (k), value } }) }, g);
    }
};

//==============================================================================
PadRack::PadRack (Session& s, String id) : session (s), rackId (std::move (id))
{
    if (const auto there = pads::of (session.doc(), rackId); ! there.empty())
    {
        chosen = there.begin()->first;
        first = jlimit (0, 112, chosen / 4 * 4);
    }
    session.addChangeListener (this);
    setSize (margin * 4 + overviewWidth + gridWidth + detailWidth, margin * 2 + 480);
    changeListenerCallback (nullptr);
    startTimerHz (20);
}

PadRack::~PadRack()
{
    if (held >= 0)
        play (held, false);
    session.removeChangeListener (this);
}

void PadRack::changeListenerCallback (ChangeBroadcaster*)
{
    const auto there = pads::of (session.doc(), rackId);
    const auto pad = there.count (chosen) != 0 ? there.at (chosen)->id : String();
    if (detail != nullptr && detail->getPad() != pad)
        detail.reset();
    if (detail == nullptr && pad.isNotEmpty())
    {
        detail = std::make_unique<Detail> (*this, pad);
        addAndMakeVisible (*detail);
        resized();
    }
    if (detail != nullptr)
        detail->refresh();
    repaint();
}

/** Lights up what is played, by hand or by the song. */
void PadRack::timerCallback()
{
    const auto now = Time::getMillisecondCounterHiRes();
    bool changed = false;
    for (auto& [note, pad] : pads::of (session.doc(), rackId))
        if (session.engine().getTrackLevel (pad->id) > -50)
        {
            changed = changed || now - lit[note] > 60;
            lit[note] = now;
        }
    changed = changed || std::any_of (lit.begin(), lit.end(), [now] (auto& l) { return now - l.second < 400; });
    if (changed)
        repaint (0, 0, margin * 2 + overviewWidth + gridWidth + margin, getHeight());
}

Rectangle<int> PadRack::overviewArea() const        { return { margin, margin + 24, overviewWidth, gridHeight }; }

Rectangle<int> PadRack::padArea (int note) const
{
    const int i = note - first;
    if (! isPositiveAndBelow (i, 16))
        return {};
    return { margin * 2 + overviewWidth + i % 4 * (padWidth + gap), margin + 24 + (3 - i / 4) * (padHeight + gap), padWidth, padHeight };
}
Rectangle<int> PadRack::muteArea (int note) const   { const auto r = padArea (note); return { r.getX() + 6, r.getBottom() - 22, 22, 16 }; }
Rectangle<int> PadRack::soloArea (int note) const   { return muteArea (note).translated (26, 0); }

int PadRack::noteAt (Point<int> p) const
{
    for (int n = first; n < jmin (128, first + 16); ++n)
        if (padArea (n).contains (p))
            return n;
    return -1;
}

void PadRack::resized()
{
    if (detail != nullptr)
        detail->setBounds (margin * 3 + overviewWidth + gridWidth, margin, detailWidth, getHeight() - margin * 2);
}

void PadRack::paint (Graphics& g)
{
    g.fillAll (look::background);
    auto* rack = session.doc().find (rackId);
    if (rack == nullptr)
        return;
    const auto there = pads::of (session.doc(), rackId);
    const auto now = Time::getMillisecondCounterHiRes();
    g.setColour (look::text);
    g.setFont (look::font (13));
    g.drawText (rack->str ("name"), margin, margin - 2, 300, 20, Justification::centredLeft);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    g.drawText (String (there.size()) + (there.size() == 1 ? " PAD" : " PADS"), margin * 2 + overviewWidth, margin - 2, gridWidth, 20, Justification::centredRight);

    // all 128 of them, with a frame around the sixteen that are shown
    const auto all = overviewArea().toFloat();
    const auto w = all.getWidth() / 4, h = all.getHeight() / 32;
    const auto small = [&] (int n) { return Rectangle<float> (all.getX() + (float) (n % 4) * w, all.getBottom() - (float) (n / 4 + 1) * h, w, h).reduced (1); };
    for (int n = 0; n < 128; ++n)
    {
        const auto i = there.find (n);
        g.setColour (i != there.end() ? look::track ((int) i->second->num ("colour")) : look::panel);
        g.fillRect (small (n));
    }
    g.setColour (look::text);
    g.drawRect (Rectangle<float> (all.getX() - 2, all.getBottom() - (float) (first / 4 + 4) * h - 1, all.getWidth() + 4, h * 4 + 2), 1.5f);

    for (int n = first; n < jmin (128, first + 16); ++n)
    {
        const auto r = padArea (n).toFloat();
        const auto i = there.find (n);
        const bool full = i != there.end();
        const auto colour = full ? look::track ((int) i->second->num ("colour")) : look::outline;
        const auto l = lit.find (n);
        const auto light = held == n ? 1.0f : l != lit.end() ? jlimit (0.0f, 1.0f, 1.0f - (float) (now - l->second) / 300) : 0.0f;
        g.setColour (full ? look::panel.interpolatedWith (colour, 0.12f + 0.5f * light) : look::panelDark);
        g.fillRoundedRectangle (r, 6);
        g.setColour (n == over && carried != n ? look::green : n == chosen ? look::orange : full ? colour.withAlpha (0.8f) : look::outline);
        g.drawRoundedRectangle (r.reduced (0.75f), 6, n == chosen || n == over ? 2.0f : 1.0f);
        g.setFont (look::font (9));
        g.setColour (look::dim);
        g.drawText (pads::nameOfNote (n), r.reduced (7, 5), Justification::topRight);
        if (! full)
            continue;
        g.setColour (look::text);
        g.setFont (look::font (12));
        g.drawFittedText (i->second->str ("name"), padArea (n).reduced (7, 16).withTrimmedBottom (8), Justification::centredLeft, 2);
        const bool muted = i->second->flag ("mute"), soloed = session.solo.count (i->second->id) != 0;
        for (auto& [area, text, on, light2] : { std::tuple (muteArea (n), "M", muted, look::red), std::tuple (soloArea (n), "S", soloed, look::yellow) })
        {
            g.setColour (on ? light2 : look::background.withAlpha (0.6f));
            g.fillRoundedRectangle (area.toFloat(), 3);
            g.setColour (on ? look::textOn (light2) : look::dim);
            g.setFont (look::font (10));
            g.drawText (text, area, Justification::centred);
        }
        if (const int c = roundToInt (i->second->num ("choke")); c > 0)
        {
            g.setColour (look::dim);
            g.setFont (look::font (9));
            g.drawText ("CHOKE " + String (c), padArea (n).reduced (7, 6), Justification::bottomRight);
        }
    }

    if (detail == nullptr)
    {
        const Rectangle<int> r (margin * 3 + overviewWidth + gridWidth, margin, detailWidth, getHeight() - margin * 2);
        look::drawPanel (g, r.toFloat(), look::panel, 6);
        g.setColour (look::dim);
        g.setFont (look::font (13, false));
        g.drawFittedText ("Drop sounds on the pads, or right-click one.\n\nSeveral files at once fill the pads from there on. The rack is played by the notes of its track, by a keyboard or by a click on a pad.", r.reduced (40), Justification::centred, 8);
    }
    g.setColour (look::faint);
    g.setFont (look::font (10, false));
    g.drawText ("Drag a pad to move it, with Alt for a copy. The wheel shows other octaves.", margin * 2 + overviewWidth, margin + 24 + gridHeight + 7, gridWidth, 16, Justification::centredLeft);
}

void PadRack::showFrom (int note)
{
    first = jlimit (0, 112, note / 4 * 4);
    repaint();
}

void PadRack::choose (int note)
{
    chosen = note;
    changeListenerCallback (nullptr);
}

void PadRack::play (int note, bool on)
{
    session.engine().playNote (rackId, on ? MidiMessage::noteOn (1, note, (uint8) 100) : MidiMessage::noteOff (1, note));
    held = on ? note : -1;
    if (on)
        lit[note] = Time::getMillisecondCounterHiRes();
    repaint();
}

void PadRack::mouseDown (const MouseEvent& e)
{
    carried = over = -1;
    if (overviewArea().expanded (4).contains (e.getPosition()))
        return showFrom (jlimit (0, 127, (overviewArea().getBottom() - e.y) * 128 / overviewArea().getHeight() / 4 * 4 - 4));
    const int note = noteAt (e.getPosition());
    if (note < 0)
        return;
    const auto there = pads::of (session.doc(), rackId);
    const auto pad = there.find (note);
    if (e.mods.isPopupMenu())
    {
        choose (note);
        return showMenu (note);
    }
    if (pad != there.end() && muteArea (note).contains (e.getPosition()))
        return session.toggleMute (pad->second->id);
    if (pad != there.end() && soloArea (note).contains (e.getPosition()))
        return session.toggleSolo (pad->second->id);
    choose (note);
    if (pad != there.end())
        play (note, true);
}

void PadRack::mouseDrag (const MouseEvent& e)
{
    if (overviewArea().expanded (4).contains (e.getMouseDownPosition()))
        return showFrom (jlimit (0, 127, (overviewArea().getBottom() - e.y) * 128 / overviewArea().getHeight() / 4 * 4 - 4));
    if (held < 0 && carried < 0)
        return;
    if (carried < 0 && e.getDistanceFromDragStart() > 8)
    {
        carried = held;
        play (held, false);
    }
    if (carried >= 0 && std::exchange (over, noteAt (e.getPosition())) != over)
        repaint();
}

void PadRack::mouseUp (const MouseEvent& e)
{
    if (held >= 0)
        play (held, false);
    const int from = std::exchange (carried, -1), to = std::exchange (over, -1);
    repaint();
    if (from < 0 || to < 0 || from == to || session.mayNot())
        return;
    const auto there = pads::of (session.doc(), rackId);
    if (const auto i = there.find (from); i != there.end())
    {
        session.perform (e.mods.isAltDown() ? edits::copyPad (session.doc(), i->second->id, to) : edits::movePad (session.doc(), i->second->id, to));
        choose (to);
    }
}

void PadRack::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (e.x < margin * 2 + overviewWidth + gridWidth && std::abs (w.deltaY) > 0.001f)
        showFrom (first + (w.deltaY > 0 ? 4 : -4));
}

void PadRack::showMenu (int note)
{
    const auto there = pads::of (session.doc(), rackId);
    const auto id = there.count (note) != 0 ? there.at (note)->id : String();
    PopupMenu m;
    m.addSectionHeader (pads::nameOfNote (note));
    m.addItem ("Load a sound...", [this, note] { load (note); });
    PopupMenu instruments;
    std::map<String, PopupMenu, std::less<>> makers;
    for (auto& p : session.library().all())
        if (p.ref.instrument)
            makers[p.maker.isEmpty() ? String ("Other") : p.maker].addItem (p.ref.name, [this, note, ref = p.ref]
            {
                if (session.mayNot())
                    return;
                auto scratch = session.doc();
                Changes all;
                String pad, insert;
                const auto now = pads::of (scratch, rackId);
                if (now.count (note) != 0)
                    pad = now.at (note)->id;
                else
                {
                    all = edits::addPad (scratch, rackId, note, ref.name, &pad);
                    scratch.apply ({ "scratch", {}, all });
                }
                const auto add = edits::addInsert (scratch, pad, ref.toString(), &insert);
                all.insert (all.end(), add.begin(), add.end());
                session.perform (all);
                choose (note);
                session.openPlugin (insert);
            });
    for (auto& [maker, menu] : makers)
        instruments.addSubMenu (maker, menu);
    m.addSubMenu ("Instrument", instruments, ! makers.empty());
    if (id.isNotEmpty())
    {
        m.addSeparator();
        m.addItem ("Rename...", [this, id] { tracks::rename (session, id); });
        PopupMenu colours;
        tracks::addColoursTo (colours, session, { id });
        m.addSubMenu ("Colour", colours);
        m.addItem ("Copy to the next free pad", [this, id, note]
        {
            if (const int to = pads::freeNote (session.doc(), rackId, note + 1); to >= 0)
            {
                session.perform (edits::copyPad (session.doc(), id, to));
                choose (to);
            }
        });
        m.addItem ("Remove this pad", [this, id] { session.perform (edits::deleteTracks (session.doc(), { id })); });
    }
    m.showMenuAsync (PopupMenu::Options().withDeletionCheck (*this));
}

void PadRack::load (int note)
{
    const File last (session.preference ("padFolder"));
    chooser = std::make_unique<FileChooser> ("Sounds for the pads", last.isDirectory() ? last : File::getSpecialLocation (File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems, [this, note] (const FileChooser& c)
    {
        if (const auto files = c.getResults(); ! files.isEmpty())
        {
            session.setPreference ("padFolder", files.getFirst().getParentDirectory().getFullPathName());
            addSounds (files, note);
        }
    });
}

void PadRack::addSounds (const Array<File>& files, int note)
{
    session.soundsToPads (rackId, note, files);
    choose (note);
}

bool PadRack::isInterestedInFileDrag (const StringArray& files)
{
    return std::any_of (files.begin(), files.end(), [] (auto& f) { return Session::isSound (File (f)); });
}

void PadRack::fileDragMove (const StringArray&, int x, int y)
{
    const Point<int> p (x, y);
    if (const int now = detail != nullptr && detail->getBounds().contains (p) ? chosen : noteAt (p); std::exchange (over, now) != now)
        repaint();
}

void PadRack::fileDragExit (const StringArray&)     { over = -1; repaint(); }

void PadRack::filesDropped (const StringArray& files, int x, int y)
{
    fileDragMove (files, x, y);
    const int note = std::exchange (over, -1);
    Array<File> sounds;
    for (auto& f : files)
        if (Session::isSound (File (f)))
            sounds.add (File (f));
    repaint();
    if (note >= 0)
        addSounds (sounds, note);
}
