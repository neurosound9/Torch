#pragma once
#include "Look.h"
#include "../net/Server.h"

/** Those who ask to be let in, below the torch until the host answers. */
class Door : public juce::Component
{
public:
    std::function<void (int id, bool letIn)> onAnswer;
    int top = 92;                       ///< below the header, which may be folded up

    void set (const std::vector<nd::Server::Visitor>& now)
    {
        if (now == visitors)
            return;
        visitors = now;
        buttons.clear();
        for (auto& v : visitors)
            for (bool yes : { true, false })
            {
                auto* b = buttons.add (new look::Button (yes ? "LET IN" : "NO", yes ? look::lit : look::text));
                b->setColour (juce::TextButton::textColourOffId, yes ? look::lit : look::text);
                b->onClick = [this, id = v.id, yes]
                {
                    // the answer takes this button away
                    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<Door> (this), id, yes] { if (safe != nullptr && safe->onAnswer) safe->onAnswer (id, yes); });
                };
                addAndMakeVisible (b);
            }
        place();
        setVisible (! visitors.empty());
        repaint();
    }

    void place()
    {
        if (auto* p = getParentComponent())
            setBounds (p->getWidth() - width - 12, top, width, rowHeight * (int) visitors.size() + 8);
        toFront (false);
    }

    void paint (juce::Graphics& g) override
    {
        look::drawPanel (g, getLocalBounds().toFloat());
        g.setColour (look::lit);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1), look::corner, 1.5f);
        auto r = getLocalBounds().reduced (14, 4);
        for (auto& v : visitors)
        {
            auto row = r.removeFromTop (rowHeight).withTrimmedRight (150).reduced (0, 9);
            g.setColour (look::text);
            g.setFont (look::font (13));
            g.drawText (v.name + " wants to join", row.removeFromTop (18), juce::Justification::centredLeft);
            g.setColour (look::dim);
            g.setFont (look::font (11, false));
            g.drawText ("from the computer " + v.computer, row, juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (12, 4);
        for (int i = 0; i + 1 < buttons.size(); i += 2)
        {
            auto row = r.removeFromTop (rowHeight).reduced (0, 12);
            buttons[i + 1]->setBounds (row.removeFromRight (50));
            row.removeFromRight (6);
            buttons[i]->setBounds (row.removeFromRight (78));
        }
    }

private:
    static constexpr int width = 430, rowHeight = 54;
    std::vector<nd::Server::Visitor> visitors;
    juce::OwnedArray<look::Button> buttons;
};
