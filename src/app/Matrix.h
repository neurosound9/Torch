#pragma once
#include "Session.h"

/** All routing at a glance: the tracks are rows, and what they can be connected to are columns. A click connects.
    What everybody shares (master, folders, aux) looks different from what belongs to this computer's sound card. */
class Matrix : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    enum Page { outputs, inputs, sends };

    explicit Matrix (Session&);
    ~Matrix() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row { juce::String id, name; int depth = 0, colour = 0; bool bus = false, midi = false; };
    struct Column { juce::String id, name; bool personal = false; int colour = -1; };
    enum class Cell { impossible, possible, connected };

    class Grid;
    struct View : juce::Viewport
    {
        std::function<void()> onMove;
        void visibleAreaChanged (const juce::Rectangle<int>&) override      { if (onMove) onMove(); }
    };

    Session& session;
    look::Choice pages { { "OUTPUTS", "INPUTS", "SENDS" }, "What is connected here" };
    View view;
    std::unique_ptr<Grid> grid;
    std::vector<Row> rows;
    std::vector<Column> columns;
    std::vector<Cell> cells;                    ///< row by row
    juce::Point<int> over { -1, -1 };
    int headHeight = 70;                        ///< as high as the longest name needs

    static constexpr int namesWidth = 190, top = 46, cellWidth = 30, cellHeight = 24;

    void refresh();
    Cell cellOf (const Row&, const Column&) const;
    void toggle (int row, int column, bool connect);
    void hover (juce::Point<int> cell);
    // whose sound card is shown: nobody means mine
    juce::String whose;
    look::Button card { "MY SOUND CARD", look::cyan, "Whose sound card is shown here. A change is made there at once; the first time the colleague is asked" };
    int person() const;
    const Session::Card* theirs() const;
    std::vector<nd::EngineBridge::Input> cardInputs() const;
    std::vector<nd::EngineBridge::Output> cardOutputs() const;
    juce::String inputIn (const juce::String& track) const;
    juce::String outputIn (const juce::String& track) const;
    juce::String masterIn() const;
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override         { refresh(); }
};
