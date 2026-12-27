#include "ActionList.h"

using namespace juce;

ActionList::ActionList (Session& s) : session (s)
{
    auto& h = table.getHeader();
    const auto flags = TableHeaderComponent::visible | TableHeaderComponent::resizable;
    h.addColumn ("TIME", timeColumn, 80, 70, 120, flags);
    h.addColumn ("WHO", personColumn, 170, 80, 400, flags);
    h.addColumn ("WHAT", textColumn, 800, 200, 3000, flags);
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
}

void ActionList::visibilityChanged()
{
    if (! isVisible())
        return stopTimer();
    timerCallback();
    startTimerHz (5);
}

void ActionList::timerCallback()
{
    if (std::exchange (seen, session.actions().version()) == session.actions().version())
        return;
    table.updateContent();
    table.repaint();
}

const nd::actions::Log::Entry* ActionList::at (int row) const
{
    const auto& all = session.actions().all();
    return isPositiveAndBelow (row, (int) all.size()) ? &all[all.size() - 1 - (size_t) row] : nullptr;
}

void ActionList::paintRowBackground (Graphics& g, int row, int, int, bool)
{
    g.fillAll (row % 2 == 0 ? look::panelDark : look::panel);
}

void ActionList::paintCell (Graphics& g, int row, int column, int w, int h, bool)
{
    const auto* e = at (row);
    if (e == nullptr)
        return;
    auto left = 8;
    if (column == personColumn)
    {
        g.setColour (look::person (e->person));
        g.fillEllipse (9, (float) h / 2 - 3, 6, 6);
        left = 21;
    }
    g.setColour (column == timeColumn ? look::dim : look::text);
    g.setFont (look::font (11.5f, column == personColumn));
    g.drawText (column == timeColumn ? Time (e->at).formatted ("%H:%M:%S") : column == personColumn ? e->person : e->text, left, 0, w - left - 4, h, Justification::centredLeft);
}

String ActionList::getCellTooltip (int row, int column)
{
    const auto* e = at (row);
    return e != nullptr && column == textColumn ? e->text : String();
}
