#pragma once
#include "Session.h"

/** The sound of a pad, large: what part of it is played, down to the single sample, and the place where it is cut into pieces for more pads. */
class PadEditor : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit PadEditor (Session&);
    ~PadEditor() override;

    /** The insert that plays it. Without one, "nothing" stands there. */
    void show (const juce::String& insert, const juce::String& nothing);
    enum Way { byAttacks, byBeats, equally };
    void slice (Way);
    bool isSlicing() const          { return slicing; }
    bool canSlice() const           { return length > 0; }

    std::function<void()> onLoad;                                               ///< a click where there is no sound
    std::function<void (double from, double seconds)> onListen;                 ///< a click on the sound
    /** The pieces, each from 0 to 1 of the file. */
    std::function<void (const std::vector<std::pair<double, double>>&)> onSlice;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float) override;

private:
    Session& session;
    juce::String insert, file, nothing, gesture;
    juce::int64 length = 0;
    double rate = 44100;
    double from = 0, to = 1;                    ///< what is seen, in samples
    enum class Hold { none, start, end, range, border, overview } hold = Hold::none;
    int border = -1;
    double grabbed = 0;
    bool moved = false, waiting = false;

    bool slicing = false;
    int bpmFound = 0;
    std::vector<juce::int64> borders;           ///< between the pieces
    std::shared_ptr<std::atomic<int>> order = std::make_shared<std::atomic<int>> (0);       ///< the search that counts
    juce::ThreadPool searching { juce::ThreadPoolOptions().withThreadName ("TORCH slices").withNumberOfThreads (1) };
    bool searchesNow = false;

    look::Button in { "+", look::text, "Closer. The wheel does it too, at the mouse" }, out { "-", look::text, "Further away" },
                 part { "PART", look::text, "Shows the part that is played" }, whole { "ALL", look::text, "Shows the whole sound" };
    look::Choice way { { "ATTACKS", "BEATS", "EQUAL" }, "How it is cut. Borders can be moved, and a double-click adds or removes one" };
    juce::Slider amount { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    look::Button beats { {}, look::text, "How long the pieces are" };
    juce::Label bpm;
    look::Button onto { "ONTO THE PADS", look::lit, "The first piece stays here, the others go onto the next free pads" }, cancel { "CANCEL", look::text, "Leaves everything as it is" };
    double beatLength = 1;
    int pieces = 8;
    double sensitivity = 0.5;

    juce::Rectangle<int> overviewArea() const, waveArea() const;
    std::pair<double, double> played() const;                   ///< in samples
    void setPlayed (double from, double to);
    void see (double from, double to);
    void zoom (double factor, double around);
    double sampleAt (double x) const;
    float xOf (double sample) const;
    int borderAt (float x) const;
    void setUpBar();
    void search();
    void stopSlicing();
    void paintWave (juce::Graphics&, juce::Rectangle<int>, double from, double to, const std::function<juce::Colour (double)>&);
    void timerCallback() override;
};
