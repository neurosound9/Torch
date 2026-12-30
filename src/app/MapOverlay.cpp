#include "MapOverlay.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

void setMidiTarget (Component& c, const automation::Target& t)      { c.getProperties().set ("midi", t.parent + "|" + t.key); }
void keepDuringMapping (Component& c)                               { c.getProperties().set ("midi", "-"); }

MapOverlay::MapOverlay (Session& s, Component& r) : session (s), root (r)
{
    setAlwaysOnTop (true);
    root.addChildComponent (this);
    root.addComponentListener (this);
    session.addChangeListener (this);
    changeListenerCallback (nullptr);
}

MapOverlay::~MapOverlay()
{
    session.removeChangeListener (this);
    root.removeComponentListener (this);
}

void MapOverlay::changeListenerCallback (ChangeBroadcaster*)
{
    if (session.isMapping() == isVisible())
        return repaint();
    setBounds (root.getLocalBounds());
    setVisible (session.isMapping());
    if (isVisible())
    {
        timerCallback();
        startTimerHz (8);           // what lies below may scroll or change
    }
    else stopTimer();
}

void MapOverlay::componentMovedOrResized (Component&, bool, bool)      { setBounds (root.getLocalBounds()); }

void MapOverlay::timerCallback()
{
    std::vector<Place> now, free;
    collect (root, root.getLocalBounds(), now, free);
    through = std::move (free);
    if (now != places)
    {
        places = std::move (now);
        repaint();
    }
}

void MapOverlay::collect (Component& c, Rectangle<int> visible, std::vector<Place>& out, std::vector<Place>& throughHere) const
{
    for (auto* child : c.getChildren())
    {
        if (child == this || ! child->isVisible())
            continue;
        const auto area = visible.getIntersection (root.getLocalArea (&c, child->getBounds()));
        if (area.isEmpty())
            continue;
        if (child->getProperties()["midi"] == "-")
            throughHere.push_back ({ {}, area });
        else if (const auto id = child->getProperties()["midi"].toString(); id.isNotEmpty())
            out.push_back ({ { id.upToFirstOccurrenceOf ("|", false, false), id.fromFirstOccurrenceOf ("|", false, false) }, area });
        else
            collect (*child, area, out, throughHere);
    }
}

bool MapOverlay::hitTest (int x, int y)
{
    return std::none_of (through.begin(), through.end(), [&] (auto& p) { return p.area.contains (x, y); });
}

void MapOverlay::paint (Graphics& g)
{
    g.fillAll (look::background.withAlpha (0.35f));
    for (auto& p : places)
    {
        const bool chosen = p.target == session.toMap();
        const auto* source = session.controls().find (p.target);
        const auto r = p.area.toFloat().reduced (0.5f);
        g.setColour (look::lit.withAlpha (chosen ? 0.45f : source != nullptr ? 0.4f : 0.18f));
        g.fillRoundedRectangle (r, look::corner);
        g.setColour (chosen ? look::lit : look::lit.withAlpha (0.8f));
        g.drawRoundedRectangle (r, look::corner, chosen ? 2.0f : 1.0f);
    }
    // on top of the frames, because a small button has no room for it
    g.setFont (look::font (9.5f));
    for (auto& p : places)
        if (const auto* source = session.controls().find (p.target))
        {
            const auto text = source->name();
            const auto width = (int) std::ceil (GlyphArrangement::getStringWidth (look::font (9.5f), text)) + 8;
            const auto tag = Rectangle<int> (width, 13).withCentre (p.area.getCentre()).constrainedWithin (getLocalBounds());
            g.setColour (look::lit);
            g.fillRoundedRectangle (tag.toFloat(), look::corner);
            g.setColour (look::background);
            g.drawText (text, tag, Justification::centred);
        }
}

void MapOverlay::mouseDown (const MouseEvent& e)
{
    for (auto& p : places)
        if (p.area.contains (e.getPosition()))
        {
            session.chooseToMap (p.target);
            if (e.mods.isPopupMenu() && session.controls().find (p.target) != nullptr)
            {
                PopupMenu m;
                m.addItem ("Remove " + session.controls().find (p.target)->name(), [&s = session, t = p.target] { s.unmap (t); });
                m.showMenuAsync (touch::menuHere());
            }
            return;
        }
    session.chooseToMap ({});
}

/** Scrolling goes to what lies below. */
void MapOverlay::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    setInterceptsMouseClicks (false, false);
    if (auto* below = root.getComponentAt (e.getEventRelativeTo (&root).getPosition()))
        below->mouseWheelMove (e.getEventRelativeTo (below), w);
    setInterceptsMouseClicks (true, true);
}
