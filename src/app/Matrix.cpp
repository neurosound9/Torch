#include "Matrix.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

//==============================================================================
class Matrix::Grid : public Component, public SettableTooltipClient
{
public:
    explicit Grid (Matrix& m) : owner (m) {}

    void paint (Graphics& g) override
    {
        const auto shown = g.getClipBounds();
        const int many = (int) owner.columns.size();
        for (int r = jmax (0, shown.getY() / cellHeight); r < (int) owner.rows.size() && r * cellHeight < shown.getBottom(); ++r)
            for (int c = jmax (0, shown.getX() / cellWidth); c < many && c * cellWidth < shown.getRight(); ++c)
            {
                const Rectangle<int> box (c * cellWidth, r * cellHeight, cellWidth, cellHeight);
                const auto state = owner.cells[(size_t) (r * many + c)];
                const bool lit = owner.over.y == r || owner.over.x == c;
                g.setColour (lit ? look::control : r % 2 == 0 ? look::panelDark : look::panel);
                g.fillRect (box.withTrimmedRight (1).withTrimmedBottom (1));
                if (state == Cell::impossible)
                    continue;
                const auto dot = box.toFloat().withSizeKeepingCentre (14, 14).translated (-0.5f, -0.5f);
                const auto colour = owner.columns[(size_t) c].personal ? look::cyan : look::orange;
                if (state == Cell::connected)
                {
                    g.setColour (colour);
                    g.fillRoundedRectangle (dot, 4);
                }
                else
                {
                    const bool here = owner.over == Point<int> (c, r);
                    g.setColour (here ? colour : look::faint.withAlpha (0.55f));
                    g.drawRoundedRectangle (here ? dot : dot.reduced (3), here ? 4.0f : 2.5f, 1.2f);
                }
            }
    }

    Point<int> cellAt (Point<int> p) const
    {
        const Point<int> c (p.x / cellWidth, p.y / cellHeight);
        return p.x >= 0 && p.y >= 0 && c.x < (int) owner.columns.size() && c.y < (int) owner.rows.size() ? c : Point<int> (-1, -1);
    }

    void mouseMove (const MouseEvent& e) override
    {
        const auto c = cellAt (e.getPosition());
        owner.hover (c);
        look::tellsMore (*this);
        setTooltip (c.x < 0 ? String() : owner.rows[(size_t) c.y].name + "  >  " + owner.columns[(size_t) c.x].name);
    }
    void mouseExit (const MouseEvent&) override         { owner.hover ({ -1, -1 }); }

    void mouseDown (const MouseEvent& e) override
    {
        last = cellAt (e.getPosition());
        if (last.x < 0 || e.mods.isPopupMenu())
            return;
        connects = owner.cells[(size_t) (last.y * (int) owner.columns.size() + last.x)] != Cell::connected;
        owner.toggle (last.y, last.x, connects);
    }

    /** Down the column: the same for every track that is passed. */
    void mouseDrag (const MouseEvent& e) override
    {
        const auto c = cellAt (e.getPosition());
        if (last.x < 0 || c.x < 0 || e.mods.isPopupMenu())
            return;
        owner.hover ({ last.x, c.y });
        while (last.y != c.y && last.y < (int) owner.rows.size())
        {
            last.y += c.y > last.y ? 1 : -1;
            if (owner.cells[(size_t) (last.y * (int) owner.columns.size() + last.x)] != Cell::impossible)
                owner.toggle (last.y, last.x, connects);
        }
    }

private:
    Matrix& owner;
    Point<int> last { -1, -1 };
    bool connects = true;
};

//==============================================================================
Matrix::Matrix (Session& s) : session (s), grid (std::make_unique<Grid> (*this))
{
    pages.onChange = [this] (int)
    {
        view.setViewPosition (0, view.getViewPositionY());
        refresh();
    };
    card.onClick = [this]
    {
        PopupMenu m;
        const auto choose = [safe = SafePointer<Matrix> (this)] (const String& name)
        {
            if (safe == nullptr)
                return;
            safe->whose = name;
            safe->timerCallback();
            safe->refresh();
        };
        m.addItem ("My sound card", true, whose.isEmpty(), [choose] { choose ({}); });
        for (auto& o : session.client().getOthers())
            m.addItem (o.name, ! o.observer, whose == o.name, [choose, name = o.name] { choose (name); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (card));
    };
    session.onCard = [this] (int p) { if (p == person()) refresh(); };
    startTimer (2000);
    addAndMakeVisible (card);
    view.setViewedComponent (grid.get(), false);
    view.setScrollBarThickness (10);
    view.onMove = [this] { repaint(); };
    addAndMakeVisible (pages);
    addAndMakeVisible (view);
    session.addChangeListener (this);
    refresh();
    setSize (jlimit (560, 1100, namesWidth + 30 + (int) columns.size() * cellWidth), jlimit (360, 720, top + headHeight + 60 + (int) rows.size() * cellHeight));
}

Matrix::~Matrix()               { session.onCard = nullptr; session.removeChangeListener (this); }

int Matrix::person() const
{
    for (auto& o : session.client().getOthers())
        if (o.name == whose)
            return o.id;
    return 0;
}

const Session::Card* Matrix::theirs() const                             { return whose.isEmpty() ? nullptr : session.cardOf (person()); }
std::vector<EngineBridge::Input> Matrix::cardInputs() const             { return whose.isEmpty() ? session.inputs() : theirs() != nullptr ? theirs()->inputs : std::vector<EngineBridge::Input>(); }
std::vector<EngineBridge::Output> Matrix::cardOutputs() const           { return whose.isEmpty() ? session.engine().getOutputs() : theirs() != nullptr ? theirs()->outputs : std::vector<EngineBridge::Output>(); }
String Matrix::masterIn() const                                         { return whose.isEmpty() ? session.engine().getMasterOutput().id : theirs() != nullptr ? theirs()->master : String(); }

static String at (const std::map<String, String>& all, const String& track)
{
    const auto i = all.find (track);
    return i != all.end() ? i->second : String();
}
String Matrix::inputIn (const String& track) const      { return whose.isEmpty() ? session.inputOf (track).id : theirs() != nullptr ? at (theirs()->in, track) : String(); }
String Matrix::outputIn (const String& track) const
{
    if (whose.isEmpty())
        return session.outputOf (track).id;
    return track == Document::masterId ? masterIn() : theirs() != nullptr ? at (theirs()->out, track) : String();
}

/** They may change it themselves. */
void Matrix::timerCallback()
{
    if (whose.isEmpty())
        return;
    if (const auto p = person(); p != 0)
        return session.askCardOf (p);
    whose = {};
    refresh();
}

void Matrix::refresh()
{
    const auto& d = session.doc();
    rows.clear();
    columns.clear();
    const auto page = pages.get();
    card.setButtonText (whose.isEmpty() ? String ("MY SOUND CARD") : whose.toUpperCase() + "'S SOUND CARD");
    card.setToggleState (whose.isNotEmpty(), dontSendNotification);
    card.setVisible (page != sends);

    if (page == inputs)
    {
        for (auto& i : cardInputs())
            columns.push_back ({ i.id, i.name, true, -1 });
    }
    else if (page == outputs)
    {
        columns.push_back ({ Document::masterId, "Master", false, -1 });
        rows.push_back ({ Document::masterId, "Master", 0, -1, true, false });
    }

    for (auto& p : routing::tree (d))
    {
        const auto kind = p.track->str ("kind");
        if (routing::isRemote (*p.track) && (page == inputs || session.isMyRemote (p.track->id)))
            continue;                   // it has no input, and mine is not heard here
        const Row r { p.track->id, p.track->str ("name"), p.depth, (int) p.track->num ("colour"), routing::isBus (*p.track), kind == "midi" };
        if (page != inputs || ! (r.bus || pads::isPad (d, r.id)))
            rows.push_back (r);
        if (page != inputs && (r.bus || (page == outputs && routing::isRack (*p.track) && ! pads::all (d, r.id).empty())))
            columns.push_back ({ r.id, r.name, false, r.colour });
    }
    if (page == outputs)
    {
        for (auto& o : cardOutputs())
            columns.push_back ({ o.id, o.name, true, -1 });
    }

    float longest = 40;
    for (auto& c : columns)
        longest = jmax (longest, GlyphArrangement::getStringWidth (look::font (11), c.name));
    headHeight = jlimit (56, 128, roundToInt (longest * 0.87f) + 20);
    resized();

    cells.clear();
    cells.reserve (rows.size() * columns.size());
    for (auto& r : rows)
        for (auto& c : columns)
            cells.push_back (cellOf (r, c));
    grid->setSize (jmax (1, (int) columns.size() * cellWidth), jmax (1, (int) rows.size() * cellHeight));
    grid->repaint();
    repaint();
}

Matrix::Cell Matrix::cellOf (const Row& r, const Column& c) const
{
    const auto& d = session.doc();
    if (pages.get() == inputs)
    {
        for (auto& i : cardInputs())
            if (i.id == c.id && i.midi != r.midi)
                return Cell::impossible;
        return inputIn (r.id) == c.id ? Cell::connected : Cell::possible;
    }
    if (r.id == c.id)
        return Cell::impossible;
    if (pages.get() == sends)
    {
        for (auto* s : d.childrenOfType (r.id, "send"))
            if (s->str ("to") == c.id)
                return Cell::connected;
        return edits::addSend (d, r.id, c.id).empty() ? Cell::impossible : Cell::possible;
    }

    const auto direct = outputIn (r.id);
    if (c.personal)
        return direct == c.id ? Cell::connected
             : r.id != Document::masterId && c.id == masterIn() ? Cell::impossible : Cell::possible;     // there through the master
    if (r.id == Document::masterId)
        return Cell::impossible;
    const auto folder = routing::folderOf (d, r.id), set = d.find (r.id)->str ("output");
    const auto now = d.find (set) != nullptr ? set : folder.isNotEmpty() ? folder : String (Document::masterId);
    if (now == c.id)
        return direct.isEmpty() ? Cell::connected : Cell::possible;
    return c.id == folder || c.id == Document::masterId || ! edits::setOutput (d, r.id, c.id).empty() ? Cell::possible : Cell::impossible;
}

/** For the other selected tracks as well, if this is one of them. */
void Matrix::toggle (int row, int column, bool connect)
{
    const auto c = columns[(size_t) column];
    const auto page = pages.get();
    if (cells[(size_t) row * columns.size() + (size_t) column] == Cell::impossible)
        return;
    std::vector<Row> meant;
    const auto chosen = session.meant (rows[(size_t) row].id);
    for (auto& r : rows)
        if (r.id == rows[(size_t) row].id || std::find (chosen.begin(), chosen.end(), r.id) != chosen.end())
            meant.push_back (r);

    Changes all;
    auto after = session.doc();         // one by one, because two of them could lead in a circle
    const auto also = [&] (const Changes& changes)
    {
        after.apply ({ "scratch", {}, changes });
        all.insert (all.end(), changes.begin(), changes.end());
    };
    const auto setOut = [this] (const String& track, const String& id)
    {
        if (whose.isEmpty())                session.setOutput (track, id);
        else if (outputIn (track) != id)    session.connectAt (person(), track, true, id);
    };
    for (auto& r : meant)
    {
        const auto state = cellOf (r, c);
        if (state == Cell::impossible || (state == Cell::connected) == connect)
            continue;
        if (page == inputs)
        {
            if (whose.isEmpty())    session.setInput (r.id, c.id);
            else                    session.connectAt (person(), r.id, false, c.id);
        }
        else if (page == sends && connect)
            also (edits::addSend (after, r.id, c.id));
        else if (page == sends)
        {
            for (auto* s : session.doc().childrenOfType (r.id, "send"))
                if (s->str ("to") == c.id)
                    also ({ Change::del (s->id) });
        }
        else if (c.personal)
            setOut (r.id, connect ? c.id : String());
        else if (connect)               // it always goes somewhere: a connection is only replaced by another one
        {
            setOut (r.id, {});
            const auto folder = routing::folderOf (after, r.id);
            also (edits::setOutput (after, r.id, c.id == folder || (folder.isEmpty() && c.id == Document::masterId) ? String() : c.id));
        }
    }
    if (! all.empty())
        session.perform (all);
    refresh();
}

void Matrix::hover (Point<int> cell)
{
    if (cell == over)
        return;
    over = cell;
    grid->repaint();
    repaint();
}

void Matrix::resized()
{
    pages.setBounds (12, 10, 250, 26);
    card.setBounds (270, 10, 170, 26);
    view.setBounds (getLocalBounds().withTrimmedTop (top + headHeight).withTrimmedLeft (namesWidth).withTrimmedBottom (6).withTrimmedRight (6));
}

void Matrix::paint (Graphics& g)
{
    g.fillAll (look::background);
    const auto at = view.getViewPosition();
    const auto field = view.getBounds();

    // what the colours mean
    g.setFont (look::font (9.5f));
    int x = pages.get() == sends ? 270 : 452;
    const auto legend = [&] (const String& text, Colour colour)
    {
        g.setColour (colour);
        g.fillRoundedRectangle ((float) x, 18, 10, 10, 3);
        g.setColour (look::dim);
        g.drawText (text, x + 16, 10, 190, 26, Justification::centredLeft);
        x += 32 + roundToInt (GlyphArrangement::getStringWidth (look::font (9.5f), text));
    };
    if (pages.get() != inputs)
        legend ("FOR EVERYBODY", look::orange);
    if (pages.get() != sends)
        legend (whose.isEmpty() ? String ("ONLY YOU") : "ONLY " + whose.toUpperCase(), look::cyan);

    {
        // names of the columns, leaning
        Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (field.getX(), top, getWidth() - field.getX(), headHeight);
        for (int c = 0; c < (int) columns.size(); ++c)
        {
            auto& column = columns[(size_t) c];
            const auto left = (float) (field.getX() + c * cellWidth - at.x);
            if (left < (float) field.getX() - cellWidth || left > (float) getWidth())
                continue;
            Graphics::ScopedSaveState turned (g);
            g.addTransform (AffineTransform::rotation (-MathConstants<float>::pi / 3).translated (left + cellWidth * 0.5f, (float) (top + headHeight) - 6));
            g.setColour (over.x == c ? look::text : column.personal ? look::cyan : column.colour >= 0 ? look::track (column.colour) : look::text);
            g.setFont (look::font (11));
            g.drawText (column.name, 0, -9, roundToInt ((float) headHeight * 1.1f), 16, Justification::centredLeft);
        }
    }

    {
    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (0, field.getY(), namesWidth, view.getMaximumVisibleHeight());
    for (int r = 0; r < (int) rows.size(); ++r)
    {
        auto& row = rows[(size_t) r];
        const Rectangle<int> box (0, field.getY() + r * cellHeight - at.y, namesWidth - 1, cellHeight - 1);
        const bool chosen = session.selectedTracks.count (row.id) != 0;
        g.setColour (over.y == r || chosen ? look::control : r % 2 == 0 ? look::panelDark : look::panel);
        g.fillRect (box);
        g.setColour (row.colour >= 0 ? look::track (row.colour) : look::text);
        g.fillRect (box.withWidth (3).translated (6 + row.depth * 10, 0).reduced (0, 4));
        g.setColour (over.y == r || chosen ? look::text : look::text.withAlpha (0.8f));
        g.setFont (look::font (11.5f, row.bus));
        g.drawText (row.name, box.withTrimmedLeft (16 + row.depth * 10).withTrimmedRight (6), Justification::centredLeft);
    }
    }

    const auto say = [&] (const String& text)
    {
        g.setColour (look::dim);
        g.setFont (look::font (11));
        g.drawFittedText (text, getLocalBounds().withTrimmedTop (top + 40).reduced (30, 0), Justification::centredTop, 3);
    };
    if (rows.empty())
        say ("NO TRACKS YET");
    else if (columns.empty())
        say (pages.get() == inputs ? "NO INPUTS. SWITCH THEM ON IN SETTINGS > AUDIO DEVICES" : "NO AUX TRACKS OR FOLDERS TO SEND TO YET");
}
