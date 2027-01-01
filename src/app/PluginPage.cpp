#include "PluginPage.h"

using namespace juce;
using namespace nd;

namespace { constexpr int margin = 14, left = 280, placeHeight = 26; }

PluginPage::Place::Place (const String& p, std::function<void()> remove) : path (p)
{
    setTooltip (path);
    gone.onClick = [remove] { MessageManager::callAsync (remove); };
    addChildComponent (gone);
    gone.setVisible (remove != nullptr);
}

void PluginPage::Place::paint (Graphics& g)
{
    const bool there = File (path).isDirectory();
    look::drawPanel (g, getLocalBounds().toFloat().reduced (0, 1), look::panelDark);
    g.setColour (there ? gone.isVisible() ? look::text : look::dim : look::faint);
    g.setFont (look::font (11, false));
    // the end says more than the beginning
    auto shown = path;
    const auto room = getWidth() - (gone.isVisible() ? 40 : 14);
    while (shown.length() > 8 && GlyphArrangement::getStringWidthInt (look::font (11, false), "..." + shown) > room)
        shown = shown.substring (1);
    g.drawText (shown == path ? path : "..." + shown, 8, 0, room, getHeight(), Justification::centredLeft);
}

void PluginPage::Place::resized()       { gone.setBounds (getLocalBounds().removeFromRight (26).reduced (3, 4)); }

//==============================================================================
PluginPage::PluginPage (Session& s) : session (s), library (s.library())
{
    add.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> ("A folder with VST3 plugins", File::getSpecialLocation (File::userHomeDirectory));
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& c) { addFolder (c.getResult()); });
    };
    fresh.onClick = [this] { library.scan(); };
    whole.onClick = [this] { library.scan (true); };
    again.onClick = [this] { library.retry (library.failed()); };
    what.onChange = [this] (int) { refresh(); };
    search.setTextToShowWhenEmpty ("Search", look::faint);
    search.setFont (look::font (12, false));
    search.onTextChange = [this] { refresh(); };
    list.setRowHeight (22);
    list.setColour (ListBox::backgroundColourId, look::panelDark);
    for (auto* c : std::initializer_list<Component*> { &add, &fresh, &whole, &what, &search, &list })
        addAndMakeVisible (c);
    addChildComponent (again);
    library.addChangeListener (this);
    setSize (920, 600);
    refresh();
}

PluginPage::~PluginPage()       { library.removeChangeListener (this); }

void PluginPage::addFolder (const File& f)
{
    if (! f.isDirectory())
        return;
    auto own = library.ownFolders();
    const auto standard = PluginLibrary::standardFolders();
    for (int i = 0; i < standard.getNumPaths(); ++i)
        if (standard[i] == f)
            return;
    if (own.contains (f.getFullPathName()))
        return;
    own.add (f.getFullPathName());
    library.setOwnFolders (own);
    library.scan();
}

void PluginPage::refresh()
{
    const auto standard = PluginLibrary::standardFolders();
    const auto own = library.ownFolders();
    StringArray wanted, shown;
    for (int i = 0; i < standard.getNumPaths(); ++i)
        wanted.add (standard[i].getFullPathName());
    wanted.addArray (own);
    for (auto* p : places)
        shown.add (p->path);
    if (shown != wanted)
    {
        places.clear();
        for (int i = 0; i < wanted.size(); ++i)
            addAndMakeVisible (places.add (new Place (wanted[i], i < standard.getNumPaths() ? std::function<void()>() : [safe = SafePointer<PluginPage> (this), path = wanted[i]]
            {
                if (safe == nullptr)
                    return;
                auto now = safe->library.ownFolders();
                now.removeString (path);
                safe->library.setOwnFolders (now);
                safe->library.scan();
            })));
    }

    rows.clear();
    const auto words = StringArray::fromTokens (search.getText().trim(), true);
    const auto fits = [&] (const String& text) { return std::all_of (words.begin(), words.end(), [&] (auto& w) { return text.containsIgnoreCase (w); }); };
    if (what.get() == 3)
    {
        for (auto& path : library.failed())
            if (fits (path))
                rows.push_back ({ {}, path });
    }
    else
        for (auto& p : library.all (true))
            if (fits (p.ref.name + " " + p.maker) && (what.get() == 0 || p.ref.instrument == (what.get() == 1)))
                rows.push_back ({ p, {} });
    again.setVisible (what.get() == 3 && ! library.failed().isEmpty());
    for (auto* b : { &fresh, &whole, &again })
        b->setEnabled (! library.isScanning());
    list.updateContent();
    list.repaint();
    resized();
    repaint();
}

void PluginPage::resized()
{
    auto r = getLocalBounds().reduced (margin);
    auto side = r.removeFromLeft (left);
    r.removeFromLeft (margin);
    side.removeFromTop (22);
    auto below = side.removeFromBottom (84);
    for (auto* p : places)
        p->setBounds (side.removeFromTop (placeHeight));
    side.removeFromTop (4);
    add.setBounds (side.removeFromTop (24).withWidth (150));
    auto row = below.removeFromTop (26);
    fresh.setBounds (row.removeFromLeft (left / 2 - 3));
    row.removeFromLeft (6);
    whole.setBounds (row);
    row = r.removeFromTop (24);
    what.setBounds (row.removeFromLeft (330));
    row.removeFromLeft (8);
    search.setBounds (row);
    r.removeFromTop (8);
    if (again.isVisible())
    {
        again.setBounds (r.removeFromBottom (24).withWidth (170));
        r.removeFromBottom (8);
    }
    list.setBounds (r.withTrimmedBottom (20));
}

void PluginPage::paint (Graphics& g)
{
    g.fillAll (look::background);
    g.setColour (look::dim);
    g.setFont (look::font (11));
    g.drawText ("FOLDERS", margin, margin, left, 18, Justification::centredLeft);
    auto below = getLocalBounds().reduced (margin).removeFromLeft (left).removeFromBottom (84).withTrimmedTop (30);
    g.setFont (look::font (11, false));
    g.setColour (look::text);
    const auto many = library.all (true).size();
    g.drawFittedText (library.isScanning() ? library.getProgress().isNotEmpty() ? library.getProgress() : String ("LOOKING...") : String ((int) many) + " plugins on this computer", below, Justification::topLeft, 3);
    g.setColour (look::faint);
    g.drawText (what.get() == 3 ? "They crashed, took too long or hold no plugin. A click opens one again." : "Without its tick a plugin is not in the menus. Projects that use it still play it.",
                list.getX(), list.getBottom() + 3, list.getWidth(), 16, Justification::centredLeft);
}

void PluginPage::paintListBoxItem (int i, Graphics& g, int w, int h, bool)
{
    if (! isPositiveAndBelow (i, (int) rows.size()))
        return;
    const auto& r = rows[(size_t) i];
    if (i % 2 != 0)
        g.fillAll (look::panel.withAlpha (0.4f));
    g.setFont (look::font (12, false));
    if (r.path.isNotEmpty())
    {
        g.setColour (look::text);
        g.drawText (File (r.path).getFileNameWithoutExtension(), 10, 0, w / 2 - 20, h, Justification::centredLeft);
        g.setColour (look::faint);
        g.drawText (File (r.path).getParentDirectory().getFullPathName(), w / 2, 0, w / 2 - 10, h, Justification::centredLeft);
        return;
    }
    const bool on = ! library.isHidden (r.item.ref);
    const auto box = Rectangle<float> (12, 12).withCentre ({ 16, (float) h / 2 });
    g.setColour (on ? look::lit : look::faint);
    g.drawRect (box, 1);
    if (on)
        g.fillRect (box.reduced (3));
    g.setColour (on ? look::text : look::faint);
    g.drawText (r.item.ref.name, 34, 0, w / 2 - 40, h, Justification::centredLeft);
    g.setColour (on ? look::dim : look::faint);
    g.drawText (r.item.maker, w / 2, 0, w / 2 - 110, h, Justification::centredLeft);
    g.setFont (look::font (9));
    g.drawText (r.item.ref.instrument ? "INSTRUMENT" : library.isAra (r.item.ref) ? "ARA EFFECT" : "EFFECT", w - 100, 0, 90, h, Justification::centredRight);
}

void PluginPage::listBoxItemClicked (int i, const MouseEvent&)
{
    if (! isPositiveAndBelow (i, (int) rows.size()))
        return;
    const auto r = rows[(size_t) i];
    if (r.path.isNotEmpty())
        library.retry (StringArray (r.path));
    else
        library.setHidden (r.item.ref, ! library.isHidden (r.item.ref));
}

String PluginPage::getTooltipForRow (int i)
{
    if (! isPositiveAndBelow (i, (int) rows.size()))
        return {};
    const auto& r = rows[(size_t) i];
    if (r.path.isNotEmpty())
        return r.path;
    const auto d = library.find (r.item.ref);
    return d != nullptr ? d->fileOrIdentifier : String();
}

bool PluginPage::isInterestedInFileDrag (const StringArray& files)      { return std::any_of (files.begin(), files.end(), [] (auto& f) { return File (f).isDirectory() && ! f.endsWithIgnoreCase (".vst3"); }); }
void PluginPage::filesDropped (const StringArray& files, int, int)      { for (auto& f : files) addFolder (File (f)); }
