#pragma once
#include "Session.h"

/** Lies over the whole window: what is rendered, which part, in which format, and then how it went.
    What is needed every time can be seen at once, the rest is behind MORE. */
class RenderPanel : public juce::Component, private juce::Timer
{
public:
    RenderPanel (Session&, std::function<void()> close);
    ~RenderPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    /** The mix and all tracks, each with a tick. */
    class Sources : public juce::Component
    {
    public:
        void fill (const Session&);
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        std::function<void()> onChange;
        struct Row { juce::String id, name; int depth; juce::Colour colour; bool on; };
        std::vector<Row> rows;
        static constexpr int rowHeight = 24;
    };

    Session& session;
    const std::function<void()> close;
    enum class Page { setup, working, done } page = Page::setup;

    Sources sources;
    juce::Viewport list;
    look::Button all { "ALL TRACKS" }, none { "ONLY THE MIX" };
    look::Choice range { { "SONG", "SELECTION", "LOOP", "MARKERS" }, "Which part of the song" };
    juce::ComboBox from, to;
    look::Choice plugins { { "WITH", "WITHOUT" }, "Without: all effects are off, also those of buses and of the master. Instruments, faders and fades stay" };
    look::Choice format { { "WAV", "FLAC", "MP3" }, "FLAC is smaller than WAV and sounds the same. MP3 is much smaller and loses a little" };
    look::Choice rate { { "44.1", "48", "88.2", "96", "192" }, "Sample rate in kHz" };
    look::Choice bits { { "16 BIT", "24 BIT", "32 FLOAT" }, "24 for further work, 16 for a CD. 32 float cannot clip" };
    look::Choice kbps { { "128", "192", "256", "320" }, "Size and quality of the MP3, in kbit/s" };
    look::Button more { "MORE", look::lit };
    look::Choice level { { "AS IT IS", "PEAK", "LOUDNESS" }, "Peak: the loudest place gets this level. Loudness: as loud as the services want it, without limiting" };
    juce::Label target;
    look::Choice tail { { "CUT", "LET IT RING" }, "Whether echoes and reverb are heard to the end after the last bar" };
    look::Choice dither { { "OFF", "ON" }, "A little noise that hides the rounding to 16 bit" };
    look::Choice channels { { "STEREO", "MONO" } };
    juce::TextEditor name;
    look::Button folderButton { "FOLDER...", look::text, "Another folder. Usually it is Renders in the project" };
    look::Button go { "RENDER", look::lit }, cancel { "CANCEL" }, show { "SHOW THE FILES" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::File folder;
    double peakTarget = -1, loudnessTarget = -14;
    juce::String problem;
    std::vector<nd::RenderJob::Outcome> outcomes;

    juce::Rectangle<int> card, listTitle, info;
    struct Line { juce::String title; juce::Rectangle<int> area; };
    std::vector<Line> lines;

    juce::Range<double> seconds() const;
    void fill();
    void refresh();
    void remember();
    void start();
    void leave();
    void timerCallback() override;
};
