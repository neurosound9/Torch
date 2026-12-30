#include "OscPage.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int rowHeight = 34, titleHeight = 44, margin = 12;

/** Two sheets, one behind the other. */
struct CopyIcon : Button
{
    CopyIcon() : Button ("copy") { setWantsKeyboardFocus (false); }
    void paintButton (Graphics& g, bool over, bool down) override
    {
        g.setColour (isEnabled() ? (over || down ? look::lit : look::text) : look::dim.withAlpha (0.4f));
        const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (14, 16);
        g.drawRoundedRectangle (r.withTrimmedRight (4).withTrimmedBottom (4), look::corner, 1.2f);
        const auto front = r.withTrimmedLeft (4).withTrimmedTop (4);
        g.setColour (look::panel);
        g.fillRoundedRectangle (front, look::corner);
        g.setColour (isEnabled() ? (over || down ? look::lit : look::text) : look::dim.withAlpha (0.4f));
        g.drawRoundedRectangle (front, look::corner, 1.2f);
    }
};

struct Field : Label
{
    Field (const String& tip, bool port)
    {
        setEditable (true);
        setFont (look::font (12));
        setJustificationType (Justification::centred);
        setColour (backgroundColourId, look::background);
        setColour (outlineColourId, look::dim.withAlpha (0.35f));
        setTooltip (tip);
        onEditorShow = [this, port]
        {
            if (auto* e = getCurrentTextEditor())
            {
                e->setInputRestrictions (port ? 5 : 60, port ? "0123456789" : String());
                e->selectAll();
            }
        };
    }
};
}

class OscPage::Row : public Component
{
public:
    Row (Session& s, OscRow r) : session (s), id (r.id), in (r.in),
        ip (r.in ? "Who sends: the address of the other computer, or ANY. 127.0.0.1 is this one" : "Who gets it: the address of the other computer. 127.0.0.1 is this one", false),
        port (r.in ? "The port where TORCH listens for this" : "The port where the other program listens", true)
    {
        for (auto* c : std::initializer_list<Component*> { &control, &ip, &port, &copy, &remove })
            addAndMakeVisible (c);
        if (in)
            addAndMakeVisible (thru);
        ip.onTextChange = [this] { change ([this] (OscRow& x) { const auto t = ip.getText().trim(); x.ip = t.equalsIgnoreCase ("any") ? String() : t; }); };
        port.onTextChange = [this] { change ([this] (OscRow& x) { if (const int p = port.getText().getIntValue(); p > 0 && p < 65536) x.port = p; }); };
        control.onClick = [this] { choose(); };
        thru.onClick = [this] { toggleThru(); };
        copy.onClick = [this]
        {
            const auto a = addresses (row());
            SystemClipboard::copyTextToClipboard (a);
            session.showMessage ("COPIED: " + a.upToFirstOccurrenceOf ("\n", false, false), 3000);
        };
        remove.onClick = [this]
        {
            auto rows = session.oscRows();
            std::erase_if (rows, [this] (auto& x) { return x.id == id || x.from == id; });
            for (auto& x : rows)
                if (x.id == row().from)
                    x.thru = false;
            session.setOscRows (rows);
        };
        refresh();
    }

    static String addresses (const OscRow& r)
    {
        return r.kind == OscRow::control ? r.address
             : r.kind == OscRow::clock ? String ("/torch/play\n/torch/stop\n/torch/bpm\n/torch/beat")
             : r.kind == OscRow::everything ? String ("/torch/play\n/torch/record\n/torch/bpm\n/torch/beat\n/torch/track/1/volume\n/torch/track/1/pan\n/torch/track/1/mute\n/torch/track/1/solo\n/torch/track/1/rec\n/torch/master/volume") : String();
    }

    void refresh()
    {
        const auto r = row();
        const auto name = session.nameOfOsc (r);
        control.setButtonText (name.isEmpty() ? String ("CHOOSE") : name);
        control.setColour (TextButton::textColourOffId, name.isEmpty() ? look::lit : look::text);
        control.setEnabled (r.from.isEmpty());
        if (! ip.isBeingEdited())       ip.setText (r.ip.isEmpty() ? String (in ? "ANY" : "IP") : r.ip, dontSendNotification);
        if (! port.isBeingEdited())     port.setText (String (r.port), dontSendNotification);
        thru.setToggleState (r.thru, dontSendNotification);
        const auto a = addresses (r);
        copy.setEnabled (a.isNotEmpty());
        copy.setTooltip (a.isEmpty() ? String() : "Copy the address\n" + a);
        problem = session.oscProblem (r);
        if (! in && r.from.isNotEmpty())
            for (auto& x : session.oscRows())
                if (x.id == r.from && x.ip.isNotEmpty() && x.ip == r.ip)
                    problem = "The same computer that sends it: nothing goes back there";
        repaint();
    }

    void paint (Graphics& g) override
    {
        g.setColour (look::dim.withAlpha (0.18f));
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        g.setColour (look::dim);
        g.setFont (look::font (10));
        g.drawText (in ? "FROM" : "TO", ip.getX() - 40, 0, 36, getHeight(), Justification::centredLeft);
        g.drawText ("PORT", port.getX() - 36, 0, 34, getHeight(), Justification::centredLeft);
        g.drawText (in ? "TO" : "FROM", control.getX() - 40, 0, 36, getHeight(), Justification::centredLeft);
        if (row().from.isNotEmpty())
        {
            g.setColour (look::warn);
            g.drawText ("THRU", copy.getRight() + 6, 0, 40, getHeight(), Justification::centredLeft);
        }
        if (problem.isNotEmpty())
        {
            g.setColour (look::red);
            g.fillEllipse (Rectangle<float> (6, 6).withCentre ({ 5.0f, (float) getHeight() / 2 }));
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 5);
        remove.setBounds (r.removeFromRight (26));
        r.removeFromRight (6);
        auto right = r.removeFromRight (90);
        const auto wide = r.getWidth() - 300;
        const auto place = [&] (Component& c, int w) { r.removeFromLeft (44); c.setBounds (r.removeFromLeft (w)); };
        if (in)
        {
            place (ip, 126);
            r.removeFromLeft (-6);
            place (port, 62);
            place (control, jmax (120, wide));
        }
        else
        {
            place (control, jmax (120, wide));
            place (ip, 126);
            r.removeFromLeft (-6);
            place (port, 62);
        }
        right.removeFromLeft (6);
        copy.setBounds (right.removeFromLeft (26));
        right.removeFromLeft (4);
        thru.setBounds (right);
    }
    String getTip() const       { return problem; }

    Session& session;
    const String id;
    const bool in;

private:
    look::Button control { "", look::text, "What it is about. Click, then click a control anywhere in TORCH, or turn a knob in a plugin" };
    Field ip, port;
    CopyIcon copy;
    look::Button thru { "THRU", look::lit, "What comes in here also goes on to another program: a line for it appears below, set its address there" };
    look::Button remove { "x", look::red, "Take this line away" };
    String problem;

    OscRow row() const
    {
        for (auto& r : session.oscRows())
            if (r.id == id)
                return r;
        return {};
    }

    static void changeRow (Session& s, const String& id, const std::function<void (OscRow&)>& f)
    {
        auto rows = s.oscRows();
        OscRow now;
        for (auto& r : rows)
            if (r.id == id)
            {
                f (r);
                now = r;
            }
        for (auto& r : rows)
            if (r.from == id && r.from.isNotEmpty())
            {
                r.kind = now.kind;
                r.target = now.target;
                r.address = now.address;
            }
        s.setOscRows (rows);
    }
    void change (const std::function<void (OscRow&)>& f)        { changeRow (session, id, f); }

    void choose()
    {
        PopupMenu m;
        auto& s = session;
        m.addItem ("Click a control or turn a knob", [&s, i = id, window = SafePointer<Component> (getTopLevelComponent())]
        {
            s.pickControl ([&s, i, window] (const automation::Target& t)
            {
                changeRow (s, i, [&] (OscRow& r)
                {
                    r.kind = OscRow::control;
                    r.target = t;
                    r.address = {};
                    r.address = s.oscAddressFor (t);
                });
                s.showMessage (s.nameOfControl (t).toUpperCase() + " IS CONNECTED", 3000);
                if (window != nullptr)
                    window->toFront (true);
            });
        });
        m.addSeparator();
        const auto kind = [&s, i = id] (int k) { return [&s, i, k] { changeRow (s, i, [k] (OscRow& r) { r.kind = k; r.target = {}; r.address = {}; }); }; };
        const auto now = row().kind;
        const auto taken = in ? s.externalTakenBy() : String();
        m.addItem (taken.isEmpty() ? String ("CLOCK") : "CLOCK: " + taken + " has external sync", taken.isEmpty(), now == OscRow::clock, kind (OscRow::clock));
        m.addItem ("EVERYTHING", true, now == OscRow::everything, kind (OscRow::everything));
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (control));
    }

    void toggleThru()
    {
        auto rows = session.oscRows();
        OscRow mine;
        for (auto& r : rows)
            if (r.id == id)
            {
                r.thru = ! r.thru;
                mine = r;
            }
        if (mine.thru)
            rows.push_back ({ newId(), false, mine.kind, mine.target, mine.address, {}, 9001, false, id });
        else
            std::erase_if (rows, [this] (auto& r) { return r.from == id; });
        session.setOscRows (rows);
    }
};

//==============================================================================
OscPage::OscPage (Session& s) : session (s)
{
    view.setViewedComponent (&list, false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (8);
    addAndMakeVisible (view);
    addAndMakeVisible (onOff);
    list.addAndMakeVisible (addIn);
    list.addAndMakeVisible (addOut);
    onOff.onClick = [this] { session.setOscOn (! session.isOscOn()); };
    addIn.onClick = [this] { add (true); };
    addOut.onClick = [this] { add (false); };
    session.addChangeListener (this);
    startTimer (1000);
    timerCallback();
}

OscPage::~OscPage()     { session.removeChangeListener (this); }

void OscPage::add (bool in)
{
    auto rows = session.oscRows();
    // most have one other program, so the last address and port are a good guess
    OscRow r { newId(), in, OscRow::nothing, {}, {}, in ? String() : String ("127.0.0.1"), in ? 9000 : 9001 };
    for (auto& x : rows)
        if (x.in == in && x.from.isEmpty())
        {
            r.ip = x.ip;
            r.port = x.port;
        }
    rows.push_back (r);
    if (! session.isOscOn() && rows.size() == 1)
        session.setOscOn (true);
    session.setOscRows (rows);
}

void OscPage::timerCallback()
{
    onOff.setToggleState (session.isOscOn(), dontSendNotification);
    String now;
    for (auto& r : session.oscRows())
        now << r.id << (int) r.in;
    if (std::exchange (seen, now) != now || list.getHeight() == 0)
        build();
    for (auto* rows : { &list.in, &list.out })
        for (auto* r : *rows)
            r->refresh();
    list.setAlpha (session.isOscOn() ? 1.0f : 0.55f);
}

void OscPage::build()
{
    list.in.clear();
    list.out.clear();
    for (auto& r : session.oscRows())
        list.addAndMakeVisible ((r.in ? list.in : list.out).add (new Row (session, r)));
    layOut();
}

void OscPage::show (bool in)
{
    if (std::exchange (list.showsIn, in) == in)
        return;
    view.setViewPosition (0, 0);
    layOut();
}

void OscPage::layOut()
{
    const int w = view.getMaximumVisibleWidth();
    if (w <= 0)
        return;
    int y = margin;
    for (auto [rows, button, in] : { std::tuple (&list.in, &addIn, true), std::tuple (&list.out, &addOut, false) })
    {
        const bool shown = in == list.showsIn;
        button->setVisible (shown);
        for (auto* r : *rows)
            r->setVisible (shown);
        if (! shown)
            continue;
        button->setBounds (w - margin - 14 - 80, y + 9, 80, 24);
        y += titleHeight;
        for (auto* r : *rows)
        {
            r->setBounds (margin + 14, y, w - 2 * margin - 28, rowHeight);
            y += rowHeight;
        }
        y += (rows->isEmpty() ? 34 : 10) + margin;
    }
    list.setSize (w, y);
    list.repaint();
}

void OscPage::List::paint (Graphics& g)
{
    const auto panel = [&] (const String& title, const String& what, int top, int bottom, bool empty)
    {
        look::drawPanel (g, Rectangle<int> (margin, top, getWidth() - 2 * margin, bottom - top).toFloat());
        g.setFont (look::font (12));
        g.setColour (look::lit);
        g.fillEllipse ((float) margin + 14, (float) top + 17, 6, 6);
        g.setColour (look::text);
        g.drawText (title, margin + 28, top + 10, 400, 20, Justification::left);
        if (empty)
        {
            g.setColour (look::dim);
            g.drawText (what, margin + 16, top + titleHeight, getWidth() - 60, 20, Justification::left);
        }
    };
    if (showsIn)
        panel ("OSC IN", "ROUTE makes a line: from another program to a fader, a button or a knob here", margin, getHeight() - margin, in.isEmpty());
    else
        panel ("OSC OUT", "ROUTE makes a line: from a fader, a button or a knob here to another program", margin, getHeight() - margin, out.isEmpty());
}

void OscPage::paint (Graphics& g)       { g.fillAll (look::background); }

void OscPage::resized()
{
    onOff.setBounds (margin, 0, 60, 26);
    view.setBounds (getLocalBounds().withTrimmedTop (28));
    layOut();
}
