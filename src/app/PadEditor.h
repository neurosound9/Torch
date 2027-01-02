#pragma once
#include "Session.h"
#include "../core/Pads.h"

/** The sound of a pad, large: what part of it is played, down to the single sample, and the place where it is cut into pieces for more pads. */
class PadEditor : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit PadEditor (Session&);
    ~PadEditor() override;

    /** The layer that plays it, the insert itself or one of the others, and the insert. Without them, "nothing" stands there. */
    void show (const juce::String& layer, const juce::String& insert, int number, const juce::String& nothing);
    enum Way { byAttacks, byBeats, equally };
    void slice (Way);
    bool isSlicing() const          { return slicing; }
    bool canSlice() const           { return length > 0; }

    std::function<void()> onLoad;                                               ///< a click where there is no sound
    std::function<void (double from, double seconds)> onListen;                 ///< a click on the sound
    /** The pieces, each from 0 to 1 of the file. */
    /** "bpm": the tempo of the sound if a clip with its rhythm is wanted, else 0. */
    std::function<void (const std::vector<std::pair<double, double>>&, double bpm)> onSlice;
    double soundSeconds() const     { return (double) length / rate; }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float) override;

private:
    Session& session;
    juce::String insert, pad, file, nothing, gesture;      ///< "insert": the layer, "pad": the insert that holds them all
    int number = 0;                             ///< of the layer
    double playing = -1;                        ///< where it sounds now, in samples
    juce::int64 length = 0;
    double rate = 44100;
    double from = 0, to = 1;                    ///< what is seen, in samples, and with tempo markers in samples of the stretched sound
    /** Where the sound lies when its parts are stretched: samples, and the place of each. In between it runs evenly. */
    using Lay = std::vector<std::pair<double, double>>;
    Lay lay;
    double reference = 0;                       ///< the tempo at which a sample is as wide as without markers
    std::vector<double> wanted;                 ///< markers that wait until the tempo of the sound is known
    enum class Hold { none, start, end, range, border, overview, attack, decay, fade, mark, move } hold = Hold::none;
    Hold point = Hold::none;                    ///< of the envelope, under the mouse
    Hold pointAt (juce::Point<float>) const;
    /** The lower half of the part, if it is not the whole sound. */
    bool canMoveFrom (juce::Point<float>) const;
    int border = -1;
    int mark = -1;                              ///< of the tempo, under the mouse or in the hand
    double grabbed = 0;
    bool moved = false, waiting = false, extends = false;       ///< "extends": with Shift the part grows from its other edge
    std::pair<double, double> before;           ///< the part when it was taken in the hand

    bool slicing = false;
    int bpmFound = 0;
    std::vector<juce::int64> borders;           ///< between the pieces
    std::shared_ptr<std::atomic<int>> order = std::make_shared<std::atomic<int>> (0);       ///< the search that counts
    juce::ThreadPool searching { juce::ThreadPoolOptions().withThreadName ("TORCH slices").withNumberOfThreads (1) };
    bool searchesNow = false;

    look::Button in { "+", look::text, "Closer. The wheel does it too, at the mouse" }, out { "-", look::text, "Further away" },
                 part { "PART", look::text, "Shows the part that is played" }, whole { "ALL", look::text, "Shows the whole sound" };
    look::Choice way { { "ATTACKS", "BEATS", "EQUAL" }, "How it is cut. Borders can be moved, and a double-click adds or removes one" };
    juce::Slider amount { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    look::Button beats { {}, look::text, "How long the pieces are" };
    juce::Label bpm;
    look::Button onto { "ONTO THE PADS", look::lit, "The first piece stays here, the others go onto the next free pads" }, cancel { "CANCEL", look::text, "Leaves everything as it is" };
    look::Button clip { "CLIP", look::lit, "Also makes a MIDI clip on the Rack track that plays the pieces in the rhythm of the sound, at the playhead" };
    look::Button reverse { "REVERSE", look::lit, "Backwards" }, warp { "WARP", look::lit, "It follows the tempo of the song and keeps its pitch. A double-click on the wave sets a marker: pull it to the beat, and the sound is stretched on both sides, as in Edit" };
    double beatLength = 1;
    int pieces = 8;
    double sensitivity = 0.5;

    juce::Rectangle<int> overviewArea() const, waveArea() const;
    /** A knob of this layer, or of the whole pad, as what it means. */
    double valueOf (int knob) const;
    void setValue (int knob, double value);
    bool isWarped() const;
    std::vector<nd::pads::TempoMark> marks() const;
    /** The marks as they are shown: the tempo that the sound begins with is the first, and it stays there. 0: not known. */
    std::vector<nd::pads::TempoMark> tempi() const;
    void setMarks (std::vector<nd::pads::TempoMark>);
    bool canMark() const;
    double tempoAt (double sample) const;
    /** In tempi(). */
    int markAt (juce::Point<float>) const;
    juce::Rectangle<float> signOf (const nd::pads::TempoMark&) const;
    void addMark (double sample);
    /** The same, and WARP goes on if it was off. */
    void wantMark (double sample);
    /** The sound at this marker goes to another place, and what lies on both sides is stretched. */
    void dragMark (int, double place);
    /** Lines like those of Edit: where the first is, and how far apart they are. */
    std::pair<double, double> beatLines() const;
    double tempoOfSong() const;
    void deleteMark (int);
    void showMarkMenu (int);
    void setMarkTempo (int, double bpm);
    void findMarkTempo (int);
    /** What goes by the tempo of this mark, in samples. */
    std::pair<double, double> reach (int) const;
    /** The stretches of the played part that go at one speed, in the order in which they are heard: how many samples, and how many of them pass in a second. */
    std::vector<std::pair<double, double>> speeds() const;
    double secondsTo (double samples) const;            ///< from where it begins to play
    double samplesTo (double seconds) const;
    struct Shape { juce::Point<float> begin, top, sustain, fade, end; };
    /** The envelope over the wave. */
    Shape shape() const;
    double nearZero (double sample) const;
    void findLoopTempo();
    /** The same tempo counted twice as fast or half as fast, whatever is nearest to the song. */
    double nearSong (double bpm) const;
    void setUpSwitches();
    std::pair<double, double> played() const;                   ///< in samples
    void setPlayed (double from, double to);
    void see (double from, double to);
    void zoom (double factor, double around);
    Lay layNow() const;
    /** After the markers changed. What is seen stays in its place. */
    void layOut();
    double placeOf (double sample) const;
    double sampleOf (double place) const;
    double placeAt (double x) const;
    double placesInAll() const;
    double sampleAt (double x) const;
    float xOf (double sample) const;
    int borderAt (float x) const;
    void setUpBar();
    void search();
    void stopSlicing();
    void paintWave (juce::Graphics&, juce::Rectangle<int>, double from, double to, const std::function<juce::Colour (double)>&);
    void timerCallback() override;
};
