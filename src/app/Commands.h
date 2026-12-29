#pragma once
#include "Look.h"
#include "KeySets.h"

/** Everything the program can do, in the order of the menu bar. The menus and the keyboard both come from here. */
class Commands : public juce::MenuBarModel
{
public:
    struct Item
    {
        juce::String name;                              ///< empty: a line. The keys are remembered by it
        std::function<void()> run;
        std::vector<juce::KeyPress> standard {};        ///< the keys it has unless somebody changes them
        std::function<bool()> ticked {}, enabled {};
        std::function<juce::PopupMenu()> menu {};       ///< a submenu instead
        bool onlyKeys = false;                          ///< not in the menu
        std::function<bool()> there {};                 ///< only in the menu while this says so
    };
    struct Menu
    {
        juce::String name;
        std::vector<Item> items;
        std::function<void (juce::PopupMenu&)> more {}; ///< what is only known when it opens
    };
    /** What can be done with notes, with keys of its own while the MIDI editor is in hand. False: not meant for the notes just now. */
    struct ForNotes
    {
        juce::String name;
        std::function<bool()> run;
        juce::String standard;
    };
    std::vector<Menu> menus;
    std::vector<ForNotes> notes;
    std::function<bool()> notesInHand;
    Keymap keymap, noteKeys;

    /** Once the menus are there. "kept" is what keymap.toText() said, "keptForNotes" the same of noteKeys. */
    void learnKeys (const juce::String& kept, const juce::String& keptForNotes)
    {
        for (auto& m : menus)
            for (auto& i : m.items)
                if (i.run)
                    keymap.add (i.name, i.standard);
        keys::addOtherSets (keymap);
        for (auto& n : notes)
            noteKeys.add (n.name, keys::readAll (n.standard));
        keys::addSetsForNotes (noteKeys);
        keymap.fromText (kept);
        noteKeys.fromText (keptForNotes.isNotEmpty() ? keptForNotes : kept);       // before 0.31 there was one list for both
        noteKeys.useSet (keymap.currentSet());
    }

    void useSet (const juce::String& id)
    {
        keymap.useSet (id);
        noteKeys.useSet (id);
    }

    /** "Space, Num 0", or nothing. */
    juce::String keysOf (const juce::String& command) const
    {
        juce::StringArray s;
        for (auto& k : keymap.of (command))
            s.add (keys::nameOf (k));
        return s.joinIntoString (", ");
    }

    juce::StringArray getMenuBarNames() override
    {
        juce::StringArray s;
        for (auto& m : menus)           // the ones without anything to show come last
            if (std::any_of (m.items.begin(), m.items.end(), [] (auto& i) { return ! i.onlyKeys; }))
                s.add (m.name);
        return s;
    }

    juce::PopupMenu getMenuForIndex (int index, const juce::String&) override
    {
        juce::PopupMenu m;
        for (auto& i : menus[(size_t) index].items)
        {
            if (i.onlyKeys || (i.there && ! i.there()))
                continue;
            if (i.name.isEmpty())
            {
                m.addSeparator();
                continue;
            }
            const bool on = ! i.enabled || i.enabled();
            if (i.menu)
            {
                m.addSubMenu (i.name, i.menu(), on);
                continue;
            }
            juce::PopupMenu::Item item (i.name);
            item.itemID = 1;
            item.isEnabled = on;
            item.isTicked = i.ticked && i.ticked();
            item.action = i.run;
            if (auto& k = keymap.of (i.name); ! k.empty())
                item.shortcutKeyDescription = keys::nameOf (k.front());
            m.addItem (item);
        }
        if (menus[(size_t) index].more)
            menus[(size_t) index].more (m);
        return m;
    }

    void menuItemSelected (int, int) override {}

    bool keyPressed (const juce::KeyPress& k)
    {
        const auto pressed = keys::pressed (k);
        const auto command = keymap.find (pressed);
        if (notesInHand && notesInHand())
        {
            const auto meant = noteKeys.find (pressed);
            for (auto& n : notes)
                if (n.name == meant && n.run())
                    return true;
            // the notes have keys of their own for this
            if (meant.isEmpty() && std::any_of (notes.begin(), notes.end(), [&] (auto& n) { return n.name == command; }))
                return true;
        }
        if (command.isEmpty())
            return false;
        for (auto& m : menus)
            for (auto& i : m.items)
                if (i.run && i.name == command)
                {
                    if ((! i.enabled || i.enabled()) && (! i.there || i.there()))
                        i.run();
                    return true;
                }
        return false;
    }

private:
    keys::Watch watch;
};
