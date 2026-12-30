#include "TransferList.h"

using namespace juce;
using State = Session::Transfer::State;

namespace
{
constexpr int topHeight = 40, totalHeight = 24;
}

TransferList::TransferList (Session& s) : session (s)
{
    auto& h = table.getHeader();
    const auto flags = TableHeaderComponent::visible | TableHeaderComponent::resizable;
    h.addColumn ("NAME", nameColumn, 250, 80, 800, flags);
    h.addColumn ("SIZE", sizeColumn, 76, 50, 120, flags);
    h.addColumn ("DONE", doneColumn, 200, 90, 500, flags);
    h.addColumn ("SPEED", speedColumn, 84, 60, 140, flags);
    h.addColumn ("TIME LEFT", timeColumn, 84, 60, 140, flags);
    h.addColumn ("FROM, TO", wayColumn, 190, 80, 500, flags);
    h.addColumn ("STATE", stateColumn, 170, 80, 400, flags);
    h.setStretchToFitActive (true);
    h.setPopupMenuActive (false);
    h.setColour (TableHeaderComponent::backgroundColourId, look::raised);
    h.setColour (TableHeaderComponent::outlineColourId, look::outline);
    h.setColour (TableHeaderComponent::textColourId, look::dim);
    h.setColour (TableHeaderComponent::highlightColourId, look::control);
    table.setHeaderHeight (24);
    table.setRowHeight (24);
    table.setColour (ListBox::backgroundColourId, look::panelDark);
    table.getViewport()->setScrollBarThickness (10);
    addAndMakeVisible (table);
    addAndMakeVisible (local);
    addAndMakeVisible (pages);
    addAndMakeVisible (first);
    addAndMakeVisible (test);
    test.onClick = [this] { session.testLine(); };
    addChildComponent (deeds);
    pages.onChange = [this] (int) { pageChanged(); };
    first.onClick = [this]
    {
        session.setFilesFirst (! session.isFilesFirst());
        refresh();
    };
    local.onClick = [this]
    {
        if (local.rightClick)
        {
            PopupMenu m;
            m.addSectionHeader ("SEARCHED BEFORE A FILE IS LOADED. A CLICK FORGETS IT");
            for (auto& path : session.searchFolders())
                m.addItem (path, [&s = session, path] { s.forgetSearchFolder (path); });
            m.addItem (session.ownProjects().getFullPathName(), false, true, nullptr);
            return m.showMenuAsync (PopupMenu::Options().withTargetComponent (local));
        }
        if (session.missingAudio().empty())
            return session.showMessage ("ALL AUDIO IS HERE ALREADY", 6000);
        chooser = std::make_unique<FileChooser> ("Where could these files be on this computer? Folders inside are searched too", File::getSpecialLocation (File::userMusicDirectory));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& c)
        {
            if (c.getResult().isDirectory())
                session.findLocally (c.getResult());
        });
    };
}

void TransferList::visibilityChanged()
{
    if (! isVisible())
        return stopTimer();
    refresh();
    startTimerHz (3);
}

void TransferList::pageChanged()
{
    const bool files = pages.get() == 0;
    table.setVisible (files);
    local.setVisible (files);
    deeds.setVisible (! files);
    repaint();
}

void TransferList::refresh()
{
    first.setToggleState (session.isFilesFirst(), dontSendNotification);
    files = session.getTransfers();
    total = session.transfersText();
    table.updateContent();
    table.repaint();
    repaint();
}

void TransferList::paint (Graphics& g)
{
    if (! table.isVisible())
        return;
    g.setFont (look::font (12));
    g.setColour (total.isEmpty() ? look::dim : look::text);
    g.drawText (total.isEmpty() ? String ("Everything has gone through") : total, getLocalBounds().withTrimmedTop (topHeight).withHeight (totalHeight).reduced (4, 0), Justification::centredLeft);
}

void TransferList::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (topHeight).withTrimmedTop (8).withTrimmedBottom (6);
    pages.setBounds (top.removeFromLeft (260));
    top.removeFromLeft (10);
    first.setBounds (top.removeFromLeft (220));
    top.removeFromLeft (10);
    test.setBounds (top.removeFromLeft (60));
    local.setBounds (top.removeFromRight (290));
    deeds.setBounds (r);
    table.setBounds (r.withTrimmedTop (totalHeight));
}

String TransferList::personText (int id) const
{
    auto& client = session.client();
    if (id == 0)
        return client.userName();
    const auto* p = client.personCalled (id);
    return p != nullptr ? p->name : String ("Somebody who has left");
}

String TransferList::wayText (const Session::Transfer& t) const
{
    StringArray from, to;
    for (auto g : t.from)
        from.addIfNotAlreadyThere (personText (g));
    for (auto& r : t.to)
        to.addIfNotAlreadyThere (personText (r.person));
    return from.joinIntoString (", ") + " to " + to.joinIntoString (", ");
}

String TransferList::eachText (const Session::Transfer& t) const
{
    StringArray lines;
    for (auto& r : t.to)
    {
        const auto size = jmax (t.size, r.size);
        lines.add (personText (r.person) + ": " + (size > 0 ? String (r.state == State::done ? 100 : jlimit (0, 99, (int) (100 * r.at / size))) + "%, " : String()) + stateOf (t, r).first
                   + (r.state == State::active && r.speed > 0 ? ", " + Session::speedText (r.speed) : String()));
    }
    return lines.joinIntoString ("\n");
}

std::pair<String, Colour> TransferList::stateOf (const Session::Transfer& t) const
{
    // of those who are furthest from having it, the one where something moves
    const Session::Transfer::Receiver* shown = nullptr;
    for (auto& r : t.to)
        if (r.state == t.state && (shown == nullptr || r.speed > shown->speed))
            shown = &r;
    return shown != nullptr ? stateOf (t, *shown) : std::pair (String(), look::dim);
}

std::pair<String, Colour> TransferList::stateOf (const Session::Transfer& all, const Session::Transfer::Receiver& t) const
{
    switch (t.state)
    {
        case State::done:       return { "Done", look::good };
        case State::paused:     return { "Paused, clip deleted", look::dim };
        case State::queued:     return { "In the queue", look::dim };
        case State::active:     break;
    }
    if (const auto* p = session.client().personCalled (t.person); p != nullptr && p->weak)
        return { "Weak connection", look::red };
    if (t.speed <= 0)
        return { all.size > 0 && t.at >= all.size ? "Being checked" : "Waiting for data", look::warn };
    return { t.person == 0 ? "Receiving" : std::find (t.from.begin(), t.from.end(), 0) != t.from.end() ? "Sending" : "Under way", look::lit };
}

void TransferList::paintRowBackground (Graphics& g, int row, int, int, bool)
{
    g.fillAll (row % 2 == 0 ? look::panelDark : look::panel);
}

void TransferList::paintCell (Graphics& g, int row, int column, int w, int h, bool)
{
    if (! isPositiveAndBelow (row, (int) files.size()))
        return;
    const auto& t = files[(size_t) row];
    const auto [state, colour] = stateOf (t);
    if (column == doneColumn)
    {
        if (t.size <= 0)
            return;
        const auto part = jlimit (0.0, 1.0, t.part);
        const auto bar = Rectangle<float> (8, (float) h / 2 - 3, (float) w - 58, 6);
        g.setColour (look::control);
        g.fillRoundedRectangle (bar, look::corner);
        g.setColour (colour);
        if (part > 0)
            g.fillRoundedRectangle (bar.withWidth (jmax (6.0f, bar.getWidth() * (float) part)), look::corner);
        g.setColour (look::dim);
        g.setFont (look::font (11.5f, false));
        g.drawText (String (t.state == State::done ? 100 : jmin (99, (int) (part * 100))) + "%", w - 46, 0, 40, h, Justification::centredRight);
        return;
    }
    const bool moves = t.state == State::active && t.speed > 0;
    const auto text = column == nameColumn ? t.name
                    : column == sizeColumn ? (t.size > 0 ? Session::sizeText (t.size) : String ("not known"))
                    : column == speedColumn ? (moves ? Session::speedText (t.speed) : String())
                    : column == timeColumn ? (moves ? Session::waitText ((double) t.left / t.speed) : String())
                    : column == wayColumn ? wayText (t) : state;
    g.setColour (column == nameColumn ? look::text : column == stateColumn ? colour : look::dim);
    g.setFont (look::font (11.5f, column == nameColumn));
    g.drawText (text, 8, 0, w - 12, h, Justification::centredLeft);
}

String TransferList::getCellTooltip (int row, int column)
{
    if (! isPositiveAndBelow (row, (int) files.size()))
        return {};
    const auto& t = files[(size_t) row];
    return t.name + "\n" + wayText (t) + "\n" + eachText (t);
}
