#pragma once
#include "Session.h"

/** Presets of a Rack and sounds, to be dragged onto the pads. */
class PadBrowser : public juce::Component, private juce::ListBoxModel
{
public:
    explicit PadBrowser (Session&);
    ~PadBrowser() override;

    std::function<void (const juce::File&)> onPreset;       ///< load it
    std::function<void (const juce::File&)> onListen;       ///< a sound was clicked, perhaps the one that plays. File(): be quiet
    std::function<void()> onSave;
    void refresh();
    /** The one before or after this sound in its folder, in the order of the list. File(): there is none. */
    static juce::File neighbour (const juce::File& sound, int direction);
    /** Looks where this file is, and marks it. */
    void show (const juce::File& preset);

    /** What is carried from here, or nothing. */
    static juce::Array<juce::File> carried (const juce::var& description);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    enum Page { presets, sounds, favourites };
    Session& session;
    look::Choice pages { { "PRESETS", "SAMPLES", "FAV" }, "What is listed. Drag it onto the pads. The star at a sound puts it among the favourites" };
    look::Button up { "UP", look::text, "The folder around this one" };
    look::Button place { {}, look::text, "Which folder is shown" };
    look::Button save { "SAVE PRESET...", look::lit, "All pads with their sounds in one file, which also works on other computers" };
    juce::TextEditor search;
    juce::ListBox list { {}, this };
    juce::Array<juce::File> files;
    std::shared_ptr<std::atomic<int>> order = std::make_shared<std::atomic<int>> (0);
    juce::ThreadPool looking { juce::ThreadPoolOptions().withThreadName ("TORCH browser").withNumberOfThreads (1) };
    juce::File marked;
    bool busy = false;
    std::unique_ptr<juce::FileChooser> chooser;

    std::set<juce::String> starred;             ///< full paths
    void star (const juce::File&);
    juce::File folder() const;
    void go (const juce::File&);
    void choosePlace();
    int getNumRows() override                       { return files.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void listBoxItemClicked (int, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int, const juce::MouseEvent&) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>&) override;
    juce::String getTooltipForRow (int) override;
};
