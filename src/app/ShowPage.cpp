#include "ShowPage.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int pageWidth = 560, margin = 12;

File pluginBesideTorch()
{
    const auto beside = File::getSpecialLocation (File::currentApplicationFile).getParentDirectory();
   #if JUCE_MAC
    return beside.getChildFile ("TORCH-TouchDesigner.plugin");
   #else
    return beside.getChildFile ("TORCH-TouchDesigner.dll");
   #endif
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
    const auto from = pluginBesideTorch(), to = pluginsOfTouchDesigner().getChildFile (from.getFileName());
    return from.exists() && to.exists() && (from.isDirectory() || from.hasIdenticalContentTo (to));
}
}

ShowPage::Field::Field (const String& tip, bool onlyNumbers)
{
    setEditable (true);
    setFont (look::font (12));
    setJustificationType (Justification::centred);
    setColour (backgroundColourId, look::background);
    setColour (outlineColourId, look::dim.withAlpha (0.35f));
    setTooltip (tip);
    onEditorShow = [this, onlyNumbers]
    {
        if (auto* e = getCurrentTextEditor())
            e->setInputRestrictions (onlyNumbers ? 5 : 100, onlyNumbers ? "0123456789" : String());
    };
}

ShowPage::ShowPage (Session& s, For f) : session (s), purpose (f)
{
    const auto toggle = [this] (look::Button& b, bool OscLink::Settings::* o, bool Session::ShowSettings::* t)
    {
        addAndMakeVisible (b);
        b.onClick = [this, o, t]
        {
            if (purpose == For::osc)
            {
                auto x = session.oscSettings();
                x.*o = ! (x.*o);
                session.setOsc (x);
            }
            else
            {
                auto x = session.showSettings();
                x.*t = ! (x.*t);
                session.setShow (x);
            }
            refresh();
            repaint();
        };
    };
    using Osc = OscLink::Settings;
    using Show = Session::ShowSettings;
    toggle (clock, &Osc::clock, &Show::clock);
    toggle (mixer, &Osc::mixer, &Show::mixer);
    toggle (notes, &Osc::notes, &Show::notes);
    if (purpose == For::osc)
    {
        toggle (receive, &Osc::receives, nullptr);
        toggle (send, &Osc::sends, nullptr);
        toggle (levels, &Osc::levels, nullptr);
        for (auto* c : { &portIn, &portOut, &address })
        {
            addAndMakeVisible (c);
            c->onTextChange = [this]
            {
                auto x = session.oscSettings();
                const auto port = [] (const Label& l, int old) { const auto v = l.getText().getIntValue(); return v > 0 && v < 65536 ? v : old; };
                x.portIn = port (portIn, x.portIn);
                x.portOut = port (portOut, x.portOut);
                if (const auto a = address.getText().trim(); a.isNotEmpty())
                    x.address = a;
                session.setOsc (x);
                refresh();
                repaint();
            };
        }
    }
    else
    {
        toggle (on, nullptr, &Show::on);
        toggle (sound, nullptr, &Show::sound);
        addAndMakeVisible (tracks);
        addAndMakeVisible (install);
        tracks.onClick = [this] { chooseTracks(); };
        install.onClick = [this] { installPlugin(); };
    }
    refresh();
    setSize (pageWidth, purpose == For::osc ? 372 : 262);
    startTimer (500);
}

void ShowPage::refresh()
{
    const auto show = [] (Label& l, const String& t) { if (! l.isBeingEdited()) l.setText (t, dontSendNotification); };
    const auto lit = [] (look::Button& b, bool x) { b.setToggleState (x, dontSendNotification); };
    if (purpose == For::osc)
    {
        const auto x = session.oscSettings();
        lit (receive, x.receives);
        lit (send, x.sends);
        lit (clock, x.clock);
        lit (mixer, x.mixer);
        lit (levels, x.levels);
        lit (notes, x.notes);
        show (portIn, String (x.portIn));
        show (portOut, String (x.portOut));
        show (address, x.address);
        return;
    }
    const auto x = session.showSettings();
    lit (on, x.on);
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
    if (purpose == For::osc)
    {
        const auto p = session.oscProblem();
        bad = p.isNotEmpty();
        return p;
    }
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
    bad = false;
    if (session.tracksForOthers().size() > (size_t) ShowFeed::mostTracks() - 1)
        return "Only the first " + String (ShowFeed::mostTracks() - 1) + " tracks and the master are sent.";
    if (isInstalled())
        return "The plugin is installed. In TouchDesigner: Tab, CHOP, TORCH.";
    return "The plugin is not installed yet, or it is an older one.";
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
    const auto from = pluginBesideTorch(), folder = pluginsOfTouchDesigner(), to = folder.getChildFile (from.getFileName());
    toldBad = true;
    if (! from.exists())
        told = from.getFileName() + " has to lie beside TORCH, and it is not there.";
    else if (isInstalled())
    {
        told = {};
        toldBad = false;
    }
    else if (! folder.createDirectory())
        told = "The folder cannot be made: " + folder.getFullPathName();
    else if (from.isDirectory() ? ! (! to.exists() || to.deleteRecursively()) || ! from.copyDirectoryTo (to) : ! from.copyFileTo (to))
        told = "TouchDesigner is using the older one. Close it and press INSTALL PLUGIN again.";
    else
    {
        told = "Installed. Start TouchDesigner again and allow the plugin there. Then: Tab, CHOP, TORCH.";
        toldBad = false;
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
    if (purpose == For::osc)
    {
        receive.setBounds (2 * margin, 54, 90, 24);
        portIn.setBounds (170, 54, 70, 24);
        send.setBounds (2 * margin, 88, 90, 24);
        address.setBounds (170, 88, 190, 24);
        portOut.setBounds (420, 88, 70, 24);
        row (122, { &clock, &mixer, &levels, &notes });
        return;
    }
    row (54, { &on });
    row (88, { &sound, &notes, &clock, &mixer });
    tracks.setBounds (2 * margin, 122, 170, 24);
    install.setBounds (2 * margin, 176, 150, 26);
}

void ShowPage::paint (Graphics& g)
{
    g.fillAll (look::background);
    look::drawPanel (g, getLocalBounds().reduced (margin).toFloat());
    g.setColour (look::orange);
    g.fillEllipse ((float) margin + 14, (float) margin + 17, 6, 6);
    g.setColour (look::text);
    g.setFont (look::font (12));
    g.drawText (purpose == For::osc ? "OSC" : "TOUCHDESIGNER ON THIS COMPUTER", margin + 28, margin + 10, 400, 20, Justification::left);

    bool bad = false;
    const auto s = status (bad);
    g.setFont (look::font (11, false));
    if (purpose == For::osc)
    {
        g.setColour (look::dim);
        g.drawText ("PORT", 128, 54, 40, 24, Justification::centredLeft);
        g.drawText ("TO", 128, 88, 40, 24, Justification::centredLeft);
        g.drawText ("PORT", 378, 88, 40, 24, Justification::centredLeft);
        g.setColour (bad ? look::red : look::dim);
        g.drawText (s, 2 * margin, 152, getWidth() - 4 * margin, 18, Justification::centredLeft);
        g.setColour (look::dim);
        g.drawFittedText ("/torch/play  1 or 0      /torch/record  1 or 0      /torch/stop      /torch/bpm  120\n"
                          "/torch/beat  quarter notes from the beginning      /torch/seconds      /torch/bar\n"
                          "/torch/track/1/volume  dB      pan  -1 to 1      mute  solo  rec  1 or 0\n"
                          "/torch/master/volume  dB\n"
                          "A track also goes by its name: /torch/track/Vox/mute\n\n"
                          "Only sent: /torch/track/1/name, level (dB), note (number, velocity), cc (number, value), bend.\n"
                          "/torch/refresh sends everything again.",
                          2 * margin, 178, getWidth() - 4 * margin, getHeight() - 178 - 2 * margin, Justification::topLeft, 12);
        return;
    }
    g.setColour (bad ? look::red : look::dim);
    g.drawFittedText (s, 2 * margin, 208, getWidth() - 4 * margin, 34, Justification::topLeft, 2);
}
