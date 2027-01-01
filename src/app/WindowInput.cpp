#include "WindowInput.h"

#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
 #include <windowsx.h>
#elif JUCE_LINUX
 #include <X11/Xlib.h>
 #include <dlfcn.h>
#endif

using namespace juce;

void setInputInside (Component& window, bool on)
{
   #if JUCE_WINDOWS
    if (auto* peer = window.getPeer())
        EnumChildWindows (static_cast<HWND> (peer->getNativeHandle()), [] (HWND w, LPARAM wanted) -> BOOL
        {
            if ((IsWindowEnabled (w) != FALSE) != (wanted != 0))
                EnableWindow (w, wanted != 0);
            return TRUE;
        }, on ? 1 : 0);
   #else
    ignoreUnused (window, on);
   #endif
}

bool stayAbove (Component& window, Component& main)
{
   #if JUCE_WINDOWS
    auto* peer = window.getPeer();
    auto* below = main.getTopLevelComponent()->getPeer();
    if (peer == nullptr || below == nullptr)
        return false;
    const auto h = static_cast<HWND> (peer->getNativeHandle()), owner = static_cast<HWND> (below->getNativeHandle());
    if (h == owner)
        return false;
    if (reinterpret_cast<HWND> (GetWindowLongPtr (h, GWLP_HWNDPARENT)) != owner)        // for a window of its own this is its owner
        SetWindowLongPtr (h, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR> (owner));
    return true;
   #else
    ignoreUnused (window, main);
    return false;
   #endif
}

#if JUCE_WINDOWS
//==============================================================================
/** Between the points of JUCE and those of Windows. It goes through the window itself: where the screens have different scales,
    the screen that is nearest to a point may have another one than the window. */
static double scaleOf (Component& window)       { return window.getDesktopScaleFactor() * window.getPeer()->getPlatformScaleFactor(); }

static POINT toWindows (Component& window, juce::Point<float> screen)
{
    const auto inside = (window.getLocalPoint (nullptr, screen).toDouble() * scaleOf (window)).roundToInt();
    POINT p { inside.x, inside.y };
    ClientToScreen (static_cast<HWND> (window.getPeer()->getNativeHandle()), &p);
    return p;
}

static juce::Point<float> fromWindows (Component& window, POINT p)
{
    ScreenToClient (static_cast<HWND> (window.getPeer()->getNativeHandle()), &p);
    return window.localPointToGlobal ((juce::Point<int> (p.x, p.y).toDouble() / scaleOf (window)).toFloat());
}

/** A click that this program sent into a plugin itself. The hook hears it too, and tells it with the place of the real mouse. */
struct OwnClick
{
    HWND target = nullptr;
    int left = 0;               ///< down and up
    juce::uint32 at = 0;
    bool wasThis (HWND w)       { return left > 0 && w == target && juce::Time::getMillisecondCounter() - at < 500 && left-- > 0; }
};
static OwnClick ownClick;

/** All windows of the program live on one thread, and so do those of the plugins. One hook hears the mouse of all of them. */
struct ButtonWatch::Native
{
    Native (Component& w, Heard h) : window (w), heard (std::move (h))
    {
        all().push_back (this);
        if (all().size() == 1)
            hook() = SetWindowsHookEx (WH_MOUSE, heardAny, nullptr, GetCurrentThreadId());
    }
    ~Native()
    {
        all().erase (std::remove (all().begin(), all().end(), this), all().end());
        if (all().empty() && hook() != nullptr)
            UnhookWindowsHookEx (std::exchange (hook(), nullptr));
    }

private:
    Component& window;
    const Heard heard;
    bool down = false;

    static std::vector<Native*>& all()      { static std::vector<Native*> v; return v; }
    static HHOOK& hook()                    { static HHOOK h = nullptr; return h; }

    static LRESULT CALLBACK heardAny (int code, WPARAM message, LPARAM data)
    {
        if (code == HC_ACTION && (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP))
        {
            const auto& m = *reinterpret_cast<const MOUSEHOOKSTRUCT*> (data);
            if (ownClick.wasThis (m.hwnd))
                return CallNextHookEx (nullptr, code, message, data);
            for (auto* n : std::vector<Native*> (all()))
            {
                auto* peer = n->window.getPeer();
                const bool inside = peer != nullptr && IsChild (static_cast<HWND> (peer->getNativeHandle()), m.hwnd) != FALSE;
                const bool press = message != WM_LBUTTONUP;
                if (peer == nullptr || (press ? ! inside : ! n->down))
                    continue;
                n->down = press;
                const auto at = fromWindows (n->window, m.pt);
                // not from in here: it is the plugin's turn first
                MessageManager::callAsync ([n, at, press] { if (std::find (all().begin(), all().end(), n) != all().end()) n->heard (at, press); });
            }
        }
        return CallNextHookEx (nullptr, code, message, data);
    }
};

bool clickInside (Component& window, juce::Point<float> screen)
{
    auto* peer = window.getPeer();
    if (peer == nullptr)
        return false;
    auto p = toWindows (window, screen);
    const auto top = static_cast<HWND> (peer->getNativeHandle());
    auto target = top;
    std::vector<HWND> asleep;           // for an observer the plugin takes no mouse, but this click comes from somebody who may
    for (;;)
    {
        // the topmost one there. ChildWindowFromPointEx finds nothing in a window that is see-through
        auto inner = GetWindow (target, GW_CHILD);
        for (; inner != nullptr; inner = GetWindow (inner, GW_HWNDNEXT))
            if (RECT r; IsWindowVisible (inner) != FALSE && (GetWindowLongPtr (inner, GWL_EXSTYLE) & WS_EX_TRANSPARENT) == 0
                        && GetWindowRect (inner, &r) != FALSE && PtInRect (&r, p) != FALSE)
                break;
        if (inner == nullptr)
            break;
        target = inner;
        if (IsWindowEnabled (target) == FALSE)
            asleep.push_back (target);
    }
    if (target == top)
        return false;

    for (auto w : asleep)
        EnableWindow (w, TRUE);
    ScreenToClient (target, &p);
    const auto place = MAKELPARAM (p.x, p.y);
    const auto keyboard = GetFocus();
    ownClick = { target, 2, juce::Time::getMillisecondCounter() };
    PostMessage (target, WM_MOUSEMOVE, 0, place);
    PostMessage (target, WM_LBUTTONDOWN, MK_LBUTTON, place);
    PostMessage (target, WM_LBUTTONUP, 0, place);
    PostMessage (target, WM_MOUSELEAVE, 0, 0);      // or the button would stay lit and explain itself
    // a click often takes the keyboard, and somebody may be writing here
    Timer::callAfterDelay (80, [keyboard, top, asleep]
    {
        for (auto w : asleep)
            if (IsWindow (w) != FALSE)
                EnableWindow (w, FALSE);
        if (const auto now = GetFocus(); keyboard != nullptr && now != keyboard && IsWindow (keyboard) != FALSE && (now == top || IsChild (top, now) != FALSE))
            SetFocus (keyboard);
    });
    return true;
}

bool isCovered (Component& window, juce::Point<float> screen)
{
    auto* peer = window.getPeer();
    if (peer == nullptr)
        return false;
    const auto above = WindowFromPoint (toWindows (window, screen));
    return above == nullptr || GetAncestor (above, GA_ROOT) != GetAncestor (static_cast<HWND> (peer->getNativeHandle()), GA_ROOT);
}

int countStrangeWindows()
{
    int n = 0;
    EnumThreadWindows (GetCurrentThreadId(), [] (HWND w, LPARAM count) -> BOOL
    {
        if (IsWindowVisible (w) != FALSE && reinterpret_cast<HINSTANCE> (GetWindowLongPtr (w, GWLP_HINSTANCE)) != GetModuleHandle (nullptr))
            ++*reinterpret_cast<int*> (count);
        return TRUE;
    }, reinterpret_cast<LPARAM> (&n));
    return n;
}

bool isProgramInFront()
{
    DWORD process = 0;
    GetWindowThreadProcessId (GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

#elif JUCE_LINUX
//==============================================================================
/** Asks where the button is. Something shorter than the time between two questions is missed. */
struct ButtonWatch::Native : private Timer
{
    Native (Component& w, Heard h) : window (w), heard (std::move (h))      { startTimerHz (100); }

private:
    Component& window;
    const Heard heard;
    bool was = false, down = false;

    void timerCallback() override
    {
        const bool now = ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown();
        if (std::exchange (was, now) == now)
            return;
        const auto at = Desktop::getInstance().getMainMouseSource().getScreenPosition();
        auto* peer = window.getPeer();
        if (now ? peer == nullptr || ! peer->contains (peer->globalToLocal (at).roundToInt(), true) : ! down)
            return;
        down = now;
        heard (at, now);
    }
};

bool clickInside (Component& window, juce::Point<float> screen)
{
    auto* peer = window.getPeer();
    static void* const x11 = dlopen ("libX11.so.6", RTLD_LAZY);
    if (peer == nullptr || x11 == nullptr)
        return false;
    static const auto open = reinterpret_cast<decltype (&XOpenDisplay)> (dlsym (x11, "XOpenDisplay"));
    static const auto translate = reinterpret_cast<decltype (&XTranslateCoordinates)> (dlsym (x11, "XTranslateCoordinates"));
    static const auto send = reinterpret_cast<decltype (&XSendEvent)> (dlsym (x11, "XSendEvent"));
    static const auto flush = reinterpret_cast<decltype (&XFlush)> (dlsym (x11, "XFlush"));
    static auto* const display = open (nullptr);
    if (display == nullptr)
        return false;

    const auto physical = Desktop::getInstance().getDisplays().logicalToPhysical (screen).roundToInt();
    const auto root = DefaultRootWindow (display), top = (::Window) peer->getNativeHandle();
    auto target = top;
    int x = 0, y = 0;
    for (::Window inner = 0; translate (display, root, target, physical.x, physical.y, &x, &y, &inner) != 0 && inner != 0;)
        target = inner;
    if (target == top)
        return false;

    XEvent e {};
    e.xbutton.display = display;
    e.xbutton.window = target;
    e.xbutton.root = root;
    e.xbutton.x = x;
    e.xbutton.y = y;
    e.xbutton.x_root = physical.x;
    e.xbutton.y_root = physical.y;
    e.xbutton.same_screen = True;
    e.xbutton.time = (::Time) juce::Time::getMillisecondCounter();
    auto move = e;
    move.type = MotionNotify;
    send (display, target, True, PointerMotionMask, &move);
    e.xbutton.button = Button1;
    e.type = ButtonPress;
    send (display, target, True, ButtonPressMask, &e);
    e.type = ButtonRelease;
    e.xbutton.state = Button1Mask;
    send (display, target, True, ButtonReleaseMask, &e);
    // or the button would stay lit and explain itself
    XEvent leave {};
    leave.xcrossing.type = LeaveNotify;
    leave.xcrossing.display = display;
    leave.xcrossing.window = target;
    leave.xcrossing.root = root;
    leave.xcrossing.x = leave.xcrossing.y = -1000;
    leave.xcrossing.x_root = leave.xcrossing.y_root = -1000;
    leave.xcrossing.same_screen = True;
    leave.xcrossing.time = e.xbutton.time;
    send (display, target, True, LeaveWindowMask, &leave);
    flush (display);
    return true;
}

bool isCovered (Component&, juce::Point<float>)     { return false; }
int countStrangeWindows()       { return 0; }
bool isProgramInFront()         { return true; }
#endif

#if ! JUCE_MAC
ButtonWatch::ButtonWatch (Component& window, Heard h) : native (std::make_unique<Native> (window, std::move (h))) {}
ButtonWatch::~ButtonWatch() = default;
#endif
