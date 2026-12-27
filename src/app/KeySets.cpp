#include "KeySets.h"

namespace keys
{
const std::vector<Set>& otherSets()
{
    static const std::vector<Set> all
    {
        { "reaper", "Reaper", {
            { "Undo", "Ctrl+Z" }, { "Redo", "Ctrl+Shift+Z" }, { "Cut", "Ctrl+X" }, { "Copy", "Ctrl+C" }, { "Paste", "Ctrl+V" }, { "Duplicate", "Ctrl+D" }, { "Delete", "Del" },
            { "Select all clips", "Ctrl+A" }, { "Import audio or project...", "Ins" }, { "Render...", "Ctrl+Alt+R" },
            { "Selection to the track above", "Ctrl+Alt+Up" }, { "Selection to the track below", "Ctrl+Alt+Down" }, { "To the next clip edge", "Ctrl+] | Tab" }, { "To the clip edge before", "Ctrl+[ | Shift+Tab" },
            { "New audio track", "Ctrl+T" }, { "Mute", "Alt+M" }, { "Split at the playhead or selection", "S | Shift+S" },
            { "Transpose up", "Shift+0" }, { "Transpose down", "Shift+9" }, { "Nudge back", "Num 4" }, { "Nudge forwards", "Num 6" },
            { "Mixer", "Ctrl+M" }, { "Routing", "Alt+R" }, { "Media data", "Ctrl+Alt+X" }, { "Master track in Edit", "Ctrl+Alt+M" },
            { "Zoom to fit", "Ctrl+Page Down" }, { "Zoom to the selection and back", "Ctrl+Page Up" }, { "Zoom in", "= | Num +" }, { "Zoom out", "- | Num -" },
            { "Taller waves", "Shift+Up" }, { "Lower waves", "Shift+Down" }, { "Audio devices...", "Ctrl+P" }, { "Keys and mouse...", "Shift+F1" },
            { "Play and stop", "Space" }, { "Record", "Ctrl+R" }, { "To the start", "Home | W" }, { "To the end", "End" }, { "Loop", "R" },
            { "Add a marker at the playhead", "M" }, { "Go to the next marker", "]" }, { "Go to the marker before", "[" }, { "Snap to the grid", "Alt+S" } } },

        { "studioone", "Studio One", {
            { "Undo", "Ctrl+Z" }, { "Redo", "Ctrl+Shift+Z" }, { "Cut", "Ctrl+X" }, { "Copy", "Ctrl+C" }, { "Paste", "Ctrl+V" }, { "Duplicate", "D" }, { "Delete", "Del | Backspace" },
            { "Select all clips", "Ctrl+A" }, { "Import audio or project...", "Ctrl+Shift+O" }, { "Render...", "Ctrl+E" }, { "Export AAF...", "Ctrl+Shift+E" }, { "Close project", "Ctrl+F4" },
            { "New audio track", "T" }, { "VCA Group from the selected tracks", "Ctrl+G" }, { "Delete the selected tracks", "Shift+T" },
            { "Mute", "M" }, { "Solo", "S" }, { "Clear all solos", "Ctrl+Shift+S" }, { "Ready to record", "R" }, { "Hear the input", "U" },
            { "Split at the playhead or selection", "Alt+X | Ctrl+Alt+X" }, { "Crossfade the selection", "X" }, { "Heal a split", "Ctrl+B" }, { "Quantise to the grid", "Q" },
            { "Nudge back", "Alt+Left" }, { "Nudge forwards", "Alt+Right" }, { "Nudge back by more", "Ctrl+Alt+Left" }, { "Nudge forwards by more", "Ctrl+Alt+Right" },
            { "Mixer", "F3" }, { "MIDI editor", "F2" }, { "Media data", "F10" }, { "Zoom to fit", "Alt+Z" }, { "Zoom to the selection and back", "Shift+S" }, { "Zoom in", "E" }, { "Zoom out", "W" },
            { "Play and stop", "Space | Enter" }, { "Record", "Num *" }, { "To the start", "," }, { "Loop", "/ | Num /" }, { "QuickPunch", "I" },
            { "Add a marker at the playhead", "Y | Ins" }, { "Go to the next marker", "Shift+N" }, { "Go to the marker before", "Shift+B" }, { "Snap to the grid", "N" }, { "Click", "C" }, { "Keys and mouse...", "F1" } } },

        { "fl", "FL Studio", {
            { "Undo", "Ctrl+Z | Ctrl+Alt+Z" }, { "Cut", "Ctrl+X" }, { "Copy", "Ctrl+C" }, { "Paste", "Ctrl+V" }, { "Duplicate", "Ctrl+B" }, { "Delete", "Del" },
            { "Select all clips", "Ctrl+A" }, { "Render...", "Ctrl+R" }, { "Rename the track...", "F2" }, { "Solo", "S" },
            { "Selection to the track above", "Ctrl+Up" }, { "Selection to the track below", "Ctrl+Down" },
            { "Split at the playhead or selection", "Ins" }, { "Heal a split", "Ctrl+G" }, { "Quantise to the grid", "Shift+Q | Ctrl+Q" },
            { "Transpose up", "8" }, { "Transpose down", "7" }, { "Nudge back", "Shift+Left" }, { "Nudge forwards", "Shift+Right" },
            { "Mixer", "F9" }, { "MIDI editor", "F7" }, { "Media data", "Alt+F8" }, { "Audio devices...", "F10" }, { "Keys and mouse...", "F1" },
            { "Zoom to fit", "Shift+4" }, { "Zoom to the selection and back", "5 | Shift+5 | Shift+Z" }, { "Zoom in", "Page Up" }, { "Zoom out", "Page Down" },
            { "Play and stop", "Space | Ctrl+Space" }, { "Record", "R" }, { "To the start", "Home" }, { "Back by a bar", "Num /" }, { "Forwards by a bar", "Num *" }, { "Click", "Ctrl+M" },
            { "Add a marker at the playhead", "Alt+T | Ctrl+T" }, { "Go to the next marker", "Alt+Num *" }, { "Go to the marker before", "Alt+Num /" }, { "Snap to the grid", "Backspace" }, { "Pencil", "P" } } },

        { "live", "Ableton Live", {
            { "Undo", "Ctrl+Z" }, { "Redo", "Ctrl+Y" }, { "Cut", "Ctrl+X" }, { "Copy", "Ctrl+C" }, { "Paste", "Ctrl+V" }, { "Duplicate", "Ctrl+D" }, { "Delete", "Del | Backspace" },
            { "Select all clips", "Ctrl+A" }, { "Render...", "Ctrl+Shift+R" },
            { "New audio track", "Ctrl+T" }, { "New MIDI track", "Ctrl+Shift+T" }, { "New aux track", "Ctrl+Alt+T" }, { "New folder", "Ctrl+G" }, { "Rename the track...", "Ctrl+R" },
            { "Freeze or unfreeze the selected tracks", "Ctrl+Alt+Shift+F" }, { "Mute", "0" }, { "Solo", "S" }, { "Ready to record", "C" },
            { "Split at the playhead or selection", "Ctrl+E" }, { "Heal a split", "Ctrl+J" }, { "Crossfade the selection", "Ctrl+Alt+F" }, { "Remove fades", "Ctrl+Alt+Backspace" }, { "Quantise to the grid", "Ctrl+U" },
            { "Nudge back", "Left" }, { "Nudge forwards", "Right" },
            { "Mixer", "Ctrl+Alt+M" }, { "MIDI editor", "Ctrl+Alt+3" }, { "Media data", "Ctrl+Alt+B" }, { "Sends", "Ctrl+Alt+S" }, { "Output", "Ctrl+Alt+I" }, { "Audio devices...", "Ctrl+," },
            { "Zoom to fit", "W" }, { "Zoom to the selection and back", "Z | X" }, { "Zoom in", "= | Num +" }, { "Zoom out", "- | Num -" }, { "Taller waves", "Alt+= | Alt+Num +" }, { "Lower waves", "Alt+- | Alt+Num -" },
            { "Play and stop", "Space" }, { "Record", "F9" }, { "To the start", "Home" }, { "Loop", "Ctrl+L" }, { "Click", "O" },
            { "Snap to the grid", "Ctrl+4" }, { "Finer grid", "Ctrl+1" }, { "Coarser grid", "Ctrl+2" }, { "Pencil", "B" } } },
    };
    return all;
}

void addOtherSets (Keymap& map)
{
    // these belong to Torch and are the same everywhere, unless the other program needs the key
    const char* const own[] { "Redo", "Chat", "Talk to the AI", "MIDI mapping", "Keys and mouse...", "MIDI editor", "Cut the silence out...", "Mute the clip", "Routing" };
    for (auto& s : otherSets())
    {
        std::map<juce::String, Keymap::Keys> table;
        for (auto& [command, names] : s.keys)
            table[command] = readAll (names);
        const auto taken = [&] (const juce::KeyPress& k)
        {
            return std::any_of (table.begin(), table.end(), [&] (auto& t) { return std::any_of (t.second.begin(), t.second.end(), [&] (auto& o) { return same (o, k); }); });
        };
        for (auto* command : own)
            if (table.count (command) == 0)
            {
                auto mine = map.standardOf (command);
                std::erase_if (mine, taken);
                table[command] = std::move (mine);
            }
        map.addSet (s.id, s.name, std::move (table));
    }
}

void addSetsForNotes (Keymap& map)
{
    const std::pair<const char*, const char*> always[] { { "Delete", "Del | Backspace" }, { "Transpose up", "Up" }, { "Transpose down", "Down" }, { "An octave up", "Shift+Up" }, { "An octave down", "Shift+Down" },
                                                         { "Nudge back", "Left" }, { "Nudge forwards", "Right" } };
    for (auto& s : otherSets())
    {
        std::map<juce::String, Keymap::Keys> table;
        const auto taken = [&] (const juce::KeyPress& k)
        {
            return std::any_of (table.begin(), table.end(), [&] (auto& t) { return std::any_of (t.second.begin(), t.second.end(), [&] (auto& o) { return same (o, k); }); });
        };
        for (auto& [command, names] : always)
            table[command] = readAll (names);
        for (auto& [command, names] : s.keys)
        {
            const auto here = juce::String (command) == "Select all clips" ? juce::String ("Select all notes") : juce::String (command);
            if (! map.hasCommand (here))
                continue;
            for (auto& k : readAll (names))
                if (! taken (k))
                    table[here].push_back (k);
        }
        map.addSet (s.id, s.name, std::move (table));
    }
}
} // namespace keys
