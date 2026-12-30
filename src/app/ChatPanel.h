#pragma once
#include "AiPanel.h"
#include "Videos.h"

/** Slides out on the right: who is here, the voice chat, and a text chat with pictures, videos and files. */
class ChatPanel : public juce::Component, public juce::TooltipClient, public juce::FileDragAndDropTarget, public juce::TextDragAndDropTarget,
                  private juce::ChangeListener, private juce::Timer
{
public:
    static constexpr int width = 320;

    /** showDevices opens the choice of microphone and speakers. */
    ChatPanel (Session&, Videos&, std::function<void()> showDevices, std::function<void()> close);
    ~ChatPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override;
    bool isInterestedInFileDrag (const juce::StringArray&) override     { return true; }
    void fileDragEnter (const juce::StringArray&, int, int) override    { dropping = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override               { dropping = false; repaint(); }
    void filesDropped (const juce::StringArray&, int, int) override;
    /** A picture out of a browser comes as its address. */
    bool isInterestedInTextDrag (const juce::String&) override          { return true; }
    void textDragEnter (const juce::String&, int, int) override         { dropping = true; repaint(); }
    void textDragExit (const juce::String&) override                    { dropping = false; repaint(); }
    void textDropped (const juce::String&, int, int) override;
    void focusText()                                                    { if (ai.isVisible()) ai.focusText(); else input.grabKeyboardFocus(); }
    /** The page of the neural network instead of the people. */
    void showAi (bool);
    /** In the main window, or in one of its own. */
    void setDocked (bool);
    GripRow grip;
    /** Where the mouse is, in words that fit a chat of another size too. */
    juce::var placeOf (juce::Point<float>) const;
    std::optional<juce::Point<float>> pointFor (const juce::var&) const;
    std::function<void()> onDock;
    /** Sound from the chat is being carried over the screen, or let go there. */
    std::function<void (const juce::File&, juce::Point<int> mouse, bool drop)> onCarry;

private:
    static constexpr int firstPerson = 104, personHeight = 24;
    class Messages;

    /** Return sends, Shift and Return begins a new line. */
    struct Input : juce::TextEditor
    {
        std::function<void()> onSend;
        std::function<bool()> onPaste;          ///< true if it was no text and has been sent
        bool keyPressed (const juce::KeyPress& k) override
        {
            if (k == juce::KeyPress::returnKey)     { onSend(); return true; }
            if ((k == juce::KeyPress ('v', juce::ModifierKeys::commandModifier, 0) || k == juce::KeyPress (juce::KeyPress::insertKey, juce::ModifierKeys::shiftModifier, 0)) && onPaste())
                return true;
            return TextEditor::keyPressed (k);
        }
        void performPopupMenuAction (int item) override
        {
            if (item != juce::StandardApplicationCommandIDs::paste || ! onPaste())
                TextEditor::performPopupMenuAction (item);
        }
    };

    Session& session;
    Videos& videos;
    look::Choice pages { { "PEOPLE", "AI" }, "Talk to the others, or to a neural network that can use the program" };
    AiPanel ai;
    look::Button voice { "JOIN VOICE", look::lit, "Voice chat with everybody who has joined it" }, mic { "MIC", look::lit, "Your microphone" };
    look::Button devices { "DEVICES", look::text, "Microphone and speakers of the voice chat. They can be other ones than for the music" };
    look::Button video { "SHARE VIDEO", look::lit, "Show the others your camera or your screen, up to two at a time. It is not recorded, and the voices and edits go first" };
    look::Button touch { "SEE TOUCH", look::lit, "Everybody in the session sees what TouchDesigner sends from its operator TORCH Video. On another computer: NETWORK in SETTINGS > TouchDesigner" };
    look::Button dock { "WINDOW", look::text };
    look::Button hide { "X", look::text, "Closes the panel. You stay in the voice chat" };
    juce::Viewport viewport;
    std::unique_ptr<Messages> messages;
    Input input;
    look::Button attach { "+", look::lit, "Send a picture, a video or another file. Dropping it here and pasting work too" }, send { "SEND", look::lit };
    std::unique_ptr<juce::FileChooser> chooser;
    bool dropping = false;

    /** How loud somebody is, and the switch for the noise beside my own. */
    struct Loudness
    {
        juce::String name;              ///< empty: I
        std::unique_ptr<juce::Slider> slider;
    };
    std::vector<Loudness> loudness;
    look::Button clean { "NO NOISE", look::lit, "Takes noise out of your voice before it is sent: fans, keys, the street. Only in the voice chat, never on tracks" };
    void showLoudness();
    juce::String addressed;             ///< the name at the beginning of what is being written
    void address (const juce::String& name);
    int peopleHeight() const;
    int videosHeight() const;
    void chooseFiles();
    void refresh();
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void timerCallback() override;
};
