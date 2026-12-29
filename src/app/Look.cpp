#include "Look.h"
#include "../core/Document.h"

namespace look
{
using namespace juce;

Colour track (int i)
{
    if (i >= nd::anyColour)
        return Colour ((uint32) (i - nd::anyColour)).withAlpha (1.0f);
    const Colour colours[] { red, yellow, cyan, green, blue, orange };
    return colours[(size_t) (juce::jmax (0, i) % 6)];
}

Colour shade (int base, int n)
{
    const auto c = track (base);
    switch (jlimit (0, numShades - 1, n))
    {
        case 0:     return c.interpolatedWith (Colours::white, 0.62f);
        case 1:     return c.interpolatedWith (Colours::white, 0.34f);
        case 2:     return c.withMultipliedSaturation (1.35f).withMultipliedBrightness (0.86f);
        case 3:     return c.withMultipliedSaturation (1.4f).withMultipliedBrightness (0.70f);
        case 4:     return c.withMultipliedSaturation (1.4f).withMultipliedBrightness (0.55f);
        default:    return c.withMultipliedSaturation (1.3f).withMultipliedBrightness (0.40f);
    }
}

Colour onDark (Colour c)
{
    const auto light = c.getPerceivedBrightness();
    constexpr float enough = 0.62f;
    return light >= enough ? c : c.interpolatedWith (Colours::white, jlimit (0.0f, 1.0f, (enough - light) / (1.0f - light)));
}

static std::map<String, int>& peopleHere()     { static std::map<String, int> m; return m; }

static int usualColour (const String& name)
{
    int sum = 0;
    for (auto c : name.toStdString())
        sum += (unsigned char) c;
    return sum % 6;
}

Colour person (const String& name)
{
    const Colour colours[] { cyan, orange, green, red, blue, yellow };
    const auto here = peopleHere().find (name);
    return colours[(size_t) (here != peopleHere().end() ? here->second : usualColour (name))];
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
        for (int i = 0; i < 6 && taken.count (c) != 0; ++i)
            c = (c + 1) % 6;
        taken.insert (c);
        all[name] = c;
    }
}

juce::Font font (float size, bool bold)
{
   #if JUCE_LINUX
    const auto* face = "DejaVu Sans";
   #else
    const auto* face = "Verdana";
   #endif
    return juce::Font (FontOptions (face, size, bold ? Font::bold : Font::plain));
}

void drawLogo (Graphics& g, Rectangle<int> r, float size)
{
    const auto small = jmax (8.0f, size * 0.42f);
    auto area = r.toFloat().withSizeKeepingCentre ((float) r.getWidth(), size + small + 5);
    AttributedString s;
    s.setJustification (Justification::centredLeft);
    s.append ("TOR", font (size), text);
    s.append ("CH", font (size), orange);
    s.draw (g, area.removeFromTop (size + 3));
    g.setFont (font (small, false));
    g.setColour (dim);
    g.drawText ("by neurosound", area.withTrimmedLeft (1), Justification::centredLeft, false);
}

Colour textOn (Colour c)        { return c.getPerceivedBrightness() > 0.42f ? background : text; }

namespace
{
/** The fire of the torch at a moment: the flames lean, stretch and lick around the hole, which stays round. */
Path burning (const Path& still, double seconds, float strength)
{
    const auto t = (float) std::fmod (seconds, 3600.0);
    const auto moved = [&] (float x, float y) -> Point<float>
    {
        const auto dx = x - 257, dy = y - 238, away = std::sqrt (dx * dx + dy * dy);
        const auto free = strength * jlimit (0.0f, 1.0f, (away - 72) / 90);         // nothing at the hole, all of it at the tips
        const auto up = jlimit (0.0f, 1.0f, (330 - y) / 320);                       // the fire stands on the torch
        const auto angle = std::atan2 (dy, dx);
        const auto lick = std::sin (angle * 3 - t * 5.1f) * 0.6f + std::sin (angle * 5 + t * 7.7f) * 0.4f;
        const auto rise = std::sin (x * 0.021f + t * 6.3f) * 0.6f + std::sin (x * 0.043f - t * 9.1f) * 0.4f;
        const auto lean = std::sin (y * 0.017f + t * 4.3f) * 0.7f + std::sin (y * 0.031f + t * 7.1f) * 0.3f;
        return { x + free * (lean * 26 * up + lick * 11 * dx / jmax (1.0f, away)),
                 y + free * (rise * 30 * up * up + lick * 9 * dy / jmax (1.0f, away)) };
    };
    Path p;
    for (Path::Iterator i (still); i.next();)
        switch (i.elementType)
        {
            case Path::Iterator::startNewSubPath:   p.startNewSubPath (moved (i.x1, i.y1)); break;
            case Path::Iterator::lineTo:            p.lineTo (moved (i.x1, i.y1)); break;
            case Path::Iterator::quadraticTo:       p.quadraticTo (moved (i.x1, i.y1), moved (i.x2, i.y2)); break;
            case Path::Iterator::cubicTo:           p.cubicTo (moved (i.x1, i.y1), moved (i.x2, i.y2), moved (i.x3, i.y3)); break;
            case Path::Iterator::closePath:         p.closeSubPath(); break;
        }
    return p;
}
}

void drawTorch (Graphics& g, Rectangle<float> r, float glow, double seconds, float strength)
{
    const bool burns = strength > 0;
    if (burns)
        glow += strength * (0.3f + 0.12f * (float) (std::sin (seconds * 8.3) + std::sin (seconds * 13.7)));
    struct Part { Colour colour; Path path; };
    static const auto parts = []
    {
        const std::pair<uint32, const char*> all[] {
            { 0xffff6b4a,
              "M262 372C150 372 92 300 96 226C99 166 140 128 176 92C200 68 214 44 210 10C262 34 300 78 298 128C297 150 284 162 257 166 A72 72 0 0 0 257 310 Z" },
            { 0xffffa64d,
              "M160 334C206 370 236 373 262 372C366 370 420 306 416 232C413 184 388 150 362 116C360 140 350 156 332 164C330 130 318 108 300 92C304 132 292 158 257 16"
              "6 A72 72 0 0 1 257 310 C222 312 192 320 160 334Z" },
            { 0xffffe066,
              "M336.6 175.8L340.6 179.2L344.2 183.1L347.5 187.2L350.5 191.5L353.3 196.0L355.8 200.7L358.1 205.6L360.1 210.6L361.9 215.7L363.3 220.9L364.5 226.3L365.5"
              " 231.7L366.1 237.2L366.4 242.7L366.4 248.2L366.2 253.8L365.6 259.3L364.8 264.9L363.6 270.4L362.2 275.8L360.4 281.2L358.4 286.5L356.1 291.7L353.5 296.8"
              "L350.7 301.7L347.5 306.5L344.2 311.1L340.5 315.6L336.7 319.9L332.6 324.0L328.3 327.8L323.8 331.4L319.1 334.8L314.2 338.0L309.2 340.8L304.0 343.5L298.6"
              " 345.8L293.2 347.9L287.6 349.6L282.0 351.1L276.2 352.3L270.5 353.2L264.6 353.7L258.8 354.0L253.0 353.9L247.1 353.6L241.3 352.9L235.5 351.9L229.8 350.7"
              "L224.2 349.1L218.7 347.2L213.3 345.1L208.0 342.6L202.8 339.9L197.8 337.0L193.0 333.7L188.3 330.3L183.9 326.5L179.6 322.6L175.6 318.5L171.8 314.1L168.2"
              " 309.6L164.9 304.9L161.9 300.0L159.1 295.0L156.6 289.9L154.4 284.6L152.4 279.3L150.8 273.9L149.4 268.4L148.4 262.9L147.6 257.3L147.2 251.7L147.0 246.1"
              "L147.1 240.6L147.5 235.0L148.2 229.5L149.2 224.1L150.5 218.8L152.1 213.6L153.9 208.4L156.0 203.5L158.4 198.6L161.0 193.9L163.9 189.4L167.0 185.1L170.3"
              " 181.0L173.9 177.1L177.7 173.5L181.9 170.4L181.9 170.4L179.6 175.1L177.2 179.5L174.9 184.0L172.9 188.6L171.0 193.1L169.4 197.8L168.0 202.4L166.8 207.2"
              "L165.9 211.9L165.2 216.6L164.7 221.4L164.4 226.1L164.4 230.8L164.5 235.5L164.9 240.1L165.6 244.8L166.4 249.3L167.5 253.8L168.7 258.2L170.2 262.5L171.8"
              " 266.8L173.7 270.9L175.7 274.9L177.9 278.9L180.3 282.7L182.9 286.3L185.6 289.8L188.5 293.2L191.6 296.5L194.7 299.5L198.1 302.4L201.5 305.2L205.1 307.8"
              "L208.7 310.2L212.5 312.4L216.4 314.4L220.3 316.3L224.3 317.9L228.4 319.4L232.6 320.6L236.8 321.7L241.1 322.6L245.4 323.2L249.7 323.7L254.0 323.9L258.3"
              " 324.0L262.7 323.8L267.0 323.5L271.3 322.9L275.6 322.1L279.8 321.2L284.0 320.0L288.1 318.6L292.2 317.1L296.2 315.3L300.1 313.4L303.9 311.2L307.7 308.9"
              "L311.3 306.4L314.8 303.7L318.2 300.9L321.5 297.9L324.6 294.7L327.5 291.4L330.4 287.9L333.0 284.3L335.5 280.5L337.8 276.6L340.0 272.6L341.9 268.5L343.7"
              " 264.3L345.2 260.0L346.6 255.6L347.7 251.1L348.7 246.6L349.4 241.9L349.9 237.3L350.2 232.6L350.3 227.8L350.1 223.1L349.7 218.3L349.1 213.5L348.2 208.7"
              "L347.2 204.0L345.9 199.2L344.4 194.5L342.6 189.9L340.7 185.2L338.6 180.6L336.6 175.8Z" },
            { 0xffd9dadd,
              "M170 380Q256 408 342 380L324 420Q256 438 188 420Z" },
            { 0xffd9dadd,
              "M208 436Q256 446 304 436L282 504Q256 512 230 504Z" },
        };
        std::vector<Part> out;
        for (auto& [colour, path] : all)
            out.push_back ({ Colour (colour), Drawable::parseSVGPath (path) });
        return out;
    }();
    const auto fit = RectanglePlacement (RectanglePlacement::centred).getTransformToFit ({ 0, 0, 512, 520 }, r);
    if (glow > 0)
    {
        const auto centre = Point<float> (257, 238).transformedBy (fit);
        const auto size = r.getHeight() * 0.62f;
        ColourGradient light (orange.withAlpha (0.42f * glow), centre, orange.withAlpha (0.0f), centre.translated (size, 0), true);
        g.setGradientFill (light);
        g.fillEllipse (Rectangle<float> (size * 2, size * 2).withCentre (centre));
    }
    for (size_t i = 0; i < parts.size(); ++i)
    {
        g.setColour (i < 3 ? parts[i].colour.brighter (0.22f * glow) : parts[i].colour);
        if (! burns || i > 2)
            g.fillPath (parts[i].path, fit);
        else if (i < 2)
            g.fillPath (burning (parts[i].path, seconds, strength), fit);
        else            // the inner ring runs around the hole
            g.fillPath (parts[i].path, AffineTransform::rotation ((float) std::fmod (seconds * 2.4, MathConstants<double>::twoPi) * strength, 257, 238).followedBy (fit));
    }
    if (! burns)
        return;
    for (int i = 0; i < 4; ++i)
    {
        // sparks fly up and go out
        const auto life = std::fmod (seconds * 0.55 + i * 0.27, 1.0);
        const auto turn = std::floor (seconds * 0.55 + i * 0.27) * 2.4 + i;
        const auto x = 257 + 95 * std::sin (turn) + 24 * std::sin (life * 9 + i), y = 130 - 140 * life;
        const auto size = (float) (15 * (1 - life)) * fit.getScaleFactor();
        g.setColour (Colour (0xffffe066).withAlpha ((float) (1 - life) * strength));
        g.fillEllipse (Rectangle<float> (size, size).withCentre (Point<float> ((float) x, (float) y).transformedBy (fit)));
    }
}

Fire::Fire (Component& c, std::function<Rectangle<int>()> where) : on (c), area (std::move (where)) {}

void Fire::set (bool b)
{
    burns = b;
    if (burns && ! isTimerRunning())
    {
        last = Time::getMillisecondCounterHiRes();
        startTimerHz (30);
    }
}

void Fire::timerCallback()
{
    const auto now = Time::getMillisecondCounterHiRes();
    const auto step = jmin (100.0, now - std::exchange (last, now)) / 1000;
    seconds += step;
    strength = jlimit (0.0f, 1.0f, strength + (float) step * (burns ? 1.0f : -1.0f));
    if (! burns && strength <= 0)
    {
        stopTimer();
        seconds = 0;
    }
    if (on.isShowing())
        on.repaint (area());
}

void Fire::draw (Graphics& g, Rectangle<float> r, float glow) const
{
    drawTorch (g, r, glow, seconds, strength);
}

void TorchButton::paintButton (Graphics& g, bool over, bool down)
{
    fire.draw (g, getLocalBounds().toFloat().reduced (down ? 1.5f : 0.5f), over ? 0.6f : 0.0f);
}

void FoldArrow::paintButton (Graphics& g, bool over, bool)
{
    const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (9, 5);
    Path p;
    p.startNewSubPath (r.getX(), folded ? r.getY() : r.getBottom());
    p.lineTo (r.getCentreX(), folded ? r.getBottom() : r.getY());
    p.lineTo (r.getRight(), folded ? r.getY() : r.getBottom());
    g.setColour (over ? orange : dim);
    g.strokePath (p, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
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
    setColour (ResizableWindow::backgroundColourId, background);
    setColour (DocumentWindow::textColourId, text);
    setColour (Label::textColourId, text);
    setColour (TextEditor::backgroundColourId, control);
    setColour (TextEditor::textColourId, text);
    setColour (TextEditor::outlineColourId, outline);
    setColour (TextEditor::focusedOutlineColourId, orange);
    setColour (TextEditor::highlightColourId, orange.withAlpha (0.35f));
    setColour (TextEditor::highlightedTextColourId, text);
    setColour (CaretComponent::caretColourId, orange);
    setColour (PopupMenu::backgroundColourId, raised);
    setColour (PopupMenu::textColourId, text);
    setColour (PopupMenu::headerTextColourId, dim);
    setColour (PopupMenu::highlightedBackgroundColourId, text);
    setColour (PopupMenu::highlightedTextColourId, background);
    setColour (ComboBox::backgroundColourId, control);
    setColour (ComboBox::textColourId, text);
    setColour (ComboBox::outlineColourId, outline);
    setColour (ComboBox::arrowColourId, dim);
    setColour (ListBox::backgroundColourId, control);
    setColour (ListBox::outlineColourId, outline);
    setColour (TextButton::buttonColourId, control);
    setColour (TextButton::buttonOnColourId, text);
    setColour (TextButton::textColourOffId, dim);
    setColour (TextButton::textColourOnId, background);
    setColour (ToggleButton::textColourId, text);
    setColour (ToggleButton::tickColourId, orange);
    setColour (ScrollBar::thumbColourId, outline);
    setColour (Slider::textBoxTextColourId, text);
    setColour (Slider::textBoxOutlineColourId, Colours::transparentBlack);
    setColour (TooltipWindow::backgroundColourId, raised);
    setColour (TooltipWindow::textColourId, text);
    setColour (TooltipWindow::outlineColourId, outline);
    setColour (AlertWindow::backgroundColourId, raised);
    setColour (AlertWindow::textColourId, text);
    setColour (AlertWindow::outlineColourId, outline);
}

void Style::drawRotarySlider (Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, Slider& s)
{
    const auto area = Rectangle<int> (x, y, w, h).toFloat();
    const auto size = jmin (area.getWidth(), area.getHeight());
    const auto r = area.withSizeKeepingCentre (size, size).reduced (size * 0.06f);
    const auto c = r.getCentre();
    const auto radius = r.getWidth() / 2, thick = jmax (2.5f, size * 0.075f);
    const auto colour = s.isEnabled() ? s.findColour (Slider::rotarySliderFillColourId) : faint;
    const auto angle = a0 + pos * (a1 - a0);

    Path ring, value;
    ring.addCentredArc (c.x, c.y, radius - thick / 2, radius - thick / 2, 0, a0, a1, true);
    g.setColour (control);
    g.strokePath (ring, PathStrokeType (thick, PathStrokeType::curved, PathStrokeType::rounded));

    // knobs whose range crosses zero fill from the middle
    const auto from = s.getProperties()["centred"] ? (a0 + a1) / 2 : a0;
    value.addCentredArc (c.x, c.y, radius - thick / 2, radius - thick / 2, 0, jmin (from, angle), jmax (from, angle) + 0.001f, true);
    g.setColour (colour);
    g.strokePath (value, PathStrokeType (thick, PathStrokeType::curved, PathStrokeType::rounded));

    const auto inner = radius - thick * 2;
    g.setColour (raised);
    g.fillEllipse (Rectangle<float> (inner * 2, inner * 2).withCentre (c));
    g.setColour (outline);
    g.drawEllipse (Rectangle<float> (inner * 2, inner * 2).withCentre (c), 1.0f);
    g.setColour (Colours::white);
    g.drawLine ({ c.getPointOnCircumference (inner * 0.35f, angle), c.getPointOnCircumference (inner * 0.8f, angle) }, jmax (1.8f, size * 0.035f));
}

void Style::drawMenuBarItem (Graphics& g, int w, int h, int, const String& name, bool over, bool open, bool, MenuBarComponent&)
{
    if (over || open)
    {
        g.setColour (open ? text : control);
        g.fillRoundedRectangle (Rectangle<int> (w, h).reduced (1, 3).toFloat(), 4);
    }
    g.setColour (open ? background : over ? text : dim);
    g.setFont (font (10.5f));
    g.drawText (name, 0, 0, w, h, Justification::centred);
}

void Style::drawCallOutBoxBackground (CallOutBox&, Graphics& g, const Path& shape, Image&)
{
    g.setColour (raised);
    g.fillPath (shape);
    g.setColour (outline);
    g.strokePath (shape, PathStrokeType (1.5f));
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

    if (style == Slider::LinearVertical)
    {
        const auto cx = area.getCentreX();
        g.setColour (background);
        g.fillRoundedRectangle (cx - 2, area.getY(), 4, area.getHeight(), 2);
        g.setColour (colour.withAlpha (0.8f));
        g.fillRoundedRectangle (cx - 2, pos, 4, area.getBottom() - pos, 2);

        const auto cap = Rectangle<float> (jmin (30.0f, area.getWidth()), 17).withCentre ({ cx, pos });
        g.setGradientFill ({ Colour (0xff4a4a50), cap.getTopLeft(), control, cap.getBottomLeft(), false });
        g.fillRoundedRectangle (cap, 3);
        g.setColour (faint);
        g.drawRoundedRectangle (cap.reduced (0.5f), 3, 1);
        g.setColour (Colours::white);
        g.fillRect (cap.withSizeKeepingCentre (cap.getWidth() - 8, 1.5f));
        return;
    }

    const auto cy = area.getCentreY();
    g.setColour (background);
    g.fillRoundedRectangle (area.getX(), cy - 2, area.getWidth(), 4, 2);
    g.setColour (colour);
    g.fillRoundedRectangle (area.getX(), cy - 2, pos - area.getX(), 4, 2);
    g.setColour (Colours::white);
    g.fillEllipse (Rectangle<float> (10, 10).withCentre ({ pos, cy }));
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

    g.fillRoundedRectangle (r, 5);
    if (! flat && ! on)
    {
        g.setColour (outline);
        g.drawRoundedRectangle (r, 5, 1);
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
        case Sign::stop:    p.addRoundedRectangle (Rectangle<float> (s * 1.7f, s * 1.7f).withCentre (c), 1.2f); break;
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
        g.fillRoundedRectangle (r.withTrimmedLeft (5).withTrimmedRight (5).removeFromBottom (5).removeFromTop (3), 1.5f);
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
            g.setColour (Colours::white);
            g.fillPath (wood);
            g.setColour (orange);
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
            g.setColour (Colours::white);
            g.strokePath (falls, inside);
            g.setColour (orange);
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

void Choice::paint (Graphics& g)        { drawPanel (g, getLocalBounds().toFloat(), control, 6); }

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
    g.setFont (font (11.0f));
    g.setColour (text);
    g.drawText (toText (slider.getValue()), getLocalBounds().removeFromBottom (16), Justification::centred);
}

void LabelledKnob::resized()        { slider.setBounds (getLocalBounds().withTrimmedTop (15).withTrimmedBottom (17)); }
} // namespace look
