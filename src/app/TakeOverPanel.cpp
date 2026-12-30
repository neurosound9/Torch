#include "TakeOverPanel.h"
#include "Touch.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

TakeOverPanel::TakeOverPanel (Session& s, std::shared_ptr<StoredProject> project, std::function<void()> c) : session (s), from (std::move (project)), close (std::move (c))
{
    setWantsKeyboardFocus (true);
    for (auto& p : routing::tree (from->doc))
        list.push_back ({ p.track->id, p.track->str ("name"), p.track->str ("kind"), p.depth, look::track ((int) p.track->num ("colour")) });
    if (! from->doc.insertsOf (Document::masterId).empty())
    {
        list.push_back ({ Document::masterId, "Master", "master", 0, look::text });
        list.back().onto = Document::masterId;
    }

    viewport.setViewedComponent (&rows, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    const auto tick = [this] (bool on) { for (auto& r : list) r.on = on && r.kind != "master"; refresh(); };
    all.onClick = [tick] { tick (true); };
    none.onClick = [tick] { tick (false); };
    for (int i = 0; i < numParts; ++i)
        parts[i].onClick = [this, i]
        {
            const bool on = std::none_of (list.begin(), list.end(), [i] (auto& r) { return fits (r, i) && r.parts[i]; });
            for (auto& r : list)
                r.parts[i] = on;
            refresh();
        };
    // into an empty project everything comes as it was
    const bool empty = session.doc().tracks().empty();
    for (auto* b : { &markers, &tempo })
    {
        b->setToggleState (empty, dontSendNotification);
        b->onClick = [this, b] { b->setToggleState (! b->getToggleState(), dontSendNotification); refresh(); };
    }
    go.setToggleState (true, dontSendNotification);
    go.onClick = [this]
    {
        edits::Wishes w { {}, markers.getToggleState(), tempo.getToggleState() };
        for (auto& r : list)
            if (r.on)
                w.tracks.push_back ({ r.id, r.onto, { r.parts[0], r.parts[1], r.parts[2], r.parts[3] } });
        session.takeOver (from, w);
        leave();
    };
    cancel.onClick = [this] { leave(); };
    for (auto* x : std::initializer_list<Component*> { &viewport, &all, &none, &parts[0], &parts[1], &parts[2], &parts[3], &markers, &tempo, &go, &cancel })
        addAndMakeVisible (x);
    for (auto* b : { &all, &none, &parts[0], &parts[1], &parts[2], &parts[3], &markers, &tempo, &go, &cancel })
        b->setWantsKeyboardFocus (false);
    rows.setSize (100, (int) list.size() * rowHeight);
    refresh();
}

/** Buses have no clips. */
bool TakeOverPanel::fits (const Row& r, int part)       { return part != 0 || r.kind == "audio" || r.kind == "midi"; }

void TakeOverPanel::refresh()
{
    for (int i = 0; i < numParts; ++i)
        parts[i].setToggleState (std::any_of (list.begin(), list.end(), [i] (auto& r) { return fits (r, i) && r.parts[i]; }), dontSendNotification);
    const auto n = std::count_if (list.begin(), list.end(), [] (auto& r) { return r.on; });
    go.setEnabled (n > 0 || markers.getToggleState() || tempo.getToggleState());
    go.setButtonText (n > 1 ? "IMPORT " + String (n) + " TRACKS" : String ("IMPORT"));
    rows.repaint();
}

void TakeOverPanel::leave()     { MessageManager::callAsync ([c = close] { c(); }); }

void TakeOverPanel::resized()
{
    card = getLocalBounds().withSizeKeepingCentre (jmin (860, getWidth() - 20), jmin (190 + jlimit (4, 16, (int) list.size()) * rowHeight, getHeight() - 20));
    auto area = card.reduced (22, 16);
    area.removeFromTop (34);
    auto bottom = area.removeFromBottom (32);
    area.removeFromBottom (12);
    go.setBounds (bottom.removeFromRight (170));
    bottom.removeFromRight (10);
    cancel.setBounds (bottom.removeFromRight (100));
    also = bottom.removeFromLeft (44);
    markers.setBounds (bottom.removeFromLeft (92));
    bottom.removeFromLeft (8);
    tempo.setBounds (bottom.removeFromLeft (76));

    head = area.removeFromTop (24);
    area.removeFromTop (6);
    auto h = head;
    all.setBounds (h.removeFromLeft (100));
    h.removeFromLeft (8);
    none.setBounds (h.removeFromLeft (64));
    h.removeFromRight (8 + ontoWidth);
    for (int i = numParts; --i >= 0;)
        parts[i].setBounds (h.removeFromRight (partWidth).reduced (4, 0));
    viewport.setBounds (area);
    rows.setSize (area.getWidth() - 8, rows.getHeight());
}

void TakeOverPanel::paint (Graphics& g)
{
    g.fillAll (Colours::black.withAlpha (0.6f));
    look::drawPanel (g, card.toFloat());
    auto title = card.reduced (22, 16).removeFromTop (24);
    g.setColour (look::lit);
    g.setFont (look::font (15));
    g.drawText ("IMPORT FROM TORCH PROJECT", title, Justification::centredLeft);
    g.setColour (look::dim);
    g.setFont (look::font (11, false));
    g.drawText (from->file.getFileNameWithoutExtension(), title, Justification::centredRight);
    g.setFont (look::font (10));
    g.drawText ("ALSO", also, Justification::centredLeft);
    g.drawText ("ONTO", head.withLeft (head.getRight() - ontoWidth), Justification::centredLeft);
    g.setColour (look::background);
    g.fillRoundedRectangle (viewport.getBounds().toFloat(), look::corner);
}

bool TakeOverPanel::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)
        leave();
    else if (k == KeyPress::returnKey && go.isEnabled())
        go.onClick();
    return true;
}

//==============================================================================
static void drawTick (Graphics& g, Rectangle<int> area, bool on, Colour colour)
{
    const auto box = area.withSizeKeepingCentre (14, 14).toFloat();
    g.setColour (on ? colour : look::outline);
    g.drawRoundedRectangle (box.reduced (0.5f), look::corner, 1.2f);
    if (on)
        g.fillRoundedRectangle (box.reduced (3.5f), look::corner);
}

void TakeOverPanel::Rows::paint (Graphics& g)
{
    for (size_t i = 0; i < panel.list.size(); ++i)
    {
        auto& r = panel.list[i];
        auto area = Rectangle<int> (0, (int) i * rowHeight, getWidth(), rowHeight);
        auto onto = area.removeFromRight (ontoWidth).reduced (0, 3);
        for (int p = numParts; --p >= 0;)
            if (const auto place = area.removeFromRight (partWidth); fits (r, p))
                drawTick (g, place, r.parts[p], r.on ? look::text : look::dim.withAlpha (0.5f));
        area.removeFromLeft (8);
        drawTick (g, area.removeFromLeft (14), r.on, look::lit);
        area.removeFromLeft (8 + r.depth * 12);
        g.setColour (r.colour);
        g.fillEllipse (area.removeFromLeft (6).withSizeKeepingCentre (6, 6).toFloat());
        area.removeFromLeft (7);
        g.setColour (r.on ? look::text : look::dim);
        g.setFont (look::font (12.0f, r.on));
        g.drawText (r.name, area, Justification::centredLeft);
        if (r.kind == "master")
            continue;
        auto* t = panel.session.doc().find (r.onto);
        g.setColour (look::control);
        g.fillRoundedRectangle (onto.toFloat(), look::corner);
        g.setColour (r.on ? (t != nullptr ? look::lit : look::text) : look::dim);
        g.setFont (look::font (11, false));
        g.drawText (t != nullptr ? t->str ("name") : String ("New track"), onto.reduced (8, 0).withTrimmedRight (14), Justification::centredLeft);
        const auto tip = onto.removeFromRight (18).toFloat().withSizeKeepingCentre (7, 4);
        Path arrow;
        arrow.addTriangle (tip.getTopLeft(), tip.getTopRight(), { tip.getCentreX(), tip.getBottom() });
        g.setColour (look::dim);
        g.fillPath (arrow);
    }
}

void TakeOverPanel::Rows::mouseDown (const MouseEvent& e)
{
    const auto i = e.y / rowHeight;
    if (! isPositiveAndBelow (i, (int) panel.list.size()))
        return;
    auto& r = panel.list[(size_t) i];
    const auto right = getWidth() - ontoWidth;
    if (e.x >= right)
        return r.kind != "master" ? chooseOnto (i) : void();
    if (const auto part = numParts - 1 - (right - 1 - e.x) / partWidth; part >= 0)
    {
        if (fits (r, part))
        {
            // asking for a part of a track is asking for the track
            r.parts[part] = r.on ? ! r.parts[part] : true;
            r.on = true;
        }
    }
    else
        r.on = ! r.on;
    panel.refresh();
}

void TakeOverPanel::Rows::chooseOnto (int row)
{
    const auto kind = panel.list[(size_t) row].kind;
    const auto choose = [safe = SafePointer<TakeOverPanel> (&panel), row] (const String& id)
    {
        if (safe == nullptr)
            return;
        safe->list[(size_t) row].onto = id;
        safe->list[(size_t) row].on = true;
        safe->refresh();
    };
    PopupMenu m;
    m.addItem ("New track", true, panel.list[(size_t) row].onto.isEmpty(), [choose] { choose ({}); });
    m.addSeparator();
    for (auto& p : routing::tree (panel.session.doc()))
        if (p.track->str ("kind") == kind)
            m.addItem (String::repeatedString ("   ", p.depth) + p.track->str ("name"), true, panel.list[(size_t) row].onto == p.track->id, [choose, id = p.track->id] { choose (id); });
    m.showMenuAsync (touch::menuHere());
}
