#include "ShowPage.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int pageWidth = 560, margin = 12;

/** One for the sound and all that is a number, one for the pictures. */
std::vector<File> pluginsBesideTorch()
{
    const auto beside = File::getSpecialLocation (File::currentApplicationFile).getParentDirectory();
   #if JUCE_MAC
    const char* end = ".plugin";
   #else
    const char* end = ".dll";
   #endif
    return { beside.getChildFile (String ("TORCH-TouchDesigner") + end), beside.getChildFile (String ("TORCH-TouchDesigner-Video") + end) };
}

/** Where TouchDesigner looks for plugins of all projects, see https://derivative.ca/UserGuide/Custom_Operators */
File pluginsOfTouchDesigner()
{
   #if JUCE_MAC
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("Application Support/Derivative/TouchDesigner099/Plugins");
   #else
    return File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("Derivative").getChildFile ("Plugins");
   #endif
}

bool isInstalled()
{
    const auto all = pluginsBesideTorch();
    return std::all_of (all.begin(), all.end(), [] (auto& from)
    {
        const auto to = pluginsOfTouchDesigner().getChildFile (from.getFileName());
        return from.exists() && to.exists() && (from.isDirectory() || from.hasIdenticalContentTo (to));
    });
}
}

ShowPage::ShowPage (Session& s) : session (s)
{
    const auto toggle = [this] (look::Button& b, bool Session::ShowSettings::* t)
    {
        addAndMakeVisible (b);
        b.onClick = [this, t]
        {
            auto x = session.showSettings();
            x.*t = ! (x.*t);
            session.setShow (x);
            refresh();
            repaint();
        };
    };
    using Show = Session::ShowSettings;
    toggle (clock, &Show::clock);
    toggle (mixer, &Show::mixer);
    toggle (notes, &Show::notes);
    toggle (on, &Show::on);
    toggle (network, &Show::network);
    toggle (sound, &Show::sound);
    addAndMakeVisible (tracks);
    addAndMakeVisible (install);
    tracks.onClick = [this] { chooseTracks(); };
    install.onClick = [this] { installPlugin(); };
    refresh();
    setSize (pageWidth, 262);
    startTimer (500);
}

void ShowPage::refresh()
{
    const auto lit = [] (look::Button& b, bool x) { b.setToggleState (x, dontSendNotification); };
    const auto x = session.showSettings();
    lit (on, x.on);
    lit (network, x.network);
    lit (sound, x.sound);
    lit (clock, x.clock);
    lit (mixer, x.mixer);
    lit (notes, x.notes);
    int out = 0, all = 0;
    for (auto& t : session.tracksForOthers())
    {
        ++all;
        out += x.without.count (t.id) != 0 ? 1 : 0;
    }
    tracks.setButtonText (out == 0 ? String ("ALL TRACKS") : String (all - out) + " OF " + String (all) + " TRACKS");
}

String ShowPage::status (bool& bad) const
{
    bad = true;
    const auto x = session.showSettings();
    if (told.isNotEmpty())
    {
        bad = toldBad;
        return told;
    }
    if (x.on && session.showIsTaken())
        return "Another TORCH on this computer sends already. Only one can.";
    if (x.on && ! session.isShowing())
        return "The memory for it could not be opened.";
    if (x.on && session.showNet().isTaken())
        return "Another program has the port " + String (showPort) + ", so nothing comes from other computers or as video.";
    bad = false;
    if (session.tracksForOthers().size() > (size_t) ShowFeed::mostTracks() - 1)
        return "Only the first " + String (ShowFeed::mostTracks() - 1) + " tracks and the master are sent.";
    if (isInstalled())
        return "The plugins are installed. In TouchDesigner: Tab, CHOP, TORCH, and for SEE TOUCH in the chat Tab, TOP, TORCH Video.";
    return "The plugins are not installed yet, or they are older ones.";
}

void ShowPage::chooseTracks()
{
    PopupMenu m;
    const SafePointer<ShowPage> safe (this);
    const auto x = session.showSettings();
    m.addItem ("All tracks", true, x.without.empty(), [safe]
    {
        if (safe == nullptr)
            return;
        auto s = safe->session.showSettings();
        s.without.clear();
        safe->session.setShow (s);
        safe->refresh();
    });
    m.addSeparator();
    for (auto& t : session.tracksForOthers())
        m.addItem (t.name, true, x.without.count (t.id) == 0, [safe, id = t.id]
        {
            if (safe == nullptr)
                return;
            auto s = safe->session.showSettings();
            if (s.without.erase (id) == 0)
                s.without.insert (id);
            safe->session.setShow (s);
            safe->refresh();
            safe->chooseTracks();           // usually there is more than one to choose
        });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (tracks));
}

void ShowPage::installPlugin()
{
    const auto folder = pluginsOfTouchDesigner();
    toldBad = true;
    told = {};
    const auto all = pluginsBesideTorch();
    for (auto& from : all)
        if (! from.exists())
            told = from.getFileName() + " has to lie beside TORCH, and it is not there.";
    if (told.isNotEmpty())
        return repaint();
    if (isInstalled())
        toldBad = false;
    else if (! folder.createDirectory())
        told = "The folder cannot be made: " + folder.getFullPathName();
    else
    {
        for (auto& from : all)
            if (const auto to = folder.getChildFile (from.getFileName()); from.isDirectory() ? ! (! to.exists() || to.deleteRecursively()) || ! from.copyDirectoryTo (to)
                                                                                              : ! (to.existsAsFile() && from.hasIdenticalContentTo (to)) && ! from.copyFileTo (to))
                told = "TouchDesigner is using the older one. Close it and press INSTALL PLUGIN again.";
        if (told.isEmpty())
        {
            told = "Installed. Start TouchDesigner again and allow both plugins there. Then: Tab, CHOP, TORCH, or Tab, TOP, TORCH Video.";
            toldBad = false;
        }
    }
    repaint();
}

void ShowPage::resized()
{
    const auto row = [this] (int y, std::initializer_list<look::Button*> all)
    {
        int x = 2 * margin;
        for (auto* b : all)
        {
            const auto w = (int) GlyphArrangement::getStringWidth (look::font (11), b->getButtonText()) + 30;
            b->setBounds (x, y, w, 24);
            x += w + 6;
        }
        juce::ignoreUnused (this);
    };
    row (54, { &on, &network });
    row (88, { &sound, &notes, &clock, &mixer });
    tracks.setBounds (2 * margin, 122, 170, 24);
    install.setBounds (2 * margin, 176, 150, 26);
}

void ShowPage::paint (Graphics& g)
{
    g.fillAll (look::background);
    look::drawPanel (g, getLocalBounds().reduced (margin).toFloat());
    g.setColour (look::lit);
    g.fillEllipse ((float) margin + 14, (float) margin + 17, 6, 6);
    g.setColour (look::text);
    g.setFont (look::font (12));
    g.drawText ("TOUCHDESIGNER", margin + 28, margin + 10, 400, 20, Justification::left);

    bool bad = false;
    const auto s = status (bad);
    g.setFont (look::font (11, false));
    g.setColour (bad ? look::red : look::dim);
    if (session.showSettings().network)
    {
        const auto all = ShowNet::addresses();
        const auto n = session.showNet().getReaders() + session.showNet().getCameras();
        g.setColour (look::text);
        g.drawText (all.isEmpty() ? String ("This computer is in no network.") : "Address in the plugin there: " + all.joinIntoString (" or ") + (n > 0 ? "      " + String (n) + " CONNECTED" : String()),
                    2 * margin, 150, getWidth() - 4 * margin, 20, Justification::left);
        g.setColour (bad ? look::red : look::dim);
    }
    g.drawFittedText (s, 2 * margin, 208, getWidth() - 4 * margin, 34, Justification::topLeft, 2);
}
