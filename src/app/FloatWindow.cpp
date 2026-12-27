#include "FloatWindow.h"

using namespace juce;

FloatWindow::FloatWindow (Session& s, const String& title, Component& content, const String& p, Component& home, Point<int> smallest)
    : DocumentWindow (title, look::background, closeButton | minimiseButton), session (s), place (p)
{
    setUsingNativeTitleBar (true);
    setContentNonOwned (&content, true);
    setResizable (true, false);
    setResizeLimits (smallest.x, smallest.y, 6000, 4000);
    if (const auto kept = session.preference (place); kept.isEmpty() || ! restoreWindowStateFromString (kept))
        centreAroundComponent (&home, getWidth(), getHeight());
    look::keepOnScreen (*this);
    ready = true;
}

FloatWindow::~FloatWindow()
{
    ready = false;
    pointers.reset();
    clearContentComponent();
}

void FloatWindow::hang (Point<int> mouse, Point<int> grip)
{
    const auto inside = getContentComponent()->getScreenPosition() - getScreenPosition();
    setTopLeftPosition (mouse - Point<int> (jmin (grip.x, getWidth() - 40), grip.y) - inside);
}

void FloatWindow::showPeople (Pointers::Find find, Pointers::Describe describe)
{
    pointers = std::make_unique<Pointers> (session, std::move (find), std::move (describe));
    pointers->setAlwaysOnTop (true);
    getContentComponent()->addAndMakeVisible (*pointers);
}

//==============================================================================
GripRow::GripRow()
{
    setTooltip ("Pull this row out for a window of its own, and drop it at the edge to put it back");
    setMouseCursor (MouseCursor::DraggingHandCursor);
}

void GripRow::paint (Graphics& g)
{
    g.setColour (isMouseOver() ? look::dim : look::faint);
    const auto c = getLocalBounds().toFloat().getCentre();
    for (int x = 0; x < 3; ++x)
        for (int y = 0; y < 2; ++y)
            g.fillEllipse (c.x - 7 + (float) x * 5, c.y - 4 + (float) y * 5, 2.4f, 2.4f);
}

void GripRow::mouseDown (const MouseEvent& e)
{
    pulled = false;
    grip = e.getEventRelativeTo (getParentComponent()).getPosition();
}

void GripRow::mouseDrag (const MouseEvent& e)
{
    if (onPull && (pulled || e.getDistanceFromDragStart() > (docked ? 24 : 3)))
    {
        pulled = true;
        onPull (e.getScreenPosition(), grip);
    }
}

void GripRow::mouseUp (const MouseEvent& e)
{
    if (std::exchange (pulled, false) && onDrop)
        onDrop (e.getScreenPosition());
}
