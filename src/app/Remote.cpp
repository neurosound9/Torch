#include "Remote.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

namespace
{
/** The tracks that can be sent. They give something only while they are played live. */
class SourceList : public Component, public SettableTooltipClient
{
public:
    SourceList (Session& s, String r) : session (s), remote (std::move (r)) {}

    void refresh()
    {
        rows.clear();
        rows.push_back ({ {}, "TRACKS, WHILE THEY ARE MONITORED OR ARMED", 0, true });
        for (auto& p : routing::tree (session.doc()))
            if (! routing::isRemote (*p.track))
                rows.push_back ({ p.track->id, p.track->str ("name"), p.depth, false });
        if (rows.back().heading)
            rows.push_back ({ {}, "No tracks yet", 0, false });
        setSize (getWidth(), (int) rows.size() * rowHeight);
        repaint();
    }

    void paint (Graphics& g) override
    {
        const auto& route = session.routeOf (remote);
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            auto& r = rows[(size_t) i];
            auto area = Rectangle<int> (0, i * rowHeight, getWidth(), rowHeight).reduced (8, 0);
            if (r.heading)
            {
                g.setColour (look::dim);
                g.setFont (look::font (9));
                g.drawText (r.name, area, Justification::centredLeft);
                continue;
            }
            const bool on = route.count (r.id) != 0, live = session.isLive (r.id);
            const auto box = area.removeFromLeft (14).toFloat().withSizeKeepingCentre (12, 12);
            if (r.id.isNotEmpty())
            {
                g.setColour (on ? look::lit : look::faint);
                if (on)     g.fillRoundedRectangle (box, look::corner);
                else        g.drawRoundedRectangle (box.reduced (0.6f), look::corner, 1.2f);
            }
            area.removeFromLeft (8 + r.depth * 10);
            if (live)
            {
                g.setColour (look::good);
                g.fillEllipse (area.removeFromRight (10).toFloat().withSizeKeepingCentre (6, 6));
            }
            g.setColour (on || live ? look::text : look::dim);
            g.setFont (look::font (11.5f));
            g.drawText (r.name, area, Justification::centredLeft);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        const auto i = e.y / rowHeight;
        if (! isPositiveAndBelow (i, (int) rows.size()) || rows[(size_t) i].id.isEmpty())
            return;
        auto route = session.routeOf (remote);
        const auto& id = rows[(size_t) i].id;
        if (route.erase (id) == 0)
            route.insert (id);
        session.setRoute (remote, route);
        repaint();
    }

    static constexpr int rowHeight = 21;

private:
    struct Row
    {
        String id, name;
        int depth = 0;
        bool heading = false;
    };
    Session& session;
    const String remote;
    std::vector<Row> rows;
};

class RoutePanel : public Component, private ChangeListener, private Timer
{
public:
    RoutePanel (Session& s, String r) : session (s), remote (std::move (r)), list (s, remote)
    {
        master.onClick = [this] { session.setRemoteMaster (remote, ! master.getToggleState()); };
        quality.onChange = [this] (int i) { session.setRemoteQuality (remote, i == 1); };
        view.setViewedComponent (&list, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        for (auto* c : std::initializer_list<Component*> { &master, &quality, &view })
            addAndMakeVisible (c);
        setSize (300, 400);
        session.addChangeListener (this);
        refresh();
        startTimerHz (4);
    }
    ~RoutePanel() override      { session.removeChangeListener (this); }

    void paint (Graphics& g) override
    {
        g.setColour (look::dim);
        g.setFont (look::font (10));
        g.drawText ("WHAT THE OTHERS HEAR HERE", 14, 8, 270, 16, Justification::left);
        look::drawPanel (g, view.getBounds().toFloat().expanded (1), look::panelDark);
        const auto s = session.remoteState (remote);
        g.setColour (s.streaming ? look::good : look::dim);
        g.drawFittedText (s.listeners.isEmpty() ? String ("NOBODY LISTENS NOW") : "HEARD BY " + s.listeners.joinIntoString (", ").toUpperCase() + (s.streaming ? "" : ". NOTHING IS PLAYED LIVE NOW"),
                          14, getHeight() - 28, 272, 20, Justification::centredLeft, 1);
    }

    void resized() override
    {
        master.setBounds (14, 30, 124, 26);
        quality.setBounds (146, 30, 140, 26);
        view.setBounds (14, 66, 272, getHeight() - 100);
        list.setSize (view.getMaximumVisibleWidth(), list.getHeight());
    }

private:
    Session& session;
    const String remote;
    look::Button master { "MASTER", look::lit, "All that you hear. Whoever listens hears their own TORCH no more meanwhile, or it would sound twice" };
    look::Choice quality { { "LIVE", "QUALITY" }, "Live: as fast as it can be, to play together. Quality: about a third of a second later, without gaps, to listen to a mix" };
    Viewport view;
    SourceList list;

    void changeListenerCallback (ChangeBroadcaster*) override       { refresh(); }
    void timerCallback() override                                   { repaint(); }
    void refresh()
    {
        auto* t = session.doc().find (remote);
        if (t == nullptr)
        {
            if (auto* box = findParentComponentOfClass<CallOutBox>())
                box->dismiss();
            return;
        }
        master.setToggleState (t->flag ("master"), dontSendNotification);
        quality.set (t->flag ("quality") ? 1 : 0);
        list.refresh();
    }
};
} // namespace

RouteButton::RouteButton (Session& s, String id) : look::Button ("ROUTE", look::lit, "What the others hear on this track: tracks that you play live, or the master"), session (s), trackId (std::move (id))
{
    onClick = [this] { CallOutBox::launchAsynchronously (std::make_unique<RoutePanel> (session, trackId), getScreenBounds(), nullptr); };
}

void RouteButton::refresh()     { setToggleState (session.remoteState (trackId).streaming, dontSendNotification); }

String delayText (const Session::RemoteState& s)        { return s.delay > 0 ? String (roundToInt (s.delay)) + " MS" : String(); }

void paintRemote (Graphics& g, const Session& session, const String& id, Rectangle<float> r, Colour colour)
{
    const auto s = session.remoteState (id);
    g.setColour (look::background.withAlpha (0.55f));
    g.fillRect (r);
    if (s.streaming)
    {
        g.setColour (colour.withAlpha (0.13f));
        g.fillRoundedRectangle (r.reduced (2), look::corner);
    }
    const bool deaf = ! s.mine && ! session.hearsRemote (id);
    auto text = r.reduced (14, 0);
    const auto dot = text.removeFromLeft (8).withSizeKeepingCentre (8, 8);
    g.setColour (s.streaming ? look::good : look::faint);
    g.fillEllipse (dot);
    text.removeFromLeft (10);
    g.setColour (s.streaming ? look::text : look::dim);
    g.setFont (look::font (13));
    String says = s.owner + (! s.here ? " is not here" : deaf ? " is not heard here" : s.streaming ? " streaming" : " is not playing");
    if (s.mine)
        says = s.listeners.isEmpty() ? String ("Nobody listens") : s.listeners.joinIntoString (", ") + (s.listeners.size() == 1 ? " listens" : " listen");
    g.drawText (says, text, Justification::centredLeft);
    if (s.delay > 0)
    {
        text.removeFromLeft (GlyphArrangement::getStringWidth (look::font (13), says) + 18);
        g.setColour (look::dim);
        g.setFont (look::font (10.5f));
        g.drawText (delayText (s) + (s.direct ? "   DIRECT" : ""), text, Justification::centredLeft);
    }
}
