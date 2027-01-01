#include "PluginWindow.h"
#include "TrackTools.h"
#include "People.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int barHeight = 32;
constexpr double gesturePause = 400;           // a gesture is over after this long without a change
constexpr double clickShowsAfter = 160;        // so long after a click it is clear whether it turned a knob or opened something
constexpr double visitLasts = 400;             // what a repeated click changes in this time is nobody's edit
}

/** The plugin's editor with a bar above it. */
class PluginWindow::Content : public Component
{
public:
    Content (Session& s, const String& id, AudioProcessorEditor* e) : session (s), insertId (id), editor (e)
    {
        remove.onClick = [&s, id] { MessageManager::callAsync ([weak = WeakReference<Session> (&s), id] { if (weak != nullptr) weak->perform ({ Change::del (id) }); }); };
        on.onClick = [this] { session.perform ({ Change::set (insertId, { { "on", ! on.getToggleState() } }) }); };
        addAndMakeVisible (remove);
        addAndMakeVisible (on);
        addChildComponent (key);
        addAndMakeVisible (*editor);
        setSize (editor->getWidth(), editor->getHeight() + barHeight);
        refresh();
    }

    void refresh()
    {
        if (auto* i = session.doc().find (insertId))
        {
            on.setToggleState (i->flag ("on"), dontSendNotification);
            key.refresh();
            auto* t = session.doc().find (i->parent());
            label = t != nullptr ? t->str ("name") : String();
            if (session.isMapping())
            {
                const auto& next = session.toMap();
                const auto* source = session.controls().find (next);
                label = next.parent != insertId ? String ("MIDI MAPPING: MOVE A KNOB IN THIS WINDOW")
                                                : session.nameOfControl (next) + ":  " + (source != nullptr ? source->name() : String ("NOW MOVE THE HARDWARE"));
            }
            repaint();
        }
    }

    void paint (Graphics& g) override
    {
        g.fillAll (look::background);
        g.setColour (session.isMapping() ? look::lit : look::text);
        g.setFont (look::font (11));
        g.drawText (label, 12, 0, getWidth() - (key.isVisible() ? 266 : 150), barHeight, Justification::centredLeft);
    }

    void resized() override
    {
        auto bar = getLocalBounds().removeFromTop (barHeight).reduced (8, 5);
        remove.setBounds (bar.removeFromRight (70));
        bar.removeFromRight (6);
        on.setBounds (bar.removeFromRight (44));
        bar.removeFromRight (6);
        key.setBounds (bar.removeFromRight (110));
        if (editor->isResizable())
            editor->setBounds (getLocalBounds().withTrimmedTop (barHeight));
    }

    void childBoundsChanged (Component* c) override
    {
        editor->setTopLeftPosition (0, barHeight);
        if (c == editor.get() && (editor->getWidth() != getWidth() || editor->getHeight() + barHeight != getHeight()))
            setSize (editor->getWidth(), editor->getHeight() + barHeight);
    }

    /** Of the plugin's own surface. */
    Component& surface() const      { return *editor; }

private:
    Session& session;
    const String insertId;
    const std::unique_ptr<AudioProcessorEditor> editor;
    look::Button on { "ON", look::lit }, remove { "REMOVE" };
    SidechainButton key { session, insertId };
    String label;
};

/** The mice of the others over this plugin. Plugins draw in windows of their own, which nothing of ours can cover from inside.
    So each mouse is a small window that lies above and lets everything through. It is at the same place of the plugin
    everywhere, wherever its window stands and however large it is. */
class PluginWindow::Mice : private Timer
{
public:
    Mice (Session& s, const String& id, PluginWindow& w, Component& c) : session (s), insertId (id), window (w), surface (c)     { startTimerHz (60); }

private:
    struct Mouse : Component
    {
        Mouse()
        {
            setInterceptsMouseClicks (false, false);
            setAlwaysOnTop (true);
        }
        void paint (Graphics& g) override       { paintPointer (g, getName(), { 2, 2 }); }
        Point<float> at;            ///< part of the width and the height
    };

    Session& session;
    const String insertId;
    PluginWindow& window;
    Component& surface;
    std::map<int, std::unique_ptr<Mouse>> mice;
    bool wasHere = false;
    int ticks = 0;

    void timerCallback() override
    {
        if (++ticks % 2 == 0 && ! session.client().getOthers().empty())
            tellMine();

        const bool visible = window.isShowing() && ! window.isMinimised() && Process::isForegroundProcess();
        for (auto i = mice.begin(); i != mice.end();)
            i = session.pointers.count (i->first) == 0 ? mice.erase (i) : std::next (i);
        for (auto& [id, pointer] : session.pointers)
        {
            const auto* person = session.client().personCalled (id);
            auto& mouse = mice[id];
            if (! visible || person == nullptr || pointer.where["in"].toString() != "plug" || pointer.where["insert"].toString() != insertId)
            {
                mouse.reset();
                continue;
            }
            const Point<float> to (jlimit (0.0f, 1.0f, (float) (double) pointer.where["x"]), jlimit (0.0f, 1.0f, (float) (double) pointer.where["y"]));
            const bool fresh = mouse == nullptr;
            if (fresh)
                mouse = std::make_unique<Mouse>();
            mouse->setName (person->name);
            mouse->at = fresh ? to : mouse->at + (to - mouse->at) * 0.4f;       // glides, as there are fewer messages than pictures
            const auto tip = surface.localPointToGlobal (mouse->at * Point<float> ((float) surface.getWidth(), (float) surface.getHeight()));
            mouse->setBounds (pointerArea (person->name, tip).getSmallestIntegerContainer());
            if (fresh)
            {
                mouse->addToDesktop (ComponentPeer::windowIsTemporary | ComponentPeer::windowIgnoresMouseClicks);
                mouse->setVisible (true);
            }
        }
    }

    void tellMine()
    {
        const auto mouse = touch::place();
        const auto p = surface.getLocalPoint (nullptr, mouse);
        auto* peer = window.getPeer();
        const bool here = peer != nullptr && window.isShowing() && surface.getLocalBounds().toFloat().contains (p)
                          && peer->contains (peer->globalToLocal (mouse).roundToInt(), true);
        if (here)
            session.pointAt (message ("p", { { "in", "plug" }, { "insert", insertId }, { "x", p.x / (float) surface.getWidth() }, { "y", p.y / (float) surface.getHeight() } }));
        else if (wasHere)
            session.pointAt ({});
        wasHere = here;
    }
};

PluginWindow::PluginWindow (Session& s, String id, Component& m, std::function<void()> close)
    : DocumentWindow (effectName (s.doc().find (id)->str ("effect")), look::background, closeButton | minimiseButton),
      session (s), insertId (std::move (id)), main (&m), onClose (std::move (close))
{
    auto* plugin = session.engine().pluginFor (insertId);
    AudioProcessorEditor* editor = plugin->createEditorIfNeeded();
    if (editor == nullptr)
        editor = new GenericAudioProcessorEditor (*plugin);

   #if ! JUCE_WINDOWS
    setAlwaysOnTop (true);
   #endif
    setUsingNativeTitleBar (true);
    auto* content = new Content (session, insertId, editor);
    setContentOwned (content, true);
    mice = std::make_unique<Mice> (session, insertId, *this, content->surface());
    buttons = std::make_unique<ButtonWatch> (*this, [this] (Point<float> at, bool down) { buttonMoved (at, down); });
    setResizable (editor->isResizable(), false);
    session.engine().showAra (insertId);
    session.engine().takeChangedState (insertId);       // what it did by itself before is nobody's edit
    session.addChangeListener (this);
    startTimerHz (30);
}

PluginWindow::~PluginWindow()
{
    session.removeChangeListener (this);
    buttons.reset();
    mice.reset();
    clearContentComponent();
}

void PluginWindow::showQuietly()
{
    const ScopedValueSetter<bool> guard (quiet, true);
    setVisible (true);
}

void PluginWindow::visibilityChanged()
{
    if (! quiet)            // it would come to the front with the keyboard
        DocumentWindow::visibilityChanged();
}

void PluginWindow::closeButtonPressed()
{
    if (session.mayNot())
        return;
    for (auto& key : writing)
        session.letGo ({ insertId, key });
    writing.clear();
    share (true);
    MessageManager::callAsync (onClose);
}

void PluginWindow::timerCallback()
{
   #if JUCE_WINDOWS
    // above the tracks, but not above the other windows of TORCH and not above other programs. Again and again, as the system window can be a new one
    if (main != nullptr)
        stayAbove (*this, *main);
   #elif ! JUCE_LINUX     // there it would open the window anew, and the plugin would lose its place in it
    // above the tracks, but not above other programs
    if (const bool front = Process::isForegroundProcess(); front != isAlwaysOnTop())
        setAlwaysOnTop (front);
   #endif

    // again and again, because some plugins make their windows late
    if (const bool only = session.isObserver(); only || watching)
        if (std::exchange (watching, only) != only || ticks % 15 == 0)
            setInputInside (*this, ! only);

    tellClick();
    repeatClicks();
    if (visited)
        return;

    // automated knobs that are held here write their line
    const auto held = session.engine().heldKnobs (insertId);
    for (auto i = writing.begin(); i != writing.end();)
    {
        if (held.count (*i) != 0) { ++i; continue; }
        session.letGo ({ insertId, *i });
        i = writing.erase (i);
    }
    for (auto& [key, value] : held)
        if (session.isAutomated ({ insertId, key }))
        {
            session.touch ({ insertId, key }, value);
            writing.insert (key);
        }

    if (++ticks % (session.isFilesFirst() ? 15 : 3) == 0)
        share (false);
}

void PluginWindow::buttonMoved (Point<float> screen, bool down)
{
    if (! session.isTogether() || session.isObserver() || session.client().getOthers().empty())
        return click.reset();
    auto& surface = static_cast<Content*> (getContentComponent())->surface();
    const auto p = surface.getLocalPoint (nullptr, screen);
    if (down)
    {
        const auto time = monotonicMs();
        // some systems report a repeated click like a real one
        if (surface.getLocalBounds().toFloat().contains (p) && ! (time - visitedAt < 150 && p.getDistanceFrom (visitedPlace) < 3))
            click = Click { p, time, countStrangeWindows() };
    }
    else if (click.has_value())
    {
        constexpr float still = 4;
        if (p.getDistanceFrom (click->at) > still)
            return click.reset();           // it was drawn along: a knob, a slider, a curve
        click->released = monotonicMs();
    }
}

/** Pages and sections are only in the plugin's window, and no plugin tells anybody about them. So a click goes to the others,
    who repeat it at the same place. Not if it turned a knob, which goes to them by itself, and not if it opened a
    menu, a dialog or another program: that is for the one who clicked. */
void PluginWindow::tellClick()
{
    if (! click.has_value() || click->released <= 0 || monotonicMs() - click->released < clickShowsAfter)
        return;
    const auto mine = *std::exchange (click, std::nullopt);
    share (false);
    if (lastTurn > mine.pressed || ! session.engine().heldKnobs (insertId).empty() || countStrangeWindows() > mine.windows || ! isProgramInFront())
        return;
    auto& surface = static_cast<Content*> (getContentComponent())->surface();
    session.client().sendLive ("click:" + insertId + ":" + String (++clicksTold % 100),
                               message ("click", { { "insert", insertId }, { "x", mine.at.x / (float) jmax (1, surface.getWidth()) }, { "y", mine.at.y / (float) jmax (1, surface.getHeight()) } }));
}

void PluginWindow::repeatClicks()
{
    const auto time = monotonicMs();
    auto i = session.pluginClicks.find (insertId);
    if (i != session.pluginClicks.end())
    {
        // the window may have come late. Much later they would be a surprise
        std::erase_if (i->second, [&] (auto& c) { return time - c.at > 3000; });
        if (i->second.empty())
        {
            session.pluginClicks.erase (i);
            i = session.pluginClicks.end();
        }
    }
    if (i != session.pluginClicks.end())
    {
        auto& surface = static_cast<Content*> (getContentComponent())->surface();
        const auto at = i->second.front().place * Point<float> ((float) surface.getWidth(), (float) surface.getHeight());
        const auto screen = surface.localPointToGlobal (at);
        if (isCovered (*this, screen))
        {
            for (auto& c : i->second)       // they wait until the plugin can be seen again, or it would stay on another page
                c.at = time;
        }
        // one after the other, and not into the middle of what is done here
        else if (time - visitedAt > 60 && ! ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown())
        {
            if (! visited)
                share (true);               // what was done here before still counts
            i->second.erase (i->second.begin());
            if (i->second.empty())
                session.pluginClicks.erase (i);
            visited = true;
            visitedAt = time;
            visitedPlace = at;
            clickInside (*this, screen);
            return;
        }
        else
            return;
    }
    if (visited && time - visitedAt > visitLasts)
    {
        visited = false;
        session.engine().putBack (insertId);
    }
}

void PluginWindow::changeListenerCallback (ChangeBroadcaster*)      { static_cast<Content*> (getContentComponent())->refresh(); }

void PluginWindow::share (bool now)
{
    if (session.doc().find (insertId) == nullptr || session.isObserver())
        return;

    const auto time = monotonicMs();
    if (gesture.isEmpty() || time - lastTurn > gesturePause)
        gesture = newId();

    if (const auto turned = session.engine().takeTurnedKnobs (insertId); ! turned.empty())
    {
        lastTurn = time;
        session.chooseToMap ({ insertId, turned.back().first });        // while MIDI mapping is on
        restless = 0;
        Changes c;
        for (auto& [key, value] : turned)
            c.push_back (edits::setParam (session.doc(), insertId, key, value));
        session.perform (c, gesture);
        turnGesture = gesture;
        if (! now)
            return;
    }

    // The state may be large (an amp model, samples), so look at it only in quiet moments.
    if (! now && (time - lastTurn < gesturePause || time < nextStateCheck))
        return;

    // what a knob did to the state goes back together with the knob
    const auto together = std::exchange (turnGesture, String());
    if (const auto state = session.engine().takeChangedState (insertId); ! state.isEmpty())
        if (const auto file = session.client().addState (state, effectName (session.doc().find (insertId)->str ("effect"))); file.isNotEmpty())
        {
            ++restless;
            session.engine().stateShared (insertId, file);
            session.perform ({ Change::set (insertId, { { "state", file } }) }, together.isNotEmpty() ? together : gesture);
        }
    const auto cost = monotonicMs() - time;
    // Some plugins change their state all by themselves. They are asked less and less often.
    nextStateCheck = monotonicMs() + jmax (session.isFilesFirst() ? 5000.0 : 700.0, cost * 30) * (restless > 3 ? jmin (64, 1 << (restless - 3)) : 1);
}
