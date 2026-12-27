#include "PencilShapes.h"

using namespace juce;

PencilShapes::PencilShapes()
{
    for (auto& s : shapes)
    {
        s.onClick = [this, p = s.shape] { if (onChoose) onChoose (p); };
        add (s, 26);
    }
}

void PencilShapes::show (Session::Pencil one)
{
    for (auto& s : shapes)
        s.setToggleState (s.shape == one, dontSendNotification);
}

void PencilShapes::Shape::paintButton (Graphics& g, bool over, bool down)
{
    look::Button::paintButton (g, over, down);
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (14, 10);
    Path p;
    switch (shape)
    {
        case Session::Pencil::line:
            p.startNewSubPath (r.getBottomLeft());
            p.lineTo (r.getTopRight());
            break;
        case Session::Pencil::wave:
            for (int i = 0; i <= 14; ++i)
            {
                const Point<float> at (r.getX() + (float) i, r.getCentreY() - 4.5f * std::sin ((float) i / 14 * MathConstants<float>::twoPi));
                if (i == 0)     p.startNewSubPath (at);
                else            p.lineTo (at);
            }
            break;
        case Session::Pencil::triangle:
            p.startNewSubPath (r.getX(), r.getCentreY());
            p.lineTo (r.getX() + r.getWidth() * 0.25f, r.getY());
            p.lineTo (r.getX() + r.getWidth() * 0.75f, r.getBottom());
            p.lineTo (r.getRight(), r.getCentreY());
            break;
        case Session::Pencil::free:
        case Session::Pencil::off:
            p.startNewSubPath (r.getX(), r.getBottom() - 1);
            p.quadraticTo (r.getX() + 3, r.getY() - 4, r.getX() + 6, r.getCentreY());
            p.quadraticTo (r.getX() + 8, r.getBottom() + 3, r.getX() + 10, r.getCentreY() - 1);
            p.quadraticTo (r.getX() + 11, r.getY() - 1, r.getRight(), r.getY() + 1);
            break;
    }
    g.setColour (findColour (getToggleState() ? TextButton::textColourOnId : TextButton::textColourOffId));
    g.strokePath (p, PathStrokeType (1.5f, PathStrokeType::curved, PathStrokeType::rounded));
}
