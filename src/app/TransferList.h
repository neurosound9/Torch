#pragma once
#include "ActionList.h"

/** Every file that goes from one person to another: how far it is, how fast, and how long it will take. On a second page,
    what everybody does. A page of the Media data window. */
class TransferList : public juce::Component, private juce::TableListBoxModel, private juce::Timer
{
public:
    explicit TransferList (Session&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;

private:
    enum Column { nameColumn = 1, sizeColumn, doneColumn, speedColumn, timeColumn, wayColumn, stateColumn };

    Session& session;
    std::vector<Session::Transfer> files;
    juce::String total;
    juce::TableListBox table { {}, this };
    look::Button local { "LOOK FOR AUDIO IN LOCAL FOLDER...", look::text, "Perhaps the files are on this computer already. Compares name, size and length, WAV or FLAC, and takes what is the same sound. The rest keeps coming from the others. The folder is remembered: from then on it is searched before a file is loaded, as are your TORCH projects. Right click: the remembered folders" };
    look::Button test { "TEST", look::cyan, "Measures the line to the host for about 15 seconds: direct or through a relay, what it can do, and what files get of it. The host measures the lines of all others. Voices may stutter meanwhile" };
    look::Choice pages { { "AUDIO MIDI FILES", "ACTIONS" }, "Files on their way between people, or what everybody in the session does" };
    look::Button first { "FILES SYNC PRIORITY MODE", look::orange, "Files get the highest priority and all the speed of your line. While this is on you leave the voice chat and videos, and settings of plugins go out less often. Edits, the transport and the mouse still go through" };
    ActionList deeds { session };
    std::unique_ptr<juce::FileChooser> chooser;

    void refresh();
    void pageChanged();
    juce::String personText (int) const;
    juce::String wayText (const Session::Transfer&) const;
    /** How far it is at each of those who get it. */
    juce::String eachText (const Session::Transfer&) const;
    /** What happens to it, and in which colour. */
    std::pair<juce::String, juce::Colour> stateOf (const Session::Transfer&) const;
    std::pair<juce::String, juce::Colour> stateOf (const Session::Transfer&, const Session::Transfer::Receiver&) const;

    int getNumRows() override                                                           { return (int) files.size(); }
    void paintRowBackground (juce::Graphics&, int, int, int, bool) override;
    void paintCell (juce::Graphics&, int, int, int, int, bool) override;
    juce::String getCellTooltip (int, int) override;
    void timerCallback() override                                                       { refresh(); }
};
