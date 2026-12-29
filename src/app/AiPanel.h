#pragma once
#include "Session.h"

/** The conversation with the neural network that can use the program: write or speak, and see what it did. */
class AiPanel : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    AiPanel (Session&, std::function<void()> showDevices);
    ~AiPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void focusText()                    { input.grabKeyboardFocus(); }

private:
    class Lines;

    struct Input : juce::TextEditor
    {
        std::function<void()> onSend;
        bool keyPressed (const juce::KeyPress& k) override
        {
            if (k == juce::KeyPress::returnKey)     { onSend(); return true; }
            return TextEditor::keyPressed (k);
        }
    };

    Session& session;
    look::Button model { "MODEL", look::text, "Which neural network, where it runs and which language you speak" };
    look::Button devices { "DEVICES", look::text, "The microphone: the one of the voice chat" };
    look::Button forget { "CLEAR", look::text, "Begins a new conversation and forgets this one. What was done in the project stays" };
    juce::Viewport viewport;
    std::unique_ptr<Lines> lines;
    Input input;
    look::Button talk { "TALK", look::red, "Speak (F9). It notices when you have finished; click again to end it at once" }, send { "SEND", look::orange };
    juce::StringArray models;
    juce::String currentModel;
    int dots = 0;
    size_t shown = 0;           ///< lines at the last refresh

    void refresh();
    void showMenu();
    void openMenu();
    void askForAddress (const juce::String& address);
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void timerCallback() override;
};
