#pragma once
#include "Session.h"
#include "Remote.h"
#include "Slots.h"

/** The insert slots of a track. Click a name to open it, its dot to replace or remove it. The right button
    switches it on and off. Drag it to another place or another track, with Alt a copy. */
class InsertSlots : public juce::Component, public juce::SettableTooltipClient, public juce::DragAndDropTarget
{
public:
    InsertSlots (Session&, juce::String trackId);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

private:
    Session& session;
    const juce::String trackId;
    bool done = false;                  ///< the button that is held has had its effect
    int drop = -1;
    void open (const juce::String& id, juce::Rectangle<int> area);
    void showPlugins (juce::Rectangle<int> area);
    juce::PopupMenu pluginMenu (juce::Rectangle<int> area, const juce::String& instead);
    void showInsertMenu (const juce::String& id, juce::Rectangle<int> area);
    void addInsertItems (juce::PopupMenu&, const juce::String& id, juce::Rectangle<int> area);
};

/** On a track with a plugin that is not on this computer: gets the finished sound from somebody who has it.
    Invisible on every other track. */
class SyncButton : public look::Button
{
public:
    SyncButton (Session&, juce::String trackId);
    void refresh();

private:
    Session& session;
    const juce::String trackId;
};

/** Turns the phase of a track over. The sign is drawn, as not every font has it. */
class PhaseButton : public look::Button
{
public:
    PhaseButton() : look::Button ({}, look::lit, "Turns the phase of this track over, for everybody") {}
    void paintButton (juce::Graphics&, bool over, bool down) override;
};

/** Volume or pan control bound to a track. The same class serves both windows, so they always agree. */
class TrackSlider : public juce::Slider, private juce::Timer
{
public:
    TrackSlider (Session&, juce::String trackId, const char* property, SliderStyle);
    void refresh();
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    Session& session;
    const juce::String trackId;
    const char* const property;
    juce::String gesture;
    bool pulling = false;
    double place = 0;                   ///< 0 to 1, finer than the values that are sent
    juce::Point<float> last;
    bool pan_() const                               { return juce::String (property) == "pan"; }
    nd::automation::Target target() const           { return { trackId, property }; }
    void timerCallback() override;
};

/** How loud a track is. The highest level of the last half second stays as a line. The light at the top stays on after
    something was too loud, until it is clicked; with Alt all of them go out. */
class TrackMeter : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    TrackMeter (Session&, juce::String trackId);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    /** 0 to 1: how far up a level is shown, in dBFS. 0 dBFS is the top, as on the scale of IEC 60268-18. */
    static double placeOf (double db);
    /** Where a level is inside of it. The light for what was too loud has its own place above. */
    float yOf (double db) const                 { return light + (float) (1 - placeOf (db)) * ((float) getHeight() - light); }

    /** Notes have a narrow one of their own beside the sound, so it is wider there. */
    int widthFor (int usual) const              { return hasNotes() && hasSound() ? usual + 5 : usual; }

private:
    Session& session;
    const juce::String trackId;
    float note = 0;
    bool hasNotes() const;
    bool hasSound() const;
    float shown = -60, peak = -60, rms = -60;
    double peakAt = 0;
    bool clipped = false, withPeak = true, withRms = true;
    static constexpr float light = 6;
    void timerCallback() override;
};

juce::String volumeText (double db);
juce::String panText (double pan);

/** The menu that shows and hides the automation lines of a track. */
void showAutomationMenu (Session&, const juce::String& trackId, juce::Component& button);

class MapOverlay;

/** The Mix window: a strip for every track. */
class Mixer : public juce::Component, public juce::DragAndDropContainer, private juce::ChangeListener
{
public:
    explicit Mixer (Session&);
    /** How high the window should be for what is shown. */
    static int heightFor (const ViewState&);
    /** And how high at least, so that all of it can be seen. */
    static int lowestFor (const ViewState&);
    /** What has to be added to both where a strip has more than ten effects or sends: it grows upwards. */
    static int extraFor (const Session&);
    /** At the bottom of the Edit window, or in a window of its own. */
    void setDocked (bool);
    bool isDocked() const               { return docked; }

    /** The row at the top is a handle: pulled out of the Edit window, and carried around. In screen coordinates;
        "grip" is where in the mixer it is held. */
    std::function<void (juce::Point<int> mouse, juce::Point<int> grip)> onPull;
    std::function<void (juce::Point<int> mouse)> onDrop;
    /** The upper edge, dragged up by this much since the last call. */
    std::function<void (int)> onStretch;
    std::function<void()> onDock, onClose;

    /** What a point here stands for, and where that is on another screen, if it can be seen there. */
    juce::var placeOf (juce::Point<float>) const;
    std::optional<juce::Point<float>> pointFor (const juce::var&) const;

    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    ~Mixer() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Strip;
    Session& session;
    /** Where there is too little room even for short faders, one can scroll. The master goes along. */
    struct View : juce::Viewport
    {
        View()                  { setScrollOnDragMode (ScrollOnDragMode::never); }        // on a touch screen with two fingers: with one the strips are used
        std::function<void()> onScroll;
        void visibleAreaChanged (const juce::Rectangle<int>&) override      { if (onScroll != nullptr) onScroll(); }
    };
    View viewport;
    juce::Component masterPlace, masterContent;
    juce::Component content;
    juce::OwnedArray<Strip> strips;
    std::unique_ptr<Strip> master;
    look::Button view { "VIEW", look::text, "What the strips show here in the mixer, and which tracks" };
    look::Button dock { "WINDOW", look::text }, close { "X", look::text, "Closes the mixer. Key: Ctrl+=" };
    static constexpr int topHeight = 28;
    bool docked = false;
    enum class Held { nothing, edge, row } held = Held::nothing;
    bool pulled = false;
    juce::Point<int> grip;
    int lastY = 0;
    std::unique_ptr<MapOverlay> map;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void refresh();
    int seenPicture = -1, seenPlace = 0;
    bool placing = false;               ///< it is not a hand that scrolls
    void tellPlace();
};
