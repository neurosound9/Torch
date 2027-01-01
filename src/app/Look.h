#pragma once
#include <juce_gui_extra/juce_gui_extra.h>

/** The look of the Neuro plugins. */
namespace look
{
using juce::Colour;

/** Matt graphite: the interface has no colours of its own, only the material of the song has. */
const Colour background { 0xff0d0d0d }, workspace { 0xff060606 }, panel { 0xff101010 }, panelDark { 0xff0d0d0d }, raised { 0xff242424 }, control { 0xff181818 },
             outline { 0xff292929 }, text { 0xffbdbdbd }, lit { 0xffd2d2d2 }, dim { 0xff929292 }, faint { 0xff686868 }, wave { 0xff101014 },
             red { 0xfff0483e };
/** What a light says, not what a button looks like: levels, connections. */
const Colour good { 0xff6fd66f }, warn { 0xfff5d342 };
/** Active controls are cut at the upper right. */
constexpr float cut = 6.0f, clipCut = 8.0f, corner = 0.0f;
juce::Path cutPath (juce::Rectangle<float>, float size = cut);

/** For the lines of a grid: these colours, a little lighter than everything else that has them. */
inline Colour gridLine (Colour c)       { return c.interpolatedWith (juce::Colours::white.withAlpha (c.getFloatAlpha()), 0.045f); }

/** The colours of tracks and markers, the same for everybody. See nd::anyColour. */
Colour track (int index);
/** The same colour, light enough to be read on a dark ground. */
Colour onDark (Colour);
/** Black or white: what can be read on this colour. */
Colour textOn (Colour);
/** A person's colour, from their name. */
Colour person (const juce::String& name);
/** Everybody in the session, the longest here first: no two get the same colour while there are enough. */
void setPeople (const juce::StringArray& names);

/** Latin letters in Space Grotesk, all others in the font of the system that TORCH had before. */
juce::Font font (float size, bool bold = true);
/** Values. */
juce::Font mono (float size);
/** The numbers of tracks. */
juce::Font thin (float size);
/** Small technical captions. */
juce::Font tech (float size);
void drawLogo (juce::Graphics&, juce::Rectangle<int>, float size, bool withMaker = false);    // "by NEUROSOUND" is in the About box only
/** The torch alone, cut out of straight lines. "glow": how much brighter it is, 0 to 1. With a "strength" up to 1 its flames rise and fall, as they are at this moment. */
void drawTorch (juce::Graphics&, juce::Rectangle<float>, float glow = 0, double seconds = 0, float strength = 0, bool burning = false);
/** A torch on a component whose flames move. */
class Fire : private juce::Timer
{
public:
    /** "where" it is drawn, to repaint no more than that. */
    Fire (juce::Component&, std::function<juce::Rectangle<int>()> where);
    void draw (juce::Graphics&, juce::Rectangle<float>) const;

private:
    juce::Component& on;
    const std::function<juce::Rectangle<int>()> area;
    void timerCallback() override;
};
void drawPanel (juce::Graphics&, juce::Rectangle<float>, Colour fill = panel, float corner = look::corner);

/** Where the inside of a window fits on the screen of this component, below its title bar. */
juce::Rectangle<int> roomFor (const juce::Component&);
/** Moves a window so that its title bar can be reached and as much of it as possible is visible. */
void keepOnScreen (juce::Component& window);

class Style : public juce::LookAndFeel_V4
{
public:
    Style();
    void drawRotarySlider (juce::Graphics&, int, int, int, int, float, float, float, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int, int, int, int, float, float, float, juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const Colour&, bool, bool) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool, bool) override;
    void drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics&, const juce::Path&, juce::Image&) override;
    void drawMenuBarBackground (juce::Graphics&, int, int, bool, juce::MenuBarComponent&) override {}
    void drawMenuBarItem (juce::Graphics&, int, int, int, const juce::String&, bool, bool, bool, juce::MenuBarComponent&) override;
    juce::Font getMenuBarFont (juce::MenuBarComponent&, int, const juce::String&) override      { return font (10.5f); }
    juce::Font getAlertWindowTitleFont() override        { return font (17); }
    juce::Font getAlertWindowMessageFont() override      { return font (14); }
    juce::Font getAlertWindowFont() override             { return font (13); }
    juce::Rectangle<int> getTooltipBounds (const juce::String&, juce::Point<int>, juce::Rectangle<int>) override;
    void drawTooltip (juce::Graphics&, const juce::String&, int, int) override;
    void drawLevelMeter (juce::Graphics&, int, int, float) override;
    void drawComboBox (juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    void drawTickBox (juce::Graphics&, juce::Component&, float, float, float, float, bool ticked, bool enabled, bool over, bool down) override;
    void drawPopupMenuBackground (juce::Graphics&, int, int) override;
    void fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int, int, int, int, bool, int, int, bool, bool) override;
    juce::Font getTextButtonFont (juce::TextButton&, int) override      { return font (11.0f); }
    juce::Font getPopupMenuFont() override                              { return font (13.0f, false); }
    juce::Font getComboBoxFont (juce::ComboBox&) override               { return font (12.0f); }
    juce::Font getLabelFont (juce::Label& l) override                   { return l.getFont(); }
    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
};

/** Text button that lights up when on, in the colour given. */
struct Button : juce::TextButton
{
    explicit Button (const juce::String& label = {}, Colour on = look::lit, const juce::String& tip = {});
    /** In onClick: whether it was the right mouse button. The global state has already let go of it by then. */
    bool rightClick = false;
    void clicked (const juce::ModifierKeys& m) override     { rightClick = m.isPopupMenu(); }
};

/** Transport buttons show a sign instead of words. */
enum class Sign { none, start, play, stop, record, loop, line };
juce::Path signPath (Sign, juce::Rectangle<float>);
struct SignButton : Button
{
    SignButton (Sign s, Colour on, const juce::String& tip, Colour whenOff = look::text) : Button ({}, on, tip), sign (s), off (whenOff) {}
    void paintButton (juce::Graphics&, bool over, bool down) override;
    const Sign sign;
    const Colour off;
};

/** What a record button says about how it records. */
struct RecordSign
{
    bool merge = false;         ///< two circles, one over the other
    bool punch = false;         ///< QuickPunch: a P
    int bars = 0;               ///< of the count-in, small in the corner
    char letter = 0;            ///< in the circle, while there is no P
    int beat = 0;               ///< while it counts: the beats that are left, instead of the circle
    bool multi = false;         ///< it counts for everybody: a small M in the other corner
    juce::String person;        ///< it only counts for this person: a line in their colour
    bool operator== (const RecordSign&) const = default;
};
/** "paper": what lies behind it. */
void paintRecordSign (juce::Graphics&, juce::Rectangle<float>, const RecordSign&, Colour ink, Colour paper);

/** A record button that shows its mode. */
struct RecordButton : SignButton
{
    RecordButton (const juce::String& tip = {}, Colour whenOff = look::red) : SignButton (Sign::record, look::red, tip, whenOff) {}
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void show (const RecordSign& s)     { if (! (s == mode)) { mode = s; repaint(); } }
    RecordSign mode;
};

/** The torch in the header: it invites. It burns while somebody else is there, and is grey and still otherwise. */
struct TorchButton : Button, private juce::Timer
{
    using Button::Button;
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void set (bool others)
    {
        if (std::exchange (bright, others) == others)
            return;
        repaint();
        if (others)     startTimerHz (30);
        else            stopTimer();
    }
    void timerCallback() override   { if (isShowing()) repaint(); }
    bool bright = false;
};

/** Folds something up, or down again. */
struct FoldArrow : Button
{
    using Button::Button;
    void paintButton (juce::Graphics&, bool over, bool down) override;
    bool folded = false;
};

/** The mouse where something can be drawn. Its point is the tip of the pencil. */
juce::MouseCursor pencilCursor();
/** The mouse where a crossfade can be pulled: one line falls, the other one rises. */
juce::MouseCursor crossfadeCursor();

/** A few choices next to each other, one of them lit. */
class Choice : public juce::Component
{
public:
    explicit Choice (const juce::StringArray& labels, const juce::String& tip = {});
    void set (int index);
    int get() const         { return selected; }
    std::function<void (int)> onChange, onRightClick;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::OwnedArray<Button> buttons;
    int selected = 0;
};

/** Buttons that slide out from behind another one, to the right, and back again. Whoever lays it out gives it getNowWidth()
    beside that button, and lays out again when onMove says so. */
class Drawer : public juce::Component, private juce::Timer
{
public:
    void add (juce::Component&, int width);
    void open (bool, bool atOnce = false);
    bool isOpen() const         { return wanted; }
    int getNowWidth() const;
    std::function<void()> onMove;
    void resized() override;

private:
    std::vector<std::pair<juce::Component*, int>> parts;
    int full = 0;
    bool wanted = false;
    double part = 0, last = 0;          ///< part: 0 closed, 1 open
    void timerCallback() override;
};

/** What this component says when the mouse is over it is found nowhere else, so it stays when the explanations are switched off. */
void tellsMore (juce::Component&, bool = true);

/** The explanations of the buttons. Somebody who knows them can switch them off. */
class Tips : public juce::TooltipWindow
{
public:
    using TooltipWindow::TooltipWindow;
    bool on = true;
    juce::String getTipFor (juce::Component&) override;
};

/** Knob with its name above and the value below. Double-click resets it. */
class LabelledKnob : public juce::Component
{
public:
    LabelledKnob (const juce::String& name, Colour, std::function<juce::String (double)> toText);
    juce::Slider slider;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    juce::String name;
    std::function<juce::String (double)> toText;
};
} // namespace look
