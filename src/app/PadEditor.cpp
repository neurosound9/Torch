#include "PadEditor.h"
#include "../core/Pads.h"
#include "../core/Slices.h"
#include "../core/Effects.h"
#include "../engine/Warper.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int barHeight = 24, overviewHeight = 20;
constexpr double fewest = 8;            // samples: nothing is shorter, and nothing larger can be seen

const Knob& knob (int k)                { return Effect::find (pads::sampler)->knobs[(size_t) k]; }
String knobName (int k)                 { return "p" + String (k); }

String timeOf (double samples, double rate)
{
    const auto s = samples / jmax (1.0, rate);
    return s < 1 ? String (s * 1000, 2) + " ms" : s < 60 ? String (s, 4) + " s" : String ((int) (s / 60)) + ":" + String (std::fmod (s, 60.0), 3).paddedLeft ('0', 6);
}
}

PadEditor::PadEditor (Session& s) : session (s)
{
    setTooltip ("What the pad plays. Drag its edges, or drag across the sound for a new part. The wheel zooms, with Shift it moves. A click plays it");
    for (auto* c : std::initializer_list<Component*> { &in, &out, &part, &whole })
        addAndMakeVisible (c);
    for (auto* c : std::initializer_list<Component*> { &way, &amount, &beats, &bpm, &onto, &cancel, &clip, &reverse, &warp, &loopBpm })
        addChildComponent (c);
    clip.setToggleState (session.preference ("sliceClip") != "no", dontSendNotification);
    clip.onClick = [this]
    {
        clip.setToggleState (! clip.getToggleState(), dontSendNotification);
        session.setPreference ("sliceClip", clip.getToggleState() ? "yes" : "no");
    };
    reverse.onClick = [this] { gesture = newId(); setValue (SamplerKnob::reverse, reverse.getToggleState() ? 0 : 1); };
    warp.onClick = [this]
    {
        gesture = newId();
        const bool on = ! warp.getToggleState();
        setValue (SamplerKnob::warp, on ? 1 : 0);
        if (auto* e = session.doc().find (insert); on && e != nullptr && e->num ("loopTempo") <= 0)
            findLoopTempo();
    };
    loopBpm.setFont (look::font (12));
    loopBpm.setEditable (true);
    loopBpm.setTooltip ("The tempo of this sound. It was found by itself; click to change it");
    loopBpm.setColour (Label::backgroundColourId, look::control);
    loopBpm.setJustificationType (Justification::centred);
    loopBpm.onTextChange = [this]
    {
        if (const auto bpm = loopBpm.getText().replaceCharacter (',', '.').retainCharacters ("0123456789.").getDoubleValue(); bpm >= 20 && bpm <= 400)
            session.perform ({ Change::set (insert, { { "loopTempo", bpm } }) });
        else
            session.showMessage ("A NUMBER FROM 20 TO 400, PLEASE");
        setUpSwitches();
    };
    in.onClick = [this] { const auto [a, b] = played(); zoom (0.5, a >= from && a <= to ? a : (from + to) / 2); ignoreUnused (b); };
    out.onClick = [this] { zoom (2, (from + to) / 2); };
    whole.onClick = [this] { see (0, (double) length); };
    part.onClick = [this] { const auto [a, b] = played(); const auto room = (b - a) * 0.05; see (a - room, b + room); };
    way.onChange = [this] (int) { setUpBar(); search(); };
    amount.onValueChange = [this]
    {
        if (way.get() == equally)
            pieces = roundToInt (amount.getValue());
        else
            sensitivity = amount.getValue();
        search();
    };
    beats.onClick = [this]
    {
        PopupMenu m;
        for (auto& [text, value] : std::initializer_list<std::pair<const char*, double>> { { "1/32", 0.125 }, { "1/16", 0.25 }, { "1/8", 0.5 }, { "1/4", 1.0 }, { "1/2", 2.0 }, { "1 bar", 4.0 }, { "2 bars", 8.0 } })
            m.addItem (text, true, beatLength == value, [this, v = value] { beatLength = v; setUpBar(); search(); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (beats).withDeletionCheck (*this));
    };
    bpm.setFont (look::font (12));
    bpm.setEditable (true);
    bpm.setTooltip ("The tempo of the sound. Click to change it");
    bpm.setColour (Label::backgroundColourId, look::control);
    bpm.setJustificationType (Justification::centred);
    bpm.onTextChange = [this]
    {
        bpm.setText (String (jlimit (20.0, 400.0, bpm.getText().retainCharacters ("0123456789.").getDoubleValue()), 2), dontSendNotification);
        search();
    };
    onto.onClick = [this]
    {
        const auto [a, b] = played();
        std::vector<std::pair<double, double>> all;
        auto last = a;
        for (auto x : borders)
        {
            all.push_back ({ last / (double) length, (double) x / (double) length });
            last = (double) x;
        }
        all.push_back ({ last / (double) length, b / (double) length });
        const bool wanted = clip.getToggleState();
        const auto known = way.get() == byBeats ? bpm.getText().getDoubleValue() : 0.0;
        stopSlicing();
        if (! onSlice)
            return;
        if (! wanted || known > 0)
            return onSlice (all, wanted ? known : 0);
        // its rhythm in the tempo of the song: for that its own has to be known
        searching.addJob ([safe = SafePointer<PadEditor> (this), all, id = insert, source = session.placeOfSound (file), from = a / rate, to = jmin (b, a + 60 * rate) / rate]
        {
            const auto found = warp::findTempo (source, from, to);
            MessageManager::callAsync ([safe, all, id, found]
            {
                if (safe != nullptr && safe->insert == id && safe->onSlice)
                    safe->onSlice (all, found > 0 ? safe->nearSong (found) : -1);
            });
        });
    };
    cancel.onClick = [this] { stopSlicing(); };
}

PadEditor::~PadEditor()
{
    ++*order;
    searching.removeAllJobs (true, 10000);
}

void PadEditor::show (const String& id, const String& padInsert, int layer, const String& text)
{
    nothing = text;
    pad = padInsert;
    number = layer;
    auto* e = session.doc().find (id);
    const auto now = e != nullptr ? e->str ("sample") : String();
    if (id != insert || now != file || (length == 0 && now.isNotEmpty()))
    {
        if (slicing)
            stopSlicing();
        insert = id;
        file = now;
        length = 0;
        if (auto* r = file.isNotEmpty() ? session.samplesOf (file) : nullptr; r != nullptr && r->lengthInSamples > 0)
        {
            length = r->lengthInSamples;
            rate = r->sampleRate;
            see (0, (double) length);
        }
        waiting = file.isNotEmpty();
        startTimer (200);
    }
    for (auto* b : { &in, &out, &part, &whole })
        b->setVisible (length > 0);
    setUpSwitches();
    if (! isTimerRunning())
        startTimer (40);
    repaint();
}

void PadEditor::setUpSwitches()
{
    auto* e = session.doc().find (insert);
    const bool there = e != nullptr && length > 0 && ! slicing, warped = there && valueOf (SamplerKnob::warp) >= 0.5;
    reverse.setVisible (there);
    reverse.setToggleState (there && valueOf (SamplerKnob::reverse) >= 0.5, dontSendNotification);
    warp.setVisible (there);
    warp.setToggleState (warped, dontSendNotification);
    loopBpm.setVisible (warped);
    if (warped && ! loopBpm.isBeingEdited())
        loopBpm.setText (e->num ("loopTempo") > 0 ? String (e->num ("loopTempo"), 2) + " BPM" : searchesNow ? String ("LOOKING...") : String ("? BPM"), dontSendNotification);
}

double PadEditor::nearSong (double bpm) const
{
    const auto song = session.doc().tempo().bpmAt (session.getBeat());
    while (bpm > 0 && bpm * 1.42 < song)   bpm *= 2;
    while (bpm > song * 1.42)              bpm /= 2;
    return bpm;
}

void PadEditor::findLoopTempo()
{
    const auto [a, b] = played();
    searchesNow = true;
    searching.addJob ([safe = SafePointer<PadEditor> (this), id = insert, source = session.placeOfSound (file), from = a / rate, to = jmin (b, a + 60 * rate) / rate]
    {
        const auto found = warp::findTempo (source, from, to);
        MessageManager::callAsync ([safe, id, found]
        {
            if (safe == nullptr)
                return;
            safe->searchesNow = false;
            auto* e = safe->session.doc().find (id);
            if (e != nullptr && e->num ("loopTempo") <= 0)
            {
                if (found > 0)
                    safe->session.perform ({ Change::set (id, { { "loopTempo", safe->nearSong (found) } }) });
                else
                    safe->session.showMessage ("NO TEMPO FOUND IN THIS SOUND. TYPE IT BESIDE WARP", 6000);
            }
            safe->setUpSwitches();
        });
    });
    setUpSwitches();
}

//============================================================================== the envelope
double PadEditor::valueOf (int k) const
{
    const bool own = std::find (std::begin (SamplerKnob::ofLayer), std::end (SamplerKnob::ofLayer), k) != std::end (SamplerKnob::ofLayer);
    auto* e = session.doc().find (own ? insert : pad);
    return e != nullptr ? knob (k).toValue (e->num (knobName (k).toRawUTF8())) : knob (k).initial;
}

void PadEditor::setValue (int k, double value)
{
    const bool own = std::find (std::begin (SamplerKnob::ofLayer), std::end (SamplerKnob::ofLayer), k) != std::end (SamplerKnob::ofLayer);
    if (const auto id = own ? insert : pad; session.doc().find (id) != nullptr)
        session.perform ({ Change::set (id, { { knobName (k), knob (k).toProportion (jlimit (knob (k).low, knob (k).high, value)) } }) }, gesture);
}

double PadEditor::perSecond() const
{
    auto* e = session.doc().find (insert);
    if (e != nullptr && valueOf (SamplerKnob::warp) >= 0.5 && e->num ("loopTempo") > 0)
        return rate * session.doc().tempo().bpmAt (session.getBeat()) / e->num ("loopTempo");
    return rate * std::pow (2.0, (valueOf (SamplerKnob::pitch) + valueOf (SamplerKnob::fine) / 100) / 12);
}

PadEditor::Shape PadEditor::shape() const
{
    const auto w = waveArea().toFloat();
    const auto [a, b] = played();
    const bool back = valueOf (SamplerKnob::reverse) >= 0.5;
    const auto all = b - a, each = perSecond() / 1000;
    const auto at = [&, a = a, b = b] (double samples) { return xOf (back ? b - samples : a + samples); };
    const auto y = [&] (double level) { return w.getBottom() - 5 - (float) level * (w.getHeight() - 12); };
    const auto attack = jmin (all, valueOf (SamplerKnob::attack) * each), decay = jmin (all, attack + valueOf (SamplerKnob::decay) * each), fade = jmax (0.0, all - valueOf (SamplerKnob::fadeOut) * each);
    const auto level = valueOf (SamplerKnob::sustain) / 100;
    return { { at (0), y (attack > 0 ? 0 : 1) }, { at (attack), y (1) }, { at (decay), y (level) }, { at (fade), y (fade > decay ? level : 1) }, { at (all), y (0) } };
}

double PadEditor::nearZero (double sample) const
{
    auto* reader = session.samplesOf (file);
    return reader == nullptr ? sample : (double) slices::zeroNear (*reader, (int64) std::llround (sample), roundToInt (jlimit (rate * 0.0005, rate * 0.01, (to - from) * 0.01)));
}

/** Until the file is here and its overview has been read. */
void PadEditor::timerCallback()
{
    // where it is played now
    auto now = -1.0;
    if (pad.isNotEmpty() && length > 0)
        if (const auto places = session.engine().samplerPlaces (pad); isPositiveAndBelow (number, (int) places.size()) && places[(size_t) number] >= 0)
            now = places[(size_t) number] * (double) length;
    if (std::exchange (playing, now) != now)
        repaint (waveArea());
    if (! waiting)
    {
        if (getTimerInterval() > 40)
            startTimer (40);
        return;
    }
    if (length == 0 && file.isNotEmpty())
        show (insert, pad, number, nothing);
    const auto* w = length > 0 ? session.waveFor (file) : nullptr;
    if (w != nullptr && w->isReady())
    {
        waiting = false;
    }
    repaint();
}

//==============================================================================
Rectangle<int> PadEditor::overviewArea() const      { return getLocalBounds().reduced (1).removeFromTop (overviewHeight); }
Rectangle<int> PadEditor::waveArea() const          { return getLocalBounds().reduced (1).withTrimmedTop (overviewHeight + 3).withTrimmedBottom (barHeight + 3); }

void PadEditor::resized()
{
    auto bar = getLocalBounds().reduced (1).removeFromBottom (barHeight);
    whole.setBounds (bar.removeFromRight (40).reduced (1, 2));
    part.setBounds (bar.removeFromRight (46).reduced (1, 2));
    in.setBounds (bar.removeFromRight (26).reduced (1, 2));
    out.setBounds (bar.removeFromRight (26).reduced (1, 2));
    bar.removeFromRight (12);
    way.setBounds (bar.removeFromLeft (200).reduced (0, 2));
    bar.removeFromLeft (8);
    amount.setBounds (bar.withWidth (170));
    beats.setBounds (bar.withWidth (64).reduced (0, 2));
    bpm.setBounds (bar.withWidth (70).translated (70, 0).reduced (0, 2));
    cancel.setBounds (bar.removeFromRight (66).reduced (1, 2));
    onto.setBounds (bar.removeFromRight (120).reduced (1, 2));
    clip.setBounds (bar.removeFromRight (46).reduced (1, 2));
    bar = getLocalBounds().reduced (1).removeFromBottom (barHeight).withTrimmedRight (150);
    loopBpm.setBounds (bar.removeFromRight (84).reduced (1, 2));
    warp.setBounds (bar.removeFromRight (52).reduced (1, 2));
    reverse.setBounds (bar.removeFromRight (70).reduced (1, 2));
}

std::pair<double, double> PadEditor::played() const
{
    auto* e = session.doc().find (insert);
    if (e == nullptr || length == 0)
        return { 0.0, (double) length };
    const auto at = [&] (int k) { return std::round (knob (k).toValue (e->num (knobName (k).toRawUTF8())) / 100 * (double) length); };
    const auto a = at (SamplerKnob::start);
    return { a, jmax (a + 1, at (SamplerKnob::end)) };
}

void PadEditor::setPlayed (double a, double b)
{
    if (session.doc().find (insert) == nullptr || length == 0)
        return;
    a = jlimit (0.0, jmax (0.0, (double) length - fewest), std::round (a));
    b = jlimit (a + jmin (fewest, (double) length), (double) length, std::round (b));
    session.perform ({ Change::set (insert, { { knobName (SamplerKnob::start), knob (SamplerKnob::start).toProportion (a / (double) length * 100) },
                                              { knobName (SamplerKnob::end), knob (SamplerKnob::end).toProportion (b / (double) length * 100) } }) }, gesture);
}

void PadEditor::see (double a, double b)
{
    const auto all = (double) jmax ((int64) 1, length);
    const auto n = jlimit (jmin (all, fewest * 2), all, b - a);
    from = jlimit (0.0, all - n, a);
    to = from + n;
    repaint();
}

void PadEditor::zoom (double factor, double around)
{
    const auto left = (around - from) / jmax (1.0, to - from);
    const auto n = jlimit (jmin ((double) length, fewest * 2), (double) jmax ((int64) 1, length), (to - from) * factor);
    see (around - left * n, around - left * n + n);
}

double PadEditor::sampleAt (double x) const     { const auto w = waveArea(); return from + (x - w.getX()) / jmax (1, w.getWidth()) * (to - from); }
float PadEditor::xOf (double sample) const      { const auto w = waveArea(); return (float) (w.getX() + (sample - from) / (to - from) * w.getWidth()); }

int PadEditor::borderAt (float x) const
{
    int best = -1;
    float nearest = 6;
    for (size_t i = 0; i < borders.size(); ++i)
        if (const auto d = std::abs (xOf ((double) borders[i]) - x); d < nearest)
        {
            nearest = d;
            best = (int) i;
        }
    return best;
}

//==============================================================================
void PadEditor::paintWave (Graphics& g, Rectangle<int> r, double a, double b, const std::function<Colour (double)>& colourOf)
{
    auto* reader = session.samplesOf (file);
    const auto* wave = session.waveFor (file);
    if (reader == nullptr || r.isEmpty())
        return;
    const int channels = jlimit (1, 2, (int) reader->numChannels);
    const auto step = (b - a) / r.getWidth();
    const bool close = step < 200;          // then the samples themselves are read
    AudioBuffer<float> samples;
    const auto first = jmax ((int64) 0, (int64) a - 1);
    if (close)
    {
        samples.setSize (channels, (int) jmin (length - first, (int64) (b - a) + 4));
        reader->read (&samples, 0, samples.getNumSamples(), first, true, true);
    }
    for (int c = 0; c < channels; ++c)
    {
        const auto lane = r.toFloat().withHeight ((float) r.getHeight() / (float) channels).translated (0, (float) (r.getHeight() * c) / (float) channels).reduced (0, 2);
        const auto middle = lane.getCentreY(), half = lane.getHeight() / 2;
        g.setColour (look::outline.withAlpha (0.5f));
        g.drawHorizontalLine ((int) middle, lane.getX(), lane.getRight());
        if (step < 1)
        {
            Path p;
            const auto* s = samples.getReadPointer (c);
            for (int i = 0; i < samples.getNumSamples(); ++i)
            {
                const Point<float> at (lane.getX() + (float) (((double) (first + i) - a) / step), middle - jlimit (-1.0f, 1.0f, s[i]) * half);
                i == 0 ? p.startNewSubPath (at) : p.lineTo (at);
                if (step < 0.2)
                {
                    g.setColour (colourOf ((double) (first + i)));
                    g.fillEllipse (Rectangle<float> (5, 5).withCentre (at));
                }
            }
            g.setColour (colourOf ((a + b) / 2));
            g.strokePath (p, PathStrokeType (1.2f));
            continue;
        }
        for (int x = 0; x < r.getWidth(); ++x)
        {
            const auto at = a + x * step;
            float low = 0, high = 0;
            if (close)
            {
                const int i = jlimit (0, samples.getNumSamples() - 1, (int) ((int64) at - first)), n = jmin (samples.getNumSamples() - i, (int) std::ceil (step) + 1);
                const auto range = samples.findMinMax (c, i, n);
                low = range.getStart();
                high = range.getEnd();
            }
            else if (wave != nullptr)
            {
                const auto span = wave->look (c, at, at + step);
                low = span.low;
                high = span.high;
            }
            g.setColour (colourOf (at));
            const auto top = middle - jlimit (-1.0f, 1.0f, high) * half;
            g.drawVerticalLine (r.getX() + x, top, jmax (top + 1, middle - jlimit (-1.0f, 1.0f, low) * half));
        }
    }
}

void PadEditor::paint (Graphics& g)
{
    look::drawPanel (g, getLocalBounds().toFloat(), look::background);
    if (length == 0)
    {
        g.setColour (look::dim);
        g.setFont (look::font (13));
        return g.drawText (file.isNotEmpty() ? String ("THE SOUND IS ON ITS WAY") : nothing, getLocalBounds(), Justification::centred);
    }
    const auto [a, b] = played();
    const auto w = waveArea(), o = overviewArea();
    const Colour shades[] { look::lit, look::dim };
    const auto colourOf = [&, a = a, b = b] (double at)
    {
        if (at < a || at > b)
            return look::faint;
        if (! slicing)
            return look::lit;
        const auto n = std::upper_bound (borders.begin(), borders.end(), (int64) at) - borders.begin();
        return shades[n % 2];
    };
    g.saveState();
    g.reduceClipRegion (w);
    g.setColour (look::panelDark);
    g.fillRect (w);
    if (const auto x1 = xOf (a), x2 = xOf (b); x2 > x1)
    {
        g.setColour (look::panel);
        g.fillRect (Rectangle<float> (x1, (float) w.getY(), x2 - x1, (float) w.getHeight()));
    }
    paintWave (g, w, from, to, colourOf);
    if (slicing)
    {
        g.setFont (look::font (10));
        auto last = a;
        for (size_t i = 0; i <= borders.size(); ++i)
        {
            const auto end = i < borders.size() ? (double) borders[i] : b;
            const auto x1 = xOf (last), x2 = xOf (end);
            if (x2 - x1 > 16)
            {
                g.setColour (look::text);
                g.drawText (String (i + 1), (int) jmax (x1, (float) w.getX()) + 4, w.getY() + 3, 30, 12, Justification::centredLeft);
            }
            if (i < borders.size())
            {
                g.setColour ((int) i == border ? look::lit : look::dim);
                g.fillRect (x2 - 0.75f, (float) w.getY(), 1.5f, (float) w.getHeight());
            }
            last = end;
        }
    }
    if (! slicing)
    {
        const auto s = shape();
        Path line;
        line.startNewSubPath (s.begin);
        line.lineTo (s.top);
        line.lineTo (s.sustain);
        line.lineTo (s.fade);
        line.lineTo (s.end);
        g.setColour (look::warn.withAlpha (0.85f));
        g.strokePath (line, PathStrokeType (1.2f));
        for (auto& [p, h] : { std::pair (s.top, Hold::attack), std::pair (s.sustain, Hold::decay), std::pair (s.fade, Hold::fade) })
        {
            const auto dot = Rectangle<float> (8, 8).withCentre (p);
            g.setColour (hold == h || point == h ? look::lit : look::panelDark);
            g.fillRect (dot);
            g.setColour (look::warn);
            g.drawRect (dot, 1.2f);
        }
    }
    if (playing >= 0)
    {
        g.setColour (look::lit);
        g.fillRect (xOf (playing) - 0.75f, (float) w.getY(), 1.5f, (float) w.getHeight());
    }
    g.setColour (look::text);
    for (const auto& [at, right] : { std::pair (a, false), std::pair (b, true) })
    {
        const auto x = xOf (at);
        g.fillRect (x - 1, (float) w.getY(), 2.0f, (float) w.getHeight());
        Path flag;
        flag.addTriangle (x, (float) w.getY(), x + (right ? -9.0f : 9.0f), (float) w.getY(), x, (float) w.getY() + 9);
        g.fillPath (flag);
    }
    g.restoreState();

    // where one is
    g.setColour (look::panelDark);
    g.fillRect (o);
    paintWave (g, o, 0, (double) length, colourOf);
    const auto x1 = (float) (o.getX() + from / (double) length * o.getWidth()), x2 = (float) (o.getX() + to / (double) length * o.getWidth());
    g.setColour (look::text.withAlpha (0.12f));
    g.fillRect (Rectangle<float> (x1, (float) o.getY(), jmax (3.0f, x2 - x1), (float) o.getHeight()));
    g.setColour (look::text);
    g.drawRect (Rectangle<float> (x1, (float) o.getY(), jmax (3.0f, x2 - x1), (float) o.getHeight()), 1);

    auto bar = getLocalBounds().reduced (1).removeFromBottom (barHeight).withTrimmedRight (150);
    g.setFont (look::font (11));
    if (slicing)
    {
        g.setColour (look::dim);
        g.drawText (searchesNow ? String ("LOOKING...") : String (borders.size() + 1) + (borders.empty() ? " PIECE" : " PIECES"), amount.getRight() + 8, bar.getY(), 90, bar.getHeight(), Justification::centredLeft);
        return;
    }
    bar.removeFromLeft (8);
    bar.setRight (reverse.getX() - 4);
    g.reduceClipRegion (bar);
    if (point != Hold::none || hold == Hold::attack || hold == Hold::decay || hold == Hold::fade)
    {
        const auto h = hold != Hold::none ? hold : point;
        const auto text = h == Hold::attack ? "ATTACK  " + knob (SamplerKnob::attack).text (knob (SamplerKnob::attack).toProportion (valueOf (SamplerKnob::attack)))
                        : h == Hold::fade ? "FADE OUT  " + knob (SamplerKnob::fadeOut).text (knob (SamplerKnob::fadeOut).toProportion (valueOf (SamplerKnob::fadeOut)))
                                          : "DECAY  " + knob (SamplerKnob::decay).text (knob (SamplerKnob::decay).toProportion (valueOf (SamplerKnob::decay))) + "     SUSTAIN  " + knob (SamplerKnob::sustain).text (knob (SamplerKnob::sustain).toProportion (valueOf (SamplerKnob::sustain)));
        g.setColour (look::text);
        return g.drawText (text, bar, Justification::centredLeft);
    }
    for (auto& [label, value] : { std::pair ("START", timeOf (a, rate)), std::pair ("END", timeOf (b, rate)), std::pair ("LENGTH", timeOf (b - a, rate) + "  (" + String ((int64) (b - a)) + " samples)") })
    {
        g.setColour (look::dim);
        g.drawText (label, bar.removeFromLeft (48), Justification::centredLeft);
        g.setColour (look::text);
        g.drawText (value, bar.removeFromLeft (label[0] == 'L' ? 230 : 96), Justification::centredLeft);
    }
}

//==============================================================================
PadEditor::Hold PadEditor::pointAt (Point<float> p) const
{
    if (slicing || length == 0)
        return Hold::none;
    const auto s = shape();
    auto best = Hold::none;
    float nearest = 8;
    // where they lie on each other: the attack at the left, the fade at the right
    for (auto& [at, h] : { std::pair (s.top, Hold::attack), std::pair (s.fade, Hold::fade), std::pair (s.sustain, Hold::decay) })
        if (const auto d = p.getDistanceFrom (at); d < nearest)
        {
            nearest = d;
            best = h;
        }
    return best;
}

void PadEditor::mouseExit (const MouseEvent&)
{
    if (std::exchange (point, Hold::none) != Hold::none)
        repaint();
}

void PadEditor::mouseMove (const MouseEvent& e)
{
    const auto x = e.position.x;
    if (length == 0)
        return setMouseCursor (onLoad ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
    const auto [a, b] = played();
    if (const auto h = waveArea().contains (e.getPosition()) ? pointAt (e.position) : Hold::none; std::exchange (point, h) != h)
        repaint();
    if (point != Hold::none)
        return setMouseCursor (MouseCursor::PointingHandCursor);
    const auto now = slicing && waveArea().contains (e.getPosition()) ? borderAt (x) : -1;
    const bool edge = ! slicing && waveArea().contains (e.getPosition()) && jmin (std::abs (xOf (a) - x), std::abs (xOf (b) - x)) < 7;
    setMouseCursor (now >= 0 || edge ? MouseCursor::LeftRightResizeCursor : overviewArea().contains (e.getPosition()) ? MouseCursor::DraggingHandCursor
                    : ! slicing && waveArea().contains (e.getPosition()) ? MouseCursor::IBeamCursor : MouseCursor::NormalCursor);
    if (std::exchange (border, now) != now)
        repaint();
}

void PadEditor::mouseDown (const MouseEvent& e)
{
    hold = Hold::none;
    moved = false;
    if (length == 0)
        return;
    gesture = newId();
    if (overviewArea().contains (e.getPosition()))
    {
        hold = Hold::overview;
        return mouseDrag (e);
    }
    if (! waveArea().contains (e.getPosition()))
        return;
    const auto x = e.position.x;
    if (slicing)
    {
        border = borderAt (x);
        if (border >= 0 && e.mods.isPopupMenu())
        {
            borders.erase (borders.begin() + border);
            border = -1;
            return repaint();
        }
        if (border >= 0)
            hold = Hold::border;
    }
    else
    {
        const auto [a, b] = played();
        const auto toStart = std::abs (xOf (a) - x), toEnd = std::abs (xOf (b) - x);
        hold = jmin (toStart, toEnd) >= 7 ? Hold::range : toStart < toEnd ? Hold::start : Hold::end;
        if (const auto h = pointAt (e.position); h != Hold::none)
            hold = h;
        grabbed = sampleAt (x);
    }
    if (hold != Hold::none)
        beginDragAutoRepeat (30);
}

void PadEditor::mouseDrag (const MouseEvent& e)
{
    if (hold == Hold::none)
        return;
    if (hold == Hold::overview)
    {
        const auto o = overviewArea();
        const auto at = (double) (e.x - o.getX()) / jmax (1, o.getWidth()) * (double) length, half = (to - from) / 2;
        return see (at - half, at + half);
    }
    if (! moved && e.getDistanceFromDragStart() < 3)
        return;
    moved = true;
    // beyond the edge the sound moves along
    const auto w = waveArea();
    if (const auto past = e.x < w.getX() ? e.x - w.getX() : e.x > w.getRight() ? e.x - w.getRight() : 0; past != 0)
    {
        const auto by = jlimit (-1.0, 1.0, past / 100.0) * (to - from) * 0.05;
        see (from + by, to + by);
    }
    // cut where the wave crosses the middle, or it clicks. With Ctrl exactly where the mouse is
    const auto there = sampleAt (jlimit (w.getX(), w.getRight(), e.x));
    const auto at = e.mods.isCommandDown() || hold == Hold::attack || hold == Hold::decay || hold == Hold::fade ? there : nearZero (there);
    const auto [a, b] = played();
    const bool back = valueOf (SamplerKnob::reverse) >= 0.5;
    const auto since = [&, a = a, b = b] { return (back ? b - at : at - a) / perSecond() * 1000; };       // ms
    switch (hold)
    {
        case Hold::attack:  setValue (SamplerKnob::attack, jmax (0.0, since()));   break;
        case Hold::fade:    setValue (SamplerKnob::fadeOut, jmax (0.0, (b - a) / perSecond() * 1000 - since()));    break;
        case Hold::decay:
            setValue (SamplerKnob::decay, jmax (1.0, since() - valueOf (SamplerKnob::attack)));
            setValue (SamplerKnob::sustain, (w.getBottom() - 5 - e.position.y) / (float) (w.getHeight() - 12) * 100);
            break;
        case Hold::start:   setPlayed (jmin (at, b - fewest), b);               break;
        case Hold::end:     setPlayed (a, jmax (at, a + fewest));               break;
        case Hold::range:
        {
            const auto first = e.mods.isCommandDown() ? grabbed : nearZero (grabbed);
            setPlayed (jmin (first, at), jmax (first, at));
            break;
        }
        case Hold::border:
            if (isPositiveAndBelow (border, (int) borders.size()))
            {
                const auto low = (border > 0 ? borders[(size_t) border - 1] : (int64) a) + (int64) fewest;
                const auto high = (border + 1 < (int) borders.size() ? borders[(size_t) border + 1] : (int64) b) - (int64) fewest;
                borders[(size_t) border] = jlimit (low, jmax (low, high), (int64) std::llround (at));
            }
            break;
        case Hold::overview: case Hold::none: break;
    }
    repaint();
}

void PadEditor::mouseUp (const MouseEvent& e)
{
    const auto held = std::exchange (hold, Hold::none);
    if (length == 0)
    {
        if (e.mouseWasClicked() && ! e.mods.isPopupMenu() && onLoad)
            onLoad();
        return;
    }
    if (moved || held == Hold::overview || held == Hold::border || held == Hold::attack || held == Hold::decay || held == Hold::fade || e.mods.isPopupMenu() || ! waveArea().contains (e.getPosition()) || e.getNumberOfClicks() > 1 || ! onListen)
        return;
    // a click: this piece, or the part that is played
    auto [a, b] = played();
    if (slicing)
    {
        const auto at = (int64) sampleAt (e.position.x);
        const auto i = std::upper_bound (borders.begin(), borders.end(), at);
        if (i != borders.begin())   a = (double) *(i - 1);
        if (i != borders.end())     b = (double) *i;
    }
    onListen (a / rate, (b - a) / rate);
}

void PadEditor::mouseDoubleClick (const MouseEvent& e)
{
    if (length == 0 || ! waveArea().contains (e.getPosition()))
        return;
    if (! slicing)
        return part.onClick();
    if (const auto i = borderAt (e.position.x); i >= 0)
        borders.erase (borders.begin() + i);
    else if (const auto [a, b] = played(); (int) borders.size() < slices::mostPieces - 1)
        if (const auto at = (int64) std::llround (sampleAt (e.position.x)); (double) at > a + fewest && (double) at < b - fewest)
            borders.insert (std::upper_bound (borders.begin(), borders.end(), at), at);
    border = -1;
    repaint();
}

void PadEditor::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    if (length == 0)
        return;
    if (e.mods.isShiftDown() || std::abs (w.deltaX) > std::abs (w.deltaY))
    {
        const auto by = -(std::abs (w.deltaX) > std::abs (w.deltaY) ? w.deltaX : w.deltaY) * (to - from) * 0.5;
        return see (from + by, to + by);
    }
    zoom (std::exp (-w.deltaY * 1.6), waveArea().contains (e.getPosition()) ? sampleAt (e.position.x) : (from + to) / 2);
}

void PadEditor::mouseMagnify (const MouseEvent& e, float scale)
{
    if (length > 0 && scale > 0)
        zoom (1 / scale, sampleAt (e.position.x));
}

//==============================================================================
void PadEditor::slice (Way w)
{
    if (length == 0)
        return;
    slicing = true;
    bpm.setText (String (session.doc().tempo().bpmAt (0), 2), dontSendNotification);
    bpmFound = 0;
    borders.clear();
    way.set (w);
    setUpBar();
    part.onClick();
    search();
}

void PadEditor::stopSlicing()
{
    slicing = false;
    ++*order;
    searchesNow = false;
    borders.clear();
    border = -1;
    setUpBar();
    repaint();
}

void PadEditor::setUpBar()
{
    way.setVisible (slicing);
    onto.setVisible (slicing);
    cancel.setVisible (slicing);
    clip.setVisible (slicing);
    setUpSwitches();
    amount.setVisible (slicing && way.get() != byBeats);
    beats.setVisible (slicing && way.get() == byBeats);
    bpm.setVisible (slicing && way.get() == byBeats);
    if (way.get() == equally)
    {
        amount.setTooltip ("How many pieces");
        amount.setRange (2, 64, 1);
        amount.setValue (pieces, dontSendNotification);
    }
    else
    {
        amount.setTooltip ("To the right it also cuts at quiet attacks");
        amount.setRange (0, 1);
        amount.setValue (sensitivity, dontSendNotification);
    }
    beats.setButtonText (beatLength >= 4 ? String (roundToInt (beatLength / 4)) + (beatLength > 4 ? " BARS" : " BAR") : "1/" + String (roundToInt (4 / beatLength)));
}

void PadEditor::search()
{
    if (! slicing || length == 0)
        return;
    const auto mine = ++*order;
    const auto [a, b] = played();
    border = -1;
    if (way.get() == equally)
        borders = slices::equal ((int64) a, (int64) b, pieces);
    else if (way.get() == byBeats && bpmFound != 0)
        borders = slices::every ((int64) a, (int64) b, rate * 60 / jmax (20.0, bpm.getText().getDoubleValue()) * beatLength);
    else
    {
        // both take a moment with a long file
        searchesNow = true;
        searching.addJob ([safe = SafePointer<PadEditor> (this), counts = order, mine, source = session.placeOfSound (file), a = a, b = b, s = sensitivity, r = rate, attacks = way.get() == byAttacks]
        {
            if (*counts != mine)
                return;
            std::vector<int64> found;
            double tempo = 0;
            AudioFormatManager formats;
            formats.registerBasicFormats();
            if (attacks)
            {
                if (const std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (source)); reader != nullptr)
                    found = slices::attacks (*reader, (int64) a, (int64) b, s);
            }
            else
                tempo = warp::findTempo (source, a / r, jmin (b, a + 60 * r) / r);
            MessageManager::callAsync ([safe, counts, mine, found, tempo, attacks]
            {
                if (safe == nullptr || *counts != mine)
                    return;
                safe->searchesNow = false;
                if (attacks)
                    safe->borders = found;
                else
                {
                    safe->bpmFound = 1;
                    if (tempo > 0)
                        safe->bpm.setText (String (tempo, 2), dontSendNotification);
                    safe->search();
                }
                safe->repaint();
            });
        });
    }
    repaint();
}
