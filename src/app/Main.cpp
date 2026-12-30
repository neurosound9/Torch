#include "Loading.h"
#include "NameGuard.h"
#include "StartScreen.h"
#include "Workspace.h"
#include "Touch.h"
#if TORCH_LINK_INSIDE
 #include <TorchLinkData.h>
#endif
#if JUCE_WINDOWS
 #include <windows.h>
#endif

using namespace juce;

class TorchApp : public JUCEApplication, private Timer
{
public:
    const String getApplicationName() override          { return "TORCH"; }
    const String getApplicationVersion() override       { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const String& commandLine) override
    {
       #if JUCE_WINDOWS
        if (commandLine.contains ("--look-into") || commandLine.contains ("--carry-over") || commandLine.contains (nd::DeviceGuard::option))
            SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);      // a plugin that crashes does so quietly
       #endif
       #if JUCE_MAC
        if (commandLine.contains ("--look-into") || commandLine.contains ("--carry-over") || commandLine.contains (nd::DeviceGuard::option))
            Process::setDockIconVisible (false);
       #endif
        if (const auto args = getCommandLineParameterArray(); nd::PluginLibrary::runScanner (args) || nd::CarryOver::runHelper (args) || nd::DeviceGuard::runHelper (args))
        {
            // some plugins crash on the way out, when everything is already written down
            Process::terminate();
        }

        LookAndFeel::setDefaultLookAndFeel (&style);

        // --profile=<name> keeps separate settings, for trying two people on one computer
        const ArgumentList args ("TORCH", commandLine);
        PropertiesFile::Options o;
        o.applicationName = "Torch" + args.getValueForOption ("--profile");
        o.filenameSuffix = ".settings";
        o.folderName = "Torch";
        o.osxLibrarySubFolder = "Application Support";
        settings = std::make_unique<PropertiesFile> (o);
       #if TORCH_LINK_INSIDE
        nd::LinkProgram::carry (TorchLinkData::TorchLink_zip, (size_t) TorchLinkData::TorchLink_zipSize, settings->getFile().getParentDirectory());
       #endif

        fingers = std::make_unique<touch::Fingers>();
        window = std::make_unique<Window>();
        showStart ({});
        const auto room = look::roomFor (*window);
        window->setBounds (room.withSizeKeepingCentre (jmin (1280, room.getWidth()), jmin (800, room.getHeight())));
        window->setVisible (true);

        // --host=<folder> and --join=<invite> skip the start screen
        Session::Settings direct;
        direct.userName = args.containsOption ("--name") ? args.getValueForOption ("--name") : settings->getValue ("name", SystemStats::getLogonName());
        if (args.containsOption ("--host"))
        {
            direct.hostFolder = File::getCurrentWorkingDirectory().getChildFile (args.getValueForOption ("--host"));
            direct.address.password = StartScreen::hostPassword (*settings);
            openSession (direct);
        }
        else if (const File file (commandLine.unquoted().trim()); File::isAbsolutePath (commandLine.unquoted().trim())
                 && file.hasFileExtension (nd::ProjectFolder::extension) && file.existsAsFile())
        {
            openSession (StartScreen::settingsFor (*settings, file));       // dropped onto the program, or opened with it
        }
        else if (args.containsOption ("--join") && nd::readInvite (args.getValueForOption ("--join"), direct.address) == nd::InviteProblem::none)
        {
            openSession (direct);
        }

        // --import=<file> brings in audio or a project of another program, once the project is there
        if (args.containsOption ("--import"))
            Timer::callAfterDelay (1500, [this, file = File::getCurrentWorkingDirectory().getChildFile (args.getValueForOption ("--import"))]
            {
                if (auto* w = window != nullptr ? dynamic_cast<Workspace*> (window->getContentComponent()) : nullptr)
                    w->getSession().importFiles ({ file }, {}, 0);
            });
    }

    void shutdown() override
    {
        stopTimer();
        loading.reset();
        window.reset();
        session.reset();
        fingers.reset();
        settings.reset();
        LookAndFeel::setDefaultLookAndFeel (nullptr);
    }

    void systemRequestedQuit() override
    {
        auto* w = window != nullptr ? dynamic_cast<Workspace*> (window->getContentComponent()) : nullptr;
        if (w == nullptr || w->getSession().client().getNumUnsent() == 0)
            return quit();

        AlertWindow::showOkCancelBox (MessageBoxIconType::WarningIcon, "Edits not sent yet",
                                      "You are offline, and " + String (w->getSession().client().getNumUnsent()) + " of your edits have not reached the host. They are lost if you quit now.",
                                      "Quit anyway", "Stay", nullptr, ModalCallbackFunction::create ([] (int r) { if (r == 1) quit(); }));
    }

private:
    struct Window : DocumentWindow
    {
        Window() : DocumentWindow ("TORCH", look::background, allButtons)
        {
            setUsingNativeTitleBar (true);
            setResizable (true, false);
            setResizeLimits (1240, 400, 8000, 5000);
        }
        FileDrops drops { *this };
        void closeButtonPressed() override      { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    look::Style style;
    std::unique_ptr<touch::Fingers> fingers;
    std::unique_ptr<PropertiesFile> settings;
    std::unique_ptr<Window> window;
    /** Lives longer than the windows that show it: while it closes, plugins may need the message loop. */
    std::shared_ptr<Session> session;
    std::unique_ptr<Loading> loading;
    uint32 loadingSince = 0;
    nd::ServerAddress joining;
    File toImport;                      ///< into the project that is being opened, as soon as it is there
    bool wanted = false;                ///< a project is to be opened, and nobody has cancelled that
    int calm = 0;                       ///< how often in a row there was nothing left to wait for

    void showLoading (const String& title, bool canCancel = false)
    {
        if (window == nullptr || window->getContentComponent() == nullptr)
            return;
        if (loading == nullptr)
        {
            loading = canCancel ? std::make_unique<Loading> (title, [this] { if (loading != nullptr) showStart ({}); }) : std::make_unique<Loading> (title);
            loadingSince = Time::getMillisecondCounter();
        }
        window->getContentComponent()->addAndMakeVisible (*loading);
        loading->toFront (loading->getWantsKeyboardFocus());
        calm = 0;
        startTimer (80);
    }

    void busy (const String& what, double part)
    {
        if (what.isEmpty())
            return;                     // the timer takes it away as soon as the program breathes again
        showLoading ("Working on the project");
        if (loading != nullptr)
            loading->set (what, part);
       #if JUCE_WINDOWS
        // otherwise Windows takes a program that is busy for a while for one that hangs
        MSG m;
        PeekMessage (&m, nullptr, 0, 0, PM_NOREMOVE);
       #endif
    }

    void timerCallback() override
    {
        if (const auto why = whyNotIn(); why.isNotEmpty())
            return showStart (why + (hasCopy() ? String (why.endsWithChar ('?') ? "" : ".") + " What you have of this project opens with MY COPY" : String()));
        // a host that does not answer: the window itself says so
        const bool tooLong = session != nullptr && Time::getMillisecondCounter() - loadingSince > 40000 && ! session->isLoaded();
        calm = session != nullptr && (session->isLoaded() || tooLong) ? calm + 1 : 0;
        if (calm < 3)
            return;
        stopTimer();
        loading.reset();
        if (session != nullptr && ! window->getContentComponent()->hasKeyboardFocus (true))
            window->getContentComponent()->grabKeyboardFocus();
        if (const auto file = std::exchange (toImport, File()); session != nullptr && file != File())
            session->importProject (file);
    }

    /** Whether there is a copy of what we wanted to join. */
    bool hasCopy() const
    {
        const auto wanted = nd::inviteFor (joining);
        for (auto& r : RecentProject::load (*settings))
            if (r.invite == wanted && r.file.existsAsFile())
                return true;
        return false;
    }

    /** Why joining came to nothing, in words that say what to do next. Empty while it still may work. */
    String whyNotIn() const
    {
        if (session == nullptr || session->isHosting())
            return {};
        auto& c = session->client();
        const auto who = joining.computer.isNotEmpty() ? joining.computer : nd::LinkProgram::isId (joining.host) ? String ("The other computer") : joining.host;
        if (c.getState() == nd::Client::State::refused)
            return c.getRefusal() == "password"
                ? "TORCH on " + who + " answered, but this invite does not fit. Click the torch in TORCH on the computer where the project is open and copy it again, all of it"
                : String ("The other computer has another version of TORCH. Install the same version on both");
        const bool internet = joining.usesInternet();
        if (c.getState() != nd::Client::State::connecting || c.getAttempts() < (internet ? 1 : 2))
            return {};
        if (joining.password == settings->getValue ("hostPassword"))
            return "This invite was copied on this very computer. Click the torch on the other one, where the project is open";
        if (! internet)
            return "Nobody answers at " + who + ". Is the project open there? Are both in the same network? Does the Windows firewall there allow TORCH? "
                   "From another place you need a new invite: click the torch there and copy it";
        if (! nd::LinkProgram::isHere())
            return "TORCHLink is gone from this computer, perhaps an antivirus program has removed it. Without it TORCH only finds colleagues in the same network";
        if (const auto t = joining.getTunnel(); t != nullptr && ! t->isNetUp())
            return "This computer does not reach the internet, or something here (a firewall, a VPN, a company network) blocks TORCHLink";
        return who + " cannot be reached. Is TORCH running there with the project open, is that computer online, and is \"Reachable over the internet\" ticked under the torch?";
    }

    void showStart (const String& problem)
    {
        stopTimer();
        wanted = false;
        toImport = File();
        loading.reset();
        auto* s = new StartScreen (*settings);
        s->setSize (1280, 780);
        s->showProblem (problem);
        s->onOpen = [this] (Session::Settings x) { openSession (x); };
        window->setContentOwned (s, false);
        session.reset();
    }

    void openSession (const Session::Settings& x)
    {
        // the start screen has asked already, but there are other ways in
        if (nameGuard::isTaken (x.userName) && ! nameGuard::isKnownHere (*settings))
            return nameGuard::check (*settings, x.userName, [this, x] { openSession (x); });

        const bool joins = x.hostFolder == File();
        wanted = true;
        showLoading (joins ? "Joining a colleague" : x.hostFolder.getFileName(), joins);
        // the window that says so has to be there first
        Timer::callAfterDelay (40, [this, x] { if (wanted) openNow (x); });
    }

    /** Closes what is open. A project of another program becomes one of TORCH, in a folder of its own. */
    void openInstead (const File& file)
    {
        showStart ({});
        if (! nd::ImportedProject::isProject (file))
            return openSession (StartScreen::settingsFor (*settings, file));
        const auto parent = Session::projectsFolder (*settings);
        if (! parent.createDirectory())
            return showStart ("The folder for new projects is not there now: " + parent.getFullPathName() + ". Click CHANGE and choose another");
        const auto folder = parent.getNonexistentChildFile (File::createLegalFileName (file.getFileNameWithoutExtension()), "");
        openSession (StartScreen::settingsFor (*settings, folder.getChildFile (folder.getFileName() + nd::ProjectFolder::extension)));
        toImport = file;
    }

    void openNow (const Session::Settings& x)
    {
        String error;
        double part = 0;
        joining = x.address;
        if (auto opened = Session::open (x, *settings, error, [&] (const String& step) { busy (step, part += 0.08); }))
            showWorkspace (std::move (opened));
        else
            showStart (error);
    }

    void showWorkspace (std::unique_ptr<Session> opened)
    {
        session = std::move (opened);
        session->onBusy = [this] (const String& what, double part) { busy (what, 0.3 + 0.7 * part); };
        auto* w = new Workspace (session);
        w->onLeave = [this] { showStart ({}); };
        w->onSwitch = [this] (const Session::Settings& x) { showStart ({}); openSession (x); };
        w->onOpenOther = [this] (const File& f) { openInstead (f); };
        window->setContentOwned (w, false);
        if (loading != nullptr)
        {
            showLoading ({});
            loading->set (session->isHosting() ? "Opening the tracks" : "Looking for " + (joining.computer.isNotEmpty() ? joining.computer : String ("the host")), 0.3);
        }
        if (loading == nullptr || ! loading->getWantsKeyboardFocus())
            w->grabKeyboardFocus();

        // A file dialog that is just closing still has the keyboard.
        Timer::callAfterDelay (300, [safe = Component::SafePointer<Workspace> (w)]
        {
            if (safe != nullptr && ! safe->hasKeyboardFocus (true) && ModalComponentManager::getInstance()->getNumModalComponents() == 0)
                safe->grabKeyboardFocus();
        });
    }
};

START_JUCE_APPLICATION (TorchApp)
