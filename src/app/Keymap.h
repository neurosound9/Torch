#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

/** Keys as they are on an American keyboard, whatever layout is on. */
namespace keys
{
/** The Enter of the number pad, which JUCE takes for the other one. */
constexpr int padEnter = 0x7e00000d;

/** Letters of a Cyrillic layout become the ones printed beside them, and signs that a layout does not have
    become the ones an American keyboard has in that place. "scan" is the place on the keyboard, 0 if not known. */
juce::KeyPress onAmerican (const juce::KeyPress&, int scan = 0, bool extended = false);
/** The same, with what the system knows about the key that was pressed last. */
juce::KeyPress pressed (const juce::KeyPress&);
bool same (const juce::KeyPress&, const juce::KeyPress&);
/** "Ctrl+Shift+Num 4" */
juce::String nameOf (const juce::KeyPress&);
/** The other way round, for one key: "Ctrl+Shift+Num 4". Ctrl is Cmd on a Mac. */
juce::KeyPress read (const juce::String& name);
/** Several, with " | " between them. */
std::vector<juce::KeyPress> readAll (const juce::String& names);

/** Keeps an eye on the place of the keys on Windows. One is enough. */
struct Watch
{
    Watch();
    ~Watch();
    JUCE_DECLARE_NON_COPYABLE (Watch)
};
} // namespace keys

/** Which keys belong to which command. There are several sets, those of other programs too, and one of them is in use.
    Only what somebody changed is remembered, for each set by itself. */
class Keymap
{
public:
    using Keys = std::vector<juce::KeyPress>;

    /** Called after every change. */
    std::function<void()> onChange;

    /** Every command once, before anything else. */
    void add (const juce::String& command, Keys standard);
    bool hasCommand (const juce::String& command) const { return knows (command); }
    /** The keys that a command came with, in the first set. */
    Keys standardOf (const juce::String& command) const;

    struct Set { juce::String id, name; };
    /** Another set. The commands that are not in it have no keys there. */
    void addSet (const juce::String& id, const juce::String& name, std::map<juce::String, Keys>);
    const std::vector<Set>& sets() const                { return allSets; }
    const juce::String& currentSet() const              { return current; }
    void useSet (const juce::String& id);

    const Keys& of (const juce::String& command) const;
    /** The command for a key, or nothing. */
    juce::String find (const juce::KeyPress&) const;
    bool isChanged (const juce::String& command) const  { return mine().count (command) != 0; }
    bool anyChanged() const                             { return ! mine().empty(); }

    /** Puts a key on a command, instead of "old" if that is valid. Returns the command that had it before, which loses it. */
    juce::String assign (const juce::String& command, const juce::KeyPress& key, const juce::KeyPress& old = {});
    void remove (const juce::String& command, const juce::KeyPress&);
    /** Back to the standard. Takes those keys away from whoever has them now. */
    void reset (const juce::String& command);
    void resetAll()                                     { changed[current].clear(); told(); }

    juce::String toText() const;
    void fromText (const juce::String&);

private:
    std::vector<juce::String> order;
    using Table = std::map<juce::String, Keys>;
    std::vector<Set> allSets { { "protools", "Pro Tools" } };
    juce::String current { "protools" };
    std::map<juce::String, Table> standards, changed;           ///< by the id of the set
    const Table& mine() const;
    const Table& theirs() const;
    bool knows (const juce::String& command) const;
    static Table read (const juce::var&);
    void set (const juce::String& command, Keys);
    void told()                                         { if (onChange) onChange(); }
};
