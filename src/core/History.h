#pragma once
#include "Document.h"

namespace nd
{
/** What it takes to put one transaction back later, without touching what others did since. */
struct UndoStep
{
    Changes inverse;
    std::map<std::pair<String, String>, var> written;   ///< (id, property) -> value the transaction left there

    static UndoStep of (const Document& before, const Transaction&);

    /** The changes that still make sense now. A value that has been changed again stays, and so
        does an item that holds other people's work. */
    Changes takeBack (const Document& now, const String& author) const;
};

/** Undo for one person.

    Undo only takes back this person's own edits. A value that somebody else has
    changed since is left alone, and so is an item that already holds other
    people's work.
*/
class History
{
public:
    /** Call before applying a transaction. Consecutive edits with the same non-empty
        key (a fader being dragged) become one undo step. */
    void record (const Document& before, const Transaction&, const String& mergeKey = {});

    /** Returns the changes to send, or an empty list when there is nothing left to undo. */
    Changes undo (const Document& now, const String& user)      { ++changes; return step (now, user, done, undone); }
    Changes redo (const Document& now, const String& user)      { ++changes; return step (now, user, undone, done); }

    /** The host's edit won over this one, so there is nothing to undo any more. */
    void forget (const String& uid);

    bool canUndo() const        { return ! done.empty(); }
    bool canRedo() const        { return ! undone.empty(); }

    /** Goes up with everything that changes it. */
    int version() const         { return changes; }
    /** To go on after the project has been opened again. Only the newest steps, if there is a lot. */
    var toVar() const;
    static History fromVar (const var&);

private:
    int changes = 0;
    struct Step
    {
        UndoStep undo;
        String mergeKey;
        std::set<String> uids;
    };

    std::vector<Step> done, undone;

    static Changes step (const Document&, const String& user, std::vector<Step>& from, std::vector<Step>& to);
};
} // namespace nd
