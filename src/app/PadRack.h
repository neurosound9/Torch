#pragma once
#include "Mixer.h"
#include "TrackTools.h"
#include "PadEditor.h"
#include "PadBrowser.h"
#include "Listen.h"

/** Rack: sixteen pads at a time, with sounds dropped on them, beside them everything about the chosen one, below them its sound, and
    on the left presets and sounds to choose from. */
class PadRack : public juce::Component, public juce::DragAndDropContainer, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget, private juce::ChangeListener, private juce::Timer
{
public:
    PadRack (Session&, juce::String rackId);
    ~PadRack() override;
    const juce::String& getRack() const         { return rackId; }
    static constexpr juce::Point<int> smallest { 1000, 640 };
    /** A clip from the main window hangs on the mouse here. "drop": it is let go. false: there is no place for it. */
    bool carryClip (juce::Point<int> screen, const juce::String& clip, bool drop);

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void fileDragMove (const juce::StringArray&, int x, int y) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int x, int y) override;
    bool isInterestedInDragSource (const SourceDetails&) override;
    void itemDragMove (const SourceDetails&) override;
    void itemDragExit (const SourceDetails&) override;
    void itemDropped (const SourceDetails&) override;

private:
    class Detail;
    class Empty;
    class Layers;
    Session& session;
    const juce::String rackId;
    bool loading = false;                   ///< a preset is on its way
    juce::String firstBefore;
    int first = 36;                         ///< the note at the bottom left
    int chosen = 36;
    std::set<int> picked { 36 };            ///< all that are chosen, this one among them
    juce::String layerPad;
    int layersBefore = 0;
    int layer = 0;                          ///< of the chosen pad, whose sound is shown
    bool repeating = false;                 ///< it was pressed at its button REP
    int held = -1;                          ///< the note that sounds while the mouse is down
    int linking = -1, unpick = -1;          ///< pressed with Ctrl: perhaps it is pulled onto another one, perhaps it only leaves the choice
    int carried = -1, over = -1;            ///< a pad on its way to another place, and the place under the mouse
    std::map<int, double> lit;              ///< when a pad was played last
    std::unique_ptr<Detail> detail;
    std::unique_ptr<Empty> empty;           ///< what a place without a pad has
    std::unique_ptr<Layers> layers;
    look::Button step { {}, look::text, "How fast the button REP of a pad repeats it" };
    Listen listen;
    PadEditor editor;
    PadBrowser browser;
    std::unique_ptr<juce::FileChooser> chooser;

    int padWidth() const;
    int padHeight() const;
    int topHeight() const;
    juce::Rectangle<int> overviewArea() const;
    juce::Rectangle<int> padArea (int note) const;
    juce::Rectangle<int> muteArea (int note) const;
    juce::Rectangle<int> soloArea (int note) const;
    juce::Rectangle<int> repeatArea (int note) const;
    int noteAt (juce::Point<int>) const;
    /** The pads that a command for this one is about: all picked ones, if it is among them. */
    std::vector<juce::String> meant (int note) const;
    juce::String layerId() const;
    void showFrom (int note);
    void choose (int note);
    void play (int note, bool on, int velocity = 100, bool again = false);
    double repeatStep() const;
    void showSteps();
    void remove (int note);
    void showMenu (int note);
    void addChokeTo (juce::PopupMenu&, std::vector<juce::String> pads, int now);
    enum class How { pads, layer, more };   ///< each on a pad, in place of the layer that is shown, or as more layers
    void load (int note, How = How::pads);
    void addSounds (const juce::Array<juce::File>&, int note, How = How::pads);
    void nextSound (int direction);
    /** Sounds onto the pads, a preset in place of all of them. */
    void drop (const juce::Array<juce::File>&, int note, How);
    How howAt (juce::Point<int>) const;
    int targetAt (juce::Point<int>) const;
    void savePreset();
    void loadPreset (const juce::File&);
    juce::Rectangle<int> detailArea() const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
};
