#include "PadBrowser.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr const char* carriedAs = "sounds:";
constexpr int mostFound = 500;

bool fits (const File& f, bool presets)     { return presets ? Session::isRack (f) : Session::isSound (f); }
}

PadBrowser::PadBrowser (Session& s) : session (s)
{
    for (auto& path : StringArray::fromLines (session.preference ("padFavourites")))
        if (path.isNotEmpty())
            starred.insert (path);
    const auto last = session.preference ("padBrowser");
    pages.set (last == "sounds" ? sounds : last == "favourites" ? favourites : presets);
    pages.onChange = [this] (int p)
    {
        session.setPreference ("padBrowser", p == sounds ? "sounds" : p == favourites ? "favourites" : "presets");
        search.clear();
        refresh();
    };
    up.onClick = [this] { go (folder().getParentDirectory()); };
    place.onClick = [this] { choosePlace(); };
    save.onClick = [this] { if (onSave) onSave(); };
    search.setTextToShowWhenEmpty ("Search", look::faint);
    search.setFont (look::font (12, false));
    search.onTextChange = [this] { refresh(); };
    search.onEscapeKey = [this] { search.clear(); refresh(); };
    list.setRowHeight (20);
    list.setMultipleSelectionEnabled (true);
    list.setColour (ListBox::backgroundColourId, look::panelDark);
    for (auto* c : std::initializer_list<Component*> { &pages, &up, &place, &search, &list, &save })
        addAndMakeVisible (c);
    refresh();
}

PadBrowser::~PadBrowser()
{
    ++*order;
    looking.removeAllJobs (true, 10000);
}

File PadBrowser::folder() const
{
    if (pages.get() == presets)
    {
        const File last (session.preference ("rackPlace"));
        return last.isDirectory() ? last : session.rackFolder();
    }
    const File last (session.preference ("padFolder"));
    return last.isDirectory() ? last : File::getSpecialLocation (File::userMusicDirectory);
}

void PadBrowser::go (const File& f)
{
    if (! f.isDirectory())
        return;
    session.setPreference (pages.get() == presets ? "rackPlace" : "padFolder", f.getFullPathName());
    search.clear();
    refresh();
}

void PadBrowser::show (const File& f)
{
    marked = f;
    pages.set (presets);
    session.setPreference ("rackPlace", f.getParentDirectory().getFullPathName());
    search.clear();
    refresh();
}

/** Folders can be large or slow: they are read beside the window. With a text all folders below are looked through. */
void PadBrowser::refresh()
{
    const auto where = folder();
    place.setButtonText (where.getFileName().isNotEmpty() ? where.getFileName().toUpperCase() : where.getFullPathName());
    place.setTooltip (where.getFullPathName() + ". Click for another folder");
    up.setEnabled (where.getParentDirectory() != where);
    save.setVisible (pages.get() == presets);
    up.setVisible (pages.get() != favourites);
    place.setVisible (pages.get() != favourites);
    resized();
    const auto mine = ++*order;
    if (pages.get() == favourites)
    {
        files.clear();
        const auto words = StringArray::fromTokens (search.getText().trim(), true);
        for (auto& path : starred)
            if (std::all_of (words.begin(), words.end(), [&] (auto& w) { return path.containsIgnoreCase (w); }))
                files.add (File (path));
        struct ByName { static int compareElements (const File& a, const File& b) { return a.getFileName().compareNatural (b.getFileName()); } } byName;
        files.sort (byName);
        busy = false;
        list.updateContent();
        list.deselectAllRows();
        return repaint();
    }
    busy = true;
    looking.addJob ([safe = SafePointer<PadBrowser> (this), counts = order, mine, where, words = StringArray::fromTokens (search.getText().trim(), true), wantPresets = pages.get() == presets]
    {
        Array<File> folders, found;
        for (const auto& e : RangedDirectoryIterator (where, ! words.isEmpty(), "*", File::findFilesAndDirectories | File::ignoreHiddenFiles, File::FollowSymlinks::noCycles))
        {
            if (*counts != mine)
                return;
            const auto f = e.getFile();
            if (e.isDirectory())
            {
                if (words.isEmpty())
                    folders.add (f);
            }
            else if (fits (f, wantPresets) && std::all_of (words.begin(), words.end(), [&] (auto& w) { return f.getRelativePathFrom (where).containsIgnoreCase (w); }))
                found.add (f);
            if (found.size() >= (words.isEmpty() ? 20000 : mostFound))
                break;
        }
        struct ByName { static int compareElements (const File& a, const File& b) { return a.getFileName().compareNatural (b.getFileName()); } } byName;
        folders.sort (byName);
        found.sort (byName);
        folders.addArray (found);
        MessageManager::callAsync ([safe, counts, mine, folders]
        {
            if (safe == nullptr || *counts != mine)
                return;
            safe->busy = false;
            safe->files = folders;
            safe->list.updateContent();
            safe->list.deselectAllRows();
            if (const auto row = folders.indexOf (safe->marked); row >= 0)
                safe->list.selectRow (row);
            safe->repaint();
        });
    });
}

void PadBrowser::star (const File& f)
{
    if (starred.erase (f.getFullPathName()) == 0)
        starred.insert (f.getFullPathName());
    StringArray all;
    for (auto& s : starred)
        all.add (s);
    session.setPreference ("padFavourites", all.joinIntoString ("\n"));
    if (pages.get() == favourites)
        refresh();
    else
        list.repaint();
}

File PadBrowser::neighbour (const File& sound, int direction)
{
    auto all = sound.getParentDirectory().findChildFiles (File::findFiles | File::ignoreHiddenFiles, false);
    all.removeIf ([] (auto& f) { return ! Session::isSound (f); });
    struct ByName { static int compareElements (const File& a, const File& b) { return a.getFileName().compareNatural (b.getFileName()); } } byName;
    all.sort (byName);
    const auto i = all.indexOf (sound);
    if (all.isEmpty() || (i >= 0 && all.size() == 1))
        return {};
    return i < 0 ? all[direction > 0 ? 0 : all.size() - 1] : all[(i + direction + all.size()) % all.size()];
}

void PadBrowser::choosePlace()
{
    PopupMenu m;
    const auto to = [this] (const File& f) { return [this, f] { go (f); }; };
    if (pages.get() == presets)
        m.addItem ("My presets", true, folder() == session.rackFolder(), [this] { session.rackFolder().createDirectory(); go (session.rackFolder()); });
    else
    {
        m.addItem ("Audio of this project", to (session.folder().folder ("Audio")));
        m.addItem ("Music", to (File::getSpecialLocation (File::userMusicDirectory)));
    }
    m.addItem ("Desktop", to (File::getSpecialLocation (File::userDesktopDirectory)));
    PopupMenu drives;
    Array<File> roots;
    File::findFileSystemRoots (roots);
    for (auto& r : roots)
        drives.addItem (r.getFullPathName(), to (r));
    if (roots.size() > 1)
        m.addSubMenu ("Drives", drives);
    m.addSeparator();
    m.addItem ("Choose a folder...", [this]
    {
        chooser = std::make_unique<FileChooser> ("A folder to look into", folder());
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& c) { if (c.getResult() != File()) go (c.getResult()); });
    });
    if (folder().isDirectory())
        m.addItem ("Show in the file manager", [this] { folder().revealToUser(); });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (place).withDeletionCheck (*this));
}

void PadBrowser::resized()
{
    auto r = getLocalBounds().reduced (8);
    pages.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);
    if (place.isVisible())
    {
        auto row = r.removeFromTop (20);
        up.setBounds (row.removeFromLeft (32));
        row.removeFromLeft (4);
        place.setBounds (row);
        r.removeFromTop (6);
    }
    search.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);
    if (save.isVisible())
    {
        save.setBounds (r.removeFromBottom (22));
        r.removeFromBottom (6);
    }
    list.setBounds (r);
}

void PadBrowser::paint (Graphics& g)
{
    look::drawPanel (g, getLocalBounds().toFloat(), look::panel);
}

void PadBrowser::paintListBoxItem (int row, Graphics& g, int w, int h, bool chosen)
{
    if (! isPositiveAndBelow (row, files.size()))
        return;
    const auto& f = files.getReference (row);
    if (chosen)
        g.fillAll (look::control);
    const bool sound = Session::isSound (f), preset = ! sound && Session::isRack (f);
    const auto icon = Rectangle<float> (6, (float) h / 2 - 5, 11, 10);
    if (preset)
    {
        g.setColour (look::lit);
        for (int i = 0; i < 4; ++i)
            g.fillRoundedRectangle (icon.getX() + (float) (i % 2) * 5.5f, icon.getY() + (float) (i / 2) * 5.5f, 4.5f, 4.5f, look::corner);
    }
    else if (sound)
    {
        g.setColour (look::lit);
        const float tall[] { 0.4f, 1, 0.6f, 0.3f };
        for (int i = 0; i < 4; ++i)
            g.fillRect (Rectangle<float> (2, 10 * tall[i]).withCentre ({ icon.getX() + 1 + (float) i * 3, icon.getCentreY() }));
    }
    else
    {
        g.setColour (look::dim);
        g.fillRoundedRectangle (icon.withTrimmedTop (2), look::corner);
        g.fillRoundedRectangle (icon.withWidth (5).withHeight (4), look::corner);
    }
    g.setColour (chosen ? look::text : look::text.withAlpha (0.85f));
    g.setFont (look::font (12, false));
    g.drawText (sound || preset ? f.getFileNameWithoutExtension() : f.getFileName(), 23, 0, w - (f.hasFileExtension ("adg") ? 58 : sound ? 46 : 27), h, Justification::centredLeft);
    if (sound)
    {
        const bool on = starred.count (f.getFullPathName()) != 0;
        Path p;
        p.addStar ({ (float) w - 13, (float) h / 2 }, 5, 2.6f, 6.0f);
        g.setColour (on ? look::warn : look::faint.withAlpha (chosen ? 1.0f : 0.45f));
        if (on)     g.fillPath (p);
        else        g.strokePath (p, PathStrokeType (1));
    }
    if (f.hasFileExtension ("adg"))
    {
        g.setColour (look::faint);
        g.setFont (look::font (9));
        g.drawText ("LIVE", w - 34, 0, 28, h, Justification::centredRight);
    }
}

void PadBrowser::listBoxItemClicked (int row, const MouseEvent& e)
{
    if (! isPositiveAndBelow (row, files.size()))
        return;
    const auto f = files[row];
    if (! e.mods.isPopupMenu() && Session::isSound (f) && e.x > list.getVisibleRowWidth() - 24)
        return star (f);
    if (e.mods.isPopupMenu())
    {
        PopupMenu m;
        if (Session::isRack (f))
        {
            m.addItem ("Load in place of these pads", [this, f] { if (onPreset) onPreset (f); });
            m.addSeparator();
        }
        if (Session::isSound (f))
            m.addItem ("Favourite", true, starred.count (f.getFullPathName()) != 0, [this, f] { star (f); });
        m.addItem ("Show in the file manager", [f] { f.revealToUser(); });
        if (Session::isRack (f) && f.getParentDirectory() == session.rackFolder())
            m.addItem ("Move to the recycle bin", [this, f] { f.moveToTrash(); refresh(); });
        return m.showMenuAsync (PopupMenu::Options().withDeletionCheck (*this));
    }
    if (onListen && ! e.mods.isAnyModifierKeyDown())
        onListen (Session::isSound (f) ? f : File());
}

void PadBrowser::listBoxItemDoubleClicked (int row, const MouseEvent&)
{
    if (! isPositiveAndBelow (row, files.size()))
        return;
    const auto f = files[row];
    if (Session::isRack (f))
    {
        if (onPreset) onPreset (f);
    }
    else if (f.isDirectory())
        go (f);
}

var PadBrowser::getDragSourceDescription (const SparseSet<int>& rows)
{
    if (onListen)
        onListen (File());              // who carries it away has heard enough
    StringArray all;
    // Shift adds a layer, so here it does not mean all the sounds since the last click
    if (const int row = list.getRowContainingPosition (10, list.getMouseXYRelative().y); ModifierKeys::currentModifiers.isShiftDown() && isPositiveAndBelow (row, files.size()))
        return Session::isSound (files[row]) ? var (carriedAs + files[row].getFullPathName()) : var();
    for (int i = 0; i < rows.size(); ++i)
        if (const auto f = files[rows[i]]; Session::isSound (f) || Session::isRack (f))
            all.add (f.getFullPathName());
    return all.isEmpty() ? var() : var (carriedAs + all.joinIntoString ("\n"));
}

Array<File> PadBrowser::carried (const var& description)
{
    Array<File> out;
    if (const auto s = description.toString(); s.startsWith (carriedAs))
        for (auto& path : StringArray::fromLines (s.fromFirstOccurrenceOf (carriedAs, false, false)))
            if (File::isAbsolutePath (path))
                out.add (File (path));
    return out;
}

String PadBrowser::getTooltipForRow (int row)       { return isPositiveAndBelow (row, files.size()) ? files[row].getFullPathName() : String(); }
