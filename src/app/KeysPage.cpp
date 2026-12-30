#include "KeysPage.h"

using namespace juce;

namespace
{
constexpr int rowHeight = 26, headingHeight = 30, top = 86, bottom = 34;

const std::pair<const char*, const char*> mouse[]
{
    { "Upper half of a clip", "Select a range, also across tracks" },
    { "Lower half of a clip", "Move it. With Ctrl off the grid" },
    { "Alt and drag a clip", "Copy it" },
    { "Alt, Shift and drag a clip", "Slide the sound inside it" },
    { "Edges and upper corners", "Trim and fade" },
    { "Upper corner between two clips, pulled down", "Crossfade" },
    { "Ctrl and click on clips", "Select several. With Shift all up to there" },
    { "Right-click on a plugin or send", "Switch it off and on" },
    { "Drag a plugin or send", "Move it, also to another track. With Alt copy it" },
    { "Double-click on a knob or fader", "Back to the middle, or to 0 dB" },
    { "Double-click above the ruler", "A marker. Alt and click deletes one" },
    { "Drag in the ruler", "A range on all tracks, or the loop if it is on" },
    { "Right-click on an empty place", "Which track to create: audio, MIDI, aux, remote or a folder" },
    { "Ctrl and wheel", "Zoom. With Alt taller waves" },
    { "Drag a track by its panel", "Move it, or drop it on a folder" },
    { "Drag the top row of the mixer", "Into its own window and back" },
};

const std::pair<const char*, const char*> mouseForNotes[]
{
    { "Click on an empty place", "A note, with the pencil. Drag on to make it longer" },
    { "Ctrl or Shift and drag", "Select with a frame" },
    { "Double-click on a note", "Delete it" },
    { "Alt and drag a note", "Copy it" },
    { "Edges of a note", "Its beginning and its length" },
    { "Right-click on a note", "The menu NOTES: transpose, Retrig, legato and more" },
    { "Alt and wheel on a note with Retrig", "More or fewer repeats" },
    { "Alt and wheel elsewhere", "Height of the rows" },
    { "Ctrl and wheel", "Zoom" },
};
}

/** Draws all rows itself, and knows where it drew what. */
class KeysPage::List : public Component
{
public:
    explicit List (KeysPage& p) : page (p)
    {
        setWantsKeyboardFocus (true);
        build();
    }

    void build()
    {
        rows.clear();
        const auto wanted = page.search.getText().trim();
        bool heading = false;
        const auto addCommand = [&] (const String& group, const String& name)
        {
            const auto& all = map().of (name);
            if (! (wanted.isEmpty() || name.containsIgnoreCase (wanted) || std::any_of (all.begin(), all.end(), [&] (auto& k) { return keys::nameOf (k).containsIgnoreCase (wanted); })))
                return;
            if (! std::exchange (heading, true))
                rows.push_back ({ group, {}, true });
            rows.push_back ({ name, {}, false });
        };
        const bool forNotes = page.which.get() == 1;
        if (forNotes)
            for (auto& n : page.commands.notes)
                addCommand ("NOTES", n.name);
        else
            for (auto& m : page.commands.menus)
            {
                heading = false;
                for (auto& i : m.items)
                    if (i.run)
                        addCommand (m.name, i.name);
            }
        heading = false;
        const auto addMouse = [&] (const char* what, const char* does)
        {
            if (wanted.isEmpty() || String (what).containsIgnoreCase (wanted) || String (does).containsIgnoreCase (wanted))
            {
                if (! std::exchange (heading, true))
                    rows.push_back ({ "MOUSE", {}, true });
                rows.push_back ({ what, does, false });
            }
        };
        if (forNotes)
            for (auto& [what, does] : mouseForNotes)
                addMouse (what, does);
        else
            for (auto& [what, does] : mouse)
                addMouse (what, does);
        layOut();
    }

    void layOut()
    {
        spots.clear();
        int y = 0;
        for (auto& r : rows)
        {
            r.y = y;
            y += r.heading ? headingHeight : rowHeight;
            if (r.heading || r.does.isNotEmpty())
                continue;
            int x = nameWidth();
            const auto add = [&] (What what, const String& label, const KeyPress& key = {})
            {
                const auto w = 16 + (int) std::ceil (GlyphArrangement::getStringWidth (look::font (11), label));
                spots.push_back ({ what, r.name, label, key, { x, r.y + 3, w, rowHeight - 6 } });
                x += w + 5;
            };
            for (auto& k : map().of (r.name))
            {
                const bool here = r.name == command && old.isValid() && keys::same (k, old);
                add (here ? What::waiting : What::key, here ? String ("PRESS THE KEYS") : keys::nameOf (k), k);
                if (here)
                    add (What::remove, "REMOVE", k);
            }
            if (r.name == command && ! old.isValid())
                add (What::waiting, "PRESS THE KEYS");
            else
                add (What::add, "+");
            if (map().isChanged (r.name))
                add (What::reset, "RESET");
        }
        setSize (jmax (100, getWidth()), jmax (y + 8, 40));
        repaint();
    }

    void paint (Graphics& g) override
    {
        const auto clip = g.getClipBounds();
        for (auto& r : rows)
        {
            if (r.y > clip.getBottom() || r.y + headingHeight < clip.getY())
                continue;
            if (r.heading)
            {
                g.setColour (look::lit);
                g.setFont (look::font (11));
                g.drawText (r.name, 10, r.y + 8, getWidth(), headingHeight - 8, Justification::centredLeft);
                continue;
            }
            g.setColour (look::text);
            g.setFont (look::font (12.5f));
            g.drawText (r.name, 10, r.y, nameWidth() - 14, rowHeight, Justification::centredLeft);
            if (r.does.isNotEmpty())
            {
                g.setColour (look::dim);
                g.drawText (r.does, nameWidth(), r.y, getWidth() - nameWidth() - 8, rowHeight, Justification::centredLeft);
            }
            g.setColour (look::outline);
            g.drawHorizontalLine (r.y + rowHeight - 1, 10, (float) getWidth() - 8);
        }
        g.setFont (look::font (11));
        for (auto& s : spots)
        {
            const bool over = s.area.contains (getMouseXYRelative()), waiting = s.what == What::waiting, quiet = s.what == What::add || s.what == What::reset;
            const auto r = s.area.toFloat();
            g.setColour (waiting ? look::lit : quiet ? look::panelDark : look::control);
            g.fillRoundedRectangle (r, look::corner);
            g.setColour (over && ! waiting ? look::lit : look::outline);
            g.drawRoundedRectangle (r.reduced (0.5f), look::corner, 1);
            g.setColour (waiting ? look::background : s.what == What::remove ? look::red : quiet ? look::faint : map().isChanged (s.command) ? look::lit : look::dim);
            g.drawText (s.label, s.area, Justification::centred);
        }
    }

    void mouseMove (const MouseEvent&) override     { repaint(); }
    void mouseExit (const MouseEvent&) override     { repaint(); }

    void mouseDown (const MouseEvent& e) override
    {
        for (auto& s : std::vector<Spot> (spots))
            if (s.area.contains (e.getPosition()))
            {
                switch (s.what)
                {
                    case What::key:         return wait (s.command, s.key);
                    case What::add:         return wait (s.command, {});
                    case What::remove:      map().remove (s.command, s.key); page.say (s.label.isEmpty() ? String() : keys::nameOf (s.key) + " does nothing now"); break;
                    case What::reset:       map().reset (s.command); page.say ({}); break;
                    case What::waiting:     break;
                }
                break;
            }
        stop();
    }

    bool keyPressed (const KeyPress& k) override
    {
        if (command.isEmpty())
            return false;
        const auto now = keys::pressed (k);
        if (now.getKeyCode() == KeyPress::escapeKey)
            page.say ({});
        else
        {
            const auto before = map().assign (command, now, old);
            page.say (before.isEmpty() ? keys::nameOf (now) + ": " + command : keys::nameOf (now) + " was \"" + before + "\". Now it is only \"" + command + "\"");
        }
        stop();
        return true;
    }

    void focusLost (FocusChangeType) override       { stop(); }
    void stop()                                     { command = {}; old = {}; layOut(); }
    bool isWaiting() const                          { return command.isNotEmpty(); }

private:
    enum class What { key, add, remove, reset, waiting };
    struct Row
    {
        String name, does;
        bool heading;
        int y = 0;
    };
    struct Spot
    {
        What what;
        String command, label;
        KeyPress key;
        Rectangle<int> area;
    };
    KeysPage& page;
    Keymap& map() const         { return page.map(); }
    std::vector<Row> rows;
    std::vector<Spot> spots;
    String command;             ///< waits for a key
    KeyPress old;               ///< the one that goes for it, or none

    int nameWidth() const       { return 280; }

    void wait (const String& c, const KeyPress& k)
    {
        command = c;
        old = k;
        grabKeyboardFocus();
        page.say ("Press the new keys. Esc: leave it as it is");
        layOut();
    }
};

KeysPage::KeysPage (Commands& c) : commands (c)
{
    list = std::make_unique<List> (*this);
    search.setTextToShowWhenEmpty ("Search for a command or a key", look::faint);
    search.setFont (look::font (13));
    search.onTextChange = [this] { list->build(); };
    search.onEscapeKey = [this] { search.clear(); list->build(); };
    resetAll.onClick = [this] { map().resetAll(); say ("The keys of this list are as they were"); list->stop(); };
    for (int i = 0; i < (int) commands.keymap.sets().size(); ++i)
        set.addItem ("Keys as in " + commands.keymap.sets()[(size_t) i].name, i + 1);
    showSet();
    set.setTooltip ("The keys of another program. What you change is kept for each of them");
    set.onChange = [this]
    {
        const auto& chosen = commands.keymap.sets()[(size_t) jmax (0, set.getSelectedItemIndex())];
        commands.useSet (chosen.id);
        say ("Now the keys are as in " + chosen.name + ". Your own changes to them are kept");
        list->stop();
    };
    which.set (0);
    which.onChange = [this] (int) { say ({}); list->stop(); list->build(); };
    view.setViewedComponent (list.get(), false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (8);
    for (auto* x : std::initializer_list<Component*> { &set, &which, &search, &resetAll, &view })
        addAndMakeVisible (x);
    setSize (720, 700);
}

KeysPage::~KeysPage() = default;

void KeysPage::showSet()
{
    for (int i = 0; i < (int) commands.keymap.sets().size(); ++i)
        if (commands.keymap.sets()[(size_t) i].id == commands.keymap.currentSet())
            set.setSelectedId (i + 1, dontSendNotification);
}

void KeysPage::say (const String& s)
{
    message = s;
    repaint();
}

void KeysPage::paint (Graphics& g)
{
    g.fillAll (look::background);
    g.setFont (look::font (11.5f));
    g.setColour (message.isEmpty() ? look::dim : look::lit);
    g.drawFittedText (message.isEmpty() ? String ("Click a key to change it, + to add one. Bright: changed by you") : message,
                      getLocalBounds().removeFromBottom (bottom).reduced (14, 0), Justification::centredLeft, 1);
}

void KeysPage::resized()
{
    auto r = getLocalBounds();
    auto head = r.removeFromTop (top).reduced (12, 12);
    auto upper = head.removeFromTop (28);
    which.setBounds (upper.removeFromRight (200));
    upper.removeFromRight (8);
    set.setBounds (upper);
    head.removeFromTop (6);
    resetAll.setBounds (head.removeFromRight (90));
    head.removeFromRight (8);
    search.setBounds (head);
    r.removeFromBottom (bottom);
    view.setBounds (r.reduced (4, 0));
    list->setSize (view.getMaximumVisibleWidth(), list->getHeight());
    list->layOut();
}
