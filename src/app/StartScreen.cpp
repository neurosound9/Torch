#include "StartScreen.h"
#include "NameGuard.h"
#include "Touch.h"

using namespace juce;

class StartScreen::RecentList : public Component, public TooltipClient
{
public:
    explicit RecentList (StartScreen& s) : owner (s)       { refresh(); }

    void refresh()
    {
        rows.clear();
        for (auto& r : RecentProject::load (owner.settings))
            rows.push_back ({ r, r.file.existsAsFile() });
        setSize (jmax (1, getWidth()), jmax (1, (int) rows.size() * rowHeight));
        repaint();
    }
    bool isEmpty() const                    { return rows.empty(); }

    void paint (Graphics& g) override
    {
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            auto& [r, here] = rows[(size_t) i];
            auto area = Rectangle<int> (0, i * rowHeight, getWidth(), rowHeight - 4);
            const bool usable = here || r.invite.isNotEmpty();
            if (i == over && usable)
            {
                g.setColour (look::text.withAlpha (0.07f));
                g.fillRoundedRectangle (area.toFloat(), 4);
            }
            area.reduce (12, 6);
            const auto when = Time (r.opened);
            const auto date = when.formatted (Time::getCurrentTime().getYear() == when.getYear() ? "%d.%m. %H:%M" : "%d.%m.%Y");
            if (r.invite.isNotEmpty())
            {
                // somebody else's: with them, or without
                button (g, joinIn (i), "JOIN", look::green, i == over && overPart == Part::join);
                if (here)
                    button (g, copyIn (i), "MY COPY", look::text, i == over && overPart == Part::copy);
                area.setRight (copyIn (i).getX() - 8);
            }
            g.setColour (usable ? look::text : look::faint);
            g.setFont (look::font (14.0f));
            auto top = area.removeFromTop (18);
            g.drawText (r.title, r.invite.isEmpty() ? top.withTrimmedRight (110) : top, Justification::centredLeft);
            g.setFont (look::font (11.0f, false));
            g.setColour (look::dim);
            if (r.invite.isEmpty())
                g.drawText (date, top, Justification::centredRight);
            const auto where = r.invite.isNotEmpty() ? date + "  from " + placeOf (r.invite) + (! here || r.missing < 0 ? String() : r.missing == 0 ? ". All files are here" : ". " + String (r.missing) + (r.missing == 1 ? " file is" : " files are") + " still missing here")
                             : here ? r.file.getParentDirectory().getFullPathName() : "Not found: " + r.file.getParentDirectory().getFullPathName();
            g.drawText (where, area, Justification::centredLeft);
        }
    }

    void mouseMove (const MouseEvent& e) override       { setOver (e.y / rowHeight, partAt (e.getPosition())); }
    void mouseExit (const MouseEvent&) override         { setOver (-1, Part::row); }

    String getTooltip() override
    {
        const auto at = getMouseXYRelative();
        const auto i = at.y / rowHeight;
        if (! isPositiveAndBelow (i, (int) rows.size()) || rows[(size_t) i].first.invite.isEmpty())
            return {};
        return partAt (at) == Part::copy ? "Opens what you have of it on this computer, without the colleague. What you change there stays with you"
                                         : "Joins the colleague again. Only what has changed since then is fetched";
    }

    void mouseUp (const MouseEvent& e) override
    {
        const auto i = e.y / rowHeight;
        if (e.mouseWasDraggedSinceMouseDown() || ! isPositiveAndBelow (i, (int) rows.size()))
            return;
        const auto [r, here] = rows[(size_t) i];
        if (e.mods.isPopupMenu())
            return showMenu (r, here);
        if (r.invite.isNotEmpty() && here && partAt (e.getPosition()) == Part::copy)
            owner.open (r.file);
        else if (r.invite.isNotEmpty())
        {
            owner.invite.setText (r.invite, false);
            owner.joinInvite();
        }
        else if (here)      owner.open (r.file);
        else                owner.showProblem ("This project is not there any more. If you moved it, use OPEN");
    }

private:
    static constexpr int rowHeight = 50;
    StartScreen& owner;
    std::vector<std::pair<RecentProject, bool>> rows;

    static String placeOf (const String& invite)
    {
        nd::ServerAddress a;
        nd::readInvite (invite, a);
        return a.computer.isNotEmpty() ? a.computer : a.host;
    }
    enum class Part { row, join, copy };
    int over = -1;
    Part overPart = Part::row;

    Rectangle<int> joinIn (int i) const     { return { getWidth() - 64, i * rowHeight + 10, 56, 26 }; }
    Rectangle<int> copyIn (int i) const     { return joinIn (i).translated (-84, 0).withWidth (78); }
    Part partAt (Point<int> p) const
    {
        const auto i = p.y / rowHeight;
        return joinIn (i).contains (p) ? Part::join : copyIn (i).contains (p) ? Part::copy : Part::row;
    }
    static void button (Graphics& g, Rectangle<int> r, const String& text, Colour c, bool lit)
    {
        g.setColour (c.withAlpha (lit ? 0.2f : 0.06f));
        g.fillRoundedRectangle (r.toFloat(), 3);
        g.setColour (c.withAlpha (lit ? 1.0f : 0.8f));
        g.drawRoundedRectangle (r.toFloat().reduced (0.5f), 3, 1);
        g.setFont (look::font (11.0f));
        g.drawText (text, r, Justification::centred);
    }

    void setOver (int i, Part p)
    {
        if (std::exchange (over, i) != i || overPart != p)
            repaint();
        overPart = p;
        setMouseCursor (isPositiveAndBelow (i, (int) rows.size()) ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
    }

    void showMenu (const RecentProject& r, bool here)
    {
        PopupMenu m;
        if (r.invite.isNotEmpty())
            m.addItem ("Open my copy, without the colleague", here, false, [this, r] { owner.open (r.file); });
        m.addItem ("Show the folder", here, false, [r] { r.file.revealToUser(); });
        m.addItem ("Take off this list", [this, r]
        {
            RecentProject::remove (owner.settings, r.file);
            refresh();
            owner.repaint();
        });
        m.showMenuAsync (touch::menuHere().withDeletionCheck (*this));
    }
};

/** What colleagues have open in the same network, by the names of their computers. */
class StartScreen::NetworkList : public Component
{
public:
    explicit NetworkList (StartScreen& s) : owner (s) {}

    void refresh()
    {
        auto now = owner.nearby.get();
        const auto asked = owner.knock != nullptr ? owner.knock->project.id : String();
        const auto same = [] (auto& a, auto& b) { return a.id == b.id && a.title == b.title && a.host == b.host; };
        if (std::equal (rows.begin(), rows.end(), now.begin(), now.end(), same) && asked == asking)
            return;
        rows = std::move (now);
        asking = asked;
        setSize (jmax (1, getWidth()), jmax (1, (int) rows.size() * rowHeight));
        repaint();
    }
    bool isEmpty() const                    { return rows.empty(); }

    void paint (Graphics& g) override
    {
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            auto& r = rows[(size_t) i];
            auto area = Rectangle<int> (0, i * rowHeight, getWidth(), rowHeight - 4);
            g.setColour ((i == over ? look::text : look::green).withAlpha (0.07f));
            g.fillRoundedRectangle (area.toFloat(), 4);
            area.reduce (12, 6);
            auto top = area.removeFromTop (18);
            const auto button = buttonIn (area.withTop (top.getY())).toFloat();
            g.setColour (r.id == asking ? look::orange : look::green);
            g.drawRoundedRectangle (button, 3, 1);
            g.setFont (look::font (11.0f));
            g.drawText (r.id == asking ? "CANCEL" : "JOIN", button, Justification::centred);
            g.setColour (look::text);
            g.setFont (look::font (14.0f));
            g.drawText (r.title, top.withTrimmedRight (84), Justification::centredLeft);
            g.setColour (r.id == asking ? look::orange : look::dim);
            g.setFont (look::font (11.0f, false));
            g.drawText (r.id == asking ? "Waiting until " + r.person + " presses LET IN on " + r.computer
                                       : r.person + ", on the computer " + r.computer + (r.computer == nd::thisComputer() ? " (this one)" : ""),
                        area.withTrimmedRight (84), Justification::centredLeft);
        }
    }

    void mouseMove (const MouseEvent& e) override       { setOver (e.y / rowHeight); }
    void mouseExit (const MouseEvent&) override         { setOver (-1); }
    void mouseUp (const MouseEvent& e) override
    {
        const auto i = e.y / rowHeight;
        if (! e.mouseWasDraggedSinceMouseDown() && isPositiveAndBelow (i, (int) rows.size()))
            owner.ask (rows[(size_t) i]);
    }

private:
    static constexpr int rowHeight = 50;
    StartScreen& owner;
    std::vector<nd::NearbyProject> rows;
    String asking;
    static Rectangle<int> buttonIn (Rectangle<int> row)     { return row.removeFromRight (74).withSizeKeepingCentre (74, 26); }
    int over = -1;

    void setOver (int i)
    {
        if (std::exchange (over, i) != i)
            repaint();
        setMouseCursor (isPositiveAndBelow (i, (int) rows.size()) ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
    }
};

//==============================================================================
StartScreen::StartScreen (PropertiesFile& p) : settings (p)
{
    for (auto* e : std::initializer_list<TextEditor*> { &name, &invite })
    {
        e->setFont (look::font (14.0f, false));
        e->setIndents (10, 9);
        addAndMakeVisible (e);
    }
    name.setText (settings.getValue ("name", SystemStats::getFullUserName()), false);
    invite.setText (settings.getValue ("invite"), false);
    invite.setTextToShowWhenEmpty ("Paste the invite you got", look::faint);
    invite.onReturnKey = [this] { joinInvite(); };

    create.onClick = [this] { newProject(); };
    openOther.onClick = [this] { chooseProject(); };
    join.onClick = [this] { joinInvite(); };
    place.onClick = [this] { choosePlace(); };
    // until it is chosen here, it is the folder that was used the last time
    if (! settings.containsKey ("projectsFolder") && settings.containsKey ("projects"))
        settings.setValue ("projectsFolder", settings.getValue ("projects"));
    for (auto* b : { &create, &openOther, &join, &place })
    {
        b->setColour (TextButton::textColourOffId, look::text);
        addAndMakeVisible (b);
    }
    recent = std::make_unique<RecentList> (*this);
    viewport.setViewedComponent (recent.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);
    network = std::make_unique<NetworkList> (*this);
    networkView.setViewedComponent (network.get(), false);
    networkView.setScrollBarsShown (true, false);
    networkView.setScrollBarThickness (8);
    addAndMakeVisible (networkView);
    startTimer (250);
    torch.set (true);
}

String StartScreen::hostPassword (PropertiesFile& p)
{
    if (p.getValue ("hostPassword").isEmpty())
    {
        p.setValue ("hostPassword", nd::randomChallenge().substring (0, 16));
        p.saveIfNeeded();
    }
    return p.getValue ("hostPassword");
}

Session::Settings StartScreen::settingsFor (PropertiesFile& p, File file)
{
    if (file.getParentDirectory().getFileName() == "Backups")
    {
        const auto beside = file.getParentDirectory().getSiblingFile (file.getFileName());
        if (beside.existsAsFile() || file.copyFileTo (beside))
            file = beside;
    }
    Session::Settings s;
    s.userName = p.getValue ("name", SystemStats::getLogonName());
    s.hostFolder = file.getParentDirectory();
    s.project = file;
    s.address.password = hostPassword (p);
    return s;
}

void StartScreen::showProblem (const String& s)
{
    problem = s;
    repaint();
}

/** False if it cannot go on now. If only the password for the name is missing, "again" follows once it is there. */
bool StartScreen::storeName (std::function<void()> again)
{
    const auto n = name.getText().trim();
    if (n.isEmpty())
    {
        showProblem ("Enter your name first");
        return false;
    }
    if (nameGuard::isTaken (n) && ! nameGuard::isKnownHere (settings))
    {
        nameGuard::check (settings, n, [safe = SafePointer<StartScreen> (this), again] { if (safe != nullptr) again(); });
        return false;
    }
    settings.setValue ("name", n);
    settings.saveIfNeeded();
    return true;
}

/** Where the last project lies, among others. */
File StartScreen::lastFolder() const
{
    const File last (settings.getValue ("projects", File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Torch").getFullPathName()));
    last.createDirectory();
    return last.isDirectory() ? last : File::getSpecialLocation (File::userMusicDirectory);
}

void StartScreen::open (const File& file)
{
    if (! storeName ([this, file] { open (file); }))
        return;
    settings.setValue ("projects", file.getParentDirectory().getParentDirectory().getFullPathName());
    settings.saveIfNeeded();
    if (onOpen) onOpen (settingsFor (settings, file));
}

void StartScreen::newProject()
{
    if (! storeName ([this] { newProject(); }))
        return;
    const auto parent = Session::projectsFolder (settings);
    if (! parent.createDirectory())
        return showProblem ("The folder for new projects is not there now: " + parent.getFullPathName() + ". Click CHANGE and choose another");
    chooser = std::make_unique<FileChooser> ("Name of the new project. It gets a folder of its own", parent.getNonexistentChildFile ("New Song", ""));
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c)
    {
        if (c.getResult() == File())
            return;
        auto folder = c.getResult();
        if (folder.hasFileExtension (nd::ProjectFolder::extension))
            folder = folder.withFileExtension ("");
        if (folder.exists() && (! folder.isDirectory() || folder.getNumberOfChildFiles (File::findFilesAndDirectories) > 0))
            return showProblem ("There is already something called " + folder.getFileName() + ". Choose another name");
        open (folder.getChildFile (folder.getFileName() + nd::ProjectFolder::extension));
    });
}

void StartScreen::choosePlace()
{
    chooser = std::make_unique<FileChooser> ("Folder for new projects", Session::projectsFolder (settings));
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& c)
    {
        const auto folder = c.getResult();
        if (folder == File())
            return;
        if (nd::ProjectFolder::projectFileIn (folder).existsAsFile())
            return showProblem ("This is the folder of one project. Choose the folder around it");
        if (! folder.createDirectory() || ! folder.hasWriteAccess())
            return showProblem ("TORCH cannot write into this folder. Choose another");
        settings.setValue ("projectsFolder", folder.getFullPathName());
        settings.saveIfNeeded();
        showProblem ({});
    });
}

void StartScreen::chooseProject()
{
    if (! storeName ([this] { chooseProject(); }))
        return;
    chooser = std::make_unique<FileChooser> ("Open a project", lastFolder(), String ("*") + nd::ProjectFolder::extension);
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c)
    {
        if (c.getResult().existsAsFile())
            open (c.getResult());
    });
}

void StartScreen::ask (const nd::NearbyProject& p)
{
    if (knock != nullptr && knock->project.id == p.id)
        knock.reset();              // a second click takes it back
    else if (storeName ([this, p] { ask (p); }))
    {
        showProblem ({});
        knock = std::make_unique<nd::Knock> (p, settings.getValue ("name"));
    }
    network->refresh();
}

bool StartScreen::keyPressed (const KeyPress& k)
{
    if (k != KeyPress::escapeKey || knock == nullptr)
        return false;
    knock.reset();
    network->refresh();
    return true;
}

void StartScreen::timerCallback()
{
    const bool wasEmpty = network->isEmpty();
    network->refresh();
    if (network->isEmpty() != wasEmpty)
        repaint();
    using State = nd::Knock::State;
    if (knock == nullptr || knock->getState() == State::asking)
        return;

    const auto k = std::move (knock);
    network->refresh();
    switch (k->getState())
    {
        case State::letIn:          joinAt (k->getAddress()); break;
        case State::declined:       showProblem (k->project.person + " did not let you in"); break;
        case State::wrongVersion:   showProblem ("There is another version of TORCH on " + k->project.computer + ". Install the same version on both"); break;
        case State::failed:
        case State::asking:         showProblem (k->project.computer + " is there, but TORCH on it cannot be reached. Allow TORCH in the Windows firewall of that computer"); break;
    }
}

void StartScreen::joinAt (const nd::ServerAddress& a)
{
    Session::Settings s;
    s.address = a;
    s.userName = settings.getValue ("name");
    if (onOpen) onOpen (s);
}

void StartScreen::joinInvite()
{
    nd::ServerAddress address;
    if (! storeName ([this] { joinInvite(); }))
        return;
    const auto r = nd::readInvite (invite.getText(), address);
    if (r != nd::InviteProblem::none)
    {
        showProblem (r == nd::InviteProblem::cutOff
                        ? "A part of this invite is missing. Copy it again on the other computer, all of it"
                        : "This is not an invite. Click the torch in TORCH on the computer where the project is open, and paste here what it copies");
        return;
    }
    settings.setValue ("invite", invite.getText().trim());
    settings.saveIfNeeded();
    joinAt (address);
}

void StartScreen::paint (Graphics& g)
{
    g.fillAll (look::background);
    auto b = box();
    look::drawPanel (g, b.toFloat());
    torch.draw (g, torchArea().toFloat());
    b.reduce (32, 28);
    look::drawLogo (g, b.removeFromTop (34), 24);

    g.setFont (look::font (10));
    g.setColour (look::dim);
    g.drawText ("YOUR NAME", name.getBounds().translated (0, -18).withHeight (14), Justification::left);
    g.drawText ("OR JOIN WITH AN INVITE", invite.getBounds().translated (0, -18).withHeight (14), Justification::left);
    g.drawText ("RECENT PROJECTS", viewport.getBounds().translated (12, -18).withHeight (14), Justification::left);
    g.drawText ("OPEN IN YOUR NETWORK NOW", networkView.getBounds().translated (12, -18).withHeight (14), Justification::left);
    if (network->isEmpty())
    {
        g.setColour (look::faint);
        g.setFont (look::font (13, false));
        g.drawFittedText ("Open the project on the other computer. It appears here by itself, if both are in the same network. From elsewhere, use an invite",
                          networkView.getBounds().withHeight (40).withTrimmedLeft (12), Justification::centredLeft, 2);
    }
    if (recent->isEmpty())
    {
        g.setColour (look::faint);
        g.setFont (look::font (13, false));
        g.drawText ("The projects you open will be here", viewport.getBounds().withHeight (40).withTrimmedLeft (12), Justification::centredLeft);
    }

    g.setColour (look::dim);
    g.setFont (look::font (11.0f, false));
    // of a long path the end says more
    auto path = Session::projectsFolder (settings).getFullPathName();
    while (path.length() > 8 && GlyphArrangement::getStringWidth (look::font (11.0f, false), "New projects: " + path) > (float) placeText.getWidth())
        path = "..." + path.substring (path.startsWith ("...") ? 4 : 1);
    g.drawText ("New projects: " + path, placeText, Justification::centredLeft);

    g.setColour (look::red);
    g.setFont (look::font (13, false));
    g.drawFittedText (problem, invite.getBounds().withY (invite.getBottom() + 12).withSize (320, 90), Justification::topLeft, 5);
}

void StartScreen::resized()
{
    auto b = box().reduced (32, 28);
    b.removeFromTop (34 + 34);
    auto left = b.removeFromLeft (320);
    b.removeFromLeft (28);
    networkView.setBounds (b.removeFromTop (100));
    network->setSize (networkView.getMaximumVisibleWidth(), network->getHeight());
    b.removeFromTop (34);
    viewport.setBounds (b);
    recent->setSize (viewport.getMaximumVisibleWidth(), recent->getHeight());

    name.setBounds (left.removeFromTop (36));
    left.removeFromTop (16);
    create.setBounds (left.removeFromTop (40));
    left.removeFromTop (6);
    placeText = left.removeFromTop (24);
    place.setBounds (placeText.removeFromRight (70));
    placeText.removeFromRight (8);
    left.removeFromTop (12);
    openOther.setBounds (left.removeFromTop (40));
    left.removeFromTop (40);
    auto row = left.removeFromTop (36);
    join.setBounds (row.removeFromRight (84));
    row.removeFromRight (8);
    invite.setBounds (row);
}
