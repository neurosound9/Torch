#include "Timeline.h"
#include "../core/Pads.h"
#include "ClipMenu.h"
#include "People.h"
#include "MapOverlay.h"
#include "TrackTools.h"
#include "../core/Routing.h"

#include "../engine/ClipEq.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int nameWidth = 244, insertsWidth = 124, sendsWidth = 124, routingWidth = 92, levelsWidth = 88, commentsWidth = 120;
constexpr int trackHeights[] { 62, 96, 150 }, step = 12;
constexpr int lowestTrack = 40, highestTrack = 700, smallTrack = 90, edgeOfTrack = 6;
}

//==============================================================================
/** The controls of one track. */
class Timeline::TrackPanel : public Component
{
public:
    TrackPanel (Timeline& t, String id)
        : trackId (std::move (id)), owner (t), session (t.session), inserts (session, trackId),
          pan (session, trackId, "pan", Slider::RotaryHorizontalVerticalDrag),
          volume (session, trackId, "volume", Slider::LinearHorizontal), meter (session, trackId), sync (session, trackId),
          sends (session, trackId), routing (session, trackId), comment (session, trackId), arm (session, trackId), monitor (session, trackId), toGrid (session, trackId), listen (session, trackId), route (session, trackId), kind (session.doc().find (trackId)->str ("kind"))
    {
        addChildComponent (sync);
        name.setFont (look::font (13));
        name.setEditable (false, true);
        name.setTooltip ("Double-click to rename. Right-click the track for more");
        name.setMinimumHorizontalScale (0.8f);
        name.onTextChange = [this] { session.perform ({ Change::set (trackId, { { "name", name.getText().trim() } }) }); };
        name.addMouseListener (this, false);

        mute.onClick = [this] { session.toggleMute (trackId); };
        open.onClick = [this] { session.toggleFolder (trackId); };
        solo.onClick = [this] { session.toggleSolo (trackId); };
        input.onClick = [this] { tracks::showInputs (session, trackId, input); };
        phase.onClick = [this] { session.togglePhase (trackId); };
        setMidiTarget (phase, { trackId, "phase" });
        setMidiTarget (mute, { trackId, "mute" });
        setMidiTarget (solo, { trackId, "solo" });
        setMidiTarget (arm, { trackId, "arm" });
        lines.onClick = [this] { showAutomationMenu (session, trackId, lines); };
        mode.onClick = [this] { showModeMenu(); };

        for (auto* c : std::initializer_list<Component*> { &name, &lines, &meter })
            addAndMakeVisible (c);
        for (auto* c : std::initializer_list<Component*> { &mute, &solo, &arm, &monitor, &toGrid, &listen, &route, &input, &mode, &padsButton, &catchButton, &inserts, &sends, &routing, &comment, &pan, &volume, &open, &phase })
            addChildComponent (c);
        const bool master = kind == "master", source = (kind == "audio" || kind == "midi") && ! isPad();
        mute.setVisible (! master);
        solo.setVisible (! master);
        input.setVisible (source);
        open.setVisible (routing::holds (*session.doc().find (trackId)));
        padsButton.setToggleState (true, dontSendNotification);         // it stands out, or a rack looks like any MIDI track
        padsButton.onClick = [this] { if (session.openPads) session.openPads (trackId); };
        catchButton.onClick = [this] { session.toggleCatch (trackId); };
        name.setEditable (false, ! master);
        refresh();
    }

    void refresh()
    {
        auto* t = session.doc().find (trackId);
        if (t == nullptr)
            return;

        if (! name.isBeingEdited())
            name.setText (t->str ("name"), dontSendNotification);
        mute.setToggleState (t->flag ("mute"), dontSendNotification);
        solo.setToggleState (session.solo.count (trackId) != 0, dontSendNotification);
        auto& v = session.view;
        // my own remote track only sends: it is heard elsewhere
        const bool sending = kind == "remote" && session.isMyRemote (trackId), source = (kind == "audio" || kind == "midi") && ! isPad();
        const bool wasShown = arm.isVisible(), chosen = input.isVisible(), monitored = monitor.isVisible(), listened = listen.isVisible();
        arm.setVisible (source && v.showArm);
        arm.refresh();
        const bool mine = source && session.client().ownerOf (trackId) == nullptr;         // both are about my sound card
        const bool caught = isPad() && session.isCaught (trackId), hasLists = isPad() && ! session.doc().playlistsOf (trackId).empty();
        input.setVisible ((mine && v.showInput) || (isPad() && session.recordsInput (trackId)));
        const bool caughtShown = catchButton.isVisible(), modeShown = mode.isVisible();
        catchButton.setVisible (isPad() && pads::hostOf (session.doc(), trackId) == nullptr);
        catchButton.setButtonText (isSmall() ? "CATCH" : "CATCH AUDIO");
        catchButton.setToggleState (caught, dontSendNotification);
        monitor.setVisible (mine && v.showMonitor);
        monitor.refresh();
        toGrid.setVisible (kind == "midi" && source);
        padsButton.setVisible (routing::isRack (*t));
        toGrid.refresh();
        listen.refresh();
        route.setVisible (sending);
        route.refresh();
        for (auto* c : std::initializer_list<Component*> { &mute, &solo })
            c->setVisible (kind != "master" && ! sending);
        lines.setVisible (! sending);
        input.setButtonText (tracks::inputText (session, trackId));
        lines.setToggleState (! automation::targetsOf (session.doc(), trackId).empty(), dontSendNotification);
        pan.refresh();
        volume.refresh();

        mode.setVisible ((source || hasLists) && ! isSmall());
        if (mode.isVisible())
        {
            const auto [text, colour] = modeNow();
            mode.setButtonText (text);
            mode.setColour (TextButton::textColourOffId, colour);
        }

        const bool synced = sync.isVisible();
        sync.refresh();
        inserts.setVisible (v.showInserts && ! sending);
        sends.setVisible (v.showSends && kind != "master" && ! sending);
        routing.show (v.showOutput && ! sending, v.showGroup && kind != "master" && ! sending);
        comment.setVisible (v.showComments);
        phase.setVisible (v.showPhase && kind != "master" && ! sending && ! (padsButton.isVisible() && isSmall()));
        if (caughtShown != catchButton.isVisible() || modeShown != mode.isVisible() || synced != sync.isVisible() || wasShown != arm.isVisible() || chosen != input.isVisible() || monitored != monitor.isVisible() || listened != listen.isVisible())
            resized();

        phase.setToggleState (t->flag ("phase"), dontSendNotification);
        routing.refresh();
        comment.refresh();
        open.setButtonText (session.isClosed (*t) ? "+" : "-");
        pan.setVisible (v.showLevels && ! isSmall() && ! sending);
        volume.setVisible (v.showLevels && ! sending);
        repaint();
    }

    void refreshLevels()
    {
        const auto v = volume.getValue(), p = pan.getValue();
        volume.refresh();
        pan.refresh();
        if (session.view.showLevels && (v != volume.getValue() || p != pan.getValue() || shownLevels != std::pair (v, p)))
            repaint();
    }

    void paint (Graphics& g) override
    {
        auto* t = session.doc().find (trackId);
        if (t == nullptr)
            return;
        shownLevels = { volume.getValue(), pan.getValue() };
        const auto left = (float) (depth * step);
        auto r = getLocalBounds().toFloat().withTrimmedLeft (left);
        for (int i = 0; i < depth; ++i)
        {
            g.setColour (look::outline);
            g.drawVerticalLine (i * step + 7, 0, (float) getHeight());
        }
        const bool selected = session.selectedTracks.count (trackId) != 0;
        g.setColour (selected ? look::raised : look::panel);
        g.fillRect (r);
        g.setColour (look::outline);
        g.fillRect (r.removeFromBottom (1));
        g.fillRect (getLocalBounds().toFloat().removeFromRight (1));
        g.setColour (kind == "master" ? look::lit : look::track ((int) t->num ("colour")));
        g.fillRect (r.removeFromLeft (3));
        if (! numberArea.isEmpty())
        {
            g.setColour (look::dim);
            g.setFont (look::thin (number > 99 ? 9.5f : 11.5f));
            g.drawText (String (number).paddedLeft ('0', 2), numberArea, Justification::centredLeft, false);
        }

        g.setColour (look::dim);
        g.setFont (look::tech (8));
        for (auto& [c, text] : std::initializer_list<std::pair<Component*, const char*>> { { &inserts, "INSERTS" }, { &sends, "SENDS" } })
            if (c->isVisible())
                g.drawText (text, c->getX() + 1, c->getY() - 9, c->getWidth(), 9, Justification::centredLeft);
        if (session.view.showLevels)
        {
            g.setFont (look::mono (9.5f));
            g.setColour (look::text);
            if (pan.isVisible())
                g.drawText (panText (pan.getValue()), pan.getX() - 10, pan.getBottom() - 2, pan.getWidth() + 20, 12, Justification::centred);
            if (volume.isVisible())
                g.drawText (volumeText (volume.getValue()), volume.getX(), volume.getBottom() - 3, volume.getWidth(), 12, Justification::centred);
        }
    }

    /** The lower edge changes the height. */
    bool isSelected() const                             { return session.selectedTracks.count (trackId) != 0; }
    bool isAtEdge (Point<float> p) const                { return p.y >= (float) (getHeight() - edgeOfTrack); }

    void mouseMove (const MouseEvent& e) override
    {
        setMouseCursor (e.y >= getHeight() - edgeOfTrack ? MouseCursor::UpDownResizeCursor : MouseCursor::NormalCursor);
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (e.y >= getHeight() - edgeOfTrack)
            setHeights (e, 0);
    }

    void mouseDown (const MouseEvent& e) override
    {
        moving = false;
        sizedFrom = e.y >= getHeight() - edgeOfTrack && ! e.mods.isPopupMenu() ? getHeight() : 0;
        if (sizedFrom > 0)
            return;
        if (! (e.mods.isPopupMenu() || e.mods.isAnyModifierKeyDown()) && session.selectedTracks.size() > 1 && session.selectedTracks.count (trackId) != 0)
            return;                     // perhaps all of them are about to be dragged
        if (! e.mods.isPopupMenu() || session.selectedTracks.count (trackId) == 0)
            session.selectTrack (trackId, e.mods);
        if (e.mods.isPopupMenu() && kind != "master")
            tracks::showMenu (session, trackId);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (sizedFrom > 0)
        {
            if (e.mouseWasDraggedSinceMouseDown())
                setHeights (e, jlimit (lowestTrack, highestTrack, sizedFrom + e.getScreenY() - e.getMouseDownScreenY()));
            return;
        }
        if (kind == "master" || e.mods.isPopupMenu() || e.mouseWasClicked() || name.isBeingEdited())
            return;
        moving = true;
        owner.dragTracks (session.meant (trackId), e.getEventRelativeTo (&owner).getPosition(), false);
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (std::exchange (sizedFrom, 0) > 0)
            return;
        if (std::exchange (moving, false))
            owner.dragTracks (session.meant (trackId), e.getEventRelativeTo (&owner).getPosition(), true);
        else if (! e.mods.isAnyModifierKeyDown() && ! e.mods.isPopupMenu() && session.selectedTracks.size() > 1)
            session.selectTrack (trackId);
    }

    void resized() override
    {
        auto& v = session.view;
        const bool small = isSmall();
        auto r = getLocalBounds().reduced (5, 6);
        auto main = r.removeFromLeft (nameWidth - 8);
        main.removeFromLeft (12 + jmin (depth, 5) * step);
        meter.setBounds (main.removeFromRight (meter.widthFor (6)));
        main.removeFromRight (4);
        auto top = main.removeFromTop (22);
        numberArea = kind == "master" || isPad() ? Rectangle<int>() : top.removeFromLeft (20);
        if (open.isVisible())
        {
            open.setBounds (top.removeFromLeft (20).reduced (0, 2));
            top.removeFromLeft (2);
        }
        if (small && sync.isVisible())
            sync.setBounds (top.removeFromRight (50).reduced (0, 2));
        const bool onlyName = main.getHeight() < (small ? 18 : 20);
        if (onlyName)
            for (auto* c : std::initializer_list<Component*> { &monitor, &arm, &listen, &route })
                if (c->isVisible())
                {
                    const auto width = c == &route ? 48 : 22;
                    c->setBounds (top.removeFromRight (width + 2).withSizeKeepingCentre (width, jmin (18, top.getHeight())));
                    top.removeFromRight (2);
                }
        // deep inside folders, and beside the Q of MIDI tracks, its name would not fit into the row of buttons any more
        const bool deep = (depth > 1 || kind == "midi") && input.isVisible() && ! onlyName;
        if (deep && small)
        {
            input.setBounds (top.removeFromRight (40).withSizeKeepingCentre (38, 18));
            top.removeFromRight (2);
        }
        name.setBounds (top);
        main.removeFromTop (small ? 2 : 4);
        auto row = main.removeFromTop (20);
        const auto gap = depth > 1 ? 2 : 3;
        const auto put = [&] (Component& c, int width)
        {
            if (! c.isVisible())
                return;
            c.setBounds (row.removeFromLeft (width));
            row.removeFromLeft (gap);
        };
        if (onlyName)
            row = {};               // so low that there is only the name, and the buttons for playing live
        put (mute, 22);
        put (solo, 22);
        put (phase, 22);
        if (! onlyName)
        {
            put (arm, 22);
            put (monitor, 22);
            put (toGrid, 22);
            if (small)
            {
                put (padsButton, 30);
                put (catchButton, 42);
            }
            if (small || ! input.isVisible())
                put (listen, 24);
            put (route, 60);
        }
        if (input.isVisible() && ! deep)
            put (input, jmax (20, jmin (56, row.getWidth() - gap - 22)));
        put (lines, 22);
        main.removeFromTop (8);
        row = main.removeFromTop (20);
        if (! small && sync.isVisible())
        {
            sync.setBounds (row.removeFromLeft (56));
            row.removeFromLeft (4);
        }
        if (! small && ! onlyName && listen.isVisible() && input.isVisible())
        {
            listen.setBounds (row.removeFromRight (26));
            row.removeFromRight (4);
        }
        if (deep && ! small)
        {
            input.setBounds (row.removeFromRight (40));
            row.removeFromRight (4);
        }
        if (! small && catchButton.isVisible())
        {
            catchButton.setBounds (row.removeFromLeft (mode.isVisible() ? 78 : 86));
            row.removeFromLeft (4);
        }
        if (! small && padsButton.isVisible())
        {
            padsButton.setBounds (row.removeFromLeft (46));
            row.removeFromLeft (4);
        }
        mode.setBounds (row);

        const auto column = [&] (bool shown, int width)
        {
            auto c = shown ? r.removeFromLeft (width) : Rectangle<int>();
            return c.withTrimmedLeft (shown ? 4 : 0).withTrimmedRight (shown ? 4 : 0);
        };
        // their captions take the empty edge above them, and a little more
        if (const auto c = column (v.showInserts, insertsWidth); v.showInserts)     inserts.setBounds (c.withTrimmedTop (caption));
        if (const auto c = column (v.showSends, sendsWidth); v.showSends)           sends.setBounds (c.withTrimmedTop (caption));
        if (const auto c = column (v.showOutput || v.showGroup, routingWidth); v.showOutput || v.showGroup)     routing.setBounds (c);
        if (v.showLevels)
        {
            auto levels = column (true, levelsWidth).reduced (2, 0);
            if (! small)
            {
                pan.setBounds (levels.removeFromTop (38).withSizeKeepingCentre (38, 38));
                levels.removeFromTop (12);
            }
            else levels.removeFromTop (8);
            volume.setBounds (levels.removeFromTop (20));
        }
        if (v.showComments)
            comment.setBounds (column (true, commentsWidth));
    }

    void paintOverChildren (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().withTrimmedLeft ((float) (depth * step));
        tracks::paintInactive (g, session, trackId, r);
        paintOwner (g, session, trackId, r);
    }

    int depth = 0;
    int number = 0;                         ///< its place among all tracks, from 1
    Rectangle<int> numberArea;
    static constexpr int caption = 5;
    const String trackId;
    std::pair<double, double> shownLevels;

private:
    Timeline& owner;
    Session& session;
    Label name;
    look::Button mute { "M", look::red, "Mute, for everybody" }, solo { "S", look::warn, "Solo, only for you" };
    look::Button input { {}, look::text, "What this track records from" };
    PhaseButton phase;
    look::Button padsButton { "PADS", look::lit, "The pads of this Rack: their sounds, instruments, outputs" };
    look::Button catchButton { "CATCH AUDIO", look::red, "Records the sound of this pad as audio, together with its Rack track. Each take is a new playlist, and where one lies the notes are silent" };
    bool isPad() const          { return pads::isPad (session.doc(), trackId); }
    look::Button lines { "A", look::lit, "Automation: volume, pan and the knobs of plugins" };
    look::Button mode { {}, look::text, "What to work with on this track: its playlists, warp, or ARA plugins and the equaliser of clips" };
    InsertSlots inserts;
    TrackSlider pan, volume;
    TrackMeter meter;
    SyncButton sync;
    SendSlots sends;
    RoutingSlots routing;
    CommentBox comment;
    ArmButton arm;
    MonitorButton monitor;
    QuantiseButton toGrid;
    ListenButton listen;
    RouteButton route;
    look::Button open { "-", look::text, "Shows or hides the tracks of this folder" };
    const String kind;
    bool moving = false;
    int sizedFrom = 0;                  ///< its height when the edge was taken
    bool isSmall() const                { return owner.heightOf (trackId) < smallTrack; }

    /** Of this track, of all selected ones if it is among them, with Alt of all. 0: the usual height again. */
    void setHeights (const MouseEvent& e, int height)
    {
        auto& heights = session.view.trackHeights;
        const auto set = [&] (const String& id) { if (height > 0) heights[id] = height; else heights.erase (id); };
        if (e.mods.isAltDown())
            for (auto& s : session.shownTracks())
                set (s.track->id);
        else if (session.selectedTracks.count (trackId) != 0)
            for (auto& id : session.selectedTracks)
                set (id);
        set (trackId);
        session.viewChanged();
    }

    /** The clips that the menu means: the selected ones of this track, or all of them. */
    std::vector<String> clipsMeant (bool* onlySelected = nullptr) const
    {
        std::vector<String> chosen, all;
        if (auto* p = session.doc().activePlaylist (trackId))
            for (auto* c : session.doc().childrenOfType (p->id, "audio"))
            {
                all.push_back (c->id);
                if (session.selectedClips.count (c->id) != 0 || c->id == session.selectedClip)
                    chosen.push_back (c->id);
            }
        if (onlySelected != nullptr)
            *onlySelected = ! chosen.empty();
        return chosen.empty() ? all : chosen;
    }

    const Entity* araInsert() const
    {
        for (auto* i : session.doc().insertsOf (trackId))
            if (const auto ref = PluginRef::parse (i->str ("effect")); ref && (session.engine().isAra (i->id) || session.library().isAra (*ref)))
                return i;
        return nullptr;
    }

    bool isWarped() const
    {
        const auto clips = clipsMeant();
        return std::any_of (clips.begin(), clips.end(), [this] (auto& c) { return warp::isOn (*session.doc().find (c)); });
    }

    /** What the button says: the last of these that the track uses. */
    std::pair<String, Colour> modeNow() const
    {
        if (owner.openLanes.count (trackId) != 0)
            return { "PLAYLISTS", look::lit };
        if (isMidi())
        {
            auto* heard = session.doc().heardPlaylist (trackId);
            return { heard != nullptr ? heard->str ("name") : String ("PLAYLISTS"), look::dim };
        }
        if (session.clipEqShown && session.selectedAudio() != nullptr && edits::trackOf (session.doc(), session.selectedAudio()->parent()) == trackId)
            return { "CLIP EQ", look::lit };
        if (auto* i = araInsert())
            return { effectName (i->str ("effect")), look::lit };
        if (isWarped())
            return { "WARP", look::lit };
        auto* active = session.doc().activePlaylist (trackId);
        return { active != nullptr ? active->str ("name") : String ("PLAYLISTS"), look::dim };
    }

    bool isMidi() const         { auto* t = session.doc().find (trackId); return t != nullptr && ! holdsAudio (*t) && t->str ("kind") == "midi"; }

    void showModeMenu()
    {
        if (isMidi() || (isPad() && session.doc().activePlaylist (trackId) != nullptr && session.doc().activePlaylist (trackId)->flag ("live")))
            return owner.toggleLanes (trackId);     // there is nothing else to choose
        auto& s = session;
        PopupMenu m;
        m.addItem ("Playlists", true, owner.openLanes.count (trackId) != 0, [this] { owner.toggleLanes (trackId); });

        // warp, for all clips that are meant at once
        bool some = false;
        const auto clips = clipsMeant (&some);
        const auto each = [&s, clips] (std::function<Changes (const String&)> make)
        {
            return [&s, clips, make]
            {
                Changes all;
                for (auto& id : clips)
                    if (s.doc().find (id) != nullptr)
                    {
                        const auto c = make (id);
                        all.insert (all.end(), c.begin(), c.end());
                    }
                s.performWarp (all);
            };
        };
        const bool on = isWarped();
        PopupMenu w;
        w.addSectionHeader (some ? "THE SELECTED CLIPS" : "ALL CLIPS OF THE TRACK");
        w.addItem ("Off", ! clips.empty(), ! on, each ([&s] (const String& id) { return warp::setOn (s.doc(), id, false); }));
        const char* names[] { "Rhythmic", "Complex", "Re-pitch" };
        for (int i = 0; i < 3; ++i)
        {
            const bool same = on && std::all_of (clips.begin(), clips.end(), [&] (auto& c) { auto* e = s.doc().find (c); return warp::isOn (*e) && (int) e->num ("stretch") == i; });
            w.addItem (names[i], ! clips.empty(), same, [&s, clips, i]
            {
                const auto step = newId();
                for (auto& id : clips)
                    if (s.doc().find (id) != nullptr)
                    {
                        s.performWarp (warp::setOn (s.doc(), id, true), step);
                        s.performWarp (warp::setMode (s.doc(), id, i), step);
                    }
            });
        }
        w.addSeparator();
        w.addItem ("Find the tempo", ! clips.empty(), false, [&s, clips] { for (auto& id : clips) s.detectTempo (id); });
        w.addItem ("Hits to the grid", ! clips.empty() && s.gridStep() > 0, false, [&s, clips] { for (auto& id : clips) s.quantiseClip (id); });
        m.addSubMenu ("Warp", w, true, nullptr, on);

        auto* insert = araInsert();
        PopupMenu a;
        a.addItem ("Clip EQ", true, s.clipEqShown, [this, clips]
        {
            if (session.clipEqShown)
                return session.showClipEq (false);
            auto* c = session.selectedAudio();
            if (! clips.empty() && (c == nullptr || edits::trackOf (session.doc(), c->parent()) != trackId))
                session.select (trackId, clips.front());
            session.showClipEq (true);
        });
        a.addSeparator();
        int count = 0;
        for (auto& p : s.library().all())
            if (! p.ref.instrument && s.library().isAra (p.ref))
            {
                ++count;
                const auto name = p.ref.toString();
                const bool here = insert != nullptr && insert->str ("effect") == name;
                a.addItem (p.ref.name, true, here, [this, name, here, old = insert != nullptr ? insert->id : String()]
                {
                    if (here)
                        return session.openPlugin (old);
                    // a track has one, and it comes before the other plugins
                    const auto step = newId();
                    if (session.doc().find (old) != nullptr)
                        session.perform ({ Change::del (old) }, step);
                    String id;
                    session.perform (edits::addInsert (session.doc(), trackId, name, &id), step);
                    session.perform (edits::placeInsert (session.doc(), id, trackId, 0, false), step);
                    session.openPlugin (id);
                });
            }
        if (count == 0)
            a.addItem ("No ARA plugins on this computer", false, false, nullptr);
        else if (insert != nullptr)
            a.addItem ("Take " + effectName (insert->str ("effect")) + " away", [&s, id = insert->id] { s.perform ({ Change::del (id) }); });
        m.addSubMenu ("ARA", a, true, nullptr, insert != nullptr || s.clipEqShown);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (mode));
    }
};

/** Beside a lane that shows one of the other playlists, or the empty one below them. */
class Timeline::LanePanel : public Component, public SettableTooltipClient
{
public:
    LanePanel (Session& s, String track, String id) : trackId (std::move (track)), playlistId (std::move (id)), session (s)
    {
        if (auto* p = s.doc().find (playlistId); p != nullptr && p->flag ("live"))
            setTooltip ("The pad itself, without recorded audio. Double-click: back to it");
        else
            setTooltip ("Drag clips from here to the track to hear them. Double-click: this playlist takes the place of the one you hear. Right-click: more");
    }

    void paint (Graphics& g) override
    {
        auto* p = session.doc().find (playlistId);
        look::drawPanel (g, getLocalBounds().toFloat().reduced (2, 1.5f).withTrimmedLeft (18), p != nullptr ? look::panelDark : look::background);
        g.setColour (p != nullptr ? look::dim : look::faint);
        g.setFont (look::font (11));
        g.drawText (p != nullptr ? p->str ("name") : String ("DROP A CLIP HERE"), getLocalBounds().withTrimmedLeft (32).withTrimmedRight (12), Justification::centredLeft);
    }

    void mouseDoubleClick (const MouseEvent&) override      { session.perform (edits::activatePlaylist (session.doc(), playlistId)); }

    void mouseDown (const MouseEvent& e) override
    {
        auto* p = session.doc().find (playlistId);
        if (! e.mods.isPopupMenu() || p == nullptr)
            return;
        PopupMenu m;
        m.addItem ("Hear this one", [this] { session.perform (edits::activatePlaylist (session.doc(), playlistId)); });
        if (p->flag ("live"))
            return m.showMenuAsync (touch::menuHere());
        m.addItem ("Rename...", [&s = session, id = playlistId, old = p->str ("name")]
        {
            askForName ("Rename playlist", old, [&s, id] (String n) { s.perform ({ Change::set (id, { { "name", n } }) }); });
        });
        m.addItem ("Copy of what you hear", [this] { copyActive(); });
        m.addItem ("Delete", [this] { session.perform (edits::deletePlaylist (session.doc(), playlistId)); });
        m.showMenuAsync (touch::menuHere());
    }

    const String trackId, playlistId;

private:
    Session& session;

    void copyActive()
    {
        auto* active = session.doc().activePlaylist (trackId);
        const auto id = newId();
        Changes c { edits::addPlaylist (session.doc(), trackId, id) };
        std::map<String, Props> places;
        for (auto* clip : session.doc().childrenOf (active != nullptr ? active->id : trackId))
            if (clip->type == "audio" || clip->type == "midi")
                places[clip->id] = { { "parent", id } };
        auto after = session.doc();
        after.apply ({ "scratch", {}, c });
        for (auto& more : edits::copyTo (after, places))
            c.push_back (more);
        session.perform (c);
    }
};

/** What a value of a control means. */
static String textFor (Session& s, const automation::Target& t, double value)
{
    if (auto* e = s.doc().find (t.parent); e != nullptr && e->type == "send")
        return volumeText (automation::decibelsOf (value)) + " dB";
    else if (e != nullptr && e->type == "track")
        return t.key == "volume" ? volumeText (automation::decibelsOf (value)) + " dB" : panText (value * 2 - 1);
    return s.engine().textOf (t, value);
}

/** Beside an automation line. */
class Timeline::LinePanel : public Component, private Timer
{
public:
    LinePanel (Session& s, automation::Target t) : target (std::move (t)), session (s)
    {
        hide.onClick = [this] { session.showLine (target, false); };
        record.onClick = [this] { session.armLine (target, ! session.isLineArmed (target)); };
        mute.onClick = [this] { session.muteLine (target, ! automation::isMuted (session.doc(), target)); };
        addAndMakeVisible (hide);
        addAndMakeVisible (record);
        addAndMakeVisible (mute);
        startTimerHz (15);
    }

    void paint (Graphics& g) override
    {
        auto* e = session.doc().find (target.parent);
        if (e == nullptr)
            return;
        look::drawPanel (g, getLocalBounds().toFloat().reduced (2, 1.5f).withTrimmedLeft (18), look::panelDark);
        auto r = getLocalBounds().withTrimmedLeft (32).withTrimmedRight (112).reduced (0, 9);
        g.setColour (look::text);
        g.setFont (look::font (11));
        g.drawText (session.engine().nameOf (target), r.removeFromTop (14), Justification::centredLeft);
        g.setFont (look::font (9.5f));
        g.setColour (look::dim);
        if (e->type == "insert")
            g.drawText (effectName (e->str ("effect")), r.removeFromTop (13), Justification::centredLeft);
        g.setColour (look::lit);
        g.drawText (text, r.removeFromTop (14), Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedRight (6);
        hide.setBounds (r.removeFromRight (44).withSizeKeepingCentre (44, 20));
        r.removeFromRight (4);
        mute.setBounds (r.removeFromRight (24).withSizeKeepingCentre (24, 20));
        r.removeFromRight (4);
        record.setBounds (r.removeFromRight (24).withSizeKeepingCentre (24, 20));
    }

    void refresh()
    {
        record.setToggleState (session.isLineArmed (target), dontSendNotification);
        mute.setToggleState (automation::isMuted (session.doc(), target), dontSendNotification);
        timerCallback();
        repaint();
    }

    const automation::Target target;

private:
    Session& session;
    String text;
    look::Button hide { "HIDE", look::text, "Hides the line. It keeps working" },
                 mute { "M", look::red, "Mutes the line: it stays as it is, and the control does not follow it" };
    look::RecordButton record { "Arms this line: with the small REC at the transport on, moving the control while the song plays writes it anew" };

    void timerCallback() override
    {
        if (session.doc().find (target.parent) == nullptr)
            return;
        if (const auto now = textFor (session, target, session.automatedValue (target)); now != text)
        {
            text = now;
            repaint();
        }
    }
};

//==============================================================================
Timeline::Timeline (Session& s) : session (s)
{
    panels.setInterceptsMouseClicks (false, true);
    addAndMakeVisible (panels);
    addChildComponent (clearTempo);
    clearTempo.onClick = [this] { if (session.canChangeTempo()) session.perform (edits::clearTempo (session.doc())); };
    for (auto* c : std::initializer_list<Component*> { &bars, &time, &samples, &addMarker, &markerList })
        addAndMakeVisible (c);
    for (auto [b, u] : { std::pair (&bars, ViewState::Unit::bars), std::pair (&time, ViewState::Unit::time), std::pair (&samples, ViewState::Unit::samples) })
        b->onClick = [this, u = u] { session.view.toggle (u); session.viewChanged(); };
    addMarker.onClick = [this]
    {
        if (addMarker.rightClick)   markerList.triggerClick();
        else                        session.addMarker (session.getBeat());
    };
    addAndMakeVisible (across);
    addAndMakeVisible (down);
    connectBars();
    markerList.onClick = [this] { if (onMarkerList) onMarkerList (markerList); };
    session.addChangeListener (this);
    session.waves.addChangeListener (this);
    session.onSilence = [this] { showSilence(); };
    layoutRows();
    startTimerHz (30);
}

Timeline::~Timeline()
{
    session.removeChangeListener (this);
    session.waves.removeChangeListener (this);
}

int Timeline::panelWidth() const
{
    auto& v = session.view;
    return nameWidth + (v.showInserts ? insertsWidth : 0) + (v.showSends ? sendsWidth : 0) + (v.showOutput || v.showGroup ? routingWidth : 0)
         + (v.showLevels ? levelsWidth : 0) + (v.showComments ? commentsWidth : 0);
}

Rectangle<int> Timeline::laneArea() const       { return getLocalBounds().withTrimmedLeft (panelWidth()).withTrimmedTop (top()).withTrimmedRight (barSize).withTrimmedBottom (barSize); }
// The song is moved by whole pixels only. Then each column of a wave stands for the same samples wherever it is, and nothing flickers.
double Timeline::beatAt (double x) const        { const auto& v = session.view; return (std::round (v.firstBeat * v.pixelsPerBeat) + x - panelWidth()) / v.pixelsPerBeat; }
double Timeline::exactX (double beat) const     { const auto& v = session.view; return panelWidth() + beat * v.pixelsPerBeat - std::round (v.firstBeat * v.pixelsPerBeat); }
double Timeline::xOfTime (const Entity& c, double time) const   { return exactX (warp::beatOf (shown(), c, time)); }
/** For drawing. What is very far outside stays there, but not so far that the numbers get too big. */
float Timeline::xOf (double beat) const         { return (float) jlimit (-1.0e6, 1.0e6, exactX (beat)); }
const Document& Timeline::shown() const         { return dragging && ! preview.empty() ? previewDocument : session.shownDoc(); }

int Timeline::rowAt (float y) const
{
    if (y >= (float) top())
        for (int i = 0; i < (int) rows.size(); ++i)
            if (y >= (float) rows[(size_t) i].y && y < (float) (rows[(size_t) i].y + rows[(size_t) i].height))
                return i;
    return -1;
}

/** Shows where the tracks would go, or puts them there. */
void Timeline::dragTracks (const std::vector<String>& ids, Point<int> p, bool drop)
{
    // over the middle of a folder: into it. Otherwise between two tracks, in the folder of the one below or above.
    String before, into;
    int y = -1;
    bool overFolder = false;
    std::vector<const Row*> main;
    for (auto& r : rows)
        if (r.active && r.track != Document::masterId)
            main.push_back (&r);
    for (size_t i = 0; i < main.size(); ++i)
    {
        auto& r = *main[i];
        const auto bottom = i + 1 < main.size() ? main[i + 1]->y : r.y + r.height;
        if (p.y >= bottom && i + 1 < main.size())
            continue;
        const bool folder = routing::holds (*session.doc().find (r.track));
        const auto third = r.height / 3;
        if (folder && p.y > r.y + third && p.y < bottom - third)
        {
            into = r.track;
            overFolder = true;
            y = r.y;
        }
        else if (p.y < (r.y + bottom) / 2)
        {
            before = r.track;
            into = routing::folderOf (session.doc(), r.track);
            y = r.y;
        }
        else
        {
            const bool open = folder && ! session.isClosed (*session.doc().find (r.track));
            into = open ? r.track : routing::folderOf (session.doc(), r.track);
            if (i + 1 < main.size() && routing::folderOf (session.doc(), main[i + 1]->track) == into)
                before = main[i + 1]->track;
            y = bottom;
        }
        break;
    }
    dropLine = drop ? Rectangle<int>() : overFolder ? Rectangle<int> (0, y, panelWidth(), 0) : Rectangle<int> (0, y - 1, panelWidth(), 3);
    dropFolder = drop || ! overFolder ? String() : into;
    if (drop)
        session.perform (edits::moveTracks (session.doc(), ids, before, into));
    repaint();
}

void Timeline::toggleLanes (const String& id)
{
    if (! openLanes.erase (id))
        openLanes.insert (id);
    layoutRows();
}

void Timeline::zoomBy (double factor)
{
    auto& v = session.view;
    const auto width = (double) laneArea().getWidth();
    auto x = (session.getBeat() - v.firstBeat) * v.pixelsPerBeat;
    if (x < 0 || x > width)
        x = width / 2;
    const auto beat = v.firstBeat + x / v.pixelsPerBeat;
    v.pixelsPerBeat = jlimit (1.0, ViewState::closest, v.pixelsPerBeat * factor);
    v.firstBeat = jmax (0.0, beat - x / v.pixelsPerBeat);
    session.viewChanged();
}

void Timeline::toggleZoom()
{
    auto& v = session.view;
    if (zoomBack > 0 && std::abs (v.pixelsPerBeat - zoomedTo) < 1.0e-9)
    {
        v.pixelsPerBeat = std::exchange (zoomBack, 0.0);
        v.firstBeat = firstBack;
        return session.viewChanged();
    }
    const auto& d = session.doc();
    const auto chosen = session.selectedBeats();
    const auto from = chosen.getStart(), to = chosen.getEnd();
    if (chosen.isEmpty())
        return session.showMessage ("SELECT SOMETHING TO ZOOM TO");
    zoomBack = v.pixelsPerBeat;
    firstBack = v.firstBeat;
    zoomedTo = v.pixelsPerBeat = jlimit (1.0, ViewState::closest, laneArea().getWidth() * 0.94 / (to - from));
    v.firstBeat = jmax (0.0, from - 0.03 * laneArea().getWidth() / v.pixelsPerBeat);
    session.viewChanged();
}

void Timeline::showClip (const String& id)
{
    const auto& d = session.doc();
    auto* c = d.find (id);
    if (c == nullptr)
        return;
    auto* holder = d.find (c->parent());
    const auto track = holder != nullptr && holder->type == "playlist" ? holder->parent() : c->parent();
    session.view.hiddenTracks.erase (track);
    for (auto* t : d.tracks())
        if (const auto in = routing::holds (*t) ? routing::inside (d, t->id) : std::vector<String>(); std::find (in.begin(), in.end(), track) != in.end())
            session.view.hiddenTracks.erase (t->id);
    if (holder != nullptr && holder->type == "playlist")
        if (auto* active = d.heardPlaylist (track); active == nullptr || active->id != holder->id)
            openLanes.insert (track);
    auto& v = session.view;
    const auto from = c->num ("start"), to = edits::secondsToBeats (d, edits::spanOf (d, *c).end), width = laneArea().getWidth() / v.pixelsPerBeat;
    if (from < v.firstBeat || jmin (to, from + width * 0.5) > v.firstBeat + width)
        v.firstBeat = jmax (0.0, from - width * 0.1);
    session.select (track, id);
    session.locate (from);
    session.viewChanged();
    layoutRows();
    for (auto& r : rows)
        if (r.track == track && (r.holder == c->parent()))
        {
            const int seen = getHeight() - top() - barSize;
            if (r.y < top())
                scrollY = jmax (0, scrollY + r.y - top());
            else if (r.y + r.height > getHeight() - barSize)
                scrollY = jmax (0, scrollY + jmin (r.y - top(), r.y + r.height - top() - seen));
            layoutRows();
            tellPlace();
            break;
        }
}

/** Together the others go along: to the upper track that is seen here. */
void Timeline::tellPlace()
{
    for (auto& r : rows)
        if (r.active && r.y + r.height > top())
        {
            session.place.track = r.track;
            session.place.offset = top() - r.y;
            break;
        }
    session.placeChanged();
}

/** What a point in this window stands for in the song, so that others find it where it is on their screen. */
var Timeline::placeOf (Point<float> p) const
{
    const auto row = p.y >= (float) top() ? rowAt (p.y) : -1;
    const bool left = p.x < (float) panelWidth();
    auto v = message ("p", { { "in", left ? "panel" : "edit" }, { left ? "x" : "b", left ? (double) p.x : beatAt (p.x) } });
    auto* o = v.getDynamicObject();
    if (row >= 0)
    {
        auto& r = rows[(size_t) row];
        o->setProperty ("track", r.track);
        o->setProperty ("lane", r.isLine() ? r.target.parent + " " + r.target.key : r.holder);
        o->setProperty ("y", (p.y - (float) r.y) / (float) jmax (1, r.height));
    }
    else
        o->setProperty ("top", p.y);
    return v;
}

std::optional<Point<float>> Timeline::pointFor (const var& v) const
{
    const bool left = v["in"].toString() == "panel";
    if (! left && v["in"].toString() != "edit")
        return {};
    const auto x = left ? jmin ((float) panelWidth() - 4, (float) (double) v["x"]) : xOf (v["b"]);
    if (! left && (x < (float) panelWidth() || x > (float) laneArea().getRight()))
        return {};
    const auto track = v["track"].toString(), lane = v["lane"].toString();
    if (track.isEmpty())
        return Point<float> (x, jlimit (0.0f, (float) getHeight(), (float) (double) v["top"]));
    const Row* found = nullptr;
    for (auto& r : rows)
        if (r.track == track && (r.active || lane == (r.isLine() ? r.target.parent + " " + r.target.key : r.holder)))
        {
            found = &r;
            if (lane == (r.isLine() ? r.target.parent + " " + r.target.key : r.holder))
                break;
        }
    if (found == nullptr)
        return {};
    const auto y = (float) found->y + jlimit (0.0f, 1.0f, (float) (double) v["y"]) * (float) found->height;
    if (y < (float) top() || y > (float) laneArea().getBottom())
        return {};
    return Point<float> (x, y);
}

void Timeline::zoomToFit()
{
    const auto beats = edits::secondsToBeats (session.doc(), session.lengthInSeconds());
    session.view.firstBeat = 0;
    session.view.waveZoom = 1;
    session.view.pixelsPerBeat = jlimit (1.0, 400.0, beats > 0 ? (laneArea().getWidth() - 40) / beats : 24.0);
    session.viewChanged();
}

void Timeline::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &session.waves)
        return repaint();
    if (std::exchange (seenPicture, session.picture()) == session.picture())
    {
        for (auto* p : trackPanels)         // only faders have moved: the clips stay as they are drawn
            p->refreshLevels();
        return;
    }
    layoutRows();
}

int Timeline::heightOf (const String& trackId) const
{
    const auto own = session.view.trackHeights.find (trackId);
    return own != session.view.trackHeights.end() ? own->second : trackHeights[jlimit (0, 2, session.view.trackSize)];
}

void Timeline::layoutRows()
{
    bars.setToggleState (session.view.bars, dontSendNotification);
    time.setToggleState (session.view.seconds, dontSendNotification);
    samples.setToggleState (session.view.samples, dontSendNotification);
    markerList.setBounds (panelWidth() - 26, markerHeight, 18, 21);
    const bool wide = panelWidth() > 300;
    samples.setButtonText (wide ? "SAMPLES" : "SMP");
    bars.setBounds (8, markerHeight, wide ? 46 : 38, 21);
    time.setBounds (bars.getRight() + 2, markerHeight, wide ? 46 : 36, 21);
    samples.setBounds (time.getRight() + 2, markerHeight, wide ? 66 : 34, 21);
    if (topPanel != nullptr)
        topPanel->setTopLeftPosition (0, rulerHeight());
    addMarker.setBounds (markerList.getX() - 68, markerHeight, 66, markerList.getHeight());
    const auto& d = session.doc();
    rows.clear();
    std::vector<std::pair<String, String>> lanes;      // track and playlist
    std::vector<automation::Target> lines;
    int total = 0;

    auto shownHere = session.shownTracks();
    if (session.view.showMaster)
        shownHere.push_back ({ &d.master(), 0 });
    for (auto& [t, depth] : shownHere)
    {
        const auto kind = t->str ("kind");
        const auto trackHeight = heightOf (t->id);
        const bool audio = holdsAudio (*t), pad = pads::isPad (d, t->id);
        auto* active = d.activePlaylist (t->id);
        // a pad plays what comes to it. Only where its sound was recorded there are clips
        if (active != nullptr && active->flag ("live"))
            active = nullptr;
        rows.push_back ({ t->id, audio ? (active != nullptr ? active->id : String()) : kind == "midi" && ! pads::isPad (d, t->id) ? t->id : String(), true, audio, total, trackHeight });
        rows.back().bus = routing::isBus (*t) || routing::isRemote (*t) || (pad && active == nullptr);      // no clips there
        total += trackHeight;

        if (openLanes.count (t->id) != 0)
            for (auto* p : d.playlistsOf (t->id))
                if (p != d.heardPlaylist (t->id))
                {
                    rows.push_back ({ t->id, p->id, false, audio, total, laneHeight });
                    lanes.push_back ({ t->id, p->id });
                    total += laneHeight;
                }
        if ((audio || kind == "midi") && ! routing::isBus (*t) && ! pad && openLanes.count (t->id) != 0)
        {
            // one more, still empty. It gets its name in the project when something is dropped into it
            auto& next = nextLane[t->id];
            if (next.isEmpty() || d.find (next) != nullptr)
                next = newId();
            rows.push_back ({ t->id, next, false, audio, total, laneHeight });
            rows.back().fresh = true;
            lanes.push_back ({ t->id, next });
            total += laneHeight;
        }

        const auto addLine = [&] (const automation::Target& target)
        {
            if (! session.isLineShown (target))
                return;
            Row r;
            r.track = t->id;
            r.active = r.audio = false;
            r.y = total;
            r.height = lineHeight;
            r.target = target;
            rows.push_back (r);
            lines.push_back (target);
            total += lineHeight;
        };
        for (auto* key : { "volume", "pan" })
            addLine ({ t->id, key });
        for (auto* i : d.childrenOfType (t->id, "send"))
            addLine ({ i->id, "level" });
        for (auto* i : d.insertsOf (t->id))
            for (auto& target : session.linesOf (i->id))
                addLine (target);
    }

    totalHeight = total + 60;
    if (std::exchange (seenPlace, session.placesCome) != session.placesCome)
        for (auto& r : rows)
            if (r.active && r.track == session.place.track)
                scrollY = r.y + session.place.offset;
    scrollY = jlimit (0, jmax (0, totalHeight - laneArea().getHeight()), scrollY);
    layoutBars();
    for (auto& r : rows)
        r.y += top() - scrollY;

    if (! std::equal (shownHere.begin(), shownHere.end(), trackPanels.begin(), trackPanels.end(), [] (auto& t, auto* p) { return t.track->id == p->trackId; }))
    {
        // a panel that is being dragged has to live on
        OwnedArray<TrackPanel> before;
        before.swapWith (trackPanels);
        for (auto& t : shownHere)
        {
            TrackPanel* have = nullptr;
            for (auto* p : before)
                if (p->trackId == t.track->id)
                    have = p;
            if (have != nullptr)
                before.removeObject (have, false);
            else
                panels.addAndMakeVisible (have = new TrackPanel (*this, t.track->id));
            trackPanels.add (have);
        }
    }
    const auto numbers = session.trackNumbers();
    for (size_t i = 0; i < shownHere.size(); ++i)
    {
        auto& p = *trackPanels[(int) i];
        p.depth = shownHere[i].depth;
        const auto n = numbers.find (p.trackId);
        if (const auto now = n != numbers.end() ? n->second : 0; std::exchange (p.number, now) != now)
            p.repaint();
    }
    if (! std::equal (lanes.begin(), lanes.end(), lanePanels.begin(), lanePanels.end(), [] (auto& l, auto* p) { return l.second == p->playlistId; }))
    {
        lanePanels.clear();
        for (auto& l : lanes)
            panels.addAndMakeVisible (lanePanels.add (new LanePanel (session, l.first, l.second)));
    }

    if (! std::equal (lines.begin(), lines.end(), linePanels.begin(), linePanels.end(), [] (auto& l, auto* p) { return l == p->target; }))
    {
        linePanels.clear();
        for (auto& l : lines)
            panels.addAndMakeVisible (linePanels.add (new LinePanel (session, l)));
    }

    fitTempo();
    panels.setBounds (0, top(), panelWidth(), laneArea().getHeight());
    int t = 0, l = 0, a = 0;
    for (auto& r : rows)
    {
        const Rectangle<int> b (0, r.y - top(), panelWidth(), r.height);
        if (r.active)
        {
            auto* p = trackPanels[t++];
            p->refresh();
            p->setBounds (b);
            p->resized();       // columns may have appeared or gone
        }
        else if (r.isLine())
        {
            linePanels[a]->setBounds (b);
            linePanels[a++]->refresh();
        }
        else
        {
            lanePanels[l]->setBounds (b);
            lanePanels[l++]->repaint();
        }
    }
    repaint();
}

void Timeline::resized()
{
    layoutRows();
    placeSilence();
}

void Timeline::layoutBars()
{
    const auto lanes = laneArea();
    down.setBounds (getWidth() - barSize, top(), barSize, lanes.getHeight());
    down.set (jmax (totalHeight, lanes.getHeight()), scrollY, lanes.getHeight());

    const auto& v = session.view;
    const auto width = jmax (1, lanes.getWidth()) / v.pixelsPerBeat;
    // a little further than the song, and never less than what can be seen
    const auto song = edits::secondsToBeats (session.doc(), session.lengthInSeconds());
    across.setBounds (panelWidth(), getHeight() - barSize, lanes.getWidth(), barSize);
    across.set (jmax (song + jmax (edits::barLength (session.doc()) * 4, width * 0.25), v.firstBeat + width), v.firstBeat, width);
}

void Timeline::connectBars()
{
    across.onMove = [this] (double to) { session.view.firstBeat = to; session.viewChanged(); };
    across.onStretch = [this] (double from, double length, bool)
    {
        auto& v = session.view;
        v.pixelsPerBeat = jlimit (1.0, ViewState::closest, jmax (1, laneArea().getWidth()) / jmax (1.0e-9, length));
        v.firstBeat = jmax (0.0, from);
        session.viewChanged();
    };
    across.onAll = [this] { zoomToFit(); };
    down.onMove = [this] (double to)
    {
        scrollY = roundToInt (to);
        layoutRows();
        tellPlace();
    };
    down.onGrab = [this]
    {
        heldHeights.clear();
        for (auto& row : rows)
            if (row.active && ! row.isLine())
                heldHeights[row.track] = row.height;
        heldTotal = jmax (1, totalHeight);
    };
    // what is shown of the tracks gets longer or shorter as they get lower or higher
    down.onStretch = [this] (double from, double length, bool lower)
    {
        const auto before = down.lengthWhenHeld();
        setTracksTo (before / jmax (1.0, length));
        const auto scale = (double) totalHeight / heldTotal;
        scrollY = roundToInt (lower ? from * scale : (from + length) * scale - laneArea().getHeight());
        layoutRows();
        tellPlace();
    };
    down.onAll = [this]
    {
        down.onGrab();
        setTracksTo ((double) laneArea().getHeight() / heldTotal);
        scrollY = 0;
        layoutRows();
        tellPlace();
    };
}

/** All tracks that are shown, so many times as high as they were when the bar was taken hold of. */
void Timeline::setTracksTo (double factor)
{
    for (auto& [id, height] : heldHeights)
        session.view.trackHeights[id] = jlimit (lowestTrack, highestTrack, roundToInt (height * factor));
    session.viewChanged();
    layoutRows();
}

//==============================================================================
ZoomBar::ZoomBar (bool v) : vertical (v)
{
    setTooltip (vertical ? "Drag to scroll. Drag an end to make the tracks higher or lower. Double-click shows all of them"
                         : "Drag to scroll. Drag an end to zoom in and out. Double-click shows the whole song");
}

void ZoomBar::set (double a, double f, double l)
{
    if (all == a && first == f && length == l)
        return;
    all = a;
    first = f;
    length = l;
    repaint();
}

Rectangle<float> ZoomBar::thumb() const
{
    const auto room = (double) size();
    const auto part = all > 0 ? jlimit (0.0, 1.0, length / all) : 1.0;
    const auto long_ = jlimit (jmin (room, 40.0), room, room * part);
    const auto start = all > length ? (room - long_) * jlimit (0.0, 1.0, first / (all - length)) : 0.0;
    return vertical ? Rectangle<float> (0, (float) start, (float) getWidth(), (float) long_) : Rectangle<float> ((float) start, 0, (float) long_, (float) getHeight());
}

ZoomBar::Part ZoomBar::partAt (Point<float> p) const
{
    const auto t = thumb();
    const auto at = along (p), from = vertical ? t.getY() : t.getX(), to = vertical ? t.getBottom() : t.getRight();
    return at < from ? Part::before : at > to ? Part::after : at < from + grip ? Part::start : at > to - grip ? Part::end : Part::middle;
}

void ZoomBar::paint (Graphics& g)
{
    g.fillAll (look::panelDark);
    const auto t = thumb().reduced (1.5f);
    const auto now = isMouseButtonDown() ? held : isMouseOver() ? partAt (getMouseXYRelative().toFloat()) : Part::before;
    g.setColour (now == Part::before || now == Part::after ? look::outline : look::outline.brighter (0.2f));
    g.fillRoundedRectangle (t, look::corner);
    for (auto part : { Part::start, Part::end })
    {
        g.setColour (now == part ? look::lit : look::dim);
        for (auto n : { 4.0f, 7.0f })
        {
            const auto x = part == Part::start ? n : (vertical ? t.getHeight() : t.getWidth()) - n - 1.2f;
            g.fillRect (vertical ? Rectangle<float> (t.getX() + 2, t.getY() + x, t.getWidth() - 4, 1.2f) : Rectangle<float> (t.getX() + x, t.getY() + 2, 1.2f, t.getHeight() - 4));
        }
    }
}

void ZoomBar::mouseMove (const MouseEvent& e)
{
    const auto part = partAt (e.position);
    setMouseCursor (part == Part::start || part == Part::end ? vertical ? MouseCursor::UpDownResizeCursor : MouseCursor::LeftRightResizeCursor : MouseCursor::NormalCursor);
    repaint();
}

void ZoomBar::mouseDown (const MouseEvent& e)
{
    held = partAt (e.position);
    const auto t = thumb();
    heldLength = length;
    heldFirst = first;
    heldAll = all;
    heldThumb = vertical ? t.getHeight() : t.getWidth();
    if (onGrab)
        onGrab();
    if (held == Part::before || held == Part::after)
        move (first + (held == Part::before ? -0.9 : 0.9) * length);
    repaint();
}

void ZoomBar::move (double to)
{
    if (onMove)
        onMove (jlimit (0.0, jmax (0.0, all - length), to));
}

void ZoomBar::mouseDrag (const MouseEvent& e)
{
    const auto way = (double) (along (e.position) - along (e.mouseDownPosition));
    if (held == Part::middle)
    {
        if (const auto room = size() - heldThumb; room > 0)
            move (heldFirst + way / room * (heldAll - heldLength));
        return;
    }
    if ((held != Part::start && held != Part::end) || ! e.mouseWasDraggedSinceMouseDown() || onStretch == nullptr)
        return;
    // so many times as long as it was. The other end stays where it is
    const bool end = held == Part::end;
    const auto to = heldLength * jmax (2.0, heldThumb + (end ? way : -way)) / heldThumb;
    onStretch (end ? heldFirst : heldFirst + heldLength - to, to, end);
}

void ZoomBar::mouseDoubleClick (const MouseEvent&)
{
    if (onAll)
        onAll();
}

void Timeline::setTopPanel (Component* c)
{
    if (topPanel != nullptr)
        removeChildComponent (topPanel);
    topPanel = c;
    if (c != nullptr)
    {
        c->setTopLeftPosition (0, rulerHeight());
        addAndMakeVisible (c);
    }
    layoutRows();
}

//==============================================================================
Rectangle<int> Timeline::tempoArea() const
{
    return getLocalBounds().withTrimmedLeft (panelWidth()).withTop (rulerHeight()).withBottom (top());
}

float Timeline::yOfTempo (double bpm) const
{
    const auto r = tempoArea().toFloat().withTrimmedTop (26).withTrimmedBottom (10);
    return r.getBottom() - (float) ((bpm - lowestTempo) / (highestTempo - lowestTempo)) * r.getHeight();
}

/** Room above and below the curve. It does not move while a point is dragged. */
void Timeline::fitTempo()
{
    const auto points = session.doc().tempoPoints();
    clearTempo.setVisible (! points.empty() && tempoArea().getHeight() > 60);
    clearTempo.setBounds (tempoArea().removeFromTop (24).removeFromRight (60).reduced (4, 3));
    if (draggedTempo.isNotEmpty())
        return;
    auto low = session.doc().tempo().bpmAt (0), high = low;
    for (auto* p : points)
    {
        low = jmin (low, p->num ("bpm"));
        high = jmax (high, p->num ("bpm"));
    }
    for (auto* m : session.doc().tempoMarkers())
    {
        low = jmin (low, m->num ("bpm"));
        high = jmax (high, m->num ("bpm"));
    }
    const auto room = jmax (20.0, high * 0.2);
    lowestTempo = jmax (20.0, std::floor ((low - room) / 10) * 10);
    highestTempo = jmin (400.0, std::ceil ((high + room) / 10) * 10);
}

String Timeline::tempoPointAt (Point<float> p) const
{
    String found;
    float nearest = 10;
    if (tempoArea().toFloat().contains (p))
        for (auto* t : session.doc().tempoPoints())
            if (const auto away = p.getDistanceFrom ({ xOf (t->num ("start")), yOfTempo (t->num ("bpm")) }); away < nearest)
            {
                nearest = away;
                found = t->id;
            }
    return found;
}

void Timeline::tempoDown (const MouseEvent& e)
{
    const auto id = tempoPointAt (e.position);
    if (e.mods.isPopupMenu())
        return showTempoMenu (id);
    if (! session.canChangeTempo())
        return;
    if (id.isNotEmpty() && e.mods.isAltDown())
        return session.perform (edits::deleteTempo (session.doc(), id));

    dragGesture = newId();
    draggedTempo = id;
    if (id.isNotEmpty())
        return repaint();

    // on the line a new point changes nothing yet; elsewhere the tempo goes there
    draggedTempo = newId();
    const auto beat = snap (jmax (0.0, beatAt (e.position.x)));
    const auto now = session.doc().tempo().bpmAt (beat);
    const bool onLine = std::abs (e.position.y - yOfTempo (session.doc().tempo().bpmAt (beatAt (e.position.x)))) < 8;
    const auto r = Range<float> (yOfTempo (highestTempo), yOfTempo (lowestTempo));
    const auto there = jmap ((double) r.clipValue (e.position.y), (double) r.getEnd(), (double) r.getStart(), lowestTempo, highestTempo);
    session.perform (edits::addTempo (session.doc(), beat, onLine ? std::round (now * 100) / 100 : std::round (there), draggedTempo), dragGesture);
}

Changes Timeline::tempoDragged (const MouseEvent& e) const
{
    auto* p = session.doc().find (draggedTempo);
    if (p == nullptr)
        return {};
    const auto perPixel = (highestTempo - lowestTempo) / (yOfTempo (lowestTempo) - yOfTempo (highestTempo));
    const auto moved = p->num ("bpm") - (e.position.y - dragStart.y) * perPixel;
    const auto bpm = jlimit (lowestTempo, highestTempo, freeHand ? std::round (moved * 10) / 10 : std::round (moved));
    // sideways only when it is meant
    const bool sideways = std::abs (e.position.x - dragStart.x) > 5;
    return { Change::set (draggedTempo, { { "start", sideways ? snap (jmax (0.0, p->num ("start") + (e.position.x - dragStart.x) / session.view.pixelsPerBeat)) : p->num ("start") },
                                          { "bpm", std::abs (e.position.y - dragStart.y) < 3 ? p->num ("bpm") : bpm } }) };
}

void Timeline::showTempoMenu (const String& id)
{
    PopupMenu m;
    auto& s = session;
    if (auto* p = s.doc().find (id))
    {
        const auto now = String (p->num ("bpm"), 2);
        m.addItem ("Tempo here: " + now + "...", [&s, id, now]
        {
            askForName ("Tempo from here", now, [&s, id] (String text)
            {
                if (const auto bpm = text.replaceCharacter (',', '.').getDoubleValue(); bpm < 20 || bpm > 400)
                    s.showMessage ("A NUMBER FROM 20 TO 400, PLEASE");
                else if (s.canChangeTempo())
                    s.perform ({ Change::set (id, { { "bpm", bpm } }) });
            });
        });
        const auto hold = [&s, id] (bool on) { return [&s, id, on] { if (s.canChangeTempo()) s.perform ({ Change::set (id, { { "hold", on } }) }); }; };
        m.addSeparator();
        m.addItem ("Glide to the next point", true, ! p->flag ("hold"), hold (false));
        m.addItem ("Stay until the next point, then jump", true, p->flag ("hold"), hold (true));
        m.addSeparator();
        m.addItem ("Delete this point", [&s, id] { if (s.canChangeTempo()) s.perform (edits::deleteTempo (s.doc(), id)); });
    }
    m.addItem ("Delete the whole curve", ! s.doc().tempoPoints().empty(), false, clearTempo.onClick);
    m.showMenuAsync (touch::menuHere());
}

void Timeline::paintTempo (Graphics& g)
{
    const auto area = tempoArea();
    if (area.getHeight() < 4)
        return;
    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area);
    g.setColour (look::panelDark);
    g.fillRect (area);

    const auto& d = shown();
    const auto bar = edits::barLength (d);
    auto step = bar;
    while (step * session.view.pixelsPerBeat < 28)
        step *= 2;
    g.setColour (look::control.withAlpha (0.6f));
    for (auto beat = std::floor (session.view.firstBeat / step) * step; xOf (beat) < (float) area.getRight(); beat += step)
        g.drawVerticalLine (roundToInt (xOf (beat)), (float) area.getY(), (float) area.getBottom());
    g.setFont (look::font (9));
    const auto between = highestTempo - lowestTempo > 120 ? 50 : highestTempo - lowestTempo > 50 ? 20 : 10;
    for (auto bpm = (int) std::ceil (lowestTempo / between) * between; bpm <= highestTempo; bpm += between)
    {
        const auto y = yOfTempo (bpm);
        g.setColour (look::control.withAlpha (0.6f));
        g.drawHorizontalLine (roundToInt (y), (float) area.getX() + 28, (float) area.getRight());
        if (std::abs (y - yOfTempo (d.tempo().bpmAt (session.view.firstBeat))) < 14)
            continue;                   // the curve is there, with its own numbers
        g.setColour (look::faint);
        g.drawText (String (bpm), area.getX() + 6, roundToInt (y) - 6, 24, 12, Justification::left);
    }

    const auto points = d.tempoPoints();
    g.setColour (look::dim);
    g.setFont (look::font (10));
    g.drawText (points.empty() ? "TEMPO   CLICK TO ADD A POINT" : "TEMPO", area.getX() + 8, area.getY() + 5, 300, 14, Justification::left);

    Path line;
    const auto left = (float) area.getX(), right = (float) area.getRight();
    const auto from = beatAt (left), to = beatAt (right);
    auto y = yOfTempo (d.tempo().bpmAt (from));
    line.startNewSubPath (left, y);
    bool hold = false;
    for (auto& p : d.tempo().corners())
    {
        if (p.beat > from && p.beat < to)
        {
            if (hold)
                line.lineTo (xOf (p.beat), y);
            line.lineTo (xOf (p.beat), y = yOfTempo (p.bpm));
        }
        if (p.beat < to)
            hold = p.hold;
    }
    line.lineTo (right, yOfTempo (d.tempo().bpmAt (to)));
    auto below = line;
    below.lineTo (right, (float) area.getBottom());
    below.lineTo (left, (float) area.getBottom());
    below.closeSubPath();
    g.setColour (look::lit.withAlpha (points.empty() ? 0.05f : 0.12f));
    g.fillPath (below);
    g.setColour (look::lit.withAlpha (points.empty() ? 0.5f : 1.0f));
    g.strokePath (line, PathStrokeType (1.6f));

    float free = -1.0e6f;
    for (auto* p : points)
    {
        const Point<float> at (xOf (p->num ("start")), yOfTempo (p->num ("bpm")));
        const bool held = p->id == draggedTempo;
        g.setColour (held ? look::text : look::lit);
        const auto size = dotSize (points, p, 8);
        g.fillEllipse (Rectangle<float> (size, size).withCentre (at));
        if (held || (at.x >= free && size > 4))
        {
            const auto text = String (p->num ("bpm"), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
            g.drawText (text, Rectangle<float> (at.x + 6, at.y - 17, 60, 13), Justification::left);
            free = at.x + 12 + GlyphArrangement::getStringWidth (look::font (10), text);
        }
    }
    g.setColour (look::outline);
    g.drawHorizontalLine (area.getBottom() - 1, (float) area.getX(), (float) area.getRight());
}

//==============================================================================
int Timeline::rowNear (float y) const
{
    if (rows.empty())
        return -1;
    const auto r = rowAt (y);
    return r >= 0 ? r : y < (float) rows.front().y ? 0 : (int) rows.size() - 1;
}

//==============================================================================
Timeline::LoopPart Timeline::loopPartAt (Point<float> p) const
{
    if (p.y < markerHeight || p.y >= rulerHeight() || p.x < (float) panelWidth())
        return LoopPart::none;
    const auto& l = session.shownLoop();
    const auto x1 = xOf (l.from), x2 = xOf (l.to);
    if (! l.on || ! l.hasRange() || p.y > markerHeight + 11 || p.x < x1 - 5 || p.x > x2 + 5)
        return LoopPart::fresh;
    const auto edge = jmin (6.0f, (x2 - x1) / 3);
    return p.x < x1 + edge ? LoopPart::from : p.x > x2 - edge ? LoopPart::to : LoopPart::all;
}

void Timeline::dragLoop (const MouseEvent& e)
{
    const auto beat = snap (beatAt (e.position.x));
    auto l = session.shownLoop();
    if (! l.on)
    {
        // only a selection, on all tracks
        dragging = true;
        return session.selectTime (rangeStart(), beat);
    }
    switch (loopPart)
    {
        case LoopPart::fresh:
        {
            const auto a = rangeStart();
            l = { jmin (a, beat), jmax (a, beat), true };
            break;
        }
        case LoopPart::from:    l.from = jmin (beat, l.to); break;
        case LoopPart::to:      l.to = jmax (beat, l.from); break;
        case LoopPart::all:
        {
            const auto start = snap (l.from + (e.position.x - dragStart.x) / session.view.pixelsPerBeat);
            l = { start, start + l.length(), l.on };
            break;
        }
        case LoopPart::none:    return;
    }
    draggedLoop = l;
    dragging = true;
    repaint();
}

/** On the tracks between two rows. Only the playlists that are heard, unless one stays in a single other one. */
void Timeline::selectRange (int first, int last, double beat1, double beat2)
{
    session.range = {};
    const auto a = jmin (beat1, beat2), b = jmax (beat1, beat2);
    if (first < 0 || b - a < 1.0e-6)
        return repaint();

    const bool other = ! rows[(size_t) first].active;
    if (other)
        last = first;
    session.selectedClip.clear();
    session.selectedClips.clear();
    session.selectedTracks.clear();
    for (int i = jmin (first, last); i <= jmax (first, last); ++i)
    {
        auto& r = rows[(size_t) i];
        if (r.isLine() || r.bus || r.holder.isEmpty() || (! r.active && ! other))
            continue;
        if (session.range.lanes.empty())
            session.selectedTrack = r.track;
        session.range.lanes.push_back (r.holder);
        session.selectedTracks.insert (r.track);
    }
    session.range.seconds = { edits::beatsToSeconds (session.doc(), a), edits::beatsToSeconds (session.doc(), b) };
    repaint();
}

/** Everything between the clip that is selected and this one, also across tracks. */
void Timeline::selectClipsUpTo (const Hit& h)
{
    const auto& d = session.doc();
    auto* from = d.find (session.selectedClip);
    auto* to = d.find (h.clip);
    if (from == nullptr || to == nullptr)
        return;
    const auto rowOf = [&] (const Entity& c) { for (int i = 0; i < (int) rows.size(); ++i) if (rows[(size_t) i].holder == c.parent()) return i; return h.row; };
    const auto a = edits::spanOf (d, *from), b = edits::spanOf (d, *to);
    const auto start = jmin (a.start, b.start), end = jmax (a.end, b.end);
    const auto anchor = session.selectedClip;
    std::set<String> all;
    for (int i = jmin (rowOf (*from), h.row); i <= jmax (rowOf (*from), h.row); ++i)
        if (auto& r = rows[(size_t) i]; ! r.isLine() && ! r.bus && r.holder.isNotEmpty() && (r.active || i == h.row))
            for (auto* c : d.childrenOf (r.holder))
                if (const auto s = edits::spanOf (d, *c); (c->type == "audio" || c->type == "midi") && s.start >= start - 1.0e-6 && s.end <= end + 1.0e-6)
                    all.insert (c->id);
    session.selectClips (std::move (all));
}

/** All selected clips go as far as the one that is held, and as many tracks up or down if all of them fit there. */
Changes Timeline::moveSelected (const Entity& dragged, double beats, float y)
{
    const auto& d = session.doc();
    auto by = snap (dragged.num ("start") + beats) - dragged.num ("start");
    std::vector<int> main;                  // the rows of tracks, without what is folded out below them
    for (int i = 0; i < (int) rows.size(); ++i)
        if (rows[(size_t) i].active)
            main.push_back (i);
    const auto placeOf = [&] (const String& holder)
    {
        for (size_t i = 0; i < main.size(); ++i)
            if (rows[(size_t) main[i]].holder == holder)
                return (int) i;
        return -1;
    };

    std::vector<const Entity*> clips;
    for (auto& id : session.selectedClips)
        if (auto* c = d.find (id))
        {
            clips.push_back (c);
            by = jmax (by, -c->num ("start"));
        }

    const auto over = rowNear (y);
    const auto from = placeOf (dragged.parent()), to = over >= 0 ? placeOf (rows[(size_t) over].holder) : -1;
    const auto down = from >= 0 && to >= 0 ? to - from : 0;
    const bool fits = std::all_of (clips.begin(), clips.end(), [&] (auto* c)
    {
        const auto place = placeOf (c->parent()) + down;
        if (placeOf (c->parent()) < 0 || ! isPositiveAndBelow (place, (int) main.size()))
            return false;
        auto& r = rows[(size_t) main[(size_t) place]];
        return ! r.bus && r.holder.isNotEmpty() && r.audio == (c->type == "audio");
    });

    Changes out;
    if (over >= 0 && ! rows[(size_t) over].active && ! rows[(size_t) over].isLine() && std::all_of (clips.begin(), clips.end(), [] (auto* c) { return c->type == "audio"; }))
    {
        // into one lane, all of them
        auto& r = rows[(size_t) over];
        if (r.fresh)
            out.push_back (edits::addPlaylist (d, r.track, r.holder));
        for (auto* c : clips)
            out.push_back (Change::set (c->id, { { "start", c->num ("start") + by }, { "parent", r.holder } }));
        return out;
    }
    for (auto* c : clips)
    {
        Props p { { "start", c->num ("start") + by } };
        if (fits && down != 0)
            p["parent"] = rows[(size_t) main[(size_t) (placeOf (c->parent()) + down)]].holder;
        out.push_back (Change::set (c->id, p));
    }
    return out;
}

//==============================================================================
Rectangle<float> Timeline::boundsOf (const Entity& c, const Row& r) const
{
    const auto beats = c.type == "audio" ? edits::secondsToBeats (shown(), edits::spanOf (shown(), c).end) - c.num ("start") : c.num ("length");
    const auto x1 = xOf (c.num ("start")), x2 = xOf (c.num ("start") + beats);
    return { x1, (float) r.y + 2, x2 - x1, (float) r.height - 4 };
}

Rectangle<float> Timeline::toMainButton() const
{
    for (auto& r : rows)
        if (! r.active && session.range.lanes.size() == 1 && r.holder == session.range.lanes.front())
        {
            const auto x2 = xOf (edits::secondsToBeats (session.doc(), session.range.seconds.end));
            return { x2 - 66, (float) r.y + 5, 62, 18 };
        }
    return {};
}

Timeline::Hit Timeline::hitTest (Point<float> p, bool crosses) const
{
    Hit h;
    h.row = rowAt (p.y);
    if (h.row < 0 || p.x < (float) panelWidth() || rows[(size_t) h.row].bus)
        return h;

    if (toMainButton().contains (p))
    {
        h.zone = Zone::toMain;
        return h;
    }

    auto& row = rows[(size_t) h.row];
    if (row.isLine())
    {
        h.zone = Zone::line;
        float nearest = touch::reach (9);
        for (auto* point : automation::pointsOf (session.doc(), row.target))
            if (const auto away = p.getDistanceFrom ({ xOf (point->num ("start")), yOf (point->num ("value"), row) }); away < nearest)
            {
                nearest = away;
                h.zone = Zone::point;
                h.clip = point->id;
            }
        return h;
    }
    h.zone = Zone::range;

    // the centre of a fade; in a crossfade the clips lie on top of each other
    if (row.audio && row.active)
        for (auto* c : session.doc().childrenOf (row.holder))
            if (c->type == "audio")
                for (auto& centre : centresShown (*c, boundsOf (*c, row)))
                    if (p.getDistanceFrom (centre) < touch::reach (8))
                    {
                        h.clip = c->id;
                        h.zone = Zone::centre;
                        return h;
                    }

    // the whole crossfade, but for the corners and the edges, which belong to the single clips
    if (row.audio && row.active && crosses)
        if (const auto cross = edits::crossAt (session.doc(), row.holder, session.doc().tempo().secondsAt (beatAt (p.x))))
        {
            const auto x1 = xOf (edits::secondsToBeats (session.doc(), cross->span.start)), x2 = xOf (edits::secondsToBeats (session.doc(), cross->span.end));
            const auto edge = jmin (5.0f, (x2 - x1) / 5);
            const bool corner = p.y < (float) row.y + 19 && (p.x < x1 + 14 || p.x > x2 - 14);
            const auto ofClip = hitTest (p, false).zone;        // the level in dB and the warp markers can still be reached
            if (x2 - x1 >= 6 && p.x > x1 + edge && p.x < x2 - edge && ! corner && ofClip != Zone::gain && ofClip != Zone::pin)
            {
                h.zone = Zone::cross;
                h.clip = cross->first;
                h.second = cross->second;
                return h;
            }
        }

    for (auto* c : session.doc().childrenOf (row.holder))
    {
        if (c->type != (row.audio ? "audio" : "midi"))
            continue;
        const auto b = boundsOf (*c, row);
        if (! b.contains (p))
            continue;

        h.clip = c->id;
        const auto edge = jmin (touch::reach (7), b.getWidth() / 4);
        const auto upper = b.getY() + jmin (touch::isFinger() ? 26.0f : 16.0f, jmax (16.0f, b.getHeight() / 3));     // where the handles are

        if (row.audio)
        {
            const auto inHandle = (float) xOfTime (*c, c->num ("offset") + c->num ("fadeIn")), outHandle = (float) xOfTime (*c, c->num ("offset") + c->num ("length") - c->num ("fadeOut"));
            if (row.active && p.y < upper)
                for (auto& [i, x] : pinsShown (*c, b))
                    if (std::abs (p.x - x) < touch::reach (6))
                    {
                        h.zone = Zone::pin;
                        h.pin = i;
                        return h;
                    }
            if (const auto close = jmin (touch::reach (8), jmax (8.0f, b.getWidth() / 4)); b.getWidth() > 24 && p.y < upper)
            {
                if (std::abs (p.x - inHandle - 5) < close)  { h.zone = Zone::fadeIn;  return h; }
                if (std::abs (p.x - outHandle + 5) < close) { h.zone = Zone::fadeOut; return h; }
            }
            if (b.getWidth() > 80 && p.x < b.getX() + 46 && p.y > b.getBottom() - 15)
            {
                h.zone = Zone::gain;
                return h;
            }
        }

        if (p.x < b.getX() + edge)              h.zone = Zone::trimStart;
        else if (p.x > b.getRight() - edge)     h.zone = Zone::trimEnd;
        else                                    h.zone = p.y < b.getCentreY() && ! touch::isFinger() ? Zone::range : Zone::move;
        return h;
    }
    return h;
}

String Timeline::getTooltip()
{
    switch (loopPartAt (getMouseXYRelative().toFloat()))
    {
        case LoopPart::fresh:   return session.loop().on ? "Click: go there. Drag: a loop from here to there" : "Click: go there. Drag: selects from here to there on all tracks";
        case LoopPart::from:
        case LoopPart::to:
        case LoopPart::all:     return "The loop. Drag it, or one of its ends";
        case LoopPart::none:    break;
    }
    if (tempoArea().contains (getMouseXYRelative()))
        return tempoPointAt (getMouseXYRelative().toFloat()).isNotEmpty() ? "Drag to change the tempo, with Ctrl in tenths and off the grid. Double-click deletes the point. Right-click for more"
                                                                          : "The tempo of the song, for everybody. Click to add a point";
    if (session.pencil != Session::Pencil::off)
        if (const auto h = hitTest (getMouseXYRelative().toFloat()); h.row >= 0 && (rows[(size_t) h.row].isLine() || (rows[(size_t) h.row].audio && h.clip.isNotEmpty())))
            return rows[(size_t) h.row].isLine() || session.view.pixelsPerBeat > 700 ? String() : "Pencil: seen closely enough, the sound itself can be drawn. Ctrl and wheel zooms, Alt and wheel makes the wave taller";
    switch (hitTest (getMouseXYRelative().toFloat()).zone)
    {
        case Zone::move:        return "Drag to move. With Ctrl off the grid, with Alt copy, with Alt and Shift slide the sound inside the clip";
        case Zone::trimStart:
        case Zone::trimEnd:     return "Drag to trim";
        case Zone::fadeIn:
        case Zone::fadeOut:
        {
            const auto h = hitTest (getMouseXYRelative().toFloat());
            const auto* c = session.doc().find (h.clip);
            return c != nullptr && edits::jointOf (session.doc(), *c, h.zone == Zone::fadeOut) ? "Drag down for a crossfade between the two clips, sideways to fade only this one" : "Drag to fade";
        }
        case Zone::joint:       break;
        case Zone::cross:       return "Drag the crossfade left or right: one clip gets longer, the other shorter. A click selects it, Delete removes it";
        case Zone::centre:      return "The centre of the fade: drag it. Right-click for the curve";
        case Zone::gain:        return "Drag up or down for clip gain";
        case Zone::line:        return "Click: a point. Drag: selects a stretch. Right-click: copy, paste, delete";
        case Zone::point:       return "Drag to move the point. Double-click deletes it";
        case Zone::pin:         return "Warp marker: drag it to where this hit belongs. Double-click deletes it";
        case Zone::toMain:      return "Copy this selection to the track, where it is heard";
        case Zone::range:
        case Zone::nothing:     break;
    }
    return {};
}

void Timeline::mouseMove (const MouseEvent& e)
{
    const auto under = rowAt (e.position.y);
    if (under >= 0 && rows[(size_t) under].isLine())    session.lineUnderMouse = rows[(size_t) under].target;
    else                                                session.lineUnderMouse.reset();
    if (session.pencil != Session::Pencil::off && e.position.x >= (float) panelWidth())
        if (const auto h = hitTest (e.position); tempoArea().toFloat().contains (e.position) || (h.row >= 0 && (rows[(size_t) h.row].isLine() || (rows[(size_t) h.row].audio && h.clip.isNotEmpty()))))
            return setMouseCursor (look::pencilCursor());
    if (const auto part = loopPartAt (e.position); part != LoopPart::none)
        return setMouseCursor (part == LoopPart::from || part == LoopPart::to ? MouseCursor::LeftRightResizeCursor
                               : part == LoopPart::all ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor);
    if (tempoArea().toFloat().contains (e.position))
        return setMouseCursor (tempoPointAt (e.position).isNotEmpty() ? MouseCursor::DraggingHandCursor : MouseCursor::CrosshairCursor);
    switch (hitTest (e.position).zone)
    {
        case Zone::range:       setMouseCursor (MouseCursor::IBeamCursor); break;
        case Zone::move:        setMouseCursor (e.mods.isAltDown() && e.mods.isShiftDown() ? MouseCursor::LeftRightResizeCursor : e.mods.isAltDown() ? MouseCursor::CopyingCursor : MouseCursor::DraggingHandCursor); break;
        case Zone::trimStart:   setMouseCursor (MouseCursor::LeftEdgeResizeCursor); break;
        case Zone::trimEnd:     setMouseCursor (MouseCursor::RightEdgeResizeCursor); break;
        case Zone::fadeIn:
        case Zone::fadeOut:
        {
            const auto h = hitTest (e.position);
            const auto* c = session.doc().find (h.clip);
            setMouseCursor (c != nullptr && edits::jointOf (session.doc(), *c, h.zone == Zone::fadeOut) ? look::crossfadeCursor() : MouseCursor (MouseCursor::DraggingHandCursor));
            break;
        }
        case Zone::joint:       setMouseCursor (look::crossfadeCursor()); break;
        case Zone::cross:       setMouseCursor (MouseCursor::DraggingHandCursor); break;
        case Zone::centre:      setMouseCursor (MouseCursor::LeftRightResizeCursor); break;
        case Zone::gain:        setMouseCursor (MouseCursor::UpDownResizeCursor); break;
        case Zone::line:        setMouseCursor (MouseCursor::CrosshairCursor); break;
        case Zone::point:       setMouseCursor (MouseCursor::DraggingHandCursor); break;
        case Zone::pin:         setMouseCursor (MouseCursor::LeftRightResizeCursor); break;
        case Zone::toMain:      setMouseCursor (MouseCursor::PointingHandCursor); break;
        case Zone::nothing:     setMouseCursor (MouseCursor::NormalCursor); break;
    }
}

void Timeline::mouseDown (const MouseEvent& e)
{
    dragging = goesThere = false;
    preview.clear();
    loopPart = LoopPart::none;
    freeHand = e.mods.isCommandDown();
    drag = hitTest (e.position, ! e.mods.isAnyModifierKeyDown());
    dragStart = e.position;
    dragBeat = rangeFrom = beatAt (e.position.x);
    // from the line or the pointer itself, wherever they stand
    lineTaken = false;
    for (auto at : { session.pointer(), std::optional<double> (session.getBeat()) })
        if (at && ! lineTaken && std::abs (xOf (*at) - e.position.x) <= 6)
        {
            rangeFrom = *at;
            lineTaken = true;
        }
    drawing = Drawing::nothing;
    if (e.mods.isAltDown() && drag.zone == Zone::range && drag.clip.isNotEmpty() && ! e.mods.isPopupMenu())
        drag.zone = Zone::move;                 // with Alt the whole clip is taken hold of
    slipping = e.mods.isAltDown() && e.mods.isShiftDown() && drag.zone == Zone::move && drag.row >= 0 && rows[(size_t) drag.row].audio;
    copying = e.mods.isAltDown() && ! slipping && drag.zone == Zone::move;

    if (e.position.y < markerHeight && e.position.x >= (float) panelWidth())
    {
        drag = {};
        draggedMarker = markerAt (e.position);
        if (auto* m = session.doc().find (draggedMarker))
        {
            if (e.mods.isPopupMenu())
                return showMarkerMenu (std::exchange (draggedMarker, {}));
            if (m->num ("bpm") > 0 && ! session.canChangeTempo())
            {
                draggedMarker = {};
                return;
            }
            if (e.mods.isAltDown())
                return session.perform ({ Change::del (std::exchange (draggedMarker, {})) });
            session.clickAt (m->num ("start"));
        }
        else session.clickAt (snap (beatAt (e.position.x)));
        return;
    }
    if (e.position.y < rulerHeight() && e.position.x >= (float) panelWidth())
    {
        loopPart = loopPartAt (e.position);         // a click only goes there, see mouseUp
        drag = {};
        return;
    }
    if (tempoArea().toFloat().contains (e.position))
    {
        drag = {};
        if (! pencilDown (e))
            tempoDown (e);
        return;
    }
    if (drag.row < 0)
    {
        session.range = {};
        session.select ({}, {});
        if (e.mods.isPopupMenu() && e.position.y >= (float) top())
            tracks::newMenu (session).showMenuAsync (touch::menuHere());
        return;
    }
    if (drag.zone == Zone::toMain)
    {
        const auto r = session.range;
        session.range = {};
        session.perform (edits::copyRangeToActive (session.doc(), r.lanes.front(), r.seconds));
        return;
    }

    if (pencilDown (e))
        return;
    auto& row = rows[(size_t) drag.row];
    if (row.fresh)
    {
        drag = {};
        return session.clickAt (snap (beatAt (e.position.x)));      // nothing there yet
    }
    if (e.mods.isShiftDown() && ! slipping && ! row.isLine() && ! e.mods.isPopupMenu())
    {
        // up to here: more of the range, or more clips
        const auto r = session.range;
        if (! r.isEmpty())
        {
            const auto from = edits::secondsToBeats (session.doc(), r.seconds.start), to = edits::secondsToBeats (session.doc(), r.seconds.end);
            const auto beat = snap (beatAt (e.position.x));
            int first = drag.row, last = drag.row;
            for (int i = 0; i < (int) rows.size(); ++i)
                if (std::find (r.lanes.begin(), r.lanes.end(), rows[(size_t) i].holder) != r.lanes.end())
                {
                    first = jmin (first, i);
                    last = jmax (last, i);
                }
            selectRange (first, last, beat < to ? jmin (beat, from) : from, beat < to ? to : beat);
            drag = {};
            return session.sendChangeMessage();
        }
        if (drag.clip.isNotEmpty() && session.doc().find (session.selectedClip) != nullptr)
        {
            selectClipsUpTo (drag);
            drag = {};
            return;
        }
    }
    if (row.isLine() && e.mods.isPopupMenu())
    {
        const auto point = drag.zone == Zone::point ? drag.clip : String();
        const auto target = row.target;
        drag = {};
        return showLineMenu (target, point);
    }
    session.range = {};
    if (! row.isLine())
        session.lineRange = {};
    dragGesture = {};
    if (row.isLine())
    {
        if (drag.zone == Zone::point && e.mods.isAltDown())
        {
            session.perform ({ Change::del (drag.clip) });
            drag = {};
        }
        else if (drag.zone == Zone::line && ! session.lineRange.isEmpty())
        {
            session.lineRange = {};             // the first click only takes the selection away
            drag = {};
            session.sendChangeMessage();
        }
        return;
    }
    if (e.mods.isPopupMenu())
    {
        const auto clip = drag.clip;
        drag = {};
        if (clip.isNotEmpty() && session.selectedClips.count (clip) != 0)
            session.selectedClip = clip;        // the others stay selected
        else
            session.select (row.track, clip);
        if (session.doc().find (clip) != nullptr)
            showClipMenu (clip, beatAt (e.position.x));
        else
        {
            PopupMenu m;
            if (! row.audio && row.holder.isNotEmpty())
            {
                m.addItem ("New MIDI clip here", [safe = SafePointer<Timeline> (this), track = row.track, beat = beatAt (e.position.x)] { if (safe != nullptr) safe->addMidiClip (track, beat); });
                m.addSeparator();
            }
            tracks::addNewTo (m, session);
            m.showMenuAsync (touch::menuHere());
        }
        return;
    }
    // With Ctrl a click takes a clip in or out, but one can also drag it away: mouseUp knows which it was.
    // Without, a click on one of several leaves them together until then, as they may be moved.
    if (drag.clip.isNotEmpty() && (drag.zone == Zone::move || drag.zone == Zone::range) && e.mods.isCommandDown())
        return;
    if (drag.zone == Zone::cross)
        return session.selectCross (row.track, drag.clip, drag.second);
    // a click also goes there, but only once it is no drag: what is selected with the mouse leaves the line where it is
    goesThere = drag.zone == Zone::range;
    if (drag.zone != Zone::move || session.selectedClips.count (drag.clip) == 0)
        session.select (row.track, drag.clip);
}

/** The edit that the drag so far stands for, with what an edit group adds to it. */
Changes Timeline::changesFor (const MouseEvent& e)
{
    const auto c = changesForOne (e);
    if (drag.zone == Zone::gain || slipping)
        return c;
    const bool trimmed = drag.zone == Zone::trimStart || drag.zone == Zone::trimEnd;
    const auto all = drag.zone == Zone::move || trimmed ? edits::forGroup (session.doc(), c, copying) : edits::forPartners (session.doc(), c);
    if (! copying)
        return drag.zone == Zone::move || trimmed ? edits::placeOver (session.doc(), all, edits::movedBy (all), trimmed) : all;
    std::map<String, Props> places;
    for (auto& change : all)
        if (change.kind == Change::Kind::set && change.props.count ("start") != 0)
            for (auto* key : { "start", "parent" })
                if (const auto p = change.props.find (key); p != change.props.end())
                    places[change.id][key] = p->second;
    copied.clear();
    Changes made;
    for (auto& change : all)
        if (change.kind == Change::Kind::add || (change.kind == Change::Kind::set && places.count (change.id) == 0) || change.kind == Change::Kind::del)
            made.push_back (change);
    auto after = session.doc();
    after.apply ({ "preview", {}, made });
    const auto copies = edits::copyTo (after, places, &copied);
    made.insert (made.end(), copies.begin(), copies.end());
    return made;
}

Changes Timeline::changesForOne (const MouseEvent& e)
{
    const auto& d = session.doc();
    auto* c = d.find (drag.clip);
    if (c == nullptr)
        return {};      // somebody deleted it meanwhile

    const auto beats = (e.position.x - dragStart.x) / session.view.pixelsPerBeat;
    const auto span = edits::spanOf (d, *c);
    const auto start = c->num ("start"), end = edits::secondsToBeats (d, span.end);
    // how far the mouse has gone, in the time of the clip
    const auto clipSeconds = c->type == "audio" ? warp::timeOfBeat (d, *c, beatAt (e.position.x)) - warp::timeOfBeat (d, *c, dragBeat) : 0.0;

    switch (drag.zone)
    {
        case Zone::move:
        {
            if (slipping)
                return { Change::set (c->id, { { "offset", jlimit (0.0, jmax (0.0, warp::endOf (*c) - c->num ("length")), c->num ("offset") - clipSeconds) } }) };

            if (session.selectedClips.size() > 1 && session.selectedClips.count (c->id) != 0)
                return moveSelected (*c, beats, e.position.y);

            Props p { { "start", snap (start + beats) } };
            if (const auto over = rowAt (e.position.y); over >= 0)
                if (auto& row = rows[(size_t) over]; row.audio == (c->type == "audio") && row.holder.isNotEmpty())
                {
                    p["parent"] = row.holder;
                    if (row.fresh)
                        return { edits::addPlaylist (d, row.track, row.holder), Change::set (c->id, p) };
                }
            return { Change::set (c->id, p) };
        }
        case Zone::trimStart:   return edits::trim (d, c->id, snap (start + beats), end);
        case Zone::trimEnd:     return edits::trim (d, c->id, start, snap (end + beats));
        case Zone::fadeIn:      return { Change::set (c->id, { { "fadeIn", jlimit (0.0, c->num ("length") - c->num ("fadeOut"), c->num ("fadeIn") + clipSeconds) } }) };
        case Zone::fadeOut:     return { Change::set (c->id, { { "fadeOut", jlimit (0.0, c->num ("length") - c->num ("fadeIn"), c->num ("fadeOut") - clipSeconds) } }) };
        case Zone::joint:
        {
            // as many pixels to each side as the mouse has gone down
            const auto& t = d.tempo();
            return edits::stretchJoint (d, *c, jointAtEnd, t.secondsAt (beatAt (dragStart.x + e.position.y - dragStart.y)) - t.secondsAt (dragBeat));
        }
        case Zone::cross:
        {
            const auto& t = d.tempo();
            return edits::moveCross (d, drag.clip, drag.second, t.secondsAt (jmax (0.0, beatAt (e.position.x))) - t.secondsAt (dragBeat));
        }
        case Zone::centre:
        {
            // what the mouse took hold of stays under it
            const auto inSeconds = [&] (float x) { return d.tempo().secondsAt (beatAt (x)); };
            const auto spot = fades::at (d, c->parent(), jlimit (span.start, span.end, inSeconds (dragStart.x)));
            return fades::moveCentre (d, spot, spot.centre + inSeconds (e.position.x) - inSeconds (dragStart.x));
        }
        case Zone::gain:        return { Change::set (c->id, { { "gain", jlimit (-60.0, 24.0, c->num ("gain") + (dragStart.y - e.position.y) * 0.1) } }) };
        case Zone::point:
            if (isPositiveAndBelow (drag.row, (int) rows.size()) && rows[(size_t) drag.row].isLine())
                return { Change::set (c->id, { { "start", snap (jmax (0.0, beatAt (e.position.x))) }, { "value", valueAt (e.position.y, rows[(size_t) drag.row]) } }) };
            break;
        case Zone::pin:         return warp::movePin (d, c->id, drag.pin, snap (beatAt (e.position.x)));
        case Zone::line:
        case Zone::range:
        case Zone::toMain:
        case Zone::nothing:     break;
    }
    return {};
}

/** Where the handles of its fades are: at the place where the fade is half way. */
std::vector<Point<float>> Timeline::centresShown (const Entity& c, Rectangle<float> b) const
{
    std::vector<Point<float>> out;
    const auto from = c.num ("offset"), to = from + c.num ("length");
    const auto add = [&] (double silent, double loud, const char* curve, const char* centre)
    {
        if (std::abs (loud - silent) > 24)
            out.push_back ({ (float) (silent + (loud - silent) * c.num (centre)), b.getBottom() - (float) fades::gainAt (0.5, roundToInt (c.num (curve)), 0.5) * b.getHeight() });
    };
    add (exactX (c.num ("start")), xOfTime (c, from + c.num ("fadeIn")), "curveIn", "centreIn");
    add (xOfTime (c, to), xOfTime (c, to - c.num ("fadeOut")), "curveOut", "centreOut");
    return out;
}

std::vector<std::pair<int, float>> Timeline::pinsShown (const Entity& c, Rectangle<float> b) const
{
    std::vector<std::pair<int, float>> out;
    const auto pins = warp::pinsOf (c);
    const auto from = c.num ("offset"), length = c.num ("length");
    for (size_t i = 0; i < pins.size(); ++i)
        if (pins[i].time > from + 0.002 && pins[i].time < from + length - 0.002)
            if (const auto x = xOfTime (c, pins[i].time); x > b.getX() - 1 && x < b.getRight() + 1)
                out.push_back ({ (int) i, (float) x });
    return out;
}

//==============================================================================
double Timeline::sourceAt (const Entity& c, double x) const
{
    return warp::sourceAt (warp::pinsOf (c), warp::timeOfBeat (shown(), c, beatAt (x)));
}

double Timeline::samplesPerPixel (const Entity& c, double rate) const
{
    const auto middle = laneArea().toFloat().getIntersection ({ xOf (c.num ("start")), 0, (float) jlimit (1.0, 1.0e6, xOfTime (c, c.num ("offset") + c.num ("length")) - exactX (c.num ("start"))), 1.0e6f }).getCentreX();
    return (sourceAt (c, middle + 1) - sourceAt (c, middle)) * rate;
}

/** The pencil works in a sound while a pixel stands for no more samples than this. A stroke over the whole window then still fits. */
constexpr double closeEnough = 32;

draw::Dot Timeline::pencilAt (Point<float> p) const
{
    if (drawing == Drawing::tempo)
    {
        const auto r = Range<float> (yOfTempo (highestTempo), yOfTempo (lowestTempo));
        return { jmax (0.0, beatAt (p.x)), jmap ((double) r.clipValue (p.y), (double) r.getEnd(), (double) r.getStart(), lowestTempo, highestTempo) };
    }
    if (! isPositiveAndBelow (drag.row, (int) rows.size()))
        return {};
    auto& row = rows[(size_t) drag.row];
    if (drawing == Drawing::line)
        return { jmax (0.0, beatAt (p.x)), valueAt (p.y, row) };

    auto* c = session.doc().find (drag.clip);
    auto* samples = session.samplesOf (drawnFile);
    if (c == nullptr || samples == nullptr)
        return {};
    const auto b = boundsOf (*c, row), body = bodyOf (b, row);
    const bool one = edits::channelOf (*c, (int) samples->numChannels) >= 0;
    const auto height = body.getHeight() / (float) (one ? 1 : samples->numChannels);
    const auto centre = body.getY() + height * ((float) (one ? 0 : drawnChannel) + 0.5f);
    const auto scale = height / 2 * Decibels::decibelsToGain (c->num ("gain")) * session.view.waveZoom;
    const auto x = jlimit (b.getX(), b.getRight(), p.x);
    return { jlimit (0.0, (double) samples->lengthInSamples - 1, sourceAt (*c, x) * samples->sampleRate), jlimit (-1.0, 1.0, (centre - p.y) / scale) };
}

bool Timeline::pencilDown (const MouseEvent& e)
{
    if (session.pencil == Session::Pencil::off || e.mods.isPopupMenu())
        return false;
    if (tempoArea().toFloat().contains (e.position))
    {
        if (! session.canChangeTempo())
            return true;
        drawing = Drawing::tempo;
    }
    else if (! isPositiveAndBelow (drag.row, (int) rows.size()))
        return false;
    else if (rows[(size_t) drag.row].isLine())
        drawing = Drawing::line;
    else if (auto* c = session.doc().find (drag.clip); c != nullptr && c->type == "audio")
    {
        drawnFile = c->str ("file");
        auto* samples = session.samplesOf (drawnFile);
        if (samples == nullptr)
        {
            session.showMessage ("THIS SOUND IS NOT HERE YET. TRY AGAIN IN A MOMENT");
            return true;
        }
        if (samplesPerPixel (*c, samples->sampleRate) > closeEnough)
        {
            session.showMessage ("ZOOM IN CLOSER TO DRAW IN THE SOUND: CTRL AND WHEEL");
            return true;
        }
        const auto body = bodyOf (boundsOf (*c, rows[(size_t) drag.row]), rows[(size_t) drag.row]);
        drawnChannel = jlimit (0, (int) samples->numChannels - 1, (int) ((e.position.y - body.getY()) / body.getHeight() * (float) samples->numChannels));
        if (const auto only = edits::channelOf (*c, (int) samples->numChannels); only >= 0)
            drawnChannel = only;
        drawing = Drawing::wave;
    }
    else return false;

    session.range = {};
    drawn.clear();
    drawnLast = e.position;
    const auto dot = pencilAt (e.position);
    drawn[drawing == Drawing::wave ? std::round (dot.beat) : dot.beat] = dot.value;
    repaint();
    return true;
}

void Timeline::pencilDrag (const MouseEvent& e)
{
    using P = Session::Pencil;
    const bool wave = drawing == Drawing::wave;
    freeHand = e.mods.isCommandDown();
    auto from = pencilAt (session.pencil == P::free ? drawnLast : dragStart), to = pencilAt (e.position);
    if (session.pencil != P::free)
    {
        drawn.clear();
        if (! wave)
        {
            from.beat = snap (from.beat);
            to.beat = snap (to.beat);
        }
    }
    const bool back = to.beat < from.beat;
    const auto a = back ? to : from, b = back ? from : to;

    if (session.pencil == P::wave || session.pencil == P::triangle)
    {
        const bool round = session.pencil == P::wave;
        // one round for each step of the grid; in a sound, one round altogether
        const auto length = wave ? b.beat - a.beat : session.gridStep() > 0 ? session.gridStep() : 1.0;
        const auto low = wave ? -1.0 : drawing == Drawing::tempo ? lowestTempo : 0.0, high = wave ? 1.0 : drawing == Drawing::tempo ? highestTempo : 1.0;
        if (wave)
            for (auto i = std::round (a.beat); i <= b.beat; ++i)
                drawn[i] = jlimit (low, high, from.value + (to.value - from.value) * (round ? draw::waveAt : draw::triangleAt) ((i - a.beat) / jmax (1.0, length)));
        else
            for (auto& dot : (round ? draw::wave : draw::triangle) (a.beat, b.beat, from.value, to.value - from.value, length))
                drawn[dot.beat] = jlimit (low, high, dot.value);
    }
    else
    {
        // what was drawn there before is drawn over
        const auto first = wave ? std::round (a.beat) : a.beat, last = wave ? std::round (b.beat) : b.beat;
        drawn.erase (drawn.lower_bound (first), drawn.upper_bound (last));
        if (wave)
            for (auto i = first; i <= last; ++i)
                drawn[i] = last > first ? a.value + (b.value - a.value) * (i - first) / (last - first) : to.value;
        else
        {
            drawn[a.beat] = a.value;
            drawn[b.beat] = b.value;
        }
    }
    drawnLast = e.position;

    if (! wave && drawn.size() > 1)
    {
        preview = drawing == Drawing::tempo ? edits::writeTempo (session.doc(), drawnDots()) : Changes();
        if (drawing == Drawing::line)
        {
            automation::Line line;
            for (auto& [beat, value] : drawn)
                line.push_back ({ beat, value });
            auto& target = rows[(size_t) drag.row].target;
            preview = automation::write (session.doc(), target, line, session.engine().restingValue (session.doc(), target));
        }
        dragging = true;
        showPreview();
    }
    repaint();
}

std::vector<draw::Dot> Timeline::drawnDots() const
{
    std::vector<draw::Dot> out;
    for (auto& [beat, value] : drawn)
        out.push_back ({ beat, value });
    return out;
}

void Timeline::pencilUp()
{
    const auto what = std::exchange (drawing, Drawing::nothing);
    const auto dots = std::exchange (drawn, {});
    auto changes = std::exchange (preview, {});
    dragging = false;
    if (what == Drawing::wave && ! dots.empty())
    {
        draw::Stroke s;
        s.at = (int64) dots.begin()->first;
        s.channel = drawnChannel;
        for (auto& [i, value] : dots)
            s.values.push_back ((float) value);
        session.drawSamples (drawnFile, s);
    }
    else if (dots.size() == 1)
    {
        // a click: one point
        const auto [beat, value] = *dots.begin();
        if (what == Drawing::line && isPositiveAndBelow (drag.row, (int) rows.size()))
            changes = automation::addPoint (rows[(size_t) drag.row].target, beat, value, newId());
        else if (what == Drawing::tempo)
            changes = edits::addTempo (session.doc(), beat, std::round (value), newId());
    }
    if (what != Drawing::wave && ! changes.empty() && (what != Drawing::tempo || session.canChangeTempo()))
        session.perform (changes);
    drag = {};
    layoutRows();
}

/** One channel, in one plain colour from the lowest to the highest value of each column.
    Drawn as a closed shape and as finely as the screen is, so that there are no seams between the columns. */
template <typename LookAt>
static void fillWave (Graphics& g, Rectangle<int> part, float top, float height, double gain, LookAt&& lookAt)
{
    const auto fine = 1.0f / jlimit (1.0f, 3.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    const auto columns = roundToInt ((float) part.getWidth() / fine);
    if (columns < 1)
        return;
    const auto centre = top + height / 2, half = height / 2 - 0.5f, thin = jmax (0.35f, fine * 0.5f);
    const auto yAt = [&] (double v) { return centre - (float) jlimit (-1.0, 1.0, v * gain) * half; };
    std::vector<std::pair<float, float>> edges ((size_t) columns);
    for (int i = 0; i < columns; ++i)
    {
        const auto span = lookAt (part.getX() + i * (double) fine, part.getX() + (i + 1) * (double) fine);
        const auto high = yAt (span.high), low = yAt (span.low), middle = (high + low) / 2;
        edges[(size_t) i] = { jmin (high, middle - thin), jmax (low, middle + thin) };      // at least a thin line, also in silence
    }
    Path p;
    p.preallocateSpace (columns * 6 + 12);
    p.startNewSubPath ((float) part.getX(), edges.front().first);
    for (int i = 0; i < columns; ++i)
        p.lineTo ((float) part.getX() + ((float) i + 0.5f) * fine, edges[(size_t) i].first);
    p.lineTo ((float) part.getRight(), edges.back().first);
    p.lineTo ((float) part.getRight(), edges.back().second);
    for (int i = columns; --i >= 0;)
        p.lineTo ((float) part.getX() + ((float) i + 0.5f) * fine, edges[(size_t) i].second);
    p.lineTo ((float) part.getX(), edges.front().second);
    p.closeSubPath();
    g.fillPath (p);
}

/** Notes that are being recorded. They lie where the finished clip will have them. */
void Timeline::paintLiveNotes (Graphics& g, const String& track, Rectangle<float> area, Colour colour)
{
    const auto& notes = session.notesBeingRecorded (track);
    if (notes.empty())
        return;
    int low = 127, high = 0;
    for (auto& n : notes)
    {
        low = jmin (low, n.pitch);
        high = jmax (high, n.pitch);
    }
    // a little room, so that the first ones do not jump with every new key
    const auto middle = (low + high) / 2;
    low = jmin (low, middle - 6);
    high = jmax (high, middle + 6);
    const auto h = jlimit (2.0f, 7.0f, area.getHeight() / (float) (high - low + 1));
    g.setColour (colour);
    for (auto& n : notes)
        g.fillRect (xOf (n.start), jmap ((float) n.pitch, (float) low, (float) high, area.getBottom() - h, area.getY()),
                    jmax (2.0f, xOf (n.start + n.length) - xOf (n.start) - 1), h - 1);
}

/** What is being recorded, as far as it has come. */
void Timeline::paintLiveWave (Graphics& g, const String& track, Rectangle<float> area, Colour colour)
{
    const auto* w = session.liveWave (track);
    const auto part = area.getSmallestIntegerContainer().getIntersection (g.getClipBounds().expanded (2, 0));
    if (w == nullptr || w->pieces.empty() || part.isEmpty())
        return;
    const auto& tempo = shown().tempo();
    const auto pieceAt = [&] (double x) { return tempo.secondsAt (jmax (0.0, beatAt (x))) * Session::LiveWave::perSecond - w->first; };
    const auto many = (int) w->pieces.size();
    const auto from = jmax (part.getX(), (int) std::floor (exactX (tempo.beatAt ((double) w->first / Session::LiveWave::perSecond))));
    const auto to = jmin (part.getRight(), (int) std::ceil (exactX (tempo.beatAt ((double) (w->first + many) / Session::LiveWave::perSecond))));
    if (to <= from)
        return;
    g.setColour (colour);
    fillWave (g, part.withX (from).withRight (to), area.getY(), area.getHeight(), session.view.waveZoom, [&] (double x1, double x2)
    {
        const auto a = jlimit (0, many - 1, (int) std::floor (pieceAt (x1))), b = jlimit (a, many - 1, (int) std::ceil (pieceAt (x2)) - 1);
        int low = 127, high = -127;
        for (int i = a; i <= b; ++i)
        {
            low = jmin (low, (int) w->pieces[(size_t) i][0]);
            high = jmax (high, (int) w->pieces[(size_t) i][1]);
        }
        return low > high ? Wave::Span() : Wave::Span { (float) low / 127.0f, (float) high / 127.0f };
    });
}

void Timeline::paintWave (Graphics& g, Rectangle<int> area, const Wave& wave, int only, double from, double to, double gain)
{
    const auto part = area.getIntersection (g.getClipBounds().expanded (2, 0));
    if (part.isEmpty() || to <= from)
        return;
    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area);
    const auto channels = only >= 0 ? 1 : wave.getNumChannels();
    const auto height = (float) area.getHeight() / (float) channels;
    const auto begin = from * wave.getSampleRate(), perPixel = (to - from) * wave.getSampleRate() / area.getWidth();
    for (int c = 0; c < channels; ++c)
        fillWave (g, part, (float) area.getY() + height * (float) c, height, gain,
                  [&] (double x1, double x2) { return wave.look (jmax (c, only), begin + (x1 - area.getX()) * perPixel, begin + (x2 - area.getX()) * perPixel); });
}

void Timeline::paintSamples (Graphics& g, Rectangle<int> area, const String& file, int only, double from, double to, double gain)
{
    auto* in = session.samplesOf (file);
    if (in == nullptr || to <= from || area.isEmpty())
        return;
    const auto perPixel = (to - from) * in->sampleRate / area.getWidth();
    const auto begin = from * in->sampleRate;
    // only what is painted now: while playing that is a narrow stripe
    const auto part = area.getIntersection (g.getClipBounds().expanded (2, 0));
    if (part.isEmpty())
        return;
    const auto first = (int64) std::floor (begin + (part.getX() - area.getX()) * perPixel) - 2;
    const auto count = (int) std::ceil (part.getWidth() * perPixel) + 5;
    const auto channels = (int) in->numChannels;
    AudioBuffer<float> data (channels, count);
    data.clear();
    if (const auto start = jmax ((int64) 0, first), end = jmin (in->lengthInSamples, first + count); end > start)
        in->read (&data, (int) (start - first), (int) (end - start), start, true, true);

    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area);
    const auto height = (float) area.getHeight() / (float) (only >= 0 ? 1 : channels);
    const auto xAt = [&] (int i) { return (float) (area.getX() + ((double) (first + i) - begin) / perPixel); };
    for (int c = 0; c < channels; ++c)
    {
        if (only >= 0 && c != only)
            continue;
        auto* v = data.getWritePointer (c);
        draw::apply (session.strokesIn (file), c, first, v, count);
        if (drawing == Drawing::wave && file == drawnFile && c == drawnChannel)
            for (auto i = drawn.lower_bound ((double) first); i != drawn.end() && i->first < (double) (first + count); ++i)
                v[(int) ((int64) i->first - first)] = (float) i->second;

        const auto top = (float) area.getY() + height * (float) (only >= 0 ? 0 : c), centre = top + height / 2;
        const auto yAt = [&] (float value) { return jlimit (top, top + height, centre - (float) (value * gain) * height / 2); };
        if (perPixel > 1.5)
        {
            fillWave (g, part, top, height, gain, [&] (double x1, double x2)
            {
                const auto a = jlimit (0, count - 1, (int) ((x1 - area.getX()) * perPixel + begin - (double) first)), b = jlimit (a, count - 1, (int) ((x2 - area.getX()) * perPixel + begin - (double) first));
                const auto range = FloatVectorOperations::findMinAndMax (v + a, b - a + 1);
                return Wave::Span { range.getStart(), range.getEnd() };
            });
            continue;
        }
        Path line;
        for (int i = 0; i < count; ++i)
            if (i == 0)     line.startNewSubPath (xAt (i), yAt (v[i]));
            else            line.lineTo (xAt (i), yAt (v[i]));
        g.strokePath (line, PathStrokeType (1.3f));
        if (perPixel < 0.16)
            for (int i = 0; i < count; ++i)
                g.fillEllipse (Rectangle<float> (4, 4).withCentre ({ xAt (i), yAt (v[i]) }));
    }
}

void Timeline::showClipMenu (const String& id, double beat)
{
    PopupMenu m;
    if (auto* c = session.doc().find (id); c != nullptr && c->type == "audio")
    {
        const auto spot = fades::at (session.doc(), c->parent(), session.doc().tempo().secondsAt (beat));
        if (spot.exists() && (spot.in == id || spot.out == id))
        {
            addFadeMenu (m, session, spot);
            m.addSeparator();
        }
        const bool open = session.clipEqShown && session.selectedClip == id;
        m.addItem ("Clip EQ", true, open, [&s = session, id, open, track = edits::trackOf (session.doc(), c->parent())]
        {
            if (s.selectedClip != id)
                s.select (track, id);
            s.showClipEq (! open);
        });
    }
    addClipMenu (m, session, id);
    if (auto* c = session.doc().find (id); c != nullptr && c->type == "audio" && warp::isOn (*c))
    {
        m.addSeparator();
        m.addItem ("Warp marker here", [&s = session, id, beat] { s.performWarp (warp::addPin (s.doc(), id, beat)); });
    }
    m.showMenuAsync (touch::menuHere());
}

void Timeline::mouseDrag (const MouseEvent& e)
{
    if (drawing != Drawing::nothing)
        return pencilDrag (e);
    if (e.position.getDistanceFrom (dragStart) < 3 && ! dragging)
        return;
    goesThere = false;
    freeHand = e.mods.isCommandDown();
    if (loopPart != LoopPart::none)
        return dragLoop (e);

    if (draggedTempo.isNotEmpty())
    {
        // the song is only put on the new tempo when the point is let go
        dragging = true;
        preview = tempoDragged (e);
        return showPreview();
    }

    if (draggedMarker.isNotEmpty())
    {
        if (dragGesture.isEmpty())
            dragGesture = newId();
        if (session.doc().find (draggedMarker) != nullptr)
            session.perform ({ Change::set (draggedMarker, { { "start", snap (beatAt (e.position.x)) } }) }, dragGesture);
        return;
    }

    if (drag.zone == Zone::line && isPositiveAndBelow (drag.row, (int) rows.size()) && rows[(size_t) drag.row].isLine())
    {
        const auto a = jmax (0.0, rangeStart()), b = snap (jmax (0.0, beatAt (e.position.x)));
        dragging = true;
        session.lineRange = { rows[(size_t) drag.row].target, jmin (a, b), jmax (a, b) };
        return repaint();
    }
    if (drag.zone == Zone::range && drag.row >= 0)
        return selectRange (drag.row, rowNear (e.position.y), rangeStart(), snap (beatAt (e.position.x)));

    if (! dragging && drag.zone == Zone::move && session.selectedClips.count (drag.clip) == 0 && drag.row >= 0)
        session.select (rows[(size_t) drag.row].track, drag.clip);
    if (! dragging && (drag.zone == Zone::fadeIn || drag.zone == Zone::fadeOut) && e.position.y - dragStart.y > std::abs (e.position.x - dragStart.x))
        if (auto* c = session.doc().find (drag.clip); c != nullptr && edits::jointOf (session.doc(), *c, drag.zone == Zone::fadeOut))
        {
            jointAtEnd = drag.zone == Zone::fadeOut;
            drag.zone = Zone::joint;
        }
    dragging = true;
    if (drag.zone == Zone::move && session.overPads && session.overPads (e.getScreenPosition(), drag.clip, false))
    {
        // over the window with the pads: nothing moves here
        setMouseCursor (MouseCursor::CopyingCursor);
        preview.clear();
        return showPreview();
    }
    preview = changesFor (e);
    showPreview();
}

/** What is in the hand, here and for the others. */
void Timeline::showPreview()
{
    previewDocument = session.shownDoc();
    previewDocument.apply ({ "preview", {}, preview });
    session.showDrag (preview);
    repaint();
}

void Timeline::mouseUp (const MouseEvent& e)
{
    const ScopeGuard done { [this] { session.endDrag(); } };
    if (drawing != Drawing::nothing)
        return pencilUp();
    if (draggedTempo.isNotEmpty())
    {
        const auto change = std::exchange (preview, {});
        draggedTempo = {};
        if (std::exchange (dragging, false) && ! change.empty() && session.canChangeTempo())
            session.perform (change, dragGesture);
        dragGesture = {};
        return layoutRows();
    }
    if (draggedMarker.isNotEmpty())
    {
        draggedMarker = dragGesture = {};
        return;
    }
    if (const auto part = std::exchange (loopPart, LoopPart::none); part != LoopPart::none)
    {
        if (std::exchange (dragging, false))
        {
            if (session.shownLoop().on)
                session.setLoop (draggedLoop);
            else
                session.sendChangeMessage();
        }
        else if (e.getNumberOfClicks() < 2)
            session.clickAt (snap (beatAt (e.position.x)));
        else
            session.locate (snap (beatAt (e.position.x)));
        return repaint();
    }
    if (drag.zone == Zone::line && isPositiveAndBelow (drag.row, (int) rows.size()))
    {
        const auto& row = rows[(size_t) drag.row];
        drag = {};
        if (! std::exchange (dragging, false))
        {
            freshPoint = newId();
            session.perform (automation::addPoint (row.target, session.snap (jmax (0.0, beatAt (e.position.x))), valueAt (e.position.y, row), freshPoint));
        }
        session.sendChangeMessage();
        return repaint();
    }
    if (std::exchange (goesThere, false))
        session.clickAt (snap (dragBeat));
    if (drag.zone == Zone::range && ! session.range.isEmpty())
    {
        // the playhead stays where it was put; a loop follows the selection
        const auto from = edits::secondsToBeats (session.doc(), session.range.seconds.start), to = edits::secondsToBeats (session.doc(), session.range.seconds.end);
        if (session.loop().on)
            session.setLoop ({ from, to, true });
        session.sendChangeMessage();
    }
    else if (! dragging && drag.clip.isNotEmpty() && drag.row >= 0
             && (drag.zone == Zone::move || drag.zone == Zone::range || drag.zone == Zone::gain || drag.zone == Zone::trimStart || drag.zone == Zone::trimEnd))
    {
        const auto& row = rows[(size_t) drag.row];
        const auto cross = row.audio && row.active && ! e.mods.isAnyModifierKeyDown() ? edits::crossAt (session.doc(), row.holder, session.doc().tempo().secondsAt (beatAt (e.position.x))) : std::nullopt;
        const auto wide = [&] (const edits::Span& s) { return xOf (edits::secondsToBeats (session.doc(), s.end)) - xOf (edits::secondsToBeats (session.doc(), s.start)) >= 6; };
        if (cross && wide (cross->span))
            session.selectCross (row.track, cross->first, cross->second);
        else if (drag.zone != Zone::move && drag.zone != Zone::range)
            {}          // what lies under these is chosen already
        else if (e.mods.isCommandDown())
            session.toggleClip (rows[(size_t) drag.row].track, drag.clip);
        else if (session.selectedClips.size() > 1)
            session.select (rows[(size_t) drag.row].track, drag.clip);
    }
    if (dragging && drag.zone == Zone::move && session.overPads && session.overPads (e.getScreenPosition(), drag.clip, true))
    {
        dragging = false;
        preview.clear();
        showPreview();
        copied.clear();
    }
    if (dragging)
    {
        // worked out again, in case the document changed since the last mouse move
        const auto changes = changesFor (e);
        dragging = false;
        preview.clear();
        session.perform (changes, dragGesture);
        if (drag.zone == Zone::cross && changes.empty() && std::abs (e.position.x - dragStart.x) > 3)
            session.showMessage ("ONE OF THE CLIPS HAS NO MORE SOUND IN THIS DIRECTION");
        if (drag.zone == Zone::joint)
            if (auto* c = session.doc().find (drag.clip))
                if (const auto j = edits::jointOf (session.doc(), *c, jointAtEnd); j && j->end - j->start < 0.001)
                    session.showMessage ("THERE IS NO MORE SOUND BEYOND THE EDGES OF THESE CLIPS");
        if (copying && ! copied.empty())
            session.selectClips (std::exchange (copied, {}));
    }
    copying = false;
    drag = {};
    repaint();
}

String Timeline::markerAt (Point<float> p) const
{
    String found;
    int number = 0;
    for (auto* m : session.markers())       // the last one drawn lies on top
        if (const auto x = xOf (m->num ("start")); p.x >= x - 3 && p.x < x + markerWidth (Session::markerLabel (*m, ++number)))
            found = m->id;
    return found;
}

float Timeline::markerWidth (const String& label) const
{
    return 14 + jmin (140.0f, GlyphArrangement::getStringWidth (look::font (9.5f), label));
}

void Timeline::showMarkerMenu (const String& id)
{
    auto* m = session.doc().find (id);
    if (m == nullptr)
        return;
    PopupMenu menu;
    menu.addItem ("Rename...", [&s = session, id, name = m->str ("name")]
    {
        askForName ("Rename marker", name, [&s, id] (String n) { s.perform ({ Change::set (id, { { "name", n } }) }); });
    });
    PopupMenu colours;
    tracks::addColoursTo (colours, session, { id });
    menu.addSubMenu ("Colour", colours);
    menu.addSeparator();
    const auto bpm = m->num ("bpm");
    menu.addItem (bpm > 0 ? "Tempo: " + Session::tempoText (bpm) + "..." : String ("Tempo..."), [&s = session, id, now = Session::tempoText (bpm > 0 ? bpm : session.doc().tempo().bpmAt (m->num ("start")))]
    {
        askForName ("Tempo from this marker on", now, [&s, id] (String text) { s.setMarkerTempo (id, text.replaceCharacter (',', '.').getDoubleValue()); });
    });
    if (bpm > 0)
        menu.addItem ("No tempo of its own", [&s = session, id] { s.setMarkerTempo (id, 0); });
    menu.addSeparator();
    menu.addItem ("Delete", [&s = session, id, bpm] { if (bpm <= 0 || s.canChangeTempo()) s.perform ({ Change::del (id) }); });
    menu.showMenuAsync (touch::menuHere());
}

void Timeline::mouseDoubleClick (const MouseEvent& e)
{
    if (e.position.y < markerHeight && e.position.x >= (float) panelWidth())
    {
        const auto id = markerAt (e.position);
        if (auto* m = session.doc().find (id))
            askForName ("Rename marker", m->str ("name"), [&s = session, id] (String n) { s.perform ({ Change::set (id, { { "name", n } }) }); });
        else
            session.addMarker (session.snap (beatAt (e.position.x)));
        return;
    }
    if (tempoArea().toFloat().contains (e.position))
    {
        if (const auto id = tempoPointAt (e.position); id.isNotEmpty() && e.getNumberOfClicks() == 2 && session.canChangeTempo())
            session.perform (edits::deleteTempo (session.doc(), id));
        return;
    }
    const auto h = hitTest (e.position, false);
    if (session.pencil != Session::Pencil::off && h.row >= 0 && (rows[(size_t) h.row].isLine() || rows[(size_t) h.row].audio))
        return;
    if (h.row >= 0 && rows[(size_t) h.row].isLine() && h.zone == Zone::point && h.clip == std::exchange (freshPoint, {}))
        return;                     // two quick clicks made it: it stays
    if (h.row >= 0 && rows[(size_t) h.row].isLine())
    {
        if (h.zone == Zone::point)
            session.perform ({ Change::del (h.clip) });
        return;
    }
    if (h.zone == Zone::pin)
        return session.performWarp (warp::deletePin (session.doc(), h.clip, h.pin));
    if (auto* c = session.doc().find (h.clip); c != nullptr && warp::isOn (*c) && e.position.y < (float) rows[(size_t) h.row].y + 20)
        return session.performWarp (warp::addPin (session.doc(), h.clip, beatAt (e.position.x)));
    if (auto* c = session.doc().find (h.clip); c != nullptr && (c->type == "midi" || c->type == "audio"))
        chooseSpan (rows[(size_t) h.row].track, *c);
    if (auto* c = session.doc().find (h.clip); c != nullptr && c->type == "midi" && session.openNotes)
        return session.openNotes (session.selectedClips.count (h.clip) != 0 ? session.selectedClips : std::set<String> { h.clip });
    if (h.row < 0 || rows[(size_t) h.row].audio || rows[(size_t) h.row].bus || h.clip.isNotEmpty())
        return;

    addMidiClip (rows[(size_t) h.row].track, beatAt (e.position.x));
}

/** What can be done with a stretch of a line. */
void Timeline::showLineMenu (const automation::Target& t, const String& point)
{
    auto& s = session;
    const bool chosen = ! s.lineRange.isEmpty() && s.lineRange.target == t, any = ! automation::pointsOf (s.doc(), t).empty();
    PopupMenu m;
    if (point.isNotEmpty())
    {
        m.addItem ("Delete this point", [&s, point] { s.perform ({ Change::del (point) }); });
        m.addSeparator();
    }
    m.addItem ("Copy", chosen && any, false, [&s] { s.copyLine(); });
    m.addItem (s.pointer() ? "Paste at the pointer" : "Paste at the playback line", s.hasCopiedLine(), false, [&s, t] { s.pasteLine (t, s.editBeat()); });
    m.addItem ("Delete", chosen && any, false, [&s] { s.deleteLine(); });
    m.addSeparator();
    m.addItem ("Clean all", any, false, [&s, t] { s.clearLine (t); });
    m.showMenuAsync (touch::menuHere());
}

/** The ruler gets the borders of a clip: as the loop if it is on, otherwise as what is selected. */
void Timeline::chooseSpan (const String& track, const Entity& clip)
{
    const auto span = edits::spanOf (session.doc(), clip);
    const auto from = clip.num ("start"), to = edits::secondsToBeats (session.doc(), span.end);
    if (session.loop().on)
        return session.setLoop ({ from, to, true });
    if (session.selectedClips.count (clip.id) == 0)
        session.select (track, clip.id);
    session.range.lanes = { clip.parent() };
    session.range.seconds = span;
    session.sendChangeMessage();
}

/** An empty clip of one bar. */
void Timeline::addMidiClip (const String& track, double beat)
{
    if (session.doc().find (track) == nullptr)
        return;
    const auto bar = edits::barLength (session.doc());
    const auto id = newId();
    session.perform ({ Change::add (id, "midi", { { "parent", track }, { "name", "MIDI" }, { "start", std::floor (jmax (0.0, beat) / bar) * bar }, { "length", bar } }) });
    session.select (track, id);
}

void Timeline::mouseWheelMove (const MouseEvent& e, const MouseWheelDetails& w)
{
    auto& v = session.view;
    if (e.mods.isAltDown() && ! e.mods.isShiftDown())
    {
        // the track under the mouse stays there
        const auto row = rowAt (e.position.y);
        const auto under = row >= 0 ? rows[(size_t) row].track : String();
        const auto part = row >= 0 ? (e.position.y - (float) rows[(size_t) row].y) / (float) jmax (1, rows[(size_t) row].height) : 0.0f;
        const bool active = row >= 0 && rows[(size_t) row].active;
        const auto lane = row >= 0 ? rows[(size_t) row].holder : String();
        const auto target = row >= 0 ? rows[(size_t) row].target : automation::Target();
        const auto factor = std::exp (w.deltaY * 1.0);
        for (auto& r : rows)
            if (r.active)
            {
                const auto now = v.trackHeights.find (r.track);
                if (now == v.trackHeights.end() || std::abs (exactHeights[r.track] - now->second) > 1)
                    exactHeights[r.track] = r.height;
                auto& exact = exactHeights[r.track];
                exact = jlimit ((double) lowestTrack, (double) highestTrack, exact * factor);      // small steps of the wheel add up
                v.trackHeights[r.track] = roundToInt (exact);
            }
        layoutRows();
        for (auto& r : rows)
            if (r.track == under && r.active == active && r.holder == lane && r.target == target)
            {
                scrollY += roundToInt ((float) r.y + part * (float) r.height - e.position.y);
                break;
            }
        session.viewChanged();
        layoutRows();
        tellPlace();
        return;
    }
    if (e.mods.isAltDown())
    {
        v.waveZoom = jlimit (1.0, 64.0, v.waveZoom * std::exp ((w.deltaY != 0 ? w.deltaY : w.deltaX) * 1.4));
        session.showMessage (v.waveZoom < 1.05 ? String ("WAVES AS TALL AS THEY ARE") : "WAVES DRAWN " + String (v.waveZoom, 1) + " TIMES TALLER", 1500);
        session.viewChanged();
        return;
    }
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        const auto under = beatAt (e.position.x);
        v.pixelsPerBeat = jlimit (1.0, ViewState::closest, v.pixelsPerBeat * std::exp (w.deltaY * 1.5));
        v.firstBeat = jmax (0.0, under - (e.position.x - (float) panelWidth()) / v.pixelsPerBeat);
        session.viewChanged();
        return;
    }

    const auto dx = e.mods.isShiftDown() && w.deltaX == 0 ? w.deltaY : w.deltaX;
    if (std::abs (dx) > 0)
    {
        v.firstBeat = jmax (0.0, v.firstBeat - dx * 400 / v.pixelsPerBeat);
        session.viewChanged();
    }
    if (! e.mods.isShiftDown() && w.deltaY != 0)
    {
        scrollY -= roundToInt (w.deltaY * 300);
        layoutRows();
        tellPlace();
    }
}

/** What is selected can be taken hold of with one finger, anything else moves along with the tracks under it. */
touch::One Timeline::touchOne (Point<float> p, Component& on)
{
    using touch::One;
    const auto row = rowAt (p.y);
    if (&on != this)
    {
        auto* panel = dynamic_cast<TrackPanel*> (&on);
        if (panel == nullptr)
            panel = on.findParentComponentOfClass<TrackPanel>();
        const bool ofTrack = panel != nullptr || dynamic_cast<LanePanel*> (&on) != nullptr || dynamic_cast<LinePanel*> (&on) != nullptr
                             || on.findParentComponentOfClass<LanePanel>() != nullptr || on.findParentComponentOfClass<LinePanel>() != nullptr;
        const bool isHeld = panel != nullptr && (panel->isSelected() || panel->isAtEdge (panel->getLocalPoint (this, p)));
        return ofTrack && ! isHeld ? One::panDown : One::drag;
    }
    if (p.x < (float) panelWidth())
        return One::panDown;
    const bool draws = session.pencil != Session::Pencil::off;
    if (p.y < rulerHeight())
        return p.y < markerHeight && markerAt (p).isEmpty() ? One::pan : One::drag;
    if (tempoArea().toFloat().contains (p))
        return draws || tempoPointAt (p).isNotEmpty() ? One::drag : One::pan;
    const auto h = hitTest (p);
    if (row < 0 || rows[(size_t) row].bus)
        return One::panOrFrame;
    if (h.zone == Zone::point || h.zone == Zone::toMain || (draws && (rows[(size_t) row].isLine() || (rows[(size_t) row].audio && h.clip.isNotEmpty()))))
        return One::drag;
    if (h.zone == Zone::line)
        return One::pan;
    if (h.clip.isEmpty())
        return One::panOrFrame;
    return session.selectedClips.count (h.clip) != 0 || (h.zone == Zone::cross && session.selectedCross == std::pair (h.clip, h.second)) ? One::drag : One::pan;
}

void Timeline::touchPan (Point<float> by)
{
    session.view.firstBeat = jmax (0.0, session.view.firstBeat - by.x / session.view.pixelsPerBeat);
    scrollY -= roundToInt (by.y);
    session.viewChanged();
    layoutRows();
    tellPlace();
}

void Timeline::touchZoom (float factor, bool upright, Point<float> centre)
{
    auto& v = session.view;
    if (! upright)
    {
        const auto under = beatAt (centre.x);
        v.pixelsPerBeat = jlimit (1.0, ViewState::closest, v.pixelsPerBeat * factor);
        v.firstBeat = jmax (0.0, under - (centre.x - (float) panelWidth()) / v.pixelsPerBeat);
        return session.viewChanged();
    }

    // in many small steps, so that nothing gets lost by rounding the heights: from where the tracks were when the fingers came
    if (touchGrown.zoomed == 0 || Time::getMillisecondCounter() - touchGrown.last > 400)
    {
        down.onGrab();
        touchGrown.zoomed = 1;
    }
    touchGrown.last = Time::getMillisecondCounter();
    touchGrown.zoomed *= factor;
    const auto before = jmax (1, totalHeight);
    const auto under = scrollY + centre.y - (float) laneArea().getY();
    setTracksTo (touchGrown.zoomed);
    scrollY = roundToInt (under * (float) totalHeight / (float) before - (centre.y - (float) laneArea().getY()));
    layoutRows();
    tellPlace();
}

bool Timeline::isInterestedInFileDrag (const StringArray& files)
{
    return std::any_of (files.begin(), files.end(), [] (auto& f) { return Session::canImport (File (f)) || Session::canOpen (File (f)); });
}

void Timeline::fileDragEnter (const StringArray& files, int x, int y)
{
    incoming.clear();
    incomingProject = {};
    for (auto& f : files)
        if (Session::canOpen (File (f)))
            incomingProject = File (f).getFileNameWithoutExtension();
    AudioFormatManager formats;
    formats.registerBasicFormats();
    for (auto& name : files)
    {
        const File f (name);
        Incoming i { f.getFileNameWithoutExtension() };
        if (isMidiFile (f))
        {
            for (auto& part : readMidiFile (f, 120))
                incoming.push_back ({ part.name, true, part.length });
            continue;
        }
        if (Session::isRack (f))
        {
            incoming.push_back ({ f.getFileNameWithoutExtension(), true, 4 });
            continue;
        }
        if (ImportedProject::isProject (f) || ! Session::canImport (f))
            continue;
        if (const auto reader = aiff::open (f))
            i.length = (double) reader->lengthInSamples / reader->sampleRate;
        incoming.push_back (i);
        if (incoming.size() > 60)
            break;
    }
    fileDragMove (files, x, y);
}

void Timeline::fileDragMove (const StringArray&, int x, int y)
{
    incomingAt = { x, y };
    repaint();
}

void Timeline::fileDragExit (const StringArray&)
{
    incoming.clear();
    incomingProject = {};
    repaint();
}

/** Sound over an audio track lies there one after the other. Everything else gets tracks of its own, below the last one. */
void Timeline::paintIncoming (Graphics& g)
{
    if (incomingProject.isNotEmpty())
    {
        const auto r = laneArea().toFloat().reduced (12);
        g.setColour (look::background.withAlpha (0.8f));
        g.fillRoundedRectangle (r, look::corner);
        g.setColour (look::lit);
        g.drawRoundedRectangle (r, look::corner, 1.6f);
        g.setFont (look::font (14));
        g.drawFittedText ("OPEN " + incomingProject.toUpperCase() + "\nTHIS PROJECT IS SAVED AND CLOSED", r.toNearestInt().reduced (16), Justification::centred, 3);
        return;
    }
    if (incoming.empty())
        return;
    const auto area = laneArea().toFloat();
    const auto row = rowAt ((float) incomingAt.y);
    const Row* over = row >= 0 && ! rows[(size_t) row].bus ? &rows[(size_t) row] : nullptr;
    if (over != nullptr)
        for (auto& r : rows)            // over another playlist or a line: the track itself
            if (r.track == over->track && r.active && ! r.isLine())
            {
                over = &r;
                break;
            }
    const auto start = session.snap (jmax (0.0, beatAt ((float) incomingAt.x)));
    float free = area.getY();
    for (auto& r : rows)
        free = jmax (free, (float) (r.y + r.height));
    const int fresh = (int) std::count_if (incoming.begin(), incoming.end(), [&] (auto& i) { return over == nullptr || over->audio == i.midi; });
    free = jmin (free, jmax (area.getY(), area.getBottom() - 54.0f * (float) jmin (3, fresh)));

    auto at = start;
    bool midiThere = false;
    for (auto& i : incoming)
    {
        const bool there = over != nullptr && over->audio != i.midi && ! (i.midi && std::exchange (midiThere, true));
        const auto from = there && ! i.midi ? at : start;
        const auto to = i.midi ? from + i.length : edits::secondsToBeats (session.doc(), edits::beatsToSeconds (session.doc(), from) + i.length);
        const auto top = there ? (float) over->y : free, height = there ? (float) over->height : 54.0f;
        if (there && ! i.midi)      at = to;
        if (! there)                free += 54;
        const auto r = Rectangle<float>::leftTopRightBottom (xOf (from), top + 3, jmax (xOf (from) + 8, xOf (to)), top + height - 3);
        const auto seen = r.getIntersection (area);
        if (seen.isEmpty())
            continue;
        g.setColour (look::background.withAlpha (0.7f));
        g.fillRoundedRectangle (seen, look::corner);
        g.setColour (look::lit.withAlpha (0.35f));
        g.fillRoundedRectangle (seen, look::corner);
        g.setColour (look::lit);
        g.drawRoundedRectangle (seen, look::corner, 1.6f);
        g.setColour (look::text);
        g.setFont (look::font (11));
        g.drawText ((there ? String() : "NEW TRACK   ") + i.name, seen.withWidth (jmax (seen.getWidth(), 260.0f)).reduced (8, 3), Justification::topLeft);
    }
}

void Timeline::showSilence()
{
    std::set<String> clips;
    for (auto& id : session.selectedClips)
        if (auto* c = session.doc().find (id); c != nullptr && c->type == "audio")
            clips.insert (id);
    if (clips.empty())
        return session.showMessage ("SELECT AN AUDIO CLIP FIRST");
    silencePanel = std::make_unique<SilencePanel> (session, clips);
    silencePanel->onPreview = [this] { repaint(); };
    silencePanel->onDone = [safe = SafePointer<Timeline> (this)]
    {
        MessageManager::callAsync ([safe]       // it is one of its own buttons that says so
        {
            if (safe == nullptr)
                return;
            safe->silencePanel.reset();
            safe->repaint();
        });
    };
    addAndMakeVisible (*silencePanel);
    placeSilence();
    silencePanel->grabKeyboardFocus();
    repaint();
}

/** Below the clips if there is room, so that the wave can be seen. */
void Timeline::placeSilence()
{
    if (silencePanel == nullptr)
        return;
    const auto area = laneArea();
    int top = area.getY() + 12;
    if (auto* c = session.doc().find (session.selectedClip))
        for (auto& r : rows)
            if (r.holder == c->parent())
                top = r.y + r.height + 10 + SilencePanel::height <= area.getBottom() ? r.y + r.height + 10 : r.y - 10 - SilencePanel::height;
    silencePanel->setTopLeftPosition (area.getRight() - SilencePanel::width - 16, jlimit (area.getY() + 4, jmax (area.getY() + 4, area.getBottom() - SilencePanel::height - 4), top));
}

void Timeline::filesDropped (const StringArray& files, int x, int y)
{
    incoming.clear();
    incomingProject = {};
    repaint();
    for (auto& f : files)
        if (Session::canOpen (File (f)))
            return session.onOpenProject ? session.onOpenProject (File (f)) : void();
    Array<File> all;
    for (auto& f : files)
        if (Session::canImport (File (f)))
            all.add (File (f));
    const auto row = rowAt ((float) y);
    session.importFiles (all, row >= 0 ? rows[(size_t) row].track : String(), session.snap (jmax (0.0, beatAt ((float) x))));
}

//==============================================================================
String timeText (double seconds, int decimals)
{
    // rounded first, or there would be 0:60
    const auto unit = std::pow (10.0, decimals);
    seconds = std::round (jmax (0.0, seconds) * unit) / unit;
    const auto minutes = (int) (seconds / 60 + 1.0e-9);
    return String (minutes) + ":" + String (jmax (0.0, seconds - minutes * 60.0), decimals).paddedLeft ('0', decimals > 0 ? decimals + 3 : 2);
}

String samplesText (int64 n)
{
    auto s = String (std::abs (n));
    for (int i = s.length() - 3; i > 0; i -= 3)
        s = s.substring (0, i) + " " + s.substring (i);
    return n < 0 ? "-" + s : s;
}

/** Samples between two numbers in the ruler. */
static double sampleStep (double samplesPerPixel)
{
    for (double s = 1; ; s *= 10)
        for (double by : { 1.0, 2.0, 5.0 })
            if (s * by / samplesPerPixel >= 90)
                return s * by;
}

/** Seconds between two numbers in the ruler, so that they are far enough apart. */
static double timeStep (double secondsPerPixel)
{
    for (auto s : { 0.00001, 0.00002, 0.00005, 0.0001, 0.0002, 0.0005, 0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0 })
        if (s / secondsPerPixel >= 70)
            return s;
    return 600;
}

void Timeline::paintRuler (Graphics& g)
{
    const auto area = getLocalBounds().withHeight (rulerHeight()).withTrimmedLeft (panelWidth());
    g.setColour (look::outline);
    g.drawHorizontalLine (rulerHeight() - 1, 0, (float) getWidth());

    const auto bar = edits::barLength (session.doc());
    double step = bar;
    g.setColour (look::faint);
    g.setFont (look::tech (8.5f));
    g.drawText ("MARKERS", panelWidth() - 94, 0, 86, markerHeight, Justification::centred);
    while (step * session.view.pixelsPerBeat < 56)
        step *= 2;
    // closer: beats, then parts of them, named by the time
    if (step * session.view.pixelsPerBeat > 500)
        step = 1;
    while (step * session.view.pixelsPerBeat > 300)
        step /= 2;
    const auto name = [&] (double beat)
    {
        const auto inBar = std::fmod (beat + 1.0e-9, bar);
        const auto number = String ((int) std::floor (beat / bar + 1.0e-9) + 1);
        if (step >= bar || (step >= 1 && inBar < 1.0e-6))    return number;
        if (step >= 1)                                       return number + "." + String (roundToInt (inBar) + 1);
        return timeText (edits::beatsToSeconds (session.doc(), beat), step > 0.01 ? 2 : 5);
    };

    g.setFont (look::mono (10));
    // one below the other; a single one has all the room
    const int many = session.view.numRulers();
    int rowTop = markerHeight + (many > 1 ? 6 : 0);
    const int rowHeight = many > 1 ? 15 : rulerHeight() - markerHeight;
    const auto mark = [&] (double beat, const String& text)
    {
        const auto x = xOf (beat);
        if (x < (float) panelWidth())
            return;
        g.setColour (look::faint);
        g.drawVerticalLine (roundToInt (x), (float) rowTop + (many > 1 ? 2.0f : 8.0f), (float) (rowTop + rowHeight));
        g.setColour (look::dim);
        g.drawText (text, roundToInt (x) + 5, rowTop, 90, rowHeight, Justification::centredLeft);
    };
    if (session.view.bars)
    {
        for (auto beat = std::floor (session.view.firstBeat / step) * step; xOf (beat) < (float) getWidth(); beat += step)
            mark (beat, name (beat));
        rowTop += rowHeight;
    }
    if (session.view.seconds)
    {
        const auto& t = session.doc().tempo();
        const auto from = t.secondsAt (session.view.firstBeat), to = t.secondsAt (beatAt ((float) getWidth()));
        const auto between = timeStep ((to - from) / jmax (1, area.getWidth()));
        for (auto n = (int64) std::floor (from / between); (double) n * between < to; ++n)
            mark (t.beatAt ((double) n * between), timeText ((double) n * between, between < 1 ? between < 0.01 ? 5 : 2 : 0));
        rowTop += rowHeight;
    }
    if (session.view.samples)
    {
        const auto& t = session.doc().tempo();
        const auto rate = session.engine().sampleRate();
        const auto from = t.secondsAt (session.view.firstBeat) * rate, to = t.secondsAt (beatAt ((float) getWidth())) * rate;
        const auto between = sampleStep ((to - from) / jmax (1, area.getWidth()));
        for (auto n = (int64) std::floor (from / between); (double) n * between < to; ++n)
            mark (t.beatAt ((double) n * between / rate), samplesText ((int64) ((double) n * between)));
    }

    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area);
    const auto band = [&] (double from, double to) { return Rectangle<float> (std::round (xOf (from)), (float) markerHeight + 1, jmax (2.0f, std::round (xOf (to) - xOf (from))), 8); };
    const auto select = [&] (double from, double to)
    {
        const auto r = band (from, to);
        g.setColour (look::dim);
        g.fillRect (r.reduced (0, 2.5f));
        g.setColour (look::lit.withAlpha (0.07f));
        g.fillRect (r.withBottom ((float) rulerHeight() - 1));
    };
    // a bar: what is selected. An empty box: the loop
    if (const auto& line = session.lineRange; ! line.isEmpty())
        select (line.from, line.to);
    else if (! session.range.isEmpty())
        select (edits::secondsToBeats (session.doc(), session.range.seconds.start), edits::secondsToBeats (session.doc(), session.range.seconds.end));
    if (const auto& l = loopPart != LoopPart::none && dragging ? draggedLoop : session.shownLoop(); l.on && l.hasRange())
    {
        const auto r = band (l.from, l.to);
        g.setColour (look::lit);
        g.drawRect (r, 1);
        if (r.getWidth() > 50 && session.range.isEmpty() && session.lineRange.isEmpty())
        {
            g.setFont (look::tech (6.5f));
            g.drawText ("LOOP", r.withTrimmedLeft (4), Justification::centredLeft, false);
        }
    }
    g.setFont (look::font (9.5f));
    int number = 0;
    for (auto* m : session.markers())
    {
        const auto x = xOf (m->num ("start"));
        const auto label = Session::markerLabel (*m, ++number);
        const Rectangle<float> flag (x, 1, markerWidth (label), (float) markerHeight - 2);
        if (! flag.intersects (area.toFloat()))
            continue;
        g.setColour (look::raised);
        g.fillPath (look::cutPath (flag, 5));
        g.setColour (look::track ((int) m->num ("colour")));
        g.fillRect (flag.withWidth (2));
        g.setColour (look::text);
        g.drawText (label, flag.withTrimmedLeft (6), Justification::centredLeft);
    }
}

void Timeline::paintClip (Graphics& g, const Entity& c, const Row& row, Colour colour, Look how)
{
    const auto b = boundsOf (c, row);
    const auto visible = laneArea().toFloat();
    if (! b.intersects (visible))
        return;

    const bool selected = session.selectedClips.count (c.id) != 0, whole = b.getWidth() > 24;
    if (c.num ("colour") >= 0)
        colour = look::track ((int) c.num ("colour")).withMultipliedAlpha (colour.getFloatAlpha());
    const bool muted = c.flag ("muted");
    if (muted)
        colour = Colour::greyLevel (0.45f).withAlpha (colour.getFloatAlpha());
    if (! row.active)
        colour = colour.withMultipliedSaturation (0.5f).withMultipliedBrightness (0.7f);
    colour = look::workspace.interpolatedWith (colour.withAlpha (1.0f), colour.getFloatAlpha());        // it covers what is under it, also when it is darker

    // the clip has its colour and what is in it is dark; what is selected is the other way round
    const bool turned = how == Look::turned || (selected && how != Look::fill);
    const auto fill = turned || (selected && how == Look::fill) ? look::wave.brighter (0.03f) : colour, ink = turned ? colour : look::wave;
    // one pixel stays free before the next clip
    const auto shape = b.withWidth (jmax (1.0f, b.getWidth() - 1));

    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (b.getIntersection (visible).getSmallestIntegerContainer());
    if (how != Look::inside)
    {
        g.setColour (fill);
        if (whole)  g.fillPath (look::cutPath (shape, look::clipCut));
        else        g.fillRect (shape);
    }
    if (how == Look::fill)
        return;
    if (b.getX() > visible.getX())
    {
        // where it begins, also on top of another one
        g.setColour (ink.withAlpha (0.6f));
        g.fillRect (b.getX(), b.getY(), 1.0f, b.getHeight());
    }

    if (c.type == "audio")
    {
        const auto body = b.withTrimmedTop (row.active ? 15 : 2).withTrimmedBottom (2);
        if (auto* wave = session.waveFor (c.str ("file")); wave != nullptr && wave->isOpen())
        {
            // only the part on screen, so that zooming far in stays fast
            const auto part = body.getIntersection (visible);
            const auto pins = warp::pinsOf (c);
            // along a tempo curve a clip that is not warped runs unevenly against the grid: then in short pieces
            const bool uneven = ! warp::isOn (c) && ! shown().tempo().isSteady (c.num ("start"), beatAt (b.getRight()));
            const auto gain = Decibels::decibelsToGain (c.num ("gain")) * session.view.waveZoom;
            // very close, the overview is too coarse: then the samples themselves
            const auto& file = c.str ("file");
            auto* samples = session.view.pixelsPerBeat > 100 ? session.samplesOf (file) : nullptr;
            const bool close = samples != nullptr && samplesPerPixel (c, samples->sampleRate) < 128;
            const auto piece = [&] (float x1, float x2)
            {
                const auto area = Rectangle<float>::leftTopRightBottom (std::floor (x1), part.getY(), std::ceil (x2), part.getBottom()).getSmallestIntegerContainer();
                if (area.isEmpty() || ! g.clipRegionIntersects (area))
                    return;
                const auto from = sourceAt (c, area.getX()), to = sourceAt (c, area.getRight());
                if (close)      paintSamples (g, area, file, edits::channelOf (c, (int) samples->numChannels), from, to, gain);
                else            paintWave (g, area, *wave, edits::channelOf (c, wave->getNumChannels()), from, to, gain);
            };
            g.setColour (ink);
            auto x = part.getX();
            for (; uneven && x < part.getRight(); x += 24)
                piece (x, jmin (part.getRight(), x + 24));
            // one piece for each stretch between two pins
            for (auto next = std::upper_bound (pins.begin(), pins.end(), warp::timeOfBeat (shown(), c, beatAt (x)), [] (double v, auto& p) { return v < p.time; }); x < part.getRight(); ++next)
            {
                const auto end = next == pins.end() ? part.getRight() : (float) jlimit ((double) x, (double) part.getRight(), xOfTime (c, next->time));
                piece (x, end);
                x = end;
                if (next == pins.end())
                    break;
            }
        }
        else
        {
            g.setColour (ink);
            g.setFont (look::tech (10));
            g.drawText ("RECEIVING AUDIO...", body, Justification::centred);
        }

        if (const auto* stays = silencePanel != nullptr ? silencePanel->staysOf (c.id) : nullptr)
        {
            // dark is what would go
            const auto pins = warp::pinsOf (c);
            auto x = b.getX();
            const auto goes = [&] (float to)
            {
                if (to - x > 0.5f)
                {
                    g.setColour (look::background.withAlpha (0.82f));
                    g.fillRect (x, b.getY() + 14, to - x, b.getHeight() - 14);
                    g.setColour (look::lit);
                    g.fillRect (x, b.getY() + 14, 1.0f, b.getHeight() - 14);
                    g.fillRect (to - 1, b.getY() + 14, 1.0f, b.getHeight() - 14);
                }
            };
            for (auto& part : *stays)
            {
                goes ((float) jlimit ((double) b.getX(), (double) b.getRight(), xOfTime (c, warp::timeAt (pins, part.start))));
                x = (float) jlimit ((double) b.getX(), (double) b.getRight(), xOfTime (c, warp::timeAt (pins, part.end)));
            }
            goes (b.getRight());
        }

        const auto from = c.num ("offset"), length = c.num ("length");
        const auto left = exactX (c.num ("start")), right = xOfTime (c, from + length);
        const auto in = (float) (xOfTime (c, from + c.num ("fadeIn")) - left), out = (float) (right - xOfTime (c, from + length - c.num ("fadeOut")));
        const auto siblings = in > 0.5f || out > 0.5f ? shown().childrenOf (c.parent()) : std::vector<const Entity*>();
        // only what can be seen of them: seen closely, a fade is very long
        const auto fade = [&] (double silent, double loud, const char* curve, const char* centre)
        {
            // in a crossfade both waves stay in sight, one over the other
            const auto from = shown().tempo().secondsAt (beatAt (jmin (silent, loud))), to = shown().tempo().secondsAt (beatAt (jmax (silent, loud)));
            const bool crossed = std::any_of (siblings.begin(), siblings.end(), [&] (auto* o)
            {
                if (o->id == c.id || o->type != "audio")
                    return false;
                const auto span = edits::spanOf (shown(), *o);
                return span.start < to - 0.001 && span.end > from + 0.001;
            });
            const auto x1 = (float) jlimit ((double) b.getX(), (double) b.getRight(), jmin (silent, loud)), x2 = (float) jlimit ((double) b.getX(), (double) b.getRight(), jmax (silent, loud));
            const auto y = [&, k = roundToInt (c.num (curve)), m = c.num (centre)] (float x) { return b.getBottom() - (float) fades::gainAt ((x - silent) / (loud - silent), k, m) * b.getHeight(); };
            Path line, dark;
            line.startNewSubPath (x1, y (x1));
            for (auto x = x1 + 2; x < x2; x += 2)
                line.lineTo (x, y (x));
            line.lineTo (x2, y (x2));
            dark = line;
            dark.lineTo (x2, b.getY());
            dark.lineTo (x1, b.getY());
            dark.closeSubPath();
            if (! crossed)
            {
                g.setColour (look::workspace.withAlpha (turned ? 0.6f : 0.42f));
                g.fillPath (dark);
            }
            g.setColour (ink);
            g.strokePath (line, PathStrokeType (1.2f));
        };
        if (in > 0.5f)      fade (left, left + in, "curveIn", "centreIn");
        if (out > 0.5f)     fade (right, right - out, "curveOut", "centreOut");
        if (row.active)
            for (auto& p : centresShown (c, b))
            {
                g.setColour (ink);
                g.fillEllipse (Rectangle<float> (9, 9).withCentre (p));
                g.setColour (fill);
                g.fillEllipse (Rectangle<float> (6, 6).withCentre (p));
            }

        if (row.active)
            for (auto& [i, x] : pinsShown (c, b))
            {
                const bool moved = c.id == drag.clip && i == drag.pin && dragging;
                g.setColour (ink);
                Path flag;
                flag.addTriangle (x - 4.5f, b.getY() + 2, x + 4.5f, b.getY() + 2, x, b.getY() + 10);
                g.fillPath (flag);
                g.setColour (ink.withAlpha (moved ? 1.0f : 0.55f));
                g.drawVerticalLine (roundToInt (x), b.getY() + 9, b.getBottom() - 1);
            }
        g.setColour (ink);
        if (row.active && whole)
        {
            g.fillRect (b.getX() + in + 4, b.getY() + 4, 5.0f, 5.0f);
            // beside the corner that is cut off
            g.fillRect (jmin (b.getRight() - out - 8, b.getRight() - look::clipCut - 7), b.getY() + 4, 5.0f, 5.0f);
        }
        if (b.getWidth() > 80 && row.active)
        {
            g.setFont (look::mono (8.5f));
            g.setColour (ink.withAlpha (std::abs (c.num ("gain")) > 0.05 ? 1.0f : 0.75f));
            g.drawText (volumeText (c.num ("gain")) + " dB", b.withTrimmedLeft (5).removeFromBottom (14), Justification::centredLeft);
            if (c.str ("eq").isNotEmpty() && ! ClipEq::read (c.str ("eq")).doesNothing())
            {
                g.setColour (ink);
                g.drawText ("EQ", b.withTrimmedLeft (56).removeFromBottom (14), Justification::centredLeft);
            }
        }
    }
    else
    {
        const auto notes = shown().childrenOfType (c.id, "note");
        double low = 127, high = 0;
        for (auto* n : notes)
        {
            low = jmin (low, n->num ("pitch"));
            high = jmax (high, n->num ("pitch"));
        }
        const auto body = b.withTrimmedTop (18).withTrimmedBottom (5);
        const auto h = jlimit (2.0f, 7.0f, body.getHeight() / (float) (high - low + 1));
        g.setColour (ink);
        for (auto* n : notes)
        {
            const auto x = xOf (c.num ("start") + n->num ("start"));
            const auto y = high > low ? jmap ((float) n->num ("pitch"), (float) low, (float) high, body.getBottom() - h, body.getY()) : body.getCentreY() - h / 2;
            g.fillRect (x, y, jmax (2.0f, (float) (n->num ("length") * session.view.pixelsPerBeat) - 1), h - 1);
        }
    }

    if (row.active)
    {
        g.setColour (ink);
        g.setFont (look::font (10));
        auto left = jmax (b.getX(), visible.getX()) + 17;
        if (c.type == "audio")
        {
            // the handle of the fade has its place there too
            const auto handle = (float) xOfTime (c, c.num ("offset") + c.num ("fadeIn")) + 4;
            if (handle + 5 > left - 3 && handle < left + GlyphArrangement::getStringWidth (look::font (10), c.str ("name")) + 3)
                left = handle + 9;
        }
        auto title = Rectangle<float> (left, b.getY() + 1, jmax (0.0f, b.getRight() - left - 14), 13);
        const auto name = c.str ("name") + (muted ? "  MUTED" : "");
        g.drawText (name, title, Justification::centredLeft);
        if (warp::isOn (c))
        {
            title.removeFromLeft (GlyphArrangement::getStringWidth (look::font (10), name) + 10);
            const bool ready = session.isWarpReady (c);
            g.setFont (look::mono (8.5f));
            auto text = String (c.num ("tempo"), 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") + " BPM";
            if (const auto pitch = c.num ("pitch"); pitch != 0 && (int) c.num ("stretch") != warp::repitch)
                text << (pitch > 0 ? "  +" : "  ") << String (pitch, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".") << " st";
            if (title.getWidth() > 50)
                g.drawText (ready ? text : dragging ? text : "WARPING...", title, Justification::centredLeft);
        }
    }
    if (selected && how != Look::turned)
    {
        g.setColour (look::lit);
        const auto line = shape.reduced (0.75f);
        if (whole)  g.strokePath (look::cutPath (line, look::clipCut), PathStrokeType (1.5f));
        else        g.drawRect (shape, 1.5f);
    }
}

/** A folder shows where there is something inside it. Other buses stay empty. */
void Timeline::paintBus (Graphics& g, const Row& row, Colour colour)
{
    const auto& d = shown();
    const auto area = laneArea().toFloat();
    const auto r = Rectangle<float> (area.getX(), (float) row.y + 1, area.getWidth(), (float) row.height - 2);
    g.setColour (look::background.withAlpha (0.55f));
    if (routing::isRemote (*d.find (row.track)))
        return paintRemote (g, session, row.track, r, colour);
    g.fillRect (r);
    if (! routing::holds (*d.find (row.track)))
        return;
    const auto all = routing::inside (d, row.track);
    if (all.empty())
        return;
    const auto each = jlimit (1.5f, 10.0f, (r.getHeight() - 12) / (float) all.size());
    auto y = r.getY() + 6;
    for (auto& id : all)
    {
        auto* playlist = d.activePlaylist (id);
        g.setColour (look::track ((int) d.find (id)->num ("colour")).withMultipliedAlpha (colour.getFloatAlpha()));
        for (auto* c : d.childrenOf (playlist != nullptr ? playlist->id : id))
            if (c->type == "audio" || c->type == "midi")
                g.fillRoundedRectangle (boundsOf (*c, row).withY (y).withHeight (jmax (1.0f, each - 1)).getIntersection (r), look::corner);
        y += each;
    }
}

/** Smaller where the points stand close together, as after drawing. */
float Timeline::dotSize (const std::vector<const Entity*>& all, const Entity* p, float usual) const
{
    const auto i = std::find (all.begin(), all.end(), p);
    const auto isClose = [&] (const Entity* other) { return std::abs (exactX (other->num ("start")) - exactX (p->num ("start"))) < 10; };
    const bool before = i != all.begin() && isClose (*std::prev (i)), after = std::next (i) != all.end() && isClose (*std::next (i));
    return before && after ? 3.5f : usual;
}

float Timeline::yOf (double value, const Row& r)        { return (float) r.y + 7 + (float) (1 - value) * (float) (r.height - 14); }
double Timeline::valueAt (float y, const Row& r)        { return jlimit (0.0, 1.0, 1 - (double) (y - (float) r.y - 7) / (r.height - 14)); }

void Timeline::paintLine (Graphics& g, const Row& row, Colour colour)
{
    const auto area = laneArea().toFloat().withTop ((float) row.y).withHeight ((float) row.height);
    const auto points = automation::pointsOf (shown(), row.target);
    if (automation::isMuted (shown(), row.target))
        colour = look::dim.withAlpha (0.55f);
    if (const auto& l = session.lineRange; ! l.isEmpty() && l.target == row.target)
    {
        g.setColour (look::lit.withAlpha (0.16f));
        g.fillRect (area.getIntersection (Rectangle<float>::leftTopRightBottom (xOf (l.from), area.getY(), xOf (l.to), area.getBottom())));
    }
    if (points.empty())
    {
        const auto y = yOf (session.automatedValue (row.target), row);
        const float dashes[] = { 5, 4 };
        g.setColour (colour.withAlpha (0.6f));
        g.drawDashedLine ({ area.getX(), y, area.getRight(), y }, dashes, 2, 1.2f);
        return;
    }

    // only the part that can be seen, with the right values at both edges
    const auto values = automation::lineOf (shown(), row.target);
    const auto from = beatAt (area.getX()), to = beatAt (area.getRight());
    Path line;
    line.startNewSubPath (area.getX(), yOf (automation::valueAt (values, from, 0), row));
    for (auto& p : values)
        if (p.beat > from && p.beat < to)
            line.lineTo (xOf (p.beat), yOf (p.value, row));
    line.lineTo (area.getRight(), yOf (automation::valueAt (values, to, 0), row));

    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area.getSmallestIntegerContainer());
    auto below = line;
    below.lineTo (line.getCurrentPosition().x, area.getBottom() - 1);
    below.lineTo (area.getX(), area.getBottom() - 1);
    below.closeSubPath();
    g.setColour (colour.withAlpha (0.13f));
    g.fillPath (below);
    g.setColour (colour);
    g.strokePath (line, PathStrokeType (1.6f));
    for (auto* p : points)
    {
        const Point<float> at (xOf (p->num ("start")), yOf (p->num ("value"), row));
        const bool moved = p->id == drag.clip;
        g.setColour (moved ? look::text : colour);
        const auto size = dotSize (points, p, 7);
        g.fillEllipse (Rectangle<float> (size, size).withCentre (at));
        if (moved)
        {
            g.setFont (look::font (10));
            g.drawText (textFor (session, row.target, p->num ("value")), Rectangle<float> (at.x + 8, jlimit (area.getY(), area.getBottom() - 14, at.y - 16), 120, 14), Justification::centredLeft);
        }
    }
}

void Timeline::paintGrid (Graphics& g, bool onClips)
{
    const auto& d = shown();
    const auto area = laneArea();
    const auto bar = edits::barLength (d);
    if (! session.view.bars && session.gridStep() <= 0)
    {
        const auto& t = d.tempo();
        const auto from = t.secondsAt (session.view.firstBeat), to = t.secondsAt (beatAt ((float) getWidth()));
        const auto perPixel = (to - from) / jmax (1, area.getWidth()), rate = session.engine().sampleRate();
        const auto between = session.view.seconds ? timeStep (perPixel) : sampleStep (perPixel * rate) / rate;
        g.setColour (onClips ? look::workspace.withAlpha (0.08f) : look::control);
        for (auto n = (int64) std::floor (from / between); (double) n * between < to; ++n)
            if (const auto x = xOf (t.beatAt ((double) n * between)); x >= (float) area.getX())
                g.drawVerticalLine (roundToInt (x), (float) area.getY(), (float) getHeight());
    }
    double step = session.gridStep() > 0 ? session.gridStep() : session.view.bars ? bar : 1.0e9;
    while (step * session.view.pixelsPerBeat < 9)
        step *= step < bar ? 2 : 4;
    for (auto n = (int64) std::floor (session.view.firstBeat / step); xOf ((double) n * step) < (float) getWidth(); ++n)
    {
        const auto beat = (double) n * step;
        const auto x = xOf (beat);
        if (x < (float) area.getX())
            continue;
        const bool isBar = std::abs (std::remainder (beat, bar)) < 1.0e-6;
        g.setColour (onClips ? look::workspace.withAlpha (isBar ? 0.12f : 0.07f) : look::gridLine (isBar ? look::raised : look::control));
        g.drawVerticalLine (roundToInt (x), (float) area.getY(), (float) getHeight());
    }
}

void Timeline::paint (Graphics& g)
{
    g.fillAll (look::background);
    paintRuler (g);
    paintTempo (g);

    const auto area = laneArea();
    Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (area.withLeft (0));
    const auto& d = shown();

    for (auto& row : rows)
    {
        const Rectangle<int> r (area.getX(), row.y, area.getWidth(), row.height);
        g.setColour (row.active ? look::workspace : look::background);
        g.fillRect (r);
        g.setColour (look::outline.withAlpha (0.5f));
        g.fillRect (r.withTop (r.getBottom() - 1));
    }

    // hardly to be seen on the empty lanes, and as a slightly darker line on the clips
    paintGrid (g, false);

    for (auto* m : session.markers())
        if (const auto x = xOf (m->num ("start")); x >= (float) area.getX() && x < (float) getWidth())
        {
            g.setColour (look::track ((int) m->num ("colour")).withAlpha (0.35f));
            g.drawVerticalLine (roundToInt (x), (float) area.getY(), (float) getHeight());
        }

    if (const auto& l = session.loop(); l.isActive())
        for (auto beat : { l.from, l.to })
            if (const auto x = xOf (beat); x >= (float) area.getX())
            {
                g.setColour (look::lit.withAlpha (0.45f));
                g.drawVerticalLine (roundToInt (x), (float) area.getY(), (float) getHeight());
            }

    const auto selectedHolders = session.rangeLanes();
    for (auto& row : rows)
    {
        auto* t = d.find (row.track);
        if (t == nullptr)
            continue;
        const auto colour = look::track ((int) t->num ("colour")).withMultipliedAlpha (routing::isInactive (d, t->id) ? 0.18f : t->flag ("mute") ? 0.4f : 1.0f);
        if (row.isLine())
        {
            paintLine (g, row, colour);
            continue;
        }
        if (row.bus && ! (session.isRecording() && session.isCatching (row.track)))
        {
            paintBus (g, row, colour);
            continue;
        }
        // first all of them empty, so that where two cross both waves can be seen
        std::vector<const Entity*> clips;
        for (auto* c : d.childrenOf (row.holder))
            if ((c->type == "audio" || c->type == "midi") && boundsOf (*c, row).intersects (g.getClipBounds().toFloat()))
                clips.push_back (c);
        for (auto how : { Look::fill, Look::inside })
            for (auto* c : clips)
                paintClip (g, *c, row, colour, how);
        const auto turn = [&] (Rectangle<float> r)
        {
            r = r.getIntersection (area.toFloat());
            const auto whole = r.toNearestInt();
            if (whole.isEmpty())
                return;
            {
                Graphics::ScopedSaveState part (g);
                g.reduceClipRegion (whole);
                g.fillAll (Colour (0xff2d2d2d));
                for (auto* c : clips)
                    if (boundsOf (*c, row).intersects (r))
                        paintClip (g, *c, row, colour, Look::turned);
            }
            g.setColour (look::lit);
            g.drawRect (whole.toFloat(), 1.5f);
        };
        if (const auto cross = edits::crossOf (d, session.selectedCross.first, session.selectedCross.second); cross && d.find (session.selectedCross.first)->parent() == row.holder)
        {
            const auto x1 = xOf (edits::secondsToBeats (d, cross->start)), x2 = xOf (edits::secondsToBeats (d, cross->end));
            turn ({ x1, (float) row.y + 2, x2 - x1, (float) row.height - 4 });
        }

        if (row.active && (session.isArmed (row.track) || session.isCatching (row.track)))
        {
          auto parts = session.punched();
          if (session.isRecording())
              parts.push_back ({ session.recordStart(), session.getBeat() });
          for (auto& part : parts)
          {
            const auto x1 = xOf (part.start), x2 = xOf (part.end);
            const auto r = Rectangle<float> (x1, (float) row.y + 3, jmax (1.0f, x2 - x1), (float) row.height - 6).getIntersection (area.toFloat());
            g.setColour (look::background.interpolatedWith (look::red, 0.2f).withAlpha (0.92f));
            g.fillRoundedRectangle (r, look::corner);
            if (row.audio)
                paintLiveWave (g, row.track, r.reduced (0, 2), look::red.brighter (0.25f));
            else
                paintLiveNotes (g, row.track, Rectangle<float> (0, (float) row.y + 3, 1, (float) row.height - 6).withTrimmedTop (18).withTrimmedBottom (5), look::red.brighter (0.25f));
            g.setColour (look::red);
            g.drawRoundedRectangle (r, look::corner, 1.2f);
          }
        }
        for (auto& o : session.client().getOthers())
            if (row.active && o.recording.contains (row.track))
            {
                // the sound itself comes when the recording ends
                const auto x1 = xOf (o.since), x2 = xOf (jmax (o.since, session.client().beatOf (o)));
                const auto r = Rectangle<float> (x1, (float) row.y + 3, jmax (1.0f, x2 - x1), (float) row.height - 6).getIntersection (area.toFloat());
                g.setColour (look::background.interpolatedWith (look::red, 0.2f).withAlpha (0.92f));
                g.fillRoundedRectangle (r, look::corner);
                if (row.audio)
                    paintLiveWave (g, row.track, r.reduced (0, 2), look::red.brighter (0.25f));
                else
                    paintLiveNotes (g, row.track, Rectangle<float> (0, (float) row.y + 3, 1, (float) row.height - 6).withTrimmedTop (18).withTrimmedBottom (5), look::red.brighter (0.25f));
                g.setColour (look::person (o.name));
                g.drawRoundedRectangle (r, look::corner, 1.4f);
                g.setColour (look::text);
                g.setFont (look::font (11));
                g.drawText (o.name.toUpperCase() + " IS RECORDING", area.toFloat().withX (r.getX() + 8).withY ((float) row.y + 18).withHeight (16), Justification::topLeft);
            }

        if (row.holder.isNotEmpty() && std::find (selectedHolders.begin(), selectedHolders.end(), row.holder) != selectedHolders.end())
        {
            const auto x1 = xOf (edits::secondsToBeats (d, session.range.seconds.start)), x2 = xOf (edits::secondsToBeats (d, session.range.seconds.end));
            turn ({ x1, (float) row.y + 1, x2 - x1, (float) row.height - 2 });
        }
    }

    paintGrid (g, true);

    if (const auto b = toMainButton(); ! b.isEmpty())
    {
        g.setColour (look::lit);
        g.fillRoundedRectangle (b, look::corner);
        g.setColour (look::background);
        g.setFont (look::font (10));
        g.drawText ("TO MAIN", b, Justification::centred);
    }

    paintIncoming (g);
    if (rows.empty() && incoming.empty())
    {
        g.setColour (look::faint);
        g.setFont (look::font (14));
        g.drawText ("RIGHT-CLICK FOR A NEW TRACK, DROP AUDIO FILES HERE, OR A PROJECT TO OPEN IT", getLocalBounds().withTrimmedTop (top()), Justification::centred);
    }
}

/** The playheads of others, as far as they are not where mine is anyway. */
std::vector<Timeline::Playhead> Timeline::playheads() const
{
    std::vector<Playhead> out;
    const auto lanes = laneArea().toFloat();
    for (auto& o : session.client().getOthers())
    {
        if (o.beat < 0 && session.isAtSharedPlayhead())
            continue;
        const auto x = std::round (xOf (session.client().beatOf (o)));
        if (x < lanes.getX() || x > lanes.getRight())
            continue;
        const auto width = 10.0f + GlyphArrangement::getStringWidth (look::font (9), o.name);
        Rectangle<float> tag (x + width + 3 > lanes.getRight() ? x - width - 2 : x + 3, (float) top() + 3, width, 13);
        // names that would lie on each other stand below each other
        for (auto again = true; std::exchange (again, false);)
            for (auto& p : out)
                if (p.tag.expanded (1).intersects (tag))
                {
                    tag.setY (p.tag.getBottom() + 2);
                    again = true;
                }
        out.push_back ({ o.name, x, tag });
    }
    return out;
}

void Timeline::paintOthers (Graphics& g)
{
    for (auto& o : session.client().getOthers())
    {
        const auto colour = look::person (o.name);
        std::set<String> theirs { o.selected };
        for (auto& id : session.heldBy (o.id))
            theirs.insert (id);
        for (auto& id : theirs)
          if (auto* c = shown().find (id); c != nullptr && (c->type == "audio" || c->type == "midi"))
           for (auto& row : rows)
            if (row.holder == c->parent())
            {
                const auto b = boundsOf (*c, row);
                g.setFont (look::font (9));
                const auto width = 10.0f + GlyphArrangement::getStringWidth (look::font (9), o.name);
                // broken, or on a clip of the same colour it would not be seen
                g.setColour (look::workspace);
                g.drawRect (b, 2.5f);
                g.setColour (colour);
                Path edge, broken;
                edge.addRectangle (b.reduced (1.25f));
                const float dashes[] { 7, 4 };
                PathStrokeType (1.6f).createDashedStroke (broken, edge, dashes, 2);
                g.fillPath (broken);
                const Rectangle<float> tag (b.getRight() - width - 4, b.getBottom() - 16, width, 13);
                g.fillRoundedRectangle (tag, look::corner);
                g.setColour (look::background);
                g.drawText (o.name, tag, Justification::centred);
            }
    }
}

void paintPointer (Graphics& g, float x, float top, float bottom)
{
    g.setColour (look::workspace.withAlpha (0.8f));
    g.fillRect (x - 1.5f, top + 8, 3.0f, bottom - top - 8);
    g.setColour (look::lit);
    const float dashes[] { 5, 4 };
    g.drawDashedLine ({ x, top + 8, x, bottom }, dashes, 2, 1.2f);
    Path head;
    head.addTriangle (x - 5, top, x + 5, top, x, top + 8);
    g.strokePath (head, PathStrokeType (1.2f));
}

void Timeline::paintOverChildren (Graphics& g)
{
    g.setColour (look::lit);
    if (! dropLine.isEmpty())
        g.fillRect (dropLine);
    if (dropFolder.isNotEmpty())
        for (auto& r : rows)
            if (r.active && r.track == dropFolder)
                g.drawRoundedRectangle (Rectangle<int> (0, r.y, panelWidth(), r.height).toFloat().reduced (2), look::corner, 2.0f);

    g.reduceClipRegion (getLocalBounds().withTrimmedLeft (panelWidth()));
    paintOthers (g);
    for (auto& p : playheads())
    {
        const auto colour = look::person (p.name);
        g.setColour (look::workspace.withAlpha (0.7f));
        g.fillRect (p.x - 1.5f, (float) markerHeight + 2, 3.0f, (float) getHeight());
        g.setColour (colour);
        g.fillRect (p.x - 0.5f, (float) markerHeight + 2, 1.0f, (float) getHeight());
        Path small;
        small.addTriangle (p.x - 4, (float) markerHeight + 1, p.x + 4, (float) markerHeight + 1, p.x, (float) markerHeight + 7);
        g.fillPath (small);
        g.fillRoundedRectangle (p.tag, look::corner);
        g.setColour (look::background);
        g.setFont (look::font (9));
        g.drawText (p.name, p.tag, Justification::centred);
    }

    if (session.pointer())
        ::paintPointer (g, xOf (*session.pointer()), (float) markerHeight, (float) getHeight());
    const auto x = xOf (session.getBeat());
    // on light clips it needs dark edges
    g.setColour (look::workspace.withAlpha (0.8f));
    g.fillRect (x - 1.75f, (float) markerHeight + 2, 3.5f, (float) getHeight());
    g.setColour (look::lit);
    g.fillRect (x - 0.75f, (float) markerHeight + 2, 1.5f, (float) getHeight());
    Path head;
    head.addTriangle (x - 5, (float) markerHeight, x + 5, (float) markerHeight, x, (float) markerHeight + 8);
    g.fillPath (head);
}

void Timeline::timerCallback()
{
    // while playing, turn the page when the playhead leaves the window, or keep it a third of the way in
    // It stands still while the mouse holds something, or a selection would begin elsewhere than where it was clicked.
    const bool held = dragging || isMouseButtonDown();
    const bool centred = session.isPlaying() && ! held && drawing == Drawing::nothing && session.modes.scroll == 2;
    if (centred)
    {
        // everybody who is together does this on their own; at the end it is said where that was
        const auto first = jmax (0.0, session.getBeat() - laneArea().getWidth() / session.view.pixelsPerBeat / 3);
        if (std::abs (first - session.view.firstBeat) * session.view.pixelsPerBeat >= 1)
        {
            session.view.firstBeat = session.place.first = first;
            layoutBars();
            repaint (panelWidth(), 0, getWidth() - panelWidth(), getHeight());
        }
    }
    else if (wasCentred && session.leadsThePage())
        session.viewChanged();
    if (wasCentred != centred)
        startTimerHz (centred ? 60 : 30);
    wasCentred = centred;
    if (session.isPlaying() && ! held && session.modes.scroll == 1)
    {
        const auto width = laneArea().getWidth() / session.view.pixelsPerBeat;
        const auto beat = session.getBeat();
        if (beat > session.view.firstBeat + width && beat < session.view.firstBeat + width * 1.5)
        {
            session.view.firstBeat = beat;
            if (session.leadsThePage())
                session.viewChanged();
            else
                session.sendChangeMessage();        // only here; whoever pressed play takes all along in a moment
        }
    }

    const auto& others = session.client().getOthers();
    const bool somebodyRecords = std::any_of (others.begin(), others.end(), [] (auto& o) { return ! o.recording.isEmpty(); });
    if (somebodyRecords && ++growing % 3 == 0)
        repaint (laneArea());
    if (auto now = playheads(); now != seenPlayheads)
    {
        for (auto* all : { &seenPlayheads, &now })
            for (auto& p : *all)
            {
                repaint (roundToInt (p.x) - 6, 0, 12, getHeight());
                repaint (p.tag.expanded (1).getSmallestIntegerContainer());
            }
        seenPlayheads = std::move (now);
    }
    const auto x = roundToInt (xOf (session.getBeat()));
    if (x != lastPlayheadX)
    {
        if (session.isRecording())
            repaint (jmin (lastPlayheadX, x) - 80, 0, std::abs (x - lastPlayheadX) + 94, getHeight());        // the wave comes a little later
        repaint (lastPlayheadX - 7, 0, 14, getHeight());
        repaint (x - 7, 0, 14, getHeight());
        lastPlayheadX = x;
    }
}
