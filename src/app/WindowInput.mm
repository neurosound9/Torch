#import <AppKit/AppKit.h>
#include "WindowInput.h"

using namespace juce;

/** Screen coordinates of the system count from the bottom of the first screen. */
static CGFloat heightOfFirstScreen()        { return NSMaxY ([[[NSScreen screens] objectAtIndex: 0] frame]); }

static NSWindow* windowOf (Component& c)
{
    auto* peer = c.getPeer();
    return peer != nullptr ? [(__bridge NSView*) peer->getNativeHandle() window] : nil;
}

struct ButtonWatch::Native
{
    Native (Component& w, Heard h) : window (w), heard (std::move (h))
    {
        monitor = [NSEvent addLocalMonitorForEventsMatchingMask: NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp handler: ^NSEvent* (NSEvent* e)
        {
            const bool press = [e type] == NSEventTypeLeftMouseDown;
            auto* here = windowOf (window);
            if (press ? here != nil && ([e window] == here || [[e window] parentWindow] == here) : down)
            {
                down = press;
                const auto p = [NSEvent mouseLocation];
                const juce::Point<float> at ((float) p.x, (float) (heightOfFirstScreen() - p.y));
                MessageManager::callAsync ([weak = std::weak_ptr<int> (alive), this, at, press] { if (! weak.expired()) heard (at, press); });
            }
            return e;
        }];
    }
    ~Native()       { [NSEvent removeMonitor: monitor]; }

    Component& window;
    const Heard heard;
    bool down = false;
    id monitor = nil;
    const std::shared_ptr<int> alive = std::make_shared<int>();
};

ButtonWatch::ButtonWatch (Component& window, Heard h) : native (std::make_unique<Native> (window, std::move (h))) {}
ButtonWatch::~ButtonWatch() = default;

bool clickInside (Component& window, juce::Point<float> screen)
{
    auto* w = windowOf (window);
    if (w == nil)
        return false;
    const auto inWindow = [w convertPointFromScreen: NSMakePoint (screen.x, heightOfFirstScreen() - screen.y)];
    auto* content = [w contentView];
    NSView* target = [content hitTest: [[content superview] convertPoint: inWindow fromView: nil]];
    if (target == nil || target == (__bridge NSView*) window.getPeer()->getNativeHandle())
        return false;

    const auto event = [&] (NSEventType type)
    {
        return [NSEvent mouseEventWithType: type location: inWindow modifierFlags: 0 timestamp: [[NSProcessInfo processInfo] systemUptime]
                              windowNumber: [w windowNumber] context: nil eventNumber: 0 clickCount: 1 pressure: type == NSEventTypeLeftMouseDown ? 1.0f : 0.0f];
    };
    auto* keyboard = [w firstResponder];
    [target mouseDown: event (NSEventTypeLeftMouseDown)];
    [target mouseUp: event (NSEventTypeLeftMouseUp)];
    if ([w firstResponder] != keyboard)
        [w makeFirstResponder: keyboard];
    return true;
}

bool isCovered (Component&, juce::Point<float>)     { return false; }

int countStrangeWindows()
{
    int n = 0;
    for (NSWindow* w in [NSApp windows])
        n += [w isVisible] && ! [w ignoresMouseEvents] ? 1 : 0;
    return n;
}

bool isProgramInFront()     { return [NSApp isActive]; }
