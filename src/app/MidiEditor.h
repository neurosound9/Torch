#pragma once
#include "PencilShapes.h"
#include "FloatWindow.h"
#include "Timeline.h"
#include "Touch.h"

/** The settings for bringing notes onto a grid, for the notes that are given when it is pressed. */
class QuantisePanel : public juce::Component
{
public:
    /** "notes": asked for each time, so that it works on what is selected then. */
    QuantisePanel (Session&, std::function<std::vector<juce::String>()> notes);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    Session& session;
    const std::function<std::vector<juce::String>()> notes;
    look::Choice value { { "1/4", "1/8", "1/16", "1/32", "1/64" }, "How fine the grid is" };
    look::Choice kind { { "STRAIGHT", "TRIPLET", "DOTTED" }, "The kind of grid" };
    juce::Slider strength, swing;
    look::Button starts { "STARTS", look::lit, "The beginnings of the notes go to the grid" }, ends { "ENDS", look::lit, "The ends of the notes go to the grid" };
    look::Button apply { "QUANTISE", look::lit, "Starts from how it was played each time, so other settings can be tried freely" },
                 original { "AS PLAYED", look::text, "Back to the timing before it was quantised" };
    void changed();
};

/** Edits the notes and controllers of one or several MIDI clips. Below the tracks, or in a window of its own.

    With the pencil a click on an empty place makes a note, dragging on makes it longer, and Ctrl+drag or Shift+drag selects
    with a frame. Without it the mouse selects, and a double click makes a note. A double click on a note removes it, and with
    Alt a copy is dragged. The pencil of Edit has nothing to do with this one. Its shapes are for the lanes of velocity and controllers.
    Together everybody sees the same clips at the same place; what is selected is up to each. */
class MidiEditor : public juce::Component, public juce::SettableTooltipClient, public touch::Surface, private juce::ChangeListener, private juce::Timer
{
public:
    explicit MidiEditor (Session&);
    ~MidiEditor() override;

    /** Shows these clips, all of them in the window. */
    void show (std::set<juce::String> clips);

    enum class Do { cut, copy, paste, duplicate, remove, selectAll, quantise, up, down, octaveUp, octaveDown, back, forwards, legato };
    /** A command of the main window. False if the last click was somewhere else: then it is not meant for the notes. */
    bool perform (Do);
    bool isInHand() const               { return inHand && active() != nullptr; }
    bool keyPressed (const juce::KeyPress&) override;

    void setDocked (bool);
    bool isDocked() const               { return docked; }
    std::function<void()> onDock, onClose;
    /** The upper edge was dragged by so much. */
    std::function<void (int)> onStretch;
    GripRow grip;

    juce::var placeOf (juce::Point<float>) const;
    std::optional<juce::Point<float>> pointFor (const juce::var&) const;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    touch::One touchOne (juce::Point<float>, juce::Component& on) override;
    void touchPan (juce::Point<float>) override;
    void touchZoom (float factor, bool upright, juce::Point<float> centre) override;

private:
    static constexpr int edge = 5, topHeight = 32, rulerHeight = 18, barSize = 12, keyWidth = 76, margin = 6;
    enum class Mode { nothing, edge, ruler, keys, choose, move, end, begin, draw, lane, lanes };

    Session& session;
    /** Notes everybody works on. "place.keys" says which clips and where. */
    Session::Place::Keys& at()                      { return session.place.keys; }
    const Session::Place::Keys& at() const          { return session.place.keys; }

    look::Button pencil { "PENCIL", look::lit, "On: a click makes a note. Off: the mouse selects notes, and a double click makes one. The shapes beside it are for velocity and controllers" },
                 quantise { "QUANTISE", look::lit, "The selected notes to the grid, or all if none is selected. Right click: how" },
                 change { "NOTES", look::text, "Transpose, join, make less even" },
                 scale { "NO SCALE", look::lit, "Which notes belong to the scale of the project" },
                 hear { "HEAR", look::lit, "Hear a note when it is clicked or moved" },
                 dock { "WINDOW", look::text, "Into a window of its own, or back below the tracks" }, close { "X", look::text, "Close the MIDI editor" };
    PencilShapes shapes;
    ZoomBar across { false }, down { true };
    bool docked = true;

    std::vector<int> rows;                          ///< the pitches from top to bottom
    std::array<int, 128> rowOf {};                  ///< -1: not shown
    std::set<juce::String> selected, before;        ///< notes; "before" are those from before the rectangle
    std::set<juce::String> followed;                ///< the clips that were selected in Edit when that was looked at last

    // ---- what the mouse is doing
    Mode mode = Mode::nothing;
    juce::Point<float> start, now;
    double startBeat = 0;                           ///< where that is in the song, also if the window moves meanwhile
    juce::String held, heldClip, laneKey;           ///< the note in the hand, and the lane that is being drawn in
    juce::String justMade;                          ///< the note that the last click made
    int laneIndex = -1, lastScreenY = 0;
    bool drawsRange = false;                        ///< on the ruler
    nd::Loop newLoop;
    bool copying = false, justOne = false, together = false, inHand = false;
    std::map<juce::String, juce::String> copies;
    std::map<double, double> dots;                  ///< drawn in a lane: beats of the clip and values
    std::map<juce::String, double> speeds;          ///< new velocities
    juce::Point<float> lastDot;
    nd::Changes preview;
    nd::Document previewDocument;
    juce::String says;                              ///< the value under the mouse
    struct Sounding { juce::String track; int pitch = -1; juce::uint32 since = 0; } sounding;
    struct Kept { double start, length, pitch, velocity; };
    std::vector<Kept> clipboard;
    bool rolling = false;                           ///< the wheel is making repeats, which are still in "preview"
    juce::uint32 rolledAt = 0;
    float turned = 0;                               ///< of a wheel without notches
    int lastPlayheadX = -1, lastPicture = -1;

    /** Knows whether the last click in the whole program was in here. */
    struct Clicks : juce::MouseListener
    {
        explicit Clicks (MidiEditor& e) : editor (e)        { juce::Desktop::getInstance().addGlobalMouseListener (this); }
        ~Clicks() override                                  { juce::Desktop::getInstance().removeGlobalMouseListener (this); }
        void mouseDown (const juce::MouseEvent&) override;
        MidiEditor& editor;
    } clicks { *this };

    const nd::Document& shown() const;
    const nd::Entity* active() const;
    juce::String trackOf (const nd::Entity& clip) const     { return clip.parent(); }
    juce::Colour colourOf (const nd::Entity& clip) const;
    std::vector<const nd::Entity*> clips() const;

    // ---- where things are
    int laneArea() const;
    juce::Rectangle<int> noteArea() const, lanesArea() const, rulerArea() const, laneAt (int index) const;
    int laneUnder (float y) const;
    float xOf (double beat) const                   { return (float) (keyWidth + margin + (beat - at().first) * at().zoom); }
    double beatAt (float x) const                   { return at().first + (x - keyWidth - margin) / at().zoom; }
    float yOf (int row) const                       { return (float) noteArea().getY() + (float) ((row - at().top) * at().row); }
    int pitchAt (float y) const;
    double snap (double beat, const juce::ModifierKeys&) const;
    double step() const;
    std::optional<juce::Rectangle<float>> boundsOf (const nd::Entity& clip, const nd::Entity& note) const;
    enum class Part { begin, middle, end };
    const nd::Entity* noteAt (juce::Point<float>, Part* = nullptr) const;
    const nd::Entity* clipFor (double beat) const;

    juce::String rack() const;
    void collectRows();
    /** There is a scale, and it is not in it. */
    bool isOutside (int pitch) const;
    void fitNotes();
    void moved();                                   ///< zoom or place were changed here
    void layoutBars();
    void refresh();
    void followSelection();

    void setPreview (nd::Changes);
    void finish();
    bool isPencil (const juce::ModifierKeys&) const;
    void beginNote (juce::Point<float>);
    void dragNotes (const juce::MouseEvent&);
    void dragLane (const juce::MouseEvent&);
    /** Makes the clip longer if there is room, so that a note up to there can be heard. */
    nd::Changes roomFor (const nd::Entity& clip, double end) const;
    std::vector<juce::String> meant() const;        ///< the selected notes, or all
    void selectOnly (std::set<juce::String>);
    void nudge (double beats);
    void transpose (int by);
    const nd::Entity* retrigAt (juce::Point<float>) const;
    void roll (const juce::String& note, int by);
    void finishRolling();
    void paste (const std::vector<Kept>&, const juce::String& clip, double at);
    void sound (const juce::String& track, int pitch, int velocity);
    void silence();
    /** Under the button, or under this place in here. */
    void showNotesMenu (juce::Rectangle<int> under = {});
    void showScaleMenu();
    void showLaneMenu (int index);
    juce::String nameOf (int pitch) const;
    void paintLane (juce::Graphics&, int index);
    void paintKeys (juce::Graphics&);

    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void timerCallback() override;
};
