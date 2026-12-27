#include "Touch.h"
#if JUCE_WINDOWS
 #include <windows.h>
 #include <commctrl.h>
#endif

using namespace juce;

namespace touch
{
static bool fingerLast = false;
static Point<float> fingerPlace;

bool isFinger()                             { return fingerLast; }
float reach (float forMouse)                { return fingerLast ? forMouse * 2.2f : forMouse; }
Point<float> place()                        { return fingerLast ? fingerPlace : Desktop::getInstance().getMainMouseSource().getScreenPosition(); }
PopupMenu::Options menuHere()               { return PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int>().withPosition (place().roundToInt())); }

//==============================================================================
static bool isControl (const Component* c)
{
    for (; c != nullptr; c = c->getParentComponent())
        if (dynamic_cast<const Slider*> (c) != nullptr || dynamic_cast<const Button*> (c) != nullptr || dynamic_cast<const TextEditor*> (c) != nullptr
            || dynamic_cast<const ScrollBar*> (c) != nullptr)
            return true;
    return false;
}

static Component* surfaceUnder (Component* c)
{
    if (isControl (c))
        return nullptr;
    for (; c != nullptr; c = c->getParentComponent())
        if (dynamic_cast<Surface*> (c) != nullptr || dynamic_cast<Viewport*> (c) != nullptr)
            return c;
    return nullptr;
}

/** How far it is to a small button or fader right beside the finger. */
static Point<float> wayToControl (Component& window, Point<float> p)
{
    auto* direct = window.getComponentAt (p);
    if (direct == nullptr || isControl (direct) || dynamic_cast<Surface*> (direct) != nullptr)
        return {};
    for (auto away : { 5.0f, 10.0f })
        for (int i = 0; i < 8; ++i)
        {
            const auto way = Point<float>().getPointOnCircumference (away, (float) i * MathConstants<float>::pi / 4);
            if (auto* c = window.getComponentAt (p + way); isControl (c) && c->isEnabled())
                return way;
        }
    return {};
}

Fingers::Fingers()
{
    Desktop::getInstance().addGlobalMouseListener (this);
   #if JUCE_WINDOWS
    startTimer (250);
   #endif
}

void Fingers::mouseUsed (const MouseEvent& e)
{
    if (e.source.isMouse())
        fingerLast = false;
}

Fingers::Finger* Fingers::find (uint32 id)
{
    for (auto& f : fingers)
        if (f.id == id)
            return &f;
    return nullptr;
}

/** False if the window is gone after that. */
bool Fingers::send (const Finger& f, Point<float> p, ModifierKeys mods, int64 time)
{
    if (! ComponentPeer::isValidPeer (f.peer))
        return false;
    ModifierKeys::currentModifiers = mods;
    f.peer->handleMouseEvent (MouseInputSource::InputSourceType::touch, p, mods, MouseInputSource::defaultPressure, MouseInputSource::defaultOrientation, time, {}, f.index);
    return ComponentPeer::isValidPeer (f.peer);
}

static ModifierKeys noButton()              { return ModifierKeys::currentModifiers.withoutMouseButtons(); }

/** A finger comes from nowhere and goes there again: nothing may look as if the mouse was still over it. */
bool Fingers::click (Finger f, ModifierKeys button, int64 time)
{
    const auto p = f.start + f.shift;
    return send (f, p, noButton(), f.since) && send (f, p, button, f.since) && send (f, p, noButton(), time)
           && send (f, MouseInputSource::offscreenMousePos, noButton(), time);
}

void Fingers::handle (ComponentPeer& peer, uint32 id, What what, Point<float> p, int64 time)
{
    const auto left = noButton().withFlags (ModifierKeys::leftButtonModifier);
    fingerLast = true;
    fingerPlace = peer.localToGlobal (p);

    if (what == What::down)
    {
        if (find (id) != nullptr)                   // its end got lost
            handle (peer, id, What::cancel, p, time);
        Finger f;
        f.peer = &peer;
        f.id = id;
        while (std::any_of (fingers.begin(), fingers.end(), [&f] (auto& other) { return other.index == f.index; }))
            ++f.index;
        f.start = f.now = p;
        f.since = time;
        auto& window = peer.getComponent();
        f.shift = wayToControl (window, p);
        f.on = window.getComponentAt (p + f.shift);
        f.surface = surfaceUnder (f.on);
        if (auto* s = dynamic_cast<Surface*> (f.surface.getComponent()))
            f.one = s->touchOne (f.surface->getLocalPoint (&window, p), *f.on);

        for (auto& other : fingers)
        {
            if (f.surface != nullptr && other.surface == f.surface)
            {
                if (other.state == State::waiting || other.state == State::panning)
                {
                    other.state = f.state = State::two;
                    two = {};
                    two.distance = other.now.getDistanceFrom (p);
                    two.centre = (other.now + p) / 2;
                    two.upright = std::abs (other.now.y - p.y) > std::abs (other.now.x - p.x) * 1.5f;
                    break;
                }
                f.state = State::over;              // a third one, or the first is dragging something already
            }
            else if (f.on != nullptr && other.on == f.on && other.state != State::over)
            {
                f.state = State::over;              // one fader, one finger
            }
        }
        if (auto* slider = dynamic_cast<Slider*> (f.on.getComponent()))
            slider->setViewportIgnoreDragFlag (true);           // the list around it stays where it is
        fingers.push_back (f);
        glide = {};                                 // whatever still moves is caught
        startTimer (40);
        return;
    }

    auto* f = find (id);
    if (f == nullptr)
        return;
    if (what == What::move && f->state == State::two)
    {
        // the two are told one after the other. Taken singly they would seem to come closer and go apart while they move together
        const auto both = [this] { return std::all_of (fingers.begin(), fingers.end(), [] (auto& other) { return other.state != State::two || other.moved; }); };
        const auto done = [this] { moveTwo(); for (auto& other : fingers) other.moved = false; };
        if (f->moved)
            done();
        f->now = p;
        f->moved = true;
        if (both())
            done();
        return;
    }
    if (what == What::move && (f->state == State::panning || (f->state == State::waiting && f->one != One::drag && p.getDistanceFrom (f->start) > slack)))
        return pan (*f, p, time);
    f->now = p;

    if (what == What::move)
    {
        if (f->state == State::held && p.getDistanceFrom (f->start) > slack)
            f->state = State::dragging;
        if (f->state == State::waiting && p.getDistanceFrom (f->start) > slack)
        {
            f->state = State::dragging;
            const auto copy = *f;                   // whatever happens in there can change the list
            if (! (send (copy, copy.start + copy.shift, noButton(), copy.since) && send (copy, copy.start + copy.shift, left, copy.since)
                   && send (copy, p + copy.shift, left, time)))
                std::erase_if (fingers, [&copy] (auto& other) { return other.peer == copy.peer; });
        }
        else if (f->state == State::dragging)
        {
            const auto copy = *f;
            send (copy, p + copy.shift, left, time);
        }
        return;
    }

    const auto copy = *f;
    std::erase_if (fingers, [id] (auto& other) { return other.id == id; });
    if (copy.state == State::two)
    {
        for (auto& other : fingers)
            if (other.state == State::two)
                other.state = State::over;          // the one that is left does nothing new
    }
    else if (copy.state == State::dragging)
    {
        if (send (copy, p + copy.shift, noButton(), time))
            send (copy, MouseInputSource::offscreenMousePos, noButton(), time);
        if (std::any_of (fingers.begin(), fingers.end(), [] (auto& other) { return other.state == State::dragging; }))
            ModifierKeys::currentModifiers = left;
    }
    else if (copy.state == State::panning)
    {
        if (what == What::up && time - glide.last < 60 && glide.speed.getDistanceFromOrigin() > 0.25f)
            startTimer (16);
        else
            glide = {};
    }
    else if (copy.state == State::held)
    {
        // it stayed where it was
        if (send (copy, copy.start + copy.shift, noButton(), time) && what == What::up)
            click (copy, noButton().withFlags (ModifierKeys::rightButtonModifier), time);
    }
    else if (copy.state == State::waiting && what == What::up)
    {
        if (time - copy.since >= longPress)
            click (copy, noButton().withFlags (ModifierKeys::rightButtonModifier), time);
        else
            click (copy, left, time);
    }
}

void Fingers::pan (Finger& f, Point<float> to, int64 time)
{
    if (std::exchange (f.state, State::panning) == State::waiting)
        f.now = f.start;                            // what it slipped until now counts too
    auto way = to - std::exchange (f.now, to);
    if (f.one == One::panDown)
        way.x = 0;
    const auto passed = (float) jlimit ((int64) 1, (int64) 100, time - (glide.surface == f.surface ? glide.last : f.since));
    glide.speed = glide.speed * 0.4f + way / passed * 0.6f;
    glide.surface = f.surface;
    glide.last = time;
    if (auto* s = dynamic_cast<Surface*> (f.surface.getComponent()))
        s->touchPan (way);
}

void Fingers::glideOn (int64 time)
{
    auto* s = dynamic_cast<Surface*> (glide.surface.getComponent());
    if (s == nullptr || std::any_of (fingers.begin(), fingers.end(), [] (auto& f) { return f.state == State::panning; }))
        return;
    const auto passed = (float) jlimit ((int64) 0, (int64) 100, time - std::exchange (glide.last, time));
    glide.speed *= std::exp (-passed / 260.0f);
    if (glide.speed.getDistanceFromOrigin() < 0.03f)
        glide = {};
    else
        s->touchPan (glide.speed * passed);
}

void Fingers::moveTwo()
{
    const Finger* a = nullptr;
    const Finger* b = nullptr;
    for (auto& f : fingers)
        if (f.state == State::two)
            (a == nullptr ? a : b) = &f;
    if (a == nullptr || b == nullptr || a->surface == nullptr || ! ComponentPeer::isValidPeer (a->peer))
        return;

    const auto centre = (a->now + b->now) / 2;
    const auto distance = jmax (30.0f, a->now.getDistanceFrom (b->now));
    const auto way = centre - std::exchange (two.centre, centre);
    if (! two.zooms && std::abs (distance - two.distance) > 14)
    {
        two.zooms = true;                           // before that they only mean to move it
        two.distance = distance;
    }
    const auto factor = two.zooms ? distance / std::exchange (two.distance, distance) : 1.0f;

    if (auto* s = dynamic_cast<Surface*> (a->surface.getComponent()))
    {
        s->touchPan (way);
        if (factor != 1.0f && a->surface != nullptr)
            s->touchZoom (factor, two.upright, a->surface->getLocalPoint (&a->peer->getComponent(), centre));
    }
    else if (auto* v = dynamic_cast<Viewport*> (a->surface.getComponent()))
    {
        v->setViewPosition (v->getViewPosition() - (centre.roundToInt() - (centre - way).roundToInt()));
    }
}

void Fingers::lookAtTime (int64 time)
{
    std::erase_if (fingers, [] (auto& f) { return ! ComponentPeer::isValidPeer (f.peer); });
    glideOn (time);
    for (auto& f : fingers)
        if (f.state == State::waiting && time - f.since >= longPress)
        {
            f.state = f.one == One::panOrFrame ? State::held : State::over;
            const auto copy = f;
            if (copy.state == State::held)
            {
                // from here on it is the mouse
                if (send (copy, copy.start + copy.shift, noButton(), time))
                    send (copy, copy.start + copy.shift, noButton().withFlags (ModifierKeys::leftButtonModifier), time);
                return;
            }
            fingerPlace = copy.peer->localToGlobal (copy.start);
            click (copy, noButton().withFlags (ModifierKeys::rightButtonModifier), time);
            return;                                 // the list may be another one now. The next one has its turn in a moment
        }
}

//==============================================================================
#if JUCE_WINDOWS
/** Hears the fingers before JUCE does, for every window but the menus: there its own way is right. */
struct Fingers::Screen
{
    explicit Screen (Fingers& f) : fingers (f) {}
    ~Screen()
    {
        for (auto* window : std::set<HWND> (windows))
            RemoveWindowSubclass (window, hear, 1);
    }

    void find()
    {
        for (int i = 0; i < ComponentPeer::getNumPeers(); ++i)
        {
            auto* peer = ComponentPeer::getPeer (i);
            auto* window = static_cast<HWND> (peer->getNativeHandle());
            if (window != nullptr && windows.count (window) == 0 && (peer->getStyleFlags() & (ComponentPeer::windowIsTemporary | ComponentPeer::windowIgnoresMouseClicks)) == 0
                && SetWindowSubclass (window, hear, 1, reinterpret_cast<DWORD_PTR> (this)))
                windows.insert (window);
        }
    }

    static ComponentPeer* peerOf (HWND window)
    {
        for (int i = 0; i < ComponentPeer::getNumPeers(); ++i)
            if (auto* peer = ComponentPeer::getPeer (i); static_cast<HWND> (peer->getNativeHandle()) == window)
                return peer;
        return nullptr;
    }

    void tell (HWND window, UINT32 id, What what, POINT onScreen)
    {
        auto* peer = peerOf (window);
        if (peer == nullptr)
            return;
        ScreenToClient (window, &onScreen);
        const auto p = Point<float> ((float) onScreen.x, (float) onScreen.y) / (float) peer->getPlatformScaleFactor();
        fingers.handle (*peer, id, what, p, Time::currentTimeMillis());
    }

    static LRESULT CALLBACK hear (HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR me)
    {
        auto& self = *reinterpret_cast<Screen*> (me);
        switch (message)
        {
            case WM_POINTERDOWN:
            case WM_POINTERUPDATE:
            case WM_POINTERUP:
            case WM_POINTERCAPTURECHANGED:
            {
                const auto id = (UINT32) LOWORD (w);
                POINTER_INFO info {};
                if (! GetPointerInfo (id, &info) || info.pointerType != PT_TOUCH)
                    break;
                const bool lost = message == WM_POINTERCAPTURECHANGED || (info.pointerFlags & POINTER_FLAG_CANCELED) != 0;
                self.tell (window, id, lost ? What::cancel : message == WM_POINTERDOWN ? What::down : message == WM_POINTERUP ? What::up : What::move, info.ptPixelLocation);
                return 0;
            }
            case WM_TOUCH:
            {
                std::vector<TOUCHINPUT> all (LOWORD (w));
                const auto handle = reinterpret_cast<HTOUCHINPUT> (l);
                if (all.empty() || ! GetTouchInputInfo (handle, (UINT) all.size(), all.data(), (int) sizeof (TOUCHINPUT)))
                    break;
                CloseTouchInputHandle (handle);
                for (auto& t : all)
                    self.tell (window, t.dwID, (t.dwFlags & TOUCHEVENTF_DOWN) != 0 ? What::down : (t.dwFlags & TOUCHEVENTF_UP) != 0 ? What::up : What::move,
                               { TOUCH_COORD_TO_PIXEL (t.x), TOUCH_COORD_TO_PIXEL (t.y) });
                return 0;
            }
            case WM_NCDESTROY:
                self.windows.erase (window);
                RemoveWindowSubclass (window, hear, 1);
                break;
            default:
                break;
        }
        return DefSubclassProc (window, message, w, l);
    }

    Fingers& fingers;
    std::set<HWND> windows;
};
#else
struct Fingers::Screen {};
#endif

Fingers::~Fingers()
{
    Desktop::getInstance().removeGlobalMouseListener (this);
}

void Fingers::timerCallback()
{
   #if JUCE_WINDOWS
    if (screen == nullptr)
        screen = std::make_unique<Screen> (*this);
    screen->find();
   #endif
    lookAtTime (Time::currentTimeMillis());
    if (fingers.empty() && glide.surface == nullptr)
    {
       #if JUCE_WINDOWS
        startTimer (250);
       #else
        stopTimer();
       #endif
    }
}
} // namespace touch
