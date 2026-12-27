#pragma once
#include "Look.h"

/** What is carried from slot to slot, by the drag and drop of JUCE. */
namespace slots
{
/** Starts to carry a slot that shows an insert or a send. */
void carry (juce::Component& from, const char* what, const juce::String& id, juce::Rectangle<int> cell);
/** The id of what is carried, if it is of this kind. */
juce::String carried (const juce::var& description, const char* what);
/** With Alt it is a copy. */
inline bool copies()    { return juce::ModifierKeys::currentModifiers.isAltDown(); }
}

/** How the slots of a track lie, for effects and for sends alike: up to five one below the other; more of them
    stand in two columns, in the same width, and beyond ten both columns get longer. */
struct SlotGrid
{
    static constexpr int slotHeight = 19, single = 5;

    /** How many lines this many slots take where there is room for all. */
    static int rowsFor (int used)       { return juce::jmax (single, (used + 1) / 2); }

    SlotGrid (int usedSlots, int most, int w, int height) : used (usedSlots), width (w)
    {
        const auto room = juce::jmax (1, (height + 2) / slotHeight);
        rows = juce::jmin (room, rowsFor (used));
        columns = used > single || used > rows ? 2 : 1;
        shown = juce::jmin (used, count());
        if (used > count())
            --shown;                    // the last place says how many more there are
        canAdd = used < most;
    }

    int count() const                   { return rows * columns; }
    bool isNarrow() const               { return columns > 1; }
    /** Where the switch of a slot ends and its name begins. */
    int dotWidth() const                { return isNarrow() ? 11 : 15; }

    /** The first column from top to bottom, then the second. */
    juce::Rectangle<int> cell (int i) const
    {
        const auto w = isNarrow() ? (width - 2) / 2 : width;
        auto r = juce::Rectangle<int> (i / rows * (w + 2), i % rows * slotHeight, w, slotHeight - 2);
        if (i == used - 1 && canAdd && used == count())
            r.removeFromRight (addWidth + 1);
        return r;
    }
    /** The place to click for one more: the next free slot, or the end of the last one where all are taken. */
    juce::Rectangle<int> add() const
    {
        if (! canAdd || used > count())     return {};
        if (used < count())                 return cell (used);
        return cell (used - 1).withX (cell (used - 1).getRight() + 1).withWidth (addWidth);
    }
    int hidden() const                      { return used - shown; }
    juce::Rectangle<int> more() const       { return hidden() > 0 ? cell (shown) : juce::Rectangle<int>(); }

    /** The slot under this place, or -1. */
    int at (juce::Point<int> p) const
    {
        for (int i = 0; i < shown; ++i)
            if (cell (i).withHeight (slotHeight).contains (p))
                return i;
        return -1;
    }

    /** The slot before which something would be put that is dropped here. */
    int before (juce::Point<int> p) const
    {
        for (int i = 0; i < shown; ++i)
            if (cell (i).withHeight (slotHeight).contains (p))
                return p.y > cell (i).getCentreY() ? i + 1 : i;
        return used;
    }
    /** A line there. */
    void paintDrop (juce::Graphics&, int before) const;

    /** The empty slots, "+" and "+3". */
    void paintRest (juce::Graphics&) const;

    int used, width, rows, columns, shown;
    bool canAdd;

private:
    static constexpr int addWidth = 12;
};
