#pragma once
#include "History.h"
#include <deque>

namespace nd
{
/** What a transaction touches, for finding out whether two of them collide. */
struct Footprint
{
    std::set<String> values;    ///< "<id>/<property group>"
    std::set<String> removed;   ///< deleted items with everything inside them
    std::set<String> used;      ///< items it changes or puts something into

    static Footprint of (const Document& before, const Transaction&);
    bool collidesWith (const Footprint&) const;

    var toVar() const;
    static Footprint fromVar (const var&);
};

/** Decides collisions in favour of the host.

    Two edits collide when they touch the same thing and the later one was made without
    having seen the earlier one. Then the host's edit stands and the guest's is cancelled
    as a whole, no matter which of the two reached the server first. An edit made after
    seeing the host's version is an ordinary edit.
*/
class HostRule
{
public:
    /** The verdict on a transaction that has just arrived. */
    struct Verdict
    {
        bool accepted = true;
        Changes takeBackFirst;              ///< guests' edits to cancel before applying a host's one
        std::set<String> overruled;         ///< uids of those edits
    };

    Verdict judge (const Document& now, const Transaction&, bool fromHost) const;

    /** Remembers a transaction. Call before it is applied, with its number set. */
    void remember (const Document& before, const Transaction&, bool fromHost);
    void forget (const std::set<String>& uids);

    /** The host's recent footprints, so that a guest who was offline during a restart is judged fairly. */
    var toVar() const;
    void fromVar (const var&);

private:
    struct Entry
    {
        juce::int64 seq = 0;
        String uid, author;
        Footprint footprint;
        UndoStep undo;          ///< guests only
    };
    std::deque<Entry> host, guests;
};
} // namespace nd
