#pragma once
#include "FloatWindow.h"
#include "../video/VideoLink.h"

/** The cameras and screens of everybody in the session. They stand in the chat, or in windows of their own, and stay there
    when the chat is closed. What nobody can see is not sent. */
class Videos : private juce::ChangeListener, private juce::Timer
{
public:
    /** "home": the main window, where the windows of the videos come out. */
    Videos (Session&, juce::Component& home);
    ~Videos() override;

    /** The cameras and screens to choose from. */
    void showMenu (juce::Component& button);
    /** A camera or a screen. */
    bool isSharing() const                          { return (int) mine.size() > (isSeeingTouch() ? 1 : 0); }
    /** What comes from TouchDesigner, for everybody. */
    void toggleTouch();
    bool isSeeingTouch() const;

    /** Where those stand that have no window: in the chat, or nowhere while it is closed. */
    void setPanel (juce::Component*);
    /** How much height they want there, at most as much as given. */
    int heightFor (int width, int most) const;
    void place (juce::Rectangle<int>);
    /** One came or went. */
    std::function<void()> onLayout;
    /** Keys that somebody presses in one of the windows. */
    std::function<bool (const juce::KeyPress&)> onKey;

private:
    class Tile;
    static constexpr const char* touchId = "touch";
    using Key = std::pair<juce::String, int>;       ///< name, empty for me, and which of the two
    Session& session;
    juce::Component& home;
    juce::Component* panel = nullptr;
    std::vector<std::unique_ptr<nd::VideoSender>> mine;
    std::map<Key, std::unique_ptr<Tile>> tiles;
    std::set<Key> hidden, floating;                 ///< also of those who are not here at the moment

    void share (const juce::String& source);
    void stop (int slot);
    nd::VideoQuality qualityOf (bool screens) const;
    void setQuality (bool screens, nd::VideoQuality);
    void refresh();
    void setFloating (Tile&, bool, juce::Point<int> mouse = {}, juce::Point<int> grip = {});
    void hide (Tile&);
    juce::Point<int> arrange (int width, int most, int& columns) const;
    std::vector<Tile*> docked() const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void timerCallback() override;
    JUCE_DECLARE_WEAK_REFERENCEABLE (Videos)
};
