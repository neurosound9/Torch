#include "Look.h"
#include "../core/Document.h"
#include <TorchFonts.h>

namespace look
{
using namespace juce;

Colour track (int i)
{
    if (i >= nd::anyColour)
        return Colour ((uint32) (i - nd::anyColour)).withAlpha (1.0f);
    // the six of older projects, by the nearest one of the palette: red, yellow, cyan, green, blue, orange
    constexpr int nearest[] { 7, 11, 3, 1, 4, 9 };
    return Colour ((uint32) nd::trackPalette[nearest[jmax (0, i) % 6]]).withAlpha (1.0f);
}

Path cutPath (Rectangle<float> r, float size)
{
    size = jmin (size, r.getWidth() / 2, r.getHeight() / 2);
    Path p;
    p.startNewSubPath (r.getTopLeft());
    p.lineTo (r.getRight() - size, r.getY());
    p.lineTo (r.getRight(), r.getY() + size);
    p.lineTo (r.getBottomRight());
    p.lineTo (r.getBottomLeft());
    p.closeSubPath();
    return p;
}

Colour onDark (Colour c)
{
    const auto light = c.getPerceivedBrightness();
    constexpr float enough = 0.62f;
    return light >= enough ? c : c.interpolatedWith (Colours::white, jlimit (0.0f, 1.0f, (enough - light) / (1.0f - light)));
}

static std::map<String, int>& peopleHere()     { static std::map<String, int> m; return m; }

/** Cursors: colours of the palette that are far from each other. */
constexpr int peopleColours[] { 3, 9, 1, 7, 5, 11, 6, 4, 0, 8, 2, 10 };
constexpr int numPeople = (int) std::size (peopleColours);

static int usualColour (const String& name)
{
    int sum = 0;
    for (auto c : name.toStdString())
        sum += (unsigned char) c;
    return sum % numPeople;
}

Colour person (const String& name)
{
    const auto here = peopleHere().find (name);
    return Colour ((uint32) nd::trackPalette[peopleColours[here != peopleHere().end() ? here->second : usualColour (name)]]).withAlpha (1.0f);
}

void setPeople (const StringArray& names)
{
    auto& all = peopleHere();
    all.clear();
    std::set<int> taken;
    for (auto& name : names)
    {
        if (all.count (name) != 0)
            continue;
        auto c = usualColour (name);
        for (int i = 0; i < numPeople && taken.count (c) != 0; ++i)
            c = (c + 1) % numPeople;
        taken.insert (c);
        all[name] = c;
    }
}

namespace
{
#if JUCE_LINUX
constexpr auto otherLetters = "DejaVu Sans";
#else
constexpr auto otherLetters = "Verdana";
#endif

juce::Font made (const Typeface::Ptr& face, float size)
{
    return juce::Font (FontOptions (face).withHeight (size).withFallbacks ({ otherLetters }));
}
}

juce::Font font (float size, bool)
{
    static const auto face = Typeface::createSystemTypefaceFor (TorchFonts::SpaceGroteskMedium_ttf, TorchFonts::SpaceGroteskMedium_ttfSize);
    return made (face, size * 1.12f);           // its letters are smaller than those of other fonts
}

juce::Font mono (float size)
{
    static const auto face = Typeface::createSystemTypefaceFor (TorchFonts::GeistMonoRegular_ttf, TorchFonts::GeistMonoRegular_ttfSize);
    return made (face, size * 1.1f);
}

juce::Font thin (float size)
{
    static const auto face = Typeface::createSystemTypefaceFor (TorchFonts::GeistMonoLight_ttf, TorchFonts::GeistMonoLight_ttfSize);
    return made (face, size * 1.1f);
}

juce::Font tech (float size)
{
    static const auto face = Typeface::createSystemTypefaceFor (TorchFonts::IBMPlexMonoRegular_ttf, TorchFonts::IBMPlexMonoRegular_ttfSize);
    return made (face, size * 1.1f);
}

namespace
{
/** Points "x,y x,y ..." as a closed shape. */
void addPolygon (Path& p, const String& points)
{
    bool first = true;
    for (auto& pair : StringArray::fromTokens (points, " ", ""))
    {
        const Point<float> at (pair.upToFirstOccurrenceOf (",", false, false).getFloatValue(), pair.fromFirstOccurrenceOf (",", false, false).getFloatValue());
        if (std::exchange (first, false))   p.startNewSubPath (at);
        else                                p.lineTo (at);
    }
    p.closeSubPath();
}

/** The letters of the logo, cut out of modules 8 wide and 10 high. They are nowhere else. */
Path lettering (const char* word, float gap)
{
    static const std::map<char, std::vector<const char*>> letters
    {
        { 'T', { "0,0 6.6,0 8,1.4 8,2 0,2", "3,2.7 5,2.7 5,10 3,10" } },
        { 'O', { "0,4.65 0,0 6,0 8,2 8,4.65 6,4.65 6,2.8 5.2,2 2,2 2,4.65", "0,5.35 2,5.35 2,7.2 2.8,8 6,8 6,5.35 8,5.35 8,10 2,10 0,8" } },
        { 'R', { "0,2.7 2,2.7 2,10 0,10", "0,0 6,0 8,2 8,4.6 6.4,6.2 2.7,6.2 2.7,4.2 5.3,4.2 6,3.5 6,2.8 5.2,2 0,2", "4.6,6.9 7,6.9 8,7.9 8,10 6,10 6,8.3" } },
        { 'C', { "0,0 6,0 8,2 8,3.2 6,3.2 6,2.8 5.2,2 2,2 2,7.2 2.8,8 8,8 8,10 2,10 0,8" } },
        { 'H', { "0,0 2,0 2,10 0,10", "6,0 6.6,0 8,1.4 8,10 6,10 6,6 2.7,6 2.7,4 6,4" } },
        { 'N', { "0,0 2,0 2,10 0,10", "2.7,0 6,0 8,2 8,10 6,10 6,2.8 5.2,2 2.7,2" } },
        { 'E', { "0,0 6.6,0 8,1.4 8,2 2,2 2,7.2 2.8,8 8,8 8,10 2,10 0,8", "2.7,4 6.6,4 6.6,6 2.7,6" } },
        { 'U', { "0,0 2,0 2,7.2 2.8,8 5.3,8 5.3,10 2,10 0,8", "6,0 6.6,0 8,1.4 8,10 6,10" } },
        { 'S', { "0,0 6.6,0 8,1.4 8,2 2,2 2,4 6,4 8,6 8,10 0,10 0,8 6,8 6,6.8 5.2,6 2,6 0,4" } },
        { 'D', { "0,0 2,0 2,10 0,10", "2.7,0 6,0 8,2 8,8 6,10 2.7,10 2.7,8 5.2,8 6,7.2 6,2.8 5.2,2 2.7,2" } },
    };
    Path all;
    for (int i = 0; word[i] != 0; ++i)
        for (auto* part : letters.at (word[i]))
        {
            Path p;
            addPolygon (p, part);
            all.addPath (p, AffineTransform::translation ((float) i * (8 + gap), 0));
        }
    return all;
}
}

void drawLogo (Graphics& g, Rectangle<int> r, float size, bool withMaker)
{
    static const auto name = lettering ("TORCH", 1.9f), maker = lettering ("NEUROSOUND", 2.1f);
    const auto small = jmax (5.4f, size * 0.32f), between = jmax (6.0f, size * 0.38f);
    const auto x = (float) r.getX(), y = r.toFloat().getCentreY() - (withMaker ? size + between + small : size) / 2;
    g.setColour (lit);
    g.fillPath (name, AffineTransform::scale (size / 10).translated (x, y));
    if (! withMaker)
        return;
    const auto line = y + size + between;
    const auto by = tech (small * 1.45f);
    const auto width = GlyphArrangement::getStringWidth (by, "by") + small * 0.8f;
    g.setColour (dim);
    g.setFont (by);
    g.drawText ("by", Rectangle<float> (x, line - small, width, small * 3), Justification::centredLeft, false);
    g.fillPath (maker, AffineTransform::scale (small / 10).translated (x + width, line));
}

Colour textOn (Colour c)        { return c.getPerceivedBrightness() > 0.42f ? background : text; }

void drawTorch (Graphics& g, Rectangle<float> r, float glow, double seconds, float strength, bool burning)
{
    // on a field 24 wide and 40 high; every edge stays at 45 or 90 degrees while the tips rise and fall
    const auto turn = [&] (double times, double shift) { return (float) std::sin (MathConstants<double>::twoPi * (times * seconds / 2.4 + shift)); };
    const auto tip = [&] (int times, double shift, float height) { return strength * height * (0.62f * turn (times, shift) + 0.38f * turn (times + 1, shift * 2.7)); };
    const auto a = tip (2, 0, 1.7f), b = tip (3, 0.33, 1.3f), c = tip (2, 0.61, 1.5f), seam = 6 + tip (1, 0.1, 1.4f);
    const auto shape = [] (std::initializer_list<Point<float>> points)
    {
        Path p;
        p.startNewSubPath (*points.begin());
        for (auto i = points.begin() + 1; i != points.end(); ++i)
            p.lineTo (*i);
        p.closeSubPath();
        return p;
    };
    const auto fit = RectanglePlacement (RectanglePlacement::centred).getTransformToFit ({ 0, 0, 24, 40 }, r);
    // grey while it is out, and the holder always
    const auto holder = lit.brighter (0.35f * glow);
    const auto bright = burning ? Colour (0xffffb03b).brighter (0.2f * glow) : holder, shaded = burning ? Colour (0xfff0603a).brighter (0.2f * glow) : dim.brighter (0.35f * glow);
    g.setColour (shaded);
    g.fillPath (shape ({ { 9, -a }, { 16, 7 - a }, { 16, 11 }, { 13.5f, 13.5f }, { 10, 13.5f }, { 7.5f, 16 }, { 7.5f, 20 }, { 10, 22.5f }, { 13, 22.5f }, { jmax (6.0f, seam), 27 }, { 6, 27 }, { 2, 23 }, { 2, 14 }, { 9, 7 } }), fit);
    g.setColour (bright);
    g.fillPath (shape ({ { 15.5f, 6.5f - b }, { 18.5f, 9.5f - b }, { 18.5f, 11.5f }, { 20, 10 }, { 20, 8 - c }, { 23, 11 - c }, { 23, 23 }, { 17, 29 }, { 8, 29 }, { 6, 27 }, { jmax (6.0f, seam), 27 },
                         { 13, 22.5f }, { 14, 22.5f }, { 16.5f, 20 }, { 16.5f, 16 }, { 14, 13.5f }, { 13.5f, 13.5f }, { 15.5f, 11.5f } }), fit);
    g.setColour (holder);
    g.fillPath (shape ({ { 4, 31 }, { 20, 31 }, { 18.5f, 34 }, { 5.5f, 34 } }), fit);
    g.fillPath (shape ({ { 7.5f, 35.5f }, { 16.5f, 35.5f }, { 15, 40 }, { 9, 40 } }), fit);
    if (strength <= 0)
        return;
    for (auto& [x, shift, light] : { std::tuple (5.0f, 0.0, false), std::tuple (19.5f, 0.45, true), std::tuple (12.5f, 0.7, false) })
    {
        // sparks rise and go out
        const auto life = (float) std::fmod (seconds / 2.4 + shift, 1.0);
        const auto y = 7 - life * 13, size = 0.9f * (1 - life) * jmin (1.0f, life * 6) * strength;
        g.setColour (light ? bright : shaded);
        g.fillPath (shape ({ { x, y - size }, { x + size, y }, { x, y + size }, { x - size, y } }), fit);
    }
}

Fire::Fire (Component& c, std::function<Rectangle<int>()> where) : on (c), area (std::move (where))     { startTimerHz (30); }

void Fire::timerCallback()
{
    if (on.isShowing())
        on.repaint (area());
}

void Fire::draw (Graphics& g, Rectangle<float> r) const
{
    drawTorch (g, r, 0, Time::getMillisecondCounterHiRes() / 1000, 1, true);
}

void TorchButton::paintButton (Graphics& g, bool over, bool down)
{
    drawTorch (g, getLocalBounds().toFloat().reduced (down ? 1.5f : 0.5f), over ? 1.0f : 0.0f, bright ? Time::getMillisecondCounterHiRes() / 1000 : 0.0, bright ? 1.0f : 0.0f, bright);
}

void FoldArrow::paintButton (Graphics& g, bool over, bool)
{
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (9, 5);
    Path p;
    p.startNewSubPath (r.getX(), folded ? r.getY() : r.getBottom());
    p.lineTo (r.getCentreX(), folded ? r.getBottom() : r.getY());
    p.lineTo (r.getRight(), folded ? r.getY() : r.getBottom());
    g.setColour (over ? lit : dim);
    g.strokePath (p, PathStrokeType (1.5f));
}

Rectangle<int> roomFor (const Component& c)
{
    const auto& displays = Desktop::getInstance().getDisplays();
    const auto* display = c.getScreenBounds().isEmpty() ? displays.getPrimaryDisplay() : displays.getDisplayForRect (c.getScreenBounds());
    const auto area = display != nullptr ? display->userArea : Rectangle<int> (0, 0, 1280, 720);
    return area.withTrimmedTop (32).withTrimmedBottom (8).reduced (8, 0);
}

void keepOnScreen (Component& window)
{
    const auto room = roomFor (window);
    window.setTopLeftPosition (jmax (room.getX(), jmin (window.getX(), room.getRight() - window.getWidth())),
                               jmax (room.getY(), jmin (window.getY(), room.getBottom() - window.getHeight())));
}

void drawPanel (Graphics& g, Rectangle<float> r, Colour fill, float corner)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r, corner);
    g.setColour (outline);
    g.drawRoundedRectangle (r.reduced (0.5f), corner, 1.0f);
}

Style::Style()
{
    setDefaultSansSerifTypeface (font (12).getTypefacePtr());        // for whatever JUCE itself writes
    setColour (ResizableWindow::backgroundColourId, background);
    setColour (DocumentWindow::textColourId, text);
    setColour (Label::textColourId, text);
    setColour (TextEditor::backgroundColourId, control);
    setColour (TextEditor::textColourId, text);
    setColour (TextEditor::outlineColourId, outline);
    setColour (TextEditor::focusedOutlineColourId, dim);
    setColour (TextEditor::highlightColourId, lit.withAlpha (0.25f));
    setColour (TextEditor::highlightedTextColourId, text);
    setColour (CaretComponent::caretColourId, lit);
    setColour (PopupMenu::backgroundColourId, raised);
    setColour (PopupMenu::textColourId, text);
    setColour (PopupMenu::headerTextColourId, dim);
    setColour (PopupMenu::highlightedBackgroundColourId, lit);
    setColour (PopupMenu::highlightedTextColourId, background);
    setColour (ComboBox::backgroundColourId, control);
    setColour (ComboBox::textColourId, text);
    setColour (ComboBox::outlineColourId, outline);
    setColour (ComboBox::arrowColourId, dim);
    setColour (ListBox::backgroundColourId, control);
    setColour (ListBox::outlineColourId, outline);
    setColour (TextButton::buttonColourId, panel);
    setColour (TextButton::buttonOnColourId, lit);
    setColour (TextButton::textColourOffId, dim);
    setColour (TextButton::textColourOnId, background);
    setColour (ToggleButton::textColourId, text);
    setColour (ToggleButton::tickColourId, lit);
    setColour (ScrollBar::thumbColourId, Colour (0xff3a3a3a));
    setColour (Slider::textBoxTextColourId, text);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (TooltipWindow::backgroundColourId, raised);
    setColour (TooltipWindow::textColourId, text);
    setColour (TooltipWindow::outlineColourId, outline);
    setColour (AlertWindow::backgroundColourId, raised);
    setColour (AlertWindow::textColourId, text);
    setColour (AlertWindow::outlineColourId, outline);
}

static TextLayout tipLayout (const String& tip)
{
    AttributedString s;
    s.setJustification (Justification::centredLeft);
    s.append (tip, font (12), text);
    TextLayout out;
    out.createLayoutWithBalancedLineLengths (s, 400);
    return out;
}

Rectangle<int> Style::getTooltipBounds (const String& tip, Point<int> at, Rectangle<int> parent)
{
    const auto t = tipLayout (tip);
    const auto w = (int) std::ceil (t.getWidth()) + 16, h = (int) std::ceil (t.getHeight()) + 10;
    return Rectangle<int> (at.x > parent.getCentreX() ? at.x - (w + 12) : at.x + 24, at.y > parent.getCentreY() ? at.y - (h + 6) : at.y + 6, w, h).constrainedWithin (parent);
}

void Style::drawTooltip (Graphics& g, const String& tip, int w, int h)
{
    drawPopupMenuBackground (g, w, h);
    tipLayout (tip).draw (g, Rectangle<int> (w, h).toFloat().reduced (8, 5));
}

void Style::drawLevelMeter (Graphics& g, int w, int h, float level)
{
    g.fillAll (background);
    g.setColour (level > 0.95f ? red : level > 0.7f ? warn : good);
    g.fillRect (Rectangle<int> (w, h).reduced (1).withWidth (roundToInt ((float) (w - 2) * jlimit (0.0f, 1.0f, level))));
}

void Style::drawComboBox (Graphics& g, int w, int h, bool, int, int, int, int, ComboBox& box)
{
    g.fillAll (box.findColour (ComboBox::backgroundColourId));
    g.setColour (outline);
    g.drawRect (0, 0, w, h);
    Path p;
    const Rectangle<float> arrow ((float) w - 18, (float) h / 2 - 2, 8, 4);
    p.startNewSubPath (arrow.getTopLeft());
    p.lineTo (arrow.getCentreX(), arrow.getBottom());
    p.lineTo (arrow.getTopRight());
    g.setColour (box.isEnabled() ? dim : faint);
    g.strokePath (p, PathStrokeType (1.4f));
}

void Style::drawTickBox (Graphics& g, Component&, float x, float y, float w, float h, bool ticked, bool enabled, bool over, bool)
{
    const auto r = Rectangle<float> (x, y, w, h).withSizeKeepingCentre (12, 12);
    g.setColour (ticked && enabled ? lit : over ? dim : faint);
    g.drawRect (r, 1.0f);
    if (ticked)
        g.fillRect (r.reduced (3));
}

void Style::drawPopupMenuBackground (Graphics& g, int w, int h)
{
    g.fillAll (Colour (0xff161616));
    g.setColour (outline);
    g.drawRect (0, 0, w, h);
}

void Style::fillTextEditorBackground (Graphics& g, int, int, TextEditor& e)       { g.fillAll (e.findColour (TextEditor::backgroundColourId)); }

void Style::drawTextEditorOutline (Graphics& g, int w, int h, TextEditor& e)
{
    if (dynamic_cast<AlertWindow*> (e.getParentComponent()) != nullptr || ! e.isEnabled())
        return;
    g.setColour (e.findColour (e.hasKeyboardFocus (true) && ! e.isReadOnly() ? TextEditor::focusedOutlineColourId : TextEditor::outlineColourId));
    g.drawRect (0, 0, w, h);
}

void Style::drawScrollbar (Graphics& g, ScrollBar& bar, int x, int y, int w, int h, bool vertical, int start, int size, bool over, bool down)
{
    const auto r = vertical ? Rectangle<int> (x, start, w, size) : Rectangle<int> (start, y, size, h);
    g.setColour (bar.findColour (ScrollBar::thumbColourId).brighter (over || down ? 0.25f : 0.0f));
    g.fillRect (r.reduced (vertical ? 2 : 1, vertical ? 1 : 2));
}

void Style::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider& s)
{
    const auto area = Rectangle<int> (x, y, w, h).toFloat();
    const auto size = jmin (area.getWidth(), area.getHeight());
    const auto r = area.withSizeKeepingCentre (size, size).reduced (size * 0.06f);
    const auto c = r.getCentre();
    const auto radius = r.getWidth() / 2;
    const auto angle = a0 + pos * (a1 - a0);
    const auto ink = s.isEnabled() ? lit : faint;

    Path ring, value;
    ring.addCentredArc (c.x, c.y, radius, radius, 0, a0, a1, true);
    g.setColour (outline);
    g.strokePath (ring, PathStrokeType (1.0f));

    // knobs whose range crosses zero fill from the middle
    const auto from = s.getProperties()["centred"] ? (a0 + a1) / 2 : a0;
    value.addCentredArc (c.x, c.y, radius, radius, 0, jmin (from, angle), jmax (from, angle) + 0.001f, true);
    g.setColour (ink);
    g.strokePath (value, PathStrokeType (1.4f));

    const auto inner = radius - jmax (3.0f, size * 0.08f);
    g.setColour (panel);
    g.fillEllipse (Rectangle<float> (inner * 2, inner * 2).withCentre (c));
    g.setColour (faint);
    g.drawEllipse (Rectangle<float> (inner * 2, inner * 2).withCentre (c), 1.0f);
    g.setColour (ink);
    g.drawLine ({ c.getPointOnCircumference (inner * 0.35f, angle), c.getPointOnCircumference (inner * 0.85f, angle) }, 1.5f);
}

void Style::drawMenuBarItem (Graphics& g, int w, int h, int, const String& name, bool over, bool open, bool, MenuBarComponent&)
{
    if (over || open)
    {
        g.setColour (open ? lit : raised);
        g.fillPath (cutPath (Rectangle<int> (w, h).reduced (1, 3).toFloat(), 5));
    }
    g.setColour (open ? background : over ? text : dim);
    g.setFont (font (10.5f));
    g.drawText (name, 0, 0, w, h, Justification::centred);
}

void Style::drawCallOutBoxBackground (CallOutBox& box, Graphics& g, const Path&, Image&)
{
    const auto shape = cutPath (box.getLocalBounds().reduced (box.getBorderSize() - 8).toFloat(), 10);
    g.setColour (raised);
    g.fillPath (shape);
    g.setColour (faint);
    g.strokePath (shape, PathStrokeType (1.0f));
}

Slider::SliderLayout Style::getSliderLayout (Slider& s)
{
    if (s.getSliderStyle() == Slider::LinearVertical)
        return { s.getLocalBounds().reduced (0, 9), {} };
    if (s.getSliderStyle() == Slider::LinearHorizontal)
    {
        auto r = s.getLocalBounds();
        const auto text = s.getTextBoxPosition() == Slider::TextBoxRight ? r.removeFromRight (s.getTextBoxWidth()) : Rectangle<int>();
        return { r.reduced (6, 0), text };
    }
    return LookAndFeel_V4::getSliderLayout (s);
}

void Style::drawLinearSlider (Graphics& g, int x, int y, int w, int h, float pos, float, float, Slider::SliderStyle style, Slider& s)
{
    const auto area = Rectangle<int> (x, y, w, h).toFloat();
    const auto colour = s.findColour (Slider::rotarySliderFillColourId);

    ignoreUnused (colour);
    if (style == Slider::LinearVertical)
    {
        const auto cx = std::floor (area.getCentreX()) + 0.5f;
        g.setColour (faint);
        g.fillRect (cx - 0.5f, area.getY(), 1.0f, area.getHeight());
        g.setColour (lit);
        g.fillRect (cx - 0.5f, pos, 1.0f, area.getBottom() - pos);

        const auto cap = Rectangle<float> (jmin (26.0f, area.getWidth()), 21).withCentre ({ cx, pos });
        g.fillPath (cutPath (cap));
        g.setColour (background);
        g.fillRect (cap.withSizeKeepingCentre (cap.getWidth(), 1.0f));
        return;
    }

    const auto cy = std::floor (area.getCentreY());
    g.setColour (faint);
    g.fillRect (area.getX(), cy, area.getWidth(), 1.0f);
    g.setColour (lit);
    g.fillRect (area.getX(), cy, pos - area.getX(), 1.0f);
    g.fillRect (Rectangle<float> (4, 12).withCentre ({ pos, cy + 0.5f }));
}

void Style::drawButtonBackground (Graphics& g, juce::Button& b, const Colour&, bool over, bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const bool flat = b.getProperties()["flat"];
    const bool on = b.getToggleState();

    if (on)
        g.setColour (b.findColour (TextButton::buttonOnColourId).withMultipliedBrightness (down ? 0.85f : 1.0f));
    else if (flat && ! over)
        return;
    else
        g.setColour (b.findColour (TextButton::buttonColourId).brighter (down ? 0.15f : over ? 0.08f : 0.0f));

    if (on)
        return g.fillPath (cutPath (b.getLocalBounds().toFloat(), jmin (cut, (float) b.getHeight() * 0.28f)));
    g.fillRect (b.getLocalBounds());
    if (! flat)
    {
        g.setColour (over ? faint : outline);
        g.drawRect (r.expanded (0.5f), 1);
    }
}

void Style::drawButtonText (Graphics& g, TextButton& b, bool, bool)
{
    g.setFont (getTextButtonFont (b, b.getHeight()));
    g.setColour (b.findColour (b.getToggleState() ? TextButton::textColourOnId : TextButton::textColourOffId).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.4f));
    g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (4, 0), Justification::centred, 1, 0.8f);
}

Button::Button (const String& label, Colour on, const String& tip) : TextButton (label)
{
    setColour (buttonOnColourId, on);
    setTooltip (tip);
    setWantsKeyboardFocus (false);
}

Path signPath (Sign sign, Rectangle<float> r)
{
    Path p;
    const auto c = r.getCentre();
    const auto s = r.getHeight() / 2;
    switch (sign)
    {
        case Sign::none:    break;
        case Sign::start:
            p.addRectangle (c.x - s * 0.85f, c.y - s * 0.85f, s * 0.28f, s * 1.7f);
            p.addTriangle (c.x + s * 0.85f, c.y - s * 0.85f, c.x + s * 0.85f, c.y + s * 0.85f, c.x - s * 0.45f, c.y);
            break;
        case Sign::play:    p.addTriangle (c.x - s * 0.7f, c.y - s, c.x - s * 0.7f, c.y + s, c.x + s, c.y); break;
        case Sign::stop:    p.addRectangle (Rectangle<float> (s * 1.6f, s * 1.6f).withCentre (c)); break;
        case Sign::record:  p.addEllipse (Rectangle<float> (s * 2, s * 2).withCentre (c)); break;
        case Sign::loop:
        {
            // two arrows that follow each other
            Path line, tips;
            const auto w = s * 1.25f, h = s * 0.7f;
            line.startNewSubPath (c.x - w, c.y + h * 0.3f);
            line.lineTo (c.x - w, c.y - h * 0.2f);
            line.quadraticTo (c.x - w, c.y - h, c.x - w * 0.5f, c.y - h);
            line.lineTo (c.x + w * 0.55f, c.y - h);
            line.startNewSubPath (c.x + w, c.y - h * 0.3f);
            line.lineTo (c.x + w, c.y + h * 0.2f);
            line.quadraticTo (c.x + w, c.y + h, c.x + w * 0.5f, c.y + h);
            line.lineTo (c.x - w * 0.55f, c.y + h);
            PathStrokeType (1.8f).createStrokedPath (p, line);
            tips.addTriangle (c.x + w * 0.45f, c.y - h - s * 0.42f, c.x + w * 0.45f, c.y - h + s * 0.42f, c.x + w * 1.05f, c.y - h);
            tips.addTriangle (c.x - w * 0.45f, c.y + h - s * 0.42f, c.x - w * 0.45f, c.y + h + s * 0.42f, c.x - w * 1.05f, c.y + h);
            p.addPath (tips);
            break;
        }
        case Sign::line:        // the playhead, and where it can go
            p.addRectangle (c.x - 0.9f, c.y - s, 1.8f, s * 2);
            p.addTriangle (c.x - s * 0.55f, c.y - s, c.x + s * 0.55f, c.y - s, c.x, c.y - s * 0.35f);
            p.addTriangle (c.x - s * 0.7f, c.y - s * 0.45f + s * 0.4f, c.x - s * 0.7f, c.y + s * 0.45f + s * 0.4f, c.x - s * 1.4f, c.y + s * 0.4f);
            p.addTriangle (c.x + s * 0.7f, c.y - s * 0.45f + s * 0.4f, c.x + s * 0.7f, c.y + s * 0.45f + s * 0.4f, c.x + s * 1.4f, c.y + s * 0.4f);
            break;
    }
    return p;
}

void SignButton::paintButton (Graphics& g, bool over, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, {}, over, down);
    g.setColour ((getToggleState() ? background : off).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));
    g.fillPath (signPath (sign, getLocalBounds().toFloat().withSizeKeepingCentre ((float) getWidth(), 12.0f)));
}

void paintRecordSign (Graphics& g, Rectangle<float> r, const RecordSign& mode, Colour ink, Colour paper)
{
    const auto c = r.getCentre();
    g.setColour (ink);
    if (mode.beat > 0)
    {
        g.setFont (font (15));
        g.drawText (String (mode.beat), r, Justification::centred, false);
        return;
    }
    const auto size = jmin (12.0f, r.getHeight() - 4), aside = mode.merge ? size * 0.27f : 0.0f;
    Path p;
    // where both circles are, there is a hole, unless the letter needs the place
    p.setUsingNonZeroWinding (mode.punch || mode.letter != 0);
    p.addEllipse (Rectangle<float> (size, size).withCentre (c.translated (-aside, 0)));
    if (mode.merge)
        p.addEllipse (Rectangle<float> (size, size).withCentre (c.translated (aside, 0)));
    g.fillPath (p);
    if (mode.punch || mode.letter != 0)
    {
        g.setColour (paper);
        g.setFont (font (size * 0.8f));
        g.drawText (mode.punch ? String ("P") : String::charToString ((juce_wchar) mode.letter), Rectangle<float> (size, size).withCentre (c.translated (0.3f, 0)), Justification::centred, false);
    }
    if (mode.bars > 0)
    {
        g.setColour (ink);
        g.setFont (font (8.5f));
        g.drawText (String (mode.bars), r.reduced (3, 2), Justification::topRight, false);
    }
    if (mode.multi)
    {
        g.setColour (ink);
        g.setFont (font (8.5f));
        g.drawText ("M", r.reduced (3, 2), Justification::topLeft, false);
    }
    if (mode.person.isNotEmpty())
    {
        g.setColour (person (mode.person));
        g.fillRoundedRectangle (r.withTrimmedLeft (5).withTrimmedRight (5).removeFromBottom (5).removeFromTop (3), 0);
    }
}

void RecordButton::paintButton (Graphics& g, bool over, bool down)
{
    getLookAndFeel().drawButtonBackground (g, *this, {}, over, down);
    const bool on = getToggleState();
    paintRecordSign (g, getLocalBounds().toFloat(), mode, on ? background : off, findColour (on ? buttonOnColourId : buttonColourId));
}

MouseCursor pencilCursor()
{
    static const auto cursor = []
    {
        constexpr int size = 24, scale = 2;
        Image image (Image::ARGB, size * scale, size * scale, true);
        {
            Graphics g (image);
            g.addTransform (AffineTransform::scale ((float) scale));
            // it stands on its tip, at the lower left
            Path wood, body, end;
            wood.addTriangle (0, 0, 5.5f, -2.6f, 5.5f, 2.6f);
            body.addRectangle (5.5f, -2.6f, 11.5f, 5.2f);
            end.addRoundedRectangle (17.0f, -2.6f, 4.0f, 5.2f, 1.2f);
            const auto turn = AffineTransform::rotation (-MathConstants<float>::pi / 4).translated (2.5f, 21.5f);
            Path all;
            for (auto* part : { &wood, &body, &end })
            {
                part->applyTransform (turn);
                all.addPath (*part);
            }
            g.setColour (Colours::black);
            g.strokePath (all, PathStrokeType (2.6f, PathStrokeType::curved, PathStrokeType::rounded));
            g.setColour (lit);
            g.fillPath (wood);
            g.setColour (lit);
            g.fillPath (body);
            g.setColour (red);
            g.fillPath (end);
            Path tip;
            tip.addTriangle (0, 0, 2.2f, -1.1f, 2.2f, 1.1f);
            g.setColour (Colours::black);
            g.fillPath (tip, turn);
        }
        return MouseCursor (ScaledImage (image, scale), { 2, 21 });
    }();
    return cursor;
}

MouseCursor crossfadeCursor()
{
    static const auto cursor = []
    {
        constexpr int width = 26, height = 20, scale = 2;
        Image image (Image::ARGB, width * scale, height * scale, true);
        {
            Graphics g (image);
            g.addTransform (AffineTransform::scale ((float) scale));
            Path falls, rises;
            falls.startNewSubPath (3, 4);
            falls.cubicTo (12, 4, 14, 16, 23, 16);
            rises.startNewSubPath (3, 16);
            rises.cubicTo (12, 16, 14, 4, 23, 4);
            const PathStrokeType outside (5.0f, PathStrokeType::curved, PathStrokeType::rounded), inside (2.2f, PathStrokeType::curved, PathStrokeType::rounded);
            g.setColour (Colours::black);
            g.strokePath (falls, outside);
            g.strokePath (rises, outside);
            g.setColour (lit);
            g.strokePath (falls, inside);
            g.setColour (lit);
            g.strokePath (rises, inside);
        }
        return MouseCursor (ScaledImage (image, scale), { width / 2, height / 2 });
    }();
    return cursor;
}

Choice::Choice (const StringArray& labels, const String& tip)
{
    for (int i = 0; i < labels.size(); ++i)
    {
        auto* b = buttons.add (new Button (labels[i]));
        b->getProperties().set ("flat", true);
        b->setTooltip (tip);
        b->setWantsKeyboardFocus (false);
        b->onClick = [this, i, b]
        {
            if (b->rightClick && onRightClick)
                return onRightClick (i);
            if (i != selected)
            {
                set (i);
                if (onChange) onChange (i);
            }
        };
        addAndMakeVisible (b);
    }
    set (0);
}

void Choice::set (int index)
{
    selected = index;
    for (int i = 0; i < buttons.size(); ++i)
        buttons[i]->setToggleState (i == index, dontSendNotification);
}

void Choice::paint (Graphics& g)        { drawPanel (g, getLocalBounds().toFloat(), panel); }

void Choice::resized()
{
    auto r = getLocalBounds().reduced (2);
    const auto w = r.getWidth() / jmax (1, buttons.size());
    for (auto* b : buttons)
        b->setBounds (b == buttons.getLast() ? r : r.removeFromLeft (w));
}

//==============================================================================
void Drawer::add (Component& c, int width)
{
    parts.push_back ({ &c, width });
    full += width + 2;
    addAndMakeVisible (c);
}

void Drawer::open (bool on, bool atOnce)
{
    if (on == wanted && ! atOnce)
        return;
    wanted = on;
    if (atOnce)
    {
        part = on ? 1 : 0;
        return resized();
    }
    last = Time::getMillisecondCounterHiRes();
    startTimerHz (60);
}

int Drawer::getNowWidth() const
{
    const auto left = 1 - part;
    return roundToInt (full * (1 - left * left));
}

void Drawer::timerCallback()
{
    const auto now = Time::getMillisecondCounterHiRes(), by = (now - std::exchange (last, now)) / 160;
    part = jlimit (0.0, 1.0, wanted ? part + by : part - by);
    if (part == (wanted ? 1.0 : 0.0))
        stopTimer();
    if (onMove)
        onMove();
}

/** The last button comes out first. */
void Drawer::resized()
{
    auto x = getWidth() - full;
    for (auto& [c, width] : parts)
    {
        c->setBounds (x + 2, 0, width, getHeight());
        x += width + 2;
    }
}

void tellsMore (Component& c, bool more)        { c.getProperties().set ("tellsMore", more); }

String Tips::getTipFor (Component& c)
{
    return on || c.getProperties()["tellsMore"] ? TooltipWindow::getTipFor (c) : String();
}

LabelledKnob::LabelledKnob (const String& n, Colour c, std::function<String (double)> f) : name (n), toText (std::move (f))
{
    slider.setSliderStyle (Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (Slider::NoTextBox, true, 0, 0);
    slider.setColour (Slider::rotarySliderFillColourId, c);
    slider.setWantsKeyboardFocus (false);
    addAndMakeVisible (slider);
}

void LabelledKnob::paint (Graphics& g)
{
    g.setFont (font (10.0f));
    g.setColour (dim);
    g.drawText (name, getLocalBounds().removeFromTop (14), Justification::centred);
    g.setFont (mono (10.0f));
    g.setColour (text);
    g.drawText (toText (slider.getValue()), getLocalBounds().removeFromBottom (16), Justification::centred);
}

void LabelledKnob::resized()        { slider.setBounds (getLocalBounds().withTrimmedTop (15).withTrimmedBottom (17)); }
} // namespace look
