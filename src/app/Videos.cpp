#include "Videos.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int gap = 6;
}

/** One camera or screen. */
class Videos::Tile : public Component, public SettableTooltipClient
{
public:
    Tile (Videos& v, Key k, int id, const String& what, bool screen) : key (std::move (k)), person (id), title (what), isScreen (screen), owner (v)
    {
        dock.onClick = [this] { later ([] (Videos& o, Tile& t) { o.setFloating (t, t.window == nullptr); }); };
        close.onClick = [this] { later ([] (Videos& o, Tile& t) { if (t.isMine()) o.stop (t.key.second); else o.hide (t); }); };
        close.setTooltip (isMine() ? "Stops showing it to the others" : "You do not watch this any more. SHARE VIDEO brings it back");
        for (auto* c : { &dock, &close })
            addChildComponent (c);
        setRepaintsOnMouseActivity (true);
        setSize (480, 270);
        update();
    }

    bool isMine() const                             { return key.first.isEmpty(); }
    String name() const                             { return isMine() ? owner.session.client().userName() : key.first; }

    void update()
    {
        dock.setButtonText (window == nullptr ? "WINDOW" : "DOCK");
        dock.setTooltip (window == nullptr ? "A window of its own" : "Back into the chat. Closing the window does the same");
        setTooltip (name() + ": " + title + (isMine() ? "\nRight-click: resolution and pictures in a second" : "") + (window == nullptr ? "\nPull it out for a window of its own" : "\nDouble-click: as large as the screen, and back"));
        repaint();
    }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        Path round;
        round.addRoundedRectangle (r, window == nullptr ? 6.0f : 0.0f);
        g.setColour (Colours::black);
        g.fillPath (round);
        {
            const Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (round);
            if (picture.isValid())
                g.drawImage (picture, r, RectanglePlacement::centred);
        }
        if (! picture.isValid())
        {
            g.setColour (look::faint);
            g.setFont (look::font (10));
            g.drawText (isMine() ? "ONE MOMENT..." : "CONNECTING...", r, Justification::centred);
        }
        // who it is
        const auto text = isMine() ? String ("YOU") : name();
        const auto font = look::font (10.5f);
        const auto label = Rectangle<float> (6, r.getBottom() - 22, GlyphArrangement::getStringWidth (font, text) + 24, 16);
        g.setColour (Colours::black.withAlpha (0.6f));
        g.fillRoundedRectangle (label, look::corner);
        g.setColour (look::person (name()));
        g.fillEllipse (label.getX() + 6, label.getCentreY() - 3, 6, 6);
        g.setColour (look::text);
        g.setFont (font);
        g.drawText (text, label.withTrimmedLeft (17), Justification::centredLeft);
        if (window == nullptr)
        {
            g.setColour (look::outline);
            g.strokePath (round, PathStrokeType (1));
        }
    }

    void resized() override
    {
        auto top = getLocalBounds().reduced (6).removeFromTop (22);
        close.setBounds (top.removeFromRight (24));
        top.removeFromRight (4);
        dock.setBounds (top.removeFromRight (jmin (62, top.getWidth())));
    }

    /** The newest picture, if there is a new one. The one who sends is asked for no more than can be seen here. */
    void look()
    {
        const bool shown = isShowing() && ! getLocalBounds().isEmpty();
        const bool over = isMouseOver (true) || touch::isFinger();
        dock.setVisible (over);
        close.setVisible (over);
        if (isMine())
        {
            for (auto& s : owner.mine)
                if (s->slot == key.second && shown)
                    if (const auto p = s->getPreview (pixels().x, pixels().y); p.isValid() && p != picture)
                    {
                        picture = p;
                        repaint();
                    }
            return;
        }
        const auto now = Time::getMillisecondCounter();
        if (shown)
            lastShown = now;
        if (shown && watcher == nullptr)
        {
            watcher = std::make_unique<VideoWatcher> (owner.session.serverAddress(), owner.session.client().userName(), owner.session.client().myId(), person, key.second);
            count = 0;
        }
        else if (watcher != nullptr && now - lastShown > 1500)
        {
            watcher.reset();
        }
        if (watcher == nullptr)
            return;
        watcher->setWanted (pixels().x, pixels().y);
        if (const auto n = watcher->getCount(); n != count)
        {
            count = n;
            picture = watcher->getImage();
            repaint();
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        grip = e.getPosition();
        if (e.mods.isPopupMenu())
            showMenu();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        if (window == nullptr && e.getDistanceFromDragStart() > 24)
        {
            pulled = true;
            // the mouse still belongs to this, so it stays alive while it moves into its window
            owner.setFloating (*this, true, e.getScreenPosition(), grip);
        }
        else if (pulled && window != nullptr)
        {
            window->hang (e.getScreenPosition(), grip);
        }
    }
    void mouseUp (const MouseEvent&) override                   { pulled = false; }
    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        if (window != nullptr)
            window->setFullScreen (! window->isFullScreen());
        else
            later ([] (Videos& o, Tile& t) { o.setFloating (t, true); });
    }

    const Key key;
    int person;
    String title;
    bool isScreen;
    std::unique_ptr<VideoWatcher> watcher;
    std::unique_ptr<FloatWindow> window;

private:
    Videos& owner;
    look::Button dock { "WINDOW", look::text }, close { "X", look::text };
    Image picture;
    int count = 0;
    uint32 lastShown = 0;
    bool pulled = false;
    Point<int> grip;

    /** On the screen. */
    Point<int> pixels() const
    {
        const auto* display = Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds());
        const auto scale = Component::getApproximateScaleFactorForComponent (this) * (float) (display != nullptr ? display->scale : 1.0);
        return { roundToInt ((float) getWidth() * scale), roundToInt ((float) getHeight() * scale) };
    }

    /** How good it is, is for the one who sends it to say: everybody gets the same. */
    void showMenu()
    {
        PopupMenu m;
        if (isMine())
        {
            const auto q = owner.qualityOf (isScreen);
            const auto set = [safe = SafePointer<Tile> (this)] (VideoQuality next) { if (safe != nullptr) safe->owner.setQuality (safe->isScreen, next); };
            m.addSectionHeader ("RESOLUTION");
            m.addItem ("Auto", true, q.height == 0, [set, q] { set ({ 0, q.fps }); });
            for (const int h : isScreen ? std::vector<int> { 1080, 720 } : std::vector<int> { 720, 540, 360 })
                m.addItem (String (h) + "p", true, q.height == h, [set, q, h] { set ({ h, q.fps }); });
            m.addSectionHeader ("PICTURES IN A SECOND");
            m.addItem ("Auto", true, q.fps == 0, [set, q] { set ({ q.height, 0 }); });
            for (const int n : { 10, 24, 30 })
                m.addItem (String (n), true, q.fps == n, [set, q, n] { set ({ q.height, n }); });
            for (auto& s : owner.mine)
                if (s->slot == key.second && s->getStep().width > 0)
                    m.addSectionHeader ("NOW: " + String (s->getStep().height) + "p, " + String (roundToInt (s->getStep().fps)) + " IN A SECOND");
        }
        else
            m.addSectionHeader (name().toUpperCase() + " SETS THE QUALITY");
        m.addSeparator();
        m.addItem (window == nullptr ? "Window of its own" : "Back into the chat", [this] { owner.setFloating (*this, window == nullptr); });
        if (window != nullptr)
            m.addItem ("Full screen", true, window->isFullScreen(), [this] { window->setFullScreen (! window->isFullScreen()); });
        m.addItem (isMine() ? "Stop sharing" : "Do not watch", [this] { later ([] (Videos& o, Tile& t) { if (t.isMine()) o.stop (t.key.second); else o.hide (t); }); });
        m.showMenuAsync (touch::menuHere().withDeletionCheck (*this));
    }

    /** Not while a button of this is still being clicked: it may be gone afterwards. */
    void later (std::function<void (Videos&, Tile&)> what)
    {
        MessageManager::callAsync ([safe = SafePointer<Tile> (this), what] { if (safe != nullptr) what (safe->owner, *safe); });
    }
};

//==============================================================================
Videos::Videos (Session& s, Component& h) : session (s), home (h)
{
    session.addChangeListener (this);
    startTimerHz (30);
}

Videos::~Videos()
{
    session.removeChangeListener (this);
    onLayout = nullptr;
    for (auto& [key, tile] : tiles)
        tile->window.reset();
}

void Videos::showMenu (Component& button)
{
    if (! session.allowsTalk ([safe = WeakReference<Videos> (this), at = Component::SafePointer<Component> (&button)] { if (safe != nullptr && at != nullptr) safe->showMenu (*at); }))
        return;
    PopupMenu m;
    const auto choices = VideoSource::available();
    const bool full = (int) mine.size() >= videosEach;
    for (const bool screens : { false, true })
    {
        m.addSectionHeader (screens ? "SCREEN" : "CAMERA");
        bool any = false;
        for (auto& c : choices)
        {
            if (c.isScreen != screens)
                continue;
            any = true;
            const auto shown = std::find_if (mine.begin(), mine.end(), [&c] (auto& v) { return v->choice().id == c.id; });
            const auto slot = shown != mine.end() ? (*shown)->slot : 0;
            m.addItem (c.name, slot != 0 || ! full, slot != 0, [safe = WeakReference<Videos> (this), id = c.id, slot]
            {
                if (safe != nullptr)
                {
                    if (slot != 0)      safe->stop (slot);
                    else                safe->share (id);
                }
            });
        }
        if (! any)
            m.addItem (screens ? "No screen found" : "No camera found", false, false, nullptr);
    }
    if (full)
        m.addSectionHeader ("YOU SHARE TWO, MORE IS NOT POSSIBLE");
    bool first = true;
    for (auto& o : session.client().getOthers())
        for (auto& v : o.videos)
            if (const Key key { o.name, v.slot }; hidden.count (key) != 0)
            {
                if (std::exchange (first, false))
                    m.addSectionHeader ("WATCH AGAIN");
                m.addItem (o.name + ": " + v.title, [safe = WeakReference<Videos> (this), key] { if (safe != nullptr) { safe->hidden.erase (key); safe->refresh(); } });
            }
    m.showMenuAsync (touch::isFinger() ? touch::menuHere() : PopupMenu::Options().withTargetComponent (button));
}

bool Videos::isSeeingTouch() const
{
    return std::any_of (mine.begin(), mine.end(), [] (auto& v) { return v->choice().id == touchId; });
}

void Videos::toggleTouch()
{
    for (auto& v : mine)
        if (v->choice().id == touchId)
            return stop (v->slot);
    if ((int) mine.size() >= videosEach)
        return session.showMessage ("YOU SHARE TWO VIDEOS ALREADY, MORE IS NOT POSSIBLE");
    if (session.allowsTalk ([safe = WeakReference<Videos> (this)] { if (safe != nullptr) safe->toggleTouch(); }))
        share (touchId);
}

void Videos::share (const String& id)
{
    int slot = 1;
    while (std::any_of (mine.begin(), mine.end(), [slot] (auto& v) { return v->slot == slot; }))
        ++slot;
    if (slot > videosEach)
        return;
    String problem;
    std::unique_ptr<VideoSource> source;
    if (id == touchId)
    {
        session.seeTouch (true);
        source = session.showNet().picture();
        // nothing is said while everything is well
        Timer::callAfterDelay (4000, [safe = WeakReference<Videos> (this)]
        {
            if (safe == nullptr || ! safe->isSeeingTouch() || monotonicMs() - safe->session.showNet().lastPicture() < 3000)
                return;
            auto& net = safe->session.showNet();
            safe->session.showMessage (net.isTaken() ? "ANOTHER TORCH ON THIS COMPUTER GETS THE PICTURES FROM TOUCHDESIGNER"
                                     : net.getCameras() > 0 ? "TOUCHDESIGNER IS CONNECTED BUT SENDS NO PICTURE: CONNECT SOMETHING TO TORCH VIDEO THERE"
                                                            : "NO PICTURE FROM TOUCHDESIGNER YET. PUT A TORCH VIDEO THERE: TAB, TOP. THE PLUGIN IS IN SETTINGS > TOUCHDESIGNER");
        });
    }
    else
        source = VideoSource::open (id, problem);
    if (source == nullptr)
        return session.showMessage (problem.toUpperCase());
    mine.push_back (std::make_unique<VideoSender> (session.serverAddress(), session.client().userName(), session.client().myId(), slot, std::move (source)));
    mine.back()->setQuality (qualityOf (mine.back()->choice().isScreen));
    refresh();
}

VideoQuality Videos::qualityOf (bool screens) const
{
    const auto all = StringArray::fromTokens (session.preference (screens ? "screenQuality" : "cameraQuality"), ",", {});
    return { jlimit (0, 1080, all[0].getIntValue()), jlimit (0, 30, all[1].getIntValue()) };
}

/** For all of this kind, also the next time. */
void Videos::setQuality (bool screens, VideoQuality q)
{
    session.setPreference (screens ? "screenQuality" : "cameraQuality", String (q.height) + "," + String (q.fps));
    for (auto& v : mine)
        if (v->choice().isScreen == screens)
            v->setQuality (q);
}

void Videos::stop (int slot)
{
    std::erase_if (mine, [slot] (auto& v) { return v->slot == slot; });
    session.seeTouch (isSeeingTouch());
    refresh();
}

std::vector<Videos::Tile*> Videos::docked() const
{
    std::vector<Tile*> out;
    for (auto& [key, tile] : tiles)
        if (tile->window == nullptr)
            out.push_back (tile.get());
    return out;
}

/** Who shows something, and whether there is a place for it. */
void Videos::refresh()
{
    auto& c = session.client();
    const bool none = session.isFilesFirst();       // the files need the line
    if (none)
        mine.clear();
    struct Wanted { int id; String title; bool isScreen; };
    std::map<Key, Wanted> wanted;
    for (auto& v : mine)
    {
        v->setPerson (c.myId());
        wanted[{ {}, v->slot }] = { c.myId(), v->choice().name, v->choice().isScreen };
    }
    std::set<Key> shown;
    for (auto& o : c.getOthers())
    {
        for (auto& v : o.videos)
        {
            shown.insert ({ o.name, v.slot });
            if (! none && hidden.count ({ o.name, v.slot }) == 0)
                wanted[{ o.name, v.slot }] = { o.id, v.title, v.isScreen };
        }
        // their connection broke: they may be back in a moment, and then it goes on in the same place
        if (o.weak && ! none)
            for (auto& [key, tile] : tiles)
                if (key.first == o.name && wanted.count (key) == 0)
                    wanted[key] = { o.id, tile->title, tile->isScreen };
    }
    if (c.getState() == Client::State::online)
        std::erase_if (hidden, [&shown] (auto& key) { return shown.count (key) == 0; });     // the next one is another one

    bool changed = false;
    for (auto i = tiles.begin(); i != tiles.end();)
    {
        const auto w = wanted.find (i->first);
        auto& t = *i->second;
        if (w != wanted.end() && w->second.isScreen == t.isScreen && w->second.title == t.title)
        {
            if (std::exchange (t.person, w->second.id) != w->second.id)
                t.watcher.reset();
            ++i;
            continue;
        }
        if (w == wanted.end() && c.getState() != Client::State::online)
        {
            ++i;                    // it is me who is away
            continue;
        }
        i = tiles.erase (i);
        changed = true;
    }
    for (auto& [key, w] : wanted)
    {
        if (tiles.count (key) != 0)
            continue;
        auto& t = tiles[key];
        t = std::make_unique<Tile> (*this, key, w.id, w.title, w.isScreen);
        changed = true;
        if (floating.count (key) != 0)
            setFloating (*t, true);
        else if (panel != nullptr)
            panel->addAndMakeVisible (*t);
        if (key.first.isNotEmpty())
            session.showMessage ((key.first + (w.isScreen ? " shares a screen" : w.title == "TouchDesigner" ? " shows TouchDesigner" : " shares a camera") + (panel == nullptr && t->window == nullptr ? ". Open the chat to see it" : "")).toUpperCase());
    }
    if (changed && onLayout)
        onLayout();
}

void Videos::setFloating (Tile& t, bool on, Point<int> mouse, Point<int> grip)
{
    if (on == (t.window != nullptr))
        return;
    if (! on)
    {
        floating.erase (t.key);
        t.window.reset();
        if (panel != nullptr)
            panel->addAndMakeVisible (t);
    }
    else
    {
        floating.insert (t.key);
        if (auto* p = t.getParentComponent())
            p->removeChildComponent (&t);
        t.setSize (jmax (480, t.getWidth()), jmax (270, t.getHeight()));
        const auto place = "video" + String (t.isMine() ? "Own" : "") + String (t.key.second);
        t.window = std::make_unique<FloatWindow> (session, "TORCH: " + t.name() + ", " + t.title, t, place, home, Point<int> (200, 130));
        t.window->onClose = [safe = Component::SafePointer<Tile> (&t), me = WeakReference<Videos> (this)] { if (safe != nullptr && me != nullptr) me->setFloating (*safe, false); };
        t.window->onKey = [this] (const KeyPress& k)
        {
            MessageManager::callAsync ([me = WeakReference<Videos> (this), k] { if (me != nullptr && me->onKey) me->onKey (k); });
            return true;
        };
        if (mouse != Point<int>())
            t.window->hang (mouse, grip);
        t.setVisible (true);
        t.window->setVisible (true);
    }
    t.update();
    if (onLayout)
        onLayout();
}

void Videos::hide (Tile& t)
{
    const auto key = t.key;
    hidden.insert (key);
    floating.erase (key);
    tiles.erase (key);
    if (onLayout)
        onLayout();
}

void Videos::setPanel (Component* c)
{
    for (auto* t : docked())
    {
        if (panel != nullptr)
            panel->removeChildComponent (t);
        if (c != nullptr)
            c->addAndMakeVisible (*t);
    }
    panel = c;
}

/** The size of one, about as large as possible. Rather beside each other than one below the other: that leaves more of the chat. */
Point<int> Videos::arrange (int width, int most, int& columns) const
{
    const auto n = (int) docked().size();
    Point<int> best;
    for (int c = 1; c <= n; ++c)
    {
        const int rows = (n + c - 1) / c;
        const auto w = jmin ((width - gap * (c - 1)) / c, (most / rows - gap) * 16 / 9);
        if (w * 6 >= best.x * 5)
        {
            best = { w, w * 9 / 16 };
            columns = c;
        }
    }
    return best;
}

int Videos::heightFor (int width, int most) const
{
    int columns = 1;
    const auto size = arrange (width, most, columns);
    const auto n = (int) docked().size();
    return n == 0 || size.x < 40 ? 0 : (n + columns - 1) / columns * (size.y + gap);
}

void Videos::place (Rectangle<int> r)
{
    int columns = 1;
    const auto size = arrange (r.getWidth(), r.getHeight() + 2, columns);
    int i = 0;
    for (auto* t : docked())
    {
        t->setVisible (! r.isEmpty());
        t->setBounds (r.getX() + i % columns * (size.x + gap), r.getY() + i / columns * (size.y + gap), size.x, size.y);
        ++i;
    }
}

void Videos::timerCallback()
{
    for (auto& [key, tile] : tiles)
        tile->look();
}
