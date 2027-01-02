#include "PadEditor.h"
#include "../core/Pads.h"
#include "../core/Slices.h"
#include "../core/Effects.h"
#include "../engine/Warper.h"
#include "Touch.h"
#include "TrackTools.h"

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
    setTooltip ("What the pad plays. Drag its edges. In the upper half drag across the sound for a new part, in the lower half move the part. Shift and a click makes it longer or shorter. The wheel zooms, with Shift it moves. A click plays it. A double-click sets a warp marker: pull it to the beat, and the sound is stretched on both sides");
    for (auto* c : std::initializer_list<Component*> { &in, &out, &part, &whole })
        addAndMakeVisible (c);
    for (auto* c : std::initializer_list<Component*> { &way, &amount, &beats, &bpm, &onto, &cancel, &clip, &reverse, &warp })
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
    in.onClick = [this] { const auto a = placeOf (played().first); zoom (0.5, a >= from && a <= to ? a : (from + to) / 2); };
    out.onClick = [this] { zoom (2, (from + to) / 2); };
    whole.onClick = [this] { see (0, placesInAll()); };
    part.onClick = [this] { const auto a = placeOf (played().first), b = placeOf (played().second), room = (b - a) * 0.05; see (a - room, b + room); };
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
        lay.clear();
        reference = 0;
        wanted.clear();
        if (auto* r = file.isNotEmpty() ? session.samplesOf (file) : nullptr; r != nullptr && r->lengthInSamples > 0)
        {
            length = r->lengthInSamples;
            rate = r->sampleRate;
            layOut();
            see (0, placesInAll());
        }
        waiting = file.isNotEmpty();
        startTimer (200);
    }
    for (auto* b : { &in, &out, &part, &whole })
        b->setVisible (length > 0);
    setUpSwitches();
    layOut();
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
    repaint();
}

double PadEditor::nearSong (double bpm) const
{
    const auto song = tempoOfSong();
    while (bpm > 0 && bpm * 1.42 < song)   bpm *= 2;
    while (bpm > song * 1.42)              bpm /= 2;
    return bpm;
}

double PadEditor::tempoOfSong() const       { return jlimit (pads::slowest, pads::fastest, session.doc().tempo().bpmAt (session.getBeat())); }

/** Its own if it has one that can be found, or else that of the song. */
void PadEditor::findLoopTempo()
{
    if (searchesNow)
        return;
    const auto [a, b] = played();
    searchesNow = true;
    searching.addJob ([safe = SafePointer<PadEditor> (this), id = insert, step = gesture, source = session.placeOfSound (file), from = a / rate, to = jmin (b, a + 60 * rate) / rate]
    {
        const auto found = warp::findTempo (source, from, to);
        MessageManager::callAsync ([safe, id, step, found]
        {
            if (safe == nullptr)
                return;
            safe->searchesNow = false;
            auto* e = safe->session.doc().find (id);
            if (e != nullptr && e->num ("loopTempo") <= 0)
                safe->session.perform ({ Change::set (id, { { "loopTempo", found > 0 ? safe->nearSong (found) : safe->tempoOfSong() } }) }, step);
            if (safe->insert == id)
                for (auto at : std::exchange (safe->wanted, {}))
                    safe->addMark (at);
            safe->setUpSwitches();
            // another sound was chosen meanwhile, and a marker waits there
            if (! safe->wanted.empty())
                safe->findLoopTempo();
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

std::vector<std::pair<double, double>> PadEditor::speeds() const
{
    const auto [a, b] = played();
    if (! canMark())
        return { { b - a, rate * std::pow (2.0, (valueOf (SamplerKnob::pitch) + valueOf (SamplerKnob::fine) / 100) / 12) } };
    const auto song = session.doc().tempo().bpmAt (session.getBeat());
    std::vector<std::pair<double, double>> out;
    auto last = a;
    const auto upTo = [&] (double end)
    {
        if (end > last)
            out.push_back ({ end - last, rate * song / tempoAt (last) });
        last = jmax (last, end);
    };
    for (auto& m : marks())
        upTo (jmin (b, m.at * (double) length));
    upTo (b);
    if (valueOf (SamplerKnob::reverse) >= 0.5)
        std::reverse (out.begin(), out.end());
    return out;
}

double PadEditor::secondsTo (double samples) const
{
    double seconds = 0;
    for (auto& [n, fast] : speeds())
    {
        seconds += jlimit (0.0, n, samples) / fast;
        samples -= n;
    }
    return seconds;
}

double PadEditor::samplesTo (double seconds) const
{
    double samples = 0;
    for (auto& [n, fast] : speeds())
    {
        samples += jlimit (0.0, n, seconds * fast);
        seconds -= n / fast;
    }
    return samples;
}

//============================================================================== its tempo, and where that changes
bool PadEditor::isWarped() const    { return session.doc().find (insert) != nullptr && length > 0 && ! slicing && valueOf (SamplerKnob::warp) >= 0.5; }
bool PadEditor::canMark() const     { return isWarped() && session.doc().find (insert)->num ("loopTempo") > 0; }

std::vector<pads::TempoMark> PadEditor::marks() const       { return canMark() ? pads::tempoMarksOf (session.doc().find (insert)->str ("tempoMarks")) : std::vector<pads::TempoMark>(); }

std::vector<pads::TempoMark> PadEditor::tempi() const
{
    if (! isWarped())
        return {};
    auto all = marks();
    // it stands where the part begins, unless that has a mark already
    const auto begins = played().first / (double) length;
    all.insert (all.begin(), { ! all.empty() && all.front().at <= begins ? 0.0 : begins, session.doc().find (insert)->num ("loopTempo") });
    return all;
}

void PadEditor::setMarks (std::vector<pads::TempoMark> all)
{
    if (! canMark())
        return;
    session.perform ({ Change::set (insert, { { "tempoMarks", pads::textOf (all) } }) }, gesture);
    layOut();
    repaint();
}

void PadEditor::wantMark (double sample)
{
    if (session.doc().find (insert) == nullptr || slicing || length == 0 || session.mayNot())
        return;
    if (! isWarped())
        setValue (SamplerKnob::warp, 1);
    if (canMark())
        return addMark (sample);
    wanted.push_back (sample);
    findLoopTempo();
}

void PadEditor::dragMark (int i, double place)
{
    auto all = marks();
    if (! isPositiveAndBelow (i - 1, (int) all.size()))
        return;
    const auto n = (size_t) i - 1;
    const auto here = all[n].at * (double) length;
    // the neighbours stay where they are, and so do the edges of the part
    auto left = n > 0 ? all[n - 1].at * (double) length : 0.0, right = n + 1 < all.size() ? all[n + 1].at * (double) length : (double) length;
    for (const auto edge : { played().first, played().second })
    {
        if (edge < here)    left = jmax (left, edge);
        if (edge > here)    right = jmin (right, edge);
    }
    const auto before = here - left, after = right - here, first = placeOf (left), last = placeOf (right);
    if (before < 1 || after < 1 || reference <= 0)
        return;
    const auto low = jmax (first + before * pads::slowest / reference, last - after * pads::fastest / reference);
    const auto high = jmin (first + before * pads::fastest / reference, last - after * pads::slowest / reference);
    if (low > high)
        return;
    place = jlimit (low, high, place);
    const auto bpm = jlimit (pads::slowest, pads::fastest, (place - first) / before * reference);
    all[n].bpm = jlimit (pads::slowest, pads::fastest, (last - place) / after * reference);
    Props p;
    if (n > 0)  all[n - 1].bpm = bpm;
    else        p["loopTempo"] = bpm;
    p["tempoMarks"] = pads::textOf (all);
    session.perform ({ Change::set (insert, p) }, gesture);
    layOut();
    repaint();
}

std::pair<double, double> PadEditor::beatLines() const
{
    if (! canMark() || reference <= 0)
        return { 0.0, 0.0 };
    const auto pixel = (to - from) / jmax (1, waveArea().getWidth());
    auto step = 60 * rate / reference / 8;
    while (step < 14 * pixel)
        step *= 2;
    return { placeOf (valueOf (SamplerKnob::reverse) >= 0.5 ? played().second : played().first), step };
}

PadEditor::Lay PadEditor::layNow() const
{
    const auto all = marks();
    if (all.empty() || reference <= 0)
        return { { 0.0, 0.0 }, { (double) length, (double) length } };
    Lay out { { 0.0, 0.0 } };
    auto bpm = session.doc().find (insert)->num ("loopTempo");
    for (size_t i = 0; i <= all.size(); ++i)
    {
        const auto at = i < all.size() ? all[i].at * (double) length : (double) length;
        out.push_back ({ at, out.back().second + (at - out.back().first) * bpm / reference });
        if (i < all.size())
            bpm = all[i].bpm;
    }
    return out;
}

void PadEditor::layOut()
{
    if (length == 0)
        return;
    if (auto* e = session.doc().find (insert); e != nullptr && (marks().empty() || reference <= 0))
        reference = e->num ("loopTempo");
    auto now = layNow();
    if (now == lay)
        return;
    const auto a = sampleOf (from), b = sampleOf (to), edge = placeOf (played().first);
    const bool first = lay.empty();
    lay = std::move (now);
    if (first)
        return;
    if (hold != Hold::mark)
        return see (placeOf (a), placeOf (b));
    // in the hand nothing else may move, even if there is a gap at the end now
    const auto by = placeOf (played().first) - edge;
    from += by;
    to += by;
}

/** Along the lines between these points, and straight on beyond them. */
static double along (const std::vector<std::pair<double, double>>& points, double x, bool back)
{
    if (points.size() < 2)
        return x;
    const auto in = [back] (auto& p) { return back ? p.second : p.first; };
    const auto out = [back] (auto& p) { return back ? p.first : p.second; };
    size_t i = 1;
    while (i + 1 < points.size() && x > in (points[i]))
        ++i;
    const auto& p = points[i - 1];
    const auto& q = points[i];
    return in (q) <= in (p) ? out (p) : out (p) + (x - in (p)) * (out (q) - out (p)) / (in (q) - in (p));
}

double PadEditor::placeOf (double sample) const     { return along (lay, sample, false); }
double PadEditor::sampleOf (double place) const     { return along (lay, place, true); }
double PadEditor::placesInAll() const               { return lay.empty() ? (double) length : lay.back().second; }

double PadEditor::tempoAt (double sample) const
{
    auto* e = session.doc().find (insert);
    auto bpm = e != nullptr ? e->num ("loopTempo") : 0.0;
    for (auto& m : marks())
        if (m.at * (double) length <= sample)
            bpm = m.bpm;
    return bpm;
}

Rectangle<float> PadEditor::signOf (const pads::TempoMark& m) const     { return { xOf (m.at * (double) length), (float) waveArea().getBottom() - 15, 44, 14 }; }

int PadEditor::markAt (Point<float> p) const
{
    int best = -1;
    float nearest = 5;
    const auto all = tempi();
    for (size_t i = 0; i < all.size(); ++i)
    {
        // of the first one only the sign: where it stands, the edge of the part is moved
        const auto d = signOf (all[i]).contains (p) ? 0.0f : i == 0 ? 100.0f : std::abs (xOf (all[i].at * (double) length) - p.x);
        if (d < nearest || d == 0)
        {
            nearest = d;
            best = (int) i;
        }
    }
    return best;
}

/** It changes nothing until it gets another tempo. */
void PadEditor::addMark (double sample)
{
    auto all = marks();
    const auto at = sample / (double) length;
    if (! canMark() || at <= 0 || at >= 1)
        return;
    if ((int) all.size() >= pads::mostTempoMarks)
        return session.showMessage ("NO MORE THAN " + String (pads::mostTempoMarks) + " WARP MARKERS IN ONE SOUND");
    all.push_back ({ at, tempoAt (sample) });
    std::sort (all.begin(), all.end(), [] (auto& x, auto& y) { return x.at < y.at; });
    setMarks (all);
}

void PadEditor::deleteMark (int i)
{
    auto all = marks();
    if (! isPositiveAndBelow (i - 1, (int) all.size()))
        return;
    all.erase (all.begin() + i - 1);
    mark = -1;
    setMarks (all);
}

void PadEditor::setMarkTempo (int i, double bpm)
{
    if (bpm < pads::slowest || bpm > pads::fastest)
        return session.showMessage ("A TEMPO FROM 20 TO 400, PLEASE");
    gesture = newId();
    if (i == 0 && isWarped())
    {
        session.perform ({ Change::set (insert, { { "loopTempo", bpm } }) }, gesture);
        layOut();
        return repaint();
    }
    auto all = marks();
    if (! isPositiveAndBelow (i - 1, (int) all.size()))
        return;
    all[(size_t) i - 1].bpm = bpm;
    setMarks (all);
}

std::pair<double, double> PadEditor::reach (int i) const
{
    const auto all = tempi();
    if (! isPositiveAndBelow (i, (int) all.size()))
        return {};
    const auto end = played().second;
    return { all[(size_t) i].at * (double) length, i + 1 < (int) all.size() ? jmin (end, all[(size_t) i + 1].at * (double) length) : end };
}

void PadEditor::findMarkTempo (int i)
{
    const auto all = tempi();
    const auto [start, end] = reach (i);
    if (end <= start)
        return;
    searching.addJob ([safe = SafePointer<PadEditor> (this), id = insert, i, at = all[(size_t) i].at, source = session.placeOfSound (file), a = start / rate, b = jmin (end, start + 60 * rate) / rate]
    {
        const auto found = warp::findTempo (source, a, b);
        MessageManager::callAsync ([safe, id, i, at, found]
        {
            if (safe == nullptr || safe->insert != id)
                return;
            // it can have been moved or deleted meanwhile
            if (const auto now = safe->tempi(); i >= (int) now.size() || std::abs (now[(size_t) i].at - at) > 1.0e-9)
                return;
            if (found > 0)
                safe->setMarkTempo (i, safe->nearSong (found));
            else
                safe->session.showMessage ("NO TEMPO FOUND THERE. TYPE IT", 6000);
        });
    });
}

void PadEditor::showMarkMenu (int i)
{
    const auto all = tempi();
    if (! isPositiveAndBelow (i, (int) all.size()))
        return;
    const auto now = all[(size_t) i].bpm;
    const auto [start, end] = reach (i);
    PopupMenu menu;
    menu.addSectionHeader (now > 0 ? "From here on: " + String (now, 2) + " BPM" : String ("Its tempo is not known"));
    menu.addItem ("Tempo...", [safe = SafePointer<PadEditor> (this), i, now]
    {
        if (safe != nullptr)
            askForName ("Tempo of the sound from here on", now > 0 ? String (now, 2) : String(), [safe, i] (const String& text)
            {
                if (safe != nullptr)
                    safe->setMarkTempo (i, text.replaceCharacter (',', '.').getDoubleValue());
            });
    });
    menu.addItem ("Find its tempo", [this, i] { findMarkTempo (i); });
    menu.addItem ("The tempo of the song, " + String (tempoOfSong(), 2) + " BPM", true, std::abs (tempoOfSong() - now) < 0.01, [this, i] { setMarkTempo (i, tempoOfSong()); });
    // the part up to the next one is so many beats long
    PopupMenu lasts;
    for (auto beats : { 1, 2, 3, 4, 6, 8, 12, 16, 32 })
    {
        const auto bpm = end > start ? beats * 60 * rate / (end - start) : 0.0;
        const bool fits = bpm >= pads::slowest && bpm <= pads::fastest;
        lasts.addItem (String (beats) + (beats == 1 ? " beat" : " beats") + (fits ? "   (" + String (bpm, 1) + " BPM)" : String()), fits, std::abs (bpm - now) < 0.01, [this, i, bpm] { setMarkTempo (i, bpm); });
    }
    menu.addSubMenu (i + 1 < (int) all.size() ? "Up to the next marker it lasts" : "Up to the end it lasts", lasts, end > start);
    menu.addItem ("Twice as fast", now > 0 && now * 2 <= pads::fastest, false, [this, i, now] { setMarkTempo (i, now * 2); });
    menu.addItem ("Half as fast", now / 2 >= pads::slowest, false, [this, i, now] { setMarkTempo (i, now / 2); });
    menu.addSeparator();
    menu.addItem ("Delete", i > 0, false, [this, i] { gesture = newId(); deleteMark (i); });
    menu.addItem ("Delete all markers", all.size() > 1, false, [this] { gesture = newId(); setMarks ({}); });
    menu.showMenuAsync (touch::menuHere().withDeletionCheck (*this));
}

PadEditor::Shape PadEditor::shape() const
{
    const auto w = waveArea().toFloat();
    const auto [a, b] = played();
    const bool back = valueOf (SamplerKnob::reverse) >= 0.5;
    const auto all = b - a;
    const auto at = [&, a = a, b = b] (double samples) { return xOf (back ? b - samples : a + samples); };
    const auto y = [&] (double level) { return w.getBottom() - 5 - (float) level * (w.getHeight() - 12); };
    const auto rises = valueOf (SamplerKnob::attack) / 1000;
    const auto attack = samplesTo (rises), decay = samplesTo (rises + valueOf (SamplerKnob::decay) / 1000), fade = samplesTo (jmax (0.0, secondsTo (all) - valueOf (SamplerKnob::fadeOut) / 1000));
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
    const auto all = jmax (1.0, placesInAll());
    const auto n = jlimit (jmin (all, fewest * 2), all, b - a);
    from = jlimit (0.0, all - n, a);
    to = from + n;
    repaint();
}

void PadEditor::zoom (double factor, double around)
{
    const auto left = (around - from) / jmax (1.0, to - from);
    const auto n = jlimit (jmin (placesInAll(), fewest * 2), jmax (1.0, placesInAll()), (to - from) * factor);
    see (around - left * n, around - left * n + n);
}

double PadEditor::placeAt (double x) const      { const auto w = waveArea(); return from + (x - w.getX()) / jmax (1, w.getWidth()) * (to - from); }
double PadEditor::sampleAt (double x) const     { return sampleOf (placeAt (x)); }
float PadEditor::xOf (double sample) const      { const auto w = waveArea(); return (float) (w.getX() + (placeOf (sample) - from) / (to - from) * w.getWidth()); }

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
/** From a to b, as places. The colour is asked for with samples. */
void PadEditor::paintWave (Graphics& g, Rectangle<int> r, double a, double b, const std::function<Colour (double)>& colourOf)
{
    auto* reader = session.samplesOf (file);
    const auto* wave = session.waveFor (file);
    if (reader == nullptr || r.isEmpty())
        return;
    const int channels = jlimit (1, 2, (int) reader->numChannels);
    const auto step = (b - a) / r.getWidth();
    const auto firstSample = jmax (0.0, sampleOf (a)), lastSample = jmin ((double) length, sampleOf (b));
    const bool close = (lastSample - firstSample) / r.getWidth() < 200;          // then the samples themselves are read
    AudioBuffer<float> samples;
    const auto first = jmax ((int64) 0, (int64) firstSample - 1);
    if (close)
    {
        samples.setSize (channels, (int) jmax ((int64) 1, jmin (length - first, (int64) (lastSample - firstSample) + 4)));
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
                const Point<float> at (lane.getX() + (float) ((placeOf ((double) (first + i)) - a) / step), middle - jlimit (-1.0f, 1.0f, s[i]) * half);
                i == 0 ? p.startNewSubPath (at) : p.lineTo (at);
                if (step < 0.2)
                {
                    g.setColour (colourOf ((double) (first + i)));
                    g.fillEllipse (Rectangle<float> (5, 5).withCentre (at));
                }
            }
            g.setColour (colourOf (sampleOf ((a + b) / 2)));
            g.strokePath (p, PathStrokeType (1.2f));
            continue;
        }
        for (int x = 0; x < r.getWidth(); ++x)
        {
            const auto at = sampleOf (a + x * step), next = sampleOf (a + (x + 1) * step);
            if (at < 0 || at >= (double) length)
                continue;
            float low = 0, high = 0;
            if (close)
            {
                const int i = jlimit (0, samples.getNumSamples() - 1, (int) ((int64) at - first)), n = jmin (samples.getNumSamples() - i, (int) std::ceil (next - at) + 1);
                const auto range = samples.findMinMax (c, i, n);
                low = range.getStart();
                high = range.getEnd();
            }
            else if (wave != nullptr)
            {
                const auto span = wave->look (c, at, next);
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
    if (const auto [origin, step] = beatLines(); step > 0)
    {
        // the beats of the song, counted from where it begins
        const auto beat = 60 * rate / reference;
        for (auto i = (int64) std::ceil ((from - origin) / step); origin + (double) i * step <= to; ++i)
        {
            const auto beats = std::abs ((double) i * step / beat);
            const auto on = [beats] (double n) { return std::abs (beats / n - std::round (beats / n)) < 1.0e-6; };
            g.setColour (look::dim.withAlpha (on (4) ? 0.5f : on (1) ? 0.3f : 0.13f));
            g.drawVerticalLine (w.getX() + roundToInt ((origin + (double) i * step - from) / (to - from) * w.getWidth()), (float) w.getY(), (float) w.getBottom());
        }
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
    const auto speedsHere = tempi();
    for (size_t i = 0; i < speedsHere.size(); ++i)
    {
        const auto sign = signOf (speedsHere[i]);
        const bool lit = (int) i == mark;
        g.setColour (lit ? look::lit : look::good);
        if (i > 0)
            g.fillRect (sign.getX() - 0.75f, (float) w.getY(), 1.5f, (float) w.getHeight());
        g.fillRect (sign);
        g.setColour (look::panelDark);
        g.setFont (look::font (10));
        g.drawText (speedsHere[i].bpm > 0 ? String (speedsHere[i].bpm, 2) : String (searchesNow ? "..." : "? BPM"), sign, Justification::centred);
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
    paintWave (g, o, 0, placesInAll(), colourOf);
    const auto x1 = (float) (o.getX() + from / placesInAll() * o.getWidth()), x2 = (float) (o.getX() + to / placesInAll() * o.getWidth());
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

bool PadEditor::canMoveFrom (Point<float> p) const
{
    const auto [a, b] = played();
    const auto at = sampleAt (p.x);
    return ! slicing && at > a && at < b && b - a < (double) length && p.y > (float) waveArea().getCentreY();
}

void PadEditor::mouseExit (const MouseEvent&)
{
    if (std::exchange (point, Hold::none) != Hold::none || std::exchange (mark, -1) >= 0)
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
    if (const auto m = point == Hold::none && waveArea().contains (e.getPosition()) ? markAt (e.position) : -1; std::exchange (mark, m) != m)
        repaint();
    if (mark >= 0)
        return setMouseCursor (MouseCursor::LeftRightResizeCursor);
    if (point != Hold::none)
        return setMouseCursor (MouseCursor::PointingHandCursor);
    const auto now = slicing && waveArea().contains (e.getPosition()) ? borderAt (x) : -1;
    const bool edge = ! slicing && waveArea().contains (e.getPosition()) && jmin (std::abs (xOf (a) - x), std::abs (xOf (b) - x)) < 7;
    setMouseCursor (now >= 0 || edge ? MouseCursor::LeftRightResizeCursor : overviewArea().contains (e.getPosition()) ? MouseCursor::DraggingHandCursor
                    : waveArea().contains (e.getPosition()) && canMoveFrom (e.position) ? MouseCursor::DraggingHandCursor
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
        // as in Edit: the upper half selects, the lower half moves what is selected
        before = { a, b };
        const auto there = sampleAt (x);
        extends = e.mods.isShiftDown();
        hold = extends ? Hold::range : jmin (toStart, toEnd) < 7 ? (toStart < toEnd ? Hold::start : Hold::end) : canMoveFrom (e.position) ? Hold::move : Hold::range;
        if (const auto h = pointAt (e.position); h != Hold::none && ! extends)
            hold = h;
        else if (mark = markAt (e.position); mark >= 0)
            hold = Hold::mark;
        if (e.mods.isPopupMenu())
        {
            if (hold == Hold::mark)
                showMarkMenu (mark);
            else
            {
                PopupMenu m;
                m.addItem ("Warp marker here", [this, at = sampleAt (x)] { wantMark (at); });
                m.addItem ("Delete all warp markers", ! marks().empty(), false, [this] { setMarks ({}); });
                m.showMenuAsync (touch::menuHere().withDeletionCheck (*this));
            }
            hold = Hold::none;
            return;
        }
        grabbed = ! extends ? there : std::abs (there - a) < std::abs (there - b) ? b : a;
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
        const auto at = (double) (e.x - o.getX()) / jmax (1, o.getWidth()) * placesInAll(), half = (to - from) / 2;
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
    const auto at = e.mods.isCommandDown() || hold == Hold::attack || hold == Hold::decay || hold == Hold::fade || hold == Hold::move ? there : nearZero (there);
    const auto [a, b] = played();
    const bool back = valueOf (SamplerKnob::reverse) >= 0.5;
    const auto since = [&, a = a, b = b] { return secondsTo (back ? b - at : at - a) * 1000; };       // ms
    switch (hold)
    {
        case Hold::attack:  setValue (SamplerKnob::attack, jmax (0.0, since()));   break;
        case Hold::fade:    setValue (SamplerKnob::fadeOut, jmax (0.0, secondsTo (b - a) * 1000 - since()));    break;
        case Hold::decay:
            setValue (SamplerKnob::decay, jmax (1.0, since() - valueOf (SamplerKnob::attack)));
            setValue (SamplerKnob::sustain, (w.getBottom() - 5 - e.position.y) / (float) (w.getHeight() - 12) * 100);
            break;
        case Hold::move:
        {
            // as long as before, and not beyond the sound
            const auto [low, high] = before;
            const auto to = low + there - grabbed;
            const auto begin = jlimit (0.0, (double) length - (high - low), e.mods.isCommandDown() ? to : nearZero (to));
            setPlayed (begin, begin + high - low);
            break;
        }
        case Hold::mark:
        {
            // as in Edit: onto the lines, with Ctrl anywhere
            auto place = placeAt (jlimit (w.getX(), w.getRight(), e.x));
            if (const auto [origin, step] = beatLines(); step > 0 && ! e.mods.isCommandDown())
                place = origin + std::round ((place - origin) / step) * step;
            dragMark (mark, place);
            break;
        }
        case Hold::start:   setPlayed (jmin (at, b - fewest), b);               break;
        case Hold::end:     setPlayed (a, jmax (at, a + fewest));               break;
        case Hold::range:
        {
            const auto first = e.mods.isCommandDown() || extends ? grabbed : nearZero (grabbed);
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
    if (held == Hold::mark)
        see (from, to);
    if (length == 0)
    {
        if (e.mouseWasClicked() && ! e.mods.isPopupMenu() && onLoad)
            onLoad();
        return;
    }
    if (extends && ! moved && held == Hold::range)
    {
        const auto at = e.mods.isCommandDown() ? sampleAt (e.position.x) : nearZero (sampleAt (e.position.x));
        return setPlayed (jmin (grabbed, at), jmax (grabbed, at));
    }
    if (held == Hold::mark && ! moved && e.getNumberOfClicks() == 1)
    {
        // it waits whether this becomes a double-click, which deletes it
        Timer::callAfterDelay (MouseEvent::getDoubleClickTimeout(), [safe = SafePointer<PadEditor> (this), i = mark, g = gesture]
        {
            if (safe != nullptr && safe->gesture == g)
                safe->showMarkMenu (i);
        });
        return;
    }
    if (moved || held == Hold::mark || held == Hold::overview || held == Hold::border || held == Hold::attack || held == Hold::decay || held == Hold::fade || e.mods.isPopupMenu() || ! waveArea().contains (e.getPosition()) || e.getNumberOfClicks() > 1 || ! onListen)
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
    {
        if (onListen)
            onListen (0, 0);            // the first click has begun to play it
        if (mark >= 0)
            return deleteMark (mark);
        return pointAt (e.position) == Hold::none ? wantMark (sampleAt (e.position.x)) : void();
    }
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
    zoom (std::exp (-w.deltaY * 1.6), waveArea().contains (e.getPosition()) ? placeAt (e.position.x) : (from + to) / 2);
}

void PadEditor::mouseMagnify (const MouseEvent& e, float scale)
{
    if (length > 0 && scale > 0)
        zoom (1 / scale, placeAt (e.position.x));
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
