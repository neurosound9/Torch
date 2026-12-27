#pragma once
#include "Document.h"
#include <deque>
#include <functional>

/** What the people in a session do, in words. */
namespace nd::actions
{
struct Line
{
    String text;
    String key;         ///< the same for the next step of the same movement, such as a fader on its way
    String from, to;    ///< what it was before and is now, if there is something to say about it

    String whole() const    { return from.isEmpty() && to.isEmpty() ? text : text + ": " + (from.isEmpty() ? to : "from " + from + " to " + to); }
};
/** What a knob of a plugin is called. Only a computer that has the plugin knows. */
using KnobNames = std::function<String (const String& insert, const String& key)>;

/** What a transaction does, one line for each kind of thing. "before" is the document it has not reached yet, which still
    has the names of what goes. Nothing for what nobody did on purpose, such as a plugin that shares its settings by itself. */
std::vector<Line> describe (const Document& before, const Transaction&, const KnobNames& = {});

/** The last ones of everybody, the newest at the end. */
class Log
{
public:
    struct Entry
    {
        juce::int64 at = 0;         ///< date in ms
        String person, text, key;
        String from;                ///< where the movement began
    };
    void add (juce::int64 at, const String& person, const Line&);
    void clear()                                        { entries.clear(); ++changes; }
    const std::deque<Entry>& all() const                { return entries; }
    /** Goes up with everything new. */
    int version() const                                 { return changes; }

    static constexpr size_t most = 2000;
    static constexpr int pause = 3000;                  ///< ms after which the same movement is a new one

private:
    std::deque<Entry> entries;
    int changes = 0;
};
} // namespace nd::actions
