#pragma once
#include "Mixer.h"
#include "TrackTools.h"
#include "PadEditor.h"
#include "PadBrowser.h"
#include "Listen.h"

/** NeuroRack: sixteen pads at a time, with sounds dropped on them, beside them everything about the chosen one, below them its sound, and
    on the left presets and sounds to choose from. */
class PadRack : public juce::Component, public juce::DragAndDropContainer, public juce::DragAndDropTarget, public juce::FileDragAndDropTarget, private juce::ChangeListener, private juce::Timer
{
public:
    PadRack (Session&, juce::String rackId);
    ~PadRack() override;
    const juce::String& getRack() const         { return rackId; }

    void paint (juce::Graphics&) override;
    void resized() override;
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
    Session& session;
    const juce::String rackId;
    bool loading = false;                   ///< a preset is on its way
    juce::String firstBefore;
    int first = 36;                         ///< the note at the bottom left
    int chosen = 36;
    int held = -1;                          ///< the note that sounds while the mouse is down
    int carried = -1, over = -1;            ///< a pad on its way to another place, and the place under the mouse
    std::map<int, double> lit;              ///< when a pad was played last
    std::unique_ptr<Detail> detail;
    std::unique_ptr<Empty> empty;           ///< what a place without a pad has
    Listen listen;
    PadEditor editor;
    PadBrowser browser;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> overviewArea() const;
    juce::Rectangle<int> padArea (int note) const;
    juce::Rectangle<int> muteArea (int note) const;
    juce::Rectangle<int> soloArea (int note) const;
    int noteAt (juce::Point<int>) const;
    void showFrom (int note);
    void choose (int note);
    void play (int note, bool on);
    void showMenu (int note);
    void load (int note);
    void addSounds (const juce::Array<juce::File>&, int note);
    /** Sounds onto the pads, a preset in place of all of them. */
    void drop (const juce::Array<juce::File>&, int note);
    int targetAt (juce::Point<int>) const;
    void savePreset();
    void loadPreset (const juce::File&);
    juce::Rectangle<int> detailArea() const;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
};
