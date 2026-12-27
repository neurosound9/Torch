#pragma once
#include "Outside.h"
#include "People.h"

/** A part of the main window in a window of its own, such as the chat or the MIDI editor. It remembers its size and place,
    and the shortcuts of the main window work in it too. The content stays with whoever made it. */
class FloatWindow : public juce::DocumentWindow
{
public:
    /** "place": the preference that keeps size and place. "home": the window it came out of. */
    FloatWindow (Session&, const juce::String& title, juce::Component& content, const juce::String& place, juce::Component& home, juce::Point<int> smallest);
    ~FloatWindow() override;

    std::function<void()> onClose;
    std::function<bool (const juce::KeyPress&)> onKey;
    /** Follows the mouse, which holds it at this point of the content. */
    void hang (juce::Point<int> mouse, juce::Point<int> grip);
    /** The mice of the others over it, and the veil for observers. */
    void showPeople (Pointers::Find, Pointers::Describe);

    void closeButtonPressed() override                          { if (onClose) juce::MessageManager::callAsync (onClose); }
    bool keyPressed (const juce::KeyPress& k) override          { return (onKey && onKey (k)) || DocumentWindow::keyPressed (k); }
    void moved() override                                       { DocumentWindow::moved(); keep(); }
    void resized() override                                     { DocumentWindow::resized(); keep(); }

private:
    Session& session;
    const juce::String place;
    bool ready = false;
    std::unique_ptr<Pointers> pointers;
    FileDrops drops { *this };
    void keep()                                                 { if (ready) session.setPreference (place, getWindowStateAsString()); }
};

/** A row by which something is pulled out of its window, and put back again. */
class GripRow : public juce::Component, public juce::SettableTooltipClient
{
public:
    GripRow();
    /** Where the mouse is on the screen, and where it holds the parent. */
    std::function<void (juce::Point<int> mouse, juce::Point<int> grip)> onPull;
    std::function<void (juce::Point<int> mouse)> onDrop;
    bool docked = true;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    juce::Point<int> grip;
    bool pulled = false;
};
