#include "MapOverlay.h"
#include "TrackTools.h"
#include "../core/Pads.h"
#include "Mixer.h"
#include "../core/Routing.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

void askForName (const String& title, const String& current, std::function<void (String)> done)
{
    auto* w = new AlertWindow (title, {}, MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", current);
    w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    w->enterModalState (true, ModalCallbackFunction::create ([w, done] (int result)
    {
        if (const auto text = w->getTextEditorContents ("name").trim(); result == 1 && text.isNotEmpty())
            done (text);
    }), true);
    // the system gives a new window the keyboard a little later, so ask again then
    for (const int wait : { 0, 120, 400 })
        Timer::callAfterDelay (wait, [safe = Component::SafePointer<AlertWindow> (w)]
        {
            if (auto* e = safe != nullptr ? safe->getTextEditor ("name") : nullptr; e != nullptr && ! e->hasKeyboardFocus (true))
            {
                safe->toFront (true);
                e->grabKeyboardFocus();
            }
        });
}

//==============================================================================
String tracks::nameOf (const Session& s, const String& id)
{
    auto* t = s.doc().find (id);
    return t != nullptr ? t->str ("name") : String();
}

void tracks::addNewTo (PopupMenu& m, Session& s)
{
    m.addSectionHeader ("NEW TRACK");
    for (auto& [kind, text] : { std::pair ("audio", "Audio track"), std::pair ("midi", "MIDI track"), std::pair ("pads", "Rack track"), std::pair ("aux", "Aux track") })
        m.addItem (text, [&s, k = String (kind)] { add (s, k); });
    m.addItem ("Remote track", [&s] { s.addRemote(); });
    m.addItem ("Folder", [&s] { putInFolder (s, {}); });
    m.addSeparator();
    m.addItem ("Several at once...", [&s] { askForSeveral (s); });
}

namespace
{
/** Kind, number, and for audio mono or stereo. */
class SeveralPanel : public Component
{
public:
    explicit SeveralPanel (Session& s) : session (s)
    {
        for (auto* c : std::initializer_list<Component*> { &kind, &less, &number, &more, &width, &make })
            addAndMakeVisible (c);
        number.setFont (look::font (15));
        number.setEditable (true);
        number.setJustificationType (Justification::centred);
        number.setColour (Label::backgroundColourId, look::control);
        number.setTooltip ("How many. Click to type");
        number.onTextChange = [this] { set (number.getText().getIntValue()); };
        less.onClick = [this] { set (count - 1); };
        more.onClick = [this] { set (count + 1); };
        kind.onChange = [this] (int i) { width.setVisible (i == 0); };
        make.onClick = [this]
        {
            const char* const kinds[] { "audio", "midi", "aux", "pads" };
            tracks::addSeveral (session, kinds[jlimit (0, 3, kind.get())], count, width.get() == 1);
            if (auto* box = findParentComponentOfClass<CallOutBox>())
                box->dismiss();
        };
        set (4);
        setSize (300, 132);
    }

    void paint (Graphics& g) override
    {
        g.setColour (look::text);
        g.setFont (look::font (12));
        g.drawText ("NEW TRACKS", 12, 8, 200, 18, Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 8);
        r.removeFromTop (22);
        kind.setBounds (r.removeFromTop (26));
        r.removeFromTop (6);
        auto row = r.removeFromTop (26);
        less.setBounds (row.removeFromLeft (28));
        number.setBounds (row.removeFromLeft (46).reduced (3, 0));
        more.setBounds (row.removeFromLeft (28));
        row.removeFromLeft (10);
        width.setBounds (row);
        r.removeFromTop (8);
        make.setBounds (r.removeFromTop (26));
    }

private:
    Session& session;
    look::Choice kind { { "AUDIO", "MIDI", "AUX", "RACK" }, "What kind of track" }, width { { "MONO", "STEREO" }, "What they record from: one input of the sound card, or two" };
    look::Button less { "-", look::text, "One less" }, more { "+", look::text, "One more" }, make { "CREATE", look::lit, "All of them, below the selected track" };
    Label number;
    int count = 0;
    void set (int n)
    {
        count = jlimit (1, 64, n);
        number.setText (String (count), dontSendNotification);
    }
};
}

void tracks::askForSeveral (Session& s)
{
    const auto mouse = touch::place().roundToInt();
    CallOutBox::launchAsynchronously (std::make_unique<SeveralPanel> (s), Rectangle<int> (mouse.x - 2, mouse.y - 2, 4, 4), nullptr);
}

void tracks::exportMidi (Session& s, const std::vector<String>& clips, bool fromStart)
{
    String name = "MIDI";
    for (auto& id : clips)
        if (auto* c = s.doc().find (id))
        {
            auto* holder = s.doc().find (c->parent());
            if (holder != nullptr && holder->type == "playlist")
                holder = s.doc().find (holder->parent());
            name = clips.size() == 1 && ! fromStart ? c->str ("name") : holder != nullptr ? holder->str ("name") : name;
            break;
        }
    static std::unique_ptr<FileChooser> chooser;
    const File last (s.preference ("midiFolder"));
    const auto folder = last.isDirectory() ? last : s.ownProjects();
    chooser = std::make_unique<FileChooser> ("Export as a MIDI file", folder.getChildFile (File::createLegalFileName (name) + ".mid"), "*.mid");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting,
                          [safe = WeakReference<Session> (&s), clips, fromStart] (const FileChooser& c)
    {
        if (safe == nullptr || c.getResult() == File())
            return;
        const auto to = c.getResult().withFileExtension ("mid");
        safe->setPreference ("midiFolder", to.getParentDirectory().getFullPathName());
        safe->showMessage (writeMidiFile (safe->doc(), clips, fromStart, to) ? "WRITTEN: " + to.getFileName() : "THE FILE COULD NOT BE WRITTEN");
    });
}

PopupMenu tracks::sidechainMenu (Session& s, const String& insert)
{
    PopupMenu m;
    auto* i = s.doc().find (insert);
    if (i == nullptr)
        return m;
    const auto now = i->str ("keyFrom");
    m.addItem ("None", true, now.isEmpty(), [&s, insert] { s.perform (edits::setSidechain (s.doc(), insert, {})); });
    m.addSeparator();
    for (auto& p : routing::tree (s.doc()))
        if (const auto id = p.track->id; id != i->parent() && ! routing::isRemote (*p.track))
            m.addItem (String::repeatedString ("   ", p.depth) + p.track->str ("name"), id == now || ! edits::setSidechain (s.doc(), insert, id).empty(), id == now,
                       [&s, insert, id] { s.perform (edits::setSidechain (s.doc(), insert, id)); });
    return m;
}

SidechainButton::SidechainButton (Session& s, String insert)
    : look::Button ({}, look::lit, "Sidechain: another track controls this plugin, as when a kick makes the bass quieter. That track can be muted and still does it"), session (s), insertId (std::move (insert))
{
    onClick = [this] { tracks::sidechainMenu (session, insertId).showMenuAsync (PopupMenu::Options().withTargetComponent (*this).withDeletionCheck (*this)); };
    refresh();
}

void SidechainButton::refresh()
{
    auto* i = session.doc().find (insertId);
    const auto from = i != nullptr ? i->str ("keyFrom") : String();
    const auto name = session.doc().find (from) != nullptr ? tracks::nameOf (session, from) : String();
    setVisible (name.isNotEmpty() || session.engine().hasSidechain (insertId));
    setButtonText (name.isEmpty() ? String ("SIDECHAIN") : "FROM " + name.toUpperCase());
    setToggleState (name.isNotEmpty(), dontSendNotification);
}

PopupMenu tracks::newMenu (Session& s)
{
    PopupMenu m;
    addNewTo (m, s);
    return m;
}

String tracks::add (Session& s, const String& kind)      { return addSeveral (s, kind, 1, false); }

String tracks::addSeveral (Session& s, const String& kind, int wanted, bool stereo)
{
    const auto& d = s.doc();
    if (wanted < 1 || s.mayNot())
        return {};
    int count = 0;
    for (auto* t : d.tracks())
        count += (kind == "pads" ? routing::isRack (*t) : t->str ("kind") == kind && ! routing::isRack (*t) && ! pads::isPad (d, t->id)) ? 1 : 0;
    Changes changes;
    std::vector<String> ids;
    {
        auto scratch = d;
        for (int i = 0; i < wanted; ++i)
        {
            const auto name = (kind == "midi" ? "MIDI " : kind == "aux" ? "Aux " : kind == "pads" ? "Rack " : "Audio ") + String (++count);
            ids.push_back ({});
            const auto one = edits::addTrack (scratch, kind, name, &ids.back());
            scratch.apply ({ "scratch", {}, one });
            changes.insert (changes.end(), one.begin(), one.end());
        }
    }

    // below the selected track instead of at the very end
    if (auto* at = d.find (s.selectedTrack); at != nullptr && at->type == "track" && at->id != Document::masterId)
    {
        auto scratch = d;
        scratch.apply ({ "scratch", {}, changes });
        if (auto* rack = pads::rackOf (d, at->id))
            at = rack;                  // only pads go into it
        const bool folder = at->str ("kind") == "folder";
        const auto within = folder ? std::vector<String>() : routing::inside (d, at->id);
        const auto into = folder ? at->id : routing::folderOf (d, at->id);
        String next;
        bool passed = false;
        for (auto& p : routing::tree (d))
        {
            if (passed && std::find (within.begin(), within.end(), p.track->id) == within.end())
            {
                next = p.track->id;
                break;
            }
            passed = passed || p.track->id == at->id;
        }
        const auto move = edits::moveTracks (scratch, ids, folder || routing::folderOf (d, next) != into ? String() : next, into);
        changes.insert (changes.end(), move.begin(), move.end());
    }
    s.perform (changes);
    if (kind == "audio" && stereo)
        for (auto& input : s.inputs())
            if (! input.midi && input.stereo)
            {
                for (auto& id : ids)
                    s.setInput (id, input.id);
                break;
            }
    s.select (ids.front(), {});
    for (auto& id : ids)
        s.selectedTracks.insert (id);
    s.sendChangeMessage();
    if (kind == "pads" && wanted == 1 && s.openPads)
        s.openPads (ids.front());
    return ids.front();
}

void tracks::putInFolder (Session& s, const std::vector<String>& ids)
{
    int count = 1;
    for (auto* t : s.doc().tracks())
        count += t->str ("kind") == "folder" ? 1 : 0;
    String id;
    s.perform (edits::putInFolder (s.doc(), ids, "Folder " + String (count), &id));
    s.select (id, {});
    rename (s, id);
}

void tracks::group (Session& s, const std::vector<String>& ids)
{
    if (ids.size() < 2)
        return s.showMessage ("SELECT AT LEAST TWO TRACKS: CTRL OR SHIFT AND CLICK");
    int count = 1;
    for (auto& [id, e] : s.doc().all())
        count += e.type == "group" ? 1 : 0;
    s.perform (edits::groupTracks (s.doc(), ids, "VCA Group " + String (count)));
    if (auto* t = ids.empty() ? nullptr : s.doc().find (ids.front()))
        renameGroup (s, t->str ("group"));
}

void tracks::renameGroup (Session& s, const String& id)
{
    if (auto* g = s.doc().find (id); g != nullptr && g->type == "group")
        askForName ("Name of the VCA Group", g->str ("name"), [&s, id] (String n) { s.perform ({ Change::set (id, { { "name", n } }) }); });
}

void tracks::duplicate (Session& s, const std::vector<String>& ids)     { s.perform (edits::duplicateTracks (s.doc(), ids)); }
void tracks::remove (Session& s, const std::vector<String>& ids)        { s.perform (edits::deleteTracks (s.doc(), ids)); }

void tracks::rename (Session& s, const String& id)
{
    if (s.doc().find (id) != nullptr && id != Document::masterId)
        askForName ("Rename track", nameOf (s, id), [&s, id] (String n) { s.perform ({ Change::set (id, { { "name", n } }) }); });
}

/** Any colour at all. What it stands on shows it at once, and all of it is one step for undo. */
class ColourPicker : public Component, private ChangeListener
{
public:
    ColourPicker (Session& s, std::vector<String> i, Colour now) : session (s), ids (std::move (i)), step ("colour " + newId())
    {
        selector.setCurrentColour (now, dontSendNotification);
        selector.addChangeListener (this);
        addAndMakeVisible (selector);
        setSize (260, 280);
    }
    ~ColourPicker() override        { selector.removeChangeListener (this); }
    void resized() override         { selector.setBounds (getLocalBounds()); }

private:
    Session& session;
    const std::vector<String> ids;
    const String step;
    ColourSelector selector { ColourSelector::showColourAtTop | ColourSelector::editableColour | ColourSelector::showColourspace };

    void changeListenerCallback (ChangeBroadcaster*) override
    {
        Changes c;
        for (auto& id : ids)
            if (session.doc().find (id) != nullptr)
                c.push_back (Change::set (id, { { "colour", (double) (anyColour + (int) (selector.getCurrentColour().getARGB() & 0xffffff)) } }));
        session.perform (c, step);
    }
};

/** A column for every colour: itself on top, and its six shades from light to dark below. */
class Palette : public PopupMenu::CustomComponent
{
public:
    Palette (int n, std::function<void (int)> c) : PopupMenu::CustomComponent (false), now (n), choose (std::move (c)) {}

    void getIdealSize (int& w, int& h) override     { w = columns * cell + 2 * edge; h = rows * cell + 2 * edge + gap; }

    void paint (Graphics& g) override
    {
        for (int c = 0; c < columns; ++c)
            for (int r = 0; r < rows; ++r)
            {
                const auto place = area (c, r).toFloat();
                g.setColour (colourOf (c, r));
                g.fillRoundedRectangle (place.reduced (over == Point<int> (c, r) ? 0.0f : 1.5f), look::corner);
                if (numberOf (c, r) == now)
                {
                    g.setColour (look::textOn (colourOf (c, r)));
                    g.drawRoundedRectangle (place.reduced (4), look::corner, 2);
                }
            }
    }

    void mouseMove (const MouseEvent& e) override       { setOver (at (e.getPosition())); }
    void mouseDrag (const MouseEvent& e) override       { setOver (at (e.getPosition())); }
    void mouseExit (const MouseEvent&) override         { setOver ({ -1, -1 }); }
    void mouseUp (const MouseEvent& e) override
    {
        const auto p = at (e.getPosition());
        if (p.x < 0)
            return;
        choose (numberOf (p.x, p.y));
        triggerMenuItem();
    }

private:
    static constexpr int columns = numTrackColours, rows = 1 + numTrackShades, cell = 19, edge = 10, gap = 6;
    const int now;
    const std::function<void (int)> choose;
    Point<int> over { -1, -1 };

    static Rectangle<int> area (int c, int r)       { return { edge + c * cell, edge + r * cell + (r > 0 ? gap : 0), cell, cell }; }
    static int numberOf (int c, int r)              { return anyColour + trackShade (c, r); }
    static Colour colourOf (int c, int r)           { return look::track (numberOf (c, r)); }
    static Point<int> at (Point<int> p)
    {
        for (int c = 0; c < columns; ++c)
            for (int r = 0; r < rows; ++r)
                if (area (c, r).contains (p))
                    return { c, r };
        return { -1, -1 };
    }
    void setOver (Point<int> p)
    {
        if (std::exchange (over, p) != p)
            repaint();
    }
};

void tracks::addColoursTo (PopupMenu& m, Session& s, const std::vector<String>& ids)
{
    auto* first = ids.empty() ? nullptr : s.doc().find (ids.front());
    const auto now = first != nullptr ? (int) first->num ("colour") : 0;
    const bool clips = first != nullptr && (first->type == "audio" || first->type == "midi");
    const auto set = [weak = WeakReference<Session> (&s), ids] (int colour)
    {
        if (weak == nullptr)
            return;
        Changes c;
        for (auto& id : ids)
            if (weak->doc().find (id) != nullptr)
                c.push_back (Change::set (id, { { "colour", colour } }));
        weak->perform (c);
    };
    m.addCustomItem (-1, std::make_unique<Palette> (now, set), nullptr, "Colours");
    m.addSeparator();
    if (clips)
        m.addItem ("As the track", true, now < 0, [set] { set (-1); });
    PopupMenu::Item any ("Any colour...");
    any.colour = now >= 0 ? look::onDark (look::track (now)) : look::text;
    any.action = [&s, ids, now]
    {
        const auto mouse = touch::place().roundToInt();
        CallOutBox::launchAsynchronously (std::make_unique<ColourPicker> (s, ids, look::track (jmax (0, now))), Rectangle<int> (mouse.x - 2, mouse.y - 2, 4, 4), nullptr);
    };
    m.addItem (any);
}

void tracks::addTo (PopupMenu& m, Session& s, const std::vector<String>& ids)
{
    auto* only = ids.size() == 1 ? s.doc().find (ids.front()) : nullptr;
    const bool any = ! ids.empty(), master = only != nullptr && only->id == Document::masterId;
    if (auto* rack = only == nullptr ? nullptr : routing::isRack (*only) ? only : pads::rackOf (s.doc(), only->id))
        m.addItem ("Open the pads", [&s, id = rack->id] { if (s.openPads) s.openPads (id); });
    m.addItem ("Rename...", only != nullptr && ! master, false, [&s, ids] { rename (s, ids.front()); });
    PopupMenu colours;
    addColoursTo (colours, s, ids);
    m.addSubMenu ("Colour", colours, any);
    m.addSeparator();
    m.addItem (ids.size() > 1 ? "Put into a new folder" : "Put into a new folder...", any && ! master, false, [&s, ids] { putInFolder (s, ids); });
    PopupMenu folders;
    folders.addItem ("Out of all folders", [&s, ids] { s.perform (edits::moveTracks (s.doc(), ids, {}, {})); });
    folders.addSeparator();
    for (auto& p : routing::tree (s.doc()))
        if (p.track->str ("kind") == "folder")
            folders.addItem (String::repeatedString ("   ", p.depth) + p.track->str ("name"), ! edits::moveTracks (s.doc(), ids, {}, p.track->id).empty(), false,
                             [&s, ids, to = p.track->id] { s.perform (edits::moveTracks (s.doc(), ids, {}, to)); });
    m.addSubMenu ("Move to folder", folders, any && ! master);
    m.addItem ("Make a VCA Group", ids.size() > 1, false, [&s, ids] { group (s, ids); });
    const bool grouped = std::any_of (ids.begin(), ids.end(), [&] (auto& id) { return s.doc().find (id) != nullptr && s.doc().find (id)->str ("group").isNotEmpty(); });
    m.addItem ("Take out of the VCA Group", grouped, false, [&s, ids] { s.perform (edits::ungroup (s.doc(), ids)); });
    m.addSeparator();
    addFreezeTo (m, s, ids);
    m.addItem ("Duplicate", any && ! master, false, [&s, ids] { duplicate (s, ids); });
    if (std::any_of (ids.begin(), ids.end(), [&] (auto& id) { return s.isStereo (id); }))
        m.addItem ("Split to mono", [&s, ids] { s.splitToMono (ids); });
    const bool resting = any && std::all_of (ids.begin(), ids.end(), [&] (auto& id) { auto* t = s.doc().find (id); return t != nullptr && t->flag ("inactive"); });
    std::vector<String> clips;
    for (auto& id : ids)
        if (auto* t = s.doc().find (id); t != nullptr && routing::playsNotes (*t))
            for (auto* c : s.doc().childrenOfType (s.doc().heardPlaylist (id) != nullptr ? s.doc().heardPlaylist (id)->id : id, "midi"))
                clips.push_back (c->id);
    if (! clips.empty())
        m.addItem ("Export as .mid...", [&s, clips] { exportMidi (s, clips, true); });
    m.addItem ("Make inactive", any && ! master, resting, [&s, ids] { toggleInactive (s, ids); });
    m.addItem ("Hide", any && ! master, false, [&s, ids] { for (auto& id : ids) s.view.hiddenTracks.insert (id); s.viewChanged(); });
    m.addItem (ids.size() > 1 ? "Delete " + String (ids.size()) + " tracks" : String ("Delete"), any && ! master, false, [&s, ids] { remove (s, ids); });
}

void tracks::toggleInactive (Session& s, const std::vector<String>& ids)
{
    const bool on = std::any_of (ids.begin(), ids.end(), [&] (auto& id) { auto* t = s.doc().find (id); return t != nullptr && ! t->flag ("inactive"); });
    Changes c;
    for (auto& id : ids)
        if (auto* t = s.doc().find (id); t != nullptr && id != Document::masterId && t->flag ("inactive") != on)
        {
            if (on && s.isArmed (id))
                s.toggleArmed (id);
            c.push_back (Change::set (id, { { "inactive", on } }));
        }
    s.perform (c);
}

void tracks::paintInactive (Graphics& g, const Session& s, const String& id, Rectangle<float> r)
{
    if (! routing::isInactive (s.doc(), id))
        return;
    g.setColour (look::background.withAlpha (0.62f));
    g.fillRoundedRectangle (r, look::corner);
    g.setColour (look::dim);
    g.setFont (look::font (8.5f));
    if (r.getHeight() > r.getWidth())           // a channel of the mixer: the name is at the bottom
        g.drawText ("INACTIVE", r.withHeight (r.getHeight() / 3), Justification::centred);
    else
        g.drawText ("INACTIVE", r.reduced (8, 1), Justification::bottomRight);
}

String tracks::inputText (const Session& s, const String& id)
{
    auto* t = s.doc().find (id);
    if (const auto* there = s.theirInput (id))
        return there->person.toUpperCase() + ": " + there->name;
    if (s.isParallel (id, false) && t != nullptr && t->str ("kind") == "midi")
    {
        const auto all = s.portsOf (id, false);
        if (all.size() != 1)
            return all.empty() ? String ("NO IN") : "MIDI x" + String ((int) all.size());
        return s.setup.nameOf (all.front().device) + " " + Session::channelsText (all.front());
    }
    const auto in = s.inputOf (id);
    if (in.id.isEmpty() && in.name.isNotEmpty())
        return "NOT HERE: " + in.name;
    const auto from = in.name;
    const auto channel = t != nullptr && t->str ("kind") == "midi" && s.inputChannel (id) > 0 ? " " + String (s.inputChannel (id)) : String();
    return from.isEmpty() ? String ("NO IN") : (from == "ALL MIDI" ? String ("MIDI") : from == "Computer keyboard" ? String ("KEYS") : from) + channel;
}

/** The tick at the top of the menus for MIDI IN and MIDI OUT. */
void tracks::addParallelTo (PopupMenu& m, Session& s, const String& id, bool out, Component* below, std::function<void()> before)
{
    const bool on = s.isParallel (id, out);
    m.addItem ("Add parallel", true, on, [&s, id, out, on, safe = Component::SafePointer<Component> (below), before]
    {
        if (before)
            before();
        s.setParallel (id, out, ! on);
        if (! on)
            showPorts (s, id, out, safe.getComponent());
    });
    m.addSeparator();
}

/** Several devices, each with its channels. The menu comes back after each click, until somebody clicks beside it. */
void tracks::showPorts (Session& s, const String& id, bool out, Component* below)
{
    PopupMenu m;
    addParallelTo (m, s, id, out, below);
    const auto ports = s.portsOf (id, out);
    const auto again = [safe = Component::SafePointer<Component> (below), &s, id, out] { showPorts (s, id, out, safe.getComponent()); };
    m.addItem ("None", true, ports.empty(), [&s, id, out]
    {
        if (out)    s.setMidiTarget (id, {});
        else        s.setNoInput (id);
    });
    std::vector<std::pair<String, String>> devices;
    if (out)
        for (auto& d : s.engine().getMidiDevices (true))
            devices.emplace_back (d.id, d.name);
    else
        for (auto& i : s.inputs())
            if (i.midi)
                devices.emplace_back (i.id, i.name);
    for (auto& p : ports)
        if (std::none_of (devices.begin(), devices.end(), [&] (auto& d) { return d.first == p.device; }))
            devices.emplace_back (p.device, s.setup.nameOf (p.device) + " (not here)");
    for (auto& [device, name] : devices)
    {
        const auto p = std::find_if (ports.begin(), ports.end(), [&d = device] (auto& x) { return x.device == d; });
        const bool on = p != ports.end();
        if (device == EngineBridge::computerKeys)
        {
            m.addItem (name, true, on, [&s, id, out, device = device, again] { s.togglePort (id, out, device, 0); again(); });
            continue;
        }
        PopupMenu channels;
        for (int c = 0; c <= 16; ++c)
            channels.addItem (c == 0 ? String ("All channels") : "Channel " + String (c), true, on && (p->channels == 0 ? c == 0 : c > 0 && ((p->channels >> (c - 1)) & 1) != 0),
                              [&s, id, out, device = device, c, again] { s.togglePort (id, out, device, c); again(); });
        // a click on the name marks the device with all its channels
        m.addSubMenu (name + (on ? "   " + Session::channelsText (*p) : String()), channels, true, nullptr, on, 0);
    }
    if (devices.empty())
        m.addItem (out ? "No MIDI output on this computer" : "No MIDI device", false, false, nullptr);
    m.showMenuAsync (below != nullptr ? PopupMenu::Options().withTargetComponent (*below) : touch::menuHere());
}

void tracks::showInputs (Session& s, const String& id, Component& below)
{
    auto* t = s.doc().find (id);
    if (t == nullptr)
        return;
    // their inputs are asked for each time, as sound cards come and go
    for (auto& o : s.client().getOthers())
        s.askInputsOf (o.id);
    PopupMenu m;
    const bool midi = t->str ("kind") == "midi" && ! s.recordsInput (id);
    if (midi && s.isParallel (id, false))
        return showPorts (s, id, false, &below);
    const auto current = s.inputOf (id);
    const auto* there = s.theirInput (id);
    if (midi)
    {
        addParallelTo (m, s, id, false, &below);
        m.addItem ("None", true, there == nullptr && current.id.isEmpty() && current.name.isEmpty(), [&s, id] { s.setNoInput (id); });
    }
    if (! s.client().getOthers().empty())
        m.addSectionHeader (midi ? "MY DEVICES" : "MY SOUND CARD");
    const auto now = s.inputChannel (id);
    for (auto& i : s.inputs())
    {
        const bool on = there == nullptr && i.id == current.id;
        if (i.midi != midi)
            continue;
        if (! midi || i.id == EngineBridge::computerKeys)
        {
            m.addItem (i.name, true, on, [&s, id, to = i.id] { s.setInput (id, to, 0); });
            continue;
        }
        PopupMenu channels;
        for (int c = 0; c <= 16; ++c)
            channels.addItem (c == 0 ? String ("All channels") : "Channel " + String (c), true, on && c == now, [&s, id, to = i.id, c] { s.setInput (id, to, c); });
        m.addSubMenu (i.name, channels, true, nullptr, on);
    }
    if (current.id.isEmpty() && current.name.isNotEmpty())
        m.addItem (current.name + ": not here", false, true, nullptr);
    if (m.getNumItems() == 0)
        m.addItem (midi ? "No MIDI device" : "No input. Choose a sound card in SETTINGS > Audio devices", false, false, [] {});
    bool first = true;
    for (auto& o : s.client().getOthers())
    {
        if (o.observer)
            continue;
        if (std::exchange (first, false))
            m.addSectionHeader ("RECORD FROM A COLLEAGUE");
        PopupMenu theirs;
        for (auto& i : s.inputsOf (o.id))
            if (i.midi == midi)
                theirs.addItem (i.name, true, there != nullptr && there->person == o.name && there->input == i.id, [&s, id, choice = Session::TheirInput { o.name, i.id, i.name }] { s.setTheirInput (id, choice); });
        if (theirs.getNumItems() == 0)
            theirs.addItem (s.inputsOf (o.id).empty() ? "No answer yet. Try again" : midi ? "No MIDI device there" : "No input there", false, false, nullptr);
        m.addSubMenu (o.name, theirs, true, nullptr, there != nullptr && there->person == o.name);
    }
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (below));
}

void tracks::showMenu (Session& s, const String& id)
{
    PopupMenu m;
    addTo (m, s, s.meant (id));
    m.showMenuAsync (touch::menuHere());
}

void tracks::addFreezeTo (PopupMenu& m, Session& s, const std::vector<String>& ids)
{
    using F = Session::Freeze;
    std::vector<String> on, off;
    for (auto& id : ids)
        if (auto* t = s.doc().find (id); s.canBeFrozen (id))
        {
            const auto state = s.freezeOf (id);
            if (t->flag ("freeze") || state == F::freezing)     off.push_back (id);
            if (state != F::frozen && state != F::freezing)     on.push_back (id);
        }
    if (! on.empty() || off.empty())
        m.addItem ("Freeze", ! on.empty(), false, [&s, on] { s.setFrozen (on, true); });
    if (! off.empty())
        m.addItem ("Unfreeze", [&s, off] { s.setFrozen (off, false); });
}

/** A new bus for a menu that wants one. */
static String newAux (Session& s, Changes& changes)
{
    int count = 1;
    for (auto* t : s.doc().tracks())
        count += t->str ("kind") == "aux" ? 1 : 0;
    String id;
    changes = edits::addTrack (s.doc(), "aux", "Aux " + String (count), &id);
    return id;
}

//==============================================================================
void setSendLevel (Session& s, const String& id, double db, const String& gesture)
{
    db = jlimit (-60.0, 6.0, db);
    const automation::Target t { id, "level" };
    if (s.isAutomated (t))
        s.touch (t, automation::faderOf (db));
    else
        s.perform ({ Change::set (id, { { "level", db } }) }, gesture);
}

namespace
{
/** One send, in a call-out: how loud, and from before or behind the fader. */
class SendPanel : public Component, private ChangeListener, private Timer
{
public:
    SendPanel (Session& s, String id) : session (s), sendId (std::move (id))
    {
        level.slider.setRange (-60, 6);
        level.slider.setSkewFactorFromMidPoint (-12);
        level.slider.setDoubleClickReturnValue (true, 0);
        level.slider.onDragStart = [this] { gesture = newId(); };
        level.slider.onDragEnd = [this] { gesture = {}; session.letGo ({ sendId, "level" }); };
        level.slider.onValueChange = [this]
        {
            setSendLevel (session, sendId, level.slider.getValue(), gesture);
            if (gesture.isEmpty())
                session.letGo ({ sendId, "level" });
            level.repaint();
        };
        level.slider.setSliderStyle (Slider::LinearVertical);
        side.onChange = [this] (int i) { session.perform ({ Change::set (sendId, { { "pre", i == 0 } }) }); };
        addAndMakeVisible (level);
        addAndMakeVisible (side);
        setMidiTarget (level, { sendId, "level" });
        setSize (150, 262);
        session.addChangeListener (this);
        refresh();
        startTimerHz (20);
    }
    ~SendPanel() override       { session.removeChangeListener (this); }

    void paint (Graphics& g) override
    {
        auto* s = session.doc().find (sendId);
        if (s == nullptr)
            return;
        g.setColour (look::lit);
        g.fillEllipse (14, 18, 6, 6);
        g.setColour (look::text);
        g.setFont (look::font (12));
        g.drawFittedText ("SEND TO " + tracks::nameOf (session, s->str ("to")).toUpperCase(), 28, 10, 114, 22, Justification::centredLeft, 1);
    }

    void resized() override
    {
        side.setBounds (14, 38, 122, 24);
        level.setBounds (39, 70, 72, 182);
    }

private:
    Session& session;
    const String sendId;
    look::LabelledKnob level { "LEVEL", look::lit, volumeText };
    look::Choice side { { "PRE", "POST" }, "PRE takes the sound before the fader of the track, so the fader does not change it. POST takes it behind the fader" };
    String gesture;
    MapOverlay map { session, *this };

    void changeListenerCallback (ChangeBroadcaster*) override       { refresh(); }
    void timerCallback() override
    {
        if (gesture.isEmpty() && session.isAutomated ({ sendId, "level" }))
        {
            level.slider.setValue (automation::decibelsOf (session.automatedValue ({ sendId, "level" })), dontSendNotification);
            level.repaint();
        }
    }
    void refresh()
    {
        auto* s = session.doc().find (sendId);
        if (s == nullptr)
        {
            if (auto* box = findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            return;
        }
        if (gesture.isEmpty() && ! session.isAutomated ({ sendId, "level" }))
            level.slider.setValue (s->num ("level"), dontSendNotification);
        side.set (s->flag ("pre") ? 0 : 1);
        repaint();
    }
};
}

SendSlots::SendSlots (Session& s, String id) : session (s), trackId (std::move (id))
{
    keepDuringMapping (*this);
    setTooltip ("Sends. Click an empty slot to send to an aux, a name for its fader and PRE or POST, the dot to send somewhere else or delete it. Drag the number for the level. Right-click makes it inactive and active again, dragging the name moves it, with Alt it is copied");
}

std::vector<const Entity*> SendSlots::sends() const
{
    std::vector<const Entity*> out;
    for (auto* s : session.doc().childrenOfType (trackId, "send"))
        if (auto* to = session.doc().find (s->str ("to")); to != nullptr && routing::isBus (*to))
            out.push_back (s);
    return out;
}

void SendSlots::paint (Graphics& g)
{
    const auto all = sends();
    const SlotGrid grid ((int) all.size(), edits::maxSends, getWidth(), getHeight());
    g.setFont (look::font (grid.isNarrow() ? 10.5f : 12.0f));
    for (int i = 0; i < grid.shown; ++i)
    {
        auto r = grid.cell (i);
        g.setColour (look::control);
        g.fillRoundedRectangle (r.toFloat(), look::corner);
        auto& s = *all[(size_t) i];
        const bool on = s.flag ("on");
        const automation::Target t { s.id, "level" };
        const auto level = session.isAutomated (t) ? automation::decibelsOf (session.automatedValue (t)) : s.num ("level");
        const auto colour = on ? look::lit : look::faint;
        g.setColour (colour);
        g.fillEllipse ((float) r.getX() + (grid.isNarrow() ? 3 : 6), (float) r.getCentreY() - 2.5f, 5, 5);
        if (grid.isNarrow())            // no room for the number: a line shows the level
            g.fillRect (Rectangle<float> ((float) r.getX() + 3, (float) r.getBottom() - 1.5f, (float) (r.getWidth() - 6) * (float) automation::faderOf (level), 1.5f));
        g.setColour (on ? look::text : look::faint);
        if (! grid.isNarrow())
            g.drawText (volumeText (level), r.removeFromRight (34).withTrimmedRight (3), Justification::centredRight);
        g.drawFittedText (tracks::nameOf (session, s.str ("to")), r.withTrimmedLeft (grid.dotWidth()), Justification::centredLeft, 1, grid.isNarrow() ? 0.7f : 0.75f);
    }
    grid.paintRest (g);
    grid.paintDrop (g, drop);
}

String SendSlots::getTooltip()
{
    const auto all = sends();
    const auto i = SlotGrid ((int) all.size(), edits::maxSends, getWidth(), getHeight()).at (getMouseXYRelative());
    return i < 0 ? SettableTooltipClient::getTooltip()
                 : tracks::nameOf (session, all[(size_t) i]->str ("to")) + "  " + volumeText (all[(size_t) i]->num ("level")) + " dB. Drag up or down for the level";
}

void SendSlots::mouseDown (const MouseEvent& e)
{
    const auto all = sends();
    const SlotGrid grid ((int) all.size(), edits::maxSends, getWidth(), getHeight());
    const auto i = grid.at (e.getPosition());
    dragged = {};
    gesture = {};
    done = e.mods.isPopupMenu();
    if (done)
    {
        if (i >= 0)
            session.perform ({ Change::set (all[(size_t) i]->id, { { "on", ! all[(size_t) i]->flag ("on") } }) });
        return;
    }
    if (i >= 0 && e.x > (grid.isNarrow() ? grid.cell (i).getX() + grid.dotWidth() : getWidth() - 36))
    {
        dragged = all[(size_t) i]->id;
        const automation::Target t { dragged, "level" };
        startLevel = session.isAutomated (t) ? automation::decibelsOf (session.automatedValue (t)) : all[(size_t) i]->num ("level");
    }
}

void SendSlots::mouseDrag (const MouseEvent& e)
{
    if (done)
        return;
    const auto all = sends();
    const SlotGrid grid ((int) all.size(), edits::maxSends, getWidth(), getHeight());
    if (gesture.isEmpty() && e.getDistanceFromDragStart() >= 5)
        if (const auto i = grid.at (e.getMouseDownPosition()); i >= 0)
            // in two columns the whole slot is for the level, so only sideways or with Alt it comes along
            if (dragged.isEmpty() || e.mods.isAltDown() || (grid.isNarrow() && std::abs (e.getDistanceFromDragStartX()) > 2 * std::abs (e.getDistanceFromDragStartY())))
            {
                done = true;
                dragged = {};
                return slots::carry (*this, "send", all[(size_t) i]->id, grid.cell (i));
            }
    if (dragged.isEmpty() || session.doc().find (dragged) == nullptr || e.getDistanceFromDragStart() < (grid.isNarrow() ? 5 : 2))
        return;
    if (gesture.isEmpty())
        gesture = newId();
    setSendLevel (session, dragged, startLevel - e.getDistanceFromDragStartY() * 0.25, gesture);
    repaint();
}

void SendSlots::mouseDoubleClick (const MouseEvent& e)
{
    // in two columns a click opens the send, where the level is
    if (dragged.isNotEmpty() && session.doc().find (dragged) != nullptr && e.x > getWidth() - 32
        && ! SlotGrid ((int) sends().size(), edits::maxSends, getWidth(), getHeight()).isNarrow())
    {
        setSendLevel (session, dragged, 0, newId());
        session.letGo ({ dragged, "level" });
    }
}

void SendSlots::open (const String& id, Rectangle<int> area)
{
    if (session.doc().find (id) != nullptr)
        CallOutBox::launchAsynchronously (std::make_unique<SendPanel> (session, id), area, nullptr);
}

bool SendSlots::isInterestedInDragSource (const SourceDetails& s)       { return slots::carried (s.description, "send").isNotEmpty(); }

void SendSlots::itemDragMove (const SourceDetails& s)
{
    drop = SlotGrid ((int) sends().size(), edits::maxSends, getWidth(), getHeight()).before (s.localPosition);
    repaint();
}

void SendSlots::itemDragExit (const SourceDetails&)
{
    drop = -1;
    repaint();
}

void SendSlots::itemDropped (const SourceDetails& s)
{
    itemDragMove (s);
    const auto before = std::exchange (drop, -1);
    repaint();
    const auto id = slots::carried (s.description, "send");
    auto* send = session.doc().find (id);
    if (send == nullptr)
        return;
    const auto c = edits::placeSend (session.doc(), id, trackId, before, slots::copies());
    if (! c.empty())
        session.perform (c);
    else if (send->parent() != trackId)
        session.showMessage ("THIS TRACK CAN'T SEND THERE, OR DOES SO ALREADY");
}

void SendSlots::mouseUp (const MouseEvent& e)
{
    if (std::exchange (done, false))
        return;
    const auto all = sends();
    const SlotGrid grid ((int) all.size(), edits::maxSends, getWidth(), getHeight());
    if (dragged.isNotEmpty())
    {
        session.letGo ({ dragged, "level" });
        if (gesture.isNotEmpty() || (e.getNumberOfClicks() > 1 && ! grid.isNarrow()))
            return;
    }
    if (const auto i = grid.at (e.getPosition()); i >= 0)
    {
        auto* s = all[(size_t) i];
        if (e.x < grid.cell (i).getX() + grid.dotWidth())
            showBuses (localAreaToGlobal (grid.cell (i)), s->id);
        else if (dragged.isEmpty() || grid.isNarrow())
            open (s->id, localAreaToGlobal (grid.cell (i)));
    }
    else if (grid.more().contains (e.getPosition()))
    {
        const auto area = localAreaToGlobal (grid.more());
        PopupMenu m;
        for (auto n = (size_t) grid.shown; n < all.size(); ++n)
            m.addItem (tracks::nameOf (session, all[n]->str ("to")), [this, area, id = all[n]->id] { open (id, area); });
        m.addSeparator();
        m.addItem ("Send to...", grid.canAdd, false, [this, area] { showBuses (area); });
        m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withDeletionCheck (*this));
    }
    else if (grid.canAdd && grid.hidden() == 0)
        showBuses (localAreaToGlobal (grid.add()));
}

void SendSlots::showBuses (Rectangle<int> area, const String& existing)
{
    PopupMenu m;
    m.addSectionHeader ("SEND TO");
    if (auto* now = session.doc().find (existing))
    {
        // the same send, with its level, goes somewhere else
        const auto at = now->str ("to");
        for (auto& p : routing::tree (session.doc()))
            if (routing::isBus (*p.track) && p.track->id != trackId)
                m.addItem (p.track->str ("name"), p.track->id == at || ! edits::addSend (session.doc(), trackId, p.track->id).empty(), p.track->id == at, [this, existing, to = p.track->id]
                {
                    if (auto* s = session.doc().find (existing); s != nullptr && s->str ("to") != to)
                        session.perform (edits::moveSend (session.doc(), existing, to));
                });
        m.addSeparator();
        m.addItem ("Delete", [this, existing] { session.perform ({ Change::del (existing) }); });
        return m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area).withDeletionCheck (*this));
    }
    for (auto& p : routing::tree (session.doc()))
        if (routing::isBus (*p.track) && p.track->id != trackId)
            m.addItem (p.track->str ("name"), ! edits::addSend (session.doc(), trackId, p.track->id).empty(), false,
                       [this, to = p.track->id] { session.perform (edits::addSend (session.doc(), trackId, to)); });
    m.addSeparator();
    m.addItem ("New aux track", [this]
    {
        Changes c;
        const auto bus = newAux (session, c);
        auto scratch = session.doc();
        scratch.apply ({ "scratch", {}, c });
        for (auto& change : edits::addSend (scratch, trackId, bus))
            c.push_back (change);
        session.perform (c);
    });
    m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (area));
}

//==============================================================================
RoutingSlots::RoutingSlots (Session& s, String id) : session (s), trackId (std::move (id))
{
    output.onClick = [this] { showOutputs(); };
    group.setTriggeredOnMouseDown (true);           // then it is known which button of the mouse it was
    group.onClick = [this]
    {
        auto* t = session.doc().find (trackId);
        if (ModifierKeys::currentModifiers.isPopupMenu() && t != nullptr && session.doc().find (t->str ("group")) != nullptr)
            tracks::renameGroup (session, t->str ("group"));
        else
            showGroups();
    };
    midi.onClick = [this] { showMidi(); };
    addChildComponent (midi);
    addAndMakeVisible (output);
    addAndMakeVisible (group);
    refresh();
}

/** The sound of a rack is that of its pads. */
static bool hasInstrument (const Document& d, const String& track)
{
    if (auto* t = d.find (track); (t != nullptr && t->flag ("rack")) || pads::isPad (d, track))
        return true;                // and a pad has both outputs even while it is empty
    for (auto* i : d.insertsOf (track))
        if (isInstrument (i->str ("effect")))
            return true;
    return false;
}

bool RoutingSlots::hasTwo (const Session& s, const String& id)
{
    auto* t = s.doc().find (id);
    return t != nullptr && t->str ("kind") == "midi" && hasInstrument (s.doc(), id);
}

void RoutingSlots::create()
{
    if (creation && session.doc().find (trackId) == nullptr)
        session.perform (creation());
}

void RoutingSlots::refresh()
{
    auto* t = session.doc().find (trackId);
    if (t == nullptr)
    {
        midi.setButtonText ("MIDI OUT");
        output.setButtonText ("AUDIO OUT");
        return;
    }
    const auto g = routing::resolve (session.doc());
    const auto to = g.output.find (trackId);
    if (const auto missing = session.missingOutput (trackId); missing.isNotEmpty())
        output.setButtonText ("NOT HERE: " + missing);
    else if (const auto card = session.outputOf (trackId); card.id.isNotEmpty() || trackId == Document::masterId)
        output.setButtonText (card.id.isNotEmpty() ? card.name : String ("NO OUTPUT"));
    else
        output.setButtonText (to == g.output.end() || to->second == Document::masterId ? String ("MASTER") : tracks::nameOf (session, to->second).toUpperCase());
    const bool notes = t->str ("kind") == "midi", two = hasTwo (session, trackId);
    if (outputs && (midi.isVisible() != notes || output.isVisible() != (two || ! notes)))
    {
        midi.setVisible (notes);
        output.setVisible (two || ! notes);
        resized();
    }
    if (notes)
    {
        const auto out = session.midiTargetName (trackId);
        midi.setButtonText (out.isEmpty() ? String ("MIDI OUT") : out.toUpperCase());
        midi.setColour (TextButton::textColourOffId, out.isEmpty() ? look::dim : look::text);
    }
    auto* own = session.doc().find (t->str ("group"));
    group.setButtonText (own != nullptr ? own->str ("name").toUpperCase() : String ("NO VCA"));
    group.setToggleState (own != nullptr && own->flag ("on"), dontSendNotification);
}

void RoutingSlots::resized()
{
    auto r = getLocalBounds();
    if (group.isVisible())
    {
        group.setBounds (r.removeFromTop (slotHeight));
        r.removeFromTop (4);
    }
    const auto many = (output.isVisible() ? 1 : 0) + (midi.isVisible() ? 1 : 0);
    if (many * (slotHeight + 4) - 4 > r.getHeight() && output.isVisible() && midi.isVisible())
    {
        // a low track: the two outputs beside each other
        auto row = r.removeFromTop (slotHeight);
        r.removeFromTop (4);
        midi.setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (1));
        output.setBounds (row.withTrimmedLeft (1));
    }
    else for (auto* b : { &midi, &output })
        if (b->isVisible())
        {
            b->setBounds (r.removeFromTop (slotHeight));
            r.removeFromTop (4);
        }
}

void RoutingSlots::show (bool itsOutput, bool itsGroup)
{
    outputs = itsOutput;
    auto* t = session.doc().find (trackId);
    const bool coming = t == nullptr && creation, notes = coming || (t != nullptr && t->str ("kind") == "midi");
    midi.setVisible (itsOutput && notes);
    output.setVisible (itsOutput && (! notes || coming || hasTwo (session, trackId)));
    group.setVisible (itsGroup);
    setVisible (itsOutput || itsGroup);
    resized();
}

void RoutingSlots::showMidi()
{
    PopupMenu m;
    m.addSectionHeader ("MIDI OUT, ONLY HERE");
    if (session.isParallel (trackId, true))
        return tracks::showPorts (session, trackId, true, &midi);
    tracks::addParallelTo (m, session, trackId, true, &midi, [this] { create(); });
    const auto now = session.midiTargetOf (trackId);
    m.addItem ("None", true, now.device.isEmpty(), [this] { session.setMidiTarget (trackId, {}); });
    StringArray names;
    const auto all = EngineBridge::getMidiOutputs (names);
    for (size_t i = 0; i < all.size(); ++i)
    {
        const auto device = all[i].device;
        PopupMenu channels;
        for (int c = 1; c <= 16; ++c)
            channels.addItem ("Channel " + String (c), true, device == now.device && c == now.channel, [this, device, c] { create(); session.setMidiTarget (trackId, { device, c }); });
        m.addSubMenu (names[(int) i], channels, true, nullptr, device == now.device);
    }
    if (all.empty())
        m.addItem ("No MIDI output on this computer", false, false, nullptr);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (midi));
}

void RoutingSlots::showOutputs()
{
    auto d = session.doc();
    if (d.find (trackId) == nullptr)
        d.apply ({ "scratch", {}, creation ? creation() : Changes() });
    if (d.find (trackId) == nullptr)
        return;
    const auto now = d.find (trackId)->str ("output");
    const auto folder = routing::folderOf (d, trackId);
    const auto card = session.outputOf (trackId).id;
    const bool inside = card.isEmpty();
    const auto cards = session.engine().getOutputs();
    if (trackId == Document::masterId)
    {
        PopupMenu m;
        m.addSectionHeader ("SOUND CARD, ONLY HERE");
        for (auto& c : cards)
            m.addItem (c.name, true, c.id == card, [this, id = c.id] { session.setOutput (trackId, id); });
        if (cards.size() < 2)
            m.addItem ("Switch on more in SETTINGS > Audio devices", false, false, nullptr);
        return m.showMenuAsync (PopupMenu::Options().withTargetComponent (output));
    }
    const auto set = [this] (const String& bus)
    {
        return [this, bus]
        {
            create();
            session.setOutput (trackId, {});
            session.perform (edits::setOutput (session.doc(), trackId, bus));
        };
    };
    PopupMenu m;
    m.addSectionHeader ("OUTPUT");
    if (folder.isNotEmpty())
        m.addItem ("The folder: " + tracks::nameOf (session, folder), true, inside && d.find (now) == nullptr, set ({}));
    m.addItem ("Master", true, inside && (now == Document::masterId || (folder.isEmpty() && d.find (now) == nullptr)), set (folder.isEmpty() ? String() : String (Document::masterId)));
    m.addSeparator();
    for (auto& p : routing::tree (d))
        if (routing::isBus (*p.track) && p.track->id != trackId && p.track->id != folder)
            m.addItem (p.track->str ("name"), ! edits::setOutput (d, trackId, p.track->id).empty(), inside && now == p.track->id, set (p.track->id));
    m.addSeparator();
    m.addItem ("New aux track", [this]
    {
        Changes c;
        create();
        const auto bus = newAux (session, c);
        c.push_back (Change::set (trackId, { { "output", bus } }));
        session.setOutput (trackId, {});
        session.perform (c);
    });
    m.addSectionHeader ("SOUND CARD, ONLY HERE");
    const auto master = session.engine().getMasterOutput().id;
    for (auto& c : cards)
        if (c.id != master)
            m.addItem (c.name, true, c.id == card, [this, id = c.id] { create(); session.setOutput (trackId, id); });
    if (cards.size() < 2)
        m.addItem ("Switch on more in SETTINGS > Audio devices", false, false, nullptr);
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (output));
}

namespace
{
/** What the tracks of a group have in common, each thing with its own button. The menu stays open. */
class GroupLinks : public PopupMenu::CustomComponent, private ChangeListener
{
public:
    GroupLinks (Session& s, String i) : CustomComponent (false), session (s), id (std::move (i))
    {
        const char* tips[] { "Faders keep their distance", "Pans keep their distance", "Mute", "Solo", "Ready to record", "Editing and selecting clips" };
        const char* names[] { "VOLUME", "PAN", "MUTE", "SOLO", "REC", "CLIPS" };
        for (int n = 0; n < 6; ++n)
        {
            auto* b = buttons.add (new look::Button (names[n], look::lit, tips[n]));
            b->onClick = [this, n] { turn (n); };
            addAndMakeVisible (b);
        }
        session.addChangeListener (this);
        changeListenerCallback (nullptr);
    }
    ~GroupLinks() override                              { session.removeChangeListener (this); }
    void getIdealSize (int& w, int& h) override         { w = 250; h = 62; }
    void resized() override
    {
        const auto r = getLocalBounds().reduced (10, 4);
        for (int n = 0; n < 6; ++n)
            buttons[n]->setBounds (r.getX() + n % 3 * (r.getWidth() / 3), r.getY() + n / 3 * 28, r.getWidth() / 3 - 4, 24);
    }

private:
    Session& session;
    const String id;
    OwnedArray<look::Button> buttons;
    static constexpr const char* keys[] { "volume", "pan", "mute", "solo", "arm", "edit" };

    static bool isLinked (const Entity& g, int n)       { return g.flag (keys[n]) && (n == 5 || g.flag ("mix")); }

    void turn (int n)
    {
        auto* g = session.doc().find (id);
        if (g == nullptr)
            return;
        // all of it as it is seen now, also in a group where an older version had switched the mix off as a whole
        Props p { { "mix", 1 } };
        for (int i = 0; i < 6; ++i)
            p[keys[i]] = isLinked (*g, i) != (i == n) ? 1 : 0;
        session.perform ({ Change::set (id, p) });
    }
    void changeListenerCallback (ChangeBroadcaster*) override
    {
        if (auto* g = session.doc().find (id))
            for (int n = 0; n < 6; ++n)
                buttons[n]->setToggleState (isLinked (*g, n), dontSendNotification);
    }
};
}

void tracks::addGroupTo (PopupMenu& m, Session& s, const String& id)
{
    auto* g = s.doc().find (id);
    if (g == nullptr)
        return;
    m.addSectionHeader (g->str ("name").toUpperCase() + " LINKS");
    m.addCustomItem (-1, std::make_unique<GroupLinks> (s, id), nullptr, "What the VCA Group links");
    m.addItem ("VCA Group is on", true, g->flag ("on"), [&s, id] { if (auto* e = s.doc().find (id)) s.perform ({ Change::set (id, { { "on", ! e->flag ("on") } }) }); });
    PopupMenu members;
    for (auto& p : routing::tree (s.doc()))
        if (p.track->id != Document::masterId)
        {
            const bool in = p.track->str ("group") == id;
            members.addItem (String::repeatedString ("   ", p.depth) + p.track->str ("name"), true, in, [&s, id, track = p.track->id, in]
            {
                auto* t = s.doc().find (track);
                if (t == nullptr || s.doc().find (id) == nullptr)
                    return;
                auto c = edits::ungroup (s.doc(), { track });
                if (! in)
                    c.push_back (Change::set (track, { { "group", id } }));
                s.perform (c);
            });
        }
    m.addSubMenu ("Tracks in it", members);
    m.addSeparator();
    m.addItem ("Rename the VCA Group...", [&s, id] { renameGroup (s, id); });
    m.addItem ("Dissolve the VCA Group", [&s, id]
    {
        Changes c;
        for (auto* t : s.doc().tracks())
            if (t->str ("group") == id)
                c.push_back (Change::set (t->id, { { "group", String() } }));
        c.push_back (Change::del (id));
        s.perform (c);
    });
}

void RoutingSlots::showGroups()
{
    const auto& d = session.doc();
    const auto now = d.find (trackId)->str ("group");
    PopupMenu m;
    m.addSectionHeader ("VCA GROUP");
    m.addItem ("None", true, d.find (now) == nullptr, [this] { session.perform (edits::ungroup (session.doc(), { trackId })); });
    for (auto& [id, e] : d.all())
        if (e.type == "group")
            m.addItem (e.str ("name"), true, id == now, [this, to = id]
            {
                auto c = edits::ungroup (session.doc(), { trackId });
                c.push_back (Change::set (trackId, { { "group", to } }));
                if (session.doc().find (trackId)->str ("group") != to)
                    session.perform (c);
            });
    const auto chosen = session.meant (trackId);
    m.addItem (chosen.size() > 1 ? "New VCA Group with the " + String (chosen.size()) + " selected tracks" : String ("New VCA Group"), chosen.size() > 1, false,
               [this, chosen] { tracks::group (session, chosen); });

    if (d.find (now) != nullptr)
    {
        m.addSeparator();
        tracks::addGroupTo (m, session, now);
    }
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (group));
}

//==============================================================================
CommentBox::CommentBox (Session& s, String id) : session (s), trackId (std::move (id))
{
    setMultiLine (true);
    setReturnKeyStartsNewLine (false);
    setFont (look::font (10, false));
    setColour (backgroundColourId, look::panelDark);
    setColour (outlineColourId, Colours::transparentBlack);
    setTextToShowWhenEmpty ("comment", look::faint);
    setTooltip ("A note about this track, for everybody");
    setIndents (4, 3);
    setScrollbarsShown (false);
    onReturnKey = [this] { store(); giveAwayKeyboardFocus(); };
    onFocusLost = [this] { store(); };
    refresh();
}

void CommentBox::refresh()
{
    if (auto* t = session.doc().find (trackId); t != nullptr && ! hasKeyboardFocus (true) && getText() != t->str ("comment"))
        setText (t->str ("comment"), false);
}

void CommentBox::store()
{
    if (auto* t = session.doc().find (trackId); t != nullptr && getText() != t->str ("comment"))
        session.perform ({ Change::set (trackId, { { "comment", getText() } }) });
}

//==============================================================================
namespace
{
struct TrackKind { const char* kind; const char* words; };
constexpr TrackKind trackKinds[] { { "audio", "Audio track" }, { "midi", "MIDI track" }, { "pads", "Rack track" }, { "aux", "Aux track" }, { "remote", "Remote track" }, { "folder", "Folder" } };

/** A small picture of what a track is, 11 by 11: a wave, keys, an arrow into a bus, headphones, a folder. */
Path kindPath (const String& kind)
{
    Path p;
    if (kind == "midi")
    {
        p.setUsingNonZeroWinding (false);
        p.addRoundedRectangle (0, 1, 11, 9, look::corner);
        for (auto x : { 2.6f, 6.4f })
            p.addRectangle (x, 1, 2, 5);
        p.addRectangle (3.2f, 7, 0.8f, 3);
        p.addRectangle (7.0f, 7, 0.8f, 3);
    }
    else if (kind == "aux")
    {
        p.addArrow ({ 0, 5.5f, 7.5f, 5.5f }, 2, 7, 4.5f);
        p.addRectangle (9, 0.5f, 2, 10);
    }
    else if (kind == "remote")
    {
        Path band;
        band.addCentredArc (5.5f, 6, 4.6f, 5, 0, -MathConstants<float>::halfPi, MathConstants<float>::halfPi, true);
        PathStrokeType (1.4f).createStrokedPath (p, band);
        p.addRoundedRectangle (0, 5.5f, 3, 5, look::corner);
        p.addRoundedRectangle (8, 5.5f, 3, 5, look::corner);
    }
    else if (kind == "pads")
    {
        for (int i = 0; i < 4; ++i)
            p.addRoundedRectangle (i % 2 * 5.8f, i / 2 * 5.8f, 4.8f, 4.8f, look::corner);
    }
    else if (kind == "folder")
    {
        p.addRoundedRectangle (0, 1, 5, 4, look::corner);
        p.addRoundedRectangle (0, 2.5f, 11, 7.5f, look::corner);
    }
    else
    {
        const float heights[] { 3, 8, 11, 5, 9, 4 };
        for (int i = 0; i < 6; ++i)
            p.addRoundedRectangle ((float) i * 1.95f, 5.5f - heights[i] / 2, 1.2f, heights[i], look::corner);
    }
    return p;
}

/** The names of all tracks, each with a picture of what it is. Those that are not shown are pale. */
class TrackList : public Component, public TooltipClient
{
public:
    explicit TrackList (Session& s) : session (s) { refresh(); }
    void refresh()
    {
        places = routing::tree (session.doc());
        setSize (getWidth(), jmax (1, (int) places.size()) * rowHeight);
        repaint();
    }
    void paint (Graphics& g) override
    {
        for (int i = 0; i < (int) places.size(); ++i)
        {
            auto& p = places[(size_t) i];
            const bool on = session.view.hiddenTracks.count (p.track->id) == 0;
            const auto x = 6.0f + (float) p.depth * 12, y = (float) i * rowHeight;
            g.setColour (look::track ((int) p.track->num ("colour")).withAlpha (on ? 1.0f : 0.25f));
            g.fillPath (kindPath (routing::isRack (*p.track) ? String ("pads") : p.track->str ("kind")), AffineTransform::translation (x - 1, y + 4));
            g.setColour (on ? look::text : look::faint);
            g.setFont (look::font (11, p.track->str ("kind") == "folder"));
            const bool resting = routing::isInactive (session.doc(), p.track->id);
            g.drawText (p.track->str ("name"), (int) x + 16, (int) y, getWidth() - (int) x - (resting ? 76 : 20), rowHeight, Justification::centredLeft);
            if (resting)
            {
                g.setColour (look::dim);
                g.setFont (look::font (8.5f));
                g.drawText ("INACTIVE", getWidth() - 58, (int) y, 52, rowHeight, Justification::centredRight);
            }
        }
        if (places.empty())
        {
            g.setColour (look::faint);
            g.setFont (look::font (10));
            g.drawText ("NO TRACKS YET", getLocalBounds(), Justification::centred);
        }
    }
    String getTooltip() override
    {
        if (const auto i = getMouseXYRelative().y / rowHeight; isPositiveAndBelow (i, (int) places.size()))
            for (auto& k : trackKinds)
                if (String (routing::isRack (*places[(size_t) i].track) ? "pads" : places[(size_t) i].track->str ("kind").toRawUTF8()) == k.kind)
                    return k.words;
        return {};
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (const auto i = e.y / rowHeight; isPositiveAndBelow (i, (int) places.size()) && e.mods.isPopupMenu())
        {
            const auto id = places[(size_t) i].track->id;
            const bool hidden = session.view.hiddenTracks.count (id) != 0;
            PopupMenu m;
            m.addItem ("Hide", true, hidden, [&s = session, id, hidden] { s.setShown (id, hidden); });
            m.addItem ("Make inactive", true, places[(size_t) i].track->flag ("inactive"), [&s = session, id] { tracks::toggleInactive (s, { id }); });
            m.showMenuAsync (touch::menuHere());
        }
        else if (isPositiveAndBelow (i, (int) places.size()))
            session.setShown (places[(size_t) i].track->id, session.view.hiddenTracks.count (places[(size_t) i].track->id) != 0);
    }

private:
    static constexpr int rowHeight = 19;
    Session& session;
    std::vector<routing::Place> places;
};

/** The groups of the project: a click switches one on and off, the right button shows what it is. */
class GroupList : public Component
{
public:
    explicit GroupList (Session& s) : session (s) { refresh(); }
    void refresh()
    {
        groups.clear();
        for (auto& [id, e] : session.doc().all())
            if (e.type == "group")
                groups.push_back (&e);
        std::sort (groups.begin(), groups.end(), [] (auto* a, auto* b) { return a->str ("name").compareNatural (b->str ("name")) < 0; });
        setSize (getWidth(), jmax (1, (int) groups.size()) * rowHeight);
        repaint();
    }
    void paint (Graphics& g) override
    {
        for (int i = 0; i < (int) groups.size(); ++i)
        {
            auto& e = *groups[(size_t) i];
            const bool on = e.flag ("on");
            const auto y = i * rowHeight;
            g.setColour (on ? look::lit : look::faint);
            g.drawEllipse (7, (float) y + 6, 7, 7, 1.2f);
            if (on)
                g.fillEllipse (7, (float) y + 6, 7, 7);
            int members = 0;
            for (auto* t : session.doc().tracks())
                members += t->str ("group") == e.id ? 1 : 0;
            g.setFont (look::font (11));
            g.setColour (on ? look::text : look::faint);
            g.drawText (e.str ("name"), 22, y, getWidth() - 60, rowHeight, Justification::centredLeft);
            g.setColour (look::dim);
            g.drawText (String (members), getWidth() - 36, y, 28, rowHeight, Justification::centredRight);
        }
        if (groups.empty())
        {
            g.setColour (look::faint);
            g.setFont (look::font (10));
            g.drawText ("SELECT SEVERAL TRACKS AND PRESS CTRL+G", getLocalBounds(), Justification::centred);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        const auto i = e.y / rowHeight;
        if (! isPositiveAndBelow (i, (int) groups.size()))
            return;
        const auto id = groups[(size_t) i]->id;
        if (! e.mods.isPopupMenu())
            return session.perform ({ Change::set (id, { { "on", ! groups[(size_t) i]->flag ("on") } }) });
        PopupMenu m;
        tracks::addGroupTo (m, session, id);
        m.showMenuAsync (touch::menuHere());
    }

private:
    static constexpr int rowHeight = 19;
    Session& session;
    std::vector<const Entity*> groups;
};

class ViewPanel : public Component, private ChangeListener
{
public:
    ViewPanel (Session& s, bool mixer, std::function<void()> close = {}) : session (s), ofMixer (mixer), list (s), groups (s)
    {
        hide.setVisible (close != nullptr);
        hide.onClick = std::move (close);
        addChildComponent (hide);
        using V = ViewState;
        if (ofMixer)    toggles = { { &rec, &V::mixArm }, { &input, &V::mixInput }, { &monitor, &V::mixMonitor }, { &inserts, &V::mixInserts }, { &sends, &V::mixSends }, { &output, &V::mixOutput }, { &group, &V::mixGroup }, { &phase, &V::mixPhase }, { &comments, &V::mixComments }, { &delay, &V::mixDelay }, { &peak, &V::mixPeak }, { &rms, &V::mixRms } };
        else            toggles = { { &rec, &V::showArm }, { &input, &V::showInput }, { &monitor, &V::showMonitor }, { &inserts, &V::showInserts }, { &sends, &V::showSends }, { &output, &V::showOutput }, { &group, &V::showGroup }, { &levels, &V::showLevels },
                                    { &phase, &V::showPhase }, { &comments, &V::showComments }, { &master, &V::showMaster } };
        for (auto& [button, flag] : toggles)
        {
            button->onClick = [this, f = flag] { session.view.*f = ! (session.view.*f); session.viewChanged(); };
            addAndMakeVisible (button);
        }
        waves.setSliderStyle (Slider::LinearHorizontal);
        waves.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
        waves.setRange (1, 64);
        waves.setSkewFactorFromMidPoint (8);
        waves.setDoubleClickReturnValue (true, 1);
        waves.setWantsKeyboardFocus (false);
        waves.setTooltip ("How tall the waves are drawn in Edit. The sound stays as it is. Double-click: as tall as they are");
        waves.onValueChange = [this] { session.view.waveZoom = waves.getValue(); session.viewChanged(); };
        size.onChange = [this] (int i) { session.view.setTrackSize (i); session.viewChanged(); };
        all.onClick = [this] { session.view.hiddenTracks.clear(); session.viewChanged(); };
        none.onClick = [this] { for (auto* t : session.doc().tracks()) session.view.hiddenTracks.insert (t->id); session.viewChanged(); };
        used.onClick = [this]
        {
            auto& hidden = session.view.hiddenTracks;
            hidden.clear();
            for (auto* t : session.doc().tracks())
                if (session.selectedTracks.count (t->id) == 0 && ! containsSelected (t->id))
                    hidden.insert (t->id);
            session.viewChanged();
        };
        viewport.setViewedComponent (&list, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (8);
        groupPort.setViewedComponent (&groups, false);
        groupPort.setScrollBarsShown (true, false);
        groupPort.setScrollBarThickness (8);
        for (auto* c : std::initializer_list<Component*> { &size, &waves, &all, &none, &used, &viewport, &groupPort })
            addAndMakeVisible (c);
        size.setVisible (! ofMixer);
        waves.setVisible (! ofMixer);
        setSize (300, 540 + top());
        session.addChangeListener (this);
        refresh();
    }
    ~ViewPanel() override       { session.removeChangeListener (this); }

    void paint (Graphics& g) override
    {
        if (hide.isVisible())       // part of the window, not a bubble
        {
            g.fillAll (look::panel);
            g.setColour (look::outline);
            g.drawVerticalLine (getWidth() - 1, 0, (float) getHeight());
        }
        g.setFont (look::font (10));
        g.setColour (look::dim);
        g.drawText (ofMixer ? "SHOWN IN THE MIXER" : "SHOWN BESIDE THE TRACKS IN EDIT", 14, 8, 280, 16, Justification::left);
        if (! ofMixer)
        {
            g.drawText ("TRACK HEIGHT", 14, 104 + top(), 130, 16, Justification::left);
            g.drawText ("WAVE ZOOM", 160, 104 + top(), 80, 16, Justification::left);
            g.setColour (session.view.waveZoom > 1.01 ? look::lit : look::text);
            g.drawText ("x" + String (session.view.waveZoom, session.view.waveZoom < 10 ? 1 : 0), 226, 104 + top(), 60, 16, Justification::right);
            g.setColour (look::dim);
        }
        g.drawText ("TRACKS", 14, 158 + top(), 60, 20, Justification::centredLeft);
        look::drawPanel (g, viewport.getBounds().toFloat().expanded (1), look::panelDark);
        g.drawText ("GROUPS", 14, groupPort.getY() - 20, 200, 18, Justification::centredLeft);
        look::drawPanel (g, groupPort.getBounds().toFloat().expanded (1), look::panelDark);
    }

    void resized() override
    {
        hide.setBounds (getWidth() - 32, 4, 24, 20);
        for (size_t i = 0; i < toggles.size(); ++i)
            toggles[i].first->setBounds (14 + (int) (i % 3) * 92, 28 + (int) (i / 3) * 34, 88, 28);
        size.setBounds (14, 122 + top(), 132, 26);
        waves.setBounds (156, 122 + top(), 134, 26);
        used.setBounds (110, 158 + top(), 84, 20);
        all.setBounds (198, 158 + top(), 42, 20);
        none.setBounds (244, 158 + top(), 42, 20);
        const auto low = jlimit (40, 110, getHeight() / 5);
        groupPort.setBounds (14, getHeight() - 14 - low, 272, low);
        groups.setSize (groupPort.getMaximumVisibleWidth(), groups.getHeight());
        viewport.setBounds (14, 184 + top(), 272, jmax (20, groupPort.getY() - 26 - 184 - top()));
        list.setSize (viewport.getMaximumVisibleWidth(), list.getHeight());
    }

private:
    Session& session;
    const bool ofMixer;
    std::vector<std::pair<look::Button*, bool ViewState::*>> toggles;
    int top() const         { return (((int) toggles.size() + 2) / 3 - 2) * 34; }
    look::Button hide { "X", look::text, "Closes the panel" };
    look::Button rec { "REC", look::red, "The button that makes a track ready to record" }, monitor { "MON", look::lit, "The button for input monitoring" };
    look::Button input { "INPUT", look::text, "The choice of the sound card's input, or of the MIDI device, that a track records from" };
    look::Button phase { "PHASE", look::text, "The button that turns the phase of a track over" };
    look::Button delay { "DELAY", look::text, "By how many samples the plugins of each channel delay it" };
    look::Button peak { "PEAK", look::text, "The meters show the peak level, and below them stands the highest one so far. Click the number to measure anew, with Alt all of them" }, rms { "RMS", look::text, "The meters show the average level, nearer to how loud it sounds. Together with PEAK it is the brighter part" };
    look::Button inserts { "INSERTS", look::text, "The effects of each track" }, sends { "SENDS", look::text, "Sends to aux tracks" };
    look::Button output { "OUTPUT", look::text, "Where each track goes" }, group { "VCA GROUP", look::text, "The VCA Group of each track" }, levels { "VOL PAN", look::text, "Volume and pan" };
    look::Button comments { "COMMENTS", look::text, "Notes about the tracks" }, master { "MASTER", look::text, "The master track in Edit too. In Mix it is always there" };
    look::Choice size { { "S", "M", "L" }, "How high the tracks are in Edit" };
    Slider waves;
    look::Button all { "ALL", look::text, "Show all tracks" }, none { "NONE", look::text, "Hide all tracks" }, used { "SELECTED", look::text, "Show only the selected tracks" };
    Viewport viewport, groupPort;
    TrackList list;
    GroupList groups;

    bool containsSelected (const String& folder) const
    {
        for (auto& id : nd::routing::inside (session.doc(), folder))
            if (session.selectedTracks.count (id) != 0)
                return true;
        return false;
    }
    void changeListenerCallback (ChangeBroadcaster*) override       { refresh(); }
    void refresh()
    {
        auto& v = session.view;
        for (auto& [button, flag] : toggles)
            button->setToggleState (v.*flag, dontSendNotification);
        size.set (v.trackSize);
        waves.setValue (v.waveZoom, dontSendNotification);
        repaint (150, 100 + top(), 150, 24);
        list.refresh();
        groups.refresh();
    }
};
}

std::unique_ptr<Component> makeViewPanel (Session& s, std::function<void()> close)      { return std::make_unique<ViewPanel> (s, false, std::move (close)); }

void showViewPanel (Session& s, Component& button, bool ofMixer)
{
    CallOutBox::launchAsynchronously (std::make_unique<ViewPanel> (s, ofMixer), button.getScreenBounds(), nullptr);
}
