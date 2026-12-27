#pragma once
#include "Commands.h"

/** The window that shows all keys, and where they are changed: click one and press another. */
class KeysPage : public juce::Component
{
public:
    explicit KeysPage (Commands&);
    ~KeysPage() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class List;
    Commands& commands;
    juce::TextEditor search;
    juce::ComboBox set;
    look::Choice which { { "EDIT", "MIDI EDITOR" }, "Two lists: the keys in Edit, and those for notes while you work in the MIDI editor. What is not in the second one does the same as in Edit" };
    look::Button resetAll { "RESET ALL", look::red, "Every key of this list and set back to how it was. The others stay as they are" };
    juce::Viewport view;
    std::unique_ptr<List> list;
    juce::String message;
    void say (const juce::String&);
    void showSet();
    Keymap& map()                       { return which.get() == 1 ? commands.noteKeys : commands.keymap; }
};
