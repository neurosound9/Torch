#include "Guide.h"
#include <algorithm>
#include <vector>

namespace nd::ai
{
const juce::StringArray& guide()
{
    static const juce::StringArray lines
    {
        "Tempo, BPM, time signature, meter: the number beside the transport; a click on it, or a right click on CLICK, shows tempo, meter and tempo curve",
        "Metronome, click, count-in: CLICK in the header, a right click there for its settings; count-in: right click on the red record button",
        "Playback line, return to start after stop, follow the line, follow the selection: the last button of the transport slides out LOOP, RETURN, FOLLOW, SELECTION, POINTER",
        "Loop, cycle, repeat a part: the loop button in the transport, or drag in the ruler",
        "Record: the red button in the transport; the red dot on a track arms it. Right click on the red button: record modes, QuickPunch, takes, layers, AUTO FOLLOWS REC",
        "MULTI REC, record everybody at once, record only at one colleague, LATENCY SHIFT LOCAL for several computers in one room: right click on the red button in the transport",
        "Record a colleague, use the sound card of a colleague: the input button of the track, or VIEW > Routing, MY SOUND CARD; they have to allow it once",
        "Input of a track, microphone, hear the input, monitoring: IN and the I button on the track",
        "Volume, pan, mute, solo, phase of a track: on the track in Edit and in the mixer",
        "Mixer: MIX in the header; its WINDOW button takes it out into a window of its own",
        "Plugins, effects, inserts, instruments: the + slots of a track in Edit or in the mixer. A click on a plugin opens its window",
        "Sends, reverb bus, aux: SENDS in the mixer. The output of a track is the button with MASTER on it",
        "Routing matrix, MIDI in and out of all tracks, OSC lines: VIEW > Routing",
        "Sidechain, a kick that ducks the bass: the SIDECHAIN button in the window of the compressor, for plugins that have such an input",
        "Rack (until 0.36.1 NeuroRack), drum rack, drum pads, sampler: TRACK > New Rack track; its PADS button opens the pads, drop sounds on them, right-click a pad to slice its sound; presets are on the left",
        "Several new tracks at once: TRACK > Several new tracks...",
        "Delay of the plugins in samples: DELAY in the mixer, shown with the mixer's VIEW",
        "Automation: the A button on a track shows its lines; draw them with the pencil",
        "Pencil, draw waves, triangle, line, samples: PENCIL in the header slides out the shapes",
        "Grid, snap, quantise: GRID in the header",
        "Markers: ADD over the ruler, the arrow beside it lists them",
        "Playlists, takes, comping: the button with the playlist's name under the track's name",
        "Fades and crossfades: pull the upper corners of a clip; for the curve right click on the fade",
        "Clip gain: the dB number at the bottom of a clip. Clip EQ, warp, pitch, silence, clip colour: right click on the clip",
        "Split a stereo track to mono, freeze, duplicate, rename, colour, folder, hide a track: right click on the name of the track",
        "MIDI notes, velocity, controllers, piano roll: double click on a MIDI clip opens the MIDI editor; NOTES there transposes, quantises and more. With a scale chosen only its notes are shown",
        "Save MIDI as a file, export .mid: right click on a MIDI clip or on the name of a MIDI track",
        "Height of tracks, height of waves, wave zoom, what is shown beside the tracks: VIEW at the left over the tracks",
        "Zoom: Ctrl and the mouse wheel; Alt and the wheel for the height of the tracks, Alt, Shift and the wheel for the height of the waves",
        "Render, bounce, export WAV MP3 FLAC, with or without plugins: PROJECT > Render...",
        "Import audio, MIDI, or a project of Pro Tools, Studio One, Ableton Live, FL Studio or Reaper: PROJECT > Import audio or project... From Cubase 14 or later: in Cubase, File > Export > DAWproject, then import that file here.",
        "My own version of the project after joining somebody: PROJECT > Import data from your project version",
        "Tracks out of another TORCH project: PROJECT > Import from TORCH project...",
        "Open another project: drag it into the tracks, or PROJECT > Close project and choose it in the start window",
        "Autosave, older states, backup: PROJECT > Autosave and Go back to an autosave",
        "Invite a colleague, internet, password, observer: the torch in the header",
        "Chat, files and pictures for colleagues, video, screen, camera, SHARE VIDEO: CHAT in the header",
        "Voice chat: VOICE in the header, JOIN VOICE in the chat",
        "AI assistant and its model, voice input: the AI tab in the chat",
        "FULL COOP and SOLO VIEW: in the header. FULL COOP: everybody sees and hears the same place",
        "Files, missing files, transfers, upload and download speed, FILES SYNC PRIORITY MODE, what the others did: Media data",
        "Sound card, audio driver, buffer, microphone of the voice chat: SETTINGS > Audio devices...",
        "MIDI devices, filter for notes and controllers, SYNC, sending MIDI clock, offset: SETTINGS > MIDI devices...",
        "Play notes with the computer keyboard: the input button of a MIDI track, Computer keyboard",
        "Connection check, ping, speed and inputs of the colleagues: SETTINGS > Connection check...",
        "OSC, control from other programs: VIEW > Routing, OSC IN and OSC OUT; SETTINGS > OSC switches it on and off",
        "TouchDesigner, sound and notes of the tracks for visuals, also on another computer: SETTINGS > TouchDesigner...; its picture for everybody: SEE TOUCH in the chat",
        "Hotkeys, shortcuts, key sets, mouse wheel: SETTINGS > Keys and mouse...",
        "MIDI controller, MIDI mapping, knobs of hardware: MIDI MAP under EXT in the header",
        "Ableton Link, external sync, MIDI clock, MTC: LINK and MIDI under EXT in the header",
        "Tooltips: SETTINGS > Show tooltips"
    };
    return lines;
}

juce::StringArray fitting (const juce::StringArray& lines, const juce::String& words, int most)
{
    auto wanted = juce::StringArray::fromTokens (words.toLowerCase(), " ,.;:/-_?!\"'()", {});
    static const juce::StringArray empty { "the", "a", "an", "is", "are", "where", "how", "to", "do", "i", "of", "in", "on", "for", "and", "my", "can", "find", "button", "window", "open", "show" };
    for (int i = wanted.size(); --i >= 0;)
        if (wanted[i].isEmpty() || empty.contains (wanted[i]))
            wanted.remove (i);
    std::vector<std::pair<int, juce::String>> found;
    for (auto& line : lines)
    {
        const auto text = " " + line.toLowerCase().replaceCharacters (",.:/->", "      ");
        int score = 0;
        for (auto& w : wanted)
        {
            // "fades" is also "fade"
            const auto root = w.length() > 4 && w.endsWithChar ('s') ? w.dropLastCharacters (1) : w;
            score += text.contains (" " + root + " ") ? 4 : text.contains (" " + root) ? 3 : root.length() > 3 && text.contains (root) ? 1 : 0;
        }
        if (score > 0)
            found.push_back ({ score, line });
    }
    std::stable_sort (found.begin(), found.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    juce::StringArray out;
    for (auto& [_, line] : found)
        if (out.size() < most)
            out.add (line);
    return out;
}
} // namespace nd::ai
