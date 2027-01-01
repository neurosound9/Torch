#pragma once
#include "Session.h"

/** The plugin manager: where TORCH looks for plugins, what it found, and what of it the menus show. For this computer only. */
class PluginPage : public juce::Component, public juce::FileDragAndDropTarget, private juce::ListBoxModel, private juce::ChangeListener
{
public:
    explicit PluginPage (Session&);
    ~PluginPage() override;
    static constexpr juce::Point<int> smallest { 720, 420 };

    void paint (juce::Graphics&) override;
    void resized() override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;

private:
    /** One folder in the list on the left. */
    struct Place : juce::Component, juce::SettableTooltipClient
    {
        Place (const juce::String& path, std::function<void()> remove);
        void paint (juce::Graphics&) override;
        void resized() override;
        const juce::String path;
        look::Button gone { "X", look::text, "TORCH no longer looks here. The plugins stay where they are" };
    };
    struct Row
    {
        nd::PluginLibrary::Item item;
        juce::String path;                      ///< of one that could not be opened; then there is no item
    };

    Session& session;
    nd::PluginLibrary& library;
    juce::OwnedArray<Place> places;
    look::Button add { "ADD A FOLDER...", look::text, "One more folder with VST3 plugins. It can also be dropped here" };
    look::Button fresh { "SCAN NEW", look::lit, "Only what is new or has changed" }, whole { "SCAN ALL", look::text, "Opens every plugin again. This takes a while" };
    look::Button again { "TRY THESE AGAIN", look::lit, "Opens the plugins of this list once more" };
    look::Choice what { { "ALL", "INSTRUMENTS", "EFFECTS", "FAILED" }, "What is listed" };
    juce::TextEditor search;
    juce::ListBox list { {}, this };
    std::vector<Row> rows;
    std::unique_ptr<juce::FileChooser> chooser;

    void refresh();
    void addFolder (const juce::File&);
    int getNumRows() override                   { return (int) rows.size(); }
    void paintListBoxItem (int, juce::Graphics&, int, int, bool) override;
    void listBoxItemClicked (int, const juce::MouseEvent&) override;
    juce::String getTooltipForRow (int) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
};
