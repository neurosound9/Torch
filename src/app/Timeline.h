#pragma once
#include "Mixer.h"
#include "SilencePanel.h"
#include "Touch.h"

/** A scroll bar whose ends can be pulled: that changes how much is shown. */
class ZoomBar : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit ZoomBar (bool vertical);
    /** How much there is, where the shown part begins, and how long it is. */
    void set (double all, double first, double length);
    /** How much was shown when the mouse took hold. */
    double lengthWhenHeld() const               { return heldLength; }

    std::function<void (double first)> onMove;
    /** One end was pulled: what is to be shown now. The last one says whether it was the far end. */
    std::function<void (double first, double length, bool end)> onStretch;
    std::function<void()> onGrab, onAll;

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override       { repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override         { repaint(); }
    void mouseDoubleClick (const juce::MouseEvent&) override;

private:
    enum class Part { before, start, middle, end, after };
    static constexpr float grip = 11;
    const bool vertical;
    double all = 1, first = 0, length = 1;
    Part held = Part::before;
    double heldLength = 1, heldFirst = 0, heldAll = 1, heldThumb = 1;

    int size() const                            { return vertical ? getHeight() : getWidth(); }
    float along (juce::Point<float> p) const    { return vertical ? p.y : p.x; }
    juce::Rectangle<float> thumb() const;
    Part partAt (juce::Point<float>) const;
    void move (double to);
};

/** Where the next start begins, see Session::hasPointer. */
void paintPointer (juce::Graphics&, float x, float top, float bottom);

/** The Edit window's tracks: controls on the left, clips on the right.

    One smart cursor does everything on audio clips, as in Pro Tools: the upper half
    selects a range, the lower half moves the clip, the edges trim, the upper corners fade.
    Pulled down where two clips meet, a corner makes a crossfade.
*/
class Timeline : public juce::Component, public juce::DragAndDropContainer, public juce::FileDragAndDropTarget, public juce::SettableTooltipClient,
                 public touch::Surface, private juce::ChangeListener, private juce::Timer
{
public:
    explicit Timeline (Session&);
    ~Timeline() override;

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
    juce::String getTooltip() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragEnter (const juce::StringArray&, int x, int y) override;
    void fileDragMove (const juce::StringArray&, int x, int y) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;

    juce::TextButton& markerButton()                    { return addMarker; }
    /** Asked for the list of all markers, to be shown below that button. */
    std::function<void (juce::Component&)> onMarkerList;

    /** Shows the whole song. */
    void zoomToFit();
    /** Fills the window with the selection. The next time back to where it was. */
    void toggleZoom();
    /** Around the playhead, if it can be seen. */
    void zoomBy (double factor);
    /** Something above the tracks, which moves them down as it grows. Its height is its own affair. */
    void setTopPanel (juce::Component*);
    int panelWidth() const;
    /** Opens or closes the lanes with a track's other playlists. */
    void toggleLanes (const juce::String& trackId);
    /** Selects a clip and brings it into sight. */
    void showClip (const juce::String& id);

    /** What a point here stands for in the song, and where that is on another screen, if it can be seen there. */
    juce::var placeOf (juce::Point<float>) const;
    std::optional<juce::Point<float>> pointFor (const juce::var&) const;

private:
    // ---- files over the window: where they would lie
    struct Incoming
    {
        juce::String name;
        bool midi = false;
        double length = 0;              ///< seconds, or beats for MIDI
    };
    std::vector<Incoming> incoming;
    juce::String incomingProject;               ///< one that would be opened instead of this one
    juce::Point<int> incomingAt;
    void paintIncoming (juce::Graphics&);

    std::unique_ptr<SilencePanel> silencePanel;
    void showSilence();
    void placeSilence();

    void tellPlace();
    void showPreview();
    /** The line of somebody whose transport is not mine, and the place of the name beside it. */
    struct Playhead
    {
        juce::String name;
        float x;
        juce::Rectangle<float> tag;
        bool operator== (const Playhead&) const = default;
    };
    std::vector<Playhead> playheads() const;
    std::vector<Playhead> seenPlayheads;
    int seenPlace = 0, growing = 0;
    enum class Zone { nothing, range, move, trimStart, trimEnd, fadeIn, fadeOut, centre, gain, toMain, point, line, pin, joint, cross };

    struct Row
    {
        juce::String track, holder;     ///< holder: the playlist, or the track itself for MIDI
        bool active = true, audio = true;
        int y = 0, height = 0;
        nd::automation::Target target;  ///< automation lines only
        bool bus = false;
        bool fresh = false;             ///< the empty lane: its playlist comes with the first clip
        bool isLine() const             { return target.key.isNotEmpty(); }
    };
    struct Hit
    {
        Zone zone = Zone::nothing;
        juce::String clip;
        juce::String second;            ///< Zone::cross: the clip that begins there. "clip" is the one that ends
        int row = -1, pin = -1;
    };

    class TrackPanel;
    class LanePanel;
    class LinePanel;

    static constexpr int markerHeight = 18, laneHeight = 48, lineHeight = 60;

    Session& session;
    juce::Component panels;
    look::Button bars { "BARS", look::text, "Ruler with bars and beats. Any of the three can be on together; the counter shows the first of them" },
                 time { "TIME", look::text, "Ruler with minutes and seconds" }, samples { "SAMPLES", look::text, "Ruler with samples" };
    int rulerHeight() const                 { const int n = session.view.numRulers(); return markerHeight + (n < 2 ? 24 : 6 + n * 15); }
    look::Button addMarker { "ADD", look::lit, "Sets a marker at the playhead, also while playing. Double-click beside the flags sets one there" }, markerList { "v", look::text, "All markers: click one to go there" };
    juce::OwnedArray<TrackPanel> trackPanels;
    juce::OwnedArray<LanePanel> lanePanels;
    juce::OwnedArray<LinePanel> linePanels;
    std::vector<Row> rows;
    std::set<juce::String> openLanes;
    std::map<juce::String, juce::String> nextLane;       ///< by track: the playlist that its empty lane will be
    int scrollY = 0;
    static constexpr int barSize = 14;
    ZoomBar across { false }, down { true };
    std::map<juce::String, int> heldHeights;        ///< of the tracks, when the vertical bar was taken hold of
    int heldTotal = 1;
    struct { float zoomed = 0; juce::uint32 last = 0; } touchGrown;      ///< two fingers one above the other
    void setTracksTo (double factor);
    std::map<juce::String, double> exactHeights;        ///< while the wheel changes them
    void connectBars();
    void layoutBars();
    int totalHeight = 0;                    ///< of all rows
    int seenPicture = -1;

    Hit drag;
    bool jointAtEnd = false;                ///< Zone::joint: the clip meets the next one, not the one before
    juce::Point<float> dragStart;
    bool dragging = false, slipping = false, copying = false;
    std::set<juce::String> copied;
    juce::String dragGesture;               ///< a new point and its first drag are one undo step
    nd::Changes preview;
    nd::Document previewDocument;
    int lastPlayheadX = -1;
    bool wasCentred = false;                            ///< the song moves under the line
    juce::Component* topPanel = nullptr;

    // ---- the pencil: lines, the tempo curve, and single samples of a sound
    enum class Drawing { nothing, line, tempo, wave };
    Drawing drawing = Drawing::nothing;
    std::map<double, double> drawn;                     ///< beats, or the number of the sample, and the values
    juce::Point<float> drawnLast;
    juce::String drawnFile;
    int drawnChannel = 0;
    bool pencilDown (const juce::MouseEvent&);
    void pencilDrag (const juce::MouseEvent&);
    void pencilUp();
    /** What the mouse stands for: beats or samples, and the value there. */
    nd::draw::Dot pencilAt (juce::Point<float>) const;
    std::vector<nd::draw::Dot> drawnDots() const;
    /** The part of a clip where the sound is. */
    static juce::Rectangle<float> bodyOf (juce::Rectangle<float> bounds, const Row& r)      { return bounds.withTrimmedTop (r.active ? 15 : 2).withTrimmedBottom (2); }
    /** How many samples of its file one pixel of a clip stands for. */
    double samplesPerPixel (const nd::Entity& clip, double rate) const;
    /** Seconds of the file at a place in the window. */
    double sourceAt (const nd::Entity& clip, double x) const;
    void paintLiveWave (juce::Graphics&, const juce::String& track, juce::Rectangle<float>, juce::Colour);
    void paintLiveNotes (juce::Graphics&, const juce::String& track, juce::Rectangle<float>, juce::Colour);
    void chooseSpan (const juce::String& track, const nd::Entity& clip);
    void showLineMenu (const nd::automation::Target&, const juce::String& point);
    juce::String freshPoint;                ///< that the last click made
    void addMidiClip (const juce::String& track, double beat);
    void paintWave (juce::Graphics&, juce::Rectangle<int> area, const Wave&, int only, double from, double to, double gain);
    void paintSamples (juce::Graphics&, juce::Rectangle<int> area, const juce::String& file, int only, double from, double to, double gain);

    double rangeFrom = 0;                   ///< where a selection begins that is drawn now
    bool goesThere = false;                 ///< the line does, if this stays a click
    bool lineTaken = false;                 ///< ... which is exactly at the line or the pointer, also beside the grid
    double rangeStart()                     { return lineTaken ? rangeFrom : snap (rangeFrom); }
    double dragBeat = 0;                    ///< where the mouse went down in the song: the window may move under it while it plays
    bool freeHand = false;                  ///< with Ctrl held, nothing snaps
    double snap (double beat) const         { return freeHand ? juce::jmax (0.0, beat) : session.snap (beat); }

    /** Beside the panel at the top: the tempo curve. Only there while the panel is open. */
    look::Button clearTempo { "CLEAR", look::red, "Deletes the tempo curve. The song goes on at the tempo it begins with" };
    juce::String draggedTempo;
    double lowestTempo = 100, highestTempo = 140;       ///< at the lower and the upper edge
    juce::Rectangle<int> tempoArea() const;
    float yOfTempo (double bpm) const;
    juce::String tempoPointAt (juce::Point<float>) const;
    void fitTempo();
    void tempoDown (const juce::MouseEvent&);
    nd::Changes tempoDragged (const juce::MouseEvent&) const;
    void showTempoMenu (const juce::String& point);
    void paintTempo (juce::Graphics&);

    /** In the ruler: a new loop, one of its ends, or all of it. */
    enum class LoopPart { none, fresh, from, to, all };
    LoopPart loopPart = LoopPart::none;
    nd::Loop draggedLoop;
    LoopPart loopPartAt (juce::Point<float>) const;
    void dragLoop (const juce::MouseEvent&);
    /** The one below or above this height, if there is none at it. */
    int rowNear (float y) const;
    void selectRange (int firstRow, int lastRow, double beat1, double beat2);
    void selectClipsUpTo (const Hit&);
    nd::Changes moveSelected (const nd::Entity& dragged, double beats, float y);

    int top() const                         { return rulerHeight() + (topPanel != nullptr ? topPanel->getHeight() : 0); }
    void childBoundsChanged (juce::Component* c) override       { if (c == topPanel) layoutRows(); }
    juce::Rectangle<int> laneArea() const;
    double beatAt (double x) const;
    /** Where a moment of a clip is, in clip seconds. */
    double xOfTime (const nd::Entity& clip, double time) const;
    double exactX (double beat) const;
    float xOf (double beat) const;
    int rowAt (float y) const;
    const nd::Document& shown() const;
    juce::Rectangle<float> boundsOf (const nd::Entity& clip, const Row&) const;
    juce::Rectangle<float> toMainButton() const;
    /** "crosses": a crossfade is taken as one thing, not as the clips in it. */
    Hit hitTest (juce::Point<float>, bool crosses = true) const;
    nd::Changes changesFor (const juce::MouseEvent&);
    nd::Changes changesForOne (const juce::MouseEvent&);
    void dragTracks (const std::vector<juce::String>&, juce::Point<int>, bool drop);
    juce::Rectangle<int> dropLine;
    juce::String dropFolder, draggedMarker;
    float markerWidth (const juce::String& label) const;
    juce::String markerAt (juce::Point<float>) const;
    double zoomBack = 0, firstBack = 0;     ///< before the selection filled the window
    double zoomedTo = 0;
    void showMarkerMenu (const juce::String& id);

    /** The pins of a warped clip that can be moved: not the ones at its edges. */
    std::vector<juce::Point<float>> centresShown (const nd::Entity&, juce::Rectangle<float>) const;
    std::vector<std::pair<int, float>> pinsShown (const nd::Entity&, juce::Rectangle<float> bounds) const;
    void showClipMenu (const juce::String& clip, double beat);
    void paintRuler (juce::Graphics&);
    /** A clip is painted in two goes, "fill" and "inside". "turned": both, with the colours the other way round, for the part that is selected. */
    enum class Look { fill, inside, turned };
    void paintClip (juce::Graphics&, const nd::Entity&, const Row&, juce::Colour, Look);
    void paintGrid (juce::Graphics&, bool onClips);
    void paintBus (juce::Graphics&, const Row&, juce::Colour);
    void paintLine (juce::Graphics&, const Row&, juce::Colour);
    float dotSize (const std::vector<const nd::Entity*>&, const nd::Entity*, float usual) const;
    static float yOf (double value, const Row&);
    static double valueAt (float y, const Row&);
    void paintOthers (juce::Graphics&);
    void layoutRows();
    int heightOf (const juce::String& trackId) const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
};

/** 75.5 is "1:15.50" with two decimals. */
juce::String timeText (double seconds, int decimals);
/** With a space before each three digits. */
juce::String samplesText (juce::int64);
