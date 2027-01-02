#include "PadRack.h"
#include "../core/Pads.h"
#include "../core/Routing.h"
#include "../core/Slices.h"
#include "../net/RackFile.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int gap = 6, margin = 12, overviewWidth = 26, detailWidth = 392, browserWidth = 226, lowestEditor = 126, lowestTop = 452, layersHeight = 24;
constexpr int gridLeft = margin * 3 + browserWidth + overviewWidth;

constexpr std::pair<const char*, double> repeats[] { { "1/4", 1.0 }, { "1/8", 0.5 }, { "1/8 T", 1.0 / 3 }, { "1/16", 0.25 }, { "1/16 T", 1.0 / 6 }, { "1/32", 0.125 }, { "1/32 T", 1.0 / 12 } };

String knobKey (int k)          { return "p" + String (k); }

}

//==============================================================================
/** Everything about one pad. */
class PadRack::Detail : public Component
{
public:
    Detail (PadRack& r, String pad) : rack (r), session (r.session), padId (std::move (pad)), inserts (session, padId), sends (session, padId), routing (session, padId),
                                      volume (session, padId, "volume", Slider::LinearHorizontal), pan (session, padId, "pan", Slider::RotaryVerticalDrag), meter (session, padId)
    {
        name.setFont (look::font (15));
        name.setEditable (false, true);
        name.setTooltip ("Double-click to rename");
        name.onTextChange = [this] { session.perform ({ Change::set (padId, { { "name", name.getText().trim() } }) }); };
        loadSound.onClick = [this] { rack.load (rack.chosen, insert.isNotEmpty() ? How::layer : How::pads); };
        before.onClick = [this] { rack.nextSound (-1); };
        after.onClick = [this] { rack.nextSound (1); };
        mono.onClick = [this] { setKnob (SamplerKnob::mono, mono.getToggleState() ? 0.0 : 1.0); };
        open.onClick = [this]
        {
            auto* host = pads::hostOf (session.doc(), padId);
            if (auto* i = pads::instrumentOf (session.doc(), host != nullptr ? host->id : padId))
                session.openPlugin (i->id);
        };
        gate.onClick = [this] { setKnob (SamplerKnob::gate, gate.getToggleState() ? 0.0 : 1.0); };
        choke.onClick = [this]
        {
            PopupMenu m;
            const int now = number ("choke");
            rack.addChokeTo (m, rack.meant (rack.chosen), now);
            m.showMenuAsync (PopupMenu::Options().withTargetComponent (choke).withDeletionCheck (*this));
        };
        repeat.onClick = [this] { set ({ { "repeat", ! repeat.getToggleState() } }); };
        step.onClick = [this]
        {
            PopupMenu m;
            for (auto& [text, beats] : repeats)
                m.addItem (text, true, std::abs (beats - stepNow()) < 0.001, [this, b = beats] { set ({ { "repeat", true }, { "repeatStep", b } }); });
            m.showMenuAsync (PopupMenu::Options().withTargetComponent (step).withDeletionCheck (*this));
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
        for (const int i : shownKnobs)
        {
            auto& k = all[(size_t) i];
            auto* knob = knobs.add (new look::LabelledKnob (k.label, look::lit, [&k] (double p) { return k.text (p); }));
            knob->slider.setRange (0, 1);
            knob->slider.setDoubleClickReturnValue (true, k.toProportion (k.initial));
            knob->slider.getProperties().set ("centred", k.low == -k.high);
            knob->slider.onDragStart = [this] { gesture = newId(); };
            knob->slider.onDragEnd = [this, i] { session.letGo (target (i)); };
            knob->slider.onValueChange = [this, i, knob]
            {
                // one that has a line in Edit is moved like a fader: it writes while the line is armed
                if (const auto t = target (i); rack.layer == 0 && knob->slider.isMouseButtonDown() && session.isAutomated (t))
                    session.touch (t, knob->slider.getValue());
                else
                    setKnob (i, knob->slider.getValue(), gesture);
                knob->repaint();
            };
            addChildComponent (knob);
        }
        for (auto* c : std::initializer_list<Component*> { &name, &loadSound, &choke, &repeat, &step, &key, &inserts, &sends, &routing, &volume, &pan, &meter })
            addAndMakeVisible (c);
        for (auto* c : std::initializer_list<Component*> { &gate, &mono, &open, &before, &after })
            addChildComponent (c);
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
        auto* host = pads::hostOf (session.doc(), padId);
        rack.editor.show (rack.layerId(), insert, rack.layer, host != nullptr ? "PLAYS THE INSTRUMENT OF " + pads::nameOfNote (pads::noteOf (*host)) + "  " + host->str ("name").toUpperCase()
                                                            : plugin ? effectName (i->str ("effect")).toUpperCase() : String ("DROP A SOUND HERE, OR CLICK"));
        rack.editor.onLoad = plugin || host != nullptr ? std::function<void()>() : [this] { rack.load (rack.chosen); };
        linked = host != nullptr;
        open.setVisible (plugin || host != nullptr);
        for (auto* c : std::initializer_list<Component*> { &gate, &mono, &before, &after })
            c->setVisible (sampler);
        for (auto* c : std::initializer_list<Component*> { &inserts, &sends, &routing, &volume, &pan, &meter })
            c->setVisible (host == nullptr);
        loadSound.setVisible (host == nullptr);
        refreshKnobs();
        mono.setToggleState (sampler && i->num (knobKey (SamplerKnob::mono).toRawUTF8()) >= 0.5, dontSendNotification);
        gate.setToggleState (sampler && i->num (("p" + String ((int) SamplerKnob::gate)).toRawUTF8()) >= 0.5, dontSendNotification);
        choke.setButtonText (number ("choke") > 0 ? "CHOKE " + String (number ("choke")) : String ("NO CHOKE"));
        choke.setToggleState (number ("choke") > 0, dontSendNotification);
        repeat.setToggleState (t->flag ("repeat"), dontSendNotification);
        for (auto& [text, beats] : repeats)
            if (std::abs (beats - stepNow()) < 0.001)
                step.setButtonText (text);
        step.setAlpha (t->flag ("repeat") ? 1.0f : 0.5f);
        key.setButtonText ("PLAYS " + pads::nameOfNote (number ("padKey")));
        if (host == nullptr)
            routing.show (true, false);
        routing.refresh();
        volume.refresh();
        pan.refresh();
        inserts.repaint();
        sends.repaint();
        resized();
        repaint();
    }

    /** Also while the song plays: knobs with a line in Edit move by themselves. */
    void refreshKnobs()
    {
        auto* own = session.doc().find (insert);
        auto* shown = session.doc().find (rack.layerId());
        const auto value = [&] (int k)
        {
            const bool ofLayer = std::find (std::begin (SamplerKnob::ofLayer), std::end (SamplerKnob::ofLayer), k) != std::end (SamplerKnob::ofLayer);
            if (rack.layer == 0 && session.isAutomated (target (k)))
                return session.automatedValue (target (k));
            auto* e = ofLayer ? shown : own;
            return e != nullptr ? e->num (knobKey (k).toRawUTF8()) : 0.0;
        };
        for (int i = 0; i < knobs.size(); ++i)
        {
            const int k = shownKnobs[i];
            auto& slider = knobs[i]->slider;
            knobs[i]->setVisible (own != nullptr);
            if (own == nullptr)
                continue;
            if (const auto now = value (k); ! slider.isMouseButtonDown() && now != slider.getValue())
            {
                slider.setValue (now, dontSendNotification);
                knobs[i]->repaint();
            }
            // grey: turning it changes nothing as things are
            const auto& all = Effect::find (pads::sampler)->knobs;
            const bool idle = (k == SamplerKnob::decay && all[SamplerKnob::sustain].toValue (value (SamplerKnob::sustain)) > 99.9) || (k == SamplerKnob::release && value (SamplerKnob::gate) < 0.5);
            knobs[i]->setAlpha (idle ? 0.35f : 1.0f);
            slider.setTooltip (! idle ? String() : k == SamplerKnob::decay ? "Nothing to hear while SUSTAIN is at 100 %" : "Nothing to hear without GATE: the sound goes to its end");
        }
    }

    void paint (Graphics& g) override
    {
        look::drawPanel (g, getLocalBounds().toFloat(), look::panel);
        if (linked)
        {
            g.setColour (look::dim);
            g.setFont (look::font (13, false));
            auto* host = pads::hostOf (session.doc(), padId);
            if (host != nullptr)
                g.drawFittedText ("This pad plays the instrument of " + pads::nameOfNote (pads::noteOf (*host)) + ", " + host->str ("name") + ", with a note of its own: PLAYS.\n\nEffects, outputs, the fader and CATCH AUDIO are there.\n\nRight-click the pad > Instrument for one of its own.",
                                  getLocalBounds().withTrimmedTop (90).withTrimmedBottom (60).reduced (40, 0), Justification::centred, 9);
            return;
        }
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
        for (auto* c : { &after, &before, &loadSound, &open })
            if (c->isVisible())
            {
                c->setBounds (top.removeFromRight (c == &after || c == &before ? 22 : 62).reduced (0, 2));
                top.removeFromRight (c == &after ? 2 : 4);
            }
        name.setBounds (top);
        r.removeFromTop (4);
        auto grid = r.removeFromTop (3 * 62);
        const auto cell = [&] (int i) { return Rectangle<int> (grid.getX() + i % 5 * (grid.getWidth() / 5), grid.getY() + i / 5 * 62, grid.getWidth() / 5, 62); };
        // the last places of the second and the third row are for the switches
        for (int i = 0; i < knobs.size(); ++i)
            knobs[i]->setBounds (cell (i < 9 ? i : i + 1).withTrimmedBottom (1));
        auto switches = cell (9).getUnion (cell (14)).reduced (4, 1);
        for (auto* c : { &mono, &gate, &repeat, &step })
        {
            c->setBounds (switches.removeFromTop (22));
            switches.removeFromTop (c == &repeat ? 2 : c == &gate ? 20 : 6);
        }
        r.removeFromTop (4);
        auto row = r.removeFromTop (22);
        if (linked)
            row = getLocalBounds().reduced (12, 0).withTop (44).withHeight (24);
        key.setBounds (row.removeFromLeft (110));
        row.removeFromLeft (6);
        choke.setBounds (row.removeFromLeft (100));
        if (linked)
            for (auto* c : { &repeat, &step })
            {
                row.removeFromLeft (6);
                c->setBounds (row.removeFromLeft (c == &step ? 56 : 80));
            }
        r.removeFromTop (4);
        row = r.removeFromTop (50);
        meter.setBounds (row.removeFromRight (meter.widthFor (7)));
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
    look::Button loadSound { "LOAD...", look::text, "Another sound for this pad. Files can also be dropped on the pads" }, open { "OPEN", look::lit, "The window of its instrument" };
    look::Button before { "<", look::text, "The sound before it in its folder" }, after { ">", look::text, "The next sound in its folder" };
    look::Button mono { "MONO", look::lit, "Lit: each hit ends the one before. Otherwise they sound together" };
    look::Button gate { "GATE", look::lit, "Lit: it sounds only as long as the note. Otherwise to its end" };
    look::Button choke { {}, look::lit, "Pads of the same group cut each other off, like an open and a closed hi-hat" };
    look::Button repeat { "REPEAT", look::lit, "Lit: while this pad is held, it is played again and again" };
    look::Button step { {}, look::text, "How fast REPEAT plays this pad. Each pad has its own" };
    look::Button key { {}, look::text, "The note that its instrument and its MIDI out get, whichever pad it lies on" };
    bool linked = false;
    static constexpr int shownKnobs[] { SamplerKnob::gain, SamplerKnob::pitch, SamplerKnob::fine, SamplerKnob::pan, SamplerKnob::filter,
                                        SamplerKnob::start, SamplerKnob::end, SamplerKnob::velocity, SamplerKnob::fadeOut,
                                        SamplerKnob::attack, SamplerKnob::decay, SamplerKnob::sustain, SamplerKnob::release };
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
    double stepNow() const
    {
        auto* t = session.doc().find (padId);
        return t != nullptr ? t->num ("repeatStep") : 0.25;
    }
    /** For this pad and all that are picked with it. */
    void set (const Props& p)
    {
        Changes c;
        for (auto& id : rack.meant (rack.chosen))
            if (session.doc().find (id) != nullptr)
                c.push_back (Change::set (id, p));
        session.perform (c);
    }
    automation::Target target (int k) const     { return { insert, knobKey (k) }; }
    void setKnob (int k, double value, const String& g = {})
    {
        const bool ofLayer = std::find (std::begin (SamplerKnob::ofLayer), std::end (SamplerKnob::ofLayer), k) != std::end (SamplerKnob::ofLayer);
        if (const auto id = ofLayer ? rack.layerId() : insert; session.doc().find (id) != nullptr)
            session.perform ({ Change::set (id, { { knobKey (k), value } }) }, g);
    }
};

/** The sounds of the chosen pad, as tabs over the wave. */
class PadRack::Layers : public Component, public SettableTooltipClient
{
public:
    explicit Layers (PadRack& r) : rack (r), session (r.session)
    {
        setTooltip ("The sounds of this pad. Drop one here, or anywhere on the pad with Shift, for one more. Right-click: more");
        play.onChange = [this] (int i) { if (auto* e = first()) session.perform ({ Change::set (e->id, { { "layerPlay", i } }) }); };
        more.onClick = [this] { rack.load (rack.chosen, How::more); };
        addChildComponent (play);
        addChildComponent (more);
        fold.onClick = [this] { rack.session.setPreference ("padEditor", rack.isFolded() ? "open" : "folded"); rack.resized(); rack.repaint(); };
        addAndMakeVisible (fold);
    }

    void refresh()
    {
        const auto all = layers();
        more.setVisible (! all.empty() && (int) all.size() < pads::mostLayers);
        play.setVisible (all.size() > 1);
        if (! all.empty())
            play.set (jlimit (0, 2, roundToInt (all.front()->num ("layerPlay"))));
        resized();
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        fold.setButtonText (rack.isFolded() ? "SHOW SOUND" : "HIDE SOUND");
        fold.setBounds (r.removeFromRight (96).reduced (0, 1));
        r.removeFromRight (6);
        play.setBounds (r.removeFromRight (230).reduced (0, 1));
        more.setBounds (tab ((int) layers().size()).withWidth (26).reduced (0, 1));
    }

    void paint (Graphics& g) override
    {
        const auto all = layers();
        for (int i = 0; i < (int) all.size(); ++i)
        {
            const auto r = tab (i);
            const bool shown = i == rack.layer;
            g.setColour (shown ? look::control : look::panel);
            g.fillPath (look::cutPath (r.toFloat(), 5));
            g.setColour (shown ? look::text : look::dim);
            g.setFont (look::font (10.5f));
            const auto title = all[(size_t) i]->str ("title");
            g.drawText (String (i + 1) + "  " + (title.isNotEmpty() ? title : i == 0 ? padName() : "SOUND"), r.withTrimmedLeft (8).withTrimmedRight (all.size() > 1 ? 46 : 6), Justification::centredLeft);
            if (all.size() < 2)
                continue;
            for (auto& [area, text, on, light] : { std::tuple (mute (i), "M", all[(size_t) i]->flag ("layerMute"), look::red), std::tuple (solo (i), "S", all[(size_t) i]->flag ("layerSolo"), look::warn) })
            {
                g.setColour (on ? light : look::faint);
                if (on)     g.fillRect (area);
                else        g.drawRect (area, 1);
                g.setColour (on ? look::wave : look::dim);
                g.setFont (look::font (9));
                g.drawText (text, area, Justification::centred);
            }
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        const auto all = layers();
        for (int i = 0; i < (int) all.size(); ++i)
        {
            if (! tab (i).contains (e.getPosition()))
                continue;
            const auto id = all[(size_t) i]->id;
            if (e.mods.isPopupMenu())
            {
                show (i);
                PopupMenu m;
                m.addItem ("Another sound...", [this] { rack.load (rack.chosen, How::layer); });
                m.addItem ("Remove this sound", all.size() > 1, false, [this, id] { session.perform (edits::deleteLayer (session.doc(), id)); });
                return m.showMenuAsync (PopupMenu::Options().withDeletionCheck (*this));
            }
            if (all.size() > 1 && mute (i).contains (e.getPosition()))
                return session.perform ({ Change::set (id, { { "layerMute", ! all[(size_t) i]->flag ("layerMute") } }) });
            if (all.size() > 1 && solo (i).contains (e.getPosition()))
                return session.perform ({ Change::set (id, { { "layerSolo", ! all[(size_t) i]->flag ("layerSolo") } }) });
            return show (i);
        }
    }

private:
    PadRack& rack;
    Session& session;
    look::Choice play { { "TOGETHER", "BY STRENGTH", "IN TURN" }, "How several sounds play: all at once, a softer hit the first and a harder one the last, or each hit the next one" };
    look::Button more { "+", look::text, "One more sound on this pad" };
    look::Button fold { "HIDE SOUND", look::text, "Hides or shows the sound of the pad, for larger pads" };

    std::vector<const Entity*> layers() const
    {
        const auto there = pads::of (session.doc(), rack.rackId);
        return there.count (rack.chosen) != 0 ? pads::layersOf (session.doc(), there.at (rack.chosen)->id) : std::vector<const Entity*>();
    }
    const Entity* first() const             { const auto all = layers(); return all.empty() ? nullptr : all.front(); }
    String padName() const                  { const auto there = pads::of (session.doc(), rack.rackId); return there.count (rack.chosen) != 0 ? there.at (rack.chosen)->str ("name") : String(); }
    Rectangle<int> tab (int i) const
    {
        const int many = jmax (1, (int) layers().size()), each = jlimit (64, 190, (getWidth() - 230 - 102 - 40) / many);
        return { i * (each + 3), 1, each, getHeight() - 2 };
    }
    Rectangle<int> mute (int i) const       { return tab (i).removeFromRight (42).withWidth (16).withSizeKeepingCentre (16, 14); }
    Rectangle<int> solo (int i) const       { return mute (i).translated (20, 0); }
    void show (int i)
    {
        rack.layer = i;
        rack.changeListenerCallback (nullptr);
    }
};

/** A place without a pad. Its outputs can be chosen all the same: then it only sends its note on, or waits for a sound. */
class PadRack::Empty : public Component
{
public:
    Empty (PadRack& r, int n) : note (n), rack (r), padId (idFor (r, n)), routing (r.session, padId)
    {
        routing.creation = [this]
        {
            return edits::addPad (rack.session.doc(), rack.rackId, note, {});
        };
        loadSound.onClick = [this] { rack.load (note); };
        addAndMakeVisible (loadSound);
        addAndMakeVisible (routing);
        routing.show (true, false);
        routing.refresh();
    }
    const int note;

    void paint (Graphics& g) override
    {
        look::drawPanel (g, getLocalBounds().toFloat(), look::panel);
        auto r = getLocalBounds().reduced (12, 10);
        g.setColour (look::text);
        g.setFont (look::font (15));
        g.drawText (pads::nameOfNote (note), r.removeFromTop (26), Justification::centredLeft);
        g.setColour (look::dim);
        g.setFont (look::font (13, false));
        g.drawFittedText ("Drop sounds or a preset here, or right-click for an instrument.\n\nSeveral files at once fill the pads from there on. The rack is played by the notes of its track, by a keyboard or by a click on a pad.",
                          r.withTrimmedBottom (90).reduced (30, 10), Justification::centred, 8);
        g.setFont (look::font (9));
        g.drawText ("MIDI OUT AND AUDIO OUTPUT", routing.getX(), routing.getY() - 13, 260, 12, Justification::centredLeft);
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 10);
        loadSound.setBounds (r.removeFromTop (26).removeFromRight (62).reduced (0, 2));
        routing.setBounds (r.removeFromBottom (30).withHeight (RoutingSlots::slotHeight));
    }

private:
    PadRack& rack;
    const String padId;
    look::Button loadSound { "LOAD...", look::text, "A sound for this pad" };
    RoutingSlots routing;

    static String idFor (PadRack& r, int n)
    {
        String id;
        edits::addPad (r.session.doc(), r.rackId, n, {}, &id);
        return id;
    }
};

//==============================================================================
PadRack::PadRack (Session& s, String id) : session (s), rackId (std::move (id)), listen (s), editor (s), browser (s)
{
    editor.onListen = [this] (double from, double seconds)
    {
        if (seconds <= 0)
            return listen.stop();
        const auto* i = session.doc().find (layerId());
        if (i != nullptr)
            listen.play ("part", session.placeOfSound (i->str ("sample")), from, seconds);
    };
    editor.onSlice = [this] (auto& parts, double bpm)
    {
        const auto there = pads::of (session.doc(), rackId);
        if (session.mayNot() || there.count (chosen) == 0)
            return;
        int made = 0;
        const auto c = edits::slicePad (session.doc(), there.at (chosen)->id, parts, &made);
        if (c.empty())
            return;
        const auto oneStep = newId();
        // which pad each piece has: the first stays, the others came in this order
        auto after = session.doc();
        after.apply ({ "scratch", {}, c });
        std::vector<int> notes { chosen };
        for (auto& x : c)
            if (x.kind == Change::Kind::add && x.type == "track")
                if (auto* t = after.find (x.id))
                    notes.push_back (pads::noteOf (*t));
        const auto name = there.at (chosen)->str ("name");
        session.perform (c, oneStep);
        if (bpm != 0)
        {
            const auto bar = edits::barLength (session.doc());
            const auto beat = std::floor (session.getBeat() / bar + 1.0e-6) * bar;
            // in the tempo of the song, if that of the sound is known
            const auto scale = bpm > 0 ? bpm / session.doc().tempo().bpmAt (beat) : 1.0;
            const auto seconds = editor.soundSeconds(), first = parts.front().first;
            std::vector<edits::PadHit> hits;
            for (size_t i = 0; i < jmin (notes.size(), parts.size()); ++i)
                hits.push_back ({ notes[i], (parts[i].first - first) * seconds * scale, (parts[i].second - parts[i].first) * seconds * scale, 100 });
            session.perform (edits::clipOfHits (session.doc(), rackId, beat, hits, name, (parts[hits.size() - 1].second - first) * seconds * scale), oneStep);
            if (bpm < 0)
                return session.showMessage ("NO TEMPO FOUND, SO THE CLIP PLAYS AS FAST AS THE SOUND WAS", 7000);
        }
        session.showMessage (made < (int) parts.size() ? "ONLY " + String (made) + " OF " + String (parts.size()) + " PIECES HAVE A PAD, THERE ARE NO MORE" : String (made) + " PIECES ON THE PADS");
        choose (chosen);
    };
    browser.onListen = [this] (const File& f) 
    {
        if (const auto id = f.getFullPathName(); f == File() || listen.playing == id)
            listen.stop();              // a second click ends it
        else
            listen.play (id, f, 0, 1.0e6);
    };
    browser.onPreset = [this] (const File& f) { loadPreset (f); };
    browser.onSave = [this] { savePreset(); };
    layers = std::make_unique<Layers> (*this);
    addAndMakeVisible (editor);
    addAndMakeVisible (browser);
    addAndMakeVisible (*layers);
    setWantsKeyboardFocus (true);
    session.overPads = [this] (Point<int> screen, const String& clip, bool letGo) { return carryClip (screen, clip, letGo); };
    if (const auto there = pads::of (session.doc(), rackId); ! there.empty())
    {
        chosen = there.begin()->first;
        first = jlimit (0, 112, chosen / 4 * 4);
        picked = { chosen };
    }
    session.addChangeListener (this);
    setSize (gridLeft + 4 * 96 + 3 * gap + margin * 2 + detailWidth, 768);
    changeListenerCallback (nullptr);
    startTimerHz (20);
}

PadRack::~PadRack()
{
    session.overPads = nullptr;
    if (held >= 0)
        play (held, false);
    session.removeChangeListener (this);
}

void PadRack::changeListenerCallback (ChangeBroadcaster*)
{
    const auto there = pads::of (session.doc(), rackId);
    // another preset: its first pad
    if (loading && ! there.empty() && there.begin()->second->id != firstBefore)
    {
        loading = false;
        if (there.count (chosen) == 0)
        {
            chosen = there.begin()->first;
            first = jlimit (0, 112, chosen / 4 * 4);
        }
    }
    const auto pad = there.count (chosen) != 0 ? there.at (chosen)->id : String();
    const auto many = pad.isNotEmpty() ? (int) pads::layersOf (session.doc(), pad).size() : 0;
    if (layerPad != pad)
        layer = 0;
    else if (many > layersBefore && layersBefore > 0)
        layer = many - 1;                       // a new one is shown at once
    layer = jlimit (0, jmax (0, many - 1), layer);
    layerPad = pad;
    layersBefore = many;
    picked.insert (chosen);
    layers->refresh();
    if (detail != nullptr && detail->getPad() != pad)
        detail.reset();
    if (detail == nullptr && pad.isNotEmpty())
    {
        detail = std::make_unique<Detail> (*this, pad);
        addAndMakeVisible (*detail);
        resized();
    }
    if (detail != nullptr || (empty != nullptr && empty->note != chosen))
        empty.reset();
    if (detail == nullptr)
    {
        if (empty == nullptr && session.doc().find (rackId) != nullptr)
        {
            empty = std::make_unique<Empty> (*this, chosen);
            addAndMakeVisible (*empty);
            resized();
        }
        editor.show ({}, {}, 0, "DROP A SOUND HERE, OR CLICK");
        editor.onLoad = [this] { load (chosen); };
    }
    else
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
        repaint (margin + browserWidth, 0, gridLeft + (4 * padWidth() + 3 * gap) - browserWidth, margin + topHeight());
    if (listen.isOver())
        listen.stop();
    if (detail != nullptr && session.isPlaying())
        detail->refreshKnobs();
}

bool PadRack::isFolded() const       { return session.preference ("padEditor") == "folded"; }
int PadRack::topHeight() const      { return isFolded() ? jmax (lowestTop, getHeight() - margin * 3 - layersHeight) : jmax (lowestTop, getHeight() - margin * 4 - layersHeight - jmax (lowestEditor, roundToInt (getHeight() * 0.3))); }
int PadRack::padWidth() const       { return jmax (60, (getWidth() - gridLeft - margin * 2 - detailWidth - 3 * gap) / 4); }
int PadRack::padHeight() const      { return (topHeight() - 46 - 3 * gap) / 4; }
Rectangle<int> PadRack::overviewArea() const        { return { margin * 2 + browserWidth, margin + 24, overviewWidth, 4 * padHeight() + 3 * gap }; }

Rectangle<int> PadRack::padArea (int note) const
{
    const int i = note - first;
    if (! isPositiveAndBelow (i, 16))
        return {};
    return { gridLeft + i % 4 * (padWidth() + gap), margin + 24 + (3 - i / 4) * (padHeight() + gap), padWidth(), padHeight() };
}
Rectangle<int> PadRack::muteArea (int note) const   { const auto r = padArea (note); return { r.getX() + 6, r.getBottom() - 22, 22, 16 }; }
Rectangle<int> PadRack::soloArea (int note) const   { return muteArea (note).translated (26, 0); }

Rectangle<int> PadRack::detailArea() const          { return { getWidth() - margin - detailWidth, margin, detailWidth, topHeight() }; }

int PadRack::noteAt (Point<int> p) const
{
    for (int n = first; n < jmin (128, first + 16); ++n)
        if (padArea (n).contains (p))
            return n;
    return -1;
}

void PadRack::resized()
{
    browser.setBounds (margin, margin, browserWidth, topHeight());
    auto below = getLocalBounds().reduced (margin).withTrimmedTop (topHeight() + margin);
    if (layers != nullptr)
    {
        layers->setBounds (below.removeFromTop (layersHeight));
        layers->resized();          // the button says what it does next
    }
    editor.setVisible (! isFolded());
    editor.setBounds (isFolded() ? Rectangle<int>() : below.withTrimmedTop (4));
    if (detail != nullptr)
        detail->setBounds (detailArea());
    if (empty != nullptr)
        empty->setBounds (detailArea());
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
    g.drawText (rack->str ("name"), overviewArea().getX(), margin - 2, 300, 20, Justification::centredLeft);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    g.drawText (String (there.size()) + (there.size() == 1 ? " PAD" : " PADS"), gridLeft + 4 * padWidth() + 3 * gap - 80, margin - 2, 80, 20, Justification::centredRight);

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
        // as the clips: full of its colour, and the chosen one the other way round. A stroke lights it up
        const bool frame = picked.count (n) != 0 || (n == over && carried != n);
        const auto fill = ! full ? look::panel : n == chosen ? look::wave : colour;
        const auto ink = full && n != chosen ? look::wave : full ? colour : look::faint;
        g.setColour (fill.interpolatedWith (n == chosen ? colour : look::lit, (n == chosen ? 0.45f : 0.75f) * light));
        g.fillPath (look::cutPath (r, look::clipCut));
        if (frame || ! full)
        {
            g.setColour (frame ? look::lit : look::outline);
            g.strokePath (look::cutPath (r.reduced (0.75f), look::clipCut), PathStrokeType (frame ? 1.5f : 1.0f));
        }
        g.setFont (look::mono (9));
        g.setColour (ink);
        g.drawText (pads::nameOfNote (n), r.reduced (7, 5).withTrimmedRight (5), Justification::topRight);
        if (! full)
            continue;
        g.setFont (look::font (12));
        g.drawFittedText (i->second->str ("name"), padArea (n).reduced (7, 16).withTrimmedBottom (8), Justification::centredLeft, 2);
        g.setFont (look::tech (8.5f));
        StringArray told;
        if (auto* host = pads::hostOf (session.doc(), i->second->id))
            told.add (String::fromUTF8 ("\xe2\x86\x92 ") + pads::nameOfNote (pads::noteOf (*host)));
        else if (const auto many = pads::layersOf (session.doc(), i->second->id).size(); many > 1)
            told.add (String ((int) many) + " SOUNDS");
        if (const int c = roundToInt (i->second->num ("choke")); c > 0)
            told.add ("CH " + String (c));
        if (i->second->flag ("repeat"))
            for (auto& [text, beats] : repeats)
                if (std::abs (beats - i->second->num ("repeatStep")) < 0.001)
                    told.add ("R " + String (text));
        g.drawText (told.joinIntoString ("  "), padArea (n).reduced (7, 5).withTrimmedRight (24), Justification::topLeft);
        const bool muted = i->second->flag ("mute"), soloed = session.solo.count (i->second->id) != 0;
        for (auto& [area, text, on, light2] : { std::tuple (muteArea (n), "M", muted, look::red), std::tuple (soloArea (n), "S", soloed, look::warn) })
        {
            if (on)
            {
                // a dark edge, as the pad can have the same colour
                g.setColour (look::wave);
                g.fillRect (area.expanded (1));
            }
            g.setColour (on ? light2 : ink.withAlpha (0.45f));
            if (on)     g.fillRect (area);
            else        g.drawRect (area, 1);
            g.setColour (on ? look::wave : ink);
            g.setFont (look::font (10));
            g.drawText (text, area, Justification::centred);
        }
    }

    g.setColour (look::faint);
    g.setFont (look::font (10, false));
    g.drawText ("Drag: move. Alt: copy. Ctrl onto a pad with a plugin: play it too. Ctrl + click: several.", gridLeft, margin + 24 + overviewArea().getHeight() + 3, (4 * padWidth() + 3 * gap), 16, Justification::centredLeft);
}

void PadRack::showFrom (int note)
{
    first = jlimit (0, 112, note / 4 * 4);
    repaint();
}

void PadRack::choose (int note)
{
    chosen = note;
    picked = { note };
    changeListenerCallback (nullptr);
}

std::vector<String> PadRack::meant (int note) const
{
    const auto there = pads::of (session.doc(), rackId);
    std::vector<String> out;
    if (picked.count (note) == 0)
    {
        if (there.count (note) != 0)
            out.push_back (there.at (note)->id);
        return out;
    }
    for (auto n : picked)
        if (there.count (n) != 0)
            out.push_back (there.at (n)->id);
    return out;
}

String PadRack::layerId() const
{
    const auto there = pads::of (session.doc(), rackId);
    if (there.count (chosen) == 0)
        return {};
    const auto all = pads::layersOf (session.doc(), there.at (chosen)->id);
    return isPositiveAndBelow (layer, (int) all.size()) ? all[(size_t) layer]->id : String();
}

void PadRack::remove (int note)
{
    if (const auto ids = meant (note); ! ids.empty() && ! session.mayNot())
        session.perform (edits::deleteTracks (session.doc(), ids));
    picked = { chosen };
}

bool PadRack::keyPressed (const KeyPress& k)
{
    if (k.getKeyCode() == KeyPress::deleteKey || k.getKeyCode() == KeyPress::backspaceKey)
    {
        remove (chosen);
        return true;
    }
    if (k == KeyPress::escapeKey && listen.playing.isNotEmpty())
    {
        listen.stop();
        return true;
    }
    return false;               // everything else works as in the main window
}

void PadRack::play (int note, bool on, int velocity)
{
    const auto m = on ? MidiMessage::noteOn (1, note, (uint8) velocity) : MidiMessage::noteOff (1, note);
    session.engine().playHeld (rackId, m);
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
        if (picked.count (note) == 0)
            choose (note);
        else if (std::exchange (chosen, note) != note)
            changeListenerCallback (nullptr);
        return showMenu (note);
    }
    if (pad != there.end() && muteArea (note).contains (e.getPosition()))
        return session.toggleMute (pad->second->id);
    if (pad != there.end() && soloArea (note).contains (e.getPosition()))
        return session.toggleSolo (pad->second->id);
    if (e.mods.isShiftDown() || e.mods.isCommandDown())
    {
        // with Ctrl one more or one less, with Shift all between
        carried = -1;
        if (e.mods.isShiftDown())
            for (int n = jmin (chosen, note); n <= jmax (chosen, note); ++n)
                picked.insert (n);
        else if (picked.count (note) != 0 && picked.size() > 1)
        {
            unpick = note;
            held = -1;
        }
        else
        {
            picked.insert (note);
            unpick = -1;
        }
        linking = e.mods.isCommandDown() && pad != there.end() ? note : -1;
        chosen = note;
        return changeListenerCallback (nullptr);
    }
    if (picked.count (note) != 0 && picked.size() > 1)
    {
        chosen = note;                  // all of them, if it is dragged; see mouseUp
        changeListenerCallback (nullptr);
    }
    else
        choose (note);
    if (pad != there.end())
    {
        // the higher up it is hit, the harder
        const auto r = padArea (note);
        const auto height = 1 - (e.position.y - (float) r.getY()) / (float) jmax (1, r.getHeight());
        play (note, true, jlimit (1, 127, roundToInt (40 + 100 * height)));
    }
}

void PadRack::mouseDrag (const MouseEvent& e)
{
    if (overviewArea().expanded (4).contains (e.getMouseDownPosition()))
        return showFrom (jlimit (0, 127, (overviewArea().getBottom() - e.y) * 128 / overviewArea().getHeight() / 4 * 4 - 4));
    if (linking >= 0 && carried < 0 && e.getDistanceFromDragStart() > 8)
    {
        carried = linking;
        unpick = -1;
    }
    if (held < 0 && carried < 0)
        return;
    // one that repeats is held for long, so it is only taken along when the mouse leaves it
    const auto there = pads::of (session.doc(), rackId);
    const auto pad = there.find (held);
    const bool repeats = pad != there.end() && pad->second->flag ("repeat");
    if (carried < 0 && (repeats ? noteAt (e.getPosition()) != held : e.getDistanceFromDragStart() > 8))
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
    const int from = std::exchange (carried, -1), to = std::exchange (over, -1), pulled = std::exchange (linking, -1);
    if (const int gone = std::exchange (unpick, -1); gone >= 0 && from < 0)
    {
        picked.erase (gone);
        chosen = *picked.begin();
        changeListenerCallback (nullptr);
    }
    if (from < 0 && pulled < 0 && e.mouseWasClicked() && ! e.mods.isAnyModifierKeyDown() && picked.size() > 1)
        picked = { chosen };
    repaint();
    if (pulled >= 0 && from >= 0 && to >= 0 && from != to && ! session.mayNot())
    {
        const auto there = pads::of (session.doc(), rackId);
        const auto goal = there.find (to);
        auto* own = goal != there.end() ? pads::hostOf (session.doc(), goal->second->id) : nullptr;
        auto* i = goal != there.end() ? pads::instrumentOf (session.doc(), own != nullptr ? own->id : goal->second->id) : nullptr;
        if (i == nullptr || i->str ("effect") == pads::sampler)
            return session.showMessage ("THERE IS NO PLUGIN ON THIS PAD");
        return session.perform (edits::linkPads (session.doc(), meant (from), goal->second->id));
    }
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
    if (Rectangle<int> (overviewArea().getX(), 0, gridLeft + (4 * padWidth() + 3 * gap) - overviewArea().getX(), margin + topHeight()).contains (e.getPosition()) && std::abs (w.deltaY) > 0.001f)
        showFrom (first + (w.deltaY > 0 ? 4 : -4));
}

void PadRack::showMenu (int note)
{
    const auto there = pads::of (session.doc(), rackId);
    const auto id = there.count (note) != 0 ? there.at (note)->id : String();
    PopupMenu m;
    m.addSectionHeader (pads::nameOfNote (note));
    const auto ids = meant (note);
    m.addItem ("Load a sound...", [this, note] { load (note); });
    m.addItem ("One more sound...", id.isNotEmpty() && pads::hostOf (session.doc(), id) == nullptr, false, [this, note] { load (note, How::more); });
    PopupMenu instruments;
    // one that is on another pad already
    auto* now = pads::hostOf (session.doc(), id);
    bool some = false;
    for (auto& [n, p] : there)
        if (auto* i = pads::instrumentOf (session.doc(), p->id); i != nullptr && i->str ("effect") != pads::sampler && p->id != id)
        {
            some = true;
            instruments.addItem ("From " + pads::nameOfNote (n) + ": " + effectName (i->str ("effect")), id.isNotEmpty() || n != note, now == p, [this, ids, note, host = p->id]
            {
                if (session.mayNot())
                    return;
                auto these = ids;
                auto scratch = session.doc();
                Changes all;
                if (these.empty())
                {
                    String pad;
                    all = edits::addPad (scratch, rackId, note, {}, &pad);
                    scratch.apply ({ "scratch", {}, all });
                    these.push_back (pad);
                }
                const auto link = edits::linkPads (scratch, these, host);
                all.insert (all.end(), link.begin(), link.end());
                session.perform (all);
            });
        }
    if (now != nullptr)
        instruments.addItem ("One of its own again", [this, ids] { session.perform (edits::linkPads (session.doc(), ids, {})); });
    if (some)
        instruments.addSeparator();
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
    if (! makers.empty())
        instruments.addSeparator();
    instruments.addItem ("Plugin manager...", [this] { if (session.openPluginManager) session.openPluginManager(); });
    m.addSubMenu ("Instrument", instruments);
    if (editor.canSlice() && id.isNotEmpty() && pads::layersOf (session.doc(), id).size() == 1)
    {
        PopupMenu cut;
        const auto slice = [this] (PadEditor::Way way)
        {
            if (isFolded())
            {
                session.setPreference ("padEditor", "open");
                resized();
                repaint();
            }
            editor.slice (way);
        };
        cut.addItem ("By its attacks", [slice] { slice (PadEditor::byAttacks); });
        cut.addItem ("By beats", [slice] { slice (PadEditor::byBeats); });
        cut.addItem ("Into equal parts", [slice] { slice (PadEditor::equally); });
        m.addSubMenu ("Slice onto the pads", cut);
    }
    if (id.isNotEmpty())
    {
        m.addSeparator();
        if (ids.size() > 1)
            m.addSectionHeader (String (ids.size()) + " PADS");
        m.addItem ("Rename...", [this, id] { tracks::rename (session, id); });
        PopupMenu colours, chokes, outputs;
        tracks::addColoursTo (colours, session, ids);
        m.addSubMenu ("Colour", colours);
        addChokeTo (chokes, ids, roundToInt (there.at (note)->num ("choke")));
        m.addSubMenu ("Choke group", chokes);
        const auto send = [this, ids] (const String& bus)
        {
            return [this, ids, bus]
            {
                const auto once = newId();
                for (auto& p : ids)
                    if (session.doc().find (p) != nullptr)
                    {
                        session.setOutput (p, {});
                        session.perform (edits::setOutput (session.doc(), p, bus), once);
                    }
            };
        };
        const auto goes = there.at (note)->str ("output");
        outputs.addItem ("The Rack", true, session.doc().find (goes) == nullptr, send ({}));
        outputs.addItem ("Master", true, goes == Document::masterId, send (Document::masterId));
        for (auto& p : routing::tree (session.doc()))
            if (routing::isBus (*p.track) && p.track->id != rackId)
                outputs.addItem (p.track->str ("name"), ! edits::setOutput (session.doc(), id, p.track->id).empty() || goes == p.track->id, goes == p.track->id, send (p.track->id));
        m.addSubMenu ("Output", outputs);
        m.addItem ("Copy to the next free pad", [this, id, note]
        {
            if (const int to = pads::freeNote (session.doc(), rackId, note + 1); to >= 0)
            {
                session.perform (edits::copyPad (session.doc(), id, to));
                choose (to);
            }
        });
        m.addItem (ids.size() > 1 ? "Remove these " + String (ids.size()) + " pads" : String ("Remove this pad"), [this, note] { remove (note); });
    }
    m.showMenuAsync (PopupMenu::Options().withDeletionCheck (*this));
}

void PadRack::addChokeTo (PopupMenu& m, std::vector<String> ids, int now)
{
    const auto set = [this, ids] (int group)
    {
        return [this, ids, group]
        {
            Changes c;
            for (auto& id : ids)
                if (session.doc().find (id) != nullptr)
                    c.push_back (Change::set (id, { { "choke", group } }));
            session.perform (c);
        };
    };
    m.addItem ("None", true, now == 0, set (0));
    for (int i = 1; i <= 16; ++i)
        m.addItem ("Group " + String (i), true, now == i, set (i));
}

/** Through the folder from which the sound came, or else through the one that is open on the left. */
void PadRack::nextSound (int direction)
{
    auto* e = session.doc().find (layerId());
    if (e == nullptr || session.mayNot())
        return;
    auto now = session.originOf (e->str ("sample"));
    if (now == File())
        now = File (session.preference ("padFolder")).getChildFile (e->str ("title") + ".wav");
    const auto next = PadBrowser::neighbour (now, direction);
    if (next == File())
        return session.showMessage ("NO OTHER SOUND IN " + now.getParentDirectory().getFileName().toUpperCase());
    session.soundsToLayers (rackId, chosen, { next }, e->id);
}

bool PadRack::carryClip (Point<int> screen, const String& clip, bool letGo)
{
    const auto p = getLocalPoint (nullptr, screen);
    auto* peer = getPeer();
    auto* c = session.doc().find (clip);
    const bool here = isShowing() && peer != nullptr && getLocalBounds().contains (p) && c != nullptr && c->type == "audio" && peer->contains (peer->globalToLocal (screen), true);
    const int note = here && ! browser.getBounds().contains (p) ? targetAt (p) : -1;
    if (const int now = letGo ? -1 : note; std::exchange (over, now) != now)
        repaint();
    if (! here || ! letGo)
        return here;
    auto* reader = session.samplesOf (c->str ("file"));
    if (note < 0 || session.mayNot())
        return true;
    if (reader == nullptr || reader->sampleRate <= 0)
    {
        session.showMessage ("THIS SOUND IS STILL ON ITS WAY");
        return true;
    }
    const auto how = howAt (p);
    session.perform (edits::clipOnPad (session.doc(), rackId, note, clip, (double) reader->lengthInSamples / reader->sampleRate, how == How::more, how == How::layer ? layerId() : String()));
    choose (note);
    return true;
}

PadRack::How PadRack::howAt (Point<int> p) const
{
    if (ModifierKeys::getCurrentModifiersRealtime().isShiftDown() || layers->getBounds().contains (p))
        return How::more;
    return editor.getBounds().contains (p) && layerId().isNotEmpty() ? How::layer : How::pads;
}

void PadRack::load (int note, How how)
{
    const File last (session.preference ("padFolder"));
    chooser = std::make_unique<FileChooser> ("Sounds for the pads", last.isDirectory() ? last : File::getSpecialLocation (File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.aifc;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems, [this, note, how] (const FileChooser& c)
    {
        if (const auto files = c.getResults(); ! files.isEmpty())
        {
            session.setPreference ("padFolder", files.getFirst().getParentDirectory().getFullPathName());
            addSounds (files, note, how);
        }
    });
}

void PadRack::addSounds (const Array<File>& files, int note, How how)
{
    if (how == How::pads)
        session.soundsToPads (rackId, note, files);
    else
        session.soundsToLayers (rackId, note, files, how == How::layer && note == chosen ? layerId() : String());
    if (note != chosen)
        choose (note);
}

void PadRack::drop (const Array<File>& files, int note, How how)
{
    Array<File> sounds;
    for (auto& f : files)
        if (Session::isRack (f))
            return loadPreset (f);
        else if (Session::isSound (f))
            sounds.add (f);
    if (note >= 0 && ! sounds.isEmpty())
        addSounds (sounds, note, how);
}

void PadRack::loadPreset (const File& f)
{
    const auto there = pads::of (session.doc(), rackId);
    firstBefore = there.empty() ? String() : there.begin()->second->id;
    loading = true;
    session.loadRack (f, rackId);
}

void PadRack::savePreset()
{
    auto* rack = session.doc().find (rackId);
    if (rack == nullptr)
        return;
    session.rackFolder().createDirectory();
    chooser = std::make_unique<FileChooser> ("Save the pads as a preset", session.rackFolder().getChildFile (File::createLegalFileName (rack->str ("name")) + rackFile::extension), String ("*") + rackFile::extension);
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting, [this] (const FileChooser& c)
    {
        if (const auto f = c.getResult(); f != File())
        {
            session.saveRack (rackId, f);
            browser.show (f.withFileExtension (rackFile::extension));
        }
    });
}

/** The pad under the mouse. The chosen one also over its own page and its sound. */
int PadRack::targetAt (Point<int> p) const
{
    return detailArea().contains (p) || layers->getBounds().contains (p) || editor.getBounds().contains (p) ? chosen : noteAt (p);
}

bool PadRack::isInterestedInFileDrag (const StringArray& files)
{
    return std::any_of (files.begin(), files.end(), [] (auto& f) { return Session::isSound (File (f)) || Session::isRack (File (f)); });
}

void PadRack::fileDragMove (const StringArray&, int x, int y)
{
    if (const int now = targetAt ({ x, y }); std::exchange (over, now) != now)
        repaint();
}

void PadRack::fileDragExit (const StringArray&)     { over = -1; repaint(); }

void PadRack::filesDropped (const StringArray& files, int x, int y)
{
    over = -1;
    repaint();
    Array<File> all;
    for (auto& f : files)
        all.add (File (f));
    drop (all, targetAt ({ x, y }), howAt ({ x, y }));
}

bool PadRack::isInterestedInDragSource (const SourceDetails& s)     { return ! PadBrowser::carried (s.description).isEmpty(); }

void PadRack::itemDragMove (const SourceDetails& s)
{
    if (const int now = targetAt (s.localPosition); std::exchange (over, now) != now)
        repaint();
}

void PadRack::itemDragExit (const SourceDetails&)   { over = -1; repaint(); }

void PadRack::itemDropped (const SourceDetails& s)
{
    over = -1;
    repaint();
    if (! browser.getBounds().contains (s.localPosition))
        drop (PadBrowser::carried (s.description), targetAt (s.localPosition), howAt (s.localPosition));
}
