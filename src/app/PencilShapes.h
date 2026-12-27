#pragma once
#include "Session.h"

/** The shapes that a pencil draws, as small signs. They slide out beside the button PENCIL while it is on. */
class PencilShapes : public look::Drawer
{
public:
    PencilShapes();
    /** "one" is lit. */
    void show (Session::Pencil one);
    std::function<void (Session::Pencil)> onChoose;

private:
    struct Shape : look::Button
    {
        Shape (Session::Pencil p, const char* tip) : look::Button ({}, look::orange, tip), shape (p) {}
        void paintButton (juce::Graphics&, bool over, bool down) override;
        const Session::Pencil shape;
    };
    Shape shapes[4] { { Session::Pencil::free, "By hand" }, { Session::Pencil::line, "A straight line" },
                      { Session::Pencil::wave, "A wave: its length is the step of the grid, its height is how far you go up or down" },
                      { Session::Pencil::triangle, "A triangle: its length is the step of the grid, its height is how far you go up or down" } };
};
