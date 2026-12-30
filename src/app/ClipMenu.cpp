#include "ClipMenu.h"
#include "MidiEditor.h"
#include "TrackTools.h"
#include "../core/Routing.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
std::vector<String> clipsMeant (const Session& s, const String& id)
{
    if (s.selectedClips.count (id) == 0)
        return { id };
    return { s.selectedClips.begin(), s.selectedClips.end() };
}

bool isTape (const Entity& c)       { return warp::isOn (c) && (int) c.num ("stretch") == warp::repitch; }

String pitchText (double v)
{
    return (v > 0 ? "+" : "") + String (v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

void setTranspose (Session& s, const String& id, std::function<double (double)> to)
{
    Changes sounds, notes;
    for (auto& i : clipsMeant (s, id))
    {
        auto* c = s.doc().find (i);
        if (c != nullptr && c->type == "audio" && ! isTape (*c))
            for (auto& x : warp::setPitch (s.doc(), i, jlimit (-24.0, 24.0, to (c->num ("pitch")))))
                sounds.push_back (x);
        else if (c != nullptr && c->type == "midi")
        {
            const auto by = to (0);
            const auto all = s.doc().childrenOfType (i, "note");
            if (std::all_of (all.begin(), all.end(), [by] (auto* n) { return n->num ("pitch") + by >= 0 && n->num ("pitch") + by <= 127; }))
                for (auto* n : all)
                    if (by != 0)
                        notes.push_back (Change::set (n->id, { { "pitch", n->num ("pitch") + by } }));
        }
    }
    const auto step = newId();          // one step for undo
    if (! sounds.empty())   s.performWarp (sounds, step);
    if (! notes.empty())    s.perform (notes, step);
}

/** In the menu itself: it stays open, so one can listen and go on. */
class TransposeRow : public PopupMenu::CustomComponent, private ChangeListener
{
public:
    TransposeRow (Session& s, String i) : CustomComponent (false), session (s), id (std::move (i))
    {
        const std::pair<const char*, int> steps[] { { "-12", -12 }, { "-1", -1 }, { "+1", 1 }, { "+12", 12 } };
        for (auto& [text, by] : steps)
        {
            auto* b = buttons.add (new look::Button (text, look::text, String (std::abs (by) == 12 ? "An octave " : "A semitone ") + (by < 0 ? "down" : "up")));
            b->onClick = [this, n = by] { transpose (session, id, n); };
            addAndMakeVisible (b);
        }
        auto* c = session.doc().find (id);
        audio = c != nullptr && c->type == "audio";
        amount.setEditable (true);
        amount.setJustificationType (Justification::centred);
        amount.setFont (look::font (13));
        amount.setColour (Label::backgroundColourId, look::control);
        amount.setTooltip (audio ? "Click to type how many semitones, from -24 to +24, also with a fraction such as -3.5" : "Click to type by how many semitones the notes move");
        amount.onTextChange = [this] { typed(); };
        addAndMakeVisible (amount);
        show();
        addChildComponent (zero);
        zero.setVisible (audio);
        zero.onClick = [this] { setTranspose (session, id, [] (double) { return 0.0; }); };
        session.addChangeListener (this);
    }
    ~TransposeRow() override                            { session.removeChangeListener (this); }
    void getIdealSize (int& w, int& h) override         { w = 366; h = 34; }
    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 5).withTrimmedLeft (84);
        const auto place = [&] (Component* c, int w) { c->setBounds (r.removeFromLeft (w)); r.removeFromLeft (4); };
        place (buttons[0], 36);
        place (buttons[1], 28);
        amount.setBounds (r.removeFromLeft (44));
        r.removeFromLeft (4);
        place (buttons[2], 28);
        place (buttons[3], 36);
        zero.setBounds (r.removeFromLeft (50));
    }
    void paint (Graphics& g) override
    {
        g.setFont (look::font (13, false));
        g.setColour (look::text);
        g.drawText ("Transpose", getLocalBounds().withTrimmedLeft (16), Justification::centredLeft);
    }

private:
    Session& session;
    const String id;
    bool audio = false;
    OwnedArray<look::Button> buttons;
    look::Button zero { "RESET", look::text, "As it was recorded" };
    Label amount;
    void show()
    {
        auto* c = session.doc().find (id);
        const auto now = c != nullptr && audio ? c->num ("pitch") : 0.0;
        if (! amount.isBeingEdited())
            amount.setText (pitchText (now), dontSendNotification);
        amount.setColour (Label::textColourId, now != 0 ? look::lit : look::text);
    }
    /** A sound gets this pitch; notes move by it. */
    void typed()
    {
        const auto text = amount.getText().replaceCharacter (',', '.');
        const auto v = audio ? text.getDoubleValue() : (double) roundToInt (text.getDoubleValue());
        if (text.containsAnyOf ("0123456789") && std::abs (v) <= 24)
            setTranspose (session, id, [v] (double) { return v; });
        else
            session.showMessage ("A NUMBER FROM -24 TO 24, PLEASE");
        show();
    }
    void changeListenerCallback (ChangeBroadcaster*) override       { show(); }
};
}

void toggleClipMute (Session& s, const String& id)
{
    auto* first = s.doc().find (id);
    if (first == nullptr)
        return;
    Changes out;
    for (auto& i : clipsMeant (s, id))
        if (auto* c = s.doc().find (i); c != nullptr && (c->type == "audio" || c->type == "midi"))
            out.push_back (Change::set (i, { { "muted", ! first->flag ("muted") } }));
    s.perform (edits::forGroup (s.doc(), out));
}

bool canTranspose (const Session& s, const String& id)
{
    auto* c = s.doc().find (id);
    return c != nullptr && (c->type == "midi" || (c->type == "audio" && ! isTape (*c)));
}

void transpose (Session& s, const String& id, int semitones)
{
    if (canTranspose (s, id))
        setTranspose (s, id, [semitones] (double now) { return now + semitones; });
}

static void askForPitch (Session& s, const String& id)
{
    auto* c = s.doc().find (id);
    askForName ("Transpose, in semitones", c != nullptr ? pitchText (c->num ("pitch")) : String(), [&s, id] (String text)
    {
        const auto v = text.replaceCharacter (',', '.').getDoubleValue();
        if (text.containsAnyOf ("0123456789") && std::abs (v) <= 24)
            setTranspose (s, id, [v] (double) { return v; });
        else
            s.showMessage ("A NUMBER FROM -24 TO 24, PLEASE");
    });
}

PopupMenu transposeMenu (Session& s)
{
    PopupMenu m;
    const auto id = s.selectedClip;
    const std::pair<const char*, int> steps[] { { "Up a semitone", 1 }, { "Down a semitone", -1 }, { "Up an octave", 12 }, { "Down an octave", -12 } };
    for (auto& [name, by] : steps)
        m.addItem (name, [&s, id, n = by] { transpose (s, id, n); });
    if (auto* c = s.doc().find (id); c != nullptr && c->type == "audio")
    {
        m.addItem ("As it was recorded", c->num ("pitch") != 0, false, [&s, id] { setTranspose (s, id, [] (double) { return 0.0; }); });
        m.addItem ("Now " + pitchText (c->num ("pitch")) + "...", [&s, id] { askForPitch (s, id); });
    }
    return m;
}

namespace
{
/** The curves as pictures. The menu stays open, so one can hear one after the other. */
class CurveRow : public PopupMenu::CustomComponent, private ChangeListener
{
public:
    CurveRow (Session& s, fades::Spot x) : CustomComponent (false), session (s), spot (std::move (x)), curve (spot.curve)      { session.addChangeListener (this); }
    ~CurveRow() override                                { session.removeChangeListener (this); }
    void getIdealSize (int& w, int& h) override         { w = 356; h = 70; }
    void paint (Graphics& g) override
    {
        const bool cross = spot.isCross();
        const char* names[] { "EVEN", cross ? "EQUAL POWER" : "FAST", cross ? "DIP" : "SLOW", "SOFT" };
        for (int n = 0; n < 4; ++n)
        {
            const auto r = cell (n).toFloat();
            g.setColour (cell (n).contains (getMouseXYRelative()) ? look::control.brighter (0.15f) : look::control);
            g.fillRoundedRectangle (r, look::corner);
            const auto inside = r.withTrimmedBottom (14).reduced (12, 6);
            for (const bool out : { true, false })
            {
                if ((out ? spot.out : spot.in).isEmpty())
                    continue;
                Path p;
                for (int x = 0; x <= 40; ++x)
                {
                    const auto t = x / 40.0;
                    const Point<float> at (inside.getX() + inside.getWidth() * (float) t, inside.getBottom() - inside.getHeight() * (float) fades::gainAt (out ? 1 - t : t, order[n], 0.5));
                    if (x == 0)     p.startNewSubPath (at);
                    else            p.lineTo (at);
                }
                g.setColour (curve == order[n] ? look::lit : look::text);
                g.strokePath (p, PathStrokeType (1.6f));
            }
            g.setColour (curve == order[n] ? look::lit : look::dim);
            g.setFont (look::font (9));
            g.drawText (names[n], r.withTop (r.getBottom() - 15), Justification::centred);
        }
    }
    void mouseMove (const MouseEvent&) override         { repaint(); }
    void mouseExit (const MouseEvent&) override         { repaint(); }
    void mouseUp (const MouseEvent& e) override
    {
        for (int n = 0; n < 4; ++n)
            if (cell (n).contains (e.getPosition()))
                session.perform (edits::forPartners (session.doc(), fades::setCurve (spot, order[n])));
    }

private:
    static constexpr int order[] { fades::linear, fades::equalPower, fades::slow, fades::soft };
    Session& session;
    const fades::Spot spot;
    int curve;
    Rectangle<int> cell (int n) const                   { return Rectangle<int> (16 + n * 83, 4, 78, 62); }
    void changeListenerCallback (ChangeBroadcaster*) override
    {
        if (auto* c = session.doc().find (spot.in.isNotEmpty() ? spot.in : spot.out))
            curve = roundToInt (c->num (spot.in.isNotEmpty() ? "curveIn" : "curveOut"));
        repaint();
    }
};
}

void addFadeMenu (PopupMenu& m, Session& s, const fades::Spot& spot)
{
    m.addSectionHeader (spot.isCross() ? "CROSSFADE" : spot.in.isNotEmpty() ? "FADE IN" : "FADE OUT");
    m.addCustomItem (-1, std::make_unique<CurveRow> (s, spot), nullptr, "Curve");
    const auto middle = (spot.span.start + spot.span.end) / 2;
    if (spot.isCross())
        m.addItem ("Remove the crossfade", edits::crossOf (s.doc(), spot.out, spot.in).has_value(), false,
                   [&s, spot] { s.perform (edits::forPartners (s.doc(), edits::removeCross (s.doc(), spot.out, spot.in))); });
    m.addItem ("Centre to the middle", std::abs (spot.centre - middle) > spot.span.length() * 0.005, false, [&s, spot, middle] { s.perform (edits::forPartners (s.doc(), fades::moveCentre (s.doc(), spot, middle))); });
}

void addWarpMenu (PopupMenu& m, Session& s, const String& id)
{
    auto* c = s.doc().find (id);
    const bool audio = c != nullptr && c->type == "audio", on = audio && warp::isOn (*c);
    const auto change = [&s, id] (Changes (*make) (const Document&, const String&, double), double v) { return [&s, id, make, v] { s.performWarp (make (s.doc(), id, v)); }; };
    const auto ask = [&s, id] (const char* title, String now, Changes (*make) (const Document&, const String&, double), double low, double high)
    {
        return [&s, id, title, now, make, low, high]
        {
            askForName (title, now, [&s, id, make, low, high] (String text)
            {
                const auto v = text.replaceCharacter (',', '.').getDoubleValue();
                if (text.containsAnyOf ("0123456789") && v >= low && v <= high)
                    s.performWarp (make (s.doc(), id, v));
                else
                    s.showMessage ("A NUMBER FROM " + String (low) + " TO " + String (high) + ", PLEASE");
            });
        };
    };

    m.addItem ("Warp", audio, on, [&s, id, on] { s.performWarp (warp::setOn (s.doc(), id, ! on)); });
    m.addItem ("Find its tempo", audio, false, [&s, id] { s.detectTempo (id); });
    const auto tempo = on ? c->num ("tempo") : s.doc().tempo().bpmAt (c != nullptr ? c->num ("start") : 0.0);
    m.addItem ("Its tempo: " + String (tempo, 2) + "...", audio, false, ask ("Tempo of the clip itself", String (tempo, 2), warp::setTempo, 20, 400));
    m.addItem ("Twice as long", on && tempo * 2 <= 400, false, change (warp::setTempo, tempo * 2));
    m.addItem ("Half as long", on && tempo / 2 >= 20, false, change (warp::setTempo, tempo / 2));
    m.addItem ("Hits to the grid", audio && s.gridStep() > 0, false, [&s, id] { s.quantiseClip (id); });
    m.addItem ("Remove the warp markers", on && c->str ("pins").isNotEmpty(), false, [&s, id] { s.performWarp ({ Change::set (id, { { "pins", String() } }) }); });

    PopupMenu modes;
    const char* names[] { "Rhythmic", "Complex", "Re-pitch" };
    for (int i = 0; i < 3; ++i)
        modes.addItem (names[i], true, on && (int) c->num ("stretch") == i, [&s, id, i] { s.performWarp (warp::setMode (s.doc(), id, i)); });
    m.addSubMenu ("Sound", modes, audio);
}

void addClipMenu (PopupMenu& m, Session& s, const String& id)
{
    auto* c = s.doc().find (id);
    if (c == nullptr)
        return;
    // the clip is selected by now, alone or with others
    m.addItem ("Copy", [&s] { s.copySelection(); });
    m.addItem ("Paste", ! s.clipboard.isEmpty(), false, [&s] { s.pasteClips(); });
    m.addItem ("Cut", [&s] { s.cutSelection(); });
    m.addItem ("Mute", true, c->flag ("muted"), [&s, id] { toggleClipMute (s, id); });
    m.addSeparator();
    if (canTranspose (s, id))
        m.addCustomItem (-1, std::make_unique<TransposeRow> (s, id), nullptr, "Transpose");
    PopupMenu colours;
    std::vector<String> chosen { id };
    if (s.selectedClips.count (id) != 0)
        chosen.assign (s.selectedClips.begin(), s.selectedClips.end());
    tracks::addColoursTo (colours, s, chosen);
    m.addSubMenu ("Colour", colours);
    if (c->type != "audio")
    {
        const std::set<String> notes { chosen.begin(), chosen.end() };
        m.addSeparator();
        m.addItem ("Edit the notes", [&s, notes] { if (s.openNotes) s.openNotes (notes); });
        m.addItem ("Quantise", [&s, notes] { s.quantiseClips (notes); });
        m.addItem ("Quantise with...", [&s, notes]
        {
            const auto mouse = touch::place().roundToInt();
            CallOutBox::launchAsynchronously (std::make_unique<QuantisePanel> (s, [&s, notes] { return midi::notesIn (s.doc(), notes); }), Rectangle<int> (mouse.x - 2, mouse.y - 2, 4, 4), nullptr);
        });
        m.addItem ("Timing as played", [&s, notes] { s.perform (midi::restoreTiming (s.doc(), midi::notesIn (s.doc(), notes))); });
        m.addItem ("Export as .mid...", [&s, chosen] { tracks::exportMidi (s, chosen, false); });
        return;
    }
    m.addSeparator();
    PopupMenu w;
    addWarpMenu (w, s, id);
    m.addSubMenu ("Warp", w, true, nullptr, warp::isOn (*c));
    m.addItem ("Cut the silence out...", [&s] { if (s.onSilence) s.onSilence(); });
    m.addItem ("Clip gain to 0 dB", std::abs (c->num ("gain")) > 0.001, false, [&s, id] { s.perform ({ Change::set (id, { { "gain", 0 } }) }); });
    if (s.doc().drawnIn (c->str ("file")) != nullptr)           // the pencil
    {
        m.addSeparator();
        m.addItem ("Take away everything drawn in this sound", [&s, file = c->str ("file")] { s.perform (draw::restore (s.doc(), file)); });
    }
}
