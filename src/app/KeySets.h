#pragma once
#include "Keymap.h"

/** The keys of other programs for what Torch can do as well. What such a program has no key for, or Torch does not do, stays empty. */
namespace keys
{
struct Set
{
    const char* id;
    const char* name;
    std::vector<std::pair<const char*, const char*>> keys;      ///< the command, and "Ctrl+Z | Z"
};
/** Reaper, Studio One, FL Studio and Ableton Live. The one of Pro Tools stands with the commands themselves. */
const std::vector<Set>& otherSets();
/** Puts them into a keymap that has all commands already. */
void addOtherSets (Keymap&);
/** The same for the commands of the MIDI editor: as in Edit where the other program has keys for it, and the arrows. */
void addSetsForNotes (Keymap&);
} // namespace keys
