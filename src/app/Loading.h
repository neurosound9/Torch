#pragma once
#include "Look.h"

/** Lies over the window while something takes long: what is opening, what is being done, and how far it is.
    Much of that work has to happen on the message thread (plugins insist on it), so it paints itself in between. */
class Loading : public juce::Component, private juce::Timer
{
public:
    /** With "onCancel" it has a button for it, and Esc does the same. */
    explicit Loading (const juce::String& whatOpens, std::function<void()> onCancel = {}) : title (whatOpens), cancelled (std::move (onCancel))
    {
        startTimerHz (30);
        if (cancelled == nullptr)
            return;
        setWantsKeyboardFocus (true);
        cancel.setWantsKeyboardFocus (false);
        cancel.onClick = [this] { giveUp(); };
        addAndMakeVisible (cancel);
    }

    void set (const juce::String& what, double howFar)
    {
        step = what;
        part = howFar;
        paintNow();
    }

    void paintNow()
    {
        repaint();
        if (auto* p = getPeer())
            p->performAnyPendingRepaintsNow();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (look::background.withAlpha (0.92f));
        auto box = boxNow();
        look::drawPanel (g, box.toFloat());
        box.reduce (30, 24);
        look::drawTorch (g, box.withTrimmedTop (-8).removeFromTop (56).removeFromRight (56).toFloat(), 0, juce::Time::getMillisecondCounterHiRes() / 1000, 1, true);
        look::drawLogo (g, box.removeFromTop (44), 24);
        box.removeFromTop (12);
        g.setColour (look::text);
        g.setFont (look::font (13));
        g.drawText (title, box.removeFromTop (20), juce::Justification::centredLeft);
        g.setColour (look::dim);
        g.setFont (look::font (11, false));
        g.drawText (step, box.removeFromTop (22), juce::Justification::centredLeft);
        box.removeFromTop (10);
        const auto bar = box.removeFromTop (6).toFloat();
        g.setColour (look::control);
        g.fillRoundedRectangle (bar, look::corner);
        g.setColour (look::lit);
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (6.0f, bar.getWidth() * (float) juce::jlimit (0.0, 1.0, part))), look::corner);
    }

    void resized() override
    {
        cancel.setBounds (boxNow().reduced (30, 18).removeFromBottom (28).removeFromRight (100));
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (cancelled == nullptr)
            return false;
        if (k == juce::KeyPress::escapeKey)
            giveUp();
        return true;                    // the project behind it is not open yet
    }

    void parentSizeChanged() override
    {
        if (auto* p = getParentComponent())
            setBounds (p->getLocalBounds());
    }
    void parentHierarchyChanged() override      { parentSizeChanged(); }

private:
    juce::Rectangle<int> boxNow() const         { return getLocalBounds().withSizeKeepingCentre (460, cancelled != nullptr ? 226 : 190); }
    /** Later, as this ends with it. */
    void giveUp()                               { juce::MessageManager::callAsync (cancelled); }

    void timerCallback() override               { repaint (boxNow().withHeight (90)); }

    juce::String title, step;
    std::function<void()> cancelled;
    look::Button cancel { "CANCEL", look::lit, "Stop connecting. What has arrived already stays (Esc)" };
    double part = 0;
};
