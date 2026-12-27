#pragma once
#include "Session.h"
#include "../net/StoredProject.h"

/** Lies over the whole window: the tracks of another TORCH project, and what to take over from each. */
class TakeOverPanel : public juce::Component
{
public:
    TakeOverPanel (Session&, std::shared_ptr<nd::StoredProject>, std::function<void()> close);

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override {}

private:
    static constexpr int numParts = 4, rowHeight = 28, partWidth = 74, ontoWidth = 170;

    class Rows : public juce::Component
    {
    public:
        Rows (TakeOverPanel& p) : panel (p) {}
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
    private:
        TakeOverPanel& panel;
        void chooseOnto (int row);
    };
    struct Row
    {
        juce::String id, name, kind;
        int depth;
        juce::Colour colour;
        bool on = false;
        bool parts[numParts] { true, true, true, true };
        juce::String onto;              ///< empty: a new track
    };

    Session& session;
    const std::shared_ptr<nd::StoredProject> from;
    const std::function<void()> close;
    std::vector<Row> list;
    Rows rows { *this };
    juce::Viewport viewport;
    look::Button all { "ALL TRACKS" }, none { "NONE" };
    look::Button parts[numParts] { look::Button { "CLIPS", look::text, "Clips with cuts, fades and playlists, for all tracks" }, look::Button { "PLUGINS", look::text, "Plugins with their settings, for all tracks" },
                                   look::Button { "MIX", look::text, "Volume, pan, output and sends, for all tracks" }, look::Button { "AUTO", look::text, "Automation, for all tracks" } };
    look::Button markers { "MARKERS", look::cyan }, tempo { "TEMPO", look::cyan, "The tempo and the meter of this project are replaced" };
    look::Button go { "IMPORT", look::orange }, cancel { "CANCEL" };
    juce::Rectangle<int> card, head, also;

    static bool fits (const Row&, int part);
    void refresh();
    void leave();
};
