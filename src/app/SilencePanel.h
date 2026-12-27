#pragma once
#include "Session.h"
#include "../core/Silence.h"

/** Over the tracks: cuts the silence out of audio clips. While it is open, the clips show what would go. */
class SilencePanel : public juce::Component, private juce::ChangeListener
{
public:
    SilencePanel (Session&, std::set<juce::String> clips);
    ~SilencePanel() override;

    /** It wants to go. */
    std::function<void()> onDone;
    std::function<void()> onPreview;

    /** What would stay of a clip, in seconds of its file. nullptr: it is not one of these, or its sound is still being read. */
    const std::vector<nd::edits::Span>* staysOf (const juce::String& clip) const;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    static constexpr int width = 330, height = 214;

private:
    struct Sound
    {
        std::vector<float> peaks;
        double from = 0, step = 0;
        juce::String made;                  ///< of which part of which file
        std::vector<nd::edits::Span> stays;
    };
    Session& session;
    std::set<juce::String> clips;
    std::map<juce::String, Sound> sounds;
    nd::silence::Settings settings;
    bool automatic = true;

    look::Button autoButton { "AUTO", look::orange, "Each clip gets a threshold of its own, between its noise and its music" };
    juce::Slider threshold, shortest, before, after;
    look::Button cut { "CUT", look::orange, "Cuts the dark places out. The pieces stay where they are, the files are not touched" }, cancel { "CANCEL", look::text };
    juce::String says;

    void listen();
    void work();
    void apply();
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
};
