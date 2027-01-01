#include "ClipMenu.h"
#include "KeysPage.h"
#include "Matrix.h"
#include "MediaPanel.h"
#include "MidiPage.h"
#include "PadRack.h"
#include "PluginPage.h"
#include "CheckPage.h"
#include "ShowPage.h"
#include "Workspace.h"
#include "TrackTools.h"
#include "../core/Routing.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int menuHeight = 26, headerHeight = 74, toolbarHeight = 44, eqHeight = 250, menusWidth = 420;

/** A window that calls back when it is closed. */
struct ToolWindow : DocumentWindow
{
    ToolWindow (const String& title, Component* content, bool resizable, std::function<void()> closed)
        : DocumentWindow (title, look::background, closeButton | minimiseButton), onClose (std::move (closed))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content, true);
        setResizable (resizable, false);
    }
    void closeButtonPressed() override      { MessageManager::callAsync (onClose); }
    bool keyPressed (const KeyPress& k) override    { return (onKey && onKey (k)) || DocumentWindow::keyPressed (k); }
    std::function<void()> onClose;
    std::function<bool (const KeyPress&)> onKey;
};

/** A line in a menu that says more when the mouse rests on it. */
struct ToldItem : PopupMenu::CustomComponent, SettableTooltipClient
{
    static void add (PopupMenu& m, const String& text, bool ticked, const String& more, std::function<void()> action)
    {
        PopupMenu::Item i (text);
        i.action = std::move (action);
        auto* c = new ToldItem (text, ticked);
        c->setTooltip (more);
        look::tellsMore (*c);
        i.customComponent = c;
        m.addItem (std::move (i));
    }
    ToldItem (const String& t, bool on) : text (t), ticked (on) {}
    void getIdealSize (int& w, int& h) override     { getLookAndFeel().getIdealPopupMenuItemSize (text, false, 0, w, h); }
    void paint (Graphics& g) override
    {
        getLookAndFeel().drawPopupMenuItem (g, getLocalBounds().withX (-2), false, true, isItemHighlighted(), ticked, false, text, {}, nullptr, nullptr);
    }
    const String text;
    const bool ticked;
    look::Tips tips { nullptr, 600 };           // the one of the main window says nothing over a menu
};

class AboutPage : public Component, private Timer
{
public:
    explicit AboutPage (Session& s) : session (s)
    {
        setSize (520, 430);
        startTimerHz (30);
    }
    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().reduced (26, 22);
        g.fillAll (look::background);
        look::drawTorch (g, r.withWidth (84).withHeight (84).withX (r.getRight() - 84).toFloat(), 0, burns ? Time::getMillisecondCounterHiRes() / 1000 : 0.0, burns ? 1.0f : 0.0f, burns);
        look::drawLogo (g, r.removeFromTop (46), 26, true);
        r.removeFromTop (6);
        const auto line = [&] (const String& text, float size, Colour colour, int height, bool bold = true)
        {
            g.setColour (colour);
            g.setFont (look::font (size, bold));
            g.drawText (text, r.removeFromTop (height), Justification::centredLeft);
        };
        line ("MUDAW: Multi User Digital Audio Workstation", 13, look::text, 22);
        line ("Make music in coop", 13, look::lit, 22);
        line ("Version " + JUCEApplication::getInstance()->getApplicationVersion() + ", " + String (__DATE__).replace ("  ", " "), 11, look::dim, 20, false);
        r.removeFromTop (14);

        const auto plain = look::font (13, false), bold = look::font (13);
        AttributedString text;
        text.setLineSpacing (3);
        text.append ("Record, edit and mix audio and MIDI with your friends in real time, each on their own computer.\n\n", plain, look::text);
        for (auto& [what, how] : { std::pair ("Together", "shared editing, voice, video and chat, remote recording"),
                                   std::pair ("Plugins", "VST3. If you miss one, a colleague's TORCH can render the track for you"),
                                   std::pair ("AI", "a local model controls TORCH for you, by text or voice"),
                                   std::pair ("Opens", "Pro Tools, Reaper, Ableton Live, Studio One and FL Studio projects, Cubase and Bitwig through DAWproject"),
                                   std::pair ("Exports", "audio and AAF") })
        {
            text.append (String (what) + ": ", bold, look::lit);
            text.append (String (how) + "\n", plain, look::text);
        }
        text.draw (g, r.withTrimmedBottom (44).toFloat());
        g.setColour (look::dim);
        g.setFont (look::font (11, false));
        g.drawFittedText ("GNU GPL v3. Made with JUCE, Tracktion Engine, Opus, OpenH264, Whisper, RNNoise, LAME, iroh, Ableton Link, Space Grotesk, Geist Mono and IBM Plex Mono.",
                          r.removeFromBottom (32), Justification::bottomLeft, 2);
    }

private:
    Session& session;
    bool burns = false;                 ///< as in the header: while somebody else is in the session
    void timerCallback() override
    {
        const bool now = ! session.client().getOthers().empty();
        if (std::exchange (burns, now) || now)
            repaint (getLocalBounds().removeFromRight (130).removeFromTop (130));
    }
};

/** Two separate sound cards: one for the DAW, one for talking. As tall as the settings of the chosen devices need. */
class AudioPage : public Component, private Timer
{
public:
    explicit AudioPage (Session& s)
        : session (s), daw (s.engine().devices(), 0, 256, 1, 256, false, false, true, false)
    {
        addAndMakeVisible (daw);
        startTimer (500);
        addChildComponent (retry);
        retry.onClick = [this]
        {
            nd::DeviceGuard::get().retry();
            session.engine().devices().getCurrentDeviceTypeObject()->scanForDevices();
            tried = false;
            showVoice();
        };
        showVoice();
    }

    /** The device is tried in a second copy of TORCH before it is opened here. */
    void showVoice()
    {
        if (session.voice().isOpen())
            return openVoice();
        session.withVoiceDevice ([safe = SafePointer<AudioPage> (this)] { if (safe != nullptr) safe->openVoice(); });
    }

    void openVoice()
    {
        if (opened)
            return;
        opened = true;
        session.voice().open (session.voiceDevice().get());     // also for those who only talk to the assistant
        showChoice();
    }

    void showChoice()
    {
        if (voice != nullptr)
            return;
        voice = std::make_unique<AudioDeviceSelectorComponent> (session.voice().devices(), 1, 2, 1, 2, false, false, true, true);
        addAndMakeVisible (*voice);
        layOut();
    }

    /** What does not work can be seen in the lists, and not be chosen. */
    static void greyOut (Component& in, const StringArray& names)
    {
        for (auto* c : in.getChildren())
        {
            if (auto* box = dynamic_cast<ComboBox*> (c))
                for (int i = 0; i < box->getNumItems(); ++i)
                    if (const bool bad = names.contains (box->getItemText (i)); bad == box->isItemEnabled (box->getItemId (i)))
                        box->setItemEnabled (box->getItemId (i), ! bad);
            greyOut (*c, names);
        }
    }

    ~AudioPage() override
    {
        session.saveDevices();
        voice.reset();
        if (opened)
            session.voice().close();
        session.inputsChanged();
    }

    void paint (Graphics& g) override
    {
        g.fillAll (look::background);
        const auto half = getWidth() / 2;
        look::drawPanel (g, Rectangle<int> (8, 8, half - 12, getHeight() - 16).toFloat());
        look::drawPanel (g, Rectangle<int> (half + 4, 8, half - 12, getHeight() - 16).toFloat());
        g.setFont (look::font (12));
        g.setColour (look::lit);
        g.fillEllipse (24, 27, 6, 6);
        g.setColour (look::lit);
        g.fillEllipse ((float) half + 20, 27, 6, 6);
        g.setColour (look::text);
        g.drawText ("DAW", 38, 20, 200, 20, Justification::left);
        auto& engine = session.engine();
        g.setColour (engine.getDropouts() > 0 ? look::lit : look::dim);
        g.drawText ("LOAD " + String (roundToInt (engine.devices().getCpuUsage() * 100)) + "%    DROPOUTS " + String (engine.getDropouts()), half - 260, 20, 240, 20, Justification::right);
        g.setColour (look::text);
        g.drawText ("VOICE CHAT AND AI", half + 34, 20, 140, 20, Justification::left);
        const auto bad = Session::leftOutDevices();
        g.setColour (bad.isNotEmpty() ? look::lit : look::dim);
        if (bad.isNotEmpty())
            g.drawText ("DRIVER ERROR: " + bad, half + 170, 20, half - 262, 20, Justification::right, true);
        else if (session.isCheckingVoice())
            g.drawText ("TRYING THE DEVICE...", half + 170, 20, half - 190, 20, Justification::right);
    }

    void resized() override                             { layOut(); }
    void childBoundsChanged (Component*) override       { layOut(); }

private:
    void timerCallback() override
    {
        repaint (0, 16, getWidth(), 28);
        const auto bad = StringArray::fromTokens (Session::leftOutDevices(), ",", {});
        StringArray names;
        for (auto& b : bad)
            names.add (b.trim());
        retry.setVisible (! names.isEmpty());
        if (voice == nullptr && ! names.isEmpty() && ! session.isCheckingVoice() && ! std::exchange (tried, true))
        {
            // the lists are there all the same, to choose something else
            opened = true;
            session.voice().open (session.voiceDevice().get());
            showChoice();
        }
        greyOut (*this, names);
    }

    void layOut()
    {
        if (busy)
            return;
        const ScopedValueSetter<bool> guard (busy, true);
        const auto half = getWidth() / 2;
        retry.setBounds (getWidth() - 80, 18, 60, 22);
        daw.setBounds (16, 48, half - 32, 3000);
        if (voice != nullptr)
            voice->setBounds (half + 12, 48, half - 32, 3000);
        setSize (getWidth(), jmax (daw.getBottom(), voice != nullptr ? voice->getBottom() : 0) + 8);
    }

    bool busy = false, opened = false, tried = false;
    Session& session;
    AudioDeviceSelectorComponent daw;
    look::Button retry { "RETRY", look::lit, "Forget that these devices hang or crash, and try them again. Good after their driver was installed anew" };
    std::unique_ptr<AudioDeviceSelectorComponent> voice;
};

/** Shows the whole page, or scrolls it where the screen is too small. */
class AudioSettings : public Component
{
public:
    AudioSettings (Session& s, Rectangle<int> roomOnScreen) : page (s), room (roomOnScreen)
    {
        page.setSize (832, 100);
        view.setViewedComponent (&page, false);
        view.setScrollBarsShown (true, false);
        view.setScrollBarThickness (8);
        addAndMakeVisible (view);
        fit();
        page.addComponentListener (&watcher);
    }

    ~AudioSettings() override                   { page.removeComponentListener (&watcher); }
    void paint (Graphics& g) override           { g.fillAll (look::background); }
    void resized() override                     { view.setBounds (getLocalBounds()); }

private:
    /** Other devices have other settings, so the height changes while the window is open. */
    void fit()
    {
        setSize (840, jmin (page.getHeight(), room.getHeight()));
        if (auto* w = getTopLevelComponent(); w != this)
            look::keepOnScreen (*w);
    }

    struct Watcher : ComponentListener
    {
        explicit Watcher (AudioSettings& a) : owner (a) {}
        void componentMovedOrResized (Component&, bool, bool wasResized) override       { if (wasResized) owner.fit(); }
        AudioSettings& owner;
    };

    AudioPage page;
    Rectangle<int> room;
    Viewport view;
    Watcher watcher { *this };
};
} // namespace

//==============================================================================
Workspace::Workspace (std::shared_ptr<Session> s) : session (std::move (s)), timeline (*session), clipEq (*session), menuBar (&commands)
{
    for (auto* c : std::initializer_list<Component*> { &timeline, &menuBar, &invite, &voiceButton, &chat, &mic, &toStart, &stopButton, &playButton, &recButton, &lineRec, &click, &follow, &tempo,
                                                       &grid, &viewButton, &mix, &outside, &outsideDrawer, &lineButton, &lineDrawer, &pencil, &shapes, &chosen })
        addAndMakeVisible (c);
    videos = std::make_unique<Videos> (*session, *this);
    videos->onKey = [this] (const KeyPress& k) { return keyPressed (k); };
    addChildComponent (clipEq);
    pencil.onClick = [this] { session->togglePencil(); };
    pencil.setWantsKeyboardFocus (false);
    shapes.onChoose = [this] (Session::Pencil p) { session->setPencil (p); };
    outsideDrawer.add (external, 68);
    outsideDrawer.add (link, 54);
    outsideDrawer.add (map, 72);
    outside.onClick = [this] { slide (outsideDrawer); };
    lineDrawer.add (loop, 36);
    lineDrawer.add (returns, 52);
    lineDrawer.add (centre, 50);
    lineDrawer.add (selectionOnly, 63);
    lineDrawer.add (pointer, 56);
    pointer.onClick = [this] { session->setPointer (! session->hasPointer()); };
    lineButton.onClick = [this] { slide (lineDrawer); };
    returns.onClick = [this] { session->setReturning (! session->modes.returns); };
    centre.onClick = [this] { session->setScrolling (session->modes.scroll == 2 ? 1 : 2); };
    selectionOnly.onClick = [this] { session->setPlaysSelection (! session->playsSelection()); };
    for (auto* d : std::initializer_list<look::Drawer*> { &shapes, &outsideDrawer, &lineDrawer })
        d->onMove = [this] { layOutBar(); };
    look::tellsMore (*this);            // the names of the people
    tooltips.on = session->preference ("tips") != "off";

    makeCommands();
    // The assistant can do whatever is in the menus and has a key. What cannot be taken back asks the person first
    const auto forAssistant = [this]
    {
        const StringArray no { "Talk to the AI", "Undo", "Redo", "Go to a marker by its number", "Selection to the track above", "Selection to the track below" };
        std::vector<std::pair<Commands::Item*, String>> all;
        for (auto& m : commands.menus)
            for (auto& i : m.items)
                if (i.run && i.name.isNotEmpty() && ! i.name.startsWith ("Nudge") && ! no.contains (i.name))
                    all.push_back ({ &i, i.onlyKeys ? String() : m.name });
        return all;
    };
    session->menuItems = [this, forAssistant] (bool withPlaces)
    {
        StringArray s;
        for (auto& [i, menu] : forAssistant())
        {
            const auto keys = withPlaces ? commands.keysOf (i->name) : String();
            s.add (! withPlaces ? i->name : i->name + ": " + (menu.isNotEmpty() ? menu + " > " + i->name : String ("no menu, only a key")) + (keys.isNotEmpty() ? ", key " + keys : String()));
        }
        return s;
    };
    session->chooseMenuItem = [this, forAssistant] (const String& name)
    {
        for (auto& [i, menu] : forAssistant())
            if (i->name == name)
            {
                if (i->enabled && ! i->enabled())
                    return false;
                if (! Session::cannotBeUndone().contains (name))
                    i->run();
                else
                    AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, name + "?", "The AI wants to do this for you. It cannot be undone.", "Do it", "No", this,
                                                  ModalCallbackFunction::create ([safe = SafePointer<Workspace> (this), run = i->run] (int r) { if (r == 1 && safe != nullptr) run(); }));
                return true;
            }
        return false;
    };
    commands.menuItemsChanged();        // the bar was made before there were any
   #if JUCE_MAC
    menuBar.setModel (nullptr);
    MenuBarModel::setMacMainMenu (&commands);
   #endif
    addChildComponent (door);
    session->onArmWish = [this] (const String& who, const String& track, const String& input, std::function<void (bool)> answer)
    {
        AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, who + " wants to use your sound card",
                                      "Track: " + track + "\nConnection: " + (input.isNotEmpty() ? input : String ("the one it has now"))
                                          + "\n\nIf you allow it, " + who + " can arm tracks here and change what they are connected to on your sound card, until this project is closed. You always see it, and SETTINGS > Who may use my sound card ends it.",
                                      "Allow", "No", this, ModalCallbackFunction::create ([answer] (int result) { answer (result != 0); }));
    };
    door.onAnswer = [this] (int id, bool letIn) { session->answerVisitor (id, letIn); };
    folded = session->preference ("header") == "folded";
    fold.onClick = [this] { setFolded (! folded); };
    addAndMakeVisible (fold);
    invite.onClick = [this] { inviteMenu().showMenuAsync (PopupMenu::Options().withTargetComponent (invite)); };
    toStart.onClick = [this] { session->locate (0); };
    playButton.onClick = [this] { if (session->isPlaying() || session->isCounting()) session->stop(); else session->play(); };
    stopButton.onClick = [this] { if (session->isPlaying() || session->isRecording() || session->isCounting() || session->isRecordReady()) session->stop(); else session->engine().endNotes(); };       // a note that hangs is ended in any case
    recButton.onClick = [this]
    {
        if (! recButton.rightClick)
            return session->pressRecord();
        PopupMenu m;
        m.addSectionHeader ("WHO RECORDS");
        const auto there = session->recordsAt();
        m.addItem ("Only my own armed tracks", true, there.isEmpty() && ! session->isMultiRec(), [this] { session->setRecordsAt ({}); if (session->isMultiRec()) session->setMultiRec (false); });
        m.addItem ("MULTI REC: the armed tracks of everybody at once", true, there.isEmpty() && session->isMultiRec(), [this] { session->setRecordsAt ({}); session->setMultiRec (! session->isMultiRec()); });
        for (auto& o : session->client().getOthers())
            if (! o.observer)
                m.addItem ("Only at " + o.name, true, there == o.name, [this, name = o.name, was = there == o.name] { session->setRecordsAt (was ? String() : name); });
        const auto room = session->listensAt();
        m.addSeparator();
        ToldItem::add (m, "LATENCY SHIFT LOCAL" + (room.isNotEmpty() ? ", heard from " + room : String()), room.isNotEmpty(),
                         "For people in one room who listen to one computer and record on several: every take is placed by what sounded from that computer. "
                         "The one who ticks it is the one who is heard. Leave it off when everybody listens to their own TORCH.",
                         [this, on = room.isEmpty()] { session->setLatencyShift (on); });
        m.addSectionHeader ("HOW ALL TRACKS RECORD");
        addRecordModes (m, *session, {});
        const auto tracks = session->doc().tracks();
        if (std::any_of (tracks.begin(), tracks.end(), [this] (auto* t) { return session->hasOwnRecordMode (t->id); }))
            m.addItem ("Also the tracks with a choice of their own", [this] { session->forgetRecordMode ({}); });
        m.addSectionHeader ("AUTOMATION");
        m.addItem ("AUTO FOLLOWS REC", true, session->doesAutoFollow(), [this] { session->setAutoFollows (! session->doesAutoFollow()); });
        m.addSectionHeader ("COUNT-IN BEFORE RECORDING");
        for (int bars : { 0, 1, 2 })
            m.addItem (bars == 0 ? "Off" : bars == 1 ? "1 bar" : "2 bars", true, session->countIn() == bars, [this, bars] { session->setCountIn (bars); });
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (recButton));
    };
    lineRec.onClick = [this]
    {
        if (lineRec.rightClick) lineRecMenu().showMenuAsync (PopupMenu::Options().withTargetComponent (lineRec));
        else                    session->toggleAutomating();
    };
    click.onClick = [this]
    {
        if (click.rightClick)   session->toggleClick();
        else                    toggleClickPanel();
    };
    follow.onChange = [this] (int i) { session->setTogether (i == 0); refresh(); };
    follow.onRightClick = [this] (int i) { (i == 1 ? aloneMenu() : offerMenu()).showMenuAsync (PopupMenu::Options().withTargetComponent (follow)); };
    addChildComponent (offerCard);
    chosen.onUnit = [this] (int unit) { session->setPreference ("chosenUnit", String (unit)); timerCallback(); };
    external.onClick = [this] { session->setMidiSync (! session->isMidiSync()); };
    link.onClick = [this] { session->setLink (! session->engine().isLinkOn()); };
    voiceButton.onClick = [this]
    {
        audioWindow.reset();        // it shows the voice devices
        session->setVoice (! session->voice().isRunning());
    };
    mic.onClick = [this]
    {
        if (auto* l = session->voice().getLink())
            l->setMuted (! l->isMuted());
        refresh();
    };
    grid.onClick = [this] { if (grid.rightClick) session->toggleGrid(); else gridMenu().showMenuAsync (PopupMenu::Options().withTargetComponent (grid)); };
    loop.onClick = [this] { session->toggleLoop(); };
    timeline.onMarkerList = [this] (Component& below) { PopupMenu m; addMarkersTo (m); m.showMenuAsync (PopupMenu::Options().withTargetComponent (below)); };
    viewButton.onClick = [this] { toggleViewPanel(); };
    mix.onClick = [this] { toggleMixer(); };
    chat.onClick = [this] { toggleChat(); };
    map.onClick = [this] { session->setMapping (! session->isMapping()); };
    for (auto* c : std::initializer_list<Component*> { &menuBar, &outside, &map, &viewButton, &mix })
        keepDuringMapping (*c);
    for (auto& [button, key] : std::initializer_list<std::pair<Component*, const char*>> { { &playButton, "play" }, { &recButton, "record" }, { &click, "click" }, { &toStart, "start" }, { &loop, "loop" } })
        setMidiTarget (*button, { {}, key });

    tempo.setFont (look::mono (13));
    tempo.setEditable (true);
    tempo.setJustificationType (Justification::centred);
    tempo.setColour (Label::backgroundColourId, look::control);
    tempo.setTooltip ("Tempo, for everybody. Pull it up or down, with Ctrl in tenths, or click to type. If the tempo changes on the way, this is the one at the line; CLICK shows the curve on the timeline");
    tempo.onTextChange = [this]
    {
        if (const auto bpm = tempo.getText().replaceCharacter (',', '.').getDoubleValue(); bpm >= 20 && bpm <= 400)
            session->setBpm (bpm);
        refresh();
    };

    session->openPlugin = [this] (const String& id) { showPlugin (id); };
    session->engine().onPluginRemoved = [this] (const String& id) { pluginWindows.erase (id); missing.erase (id); };
    addChildComponent (veil);
    veil.setAlwaysOnTop (true);
    pointers = std::make_unique<Pointers> (*session, [this] (const var& v) { return pointFor (v); }, [this] (Point<float> p) { return placeOf (p); });
    pointers->setAlwaysOnTop (true);
    addAndMakeVisible (*pointers);
    session->addChangeListener (this);
    setWantsKeyboardFocus (true);
    setSize (1280, 780);
    mixerHeight = session->preference ("mixerHeight").isNotEmpty() ? session->preference ("mixerHeight").getIntValue() : mixerHeight;
    if (session->preference ("mixer") != "closed")
        toggleMixer();
    followingMixer = false;
    session->place.mixer = mixer != nullptr;
    midiHeight = session->preference ("midiHeight").isNotEmpty() ? session->preference ("midiHeight").getIntValue() : midiHeight;
    session->openPads = [this] (auto& id) { showPads (id); };
    session->openPluginManager = [this] { showPlugins(); };
    session->openNotes = [this] (std::set<String> clips)
    {
        if (midiEditor == nullptr)
            openMidiEditor();
        midiEditor->show (std::move (clips));
        if (midiWindow != nullptr)
            midiWindow->toFront (true);
    };
    session->onSwitch = [safe = SafePointer<Workspace> (this)] (const Session::Settings& x) { MessageManager::callAsync ([safe, x] { if (safe != nullptr && safe->onSwitch) safe->onSwitch (x); }); };
    session->onOpenProject = [this] (const File& f) { openOther (f); };
    session->onUnread = [this] (const String& from) { wink = std::make_unique<Wink> (from); };
    session->askFilesFirst = [this] (std::function<void()> afterwards)
    {
        AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, "Files sync priority mode is on",
                                      "Files get all the speed of your line, so the voice chat and videos are closed for you.", "Turn it off and go on", "Leave it on", nullptr,
                                      ModalCallbackFunction::create ([safe = SafePointer<Workspace> (this), afterwards = std::move (afterwards)] (int r)
        {
            if (r != 1 || safe == nullptr)
                return;
            safe->session->setFilesFirst (false);
            afterwards();
        }));
    };
    refresh();
    startTimerHz (20);
}

Workspace::~Workspace()
{
   #if JUCE_MAC
    MenuBarModel::setMacMainMenu (nullptr);
   #endif
    // Menus and the colour picker belong to this project.
    ModalComponentManager::getInstance()->cancelAllModalComponents();
    session->removeChangeListener (this);
    timeline.setTopPanel (nullptr);
    renderPanel.reset();
    takeOverPanel.reset();
    clickPanel.reset();
    chatWindow.reset();
    midiWindow.reset();
    midiEditor.reset();
    session->openNotes = nullptr;
    session->openPads = nullptr;
    session->openPluginManager = nullptr;
    session->askFilesFirst = nullptr;
    session->onUnread = nullptr;
    session->onOpenProject = nullptr;
    wink.reset();
    chatPanel.reset();
    videos.reset();
    viewPanel.reset();
    pluginWindows.clear();
    pointers.reset();
    mixerPointers.reset();
    mixerVeil.reset();
    mixerWindow.reset();
    mixer.reset();
    audioWindow.reset();
    midiDevicesWindow.reset();
    touchDesignerWindow.reset();
    checkWindow.reset();
    padsWindow.reset();
    pluginsWindow.reset();
    keysWindow.reset();
    aboutWindow.reset();
    matrixWindow.reset();
    mediaWindow.reset();
}

void Workspace::toggleMixer()
{
    if (mixer != nullptr)
        return closeMixer();

    mixer = std::make_unique<Mixer> (*session);
    mixer->onDock = [this] { MessageManager::callAsync ([safe = SafePointer<Workspace> (this)]
    {
        if (safe == nullptr || safe->mixer == nullptr)
            return;
        if (safe->mixer->isDocked())    safe->floatMixer ({});
        else                            safe->dockMixer();
    }); };
    mixer->onClose = [this] { MessageManager::callAsync ([safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->closeMixer(); }); };
    mixer->onStretch = [this] (int by)
    {
        mixerHeight = jmax (Mixer::lowestFor (session->view), jmin (getHeight() - topHeight() - 140, mixer->getHeight() + by) - Mixer::extraFor (*session));
        session->setPreference ("mixerHeight", String (mixerHeight));
        resized();
    };
    mixer->onPull = [this] (Point<int> mouse, Point<int> grip)
    {
        if (mixer->isDocked())
            floatMixer (Rectangle<int> (mixerWidth(), jmin (Mixer::heightFor (session->view) + Mixer::extraFor (*session), look::roomFor (*this).getHeight())).withPosition (mouse - grip));
        const auto inside = mixerWindow->getContentComponent()->getScreenPosition() - mixerWindow->getScreenPosition();
        mixerWindow->setTopLeftPosition (mouse - Point<int> (jmin (grip.x, mixerWindow->getWidth() - 40), grip.y) - inside);
        showDrop (isOver (Edge::bottom, mouse) ? Edge::bottom : Edge::none);
    };
    mixer->onDrop = [this] (Point<int> mouse)
    {
        showDrop (Edge::none);
        if (isOver (Edge::bottom, mouse))
            MessageManager::callAsync ([safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->mixer != nullptr) safe->dockMixer(); });
    };
    if (session->preference ("mixerPlace") == "window")      floatMixer ({});
    else                                                dockMixer();
}

int Workspace::mixerWidth() const      { return jlimit (420, 1200, (int) session->shownTracks().size() * 102 + 118); }

void Workspace::closeMixer()
{
    session->setPreference ("mixer", "closed");
    mixerPointers.reset();
    mixerVeil.reset();
    mixerWindow.reset();
    mixer.reset();
    tellMixer();
    resized();
    refresh();
}

/** Together it is open for all or for nobody. Below the tracks or in a window, that is up to each. */
void Workspace::tellMixer()
{
    session->place.mixer = mixer != nullptr;
    if (! followingMixer)
        session->placeChanged();
}

void Workspace::followMixer()
{
    if (std::exchange (seenPlace, session->placesCome) == session->placesCome
        || (session->place.mixer == (mixer != nullptr) && session->place.keys.open == (midiEditor != nullptr)))
        return;
    MessageManager::callAsync ([safe = SafePointer<Workspace> (this)]
    {
        if (safe != nullptr && safe->session->place.keys.open != (safe->midiEditor != nullptr))
        {
            const ScopedValueSetter<bool> guard (safe->followingMixer, true);
            safe->toggleMidiEditor();
        }
        if (safe == nullptr || safe->session->place.mixer == (safe->mixer != nullptr))
            return;
        const ScopedValueSetter<bool> guard (safe->followingMixer, true);
        safe->toggleMixer();
    });
}

void Workspace::dockMixer()
{
    session->setPreference ("mixer", "open");
    session->setPreference ("mixerPlace", "docked");
    mixerPointers.reset();
    mixerVeil.reset();
    mixerWindow.reset();
    mixer->setDocked (true);
    addAndMakeVisible (*mixer);
    resized();
    refresh();
    tellMixer();
}

/** Without a place: in the middle. */
void Workspace::floatMixer (Rectangle<int> bounds)
{
    session->setPreference ("mixer", "open");
    session->setPreference ("mixerPlace", "window");
    const bool placed = ! bounds.isEmpty();
    if (! placed)
        bounds = { mixerWidth(), jmin (Mixer::heightFor (session->view) + Mixer::extraFor (*session), look::roomFor (*this).getHeight()) };
    removeChildComponent (mixer.get());
    mixer->setDocked (false);
    mixer->setSize (bounds.getWidth(), bounds.getHeight());

    struct Window : DocumentWindow
    {
        Window (Mixer& m, std::function<void()> c) : DocumentWindow ("TORCH: Mix", look::background, closeButton | minimiseButton), onClose (std::move (c))
        {
            setUsingNativeTitleBar (true);
            setContentNonOwned (&m, true);
            setResizable (true, false);
            setResizeLimits (300, Mixer::lowestFor (ViewState()), 4000, 1400);
        }
        ~Window() override                      { clearContentComponent(); }
        void closeButtonPressed() override      { onClose(); }
        bool keyPressed (const KeyPress& k) override    { return onKey (k) || DocumentWindow::keyPressed (k); }
        std::function<void()> onClose;
        std::function<bool (const KeyPress&)> onKey;
    };
    auto window = std::make_unique<Window> (*mixer, mixer->onClose);
    // the shortcuts work here as well. Later, because one of them closes this window
    window->onKey = [this] (const KeyPress& k)
    {
        MessageManager::callAsync ([safe = SafePointer<Workspace> (this), k] { if (safe != nullptr) safe->keyPressed (k); });
        return true;
    };
    mixerWindow = std::move (window);
    mixerLowest = 0;
    mixerExtra = Mixer::extraFor (*session);
    if (placed)
        mixerWindow->setTopLeftPosition (bounds.getPosition());
    else
    {
        mixerWindow->centreAroundComponent (this, mixerWindow->getWidth(), mixerWindow->getHeight());
        look::keepOnScreen (*mixerWindow);
    }
    mixerVeil = std::make_unique<Veil> (*session);
    mixerVeil->setAlwaysOnTop (true);
    mixer->addChildComponent (*mixerVeil);
    mixerPointers = std::make_unique<Pointers> (*session, [this] (const var& v) { return mixer->pointFor (v); }, [this] (Point<float> p) { return mixer->placeOf (p); });
    mixerPointers->setAlwaysOnTop (true);
    mixer->addAndMakeVisible (*mixerPointers);
    mixerWindow->setVisible (true);
    resized();
    refresh();
    tellMixer();
}

//==============================================================================
void Workspace::toggleMidiEditor()
{
    if (midiEditor != nullptr)
        return closeMidiEditor();
    openMidiEditor();
    if (! followingMixer)
        midiEditor->show (session->selectedClips);
}

void Workspace::openMidiEditor()
{
    midiEditor = std::make_unique<MidiEditor> (*session);
    // later, because its own buttons say so
    const auto later = [this] (void (Workspace::* what)())
    {
        return [safe = SafePointer<Workspace> (this), what] { MessageManager::callAsync ([safe, what] { if (safe != nullptr && safe->midiEditor != nullptr) ((*safe).*what)(); }); };
    };
    midiEditor->onClose = later (&Workspace::closeMidiEditor);
    midiEditor->onDock = [this] { MessageManager::callAsync ([safe = SafePointer<Workspace> (this)]
    {
        if (safe == nullptr || safe->midiEditor == nullptr)
            return;
        if (safe->midiWindow == nullptr)    safe->floatMidiEditor (false);
        else                                safe->dockMidiEditor();
    }); };
    midiEditor->onStretch = [this] (int by)
    {
        midiHeight = jmax (190, midiEditor->getHeight() + by);
        session->setPreference ("midiHeight", String (midiHeight));
        resized();
    };
    midiEditor->grip.onPull = [this] (Point<int> mouse, Point<int> grip)
    {
        if (midiWindow == nullptr)
            floatMidiEditor (true);
        midiWindow->hang (mouse, grip);
        showDrop (isOver (Edge::bottom, mouse) ? Edge::bottom : Edge::none);
    };
    midiEditor->grip.onDrop = [this, dockIt = later (&Workspace::dockMidiEditor)] (Point<int> mouse)
    {
        showDrop (Edge::none);
        if (isOver (Edge::bottom, mouse) && midiWindow != nullptr)
            dockIt();
    };
    if (session->preference ("midiPlace") == "window")      floatMidiEditor (false);
    else                                                    dockMidiEditor();
    tellMidiEditor();
}

void Workspace::closeMidiEditor()
{
    midiWindow.reset();
    midiEditor.reset();
    tellMidiEditor();
    resized();
    refresh();
}

/** Together it is open for all or for nobody, like the mixer. */
void Workspace::tellMidiEditor()
{
    session->place.keys.open = midiEditor != nullptr;
    if (! followingMixer)
        session->placeChanged();
}

void Workspace::floatMidiEditor (bool byMouse)
{
    session->setPreference ("midiPlace", "window");
    const auto size = midiEditor->getBounds();
    removeChildComponent (midiEditor.get());
    midiEditor->setDocked (false);
    midiEditor->setSize (byMouse && size.getWidth() > 300 ? size.getWidth() : 1000, byMouse && size.getHeight() > 150 ? size.getHeight() : 560);
    midiWindow = std::make_unique<FloatWindow> (*session, "TORCH: MIDI", *midiEditor, "midiWindow", *this, Point<int> (720, 260));
    midiWindow->onClose = [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->midiEditor != nullptr) safe->closeMidiEditor(); };
    midiWindow->onKey = [this] (const KeyPress& k)
    {
        MessageManager::callAsync ([safe = SafePointer<Workspace> (this), k] { if (safe != nullptr) safe->keyPressed (k); });
        return true;
    };
    midiWindow->showPeople ([this] (const var& v) { return midiEditor != nullptr ? midiEditor->pointFor (v) : std::nullopt; },
                            [this] (Point<float> p) { return midiEditor != nullptr ? midiEditor->placeOf (p) : var(); });
    midiWindow->setVisible (true);
    resized();
    refresh();
}

void Workspace::dockMidiEditor()
{
    session->setPreference ("midiPlace", "docked");
    midiWindow.reset();
    midiEditor->setDocked (true);
    addAndMakeVisible (*midiEditor);
    resized();
    refresh();
}

bool Workspace::forNotes (MidiEditor::Do what)     { return midiEditor != nullptr && midiEditor->perform (what); }

void Workspace::quantise()
{
    if (! forNotes (MidiEditor::Do::quantise))
        session->quantiseClips (session->selectedClips);
}

//==============================================================================
Rectangle<int> Workspace::dropArea (Edge e) const
{
    auto r = getLocalBounds();
    return e == Edge::bottom ? r.removeFromBottom (90) : e == Edge::right ? r.withTrimmedTop (topHeight()).removeFromRight (90) : Rectangle<int>();
}

bool Workspace::isOver (Edge e, Point<int> p) const     { return (dropArea (e) + getScreenPosition()).contains (p); }

void Workspace::showDrop (Edge e)
{
    if (std::exchange (dropAt, e) != e)
        repaint();
}

int Workspace::topHeight() const        { return folded ? menuHeight : headerHeight + toolbarHeight; }

std::vector<Component*> Workspace::headerControls()
{
    return { &invite, &voiceButton, &chat, &toStart, &stopButton, &playButton, &recButton, &lineRec, &click, &follow, &tempo,
             &grid, &viewButton, &mix, &pencil, &shapes, &outside, &outsideDrawer, &lineButton, &lineDrawer, &chosen };
}

void Workspace::setFolded (bool on)
{
    folded = on;
    session->setPreference ("header", on ? "folded" : "open");
    resized();
    refresh();
    repaint();
}

void Workspace::showPlugin (const String& id)
{
    if (auto i = pluginWindows.find (id); i != pluginWindows.end())
        return i->second->toFront (true);
    if (session->mayNot())
        return;
    // the others may have it
    if (session->isTogether())
        session->client().sendWindow (id, true);
    if (session->engine().pluginFor (id) == nullptr)
    {
        missing.insert (id);
        return session->showMessage ("THIS COMPUTER DOES NOT HAVE THIS PLUGIN. ITS SETTINGS ARE KEPT");
    }
    openPluginWindow (id, false);
}

void Workspace::openPluginWindow (const String& id, bool quietly)
{
    auto w = std::make_unique<PluginWindow> (*session, id, *this, [safe = SafePointer<Workspace> (this), id]
    {
        if (safe == nullptr)
            return;
        safe->pluginWindows.erase (id);
        if (safe->session->isTogether())
            safe->session->client().sendWindow (id, false);
    });
    w->centreAroundComponent (this, w->getWidth(), w->getHeight());
    if (quietly && ! pluginWindows.empty())         // not exactly over the one before
        w->setTopLeftPosition (w->getPosition() + Point<int> (30, 30) * (int) pluginWindows.size());
    look::keepOnScreen (*w);
    if (quietly)    w->showQuietly();
    else            w->setVisible (true);
    pluginWindows[id] = std::move (w);
}

void Workspace::followWindows()
{
    auto& client = session->client();
    if (! session->isTogether() || client.getState() != Client::State::online || ! session->isLoaded())
        return;
    const auto open = client.openWindows();
    for (auto i = pluginWindows.begin(); i != pluginWindows.end();)
        i = open.count (i->first) == 0 ? pluginWindows.erase (i) : std::next (i);
    for (auto i = missing.begin(); i != missing.end();)
        i = open.count (*i) == 0 ? missing.erase (i) : std::next (i);
    for (auto& id : open)
    {
        auto* insert = session->doc().find (id);
        if (insert == nullptr || pluginWindows.count (id) != 0 || missing.count (id) != 0)
            continue;
        if (session->engine().pluginFor (id) != nullptr)
            return openPluginWindow (id, true);     // one at a time: some take long
        // it may still be loading
        const auto now = Time::getMillisecondCounter();
        if (lastMissing == 0)
            lastMissing = now;
        if (now - lastMissing < 4000)
            return;
        lastMissing = 0;
        missing.insert (id);
        return session->showMessage ("THE OTHERS HAVE OPENED " + effectName (insert->str ("effect")).toUpperCase() + ". THIS COMPUTER DOES NOT HAVE IT", 6000);
    }
    lastMissing = 0;
}

//==============================================================================
/** In the tracks and the mixer what lies under the mouse, elsewhere the place in the window. */
var Workspace::placeOf (Point<float> p)
{
    if (timeline.getBounds().toFloat().contains (p))
        return timeline.placeOf (p - timeline.getPosition().toFloat());
    if (mixer != nullptr && mixer->isDocked() && mixer->getBounds().toFloat().contains (p))
        return mixer->placeOf (p - mixer->getPosition().toFloat());
    if (midiEditor != nullptr && midiWindow == nullptr && midiEditor->getBounds().toFloat().contains (p))
        return midiEditor->placeOf (p - midiEditor->getPosition().toFloat());
    if (chatPanel != nullptr && chatWindow == nullptr && chatPanel->isEnabled() && chatPanel->getBounds().toFloat().contains (p))
        return chatPanel->placeOf (p - chatPanel->getPosition().toFloat());
    // over a button of the header: over the same one, however wide the window is there
    auto where = message ("p", { { "in", "win" }, { "x", p.x / (float) getWidth() }, { "y", p.y / (float) getHeight() } });
    const auto controls = headerControls();
    for (int i = 0; i < (int) controls.size(); ++i)
        if (const auto b = controls[(size_t) i]->getBounds().toFloat(); controls[(size_t) i]->isVisible() && b.contains (p))
        {
            where.getDynamicObject()->setProperty ("on", i);
            where.getDynamicObject()->setProperty ("dx", (p.x - b.getX()) / b.getWidth());
            where.getDynamicObject()->setProperty ("dy", (p.y - b.getY()) / b.getHeight());
        }
    return where;
}

std::optional<Point<float>> Workspace::pointFor (const var& v)
{
    const auto in = v["in"].toString();
    const auto moved = [] (std::optional<Point<float>> at, const Component& by) { return at ? std::optional (*at + by.getPosition().toFloat()) : at; };
    const Point<float> part (jlimit (0.0f, 1.0f, (float) (double) v["x"]), jlimit (0.0f, 1.0f, (float) (double) v["y"]));
    if (in == "chat")
        return chatPanel != nullptr && chatWindow == nullptr && chatPanel->isEnabled() ? moved (chatPanel->pointFor (v), *chatPanel) : std::nullopt;
    if (in == "win" && v.hasProperty ("on"))
        if (const auto controls = headerControls(); isPositiveAndBelow ((int) v["on"], (int) controls.size()))
            if (auto* c = controls[(size_t) (int) v["on"]]; c->isVisible() && c->getWidth() > 0)
                return c->getBounds().toFloat().getRelativePoint (jlimit (0.0f, 1.0f, (float) (double) v["dx"]), jlimit (0.0f, 1.0f, (float) (double) v["dy"]));
    if (in == "win")
        return part * Point<float> ((float) getWidth(), (float) getHeight());
    if (in == "keys")
        return midiEditor != nullptr && midiWindow == nullptr ? moved (midiEditor->pointFor (v), *midiEditor) : std::nullopt;
    if (in == "mix")
        return mixer != nullptr && mixer->isDocked() ? moved (mixer->pointFor (v), *mixer) : std::nullopt;
    return moved (timeline.pointFor (v), timeline);
}

PopupMenu Workspace::offerMenu()
{
    PopupMenu m;
    if (session->isOffering())
        m.addItem ("Waiting for the answers to your view...", false, false, nullptr);
    else
        m.addItem ("OFFER MY VIEW", ! session->isTogether() && ! session->isObserver(), false, [this] { session->offerMyView(); });
    m.addSeparator();
    m.addItem (session->isTogether() ? "From SOLO VIEW: those in FULL COOP are asked to take the view that you have there"
                                     : "Those in FULL COOP are asked to take your view. Who does not want it goes to SOLO VIEW", false, false, nullptr);
    return m;
}

Workspace::OfferCard::OfferCard (Workspace& w) : owner (w)
{
    addAndMakeVisible (take);
    addAndMakeVisible (leave);
    take.onClick = [this] { owner.session->answerOffer (true); };
    leave.onClick = [this] { owner.session->answerOffer (false); };
}

void Workspace::OfferCard::follow()
{
    const auto& o = owner.session->offer();
    if (isVisible() != o.has_value())
    {
        setVisible (o.has_value());
        if (o)
        {
            toFront (false);
            startTimerHz (4);
        }
        else
            stopTimer();
    }
    if (! o)
        return;
    take.setVisible (! o->taken);
    leave.setVisible (! o->taken);
    repaint();
}

void Workspace::OfferCard::resized()
{
    auto r = getLocalBounds().reduced (10);
    auto row = r.removeFromBottom (24);
    take.setBounds (row.removeFromLeft ((row.getWidth() - 6) / 2));
    row.removeFromLeft (6);
    leave.setBounds (row);
}

void Workspace::OfferCard::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (look::panel);
    g.fillRoundedRectangle (r, look::corner);
    g.setColour (look::lit);
    g.drawRoundedRectangle (r, look::corner, 1.2f);
    const auto& o = owner.session->offer();
    if (! o)
        return;
    auto text = getLocalBounds().reduced (10, 8);
    g.setFont (look::font (12));
    g.setColour (look::text);
    g.drawFittedText (o->name.toUpperCase() + " OFFERS THEIR VIEW", text.removeFromTop (18), Justification::centredLeft, 1);
    g.setFont (look::font (11));
    g.setColour (look::dim);
    const int left = jmax (0, (int) std::ceil ((o->until - monotonicMs()) / 1000));
    g.drawText (o->taken ? String ("Accepted. Waiting for the others") : "No answer in " + String (left) + " s: SOLO VIEW", text.removeFromTop (16), Justification::centredLeft);
}

PopupMenu Workspace::aloneMenu()
{
    PopupMenu m;
    m.addSectionHeader ("SHARED IN SOLO VIEW");
    for (auto& [key, text] : { std::pair ("Transport", "Transport"), std::pair ("View", "View") })
        m.addItem (text, true, session->aloneShares (key), [this, k = String (key)] { session->setAloneShares (k, ! session->aloneShares (k)); });
    m.addSeparator();
    m.addItem ("The place in the song and plugin windows are always your own", false, false, nullptr);
    return m;
}

/** How somebody's connection is. The host also decides here who only listens and watches. */
void Workspace::mouseUp (const MouseEvent& e)
{
    for (auto& c : chips)
        if (c.area.contains (e.getPosition()))
        {
            const auto* person = session->client().personCalled (c.id);
            PopupMenu m;
            m.addSectionHeader ((person != nullptr ? person->name : session->client().userName()).toUpperCase());
            for (auto& line : about (c.id))
                m.addItem (line, false, false, nullptr);
            if (person != nullptr && session->client().amHost())
            {
                m.addSeparator();
                m.addItem ("Observer", true, person->observer,
                           [this, id = c.id, on = ! person->observer] { session->client().setObserver (id, on); });
            }
            return m.showMenuAsync (PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (c.area)));
        }
}

String Workspace::getTooltip()
{
    const auto at = getMouseXYRelative();
    for (auto& c : chips)
        if (c.area.contains (at))
            return about (c.id).joinIntoString ("\n");
    return {};
}

/** What the name of a person says when the mouse is over it. */
StringArray Workspace::about (int person) const
{
    auto lines = session->healthOf (person).lines();
    const auto* p = session->client().personCalled (person);
    if (p != nullptr ? p->host : person == 0 && session->client().amHost())
        lines.insert (0, "Host");
    return lines;
}

void Workspace::showAudioSettings()
{
    audioWindow = std::make_unique<ToolWindow> ("TORCH: Audio devices", new AudioSettings (*session, look::roomFor (*this)), false,
                                                [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->audioWindow.reset(); });
    audioWindow->centreAroundComponent (this, audioWindow->getWidth(), audioWindow->getHeight());
    look::keepOnScreen (*audioWindow);
    audioWindow->setVisible (true);
}

void Workspace::showMidiSettings()
{
    midiDevicesWindow = std::make_unique<ToolWindow> ("TORCH: MIDI devices", new MidiPage (*session, look::roomFor (*this)), false,
                                               [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->midiDevicesWindow.reset(); });
    midiDevicesWindow->centreAroundComponent (this, midiDevicesWindow->getWidth(), midiDevicesWindow->getHeight());
    look::keepOnScreen (*midiDevicesWindow);
    midiDevicesWindow->setVisible (true);
}

void Workspace::showTouchDesigner()
{
    auto& window = touchDesignerWindow;
    window = std::make_unique<ToolWindow> ("TORCH: TouchDesigner", new ShowPage (*session), false,
                                           [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->touchDesignerWindow.reset(); });
    window->centreAroundComponent (this, window->getWidth(), window->getHeight());
    look::keepOnScreen (*window);
    window->setVisible (true);
}

void Workspace::showPlugins()
{
    if (pluginsWindow != nullptr)
        return pluginsWindow->toFront (true);
    pluginsWindow = std::make_unique<ToolWindow> ("TORCH: Plugin manager", new PluginPage (*session), true,
                                                  [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->pluginsWindow.reset(); });
    pluginsWindow->setResizeLimits (PluginPage::smallest.x, PluginPage::smallest.y, 3000, 3000);
    pluginsWindow->centreAroundComponent (this, pluginsWindow->getWidth(), pluginsWindow->getHeight());
    look::keepOnScreen (*pluginsWindow);
    pluginsWindow->setVisible (true);
}

void Workspace::showPads (const String& rack)
{
    if (padsWindow != nullptr)
        if (auto* shown = dynamic_cast<PadRack*> (padsWindow->getContentComponent()); shown != nullptr && shown->getRack() == rack)
            return padsWindow->toFront (true);
    const auto place = padsWindow != nullptr ? padsWindow->getWindowStateAsString() : session->preference ("padsWindow");
    auto window = std::make_unique<ToolWindow> ("TORCH: Rack", new PadRack (*session, rack), true,
                                                [safe = SafePointer<Workspace> (this)]
                                                {
                                                    if (safe == nullptr || safe->padsWindow == nullptr)
                                                        return;
                                                    safe->session->setPreference ("padsWindow", safe->padsWindow->getWindowStateAsString());
                                                    safe->padsWindow.reset();
                                                });
    window->setResizeLimits (PadRack::smallest.x, PadRack::smallest.y, 4000, 3000);
    // the shortcuts work here as well
    window->onKey = [this] (const KeyPress& k)
    {
        MessageManager::callAsync ([safe = SafePointer<Workspace> (this), k] { if (safe != nullptr) safe->keyPressed (k); });
        return true;
    };
    padsWindow = std::move (window);
    if (place.isEmpty() || ! padsWindow->restoreWindowStateFromString (place))
        padsWindow->centreAroundComponent (this, padsWindow->getWidth(), padsWindow->getHeight());
    look::keepOnScreen (*padsWindow);
    padsWindow->setVisible (true);
    padsWindow->getContentComponent()->grabKeyboardFocus();
}

void Workspace::showConnectionCheck()
{
    checkWindow = std::make_unique<ToolWindow> ("TORCH: Connection check", new CheckPage (*session), false,
                                               [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->checkWindow.reset(); });
    checkWindow->centreAroundComponent (this, checkWindow->getWidth(), checkWindow->getHeight());
    look::keepOnScreen (*checkWindow);
    checkWindow->setVisible (true);
}

void Workspace::chooseFiles()
{
    chooser = std::make_unique<FileChooser> ("Import audio, MIDI or a project of Pro Tools, Studio One, Ableton Live, FL Studio or Reaper, or a DAWproject of Cubase", File::getSpecialLocation (File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.aifc;*.flac;*.ogg;*.mp3;*.mid;*.midi;*.rpp;*.als;*.song;*.ptx;*.flp;*.zip;*.dawproject;*.adg;*.neurorack");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems, [this] (const FileChooser& c)
    {
        const auto files = c.getResults();
        if (files.isEmpty())
            return;
        session->importFiles (files, session->selectedTrack, session->snap (session->getBeat()));
    });
}

void Workspace::chooseTorchProject()
{
    if (session->mayNot() || takeOverPanel != nullptr)
        return;
    chooser = std::make_unique<FileChooser> ("Take tracks over from another TORCH project", session->folder().root().getParentDirectory(), String ("*") + ProjectFolder::extension);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c)
    {
        if (c.getResult() == File())
            return;
        auto from = std::make_shared<StoredProject>();
        if (const auto r = StoredProject::read (c.getResult(), *from); r.failed())
            return session->showMessage (r.getErrorMessage().toUpperCase());
        takeOverFrom (from);
    });
}

void Workspace::takeOverFrom (std::shared_ptr<StoredProject> from)
{
    if (session->mayNot() || takeOverPanel != nullptr || from == nullptr)
        return;
    if (from->doc.tracks().empty())
        return session->showMessage ("THERE ARE NO TRACKS IN THIS PROJECT");
    takeOverPanel = std::make_unique<TakeOverPanel> (*session, from, [safe = SafePointer<Workspace> (this)]
    {
        if (safe == nullptr)
            return;
        safe->takeOverPanel.reset();
        safe->grabKeyboardFocus();
    });
    addAndMakeVisible (*takeOverPanel);
    takeOverPanel->setBounds (getLocalBounds());
    takeOverPanel->grabKeyboardFocus();
}

/** Another project instead of this one, which is saved all the time anyway. */
PopupMenu Workspace::hostMenu()
{
    PopupMenu m;
    for (auto& o : session->client().getOthers())
        m.addItem (o.name, ! o.weak, false, [this, id = o.id, name = o.name]
        {
            AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, name + " becomes the host",
                                          "Everybody connects to " + name + " now, which takes some seconds. The project is the same on every computer already. You stay in the session and may leave it later without ending it.",
                                          "Hand over", "Cancel", this, ModalCallbackFunction::create ([s = session, id] (int r) { if (r == 1) s->handOver (id); }));
        });
    return m;
}

void Workspace::openOther (const File& file)
{
    if (session->isHosting() && file.getParentDirectory() == session->folder().root())
        return session->showMessage ("THIS PROJECT IS OPEN ALREADY");
    const auto go = [safe = SafePointer<Workspace> (this), file]
    {
        MessageManager::callAsync ([safe, file] { if (safe != nullptr && safe->onOpenOther) safe->onOpenOther (file); });
    };
    StringArray others;
    for (auto& o : session->client().getOthers())
        others.add (o.name);
    const auto unsent = session->client().getNumUnsent();
    if (others.isEmpty() && unsent == 0)
        return go();
    if (unsent == 0)
    {
        const auto fate = session->isHosting() ? "New session: everybody moves there with you. " : String ("New session: you leave this one, and it goes on without you. ");
        AlertWindow::showYesNoCancelBox (MessageBoxIconType::NoIcon, "Open " + file.getFileNameWithoutExtension() + "?",
                                                "You are in a session with " + others.joinIntoString (", ") + ".\n\n" + fate + "Add to this one: its tracks come into this project, for everybody. The tempo stays, and Undo takes them out again.",
                                                "New session", "Add to this one", "Cancel", this, ModalCallbackFunction::create ([go, file, s = session] (int r)
        {
            if (r == 1)         go();
            else if (r == 2)    s->addProject (file);
        }));
        return;
    }
    const auto what = unsent > 0 ? "You are offline, and " + String (unsent) + " of your edits have not reached the host. They are lost if you leave now."
                    : session->isHosting() ? "The project is open on this computer, so it closes for " + others.joinIntoString (", ") + " too. TORCH there then joins the one that you open."
                                           : String ("You leave the session with ") + others.joinIntoString (", ") + ". It goes on without you.";
    AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, "Open " + file.getFileNameWithoutExtension() + "?", what, "Open it", "Stay here", this,
                                  ModalCallbackFunction::create ([go] (int r) { if (r == 1) go(); }));
}

void Workspace::saveCopy()
{
    const auto root = session->folder().root();
    chooser = std::make_unique<FileChooser> ("Name of the copy. It gets a folder of its own, with all files", root.getSiblingFile (root.getFileName() + " copy"));
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c)
    {
        if (c.getResult() != File())
            session->saveCopy (c.getResult());
    });
}

void Workspace::showRender()
{
    if (renderPanel != nullptr)
        return;
    renderPanel = std::make_unique<RenderPanel> (*session, [safe = SafePointer<Workspace> (this)]
    {
        if (safe == nullptr)
            return;
        safe->renderPanel.reset();
        safe->grabKeyboardFocus();
    });
    addAndMakeVisible (*renderPanel);
    renderPanel->setBounds (getLocalBounds());
    renderPanel->grabKeyboardFocus();
}

void Workspace::exportAaf()
{
    const auto title = session->projectTitle();
    const auto folder = session->folder().renders();
    folder.createDirectory();
    const auto file = folder.getNonexistentChildFile (File::createLegalFileName (title.isNotEmpty() ? title : String ("Song")), ".aaf", false);
    chooser = std::make_unique<FileChooser> ("Export AAF", file, "*.aaf");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::warnAboutOverwriting, [this] (const FileChooser& c)
    {
        if (c.getResult() == File())
            return;
        session->exportAaf (c.getResult());
    });
}

void Workspace::toggleClickPanel()
{
    auto& animator = Desktop::getInstance().getAnimator();
    if (clickPanel != nullptr && clickPanel->isEnabled())
    {
        // slides back in, and goes away when it is there. The tracks follow it
        clickPanel->setEnabled (false);
        animator.animateComponent (clickPanel.get(), clickPanel->getBounds().withHeight (0), 1.0f, 140, false, 1, 0);
        Timer::callAfterDelay (170, [safe = SafePointer<Workspace> (this)]
        {
            if (safe == nullptr || safe->clickPanel == nullptr || safe->clickPanel->isEnabled())
                return;
            safe->timeline.setTopPanel (nullptr);
            safe->clickPanel.reset();
        });
        return;
    }
    timeline.setTopPanel (nullptr);
    clickPanel = std::make_unique<ClickPanel> (*session);
    clickPanel->setSize (timeline.panelWidth(), 0);
    timeline.setTopPanel (clickPanel.get());
    animator.animateComponent (clickPanel.get(), clickPanel->getBounds().withHeight (clickPanel->heightFor (timeline.panelWidth())), 1.0f, 160, false, 1, 0);
}

void Workspace::openChat()
{
    chatPanel = std::make_unique<ChatPanel> (*session, *videos, [this] { showAudioSettings(); }, [this] { toggleChat(); });
    chatPanel->onDock = [this] { MessageManager::callAsync ([safe = SafePointer<Workspace> (this)]
    {
        if (safe == nullptr || safe->chatPanel == nullptr)
            return;
        if (safe->chatWindow == nullptr)    safe->floatChat (false);
        else                                safe->dockChat();
    }); };
    chatPanel->onCarry = [this] (const File& file, Point<int> mouse, bool drop) { carry (file, mouse, drop); };
    chatPanel->grip.onPull = [this] (Point<int> mouse, Point<int> grip)
    {
        if (chatWindow == nullptr)
            floatChat (true);
        chatWindow->hang (mouse, grip);
        showDrop (isOver (Edge::right, mouse) ? Edge::right : Edge::none);
    };
    chatPanel->grip.onDrop = [this] (Point<int> mouse)
    {
        showDrop (Edge::none);
        if (isOver (Edge::right, mouse))
            MessageManager::callAsync ([safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->chatWindow != nullptr) safe->dockChat(); });
    };
    session->setChatOpen (true);
}

/** Sound from the chat, on its way to a track. The tracks show it as if it came from another program. */
void Workspace::carry (const File& file, Point<int> mouse, bool drop)
{
    const StringArray files { file.getFullPathName() };
    const bool overChat = chatPanel != nullptr && chatPanel->getScreenBounds().contains (mouse);
    const auto at = timeline.getLocalPoint (nullptr, mouse);
    const bool over = ! overChat && timeline.getLocalBounds().contains (at) && timeline.isInterestedInFileDrag (files);
    if (over && drop)
        timeline.filesDropped (files, at.x, at.y);
    else if (over && carrying)
        timeline.fileDragMove (files, at.x, at.y);
    else if (over)
        timeline.fileDragEnter (files, at.x, at.y);
    else if (carrying)
        timeline.fileDragExit (files);
    carrying = over && ! drop;
}

/** Into a window of its own. By the mouse: it hangs on it now. */
void Workspace::floatChat (bool byMouse)
{
    session->setPreference ("chatPlace", "window");
    const auto size = chatPanel->getBounds();
    removeChildComponent (chatPanel.get());
    chatPanel->setDocked (false);
    chatPanel->setSize (jmax (ChatPanel::width, size.getWidth()), byMouse && size.getHeight() > 300 ? size.getHeight() : 620);
    chatWindow = std::make_unique<FloatWindow> (*session, "TORCH: Chat", *chatPanel, "chatWindow", *this, Point<int> (300, 320));
    chatWindow->onClose = [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->chatWindow != nullptr) safe->dockChat(); };
    chatWindow->onKey = [this] (const KeyPress& k)
    {
        MessageManager::callAsync ([safe = SafePointer<Workspace> (this), k] { if (safe != nullptr) safe->keyPressed (k); });
        return true;
    };
    chatWindow->showPeople ([this] (const var& v) { return chatPanel != nullptr ? chatPanel->pointFor (v) : std::nullopt; },
                            [this] (Point<float> p) { return chatPanel != nullptr ? chatPanel->placeOf (p) : var(); });
    chatWindow->setVisible (true);
    resized();
    refresh();
}

void Workspace::dockChat()
{
    session->setPreference ("chatPlace", "docked");
    chatWindow.reset();
    chatPanel->setDocked (true);
    addAndMakeVisible (*chatPanel);
    resized();
    refresh();
}

void Workspace::toggleChat()
{
    if (chatWindow != nullptr)
    {
        chatWindow.reset();
        chatPanel.reset();
        session->setChatOpen (false);
        return refresh();
    }
    auto& animator = Desktop::getInstance().getAnimator();
    const auto open = getLocalBounds().withTrimmedTop (topHeight()).removeFromRight (ChatPanel::width);
    if (chatPanel != nullptr && chatPanel->isEnabled())
    {
        chatPanel->setEnabled (false);
        session->setChatOpen (false);
        resized();
        animator.animateComponent (chatPanel.get(), open.withX (getWidth()), 1.0f, 150, false, 1, 0);
        Timer::callAfterDelay (170, [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->chatPanel != nullptr && ! safe->chatPanel->isEnabled()) safe->chatPanel.reset(); });
        return;
    }
    openChat();
    if (session->preference ("chatPlace") == "window")
    {
        floatChat (false);
        return chatPanel->focusText();
    }
    chatPanel->setBounds (open.withX (getWidth()));
    addAndMakeVisible (*chatPanel);
    animator.animateComponent (chatPanel.get(), open, 1.0f, 170, false, 1, 0);
    Timer::callAfterDelay (190, [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->chatPanel != nullptr) { safe->resized(); safe->chatPanel->focusText(); } });
}

/** Like the chat, on the other side. */
void Workspace::toggleViewPanel()
{
    auto& animator = Desktop::getInstance().getAnimator();
    const auto open = getLocalBounds().withTrimmedTop (topHeight()).removeFromLeft (viewPanelWidth);
    if (viewPanel != nullptr && viewPanel->isEnabled())
    {
        viewPanel->setEnabled (false);
        resized();
        refresh();
        animator.animateComponent (viewPanel.get(), open.withX (-viewPanelWidth), 1.0f, 150, false, 1, 0);
        Timer::callAfterDelay (170, [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->viewPanel != nullptr && ! safe->viewPanel->isEnabled()) safe->viewPanel.reset(); });
        return;
    }
    viewPanel = makeViewPanel (*session, [this] { toggleViewPanel(); });
    viewPanel->setBounds (open.withX (-viewPanelWidth));
    addAndMakeVisible (*viewPanel);
    refresh();
    animator.animateComponent (viewPanel.get(), open, 1.0f, 170, false, 1, 0);
    Timer::callAfterDelay (190, [safe = SafePointer<Workspace> (this)] { if (safe != nullptr && safe->viewPanel != nullptr) safe->resized(); });
}

void Workspace::showMedia()
{
    if (mediaWindow != nullptr)
        return mediaWindow->toFront (true);
    mediaWindow = std::make_unique<ToolWindow> ("TORCH: Media data", new MediaPanel (*session, [this] (const String& clip) { timeline.showClip (clip); }), true,
                                                [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->mediaWindow.reset(); });
    mediaWindow->centreAroundComponent (this, mediaWindow->getWidth(), mediaWindow->getHeight());
    look::keepOnScreen (*mediaWindow);
    mediaWindow->setVisible (true);
}

void Workspace::showShortcuts()
{
    if (keysWindow != nullptr)
        return keysWindow->toFront (true);
    keysWindow = std::make_unique<ToolWindow> ("TORCH: Keys and mouse", new KeysPage (commands), true,
                                               [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->keysWindow.reset(); });
    keysWindow->centreAroundComponent (this, keysWindow->getWidth(), keysWindow->getHeight());
    look::keepOnScreen (*keysWindow);
    keysWindow->setVisible (true);
}

void Workspace::showMatrix()
{
    matrixWindow = std::make_unique<ToolWindow> ("TORCH: Routing", new Matrix (*session), true,
                                                 [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->matrixWindow.reset(); });
    matrixWindow->centreAroundComponent (this, matrixWindow->getWidth(), matrixWindow->getHeight());
    look::keepOnScreen (*matrixWindow);
    matrixWindow->setVisible (true);
}

/** How it records, and while it counts, how many beats are left. */
void Workspace::showRecordSign()
{
    const auto unit = jmax (1.0, session->doc().project().num ("sigDen")) / 4;
    recButton.show ({ session->isMerging(), session->isQuickPunch(), session->countIn(), 0,
                      session->isCounting() ? jlimit (1, 99, (int) std::ceil (session->beatsToCount() * unit - 1.0e-6)) : 0,
                      session->isMultiRec() && session->recordsAt().isEmpty(), session->recordsAt() });
    const auto bars = session->countIn();
    const auto keys = commands.keysOf ("Record");
    recButton.setTooltip ("Record on the tracks whose own red button is lit. Blinks when ready, and play starts the recording. While playing, starts and ends it without stopping.\nNow: "
                          + (session->recordsAt().isNotEmpty() ? "ONLY AT " + session->recordsAt() + ", " : session->isMultiRec() ? String ("MULTI REC, for everybody's armed tracks, ") : String()) + recordModeText (*session, {})
                          + (bars > 0 ? ", COUNT-IN " + String (bars) + (bars == 1 ? " BAR" : " BARS") : String()) + ". Right-click: change it" + (keys.isNotEmpty() ? ".  Key: " + keys : String()));
}

/** The buttons say which keys do the same. */
void Workspace::showKeysInTips()
{
    const std::pair<TextButton*, const char*> all[] { { &toStart, "To the start" }, { &playButton, "Play and stop" }, { &stopButton, "Play and stop" }, { &loop, "Loop" },
        { &timeline.markerButton(), "Add a marker at the playhead" }, { &pencil, "Pencil" }, { &map, "MIDI mapping" }, { &mix, "Mixer" }, { &chat, "Chat" } };
    for (auto& [button, command] : all)
    {
        const auto plain = button->getTooltip().upToFirstOccurrenceOf (".  Key", false, false);
        const auto names = commands.keysOf (command);
        button->setTooltip (names.isEmpty() ? plain : plain + ".  Key: " + names);
    }
}

/** The markers, with their numbers. */
void Workspace::addMarkersTo (PopupMenu& m)
{
    auto& s = *session;
    const auto bar = edits::barLength (s.doc());
    int number = 0;
    for (auto* e : s.markers())
    {
        PopupMenu::Item i (Session::markerLabel (*e, ++number));
        i.itemID = 1;
        i.colour = look::track ((int) e->num ("colour"));
        i.shortcutKeyDescription = "bar " + String ((int) std::floor (e->num ("start") / bar + 1.0e-6) + 1);
        i.action = [&s, at = e->num ("start")] { s.locate (at); };
        m.addItem (i);
    }
    if (number == 0)
        m.addItem ("No markers yet", false, false, nullptr);
}

/** Forwards to the next bar line, or back to the one before. */
void Workspace::goByBar (int direction)
{
    const auto bar = edits::barLength (session->doc()), now = session->getBeat() / bar;
    // while playing, the line just passed is not what is meant
    const auto margin = session->isPlaying() ? 0.25 : 1.0e-4;
    session->locate (bar * jmax (0.0, direction > 0 ? std::floor (now + 1.0e-4) + 1 : std::ceil (now - margin) - 1));
}

/** The same list as in the start window. A project of a colleague is the copy on this computer. */
PopupMenu Workspace::recentMenu()
{
    PopupMenu m;
    for (auto& r : session->recentProjects())
    {
        const bool open = (session->isHosting() ? session->folder().root() : File()) == r.file.getParentDirectory(), here = r.file.existsAsFile();
        m.addItem (r.title + (r.invite.isNotEmpty() ? "  (your copy)" : "") + (here ? "" : "  (not there now)"), here && ! open, open, [this, file = r.file] { openOther (file); });
    }
    if (m.getNumItems() == 0)
        m.addItem ("There are none yet", false, false, nullptr);
    return m;
}

PopupMenu Workspace::lineRecMenu()
{
    PopupMenu m;
    m.addSectionHeader ("HOW AUTOMATION RECORDS");
    m.addItem ("Overdub: only while the control is held", true, ! session->isAutomationMerging(), [this] { session->setAutomationMerging (false); });
    m.addItem ("Merge: from the first movement until the song stops", true, session->isAutomationMerging(), [this] { session->setAutomationMerging (true); });
    m.addItem ("QuickPunch: in and out while it plays", true, session->isAutomationPunch(), [this] { session->setAutomationPunch (! session->isAutomationPunch()); });
    m.addSeparator();
    m.addItem ("AUTO FOLLOWS REC", true, session->doesAutoFollow(), [this] { session->setAutoFollows (! session->doesAutoFollow()); });
    return m;
}

PopupMenu Workspace::autosaveMenu()
{
    PopupMenu m;
    const auto all = session->autosaves();
    for (auto& [time, file] : all)
        m.addItem (Session::autosaveName (time), [s = session, time = time, file = file] { s->goBackTo (time, file); });
    if (all.empty())
        m.addItem ("There is none yet", false, false, nullptr);
    return m;
}

/** Everything is there up to the last edit, because each one is written down at once. But perhaps one of them was the trouble. */
void Workspace::tellCutOff()
{
    const auto when = *std::exchange (session->wasCutOff, std::nullopt);
    auto text = String ("TORCH was not closed properly the last time. Nothing is lost: the project is as it was after the last edit");
    if (when != Time())
        text << ", " << Session::autosaveName (when);
    text << ".\n\nIf the project itself is the trouble, go back to an autosave.";
    AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, "The project was still open", text, "Go on", "Autosaves...", this,
        ModalCallbackFunction::create ([safe = SafePointer<Workspace> (this)] (int goesOn)
        {
            if (safe != nullptr && goesOn == 0)
                safe->autosaveMenu().showMenuAsync (PopupMenu::Options().withTargetComponent (safe->menuBar));
        }));
}

void Workspace::makeCommands()
{
    auto& s = *session;
    const Commands::Item line {};
    using Test = std::function<bool()>;
    // the keys are those of Pro Tools wherever both have the same command
    const auto item = [] (const char* name, std::function<void()> run, const char* standard = "", Test ticked = {}, Test enabled = {})
    {
        Commands::Item i;
        i.name = name;
        i.run = std::move (run);
        i.standard = keys::readAll (standard);
        i.ticked = std::move (ticked);
        i.enabled = std::move (enabled);
        return i;
    };
    const auto hidden = [&item] (const char* name, std::function<void()> run, const char* standard)
    {
        auto i = item (name, std::move (run), standard);
        i.onlyKeys = true;
        return i;
    };
    const auto sub = [] (const char* name, std::function<PopupMenu()> menu, Test enabled = {})
    {
        Commands::Item i;
        i.name = name;
        i.menu = std::move (menu);
        i.enabled = std::move (enabled);
        return i;
    };
    const auto whenThere = [&item] (const char* name, std::function<void()> run, Test there)
    {
        auto i = item (name, std::move (run), "");
        i.there = std::move (there);
        return i;
    };
    const auto chosen = [&s] { return s.selectedTrack.isEmpty() ? std::vector<String>() : s.meant (s.selectedTrack); };
    const auto anyTrack = [&s] { auto* t = s.doc().find (s.selectedTrack); return t != nullptr && t->id != Document::masterId; };
    const auto anyClip = [this, &s] { return s.hasSelection() || midiEditor != nullptr; };
    const auto toggle = [&s] (bool ViewState::* flag) { return [&s, flag] { s.view.*flag = ! (s.view.*flag); s.viewChanged(); }; };
    const auto isOn = [&s] (bool ViewState::* flag) { return [&s, flag] { return s.view.*flag; }; };
    const auto taller = [&s] (double by) { return [&s, by] { s.view.waveZoom = jlimit (1.0, 64.0, s.view.waveZoom * by); s.viewChanged(); }; };

    commands.menus.push_back ({ "PROJECT", {
        sub ("Recent projects", [this] { return recentMenu(); }),
        item ("Import audio or project...", [this] { chooseFiles(); }, "Ctrl+Shift+I"),
        item ("Import from TORCH project...", [this] { chooseTorchProject(); }, "Alt+Shift+I"),
        whenThere ("Import data from your project version", [this, &s] { takeOverFrom (s.ownVersion()); }, [&s] { return s.hasOwnVersion(); }),
        item ("Render...", [this] { showRender(); }, "Ctrl+Alt+B"),
        item ("Export AAF...", [this] { exportAaf(); }, "Ctrl+Shift+E"),
        line,
        item ("Save a copy with all files...", [this] { saveCopy(); }, {}, {}, [&s] { return s.folder().isOpen(); }),
        item ("Show the project folder", [&s] { s.folder().root().revealToUser(); }, {}, {}, [&s] { return s.folder().isOpen(); }),
        sub ("Autosave", [&s]
        {
            PopupMenu m;
            for (int minutes : { 1, 2, 5, 10, 20, 30 })
                m.addItem (minutes == 1 ? String ("Every minute") : "Every " + String (minutes) + " minutes", true, s.autosaveMinutes() == minutes, [&s, minutes] { s.setAutosaveMinutes (minutes); });
            return m;
        }, [&s] { return s.isHosting(); }),
        sub ("Go back to an autosave", [this] { return autosaveMenu(); }, [&s] { return s.isHosting(); }),
        item ("Compress audio (FLAC)", [&s] { s.compressAudio(); }),
        line,
        sub ("Invite a colleague", [this] { return inviteMenu(); }, [&s] { return s.isHosting(); }),
        item ("Close project", [this] { if (onLeave) MessageManager::callAsync (onLeave); }, "Ctrl+Shift+W") } });

    commands.menus.push_back ({ "EDIT", {
        item ("Undo", [&s] { s.undo(); }, "Ctrl+Z | Z"),
        item ("Redo", [&s] { s.redo(); }, "Ctrl+Shift+Z | Shift+Z"),
        line,
        item ("Cut", [this, &s] { if (! forNotes (MidiEditor::Do::cut)) s.cutSelection(); }, "Ctrl+X | X", {}, anyClip),
        item ("Copy", [this, &s] { if (! forNotes (MidiEditor::Do::copy)) s.copySelection(); }, "Ctrl+C | C", {}, anyClip),
        item ("Paste", [this, &s] { if (! forNotes (MidiEditor::Do::paste)) s.paste(); }, "Ctrl+V | V"),
        item ("Duplicate", [this, &s] { if (! forNotes (MidiEditor::Do::duplicate)) s.duplicateSelection(); }, "Ctrl+D", {}, anyClip),
        item ("Repeat...", [&s]
        {
            askForName ("Repeat how many times?", "4", [&s] (String text) { if (const auto n = text.getIntValue(); n > 0) s.duplicateSelection (jmin (n, 200)); });
        }, "Alt+R", {}, anyClip),
        item ("Delete", [this]
        {
            if (session->doc().find (session->selectedInsert) != nullptr)
            {
                const auto id = std::exchange (session->selectedInsert, String());
                return session->perform ({ Change::del (id) });
            }
            if (! forNotes (MidiEditor::Do::remove))
                session->deleteSelection();
        }, "Del | Backspace | Ctrl+B"),
        line,
        item ("Select all clips", [this, &s] { if (! forNotes (MidiEditor::Do::selectAll)) s.selectAll(); }, "Ctrl+A"),
        hidden ("Selection to the track above", [&s] { s.moveSelectionToTrack (-1); }, "P"),
        hidden ("Selection to the track below", [&s] { s.moveSelectionToTrack (1); }, ";"),
        hidden ("To the next clip edge", [&s] { s.goToEdge (1); }, "Tab | '"),
        hidden ("To the clip edge before", [&s] { s.goToEdge (-1); }, "Ctrl+Tab | L") } });

    commands.menus.push_back ({ "TRACK", {
        item ("New audio track", [&s] { tracks::add (s, "audio"); }, "Ctrl+Shift+N"),
        item ("New MIDI track", [&s] { tracks::add (s, "midi"); }, "Ctrl+Shift+T"),
        item ("New Rack track", [&s] { tracks::add (s, "pads"); }),
        item ("New aux track", [&s] { tracks::add (s, "aux"); }),
        item ("Several new tracks...", [&s] { tracks::askForSeveral (s); }),
        item ("New remote track", [&s] { s.addRemote(); }),
        item ("New folder", [&s, chosen, anyTrack] { tracks::putInFolder (s, anyTrack() ? chosen() : std::vector<String>()); }, "Ctrl+Alt+Shift+N"),
        line,
        item ("Duplicate the selected tracks", [&s, chosen] { tracks::duplicate (s, chosen()); }, "Alt+Shift+D", {}, anyTrack),
        item ("VCA Group from the selected tracks", [&s, chosen] { tracks::group (s, chosen()); }, "Ctrl+G", {}, [&s] { return s.selectedTracks.size() > 1; }),
        item ("Rename the track...", [&s] { tracks::rename (s, s.selectedTrack); }, "", {}, anyTrack),
        sub ("Colour", [&s, chosen] { PopupMenu m; tracks::addColoursTo (m, s, chosen()); return m; }, anyTrack),
        item ("Freeze or unfreeze the selected tracks", [&s, chosen] { const auto all = chosen(); s.setFrozen (all, std::none_of (all.begin(), all.end(), [&s] (auto& id) { auto* t = s.doc().find (id); return t != nullptr && t->flag ("freeze"); })); }, "", {},
              [&s, chosen] { const auto all = chosen(); return std::any_of (all.begin(), all.end(), [&s] (auto& id) { return s.canBeFrozen (id); }); }),
        item ("Delete the selected tracks", [&s, chosen] { tracks::remove (s, chosen()); }, "", {}, anyTrack),
        hidden ("Mute", [&s, anyTrack] { if (anyTrack()) s.toggleMute (s.selectedTrack); }, "Shift+M"),
        hidden ("Solo", [&s, anyTrack] { if (anyTrack()) s.toggleSolo (s.selectedTrack); }, "Shift+S"),
        hidden ("Clear all solos", [&s] { while (! s.solo.empty()) s.toggleSolo (*s.solo.begin()); }, ""),
        hidden ("Ready to record", [&s, anyTrack] { if (anyTrack()) s.toggleArmed (s.selectedTrack); }, "Shift+R"),
        hidden ("Hear the input", [&s, anyTrack] { if (anyTrack()) s.toggleMonitored (s.selectedTrack); }, "Shift+I"),
        hidden ("Turn the phase over", [&s, anyTrack] { if (anyTrack()) s.togglePhase (s.selectedTrack); }, "") } });

    const auto anySound = [&s] { auto* c = s.doc().find (s.selectedClip); return c != nullptr && c->type == "audio"; };
    commands.menus.push_back ({ "CLIP", {
        item ("Split at the playhead or selection", [&s] { s.splitAtCursor(); }, "B | Ctrl+E"),
        item ("Heal a split", [&s] { s.healSelection(); }, "Ctrl+H", {}, anyClip),
        item ("Consolidate", [&s] { s.consolidateSelection(); }, "Alt+Shift+3", {}, anyClip),
        line,
        item ("Crossfade the selection", [&s] { s.fadeSelection(); }, "F | Ctrl+F"),
        item ("Remove fades", [&s, anySound] { if (anySound()) s.perform (edits::forPartners (s.doc(), { Change::set (s.selectedClip, { { "fadeIn", 0 }, { "fadeOut", 0 } }) })); }, "", {}, anySound),
        line,
        item ("Mute the clip", [&s, anyClip] { if (anyClip()) toggleClipMute (s, s.selectedClip); }, "Ctrl+Shift+M", [&s] { auto* c = s.doc().find (s.selectedClip); return c != nullptr && c->flag ("muted"); }, anyClip),
        sub ("Transpose", [&s] { return transposeMenu (s); }, [&s] { return canTranspose (s, s.selectedClip); }),
        sub ("Warp", [&s] { PopupMenu m; addWarpMenu (m, s, s.selectedClip); return m; }, anySound),
        item ("Cut the silence out...", [&s] { if (s.onSilence) s.onSilence(); }, "Ctrl+U", {}, anySound),
        item ("Clip EQ", [&s] { s.showClipEq (! s.clipEqShown); }, "", [&s] { return s.clipEqShown; }),
        item ("Clip gain to 0 dB", [&s, anySound] { if (anySound()) s.perform ({ Change::set (s.selectedClip, { { "gain", 0 } }) }); }, "", {}, anySound),
        hidden ("Transpose up", [this, &s] { if (! forNotes (MidiEditor::Do::up)) transpose (s, s.selectedClip, 1); }, "Alt+Shift+Up"),
        hidden ("Transpose down", [this, &s] { if (! forNotes (MidiEditor::Do::down)) transpose (s, s.selectedClip, -1); }, "Alt+Shift+Down"),
        hidden ("Trim the start to the playhead", [&s] { s.trimToCursor (false); }, "A | Alt+Shift+7"),
        hidden ("Trim the end to the playhead", [&s] { s.trimToCursor (true); }, "S | Alt+Shift+8"),
        hidden ("Fade in up to the playhead", [&s] { s.fadeToCursor (false); }, "D"),
        hidden ("Fade out from the playhead", [&s] { s.fadeToCursor (true); }, "G"),
        hidden ("Nudge back", [this, &s] { if (! forNotes (MidiEditor::Do::back)) s.nudge (-1, false); }, ", | Num -"),
        hidden ("Nudge forwards", [this, &s] { if (! forNotes (MidiEditor::Do::forwards)) s.nudge (1, false); }, ". | Num +"),
        hidden ("Nudge back by more", [&s] { s.nudge (-1, true); }, "M"),
        hidden ("Nudge forwards by more", [&s] { s.nudge (1, true); }, "/"),
        item ("Quantise to the grid", [this] { quantise(); }, "Ctrl+0", {}, anyClip) } });

    const auto parts = [&s] (std::vector<std::pair<const char*, bool ViewState::*>> all)
    {
        PopupMenu m;
        for (auto& [name, flag] : all)
            m.addItem (name, true, s.view.*flag, [&s, f = flag] { s.view.*f = ! (s.view.*f); s.viewChanged(); });
        return m;
    };
    commands.menus.push_back ({ "VIEW", {
        item ("Mixer", [this] { toggleMixer(); }, "Ctrl+=", [this] { return mixer != nullptr; }),
        item ("Media data", [this] { if (mediaWindow != nullptr) mediaWindow.reset(); else showMedia(); }, "Alt+;", [this] { return mediaWindow != nullptr; }),
        item ("Chat", [this] { toggleChat(); }, "Ctrl+Shift+= | Ctrl+J", [this] { return chatPanel != nullptr && chatPanel->isEnabled(); }),
        item ("MIDI editor", [this] { toggleMidiEditor(); }, "Shift+E", [this] { return midiEditor != nullptr; }),
        item ("Routing", [this] { if (matrixWindow != nullptr) matrixWindow.reset(); else showMatrix(); }, "Alt+Shift+R", [this] { return matrixWindow != nullptr; }),
        line,
        sub ("Beside the tracks", [parts] { return parts ({ { "Inserts", &ViewState::showInserts }, { "Sends", &ViewState::showSends }, { "Output", &ViewState::showOutput }, { "VCA Group", &ViewState::showGroup },
                                                             { "Volume and pan", &ViewState::showLevels }, { "Comments", &ViewState::showComments }, { "Phase button", &ViewState::showPhase }, { "Master track", &ViewState::showMaster } }); }),
        sub ("In the mixer", [parts] { return parts ({ { "Inserts", &ViewState::mixInserts }, { "Sends", &ViewState::mixSends }, { "Output", &ViewState::mixOutput }, { "VCA Group", &ViewState::mixGroup },
                                                        { "Phase button", &ViewState::mixPhase }, { "Delay in samples", &ViewState::mixDelay }, { "Peak level", &ViewState::mixPeak }, { "RMS level", &ViewState::mixRms }, { "Comments", &ViewState::mixComments } }); }),
        sub ("Track height", [&s]
        {
            PopupMenu m;
            const char* names[] { "Small", "Medium", "Large" };
            for (int i = 0; i < 3; ++i)
                m.addItem (names[i], true, s.view.trackSize == i, [&s, i] { s.view.setTrackSize (i); s.viewChanged(); });
            return m;
        }),
        item ("Show all tracks", [&s] { s.view.hiddenTracks.clear(); s.viewChanged(); }, "", {}, [&s] { return ! s.view.hiddenTracks.empty(); }),
        line,
        item ("Zoom to fit", [this] { timeline.zoomToFit(); }, "Alt+A"),
        item ("Zoom to the selection and back", [this] { timeline.toggleZoom(); }, "E | Alt+F"),
        hidden ("Inserts", toggle (&ViewState::showInserts), "Ctrl+1"),
        hidden ("Sends", toggle (&ViewState::showSends), "Ctrl+2"),
        hidden ("Output", toggle (&ViewState::showOutput), "Ctrl+3"),
        hidden ("VCA Group", toggle (&ViewState::showGroup), "Ctrl+9"),
        hidden ("Volume and pan", toggle (&ViewState::showLevels), "Ctrl+4"),
        hidden ("Comments", toggle (&ViewState::showComments), "Ctrl+5"),
        hidden ("Phase button", toggle (&ViewState::showPhase), "Ctrl+7"),
        hidden ("Master track in Edit", toggle (&ViewState::showMaster), "Ctrl+8"),
        hidden ("Ruler: bars", [&s] { s.view.toggle (ViewState::Unit::bars); s.viewChanged(); }, ""),
        hidden ("Timeline in minutes and seconds", [&s] { s.view.toggle (ViewState::Unit::time); s.viewChanged(); }, ""),
        hidden ("Ruler: samples", [&s] { s.view.toggle (ViewState::Unit::samples); s.viewChanged(); }, ""),
        hidden ("Zoom in", [this] { timeline.zoomBy (1.4); }, "T | Ctrl+] | Ctrl+Up"),
        hidden ("Zoom out", [this] { timeline.zoomBy (1 / 1.4); }, "R | Ctrl+[ | Ctrl+Down"),
        hidden ("Taller waves", taller (1.5), "Ctrl+Alt+] | Alt+Up"),
        hidden ("Lower waves", taller (1 / 1.5), "Ctrl+Alt+[ | Alt+Down"),
        hidden ("Talk to the AI", [this]
        {
            if (chatPanel == nullptr || ! chatPanel->isEnabled())
            {
                session->setPreference ("chatPage", "ai");
                toggleChat();
            }
            chatPanel->showAi (true);
            session->talkToAssistant();
        }, "F9") } });

    commands.menus.push_back ({ "SETTINGS", {
        item ("Audio devices...", [this] { showAudioSettings(); }),
        item ("MIDI devices...", [this] { showMidiSettings(); }),
        item ("OSC", [&s] { s.setOscOn (! s.isOscOn()); }, "", [&s] { return s.isOscOn(); }),
        item ("TouchDesigner...", [this] { showTouchDesigner(); }),
        item ("Connection check...", [this] { showConnectionCheck(); }),
        item ("Keys and mouse...", [this] { showShortcuts(); }, "F1 | Ctrl+Alt+K"),
        sub ("Who may use my sound card", [&s]
        {
            PopupMenu m;
            for (auto& name : s.allowedHere())
                m.addItem (name + ": no longer", [&s, name] { s.allowNoLonger (name); });
            return m;
        }, [&s] { return ! s.allowedHere().isEmpty(); }),
        sub ("Make somebody else the host", [this] { return hostMenu(); }, [&s] { return s.isHosting() && ! s.client().getOthers().empty(); }),
        item ("Show tooltips", [this]
        {
            tooltips.on = ! tooltips.on;
            session->setPreference ("tips", tooltips.on ? "" : "off");
            tooltips.hideTip();
        }, "", [this] { return tooltips.on; }),
        line,
        item ("MIDI mapping", [&s] { s.setMapping (! s.isMapping()); }, "Ctrl+M", [&s] { return s.isMapping(); }),
        item ("Forget all MIDI mappings", [&s] { s.unmapAll(); }, "", {}, [&s] { return s.controls().size() > 0; }),
        line,
        item ("Plugin manager...", [this] { showPlugins(); }),
        line,
        item ("About TORCH", [this]
        {
            aboutWindow = std::make_unique<ToolWindow> ("TORCH", new AboutPage (*session), false, [safe = SafePointer<Workspace> (this)] { if (safe != nullptr) safe->aboutWindow.reset(); });
            aboutWindow->centreAroundComponent (this, aboutWindow->getWidth(), aboutWindow->getHeight());
            aboutWindow->setVisible (true);
        }) } });

    // Everything here has its button on the screen. Not a menu: the page with the keys shows it, and the AI knows it.
    commands.menus.push_back ({ "TRANSPORT", {
        hidden ("Play and stop", [this] { playButton.triggerClick(); }, "Space | Num 0"),
        hidden ("Play at half speed", [&s] { s.playHalfSpeed(); }, "Shift+Space"),
        hidden ("Record", [&s] { s.toggleRecord(); }, "Ctrl+Space | F12 | Num 3"),
        hidden ("To the start", [&s] { s.locate (0); }, "Enter | Home"),
        hidden ("To the end", [&s] { s.goToEnd(); }, "Ctrl+Enter | End"),
        hidden ("Back by a bar", [this] { goByBar (-1); }, "Num 1"),
        hidden ("Forwards by a bar", [this] { goByBar (1); }, "Num 2"),
        hidden ("Loop", [&s] { s.toggleLoop(); }, "Ctrl+Shift+L | Num 4"),
        hidden ("QuickPunch", [&s] { s.toggleQuickPunch(); }, "Ctrl+Shift+P | Num 6"),
        hidden ("Add a marker at the playhead", [&s] { s.addMarker (s.getBeat()); }, "Num Enter | Shift+Enter"),
        hidden ("Go to the next marker", [&s] { s.goToMarker (1); }, "Ctrl+Right"),
        hidden ("Go to the marker before", [&s] { s.goToMarker (-1); }, "Ctrl+Left"),
        hidden ("Go to a marker by its number", [this] { typeMarker(); }, "Num . | Alt+M"),
        hidden ("Snap to the grid", [&s] { s.toggleGrid(); }, "F4 | Shift+F4"),
        hidden ("Finer grid", [&s] { s.stepGrid (1); }, "Ctrl+Alt+-"),
        hidden ("Coarser grid", [&s] { s.stepGrid (-1); }, "Ctrl+Alt+="),
        hidden ("Pencil", [&s] { s.togglePencil(); }, "F10 | Ctrl+6"),
        hidden ("Line goes back when it stops", [&s] { s.setReturning (! s.modes.returns); }, "N"),
        hidden ("Turn the page while playing", [&s] { s.setScrolling (s.modes.scroll == 1 ? 0 : 1); }, ""),
        hidden ("Follow the line while playing", [this] { centre.triggerClick(); }, ""),
        hidden ("Play only the selection", [&s] { s.setPlaysSelection (! s.playsSelection()); }, ""),
        hidden ("Pointer: a click while playing does not jump", [&s] { s.setPointer (! s.hasPointer()); }, "Alt+N"),
        hidden ("Click", [&s] { s.toggleClick(); }, "Num 7 | K"),
        hidden ("Click settings and tempo curve", [this] { toggleClickPanel(); }, "Shift+K"),
        hidden ("Play together with the others", [&s] { s.setTogether (! s.isTogether()); }, ""),
        hidden ("External sync over MIDI", [&s] { s.setMidiSync (! s.isMidiSync()); }, ""),
        hidden ("Ableton Link", [&s] { s.setLink (! s.engine().isLinkOn()); }, "") } });

    const auto note = [this] (const char* name, MidiEditor::Do what, const char* keys) { commands.notes.push_back ({ name, [this, what] { return forNotes (what); }, keys }); };
    note ("Cut", MidiEditor::Do::cut, "Ctrl+X | X");
    note ("Copy", MidiEditor::Do::copy, "Ctrl+C | C");
    note ("Paste", MidiEditor::Do::paste, "Ctrl+V | V");
    note ("Duplicate", MidiEditor::Do::duplicate, "Ctrl+D");
    note ("Delete", MidiEditor::Do::remove, "Del | Backspace | Ctrl+B");
    note ("Select all notes", MidiEditor::Do::selectAll, "Ctrl+A");
    note ("Quantise to the grid", MidiEditor::Do::quantise, "Ctrl+0");
    note ("Legato", MidiEditor::Do::legato, "");
    note ("Transpose up", MidiEditor::Do::up, "Up | Alt+Shift+Up");
    note ("Transpose down", MidiEditor::Do::down, "Down | Alt+Shift+Down");
    note ("An octave up", MidiEditor::Do::octaveUp, "Shift+Up");
    note ("An octave down", MidiEditor::Do::octaveDown, "Shift+Down");
    note ("Nudge back", MidiEditor::Do::back, "Left | , | Num -");
    note ("Nudge forwards", MidiEditor::Do::forwards, "Right | . | Num +");
    commands.notesInHand = [this] { return midiEditor != nullptr && midiEditor->isInHand(); };

    commands.learnKeys (s.preference ("keys"), s.preference ("noteKeys"));
    commands.noteKeys.onChange = [this] { session->setPreference ("noteKeys", commands.noteKeys.toText()); };
    commands.keymap.onChange = [this]
    {
        session->setPreference ("keys", commands.keymap.toText());
        commands.menuItemsChanged();
        showKeysInTips();
    };
    showKeysInTips();
}

/** After this the digits are the number of a marker, as in Pro Tools: Num . 1 2 Num . */
void Workspace::typeMarker()
{
    if (Time::getMillisecondCounter() - markerJumped < 1200)
        return;                         // the key that would have ended the number, which was already clear
    const auto count = (int) session->markers().size();
    if (count == 0)
        return session->showMessage ("NO MARKERS YET. " + commands.keysOf ("Add a marker at the playhead").toUpperCase() + " SETS ONE");
    markerNumber = "";
    typingMarker = true;
    session->showMessage ("MARKER NUMBER, 1 TO " + String (count));
}

/** True if the key was part of the number. */
bool Workspace::typeMarkerKey (const KeyPress& k)
{
    const auto code = k.getKeyCode();
    const int digit = code >= '0' && code <= '9' ? code - '0' : code >= KeyPress::numberPad0 && code <= KeyPress::numberPad0 + 9 ? code - KeyPress::numberPad0 : -1;
    const auto count = (int) session->markers().size();
    if (digit >= 0)
        markerNumber << digit;
    // as soon as no longer number is possible, there is nothing to wait for
    if (digit < 0 || markerNumber.getIntValue() * 10 > count || markerNumber.length() > 3)
    {
        typingMarker = false;
        if (const auto n = markerNumber.getIntValue(); n > 0)
        {
            session->goToMarkerNumber (n);
            if (digit >= 0)
                markerJumped = Time::getMillisecondCounter();
        }
        else session->showMessage ({});
        return digit >= 0 || code == KeyPress::returnKey || code == keys::padEnter || code == KeyPress::escapeKey || code == KeyPress::numberPadDecimalPoint || code == '.';
    }
    session->showMessage ("MARKER " + markerNumber + "_");
    return true;
}

PopupMenu Workspace::gridMenu() const
{
    auto& s = *session;
    PopupMenu m;
    const char* titles[] { "Straight", "Triplets", "Dotted" };
    int column = 0;
    for (auto& choices : Session::gridChoices())
    {
        if (column > 0)
            m.addColumnBreak();
        m.addSectionHeader (titles[column]);
        for (auto& c : choices)
            m.addItem (c.name, true, std::abs (s.grid - c.beats) < 1.0e-6, [&s, beats = c.beats] { s.setGrid (beats); });
        if (column++ == 0)
            m.addItem ("Off", true, s.grid == 0, [&s] { s.setGrid (0); });
    }
    return m;
}

PopupMenu Workspace::inviteMenu()
{
    PopupMenu m;
    if (! session->isHosting())
    {
        m.addItem ("Only the host can invite: the project is on their computer", false, false, nullptr);
        return m;
    }
    m.addItem ("Copy the invite", [this] { session->copyInvite(); });
    m.addSeparator();
    m.addItem ("In the same network they need none: this project is on their start screen, from " + nd::thisComputer(), false, false, nullptr);
    m.addSeparator();
    m.addItem ("Reachable over the internet", nd::LinkProgram::isHere(), session->isOnInternet(), [this] { session->setInternet (! session->isOnInternet()); });
    if (const auto text = nd::LinkProgram::isHere() ? session->internetText() : String ("TORCHLink is gone from this computer. Has an antivirus program removed it?"); text.isNotEmpty())
        m.addItem (text, false, false, nullptr);
    return m;
}

//==============================================================================
String Workspace::statusText() const
{
    auto& c = session->client();
    switch (c.getState())
    {
        case Client::State::connecting:     return "CONNECTING...";
        case Client::State::refused:        return c.getRefusal() == "password" ? "THE HOST HAS A NEW INVITE" : "NOT THE SAME TORCH VERSION AS THE HOST";
        case Client::State::offline:        return "OFFLINE, " + String (c.getNumUnsent()) + " EDITS WAITING";
        case Client::State::online:         break;
    }

    const auto p = c.files().getProgress();
    String s = c.amHost() ? "HOST" : "GUEST";
    if (const auto way = session->wayText(); way.isNotEmpty())
        s << "   " << way;
    if (p.uploads > 0)      s << "   SENDING " << p.uploads;
    if (p.downloads > 0)    s << "   RECEIVING " << p.downloads;
    if (const auto job = session->freezingFor(); job.isNotEmpty())
        s << "   " << job;
    else if (p.uploads + p.downloads == 0)
        s << "   FILES IN SYNC";
    return s;
}

void Workspace::refresh()
{
    if (const auto lowest = Mixer::lowestFor (session->view) + Mixer::extraFor (*session); mixer != nullptr && std::exchange (mixerLowest, lowest) != lowest)
    {
        // more is shown in the strips now, or less
        if (mixer->isDocked())
            resized();
        else if (auto* w = dynamic_cast<ResizableWindow*> (mixerWindow.get()))
        {
            const auto frame = w->getHeight() - mixer->getHeight(), base = Mixer::lowestFor (session->view) + frame;
            const auto room = look::roomFor (*w).getHeight();
            const auto more = Mixer::extraFor (*session) - std::exchange (mixerExtra, Mixer::extraFor (*session));
            w->setResizeLimits (300, jmin (base, room), 4000, 2000);
            const auto height = jmin (room, jmax (base + mixerExtra, w->getHeight() + more));
            // upwards, like the strips in it
            if (const auto b = w->getBounds(); b.getHeight() != height)
                w->setBounds (b.withTop (jmax (look::roomFor (*w).getY(), b.getBottom() - height)).withHeight (height));
        }
    }
    const bool playing = session->isPlaying() || session->isCounting(), talking = session->voice().isRunning();
    playButton.setToggleState (playing, dontSendNotification);
    playButton.setColour (TextButton::buttonOnColourId, look::lit);
    recButton.setToggleState (session->isRecIn() || session->isRecordReady(), dontSendNotification);
    lineRec.setToggleState (session->isAutomating(), dontSendNotification);
    {
        look::RecordSign sign { session->isAutomationMerging(), session->isAutomationPunch() };
        sign.letter = 'A';
        lineRec.show (sign);
    }
    lineRec.setTooltip (String ("Records automation: moved controls are written into the lines whose own REC is lit.\nNow: ") + (session->isAutomationMerging() ? "MERGE, writes until the song stops" : "OVERDUB, writes while the control is held")
                        + (session->isAutomationPunch() ? ", QUICKPUNCH" : "") + (session->doesAutoFollow() ? ", goes on and off with the large REC" : "") + ". Right-click: change it");
    loop.setToggleState (session->shownLoop().on, dontSendNotification);
    showRecordSign();
    pencil.setToggleState (session->pencil != Session::Pencil::off, dontSendNotification);
    shapes.show (session->lastPencil);
    shapes.open (session->pencil != Session::Pencil::off);
    returns.setToggleState (session->modes.returns, dontSendNotification);
    centre.setToggleState (session->modes.scroll == 2, dontSendNotification);
    selectionOnly.setToggleState (session->playsSelection(), dontSendNotification);
    pointer.setToggleState (session->hasPointer(), dontSendNotification);
    lineButton.setColour (TextButton::buttonOnColourId, look::lit);
    lineButton.setToggleState (session->loop().on || session->modes.returns || session->modes.scroll == 2 || session->playsSelection(), dontSendNotification);
    grid.setButtonText ("GRID  " + session->gridName());
    if (clickPanel != nullptr && clickPanel->isEnabled() && clickPanel->getWidth() != timeline.panelWidth())
        clickPanel->setSize (timeline.panelWidth(), clickPanel->heightFor (timeline.panelWidth()));
    click.setToggleState (session->engine().isClickOn(), dontSendNotification);
    follow.set (session->isTogether() ? 0 : 1);
    offerCard.follow();
    followMixer();
    if (const bool only = session->isObserver(); only != veil.isVisible() || (mixerVeil != nullptr && mixerVeil->isVisible() != only))
    {
        veil.setVisible (only);
        if (mixerVeil != nullptr)
            mixerVeil->setVisible (only);
    }
    link.setToggleState (session->engine().isLinkOn(), dontSendNotification);
    {
        const bool on = session->isMidiSync();
        external.setToggleState (on && session->isExternalHeard(), dontSendNotification);
        external.setButtonText (! on ? String ("MIDI") : session->externalText().startsWith ("...") ? String ("MIDI ...") : "MIDI " + session->externalText().upToFirstOccurrenceOf (" ", false, false));
        external.setColour (TextButton::textColourOffId, on ? look::lit : look::dim);
    }
    nameOutside();
    viewButton.setToggleState ((viewPanel != nullptr && viewPanel->isEnabled()) || ! session->view.hiddenTracks.empty(), dontSendNotification);
    map.setToggleState (session->isMapping(), dontSendNotification);
    outside.setToggleState (session->isExternal() || session->engine().isLinkOn() || session->isMapping(), dontSendNotification);
    outside.setColour (TextButton::buttonOnColourId, look::lit);
    mix.setToggleState (mixer != nullptr, dontSendNotification);
    chat.setToggleState (chatPanel != nullptr && chatPanel->isEnabled(), dontSendNotification);
    const auto unread = session->unreadMessages();
    const bool written = ! session->whoTypes().isEmpty() && ! chat.getToggleState() && unread == 0;
    chat.setButtonText (written ? "CHAT ..." : unread > 0 ? "CHAT " + String (jmin (99, unread)) : String ("CHAT"));
    chat.setColour (TextButton::textColourOffId, unread > 0 || written ? look::lit : look::dim);
    voiceButton.setToggleState (talking, dontSendNotification);
    const bool waits = talking && session->missingVoiceDevices().isNotEmpty();
    voiceButton.setColour (TextButton::buttonOnColourId, waits ? look::red : look::lit);
    look::tellsMore (voiceButton, waits);
    voiceButton.setTooltip (waits ? "Waiting for " + session->missingVoiceDevices() + ". Another device can be chosen under DEVICES in the chat" : String ("Voice chat"));
    mic.setVisible (talking && ! folded);
    mic.setToggleState (talking && ! session->voice().getLink()->isMuted(), dontSendNotification);
    invite.set (! session->client().getOthers().empty());
    door.set (session->getVisitors());
    showTempo();

    if (const bool show = session->clipEqShown; show != clipEq.isVisible())
    {
        clipEq.setVisible (show);
        resized();
    }
    repaint (0, 0, getWidth(), topHeight());
}

void Workspace::TempoBox::mouseDown (const MouseEvent& e)
{
    Label::mouseDown (e);
    from = wanted = owner.session->doc().tempo().bpmAt (0);
    lastSet = cost = 0;
}

void Workspace::TempoBox::mouseDrag (const MouseEvent& e)
{
    auto& s = *owner.session;
    if (isBeingEdited() || ! e.mods.isLeftButtonDown() || ! e.mouseWasDraggedSinceMouseDown())
        return;
    if (! pulling && ! s.canPullTempo())
        return;
    pulling = true;
    const auto up = -e.getDistanceFromDragStartY();
    const bool fine = e.mods.isCtrlDown() || e.mods.isCommandDown();
    wanted = jlimit (20.0, 400.0, fine ? std::round ((from + up * 0.05) * 10) / 10 : up == 0 ? from : std::round (from + up * 0.25));
    setText (String (wanted, 1), dontSendNotification);
    // all clips move with it, which takes a moment in a large song
    if (const auto now = nd::monotonicMs(); now - lastSet > jmax (150.0, cost * 4))
    {
        s.setBpm (wanted);
        lastSet = nd::monotonicMs();
        cost = lastSet - now;
    }
}

void Workspace::TempoBox::mouseUp (const MouseEvent& e)
{
    if (std::exchange (pulling, false))
        owner.session->setBpm (wanted);
    else
        Label::mouseUp (e);
}

/** At the playhead. */
void Workspace::showTempo()
{
    if (tempo.isBeingEdited() || tempo.pulling)
        return;
    const auto& map = session->doc().tempo();
    tempo.setText (String (map.bpmAt (session->getBeat()), 1), dontSendNotification);
    tempo.setColour (Label::textColourId, map.isConstant() ? look::text : look::lit);
}

void Workspace::Chosen::set (const String& now, bool some, int newUnit)
{
    if (now == text && some == any && newUnit == unit)
        return;
    text = now;
    any = some;
    unit = newUnit;
    repaint();
}

Rectangle<int> Workspace::Chosen::partFor (int i) const
{
    const auto r = getLocalBounds().reduced (3).removeFromBottom (13);
    return { r.getX() + r.getWidth() * i / many, r.getY(), r.getWidth() / many, r.getHeight() };
}

int Workspace::Chosen::partAt (Point<int> p) const
{
    for (int i = 0; i < many; ++i)
        if (partFor (i).expanded (0, 4).contains (p))
            return i;
    return -1;
}

void Workspace::Chosen::mouseMove (const MouseEvent& e)
{
    const auto part = partAt (e.getPosition());
    setTooltip (part == 0 ? "How long the selection is in bars . beats . hundredths" : part == 1 ? "How long the selection is in minutes and seconds" : part == 2 ? "How long the selection is in samples"
                          : "How long the selection is: what is marked on the tracks or the ruler, or else the selected clips");
    if (std::exchange (over, part) != part)
        repaint();
}

void Workspace::Chosen::mouseDown (const MouseEvent& e)
{
    if (const auto part = partAt (e.getPosition()); part >= 0 && onUnit)
        onUnit (part);
}

void Workspace::Chosen::paint (Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (look::background);
    g.fillRoundedRectangle (r, look::corner);
    g.setColour (look::outline);
    g.drawRoundedRectangle (r, look::corner, 1);
    g.setFont (look::mono (14));
    g.setColour (any ? look::text : look::dim);
    g.drawFittedText (text, getLocalBounds().reduced (4, 0).withTrimmedTop (2).withTrimmedBottom (15), Justification::centred, 1);
    g.setFont (look::tech (7.5f));
    for (int i = 0; i < many; ++i)
    {
        const auto part = partFor (i);
        if (i == unit)
        {
            g.setColour (look::control);
            g.fillRoundedRectangle (part.toFloat().reduced (1, 0), look::corner);
        }
        g.setColour (i == unit ? look::lit : i == over ? look::text : look::dim);
        g.drawText (i == 0 ? "BARS" : i == 1 ? "TIME" : "SMP", part, Justification::centred);
    }
}

void Workspace::showChosen (double unit, int beatsInBar)
{
    const int shown = jlimit (0, Chosen::many - 1, session->preference ("chosenUnit").getIntValue());
    const auto range = session->selectedBeats();
    const auto& tempo = session->doc().tempo();
    const auto seconds = range.isEmpty() ? 0.0 : tempo.secondsAt (range.getEnd()) - tempo.secondsAt (range.getStart());
    String text;
    if (shown == 0)
    {
        const auto hundredths = (int64) std::llround (range.getLength() * unit * 100), beats = hundredths / 100;
        text = String (beats / beatsInBar).paddedLeft ('0', 3) + " . " + String (beats % beatsInBar) + " . " + String (hundredths % 100).paddedLeft ('0', 2);
    }
    else
        text = shown == 1 ? timeText (seconds, 3) : samplesText ((int64) std::llround (seconds * session->engine().sampleRate()));
    chosen.set (text, ! range.isEmpty(), shown);
}

void Workspace::timerCallback()
{
    showTempo();
    followWindows();
    if (session->wasCutOff && session->isLoaded() && isShowing() && ModalComponentManager::getInstance()->getNumModalComponents() == 0)
        tellCutOff();
    if (veil.isVisible())
    {
        veil.setBounds (getLocalBounds());
        veil.free = { &menuBar, &chat, &voiceButton, &mic, &fold };
        if (chatPanel != nullptr && chatWindow == nullptr)
            veil.free.push_back (chatPanel.get());
    }
    if (mixerVeil != nullptr)
        mixerVeil->setBounds (mixer->getLocalBounds());
    const auto beat = session->getBeat();
    const auto bar = jmax (1, roundToInt (session->doc().project().num ("sigNum")));
    const auto unit = jmax (1.0, session->doc().project().num ("sigDen")) / 4;
    const auto whole = (int) std::floor (beat * unit + 1.0e-6);
    const auto text = session->isCounting() ? "- " + String (jlimit (1, 99, (int) std::ceil (session->beatsToCount() * unit - 1.0e-6)))
                    : session->view.unit() == ViewState::Unit::time ? timeText (session->doc().tempo().secondsAt (beat), 2)
                    : session->view.unit() == ViewState::Unit::samples ? samplesText ((int64) std::llround (session->doc().tempo().secondsAt (beat) * session->engine().sampleRate()))
                                            : String (whole / bar + 1).paddedLeft ('0', 3) + " . " + String (whole % bar + 1);
    showChosen (unit, bar);
    if (session->isCounting() || recButton.mode.beat > 0)
        showRecordSign();
    if (session->isRecordReady())               // blinks until it starts
        recButton.setToggleState (Time::getMillisecondCounter() / 450 % 2 == 0, dontSendNotification);
    if (session->unreadMessages() > 0)          // blinks until somebody looks
        chat.setToggleState (Time::getMillisecondCounter() / 450 % 2 == 0, dontSendNotification);
    const auto link_ = session->engine().isLinkOn() ? "LINK " + String (session->engine().getNumLinkPeers()) : String ("LINK");
    link.setButtonText (link_);
    if (text != positionText)
    {
        positionText = text;
        repaint (0, 0, getWidth(), topHeight());
    }
    else
        repaint (0, 0, getWidth(), folded ? menuHeight : headerHeight);

    // clicking a button or closing a menu must not take the space bar away
    if (auto* f = getCurrentlyFocusedComponent(); f == nullptr && getTopLevelComponent()->isMouseOver (true) && ! isCurrentlyBlockedByAnotherModalComponent())
        grabKeyboardFocus();
}

void Workspace::paint (Graphics& g)
{
    g.fillAll (look::background);
    if (folded)
        return paintFolded (g);
    auto header = getLocalBounds().removeFromTop (headerHeight);
    g.setColour (look::panelDark);
    g.fillRect (header.removeFromTop (menuHeight));
    g.fillRect (getLocalBounds().withTop (headerHeight).withHeight (toolbarHeight));
    g.setColour (look::panel);
    const auto top = (float) menuHeight;
    g.fillRect (header);
    g.setColour (look::outline);
    g.drawHorizontalLine (headerHeight - 1, 0, (float) getWidth());
    g.drawHorizontalLine (menuHeight - 1, 0, (float) getWidth());
    g.drawHorizontalLine (headerHeight + toolbarHeight - 1, 0, (float) getWidth());
    look::drawLogo (g, header.withTrimmedLeft (18).withWidth (100), 18);

    // people, each in the colour of their cursor
    auto x = 118;
    chips.clear();
    const auto drawPerson = [&] (int id, const String& name, bool observer, bool alone)
    {
        const auto health = session->healthOf (id);
        const auto files = health.toSend + health.toGet;
        const auto ping = health.weak ? String ("WEAK CONNECTION") : ! health.known ? String() : (health.host ? String() : String (health.ms) + " ms") + (files > 0 ? (health.host ? "" : "  ") + String (files) + (files == 1 ? " FILE" : " FILES") : String());
        const auto more = ping.isEmpty() ? 0 : 17 + (int) GlyphArrangement::getStringWidth (look::mono (9), ping);
        const auto label = name + (observer ? "  OBSERVER" : alone ? "  SOLO VIEW" : "") + (health.filesFirst ? "  FILES FIRST" : "") + (health.consolidates ? "  CONSOLIDATES" : "");
        const auto width = 28 + (int) GlyphArrangement::getStringWidth (look::font (11), label) + more;
        g.setColour (look::outline);
        g.drawRect ((float) x, top + 12, (float) width, 24.0f, 1.0f);
        g.setColour (look::person (name));
        g.fillEllipse ((float) x + 7.5f, top + 19.5f, 9, 9);
        g.setColour (look::text);
        g.setFont (look::font (11));
        g.drawText (label, x + 20, menuHeight + 12, width, 24, Justification::centredLeft);
        if (more > 0)
        {
            // the connection, and what has not gone through yet
            const auto from = x + width - more - 2;
            // square, so that it is not taken for somebody's colour
            g.setColour (! health.weak && files > 0 && health.colour() == look::good ? look::lit : health.colour());
            g.fillRect ((float) from, top + 21.5f, 5.0f, 5.0f);
            g.setColour (look::dim);
            g.setFont (look::mono (9));
            g.drawText (ping, from + 9, menuHeight + 12, more, 24, Justification::centredLeft);
        }
        chips.push_back ({ { x, menuHeight + 12, width, 24 }, id });
        x += width + 6;
    };
    auto& client = session->client();
    drawPerson (0, client.userName(), session->isObserver(), ! session->isTogether());
    for (auto& o : client.getOthers())
        drawPerson (o.id, o.name, o.observer, o.alone);

    const auto notice = session->getMessage();
    const bool wrong = client.getState() == Client::State::offline || client.getState() == Client::State::refused;
    g.setColour (notice.isNotEmpty() ? look::lit : wrong ? look::red : look::dim);
    g.setFont (look::tech (9.5f));
    const auto right = (mic.isVisible() ? mic.getX() : voiceButton.getX()) - 14;
    g.drawFittedText (notice.isNotEmpty() ? notice : statusText(), x + 8, menuHeight, jmax (0, right - x - 8), headerHeight - menuHeight, Justification::centredRight, 2);

    if (auto* l = session->voice().getLink(); l != nullptr && mic.isVisible())
    {
        // the microphone's level as a line under its button
        const auto level = jlimit (0.0f, 1.0f, std::sqrt (l->getInputLevel()));
        g.setColour (l->isConnected() ? look::good : look::red);
        g.fillRect ((float) mic.getX(), (float) mic.getBottom() + 2, (float) mic.getWidth() * (l->isConnected() ? level : 1.0f), 2.0f);
    }

    g.setFont (look::mono (session->view.unit() == ViewState::Unit::samples ? 13.0f : 17.0f));
    g.setColour (session->isPlaying() ? look::text : look::dim);
    g.drawText (positionText, positionArea, Justification::centred);
}

/** Only the menus, and beside them where the song is. */
void Workspace::paintFolded (Graphics& g)
{
    g.setColour (look::panelDark);
    g.fillRect (getLocalBounds().removeFromTop (menuHeight));
    g.setColour (look::outline);
    g.drawHorizontalLine (menuHeight - 1, 0, (float) getWidth());
    chips.clear();
    if (session->isRecording())
    {
        g.setColour (look::red);
        g.fillEllipse (Rectangle<float> (10, 10).withCentre ({ (float) positionArea.getX() - 12, (float) positionArea.getCentreY() }));
    }
    g.setFont (look::mono (14));
    g.setColour (session->isPlaying() ? look::text : look::dim);
    g.drawText (positionText, positionArea, Justification::centred);
    if (const auto notice = session->getMessage(); notice.isNotEmpty())
    {
        g.setColour (look::lit);
        g.setFont (look::font (10));
        const auto left = menuBar.getX() + menusWidth;
        g.drawText (notice, left, 0, jmax (0, positionArea.getX() - 30 - left), menuHeight, Justification::centredRight);
    }
}

void Workspace::resized()
{
    if (renderPanel != nullptr)
        renderPanel->setBounds (getLocalBounds());
    if (takeOverPanel != nullptr)
        takeOverPanel->setBounds (getLocalBounds());
    auto r = getLocalBounds();
    for (auto* c : headerControls())
        c->setVisible (! folded);
    mic.setVisible (! folded && session->voice().isRunning());
    fold.folded = folded;
    fold.setTooltip (folded ? "Unfolds the header with the transport" : "Folds the header with the transport up. The keys go on working");
    auto top = r.removeFromTop (menuHeight);
    door.top = folded ? menuHeight + 6 : 92;
    if (folded)
    {
        fold.setBounds (top.removeFromRight (30));
        positionArea = top.removeFromRight (96);
        menuBar.setBounds (top.withTrimmedRight (24).reduced (6, 0).withWidth (jmin (menusWidth, top.getWidth())));
        return layOutBelow (r);
    }
    menuBar.setBounds (top.reduced (6, 0));
    auto header = r.removeFromTop (headerHeight - menuHeight).reduced (12, 11);
    fold.setBounds (header.removeFromRight (18).withTrimmedRight (-6).expanded (0, 6));
    header.removeFromRight (2);
    invite.setBounds (header.removeFromRight (32).withSizeKeepingCentre (32, 32));
    header.removeFromRight (8);
    chat.setBounds (header.removeFromRight (66));
    header.removeFromRight (6);
    voiceButton.setBounds (header.removeFromRight (62));
    header.removeFromRight (6);
    mic.setBounds (header.removeFromRight (46));

    r.removeFromTop (toolbarHeight);
    layOutBar();
    layOutBelow (r);
}

/** The row with the transport. Left what one sets, in the middle what one plays with, on the right the windows. */
void Workspace::layOutBar()
{
    if (folded)
        return;
    auto bar = getLocalBounds().withTop (headerHeight).withHeight (toolbarHeight).reduced (12, 8);
    const auto slides = [&bar] (Component& button, int width, look::Drawer& drawer)
    {
        button.setBounds (bar.removeFromLeft (width));
        drawer.setBounds (bar.removeFromLeft (drawer.getNowWidth()));
    };
    viewButton.setBounds (bar.removeFromLeft (52));
    bar.removeFromLeft (6);
    click.setBounds (bar.removeFromLeft (58));
    bar.removeFromLeft (6);
    grid.setBounds (bar.removeFromLeft (88));
    bar.removeFromLeft (6);
    slides (pencil, 62, shapes);
    bar.removeFromLeft (8);

    mix.setBounds (bar.removeFromRight (48));
    bar.removeFromRight (4);
    outsideDrawer.setBounds (bar.removeFromRight (outsideDrawer.getNowWidth()));
    outside.setBounds (bar.removeFromRight (outside.getButtonText().length() > 3 ? 104 : 48));
    bar.removeFromRight (6);
    follow.setBounds (bar.removeFromRight (156));
    offerCard.setBounds (jmax (0, follow.getRight() - 236), follow.getBottom() + 6, 236, 80);
    bar.removeFromRight (6);

    const std::pair<Component*, int> transport[] { { &toStart, 36 }, { &stopButton, 36 }, { &playButton, 48 }, { &recButton, 36 }, { &lineRec, 18 }, { nullptr, 88 }, { &tempo, 56 } };
    constexpr int lineWidth = 34;
    int width = lineWidth;
    for (auto& [c, w] : transport)
        width += w + 4;
    // the least important here: it goes where there is not enough room
    const bool roomForChosen = bar.getWidth() >= width + Chosen::width + 4 + lineDrawer.getNowWidth();
    chosen.setVisible (roomForChosen);
    if (roomForChosen)
        width += Chosen::width + 4;
    // in the middle of the window, unless something has slid out there
    bar = bar.withX (jlimit (bar.getX(), jmax (bar.getX(), bar.getRight() - width - lineDrawer.getNowWidth()), (getWidth() - width) / 2)).withRight (bar.getRight());
    for (auto& [c, w] : transport)
    {
        const auto place = bar.removeFromLeft (w);
        bar.removeFromLeft (4);
        if (c == &lineRec)      c->setBounds (place.withTop (place.getBottom() - 18));       // on one line with the others, at the bottom
        else if (c != nullptr)  c->setBounds (place);
        else
        {
            positionArea = place;
            if (roomForChosen)
            {
                chosen.setBounds (bar.removeFromLeft (Chosen::width).expanded (0, 5));
                bar.removeFromLeft (4);
            }
        }
    }
    slides (lineButton, lineWidth, lineDrawer);
    repaint (0, headerHeight, getWidth(), toolbarHeight);
}

/** With the tempo from outside, unless the button MIDI beside it says that already. */
void Workspace::nameOutside()
{
    const bool twice = outsideDrawer.isOpen() && session->isMidiSync();
    const auto text = session->isExternal() && ! twice ? "EXT " + session->externalText() : String ("EXT");
    if (text == outside.getButtonText())
        return;
    outside.setButtonText (text);
    layOutBar();
}

/** Out or back in. Where there is not enough room for two of them, one makes place for the other. */
void Workspace::slide (look::Drawer& d)
{
    const bool on = ! d.isOpen();
    if (auto& other = &d == &lineDrawer ? outsideDrawer : lineDrawer; on && getWidth() < 1500)
        other.open (false);
    d.open (on);
    nameOutside();
}

/** The tracks and what is docked around them. */
void Workspace::layOutBelow (Rectangle<int> r)
{
    if (chatPanel != nullptr && chatWindow == nullptr && chatPanel->isEnabled())
        chatPanel->setBounds (r.removeFromRight (ChatPanel::width));
    if (viewPanel != nullptr && viewPanel->isEnabled())
        viewPanel->setBounds (r.removeFromLeft (viewPanelWidth));
    if (mixer != nullptr && mixer->isDocked())
        mixer->setBounds (r.removeFromBottom (jlimit (0, jmax (0, r.getHeight() - 140), jmax (mixerHeight, Mixer::lowestFor (session->view)) + Mixer::extraFor (*session))));
    if (midiEditor != nullptr && midiWindow == nullptr)
        midiEditor->setBounds (r.removeFromBottom (jlimit (0, jmax (0, r.getHeight() - 110), midiHeight)));
    if (clipEq.isVisible())
        clipEq.setBounds (r.removeFromBottom (jmin (eqHeight, r.getHeight() / 2)));
    timeline.setBounds (r);
    door.place();
}

void Workspace::paintOverChildren (Graphics& g)
{
    if (dropAt == Edge::none)
        return;
    const auto r = dropArea (dropAt).toFloat().reduced (3);
    g.setColour (look::lit.withAlpha (0.18f));
    g.fillRoundedRectangle (r, look::corner);
    g.setColour (look::lit);
    g.drawRoundedRectangle (r, look::corner, 2);
}

bool Workspace::keyPressed (const KeyPress& k)
{
    if (session->mayNot() || session->isPianoKey (k))
        return true;
    if (renderPanel != nullptr)
        return renderPanel->keyPressed (k);
    if (takeOverPanel != nullptr)
        return takeOverPanel->keyPressed (k);
    if (typingMarker && typeMarkerKey (keys::pressed (k)))
        return true;
    if (k == KeyPress::escapeKey && session->isMapping())
    {
        session->setMapping (false);
        return true;
    }
    if (k == KeyPress::escapeKey && session->pencil != Session::Pencil::off)
    {
        session->setPencil (Session::Pencil::off);
        return true;
    }
    if (midiEditor != nullptr && midiEditor->keyPressed (k))
        return true;
    return commands.keyPressed (k);
}
