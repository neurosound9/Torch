#pragma once
#include "Session.h"

/** What everybody in the session does, the newest at the top. A page of the Media data window. */
class ActionList : public juce::Component, private juce::TableListBoxModel, private juce::Timer
{
public:
    explicit ActionList (Session&);
    void resized() override                             { table.setBounds (getLocalBounds()); }
    void visibilityChanged() override;

private:
    enum Column { timeColumn = 1, personColumn, textColumn };

    Session& session;
    juce::TableListBox table { {}, this };
    int seen = -1;

    /** nullptr if there is no such row. */
    const nd::actions::Log::Entry* at (int row) const;

    int getNumRows() override                           { return (int) session.actions().all().size(); }
    void paintRowBackground (juce::Graphics&, int, int, int, bool) override;
    void paintCell (juce::Graphics&, int, int, int, int, bool) override;
    juce::String getCellTooltip (int, int) override;
    void timerCallback() override;
};
