#pragma once
#include "Session.h"

/** Slides out above the tracks and moves them down: sounds, loudness, metre and divisions. As wide as the panels of the tracks. */
class ClickPanel : public juce::Component, private juce::ChangeListener
{
public:
    explicit ClickPanel (Session&);
    ~ClickPanel() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    /** What it needs at this width: everything in one column, or in two beside each other. */
    int heightFor (int width);

private:
    /** The beats of a bar. Click one: accent, beat, silent. */
    class Pattern : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
    {
    public:
        explicit Pattern (Session&);
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;

    private:
        Session& session;
        int lit = -1;
        int count() const;
        double beatLength() const;
        void timerCallback() override;
    };

    Session& session;
    look::Button on { "CLICK ON", look::green, "Switches the click on, only for you. Key: K" };
    juce::OwnedArray<look::Button> sounds;
    look::Button add { "+ OWN SOUND", look::orange, "Use a sound file as the click" };
    juce::Label accentName;
    look::Button accentSound { "SAME", look::text, "The sound of the first beat" };
    look::LabelledKnob volume, accent, beat, between;
    look::Choice whose { { "SONG", "OWN" }, "Song: the metre of the project, the same for everybody. Own: only your click counts differently" };
    look::Button fewer { "-" }, more { "+" };
    look::Choice unit { { "/2", "/4", "/8", "/16" }, "What one beat of the metre is" };
    look::Choice division { { "1", "1/2", "1/3", "1/4", "1/6" }, "Clicks between the beats: halves, triplets, quarters, sextuplets" };
    look::Choice countIn { { "OFF", "1 BAR", "2 BARS" }, "The click counts before a recording starts, only for you. Also with a right click on the record button" };
    Pattern pattern;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> soundTitle, metreTitle, divisionTitle, countTitle, beatsText;
    int layOut (int width);
    juce::StringArray ownSounds() const;
    void change (std::function<void (nd::ClickSettings&)>);
    void setMetre (int beats, int unit);
    void chooseSound (bool forAccent);
    void showAccentMenu();
    void rebuildSounds();
    void changeListenerCallback (juce::ChangeBroadcaster*) override     { refresh(); }
    void refresh();
};
