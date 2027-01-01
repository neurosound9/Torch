#pragma once
#include "Door.h"
#include "MidiEditor.h"
#include "ChatPanel.h"
#include "ClickPanel.h"
#include "ClipEqPanel.h"
#include "Commands.h"
#include "MapOverlay.h"
#include "FloatWindow.h"
#include "PencilShapes.h"
#include "PluginWindow.h"
#include "RenderPanel.h"
#include "TakeOverPanel.h"
#include "Timeline.h"

/** The Edit window: header, transport, tracks, and the note editor below when a MIDI clip is selected. */
class Workspace : public juce::Component, public juce::TooltipClient, private juce::ChangeListener, private juce::Timer
{
public:
    explicit Workspace (std::shared_ptr<Session>);
    ~Workspace() override;

    Session& getSession()       { return *session; }
    std::function<void()> onLeave;
    /** Another host: closes this and opens that. */
    std::function<void (Session::Settings)> onSwitch;
    /** Another project is to be opened instead of this one. */
    std::function<void (const juce::File&)> onOpenOther;

    void paint (juce::Graphics&) override;
    void paintFolded (juce::Graphics&);
    void layOutBelow (juce::Rectangle<int>);
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override;
    juce::StringArray about (int person) const;
    void toggleMixer();

private:
    std::shared_ptr<Session> session;
    look::Tips tooltips { this, 600 };
    Timeline timeline;
    ClipEqPanel clipEq;
    std::unique_ptr<MidiEditor> midiEditor;             ///< above the mixer, or in a window of its own
    std::unique_ptr<FloatWindow> midiWindow;
    int midiHeight = 330;
    juce::PopupMenu autosaveMenu();
    void tellCutOff();
    void toggleMidiEditor();
    void openMidiEditor();
    void closeMidiEditor();
    void floatMidiEditor (bool byMouse);
    void dockMidiEditor();
    void tellMidiEditor();
    void quantise();
    /** Whether the MIDI editor has taken the command, because one is working in it. */
    bool forNotes (MidiEditor::Do);
    std::unique_ptr<Mixer> mixer;                       ///< below the tracks, or in the window
    std::unique_ptr<juce::DocumentWindow> mixerWindow, audioWindow, midiDevicesWindow, touchDesignerWindow, checkWindow, padsWindow, pluginsWindow, keysWindow, aboutWindow, matrixWindow, mediaWindow;
    void showMatrix();
    void showMedia();
    int mixerHeight = 330, mixerLowest = 0, mixerExtra = 0;
    enum class Edge { none, bottom, right };
    Edge dropAt = Edge::none;                           ///< something is held where it would go back
    void showDrop (Edge);
    juce::Rectangle<int> dropArea (Edge) const;
    void floatMixer (juce::Rectangle<int> bounds);
    void dockMixer();
    int mixerWidth() const;
    void closeMixer();
    bool isOver (Edge, juce::Point<int> onScreen) const;
    std::map<juce::String, std::unique_ptr<PluginWindow>> pluginWindows;     ///< by insert
    std::unique_ptr<juce::FileChooser> chooser;

    Commands commands;
    juce::MenuBarComponent menuBar;
    std::unique_ptr<ClickPanel> clickPanel;
    std::unique_ptr<Videos> videos;
    std::unique_ptr<ChatPanel> chatPanel;               ///< on the right, or in the window
    std::unique_ptr<FloatWindow> chatWindow;
    void openChat();
    void floatChat (bool byMouse);
    void carry (const juce::File&, juce::Point<int> mouse, bool drop);
    bool carrying = false;
    void dockChat();
    std::unique_ptr<juce::Component> viewPanel;         ///< slides out on the left
    static constexpr int viewPanelWidth = 300;
    void toggleViewPanel();
    std::unique_ptr<RenderPanel> renderPanel;
    std::unique_ptr<TakeOverPanel> takeOverPanel;
    look::TorchButton invite { {}, look::lit, "Invite" };
    look::FoldArrow fold { {}, look::text, {} };
    /** The header with the transport is rolled up to the row of the menus. Personal. */
    bool folded = false;
    int topHeight() const;
    void setFolded (bool);
    std::vector<juce::Component*> headerControls();
    Door door;
    look::Button voiceButton { "VOICE", look::lit, "Voice chat" }, mic { "MIC", look::lit, "Your microphone" };
    look::Button chat { "CHAT", look::lit, "Messages, pictures and videos, and the voice chat" };
    look::SignButton toStart { look::Sign::start, look::text, "To the start" }, stopButton { look::Sign::stop, look::text, "Stop" }, playButton { look::Sign::play, look::lit, "Play. Again: stop" };
    look::RecordButton recButton { "Record on the tracks whose own red button is lit. While playing, starts and ends the recording without stopping" };
    /** Half as large: only for automation. */
    look::RecordButton lineRec { {}, look::dim };
    juce::PopupMenu lineRecMenu();
    juce::PopupMenu recentMenu();
    look::SignButton loop { look::Sign::loop, look::lit, "Plays the same part again and again, and records a take each time round. Drag in the ruler to choose the part" };
    look::Button click { "CLICK", look::text, "The click: on and off, sounds, metre, and the tempo curve on the timeline. Right-click switches it on and off" };
    look::Choice follow { { "FULL COOP", "SOLO VIEW" }, "Full coop: one transport, one place in the song and the same plugin windows for everybody. Solo view: your own. Right-click FULL COOP to offer the others your view, SOLO VIEW to choose what stays shared" };
    /** Below that choice, while somebody offers their view. */
    struct OfferCard : juce::Component, private juce::Timer
    {
        explicit OfferCard (Workspace&);
        void paint (juce::Graphics&) override;
        void resized() override;
        void follow();
        Workspace& owner;
        look::Button take { "ACCEPT", look::lit, "Stay in FULL COOP, with that view" }, leave { "SOLO VIEW", look::text, "Keep your own view and go on alone. So does whoever gives no answer" };
        void timerCallback() override       { repaint(); }
    };
    OfferCard offerCard { *this };
    /** Typed, or pulled up and down with the mouse. */
    struct TempoBox : juce::Label
    {
        explicit TempoBox (Workspace& w) : owner (w) {}
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        Workspace& owner;
        double from = 0, wanted = 0, lastSet = 0, cost = 0;
        bool pulling = false;
    };
    TempoBox tempo { *this };
    /** Everything that TORCH is connected to outside lies behind one button. */
    look::Button outside { "EXT", look::lit, "What goes in from outside: external sync, Ableton Link and MIDI mapping. Lit while one of them is on" };
    look::Drawer outsideDrawer;
    look::Button external { "MIDI", look::lit, "External sync: TORCH starts, stops and runs with MIDI Clock or MIDI Timecode from another device or program, and takes over its tempo. It switches SYNC and START/STOP of the inputs in SETTINGS > MIDI devices on and off" };
    /** What the playback line does. */
    look::SignButton lineButton { look::Sign::line, look::lit, "LOOP, and what the playback line does: when it stops, while it plays, and with a selection. A box on the ruler: the loop is on" };
    look::Drawer lineDrawer;
    look::Button returns { "RETURN", look::lit, "When it stops, the line goes back to where playing began. Off: it stays where it stopped. In FULL COOP for everybody" };
    look::Button centre { "FOLLOW", look::lit, "The line stays a third of the way into the window and the song moves under it. Off: the page turns when the line leaves the window. In FULL COOP for everybody" };
    look::Button selectionOnly { "SELECTION", look::lit, "Plays what is selected, once: from its beginning to its end. Drag in the ruler to choose it. With LOOP on, the loop goes first" };
    look::Button pointer { "POINTER", look::lit, "While it plays, a click or a selection only moves the pointer, and playing goes on. The next start begins at the pointer. A double click on the ruler goes there at once. In FULL COOP for everybody" };
    void slide (look::Drawer&);
    void layOutBar();
    look::Button link { "LINK", look::lit, "Ableton Link: tempo and start with other programs on this network" };
    look::Button grid { {}, look::text, "Grid that clips snap to. Holding Ctrl while dragging ignores it. Right-click: off, and back to the last one" };
    juce::PopupMenu gridMenu() const;
    look::Button pencil { "PENCIL", look::lit, "Draws automation, the tempo curve, and, seen closely, the sound itself" };
    PencilShapes shapes;
    look::Button viewButton { "VIEW", look::text, "What is shown beside the tracks here in Edit, their height, and which of them. The mixer has its own" };
    look::Button map { "MIDI MAP", look::lit, "MIDI mapping: click a control, then move a knob of your controller" };
    look::Button mix { "MIX", look::lit, "Mix window" };
    juce::String positionText;
    juce::Rectangle<int> positionArea;
    /** How long the selection is, like the counter, with the choice of the unit in it. */
    struct Chosen : juce::Component, juce::SettableTooltipClient
    {
        static constexpr int width = 116, many = 3;
        std::function<void (int unit)> onUnit;
        int unit = 0;                       ///< bars, time, samples
        void set (const juce::String&, bool any, int unit);
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseMove (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override       { over = -1; repaint(); }

    private:
        juce::String text;
        bool any = false;
        int over = -1;
        juce::Rectangle<int> partFor (int unit) const;
        int partAt (juce::Point<int>) const;
    } chosen;
    void nameOutside();
    void showChosen (double unit, int beatsInBar);
    MapOverlay overlay { *session, *this };

    /** The people in the header. The host changes what somebody may do there. */
    struct Chip
    {
        juce::Rectangle<int> area;
        int id;
    };
    std::vector<Chip> chips;
    Veil veil { *session };
    std::unique_ptr<Veil> mixerVeil;
    std::unique_ptr<Pointers> pointers, mixerPointers;
    std::unique_ptr<Wink> wink;
    int seenPlace = 0;
    bool followingMixer = true;                         ///< the mixer opens or closes because of somebody else
    void tellMixer();
    void followMixer();
    /** The plugin windows are the same for all who are together. */
    void followWindows();
    std::set<juce::String> missing;                     ///< plugins that this computer lacks, and that was said
    juce::uint32 lastMissing = 0;
    juce::var placeOf (juce::Point<float>);
    std::optional<juce::Point<float>> pointFor (const juce::var&);
    juce::PopupMenu aloneMenu();
    juce::PopupMenu offerMenu();

    void makeCommands();
    void toggleClickPanel();
    void toggleChat();
    juce::PopupMenu inviteMenu();
    void showShortcuts();
    void showKeysInTips();
    void showRecordSign();
    void addMarkersTo (juce::PopupMenu&);
    void goByBar (int direction);
    void typeMarker();
    bool typeMarkerKey (const juce::KeyPress&);
    bool typingMarker = false;
    juce::String markerNumber;
    juce::uint32 markerJumped = 0;
    void saveCopy();
    void exportAaf();
    void showRender();
    void showAudioSettings();
    void showMidiSettings();
    void showTouchDesigner();
    void showPads (const juce::String& rackId);
    void showPlugins();
    void showConnectionCheck();
    void takeOverFrom (std::shared_ptr<nd::StoredProject>);
    void showPlugin (const juce::String& insertId);
    void openPluginWindow (const juce::String& insertId, bool quietly);
    void chooseFiles();
    void chooseTorchProject();
    void openOther (const juce::File&);
    juce::PopupMenu hostMenu();
    void refresh();
    void showTempo();
    juce::String statusText() const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void timerCallback() override;
};
