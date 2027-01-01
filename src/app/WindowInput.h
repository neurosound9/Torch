#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

/** Lets the mouse and the keys through to what lies in this window, or not. Plugins draw in windows of their own there,
    which nothing of ours can cover. Works on Windows only so far. */
void setInputInside (juce::Component& window, bool on);

/** Keeps a window above the main one, but not above the others of TORCH or of other programs. false: this system cannot do it, and nothing
    was changed. */
bool stayAbove (juce::Component& window, juce::Component& main);

/** Tells of the left button of the mouse inside a window, also where a plugin draws in a window of its own, which keeps
    its mouse to itself. The plugin still gets every click. */
class ButtonWatch
{
public:
    using Heard = std::function<void (juce::Point<float> screen, bool down)>;
    ButtonWatch (juce::Component& window, Heard);
    ~ButtonWatch();

private:
    struct Native;
    std::unique_ptr<Native> native;
};

/** Clicks at a place of the screen into what lies in this window, for somebody else. The mouse stays where it is, the keyboard
    stays with whoever has it. False if there is nothing that takes it. */
bool clickInside (juce::Component& window, juce::Point<float> screen);
/** Whether another window lies over this place of it, or the place is on no screen. On Windows many plugins take a click only
    where they can be seen. */
bool isCovered (juce::Component& window, juce::Point<float> screen);

/** How many windows of plugins and of the system are open beside our own: menus, dialogs, questions. */
int countStrangeWindows();
/** Whether one of the program's windows is in front, whoever made it. */
bool isProgramInFront();
