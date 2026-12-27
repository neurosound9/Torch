#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

/** Fingers on a touch screen. A tap clicks, a finger that moves drags, or moves the whole surface. One that stays clicks with the right
    button, or takes hold of the surface as the mouse would. Two fingers move what they lie on, and zoom. Faders and knobs can be moved with
    several fingers at once, each with one. */
namespace touch
{
/** What a single finger does that comes down somewhere and moves. */
enum class One
{
    drag,           ///< the same as the mouse
    pan,            ///< moves the surface
    panOrFrame,     ///< moves the surface, but after a long press it is the mouse
    panDown         ///< moves it only up and down
};

/** Something that fingers can move and zoom. Anything inside a Viewport can be moved with two of them without this. */
struct Surface
{
    virtual ~Surface() = default;
    virtual One touchOne (juce::Point<float> place, juce::Component& on) = 0;
    virtual void touchPan (juce::Point<float> by) = 0;
    /** Upright: the fingers lie one above the other. The place between them should stay where it is. */
    virtual void touchZoom (float factor, bool upright, juce::Point<float> centre) = 0;
};

/** What was used last. */
bool isFinger();
/** Where the finger or the mouse is or was last, on the screen. */
juce::Point<float> place();
/** Opens a menu there. */
juce::PopupMenu::Options menuHere();
/** How near one has to come to something small: more for a finger. */
float reach (float forMouse);

/** Makes clicks and drags out of the fingers. One of these for the whole program. */
class Fingers : private juce::Timer, private juce::MouseListener
{
public:
    Fingers();
    ~Fingers() override;

    enum class What { down, move, up, cancel };
    /** What the screen says about one finger. "id" is any number that stays the same while it is down, the place is in the window. */
    void handle (juce::ComponentPeer&, juce::uint32 id, What, juce::Point<float> place, juce::int64 milliseconds);
    /** For fingers that do not move any more. The timer does this, a test can do it itself. */
    void lookAtTime (juce::int64 milliseconds);

    static constexpr int longPress = 550;
    static constexpr float slack = 9;               ///< so far a finger may slip while it taps

private:
    enum class State { waiting, dragging, held, panning, two, over };
    struct Finger
    {
        juce::ComponentPeer* peer = nullptr;
        juce::uint32 id = 0;
        int index = 0;                              ///< the number that JUCE knows it by
        State state = State::waiting;
        One one = One::drag;
        bool moved = false;                         ///< one of two: since they were looked at together
        juce::Point<float> start, now, shift;       ///< "shift" leads to a small button right beside the finger
        juce::int64 since = 0;
        juce::Component::SafePointer<juce::Component> on, surface;
    };
    std::vector<Finger> fingers;                    ///< at most a handful
    struct Two
    {
        bool upright = false, zooms = false;
        float distance = 0;
        juce::Point<float> centre;
    } two;
    /** A surface goes on a little when the finger leaves it while moving. */
    struct Glide
    {
        juce::Component::SafePointer<juce::Component> surface;
        juce::Point<float> speed;                   ///< per millisecond
        juce::int64 last = 0;
    } glide;

    void pan (Finger&, juce::Point<float> to, juce::int64 milliseconds);
    void glideOn (juce::int64 milliseconds);
    bool send (const Finger&, juce::Point<float>, juce::ModifierKeys, juce::int64 milliseconds);
    bool click (Finger, juce::ModifierKeys, juce::int64 milliseconds);
    void moveTwo();
    Finger* find (juce::uint32 id);
    void timerCallback() override;
    void mouseMove (const juce::MouseEvent& e) override     { mouseUsed (e); }
    void mouseDown (const juce::MouseEvent& e) override     { mouseUsed (e); }
    void mouseUsed (const juce::MouseEvent&);

    struct Screen;                                  ///< the part for Windows
    std::unique_ptr<Screen> screen;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fingers)
};
} // namespace touch
