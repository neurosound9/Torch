#pragma once
#include "Session.h"

/** Name, then a new project, one of the last ones, or a colleague's. */
class StartScreen : public juce::Component, private juce::Timer
{
public:
    explicit StartScreen (juce::PropertiesFile&);

    std::function<void (Session::Settings)> onOpen;
    /** Stays the same, so that an invite keeps working. */
    static juce::String hostPassword (juce::PropertiesFile&);
    /** What opens this project file. One from the Backups folder is put beside the project first, which stays as it is. */
    static Session::Settings settingsFor (juce::PropertiesFile&, juce::File projectFile);
    void showProblem (const juce::String&);

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class RecentList;
    class NetworkList;

    juce::PropertiesFile& settings;
    juce::TextEditor name;
    /** An address is no text to work in: two clicks take all of it, not one of its words. */
    struct InviteEditor : juce::TextEditor
    {
        void mouseDoubleClick (const juce::MouseEvent&) override    { selectAll(); }
    } invite;
    look::Button create { "NEW PROJECT" }, openOther { "OPEN..." }, join { "JOIN" }, place { "CHANGE", look::text, "Another folder for new projects and for copies of colleagues' projects. The projects you have stay where they are" };
    juce::Viewport viewport;
    std::unique_ptr<RecentList> recent;
    juce::Viewport networkView;
    std::unique_ptr<NetworkList> network;
    nd::NearbyList nearby;
    std::unique_ptr<nd::Knock> knock;
    juce::String problem;
    juce::Rectangle<int> placeText;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> box() const        { return getLocalBounds().withSizeKeepingCentre (860, 560); }
    juce::Rectangle<int> torchArea() const  { return box().reduced (24, 20).removeFromTop (60).removeFromRight (60); }
    look::Fire torch { *this, [this] { return torchArea().expanded (18); } };
    juce::File lastFolder() const;
    bool storeName (std::function<void()> again);
    void open (const juce::File& projectFile);
    void newProject();
    void choosePlace();
    void chooseProject();
    void joinInvite();
    void joinAt (const nd::ServerAddress&);
    void ask (const nd::NearbyProject&);
    void timerCallback() override;
};
