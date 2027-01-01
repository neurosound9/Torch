#pragma once
#include "Session.h"
#include "Slots.h"

/** Asks for a line of text in a small window. */
void askForName (const juce::String& title, const juce::String& current, std::function<void (juce::String)>);

/** The sends of a track. Click a name to open it, the dot or the right button to switch it on and off, drag its number for the level.
    Drag the name to another track, with Alt a copy. */
class SendSlots : public juce::Component, public juce::SettableTooltipClient, public juce::DragAndDropTarget
{
public:
    SendSlots (Session&, juce::String trackId);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    juce::String getTooltip() override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

private:
    Session& session;
    const juce::String trackId;
    juce::String dragged, gesture;
    double startLevel = 0;
    bool done = false;                  ///< the button that is held has had its effect
    int drop = -1;

    std::vector<const nd::Entity*> sends() const;
    /** For a new send, or for one that is to go somewhere else. */
    void showBuses (juce::Rectangle<int> area, const juce::String& existing = {});
    void open (const juce::String& id, juce::Rectangle<int> area);
};

/** Where a track goes and which group it is in. A MIDI track has an output for its notes, and one for the sound if it has an instrument. */
class RoutingSlots : public juce::Component
{
public:
    RoutingSlots (Session&, juce::String trackId);
    void refresh();
    void resized() override;
    /** Which of the two are there. */
    void show (bool itsOutput, bool itsGroup);
    static constexpr int slotHeight = 20;
    static int heightFor (bool itsOutput, bool itsGroup)    { return itsOutput && itsGroup ? slotHeight * 2 + 4 : itsOutput || itsGroup ? slotHeight : 0; }
    /** Whether a track has two outputs, one for sound and one for notes. */
    static bool hasTwo (const Session&, const juce::String& trackId);
    /** For a pad that is not there yet: what makes it, once something is chosen here. */
    std::function<nd::Changes()> creation;

private:
    void create();
    Session& session;
    const juce::String trackId;
    look::Button output { {}, look::text, "Where it goes: the master, a folder, an aux, or other outputs of your sound card" };
    look::Button midi { {}, look::text, "Where the notes go: a synthesizer outside, and its channel. Only on your computer" };
    bool outputs = false;
    look::Button group { {}, look::lit, "VCA Group: tracks that are handled together. Right-click renames it" };
    void showOutputs();
    void showMidi();
    void showGroups();
};

/** Shows and chooses which track feeds the sidechain input of a plugin. Only visible for those that have one. */
class SidechainButton : public look::Button
{
public:
    SidechainButton (Session&, juce::String insertId);
    void refresh();

private:
    Session& session;
    const juce::String insertId;
};

/** Notes about a track, for everybody. */
class CommentBox : public juce::TextEditor
{
public:
    CommentBox (Session&, juce::String trackId);
    void refresh();

private:
    Session& session;
    const juce::String trackId;
    void store();
};

/** Level of a send as one sets it by hand, automated or not. */
void setSendLevel (Session&, const juce::String& sendId, double db, const juce::String& gesture);

namespace tracks
{
juce::String nameOf (const Session&, const juce::String& id);
/** Adds a track of a kind below the selected one, in its folder. */
juce::String add (Session&, const juce::String& kind);
/** The tracks that can feed the sidechain input of an insert, to choose one. */
juce::PopupMenu sidechainMenu (Session&, const juce::String& insertId);
/** Several at once, in one step. "stereo": what audio tracks record from. Returns the first one. */
juce::String addSeveral (Session&, const juce::String& kind, int count, bool stereo);
/** A small window for that. */
void askForSeveral (Session&);
/** Asks for a file. "fromStart": it begins with the song, not with the first of the clips. */
void exportMidi (Session&, const std::vector<juce::String>& clips, bool fromStart);
/** Every kind there is, to choose one. */
juce::PopupMenu newMenu (Session&);
void addNewTo (juce::PopupMenu&, Session&);
void putInFolder (Session&, const std::vector<juce::String>&);
void group (Session&, const std::vector<juce::String>&);
/** "Freeze" and "Unfreeze", as they apply. */
void addFreezeTo (juce::PopupMenu&, Session&, const std::vector<juce::String>&);
void renameGroup (Session&, const juce::String& group);
void duplicate (Session&, const std::vector<juce::String>&);
void remove (Session&, const std::vector<juce::String>&);
void rename (Session&, const juce::String&);
/** The menu of a track or of several selected ones. */
void showMenu (Session&, const juce::String& id);
/** Everything one can do with these, to be put into a menu. */
/** The usual colours and any other, for tracks or markers. */
void addColoursTo (juce::PopupMenu&, Session&, const std::vector<juce::String>& ids);
void addTo (juce::PopupMenu&, Session&, const std::vector<juce::String>&);
/** Silent and grey, its plugins unloaded, for everybody. Or as before. */
void toggleInactive (Session&, const std::vector<juce::String>&);
/** What a track records from: the inputs of the sound card, or the MIDI devices. */
juce::String inputText (const Session&, const juce::String& id);
/** Its links, its tracks, its name. */
void addGroupTo (juce::PopupMenu&, Session&, const juce::String& group);
void addParallelTo (juce::PopupMenu&, Session&, const juce::String& trackId, bool out, juce::Component* below, std::function<void()> before = {});
void showPorts (Session&, const juce::String& trackId, bool out, juce::Component* below);
void showInputs (Session&, const juce::String& id, juce::Component& below);
/** Over a track or strip that is inactive. */
void paintInactive (juce::Graphics&, const Session&, const juce::String& id, juce::Rectangle<float>);
} // namespace tracks

/** What is shown beside the tracks in Edit and how high they are, or what the strips in Mix show.
    Which tracks there are is the same for both, as in Pro Tools. */
void showViewPanel (Session&, juce::Component& button, bool ofMixer = false);
/** The same for Edit as a part of the window, 300 pixels wide. */
std::unique_ptr<juce::Component> makeViewPanel (Session&, std::function<void()> close);
