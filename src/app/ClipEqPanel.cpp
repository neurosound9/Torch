#include "ClipEqPanel.h"
#include <juce_dsp/juce_dsp.h>

using namespace juce;
using namespace nd;

namespace
{
constexpr double shown = 20;            // decibels up and down
constexpr int steps = 240;
const Colour colours[] { look::lit, look::lit, look::lit, look::lit, look::lit, look::lit };
const char* names[] { "LOW CUT", "LOW", "MID 1", "MID 2", "HIGH", "HIGH CUT" };

String textOf (const ClipEq& e, int band)
{
    auto& b = e.bands[(size_t) band];
    auto s = String (names[band]) + "   " + (b.freq >= 1000 ? String (b.freq / 1000, 2) + " kHz" : String (roundToInt (b.freq)) + " Hz");
    if (! ClipEq::isCut (band))
        s << "   " << (b.gain > 0 ? "+" : "") << String (b.gain, 1) << " dB";
    return s + "   Q " + String (b.q, 2) + (b.on ? "" : "   OFF");
}
}

ClipEqPanel::ClipEqPanel (Session& s) : session (s)
{
    setTooltip ("Drag a point. Wheel: how wide. Right-click: on and off. Double-click: back to nothing");
    on.onClick = [this] { auto e = now(); e.on = ! e.on; set (e); };
    reset.onClick = [this] { set ({}); };
    close.onClick = [this] { session.showClipEq (false); };
    for (auto* b : { &on, &reset, &close })
        addAndMakeVisible (b);
    session.addChangeListener (this);
}

ClipEqPanel::~ClipEqPanel()     { session.removeChangeListener (this); }

ClipEq ClipEqPanel::now() const
{
    auto* c = session.selectedAudio();
    return c != nullptr ? ClipEq::read (c->str ("eq")) : ClipEq();
}

void ClipEqPanel::set (const ClipEq& e, const String& mergeKey)
{
    if (session.selectedAudio() == nullptr)
        return;
    auto clips = session.selectedClips;
    clips.insert (session.selectedClip);
    Changes all;
    for (auto& id : clips)
        if (auto* c = session.doc().find (id); c != nullptr && c->type == "audio" && c->str ("eq") != e.toText())
            all.push_back (Change::set (id, { { "eq", e.toText() } }));
    if (! all.empty())
        session.perform (all, mergeKey);
}

void ClipEqPanel::changeListenerCallback (ChangeBroadcaster*)
{
    if (isVisible())
        listen();
    repaint();
}

/** The average spectrum of the part of the file that the clip plays. */
void ClipEqPanel::listen()
{
    auto* c = session.selectedAudio();
    const auto key = c == nullptr ? String() : c->str ("file") + String ((int) c->num ("side")) + " " + String (c->num ("offset"), 3) + " " + String (c->num ("length"), 3);
    if (key == shownSound || held >= 0)
        return;
    spectrum.clear();
    auto* sound = c != nullptr ? session.samplesOf (c->str ("file")) : nullptr;
    if (sound == nullptr)
        return;                         // it may still be on its way
    shownSound = key;
    constexpr int order = 12, size = 1 << order;
    dsp::FFT fft (order);
    dsp::WindowingFunction<float> window ((size_t) size, dsp::WindowingFunction<float>::hann);
    const auto from = (int64) (c->num ("offset") * sound->sampleRate), length = (int64) (c->num ("length") * sound->sampleRate);
    const auto times = (int) jlimit ((int64) 1, (int64) 48, length / size);
    const auto only = edits::channelOf (*c, (int) sound->numChannels);
    std::vector<double> power ((size_t) size / 2);
    std::vector<float> data ((size_t) size * 2);
    AudioBuffer<float> b (2, size);
    for (int i = 0; i < times; ++i)
    {
        b.clear();
        sound->read (&b, 0, size, from + (times > 1 ? (length - size) * i / (times - 1) : 0), true, true);
        for (int n = 0; n < size; ++n)
            data[(size_t) n] = (b.getSample (only == 1 ? 1 : 0, n) + b.getSample (only == 0 ? 0 : 1, n)) / 2;
        std::fill (data.begin() + size, data.end(), 0.0f);
        window.multiplyWithWindowingTable (data.data(), (size_t) size);
        fft.performFrequencyOnlyForwardTransform (data.data(), true);
        for (size_t n = 0; n < power.size(); ++n)
            power[n] += (double) data[n] * data[n];
    }
    // in even steps for the ear, and tilted like music, so that a balanced sound lies flat
    std::vector<float> all;
    const auto binWidth = sound->sampleRate / size;
    for (int s = 0; s < steps; ++s)
    {
        const auto at = [&] (double step) { return ClipEq::lowest * std::pow (ClipEq::highest / ClipEq::lowest, step / steps); };
        const auto low = at (s - 1.5) / binWidth, high = at (s + 1.5) / binWidth;
        double sum = 0;
        int count = 0;
        for (int n = jmax (1, (int) std::floor (low)); n <= (int) std::ceil (high) && n < size / 2; ++n, ++count)
            sum += power[(size_t) n];
        all.push_back (count == 0 ? -200.0f : (float) (10 * std::log10 (sum / count + 1.0e-12) + 4.5 * std::log2 (at (s) / 1000)));
    }
    const auto top = *std::max_element (all.begin(), all.end());
    for (auto& v : all)
        v = jmax (-60.0f, v - top);
    spectrum = std::move (all);
}

//==============================================================================
Rectangle<float> ClipEqPanel::area() const      { return getLocalBounds().toFloat().withTrimmedTop ((float) titleHeight).reduced (12, 0).withTrimmedBottom (20); }
float ClipEqPanel::xOf (double f) const         { return area().getX() + area().getWidth() * (float) (std::log (f / ClipEq::lowest) / std::log (ClipEq::highest / ClipEq::lowest)); }
double ClipEqPanel::freqAt (float x) const      { return ClipEq::lowest * std::pow (ClipEq::highest / ClipEq::lowest, jlimit (0.0, 1.0, (double) (x - area().getX()) / area().getWidth())); }
float ClipEqPanel::yOf (double db) const        { return area().getCentreY() - (float) (db / shown) * area().getHeight() / 2; }
double ClipEqPanel::decibelsAt (float y) const  { return (area().getCentreY() - y) / (area().getHeight() / 2) * shown; }

Point<float> ClipEqPanel::dotOf (const ClipEq& e, int i) const
{
    auto& b = e.bands[(size_t) i];
    return { xOf (b.freq), yOf (ClipEq::isCut (i) ? 0 : b.gain) };
}

int ClipEqPanel::bandAt (Point<float> p) const
{
    const auto e = now();
    int best = -1;
    float away = 16;
    for (int i = 0; i < ClipEq::numBands; ++i)
        if (const auto d = dotOf (e, i).getDistanceFrom (p); d < away)
        {
            away = d;
            best = i;
        }
    return best;
}

void ClipEqPanel::mouseMove (const MouseEvent& e)
{
    const auto b = session.selectedAudio() != nullptr ? bandAt (e.position) : -1;
    setMouseCursor (b >= 0 ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
    if (std::exchange (over, b) != b)
        repaint();
}

void ClipEqPanel::mouseExit (const MouseEvent&)
{
    over = -1;
    repaint();
}

void ClipEqPanel::mouseDown (const MouseEvent& e)
{
    held = -1;
    if (session.selectedAudio() == nullptr)
        return;
    const auto band = bandAt (e.position);
    if (band < 0)
        return;
    atStart = now();
    if (e.mods.isPopupMenu())
    {
        auto& b = atStart.bands[(size_t) band];
        b.on = ! b.on;
        return set (atStart);
    }
    held = band;
    gesture = newId();
}

void ClipEqPanel::mouseDrag (const MouseEvent& e)
{
    if (held < 0 || e.mouseWasClicked())
        return;
    auto eq = atStart;
    auto& b = eq.bands[(size_t) held];
    const auto start = dotOf (atStart, held);
    const auto moved = start + e.getOffsetFromDragStart().toFloat() * (e.mods.isCommandDown() ? 0.2f : 1.0f);
    b.on = true;
    b.freq = freqAt (moved.x);
    if (! ClipEq::isCut (held))
        b.gain = jlimit (-ClipEq::most, ClipEq::most, decibelsAt (moved.y));
    set (eq, gesture);
}

void ClipEqPanel::mouseUp (const MouseEvent&)
{
    held = -1;
    repaint();
}

void ClipEqPanel::mouseDoubleClick (const MouseEvent& e)
{
    held = -1;
    if (const auto band = bandAt (e.position); band >= 0 && session.selectedAudio() != nullptr)
    {
        auto eq = now();
        eq.bands[(size_t) band] = ClipEq::standard()[(size_t) band];
        set (eq);
    }
}

void ClipEqPanel::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    const auto band = held >= 0 ? held : bandAt (e.position);
    if (band < 0 || w.deltaY == 0 || session.selectedAudio() == nullptr)
        return;
    if (const auto time = Time::getMillisecondCounter(); time - std::exchange (lastWheel, time) > 700)
        gesture = newId();
    auto eq = now();
    auto& b = eq.bands[(size_t) band];
    b.q = jlimit (0.2, 12.0, b.q * std::exp (w.deltaY * 1.2));
    if (held >= 0)
        atStart.bands[(size_t) band].q = b.q;
    set (eq, gesture);
}

void ClipEqPanel::resized()
{
    auto r = getLocalBounds().removeFromTop (titleHeight).reduced (12, 5);
    close.setBounds (r.removeFromRight (26));
    r.removeFromRight (6);
    reset.setBounds (r.removeFromRight (58));
    r.removeFromRight (6);
    on.setBounds (r.removeFromRight (40));
}

void ClipEqPanel::paint (Graphics& g)
{
    listen();
    g.fillAll (look::panel);
    g.setColour (look::outline);
    g.drawHorizontalLine (0, 0, (float) getWidth());
    auto* c = session.selectedAudio();
    for (auto* b : { &on, &reset })
        b->setVisible (c != nullptr);
    auto title = getLocalBounds().removeFromTop (titleHeight).reduced (14, 0);
    g.setFont (look::font (11));
    g.setColour (look::lit);
    g.drawText ("CLIP EQ", title.removeFromLeft (66), Justification::centredLeft);
    const auto r = area();
    if (c == nullptr)
    {
        g.setColour (look::dim);
        return g.drawText ("Select an audio clip. Every clip has its own equaliser", r, Justification::centred);
    }

    const auto e = now();
    on.setToggleState (e.on, dontSendNotification);
    g.setColour (look::text);
    const auto many = (int) std::count_if (session.selectedClips.begin(), session.selectedClips.end(), [&] (auto& id) { auto* x = session.doc().find (id); return x != nullptr && x->type == "audio"; });
    g.drawText (many > 1 ? String (many) + " CLIPS" : c->str ("name"), title.removeFromLeft (190), Justification::centredLeft);
    if (const auto band = held >= 0 ? held : over; band >= 0)
    {
        g.setColour (colours[band]);
        g.drawText (textOf (e, band), title.removeFromLeft (330), Justification::centredLeft);
    }

    g.setColour (look::workspace);
    g.fillRoundedRectangle (r, look::corner);
    {
        Graphics::ScopedSaveState state (g);
        Path round;
        round.addRoundedRectangle (r, look::corner);
        g.reduceClipRegion (round);
        g.setFont (look::mono (9));
        for (auto f : { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000 })
        {
            g.setColour (look::control);
            g.drawVerticalLine (roundToInt (xOf (f)), r.getY(), r.getBottom());
        }
        for (auto db : { -12, -6, 0, 6, 12 })
        {
            g.setColour (db == 0 ? look::outline : look::control);
            g.drawHorizontalLine (roundToInt (yOf (db)), r.getX(), r.getRight());
            g.setColour (look::faint);
            g.drawText ((db > 0 ? "+" : "") + String (db), Rectangle<float> (r.getX() + 4, yOf (db) - 12, 30, 12), Justification::centredLeft);
        }

        if (! spectrum.empty())
        {
            Path p;
            p.startNewSubPath (r.getX(), r.getBottom());
            for (int s = 0; s < steps; ++s)
                p.lineTo (r.getX() + r.getWidth() * (float) s / (steps - 1), r.getBottom() - r.getHeight() * 0.92f * (spectrum[(size_t) s] + 60) / 60);
            p.lineTo (r.getRight(), r.getBottom());
            p.closeSubPath();
            const auto track = session.doc().find (edits::trackOf (session.doc(), c->parent()));
            g.setColour ((track != nullptr ? look::track ((int) track->num ("colour")) : look::dim).withAlpha (0.35f));
            g.fillPath (p);
        }

        Path curve;
        for (float x = r.getX(); x <= r.getRight(); x += 2)
        {
            const auto y = jlimit (r.getY() - 5, r.getBottom() + 5, yOf (e.decibelsAt (freqAt (x))));
            if (x == r.getX())      curve.startNewSubPath (x, y);
            else                    curve.lineTo (x, y);
        }
        auto body = curve;
        body.lineTo (r.getRight(), yOf (0));
        body.lineTo (r.getX(), yOf (0));
        body.closeSubPath();
        g.setColour (look::lit.withAlpha (e.on ? 0.14f : 0.05f));
        g.fillPath (body);
        g.setColour (e.on ? look::lit : look::faint);
        g.strokePath (curve, PathStrokeType (1.8f));
    }
    for (int i = 0; i < ClipEq::numBands; ++i)
    {
        const auto p = dotOf (e, i);
        const auto size = i == held || i == over ? 8.0f : 6.0f;
        const Rectangle<float> dot (p.x - size, p.y - size, size * 2, size * 2);
        const bool lit = e.on && e.bands[(size_t) i].on;
        g.setColour (lit ? colours[i] : look::panelDark);
        g.fillEllipse (dot);
        g.setColour (lit ? look::background : colours[i].withAlpha (0.7f));
        g.drawEllipse (dot.reduced (0.75f), 1.5f);
        g.setFont (look::font (9));
        g.drawText (ClipEq::isCut (i) ? String (i == 0 ? "<" : ">") : String (i), dot, Justification::centred);
    }
    g.setColour (look::dim);
    g.setFont (look::mono (9));
    for (auto f : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 })
        g.drawText (f >= 1000 ? String (f / 1000) + "k" : String (f), Rectangle<float> (xOf (f) - 20, r.getBottom() + 2, 40, 14), Justification::centred);
}
