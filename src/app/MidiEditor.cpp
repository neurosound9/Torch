#include "MidiEditor.h"
#include "TrackTools.h"
#include "Touch.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr double shortest = 1.0 / 32;               ///< the shortest note that can be made by hand, in beats
constexpr const char* velocityLane = "velocity";
}

//==============================================================================
QuantisePanel::QuantisePanel (Session& s, std::function<std::vector<String>()> n) : session (s), notes (std::move (n))
{
    const auto now = session.quantiseSettings();
    int v = 2, k = 0;
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 3; ++j)
            if (std::abs (std::pow (0.5, i) * (j == 1 ? 2.0 / 3 : j == 2 ? 1.5 : 1.0) - now.step) < 1.0e-6)
            {
                v = i;
                k = j;
            }
    value.set (v);
    kind.set (k);
    value.onChange = kind.onChange = [this] (int) { changed(); };
    const auto slider = [this] (Slider& x, double is, const char* tip)
    {
        x.setSliderStyle (Slider::LinearHorizontal);
        x.setTextBoxStyle (Slider::TextBoxRight, false, 52, 20);
        x.setRange (0, 100, 1);
        x.setTextValueSuffix (" %");
        x.setValue (is * 100, dontSendNotification);
        x.setTooltip (tip);
        x.onValueChange = [this] { changed(); };
        addAndMakeVisible (x);
    };
    slider (strength, now.strength, "100 %: exactly onto the grid. Less: only a part of the way");
    slider (swing, now.swing, "Every second step comes later. 100 %: as triplets");
    starts.setToggleState (now.starts, dontSendNotification);
    ends.setToggleState (now.ends, dontSendNotification);
    for (auto* b : { &starts, &ends })
        b->onClick = [this, b]
        {
            b->setToggleState (! b->getToggleState(), dontSendNotification);
            changed();
        };
    apply.onClick = [this] { session.perform (midi::quantise (session.doc(), notes(), session.quantiseSettings())); };
    original.onClick = [this] { session.perform (midi::restoreTiming (session.doc(), notes())); };
    for (auto* c : std::initializer_list<Component*> { &value, &kind, &starts, &ends, &apply, &original })
        addAndMakeVisible (c);
    setSize (330, 214);
}

void QuantisePanel::changed()
{
    midi::Quantise q;
    q.step = std::pow (0.5, value.get()) * (kind.get() == 1 ? 2.0 / 3 : kind.get() == 2 ? 1.5 : 1.0);
    q.strength = strength.getValue() / 100;
    q.swing = swing.getValue() / 100;
    q.starts = starts.getToggleState();
    q.ends = ends.getToggleState();
    session.setQuantiseSettings (q);
}

void QuantisePanel::paint (Graphics& g)
{
    g.setColour (look::text);
    g.setFont (look::font (12));
    g.drawText ("QUANTISE", 12, 8, 200, 18, Justification::centredLeft);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    g.drawText ("STRENGTH", 12, 92, 70, 26, Justification::centredLeft);
    g.drawText ("SWING", 12, 120, 70, 26, Justification::centredLeft);
}

void QuantisePanel::resized()
{
    auto r = getLocalBounds().reduced (12, 8);
    r.removeFromTop (22);
    value.setBounds (r.removeFromTop (26));
    r.removeFromTop (6);
    kind.setBounds (r.removeFromTop (26));
    strength.setBounds (82, 94, getWidth() - 94, 22);
    swing.setBounds (82, 122, getWidth() - 94, 22);
    auto row = Rectangle<int> (12, 150, getWidth() - 24, 24);
    starts.setBounds (row.removeFromLeft (row.getWidth() / 2 - 3));
    ends.setBounds (row.withTrimmedLeft (6));
    row = { 12, 180, getWidth() - 24, 26 };
    original.setBounds (row.removeFromLeft (row.getWidth() / 2 - 3));
    apply.setBounds (row.withTrimmedLeft (6));
}

//==============================================================================
MidiEditor::MidiEditor (Session& s) : session (s)
{
    for (auto* c : std::initializer_list<Component*> { &grip, &pencil, &shapes, &quantise, &change, &scale, &hear, &dock, &close, &across, &down })
        addAndMakeVisible (c);
    const auto openHow = [this] { CallOutBox::launchAsynchronously (std::make_unique<QuantisePanel> (session, [safe = SafePointer<MidiEditor> (this)] { return safe != nullptr ? safe->meant() : std::vector<String>(); }), quantise.getScreenBounds(), nullptr); };
    pencil.onClick = [this]
    {
        session.setPreference ("midiPencil", pencil.getToggleState() ? "off" : "");
        refresh();
    };
    shapes.onChoose = [this] (Session::Pencil p) { session.setLanePencil (p); };
    shapes.onMove = [this] { resized(); repaint (0, 0, getWidth(), edge + topHeight); };
    shapes.open (session.preference ("midiPencil") != "off", true);
    quantise.onClick = [this, openHow]
    {
        if (quantise.rightClick)
            return openHow();
        session.perform (midi::quantise (session.doc(), meant(), session.quantiseSettings()));
    };
    change.onClick = [this] { showNotesMenu(); };
    scale.onClick = [this] { showScaleMenu(); };
    hear.onClick = [this]
    {
        session.setPreference ("hearNotes", hear.getToggleState() ? "off" : "");
        refresh();
    };
    dock.onClick = [this] { if (onDock) onDock(); };
    close.onClick = [this] { if (onClose) onClose(); };

    across.onMove = [this] (double to) { at().first = jmax (0.0, to); moved(); };
    across.onStretch = [this] (double from, double length, bool)
    {
        at().zoom = jlimit (2.0, 2000.0, noteArea().getWidth() / jmax (1.0e-6, length));
        at().first = jmax (0.0, from);
        moved();
    };
    across.onAll = [this] { fitNotes(); moved(); };
    down.onMove = [this] (double to) { at().top = to; moved(); };
    down.onStretch = [this] (double from, double length, bool)
    {
        at().row = jlimit (6.0, 40.0, noteArea().getHeight() / jmax (1.0, length));
        at().top = from;
        moved();
    };
    down.onAll = across.onAll;

    followed = session.selectedClips;
    if (at().lanes.isEmpty())
        at().lanes.add (velocityLane);
    session.addChangeListener (this);
    startTimerHz (30);
    refresh();
}

MidiEditor::~MidiEditor()
{
    silence();
    if (! preview.empty())
        session.endDrag();
    session.removeChangeListener (this);
}

void MidiEditor::Clicks::mouseDown (const MouseEvent& e)
{
    // menus and call-out boxes belong to whoever opened them
    if (e.eventComponent == nullptr || e.eventComponent->getTopLevelComponent()->isAlwaysOnTop())
        return;
    editor.inHand = e.eventComponent == &editor || editor.isParentOf (e.eventComponent);
}

//==============================================================================
const Document& MidiEditor::shown() const       { return preview.empty() ? session.shownDoc() : previewDocument; }

std::vector<const Entity*> MidiEditor::clips() const
{
    std::vector<const Entity*> out;
    for (auto& id : at().clips)
        if (auto* c = shown().find (id); c != nullptr && c->type == "midi")
            out.push_back (c);
    return out;
}

const Entity* MidiEditor::active() const
{
    if (auto* c = shown().find (at().active); c != nullptr && c->type == "midi" && at().clips.count (c->id) != 0)
        return c;
    const auto all = clips();
    return all.empty() ? nullptr : all.front();
}

Colour MidiEditor::colourOf (const Entity& clip) const
{
    auto* t = shown().find (trackOf (clip));
    const auto own = (int) clip.num ("colour");
    return look::onDark (look::track (own >= 0 ? own : t != nullptr ? (int) t->num ("colour") : 0));
}

String MidiEditor::nameOf (int pitch) const
{
    return MidiMessage::getMidiNoteName (pitch, true, true, 4);
}

/** The Pad Rack that the clip lies on: then each row is a pad, and the scale means nothing. */
String MidiEditor::rack() const
{
    auto* clip = clips().empty() ? nullptr : clips().front();
    auto* holder = clip != nullptr ? session.doc().find (clip->parent()) : nullptr;
    if (holder != nullptr && holder->type == "playlist")
        holder = session.doc().find (holder->parent());
    return holder != nullptr && routing::isRack (*holder) ? holder->id : String();
}

void MidiEditor::collectRows()
{
    if (mode != Mode::nothing && ! rows.empty())
        return;                 // nothing may move away under the mouse
    const auto& project = session.doc().project();
    const auto root = (int) project.num ("root"), scaleNow = rack().isNotEmpty() ? 0 : (int) project.num ("scale");
    std::set<int> used;
    if (scaleNow > 0)
        for (auto* c : clips())
            for (auto* n : session.doc().childrenOfType (c->id, "note"))
                used.insert ((int) n->num ("pitch"));
    std::vector<int> all;
    for (int p = 127; p >= 0; --p)
        if (scaleNow <= 0 || midi::isInScale (p, root, scaleNow) || used.count (p) != 0)
            all.push_back (p);
    if (all == rows)
        return;
    // the pitch in the middle stays there
    const auto half = noteArea().getHeight() / at().row / 2;
    const auto middle = rows.empty() ? -1 : rows[(size_t) jlimit (0, (int) rows.size() - 1, (int) (at().top + half))];
    rows = std::move (all);
    rowOf.fill (-1);
    for (size_t i = 0; i < rows.size(); ++i)
        rowOf[(size_t) rows[i]] = (int) i;
    if (middle >= 0)
    {
        const auto now = std::find_if (rows.begin(), rows.end(), [middle] (int p) { return p <= middle; });
        at().top = jlimit (0.0, jmax (0.0, (double) rows.size() - half * 2), (double) std::distance (rows.begin(), now) - std::floor (half));
    }
}

bool MidiEditor::isOutside (int pitch) const
{
    const auto& project = session.doc().project();
    return rack().isEmpty() && project.num ("scale") > 0 && ! midi::isInScale (pitch, (int) project.num ("root"), (int) project.num ("scale"));
}

//==============================================================================
int MidiEditor::laneArea() const
{
    const auto room = getHeight() - edge - topHeight - rulerHeight - barSize;
    return jlimit (0, jmax (0, room - 60), at().lanes.size() * at().laneHeight);
}

Rectangle<int> MidiEditor::rulerArea() const        { return { keyWidth, edge + topHeight, jmax (1, getWidth() - keyWidth - barSize), rulerHeight }; }

Rectangle<int> MidiEditor::noteArea() const
{
    const auto top = edge + topHeight + rulerHeight;
    return { keyWidth, top, jmax (1, getWidth() - keyWidth - barSize), jmax (1, getHeight() - top - barSize - laneArea()) };
}

Rectangle<int> MidiEditor::lanesArea() const        { return { 0, noteArea().getBottom(), getWidth() - barSize, laneArea() }; }

Rectangle<int> MidiEditor::laneAt (int i) const
{
    const auto all = lanesArea();
    const auto n = jmax (1, at().lanes.size());
    return all.withTop (all.getY() + all.getHeight() * i / n).withBottom (all.getY() + all.getHeight() * (i + 1) / n);
}

int MidiEditor::laneUnder (float y) const
{
    for (int i = 0; i < at().lanes.size(); ++i)
        if (const auto r = laneAt (i); y >= (float) r.getY() && y < (float) r.getBottom())
            return i;
    return -1;
}

int MidiEditor::pitchAt (float y) const
{
    const auto row = (int) std::floor (at().top + (y - (float) noteArea().getY()) / at().row);
    return rows.empty() ? 60 : rows[(size_t) jlimit (0, (int) rows.size() - 1, row)];
}

double MidiEditor::step() const         { const auto s = session.noteStep(); return s > 0 ? s : 0.25; }

double MidiEditor::snap (double beat, const ModifierKeys& mods) const
{
    const auto grid = session.noteStep();
    return jmax (0.0, grid > 0 && ! mods.isCommandDown() ? std::round (beat / grid) * grid : beat);
}

std::optional<Rectangle<float>> MidiEditor::boundsOf (const Entity& clip, const Entity& n) const
{
    const auto row = rowOf[(size_t) jlimit (0, 127, (int) n.num ("pitch"))];
    if (row < 0)
        return {};
    const auto x = xOf (clip.num ("start") + n.num ("start"));
    const auto h = (float) at().row;
    return Rectangle<float> (x, yOf (row), jmax (4.0f, (float) (n.num ("length") * at().zoom)), h);
}

const Entity* MidiEditor::noteAt (Point<float> p, Part* part) const
{
    if (! noteArea().toFloat().contains (p))
        return nullptr;
    // those of the active clip lie on top, and there the last one
    const Entity* best = nullptr;
    auto* mine = active();
    for (auto* c : clips())
        for (auto* n : shown().childrenOfType (c->id, "note"))
            if (const auto b = boundsOf (*c, *n); b && b->contains (p) && (best == nullptr || c == mine))
            {
                best = n;
                if (part != nullptr)
                {
                    const auto reach = jmin (touch::reach (7), b->getWidth() / 3);
                    *part = p.x > b->getRight() - reach ? Part::end : p.x < b->getX() + reach && b->getWidth() > 18 ? Part::begin : Part::middle;
                }
            }
    return best;
}

/** The clip a new note goes into. */
const Entity* MidiEditor::clipFor (double beat) const
{
    const auto covers = [beat] (const Entity& c) { return beat >= c.num ("start") && beat < c.num ("start") + c.num ("length"); };
    auto* mine = active();
    if (mine != nullptr && covers (*mine))
        return mine;
    for (auto* c : clips())
        if (covers (*c))
            return c;
    return mine;
}

Changes MidiEditor::roomFor (const Entity& clip, double end) const
{
    const auto from = clip.num ("start"), length = clip.num ("length");
    if (end <= length + 1.0e-6)
        return {};
    const auto bar = edits::barLength (session.doc());
    auto to = std::ceil ((from + end) / bar - 1.0e-6) * bar;
    for (auto* other : session.doc().childrenOfType (clip.parent(), "midi"))
        if (other->id != clip.id && other->num ("start") >= from + length - 1.0e-6)
            to = jmin (to, other->num ("start"));
    if (to <= from + length + 1.0e-6)
        return {};
    return { Change::set (clip.id, { { "length", to - from } }) };
}

//==============================================================================
void MidiEditor::show (std::set<String> ids)
{
    std::erase_if (ids, [this] (auto& id) { auto* c = session.doc().find (id); return c == nullptr || c->type != "midi"; });
    if (ids.empty())
        return;
    followed = session.selectedClips;
    if (ids == at().clips)
        return;
    at().clips = std::move (ids);
    if (at().clips.count (at().active) == 0)
        at().active = at().clips.count (session.selectedClip) != 0 ? session.selectedClip : *at().clips.begin();
    selected.clear();
    fitNotes();
    moved();
}

/** All the clips from side to side, and the notes in the middle. */
void MidiEditor::fitNotes()
{
    collectRows();
    const auto all = clips();
    if (all.empty())
        return;
    double from = 1.0e9, to = 0;
    int low = 1000, high = -1;
    for (auto* c : all)
    {
        from = jmin (from, c->num ("start"));
        to = jmax (to, c->num ("start") + c->num ("length"));
        for (auto* n : shown().childrenOfType (c->id, "note"))
            if (const auto row = rowOf[(size_t) jlimit (0, 127, (int) n->num ("pitch"))]; row >= 0)
            {
                low = jmin (low, row);
                high = jmax (high, row);
            }
    }
    const auto width = jmax (100, noteArea().getWidth());
    at().zoom = jlimit (2.0, 400.0, (width - 24) / jmax (0.25, to - from));
    at().first = jmax (0.0, from - 8 / at().zoom);
    const auto visible = noteArea().getHeight() / at().row;
    const auto centre = high >= low ? (low + high + 1) / 2.0 : 67.0;
    at().top = jlimit (0.0, jmax (0.0, (double) rows.size() - visible), std::round (centre - visible / 2));
}

void MidiEditor::moved()
{
    const auto visible = noteArea().getHeight() / at().row;
    at().top = jlimit (0.0, jmax (0.0, (double) rows.size() - visible), at().top);
    session.placeChanged();
    refresh();
}

void MidiEditor::layoutBars()
{
    const auto area = noteArea();
    across.setBounds (area.getX(), getHeight() - barSize, area.getWidth(), barSize);
    down.setBounds (getWidth() - barSize, area.getY(), barSize, area.getHeight());
    double end = 0;
    for (auto* c : clips())
        end = jmax (end, c->num ("start") + c->num ("length"));
    const auto width = area.getWidth() / at().zoom, visible = area.getHeight() / at().row;
    across.set (jmax (end + edits::barLength (session.doc()) * 2, at().first + width), at().first, width);
    down.set (jmax ((double) rows.size(), visible), at().top, visible);
}

/** A click on other MIDI clips in Edit brings those in here. */
void MidiEditor::followSelection()
{
    if (session.selectedClips == followed)
        return;
    show (session.selectedClips);
    followed = session.selectedClips;
}

void MidiEditor::refresh()
{
    if (mode == Mode::nothing)
        followSelection();
    collectRows();
    std::erase_if (selected, [this] (auto& id) { return shown().find (id) == nullptr; });
    const auto& project = session.doc().project();
    const auto s = (int) project.num ("scale"), root = (int) project.num ("root");
    scale.setToggleState (s > 0, dontSendNotification);
    scale.setButtonText (s > 0 ? (MidiMessage::getMidiNoteName (root, true, false, 4) + " " + midi::scaleNames()[s]).toUpperCase() : "NO SCALE");
    pencil.setToggleState (session.preference ("midiPencil") != "off", dontSendNotification);
    shapes.show (session.lanePencil);
    shapes.open (pencil.getToggleState());
    hear.setToggleState (session.preference ("hearNotes") != "off", dontSendNotification);
    dock.setButtonText (docked ? "WINDOW" : "DOCK");
    layoutBars();
    repaint();
}

void MidiEditor::setDocked (bool on)
{
    docked = on;
    grip.docked = on;
    refresh();
}

void MidiEditor::resized()
{
    auto r = getLocalBounds().withTrimmedTop (edge).removeFromTop (topHeight).reduced (6, 4);
    grip.setBounds (r.removeFromLeft (22));
    const auto right = [&r] (Component& c, int width) { c.setBounds (r.removeFromRight (width)); r.removeFromRight (4); };
    right (close, 26);
    right (dock, 62);
    r.removeFromRight (8);
    right (hear, 48);
    right (scale, 132);
    right (change, 58);
    right (quantise, 78);
    r.removeFromRight (8);
    shapes.setBounds (r.removeFromRight (shapes.getNowWidth()));
    right (pencil, 58);
    pencil.setBounds (pencil.getBounds().translated (4, 0));
    layoutBars();
}

//==============================================================================
std::vector<String> MidiEditor::meant() const
{
    if (! selected.empty())
        return { selected.begin(), selected.end() };
    return midi::notesIn (session.doc(), at().clips);
}

void MidiEditor::selectOnly (std::set<String> notes)
{
    selected = std::move (notes);
    repaint();
}

void MidiEditor::setPreview (Changes c)
{
    preview = std::move (c);
    if (preview.empty())
        session.endDrag();
    else
    {
        previewDocument = session.shownDoc();
        previewDocument.apply ({ "preview", {}, preview });
        session.showDrag (preview);
    }
    collectRows();
    repaint();
}

/** What was shown while dragging becomes real, as one step. */
void MidiEditor::finish()
{
    auto all = std::move (preview);
    preview.clear();
    if (! all.empty() && ! session.mayNot())
        session.perform (std::move (all));
    session.endDrag();
}

void MidiEditor::transpose (int by)
{
    const auto notes = meant();
    const auto& project = session.doc().project();
    const auto c = project.num ("scale") > 0 && std::abs (by) == 1 ? midi::stepInScale (session.doc(), notes, by, (int) project.num ("root"), (int) project.num ("scale"))
                                                                   : midi::transpose (session.doc(), notes, by);
    if (c.empty() && ! notes.empty())
        return session.showMessage ("THERE ARE NO NOTES FURTHER THAN THAT");
    session.perform (c);
    if (! notes.empty() && notes.size() < 12)
        if (auto* n = session.doc().find (notes.front()))
            if (auto* clip = session.doc().find (n->parent()))
                sound (trackOf (*clip), (int) n->num ("pitch"), (int) n->num ("velocity"));
}

void MidiEditor::nudge (double beats)
{
    Changes out;
    for (auto& id : selected)
        if (auto* n = session.doc().find (id))
        {
            if (n->num ("start") + beats < -1.0e-9)
                return;                 // all or none
            out.push_back (Change::set (id, { { "start", jmax (0.0, n->num ("start") + beats) }, { "was", -1 }, { "wasLength", -1 } }));
        }
    session.perform (out);
}

/** "from": where the first of them goes, in beats of the clip. */
void MidiEditor::paste (const std::vector<Kept>& notes, const String& clipId, double from)
{
    auto* clip = session.doc().find (clipId);
    if (clip == nullptr || notes.empty())
        return;
    double end = 0;
    Changes out;
    std::set<String> added;
    for (auto& n : notes)
    {
        const auto id = newId();
        added.insert (id);
        end = jmax (end, from + n.start + n.length);
        out.push_back (Change::add (id, "note", { { "parent", clipId }, { "pitch", n.pitch }, { "start", jmax (0.0, from + n.start) }, { "length", n.length }, { "velocity", n.velocity } }));
    }
    const auto room = roomFor (*clip, end);
    out.insert (out.begin(), room.begin(), room.end());
    session.perform (out);
    selectOnly (added);
}

bool MidiEditor::perform (Do what)
{
    finishRolling();
    if (! inHand || active() == nullptr)
        return false;
    if (what == Do::selectAll)
    {
        const auto all = midi::notesIn (session.doc(), at().clips);
        selectOnly ({ all.begin(), all.end() });
        return true;
    }
    if (what == Do::legato)
    {
        session.perform (midi::legato (session.doc(), meant()));
        return true;
    }
    if (what == Do::quantise)
    {
        quantise.triggerClick();
        return true;
    }
    if (what == Do::paste)
    {
        if (clipboard.empty())
            return false;
        auto* clip = active();
        const auto where = session.getBeat() - clip->num ("start");
        if (where < 0 || where > clip->num ("length"))
            session.showMessage ("PUT THE PLAYHEAD INTO THE CLIP FIRST");
        else
            paste (clipboard, clip->id, where);
        return true;
    }
    if (selected.empty())
        return what == Do::remove || what == Do::cut;       // the clip is not what is meant while one works in it

    double first = 1.0e9, end = 0;
    std::vector<Kept> notes;
    for (auto& id : selected)
        if (auto* n = session.doc().find (id))
            if (auto* clip = session.doc().find (n->parent()))
            {
                notes.push_back ({ clip->num ("start") + n->num ("start"), n->num ("length"), n->num ("pitch"), n->num ("velocity") });
                first = jmin (first, notes.back().start);
                end = jmax (end, notes.back().start + notes.back().length);
            }
    for (auto& n : notes)
        n.start -= first;

    const auto grid = step();
    switch (what)
    {
        case Do::cut:
        case Do::copy:
            clipboard = notes;
            if (what == Do::copy)
                break;
            [[fallthrough]];
        case Do::remove:
        {
            Changes out;
            for (auto& id : selected)
                out.push_back (Change::del (id));
            session.perform (out);
            break;
        }
        case Do::duplicate:
        {
            // what nearly fills a bar or a beat is meant to be repeated by the bar or the beat
            const auto bar = edits::barLength (session.doc()), length = end - first;
            const auto unit = length > bar * 0.75 ? bar : length > 0.75 ? 1.0 : grid;
            auto* clip = active();
            paste (notes, clip->id, first - clip->num ("start") + std::ceil (length / unit - 1.0e-6) * unit);
            break;
        }
        case Do::up:            transpose (1); break;
        case Do::down:          transpose (-1); break;
        case Do::octaveUp:      transpose (12); break;
        case Do::octaveDown:    transpose (-12); break;
        case Do::back:          nudge (-grid); break;
        case Do::forwards:      nudge (grid); break;
        case Do::paste: case Do::selectAll: case Do::quantise: break;
    }
    return true;
}

bool MidiEditor::keyPressed (const KeyPress& k)
{
    finishRolling();
    if (! inHand || selected.empty() || k != KeyPress::escapeKey)
        return false;
    selectOnly ({});
    return true;
}

//==============================================================================
void MidiEditor::sound (const String& track, int pitch, int velocity)
{
    if (sounding.track == track && sounding.pitch == pitch)
        return;
    silence();
    if (session.preference ("hearNotes") == "off" || session.isRecording())
        return;
    session.engine().playNote (track, MidiMessage::noteOn (1, pitch, (uint8) jlimit (1, 127, velocity)));
    sounding = { track, pitch, Time::getMillisecondCounter() };
}

void MidiEditor::silence()
{
    if (sounding.pitch >= 0)
        session.engine().playNote (sounding.track, MidiMessage::noteOff (1, sounding.pitch));
    sounding = {};
}

//==============================================================================
void MidiEditor::showNotesMenu (Rectangle<int> under)
{
    PopupMenu m;
    const auto run = [this] (auto make)
    {
        return [safe = SafePointer<MidiEditor> (this), make] { if (safe != nullptr) make (*safe); };
    };
    m.addSectionHeader (selected.empty() ? String ("ALL NOTES") : String ((int) selected.size()) + (selected.size() == 1 ? " NOTE" : " NOTES"));
    m.addItem ("Transpose...", run ([] (MidiEditor& e)
    {
        askForName ("Transpose, in semitones, + or -", "+12", [safe = SafePointer<MidiEditor> (&e)] (String text)
        {
            if (const auto by = text.getIntValue(); safe != nullptr && by != 0 && std::abs (by) <= 48)
                safe->transpose (by);
            else if (safe != nullptr)
                safe->session.showMessage ("A NUMBER FROM -48 TO 48, PLEASE");
        });
    }));
    m.addSeparator();
    m.addItem ("Legato", run ([] (MidiEditor& e) { e.session.perform (midi::legato (e.session.doc(), e.meant())); }));
    PopupMenu human;
    const std::tuple<const char*, double, double> amounts[] { { "A little", 0.015, 6 }, { "More", 0.035, 12 }, { "A lot", 0.07, 22 } };
    for (auto& [name, time, speed] : amounts)
        human.addItem (name, run ([time = time, speed = speed] (MidiEditor& e) { e.session.perform (midi::humanise (e.session.doc(), e.meant(), time, speed, Random::getSystemRandom())); }));
    m.addSubMenu ("Humanise", human);
    PopupMenu retrig;
    std::set<double> sizes;
    const auto chosen = meant();
    for (auto& id : chosen)
        if (auto* n = midi::retrigSource (session.doc(), id))
            sizes.insert (n->num ("retrig"));
    const auto addSize = [&] (const String& name, double beats)
    {
        const bool ticked = sizes.size() == 1 && std::abs (*sizes.begin() - beats) < 1.0e-6;
        retrig.addItem (name, true, ticked, run ([beats] (MidiEditor& e) { e.session.perform (midi::setRetrig (e.session.doc(), e.meant(), beats)); }));
    };
    addSize ("Off", 0);
    for (auto& [name, beats] : midi::retrigSizes())
        addSize (name, beats);
    m.addSubMenu ("Retrig", retrig, ! chosen.empty());
    m.addItem ("Timing as played", run ([] (MidiEditor& e) { e.session.perform (midi::restoreTiming (e.session.doc(), e.meant())); }));
    m.addSeparator();
    m.addItem ("Select all notes", run ([] (MidiEditor& e) { const auto all = midi::notesIn (e.session.doc(), e.at().clips); e.selectOnly ({ all.begin(), all.end() }); }));
    m.showMenuAsync (under.isEmpty() ? PopupMenu::Options().withTargetComponent (change) : PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (under)));
}

void MidiEditor::showScaleMenu()
{
    const auto& project = session.doc().project();
    const auto now = (int) project.num ("scale"), root = (int) project.num ("root");
    PopupMenu m;
    m.addSectionHeader ("ROOT");
    PopupMenu roots;
    for (int i = 0; i < 12; ++i)
        roots.addItem (MidiMessage::getMidiNoteName (i, true, false, 4), true, i == root, [&s = session, i] { s.perform ({ Change::set (Document::projectId, { { "root", i } }) }); });
    m.addSubMenu (MidiMessage::getMidiNoteName (root, true, false, 4), roots);
    m.addSectionHeader ("SCALE");
    for (int i = 0; i < midi::scaleNames().size(); ++i)
        m.addItem (midi::scaleNames()[i], true, i == now, [&s = session, i] { s.perform ({ Change::set (Document::projectId, { { "scale", i } }) }); });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (scale));
}

void MidiEditor::showLaneMenu (int index)
{
    PopupMenu m, add;
    const auto change = [this] (std::function<void (Session::Place::Keys&)> how)
    {
        return [safe = SafePointer<MidiEditor> (this), how]
        {
            if (safe == nullptr)
                return;
            how (safe->at());
            safe->moved();
        };
    };
    const auto now = at().lanes[index];
    StringArray keys { velocityLane };
    keys.addArray (midi::usualControls());
    for (auto* c : clips())                 // and whatever is in the clips
        for (auto* e : shown().childrenOfType (c->id, "cc"))
            keys.addIfNotAlreadyThere (e->str ("key"));
    const auto nameOfLane = [] (const String& k) { return k == velocityLane ? String ("VELOCITY") : midi::controlName (k); };
    m.addSectionHeader ("SHOW HERE");
    for (auto& k : keys)
    {
        m.addItem (nameOfLane (k), ! at().lanes.contains (k) || k == now, k == now, change ([k, index] (auto& a) { if (isPositiveAndBelow (index, a.lanes.size())) a.lanes.set (index, k); }));
        if (! at().lanes.contains (k))
            add.addItem (nameOfLane (k), change ([k] (auto& a) { a.lanes.add (k); }));
    }
    m.addItem ("Another controller...", [this, safe = SafePointer<MidiEditor> (this), index]
    {
        askForName ("Number of the controller, 0 to 127", "", [this, safe, index] (String text)
        {
            const auto n = text.trim().getIntValue();
            if (safe == nullptr || ! text.containsAnyOf ("0123456789") || n < 0 || n > 127 || ! isPositiveAndBelow (index, at().lanes.size()) || at().lanes.contains (String (n)))
                return;
            at().lanes.set (index, String (n));
            moved();
        });
    });
    m.addSeparator();
    m.addSubMenu ("One more lane", add, at().lanes.size() < 6);
    m.addItem ("Close this lane", at().lanes.size() > 1, false, change ([index] (auto& a) { if (isPositiveAndBelow (index, a.lanes.size())) a.lanes.remove (index); }));
    if (now != velocityLane)
    {
        Changes all;
        for (auto* c : clips())
            for (auto* e : session.doc().childrenOfType (c->id, "cc"))
                if (e->str ("key") == now)
                    all.push_back (Change::del (e->id));
        m.addItem ("Delete everything in it", ! all.empty(), false, [&s = session, all] { s.perform (all); });
    }
    m.showMenuAsync (touch::menuHere());
}

//==============================================================================
/** On an empty place the mouse draws. With Ctrl or Shift it selects, and so it does for somebody who only watches. */
bool MidiEditor::isPencil (const ModifierKeys& mods) const      { return pencil.getToggleState() && ! mods.isCommandDown() && ! mods.isShiftDown() && ! session.isObserver(); }

/** A note of one step, which gets longer while the mouse is dragged on. */
void MidiEditor::beginNote (Point<float> p)
{
    const auto beat = beatAt (p.x);
    auto* c = clipFor (beat);
    const auto from = c != nullptr ? std::floor (beat / step()) * step() - c->num ("start") : -1.0;
    if (from < 0)
        return;
    mode = Mode::draw;
    heldClip = c->id;
    held = justMade = newId();
    const auto pitch = pitchAt (p.y);
    const auto track = trackOf (*c);
    auto all = roomFor (*c, from + step());
    all.push_back (Change::add (held, "note", { { "parent", heldClip }, { "pitch", pitch }, { "start", from }, { "length", step() }, { "velocity", 100 } }));
    setPreview (std::move (all));
    selectOnly ({ held });
    sound (track, pitch, 100);
}

void MidiEditor::mouseMove (const MouseEvent& e)
{
    const auto p = e.position;
    auto cursor = MouseCursor (MouseCursor::NormalCursor);
    says.clear();
    Part part {};
    if (docked && p.y < edge)
        cursor = MouseCursor::UpDownResizeCursor;
    else if (laneArea() > 0 && std::abs (p.y - (float) lanesArea().getY()) < 4)
        cursor = MouseCursor::UpDownResizeCursor;
    else if (auto* n = noteAt (p, &part))
    {
        cursor = part == Part::middle ? MouseCursor::DraggingHandCursor : MouseCursor::LeftRightResizeCursor;
        says = nameOf ((int) n->num ("pitch")) + "   VELOCITY " + String (roundToInt (n->num ("velocity")));
        if (auto* source = midi::retrigSource (shown(), n->id))
            for (auto& [name, beats] : midi::retrigSizes())
                if (std::abs (source->num ("retrig") - beats) < 1.0e-6)
                    says << "   RETRIG " << name << ", ALT + WHEEL";
    }
    else if (noteArea().toFloat().contains (p))
    {
        if (isPencil (e.mods))
            cursor = look::pencilCursor();
        says = nameOf (pitchAt (p.y));
    }
    else if (p.x >= keyWidth && laneUnder (p.y) >= 0)
        cursor = look::pencilCursor();
    setMouseCursor (cursor);
    repaint (0, 0, getWidth(), edge + topHeight);
}

void MidiEditor::mouseDown (const MouseEvent& e)
{
    finishRolling();
    silence();
    mode = Mode::nothing;
    start = now = e.position;
    lastScreenY = e.getScreenY();
    preview.clear();
    copies.clear();
    dots.clear();
    speeds.clear();
    copying = justOne = together = false;
    if (e.getNumberOfClicks() < 2)
        justMade.clear();
    if (docked && e.y < edge)
    {
        mode = Mode::edge;
        return;
    }
    if (laneArea() > 0 && std::abs (e.y - lanesArea().getY()) < 4)
    {
        mode = Mode::lanes;
        return;
    }
    auto* clip = active();
    if (clip == nullptr)
        return;
    if (rulerArea().toFloat().contains (e.position))
    {
        mode = Mode::ruler;
        if (e.getNumberOfClicks() == 2)
            session.locate (snap (beatAt (e.position.x), e.mods));
        return;
    }
    const auto area = noteArea();
    if (laneIndex = laneUnder (e.position.y); laneIndex >= 0)
    {
        if (e.x < keyWidth || e.mods.isPopupMenu())
            return showLaneMenu (laneIndex);
        if (session.mayNot())
            return;
        mode = Mode::lane;
        laneKey = at().lanes[laneIndex];
        heldClip = clipFor (beatAt (e.position.x))->id;
        lastDot = e.position;
        // one of several selected ones: all of them go up and down together
        if (laneKey == velocityLane && selected.size() > 1)
            for (auto& id : selected)
                if (auto* n = session.doc().find (id))
                    if (auto* c = session.doc().find (n->parent()); c != nullptr && std::abs (xOf (c->num ("start") + n->num ("start")) - e.position.x) < 6)
                        together = true;
        return dragLane (e);
    }
    if (e.y < area.getY() || e.y >= area.getBottom())
        return;
    if (e.x < keyWidth)
    {
        const auto pitch = pitchAt (e.position.y);
        if (e.mods.isPopupMenu())
            return;
        mode = Mode::keys;
        return sound (trackOf (*clip), pitch, 100);
    }
    if (e.mods.isPopupMenu())
    {
        auto under = Rectangle<int> (1, 1).withPosition (e.getPosition());
        if (auto* n = noteAt (e.position))
        {
            auto* c = shown().find (n->parent());
            if (selected.count (n->id) == 0)
                selectOnly ({ n->id });
            if (const auto b = boundsOf (*c, *n))
                under = b->getSmallestIntegerContainer().getIntersection (noteArea());
        }
        return showNotesMenu (under);
    }

    Part part {};
    if (auto* n = noteAt (e.position, &part))
    {
        held = n->id;
        auto* c = shown().find (n->parent());
        heldClip = c->id;
        if (std::exchange (at().active, c->id) != c->id)
            session.placeChanged();
        const auto pitch = (int) n->num ("pitch"), speed = (int) n->num ("velocity");
        const auto track = trackOf (*c);
        if (e.mods.isShiftDown())
        {
            if (selected.erase (held) != 0)
                return repaint();
            selected.insert (held);
        }
        else if (selected.count (held) == 0)
            selectOnly ({ held });
        else
            justOne = true;                 // if it is not dragged, only this one stays selected
        if (session.mayNot())
            return;
        copying = e.mods.isAltDown();
        mode = part == Part::end ? Mode::end : part == Part::begin ? Mode::begin : Mode::move;
        sound (track, pitch, speed);
        return repaint();
    }

    const bool twice = ! pencil.getToggleState() && e.getNumberOfClicks() == 2;
    if ((isPencil (e.mods) || twice) && ! session.mayNot())
        return beginNote (e.position);
    mode = Mode::choose;
    before = e.mods.isShiftDown() ? selected : std::set<String>();
    selectOnly (before);
}

void MidiEditor::mouseDrag (const MouseEvent& e)
{
    now = e.position;
    switch (mode)
    {
        case Mode::nothing:     break;
        case Mode::edge:
        {
            const auto by = lastScreenY - e.getScreenY();
            lastScreenY = e.getScreenY();
            if (onStretch)
                onStretch (by);
            break;
        }
        case Mode::lanes:
        {
            const auto by = lastScreenY - e.getScreenY();
            if (const auto each = by / jmax (1, at().lanes.size()); each != 0)
            {
                lastScreenY = e.getScreenY();
                at().laneHeight = jlimit (30, 240, at().laneHeight + each);
                moved();
            }
            break;
        }
        case Mode::ruler:
        {
            // the same stretch as in Edit: the loop if it is on, and otherwise what is selected
            if (e.getDistanceFromDragStart() < 3 && ! drawsRange)
                break;
            drawsRange = true;
            const auto a = snap (beatAt (start.x), e.mods), b = snap (beatAt (e.position.x), e.mods);
            if (session.shownLoop().on)     newLoop = { jmin (a, b), jmax (a, b), true };
            else                            session.selectTime (a, b);
            repaint();
            break;
        }
        case Mode::keys:
            if (auto* c = active())
                sound (trackOf (*c), pitchAt (e.position.y), 100);
            break;
        case Mode::choose:
        {
            const auto r = Rectangle<float> (start, now);
            auto all = before;
            for (auto* c : clips())
                for (auto* n : shown().childrenOfType (c->id, "note"))
                    if (const auto b = boundsOf (*c, *n); b && b->intersects (r))
                        all.insert (n->id);
            selectOnly (std::move (all));
            break;
        }
        case Mode::move: case Mode::end: case Mode::begin: case Mode::draw:     dragNotes (e); break;
        case Mode::lane:        dragLane (e); break;
    }
}

void MidiEditor::dragNotes (const MouseEvent& e)
{
    if (mode != Mode::draw && preview.empty() && e.getDistanceFromDragStart() < 3)
        return;
    justOne = false;
    const auto beats = (e.position.x - start.x) / at().zoom;
    const auto& doc = session.doc();

    if (mode == Mode::draw)
    {
        auto* c = doc.find (heldClip);
        if (c == nullptr || preview.empty())
            return;
        auto& p = preview.back().props;
        const auto from = (double) p["start"];
        const auto length = jmax (step(), snap (beatAt (e.position.x), e.mods) - c->num ("start") - from);
        const auto pitch = pitchAt (e.position.y);
        auto all = roomFor (*c, from + length);
        all.push_back (Change::add (held, "note", { { "parent", heldClip }, { "pitch", pitch }, { "start", from }, { "length", length }, { "velocity", 100 } }));
        setPreview (std::move (all));
        return sound (trackOf (*c), pitch, 100);
    }

    auto* n = doc.find (held);
    auto* c = n != nullptr ? doc.find (n->parent()) : nullptr;
    if (c == nullptr)
        return;
    const auto origin = c->num ("start") + n->num ("start");
    Changes all;
    std::map<String, double> ends;              // by clip: up to where there are notes now

    if (mode == Mode::move)
    {
        auto by = e.mods.isCommandDown() || session.noteStep() <= 0 ? beats : snap (origin + beats, e.mods) - origin;
        if (std::abs (e.position.x - start.x) < 3)
            by = 0;                             // straight up or down
        auto rowsBy = roundToInt ((e.position.y - start.y) / at().row);
        for (auto& id : selected)
            if (auto* x = doc.find (id))
            {
                by = jmax (by, -x->num ("start"));
                const auto row = rowOf[(size_t) (int) x->num ("pitch")];
                rowsBy = jlimit (-row, (int) rows.size() - 1 - row, rowsBy);
            }
        for (auto& id : selected)
            if (auto* x = doc.find (id))
            {
                const auto at = x->num ("start") + by;
                const auto pitch = rows[(size_t) (rowOf[(size_t) (int) x->num ("pitch")] + rowsBy)];
                ends[x->parent()] = jmax (ends[x->parent()], at + x->num ("length"));
                if (copying)
                {
                    auto& copy = copies[id];
                    if (copy.isEmpty())
                        copy = newId();
                    all.push_back (Change::add (copy, "note", { { "parent", x->parent() }, { "pitch", pitch }, { "start", at }, { "length", x->num ("length") }, { "velocity", x->num ("velocity") } }));
                }
                else if (by != 0)
                    all.push_back (Change::set (id, { { "pitch", pitch }, { "start", at }, { "was", -1 }, { "wasLength", -1 } }));
                else if (rowsBy != 0)
                    all.push_back (Change::set (id, { { "pitch", pitch } }));
            }
        sound (trackOf (*c), rows[(size_t) (rowOf[(size_t) (int) n->num ("pitch")] + rowsBy)], (int) n->num ("velocity"));
        says = nameOf (rows[(size_t) (rowOf[(size_t) (int) n->num ("pitch")] + rowsBy)]);
    }
    else
    {
        const bool end = mode == Mode::end;
        const auto edgeAt = origin + (end ? n->num ("length") : 0.0);
        const auto by = snap (edgeAt + beats, e.mods) - edgeAt;
        for (auto& id : selected)
            if (auto* x = doc.find (id))
            {
                const auto from = x->num ("start"), length = x->num ("length");
                const auto shift = end ? 0.0 : jlimit (-from, jmax (-from, length - shortest), by);
                const auto longer = end ? jmax (shortest, length + by) : length - shift;
                ends[x->parent()] = jmax (ends[x->parent()], from + shift + longer);
                if (by != 0)
                    all.push_back (Change::set (id, { { "start", from + shift }, { "length", longer }, { "was", -1 }, { "wasLength", -1 } }));
            }
    }
    for (auto& [id, end] : ends)
        if (auto* clip = doc.find (id); clip != nullptr && ! all.empty())
        {
            const auto room = roomFor (*clip, end);
            all.insert (all.begin(), room.begin(), room.end());
        }
    setPreview (std::move (all));
}

void MidiEditor::dragLane (const MouseEvent& e)
{
    const auto lane = laneAt (laneIndex).toFloat().reduced (0, 4);
    const auto valueAt = [&] (float y) { return jlimit (0.0, 1.0, (double) ((lane.getBottom() - y) / jmax (1.0f, lane.getHeight()))); };
    using P = Session::Pencil;
    const auto shape = e.mods.isShiftDown() ? P::line : pencil.getToggleState() ? session.lanePencil : P::free;
    const bool swings = shape == P::wave || shape == P::triangle;
    const auto& doc = session.doc();
    auto a = shape == P::free ? lastDot : start, b = e.position;
    lastDot = b;
    if (swings)         // whole steps of the grid
    {
        a.x = xOf (snap (beatAt (a.x), e.mods));
        b.x = xOf (snap (beatAt (b.x), e.mods));
    }
    if (a.x > b.x)
        std::swap (a, b);
    const auto between = [&] (float x)
    {
        if (swings)
        {
            const auto centre = valueAt (start.y);
            return jlimit (0.0, 1.0, centre + (valueAt (e.position.y) - centre) * (shape == P::wave ? draw::waveAt : draw::triangleAt) ((beatAt (x) - beatAt (a.x)) / jmax (1.0e-3, step())));
        }
        return valueAt (b.x - a.x < 0.5f ? e.position.y : a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x));
    };
    if (shape != P::free)
    {
        dots.clear();
        speeds.clear();
    }

    Changes all;
    if (laneKey == velocityLane)
    {
        if (together && ! swings)
        {
            const auto by = (valueAt (e.position.y) - valueAt (start.y)) * 127;
            for (auto& id : selected)
                if (auto* n = doc.find (id))
                    speeds[id] = jlimit (1.0, 127.0, std::round (n->num ("velocity") + by));
        }
        else
            for (auto* c : clips())
                for (auto* n : doc.childrenOfType (c->id, "note"))
                    if (const auto x = xOf (c->num ("start") + n->num ("start")); x >= a.x - 4 && x <= b.x + 4 && (selected.size() < 2 || selected.count (n->id) != 0))
                        speeds[n->id] = jlimit (1.0, 127.0, std::round (between (jlimit (a.x, b.x, x)) * 127));
        for (auto& [id, v] : speeds)
            if (auto* n = doc.find (id); n != nullptr && n->num ("velocity") != v)
                all.push_back (Change::set (id, { { "velocity", v } }));
        says = "VELOCITY " + String (roundToInt (valueAt (e.position.y) * 127));
    }
    else if (auto* c = doc.find (heldClip))
    {
        // as many as there are pixels, or as can be told apart
        const auto from = c->num ("start"), length = c->num ("length");
        const auto distance = jmax (1.0f, (float) (at().zoom / 32));
        const auto put = [&] (float x)
        {
            const auto beat = jlimit (0.0, length, beatAt (x) - from);
            // what is drawn over again goes
            dots[beat] = between (x);
        };
        if (shape == P::free)
            dots.erase (dots.lower_bound (beatAt (a.x) - from), dots.upper_bound (beatAt (b.x) - from));
        for (auto x = a.x; x < b.x; x += distance)
            put (x);
        put (b.x);
        std::vector<draw::Dot> drawn;
        for (auto& [beat, v] : dots)
            drawn.push_back ({ beat, v });
        all = midi::writeControl (doc, heldClip, laneKey, drawn);
        const auto v = valueAt (e.position.y);
        says = midi::controlName (laneKey).toUpperCase() + " " + (laneKey == "64" ? String (v >= 0.5 ? "ON" : "OFF") : laneKey == "bend" ? String (roundToInt (v * 200 - 100)) + " %" : String (roundToInt (v * 127)));
    }
    setPreview (std::move (all));
}

void MidiEditor::mouseUp (const MouseEvent& e)
{
    const auto was = std::exchange (mode, Mode::nothing);
    if (was == Mode::ruler)
    {
        const auto l = std::exchange (newLoop, {});
        if (! std::exchange (drawsRange, false))
        {
            if (e.getNumberOfClicks() < 2)
                session.clickAt (snap (beatAt (e.position.x), e.mods));
        }
        else if (l.hasRange())
            session.setLoop (l);
        else if (! session.range.isEmpty() && (session.hasPointer() || ! session.isPlaying()))
            session.clickAt (session.selectedBeats().getStart());
    }
    silence();
    if (! preview.empty())
    {
        if (copying)
        {
            std::set<String> added;
            for (auto& [from, to] : copies)
                added.insert (to);
            finish();
            selectOnly (std::move (added));
        }
        else
            finish();
    }
    else if (was == Mode::lane)
        session.endDrag();
    else if (justOne && was == Mode::move)
        selectOnly ({ held });
    refresh();
}

void MidiEditor::mouseDoubleClick (const MouseEvent& e)
{
    if (! noteArea().contains (e.getPosition()) || session.mayNot() || e.getNumberOfClicks() != 2)
        return;
    // the first of the two clicks may have made the note
    if (auto* n = noteAt (e.position); n != nullptr && n->id != justMade)
    {
        mode = Mode::nothing;
        session.perform ({ Change::del (String (n->id)) });
    }
}

/** The note with Retrig that lies there, also between its repeats and where it was longer before. */
const Entity* MidiEditor::retrigAt (Point<float> p) const
{
    const auto& doc = shown();
    if (auto* n = noteAt (p))
    {
        auto* source = midi::retrigSource (doc, n->id);
        return source != nullptr && source->num ("retrig") > 0 ? source : nullptr;
    }
    if (! noteArea().toFloat().contains (p))
        return nullptr;
    const auto pitch = pitchAt (p.y);
    for (auto* c : clips())
    {
        const auto beat = beatAt (p.x) - c->num ("start");
        const auto notes = doc.childrenOfType (c->id, "note");
        for (auto* n : notes)
        {
            if (n->num ("retrig") <= 0 || (int) n->num ("pitch") != pitch || beat < n->num ("start"))
                continue;
            auto end = n->num ("start") + jmax (n->num ("full"), n->num ("length"));
            for (auto* r : notes)
                if (r->str ("of") == n->id)
                    end = jmax (end, r->num ("start") + r->num ("length"));
            if (beat < end)
                return n;
        }
    }
    return nullptr;
}

/** All turns of the wheel up to a short rest are one step back for Undo. */
void MidiEditor::roll (const String& note, int by)
{
    auto more = midi::roll (shown(), note, by);
    if (more.empty())
        return;
    auto all = preview;
    all.insert (all.end(), more.begin(), more.end());
    rolling = true;
    rolledAt = Time::getMillisecondCounter();
    setPreview (std::move (all));
}

void MidiEditor::finishRolling()
{
    if (std::exchange (rolling, false))
        finish();
}

void MidiEditor::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    auto& k = at();
    if (auto* n = e.mods.isAltDown() && mode == Mode::nothing && ! session.mayNot() ? retrigAt (e.position) : nullptr)
    {
        turned = w.isSmooth ? turned + w.deltaY : 0.0f;
        const auto by = w.isSmooth ? (int) (turned / 0.2f) : w.deltaY > 0 ? 1 : w.deltaY < 0 ? -1 : 0;
        turned -= (float) by * (w.isSmooth ? 0.2f : 0.0f);
        const auto id = n->id;
        for (int i = 0; i < std::abs (by); ++i)
            roll (id, by);
        return;
    }
    if (e.mods.isAltDown())
    {
        const auto under = k.top + (e.position.y - (float) noteArea().getY()) / k.row;
        k.row = jlimit (6.0, 40.0, k.row * std::exp (w.deltaY * 1.0));
        k.top = under - (e.position.y - (float) noteArea().getY()) / k.row;
    }
    else if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        const auto under = beatAt (e.position.x);
        k.zoom = jlimit (2.0, 2000.0, k.zoom * std::exp (w.deltaY * 1.5));
        k.first = jmax (0.0, under - (e.position.x - keyWidth - margin) / k.zoom);
    }
    else
    {
        const auto dx = e.mods.isShiftDown() && w.deltaX == 0 ? w.deltaY : w.deltaX;
        k.first = jmax (0.0, k.first - dx * 400 / k.zoom);
        if (! e.mods.isShiftDown())
            k.top -= w.deltaY * 16;
    }
    moved();
}

/** What is selected can be taken hold of with one finger, anything else moves along with the notes under it. */
touch::One MidiEditor::touchOne (Point<float> p, Component& on)
{
    if (&on != this || ! noteArea().toFloat().contains (p) || pencil.getToggleState())
        return touch::One::drag;
    const auto* n = noteAt (p);
    return n == nullptr ? touch::One::panOrFrame : selected.count (n->id) != 0 ? touch::One::drag : touch::One::pan;
}

void MidiEditor::touchPan (Point<float> by)
{
    auto& k = at();
    k.first = jmax (0.0, k.first - by.x / k.zoom);
    k.top -= by.y / k.row;
    moved();
}

void MidiEditor::touchZoom (float factor, bool upright, Point<float> centre)
{
    auto& k = at();
    if (upright)
    {
        const auto y = centre.y - (float) noteArea().getY();
        const auto under = k.top + y / k.row;
        k.row = jlimit (6.0, 40.0, k.row * factor);
        k.top = under - y / k.row;
    }
    else
    {
        const auto under = beatAt (centre.x);
        k.zoom = jlimit (2.0, 2000.0, k.zoom * factor);
        k.first = jmax (0.0, under - (centre.x - keyWidth - margin) / k.zoom);
    }
    moved();
}

//==============================================================================
var MidiEditor::placeOf (Point<float> p) const
{
    if (noteArea().toFloat().contains (p) && ! rows.empty())
    {
        const auto row = at().top + (p.y - (float) noteArea().getY()) / at().row;
        const auto whole = jlimit (0, (int) rows.size() - 1, (int) std::floor (row));
        return message ("p", { { "in", "keys" }, { "b", beatAt (p.x) }, { "pitch", rows[(size_t) whole] }, { "part", row - whole } });
    }
    const auto lane = p.x >= keyWidth ? laneUnder (p.y) : -1;
    if (lane >= 0)
        return message ("p", { { "in", "keys" }, { "b", beatAt (p.x) }, { "lane", at().lanes[lane] }, { "part", (p.y - (float) laneAt (lane).getY()) / (float) jmax (1, laneAt (lane).getHeight()) } });
    return message ("p", { { "in", "keys" }, { "x", p.x }, { "y", p.y } });
}

std::optional<Point<float>> MidiEditor::pointFor (const var& v) const
{
    if (v["in"].toString() != "keys")
        return {};
    const auto part = (float) jlimit (0.0, 1.0, (double) v["part"]);
    Point<float> p;
    if (v.hasProperty ("pitch"))
    {
        const auto row = rowOf[(size_t) jlimit (0, 127, (int) v["pitch"])];
        p = { xOf ((double) v["b"]), yOf (row) + part * (float) at().row };
        return row >= 0 && noteArea().toFloat().contains (p) ? std::optional (p) : std::nullopt;
    }
    if (v.hasProperty ("lane"))
    {
        const auto i = at().lanes.indexOf (v["lane"].toString());
        if (i < 0)
            return {};
        const auto r = laneAt (i).toFloat();
        p = { xOf ((double) v["b"]), r.getY() + part * r.getHeight() };
        return p.x >= keyWidth && p.x < r.getRight() ? std::optional (p) : std::nullopt;
    }
    p = { (float) (double) v["x"], (float) (double) v["y"] };
    return getLocalBounds().toFloat().contains (p) ? std::optional (p) : std::nullopt;
}

//==============================================================================
void MidiEditor::paintKeys (Graphics& g)
{
    const auto area = noteArea();
    const auto h = (float) at().row;
    g.setFont (look::font (jlimit (8.0f, 11.0f, h - 3)));
    // As on a piano: a white key reaches half behind the black ones beside it, and the black ones are shorter and lie on top.
    const auto isBlack = [] (int pitch) { return pitch >= 0 && pitch < 128 && MidiMessage::isMidiNoteBlack (pitch); };
    // with a scale some keys are missing
    const auto beside = [this] (int row, int by) { return isPositiveAndBelow (row + by, (int) rows.size()) && rows[(size_t) (row + by)] == rows[(size_t) row] - by; };
    const auto width = (float) keyWidth - 3, shorter = std::round (width * 0.6f);
    if (const auto pads = rack(); pads.isNotEmpty())
    {
        const auto there = nd::pads::of (session.doc(), pads);
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto pitch = rows[(size_t) i];
            const auto y = yOf (i);
            if (y > (float) area.getBottom() || y + h < (float) area.getY())
                continue;
            const auto pad = there.find (pitch);
            const bool full = pad != there.end(), on = sounding.pitch == pitch;
            const Rectangle<float> r (0, y, width, h - 0.8f);
            g.setColour (on ? look::orange : full ? look::control : look::panelDark);
            g.fillRoundedRectangle (r, 2);
            if (full)
            {
                g.setColour (look::track ((int) pad->second->num ("colour")));
                g.fillRect (r.withWidth (3));
            }
            if (! full && h < 9 && pitch % 12 != 0)
                continue;
            g.setColour (on ? look::background : full ? look::text : look::faint);
            g.drawText (full ? pad->second->str ("name") : nd::pads::nameOfNote (pitch), r.withTrimmedLeft (7).withTrimmedRight (3), full ? Justification::centredLeft : Justification::centredRight);
        }
        return;
    }
    const auto ivory = Colour (0xffd6d7da), ebony = Colour (0xff1b1c20);
    for (const bool black : { false, true })
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto pitch = rows[(size_t) i];
            const auto y = yOf (i);
            if (isBlack (pitch) != black || y - h > (float) area.getBottom() || y + h * 2 < (float) area.getY())
                continue;
            const bool on = sounding.pitch == pitch;
            const Rectangle<float> row (0, y, black ? shorter : width, h);
            const auto r = black ? row.reduced (0, h * 0.06f)
                                 : row.withTop (y - (isBlack (pitch + 1) && beside (i, -1) ? h / 2 : 0)).withBottom (y + h + (isBlack (pitch - 1) && beside (i, 1) ? h / 2 : 0)).withTrimmedBottom (0.8f);
            const auto round = jmin (3.0f, h / 4);
            Path key;
            key.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), round, round, false, true, false, true);
            g.setColour (on ? look::orange : black ? ebony : ivory);
            g.fillPath (key);
            if (black && ! on)
            {
                // the light on its upper side
                g.setColour (Colours::white.withAlpha (0.13f));
                g.fillRect (r.withHeight (jmax (1.0f, h * 0.16f)).withTrimmedRight (round));
            }
            if (h >= 9 || pitch % 12 == 0)
            {
                g.setColour (on ? look::background : isOutside (pitch) ? look::red : black ? ivory.withAlpha (0.8f) : look::background.withAlpha (pitch % 12 == 0 ? 1.0f : 0.6f));
                g.drawText (MidiMessage::getMidiNoteName (pitch, true, pitch % 12 == 0, 4), row.withTrimmedRight (5), Justification::centredRight);
            }
        }
}

void MidiEditor::paintLane (Graphics& g, int index)
{
    const auto r = laneAt (index);
    const auto key = at().lanes[index];
    g.setColour (look::panel);
    g.fillRect (r.withTrimmedRight (r.getWidth() - keyWidth));
    g.setColour (look::text);
    g.setFont (look::font (10));
    g.drawFittedText ((key == velocityLane ? String ("Velocity") : midi::controlName (key)).toUpperCase(), r.withWidth (keyWidth).reduced (8, 4).withTrimmedRight (8), Justification::topLeft, 2);
    Path arrow;
    arrow.addTriangle (keyWidth - 15.0f, (float) r.getY() + 8, keyWidth - 7.0f, (float) r.getY() + 8, keyWidth - 11.0f, (float) r.getY() + 13);
    g.setColour (look::dim);
    g.fillPath (arrow);
    g.setColour (look::outline);
    g.drawHorizontalLine (r.getY(), 0, (float) getWidth());

    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (r.withTrimmedLeft (keyWidth));
    const auto body = r.toFloat().reduced (0, 4);
    auto* mine = active();
    const auto y = [&] (double v) { return body.getBottom() - (float) v * body.getHeight(); };
    if (key == velocityLane)
    {
        for (int pass = 0; pass < 2; ++pass)                    // the selected ones on top
            for (auto* c : clips())
                for (auto* n : shown().childrenOfType (c->id, "note"))
                {
                    const bool chosen = selected.count (n->id) != 0;
                    if (chosen != (pass == 1))
                        continue;
                    const auto x = xOf (c->num ("start") + n->num ("start")), top = y (n->num ("velocity") / 127);
                    g.setColour (chosen ? Colours::white : colourOf (*c).withAlpha (c == mine ? 1.0f : 0.45f));
                    g.fillRect (x - 0.75f, top, 1.5f, body.getBottom() - top);
                    g.fillEllipse (x - 3, top - 3, 6, 6);
                }
        return;
    }
    if (key == "bend")
    {
        g.setColour (look::outline);
        g.drawHorizontalLine (roundToInt (y (0.5)), (float) keyWidth, (float) getWidth());
    }
    for (auto* c : clips())
    {
        std::vector<std::pair<double, double>> all;
        for (auto* e : shown().childrenOfType (c->id, "cc"))
            if (e->str ("key") == key && e->num ("start") < c->num ("length"))
                all.push_back ({ e->num ("start"), e->num ("value") });
        std::stable_sort (all.begin(), all.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        const auto from = c->num ("start");
        const auto right = xOf (from + c->num ("length")), zero = y (key == "bend" ? 0.5 : 0.0);
        Path line, fill;
        auto v = midi::restOf (key);
        line.startNewSubPath (xOf (from), y (v));
        for (auto& [beat, value] : all)
        {
            line.lineTo (xOf (from + beat), y (v));
            line.lineTo (xOf (from + beat), y (value));
            v = value;
        }
        line.lineTo (right, y (v));
        fill = line;
        fill.lineTo (right, zero);
        fill.lineTo (xOf (from), zero);
        fill.closeSubPath();
        const auto colour = colourOf (*c).withMultipliedAlpha (c == mine ? 1.0f : 0.45f);
        g.setColour (colour.withMultipliedAlpha (0.22f));
        g.fillPath (fill);
        g.setColour (all.empty() ? look::faint : colour);
        g.strokePath (line, PathStrokeType (1.5f));
    }
}

void MidiEditor::paint (Graphics& g)
{
    g.fillAll (look::panelDark);
    const auto area = noteArea();
    const auto& doc = shown();
    const auto h = (float) at().row;
    const auto root = (int) doc.project().num ("root"), scaleNow = rack().isNotEmpty() ? 0 : (int) doc.project().num ("scale");
    const auto all = clips();
    auto* mine = active();
    const auto bar = edits::barLength (doc);

    {
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (Rectangle<int> (0, area.getY(), area.getRight(), area.getHeight()));
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto y = yOf (i);
            if (y > (float) area.getBottom() || y + h < (float) area.getY())
                continue;
            const auto pitch = rows[(size_t) i];
            // of those outside the scale only the ones with notes are here, and they stand out
            const bool dark = scaleNow <= 0 && MidiMessage::isMidiNoteBlack (pitch);
            g.setColour (isOutside (pitch) ? look::panel.overlaidWith (look::red.withAlpha (0.20f)) : dark ? look::background : scaleNow > 0 && (pitch - root + 120) % 12 == 0 ? look::panel.overlaidWith (look::cyan.withAlpha (0.13f)) : look::panel);
            g.fillRect ((float) keyWidth, y, (float) getWidth(), h - 0.5f);
        }
        paintKeys (g);
    }

    // the grid, also in the lanes and the ruler
    const auto bottom = (float) lanesArea().getBottom();
    {
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (Rectangle<int> (area.getX(), rulerArea().getY(), area.getWidth(), (int) bottom - rulerArea().getY()));
        auto line = step();
        while (line * at().zoom < 8)
            line *= 2;
        const auto barsApart = jmax (1, nextPowerOfTwo ((int) std::ceil (34 / jmax (0.01, bar * at().zoom))));
        for (auto n = (int64) std::floor (at().first / line); xOf ((double) n * line) < (float) getWidth(); ++n)
        {
            const auto beat = (double) n * line;
            const bool isBar = std::abs (std::remainder (beat, bar)) < 1.0e-6, isBeat = std::abs (std::remainder (beat, 1.0)) < 1.0e-6;
            g.setColour (look::gridLine (isBar ? look::faint : isBeat ? look::outline : look::raised));
            g.drawVerticalLine (roundToInt (xOf (beat)), (float) area.getY() - (isBar ? 6.0f : 0.0f), bottom);
        }
        g.setFont (look::font (10));
        g.setColour (look::dim);
        for (auto n = jmax (0, (int) std::floor (at().first / bar) / barsApart * barsApart); xOf (n * bar) < (float) getWidth(); n += barsApart)
            g.drawText (String (n + 1), roundToInt (xOf (n * bar)) + 4, rulerArea().getY(), 40, rulerHeight, Justification::centredLeft);
        // grey: what is selected. Green: the loop
        const auto stretch = [&] (double from, double to, Colour colour)
        {
            const Rectangle<float> band (xOf (from), (float) rulerArea().getY() + 1, jmax (2.0f, xOf (to) - xOf (from)), (float) rulerHeight - 2);
            g.setColour (colour);
            g.fillRoundedRectangle (band.withHeight (4), 2);
            for (auto x : { band.getX(), band.getRight() - 2 })
                g.fillRect (x, band.getY(), 2.0f, 8.0f);
            g.setColour (colour.withAlpha (0.10f));
            g.fillRect (band);
        };
        if (! session.range.isEmpty())
            stretch (session.selectedBeats().getStart(), session.selectedBeats().getEnd(), look::dim);
        if (const auto& l = newLoop.hasRange() ? newLoop : session.shownLoop(); l.on && l.hasRange())
            stretch (l.from, l.to, look::green);

        // where there is no clip
        g.reduceClipRegion (Rectangle<int> (area.getX(), area.getY(), area.getWidth(), (int) bottom - area.getY()));
        RectangleList<float> nothing (Rectangle<float> ((float) area.getX(), (float) area.getY(), (float) area.getWidth(), bottom - (float) area.getY()));
        for (auto* c : all)
            nothing.subtract (Rectangle<float> (xOf (c->num ("start")), (float) area.getY(), (float) (c->num ("length") * at().zoom), bottom - (float) area.getY()));
        g.setColour (look::background.withAlpha (0.6f));
        g.fillRectList (nothing);
        for (auto* c : all)
        {
            g.setColour (colourOf (*c).withAlpha (0.6f));
            for (auto beat : { c->num ("start"), c->num ("start") + c->num ("length") })
                g.fillRect (xOf (beat) - 0.5f, (float) area.getY(), 1.0f, bottom - (float) area.getY());
        }

        // notes: first those of the other clips
        g.reduceClipRegion (area);
        g.setFont (look::font (jlimit (8.0f, 10.5f, h - 3)));
        for (int pass = 0; pass < 2; ++pass)
            for (auto* c : all)
            {
                if ((c == mine) != (pass == 1))
                    continue;
                const auto colour = colourOf (*c);
                for (auto* n : doc.childrenOfType (c->id, "note"))
                {
                    const auto where = boundsOf (*c, *n);
                    if (! where || where->getRight() < keyWidth || where->getX() > (float) getWidth())
                        continue;
                    const auto b = where->reduced (0.5f);
                    const bool chosen = selected.count (n->id) != 0;
                    const auto fill = colour.withMultipliedBrightness ((float) jmap (n->num ("velocity"), 1.0, 127.0, 0.45, 1.0)).withAlpha (c == mine ? 1.0f : 0.4f);
                    const auto holder = session.whoHolds (n->id);
                    auto outline = chosen ? Colours::white : look::background;
                    if (holder != 0)
                        for (auto& o : session.client().getOthers())
                            if (o.id == holder)
                                outline = look::person (o.name);
                    const auto width = chosen || holder != 0 ? 1.8f : 0.8f;
                    g.setColour (fill);
                    g.fillRoundedRectangle (b, 2.5f);
                    g.setColour (outline);
                    g.drawRoundedRectangle (b, 2.5f, width);
                    if (h >= 11 && b.getWidth() > 30)
                    {
                        g.setColour (look::textOn (fill).withAlpha (0.75f));
                        g.drawText (nameOf ((int) n->num ("pitch")), b.reduced (4, 0), Justification::centredLeft);
                    }
                }
            }
        if (mode == Mode::choose)
        {
            const auto r = Rectangle<float> (start, now);
            g.setColour (look::text.withAlpha (0.1f));
            g.fillRect (r);
            g.setColour (look::text.withAlpha (0.7f));
            g.drawRect (r, 1);
        }
    }
    for (int i = 0; i < at().lanes.size(); ++i)
        paintLane (g, i);

    // the row at the top
    g.setColour (look::panel);
    g.fillRect (0, 0, getWidth(), edge + topHeight);
    g.setColour (look::outline);
    g.drawHorizontalLine (0, 0, (float) getWidth());
    g.setFont (look::font (11));
    auto title = Rectangle<int> (34, edge, pencil.getX() - 44, topHeight);
    if (mine == nullptr)
    {
        g.setColour (look::dim);
        g.drawText ("CLICK A MIDI CLIP IN EDIT", title, Justification::centredLeft);
        return;
    }
    g.setColour (colourOf (*mine));
    g.fillEllipse ((float) title.getX(), (float) title.getCentreY() - 3, 6, 6);
    title.removeFromLeft (14);
    auto* t = doc.find (trackOf (*mine));
    auto name = (t != nullptr ? t->str ("name") : String()) + "  " + mine->str ("name");
    if (all.size() > 1)
        name << "  +" << ((int) all.size() - 1);
    g.setColour (look::text);
    g.drawText (name, title, Justification::centredLeft);
    g.setColour (look::dim);
    if (title.getWidth() > 260)
        g.drawText (says, title, Justification::centredRight);
}

void MidiEditor::paintOverChildren (Graphics& g)
{
    if (session.pointer() && active() != nullptr)
        if (const auto x = xOf (*session.pointer()); x >= keyWidth && x < (float) noteArea().getRight())
            paintPointer (g, x, (float) rulerArea().getY(), (float) lanesArea().getBottom());
    if (const auto x = xOf (session.getBeat()); x >= keyWidth && x < (float) noteArea().getRight() && active() != nullptr)
    {
        g.setColour (session.isTogether() ? look::orange : look::text);
        g.fillRect (x - 0.75f, (float) rulerArea().getY(), 1.5f, (float) (lanesArea().getBottom() - rulerArea().getY()));
    }
}

void MidiEditor::timerCallback()
{
    // a menu, a key or a mouse that was let go of somewhere else do not say when the note is over
    if (sounding.pitch >= 0 && Time::getMillisecondCounter() - sounding.since > 220 && ! ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown())
        silence();
    if (rolling && Time::getMillisecondCounter() - rolledAt > 500)
        finishRolling();
    if (! isShowing())
        return;
    const auto beat = session.getBeat();
    // turns the page, as the tracks do
    if (session.isPlaying() && mode == Mode::nothing && active() != nullptr)
    {
        const auto width = noteArea().getWidth() / at().zoom;
        double end = 0;
        for (auto* c : clips())
            end = jmax (end, c->num ("start") + c->num ("length"));
        if (beat > at().first + width && beat < at().first + width * 1.5 && beat < end)
        {
            at().first = beat;
            if (session.leadsThePage())     moved();
            else                            refresh();
        }
    }
    const auto x = roundToInt (xOf (beat));
    if (x != lastPlayheadX)
    {
        repaint (lastPlayheadX - 2, edge + topHeight, 5, getHeight());
        repaint (x - 2, edge + topHeight, 5, getHeight());
        lastPlayheadX = x;
    }
}
