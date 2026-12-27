#pragma once
#include "Session.h"
#include "TransferList.h"

/** Everything about the clips of the project and the files behind them: a table to look through, sort and listen to,
    and what one does with the files themselves. */
class MediaPanel : public juce::Component, private juce::TableListBoxModel, private juce::ChangeListener, private juce::Timer
{
public:
    MediaPanel (Session&, std::function<void (const juce::String& clip)> show);
    ~MediaPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void showTransfers()                { pages.set (transfers); pageChanged(); }
    bool isAtTransfers() const          { return pages.get() == transfers; }

private:
    enum Page { everything, audioOnly, midiOnly, missingOnly, unusedOnly, transfers };
    enum Column { nameColumn = 1, trackColumn, startColumn, lengthColumn, fileColumn, formatColumn, sizeColumn, detailsColumn };

    struct Row
    {
        juce::String clip, file;            ///< a file that no clip uses has no clip
        juce::String name, track, start, length, place, format, details;
        double startAt = 0, seconds = 0;
        juce::int64 size = 0;
        int colour = 0;
        bool midi = false, missing = false, playing = false;
    };
    /** What only the file itself can say. Read in the background, once. */
    struct Format { juce::String text; double seconds = 0; };
    class Player;

    Session& session;
    const std::function<void (const juce::String&)> showClip;
    look::Choice pages { { "ALL", "AUDIO", "MIDI", "MISSING", "UNUSED", "TRANSFERS" }, "Which clips are listed. Unused: files in the project folder that no clip needs any more. Transfers: files on their way between people, and what everybody does" };
    juce::TextEditor search;
    juce::TableListBox table { {}, this };
    TransferList under { session };
    look::Button listen { "LISTEN", look::green, "Plays this clip by itself, without the effects of its track. Space" };
    look::Button find { "FIND MISSING...", look::text, "Looks through a folder for the files that are not here" };
    look::Button clear { "DELETE UNUSED...", look::red, "Moves files that no clip needs to the recycle bin" };
    look::Button copy { "COPY MEDIA TO CURRENT FOLDER", look::text, "Makes sure that every file is in the folder of this project. The originals stay where they are" };
    look::Button move { "MOVE MEDIA TO CURRENT FOLDER", look::text, "The same, and the originals go to the recycle bin" };

    std::vector<Row> all, rows;             ///< everything, and what is listed
    std::map<juce::String, Format> formats;
    std::set<juce::String> asked;
    juce::String totals;
    int sortedBy = trackColumn;
    bool forwards = true;
    int missing = 0, ticks = 0;
    std::unique_ptr<Player> player;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool reader { juce::ThreadPoolOptions().withThreadName ("Torch media").withNumberOfThreads (1) };

    void refresh();
    void filter();
    void pageChanged();
    void ask (const juce::String& file);
    const Row* chosen() const;
    void toggleListen();
    void findIn();
    void askToMove();
    void askToDelete (std::vector<juce::String>);
    void showMenu (const Row&);

    int getNumRows() override                                                           { return (int) rows.size(); }
    void paintRowBackground (juce::Graphics&, int, int, int, bool) override;
    void paintCell (juce::Graphics&, int, int, int, int, bool) override;
    void sortOrderChanged (int, bool) override;
    void cellClicked (int, int, const juce::MouseEvent&) override;
    void cellDoubleClicked (int, int, const juce::MouseEvent&) override;
    void selectedRowsChanged (int) override;
    juce::String getCellTooltip (int, int) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    JUCE_DECLARE_WEAK_REFERENCEABLE (MediaPanel)
};
