<p align="center">
  <img src="resources/icon.png" width="150" alt="TORCH logo">
</p>

<h1 align="center">TORCH</h1>

<p align="center"><b>MUDAW: Multi User Digital Audio Workstation</b><br>
Several people, one session, one timeline, in real time.</p>

<p align="center"><b>Website:</b> <a href="https://neurosound9.github.io/torch/">English</a> · <a href="https://neurosound9.github.io/torch/de/">Deutsch</a> · <a href="https://neurosound9.github.io/torch/ru/">Русский</a> · <a href="https://neurosound9.github.io/torch/uk/">Українська</a></p>

---

TORCH is a desktop DAW in which a whole team works inside the same project at the same moment. Everybody records, edits, mixes and turns plugin knobs together, over the local network or the internet. Each computer runs its own audio engine, so playback stays local while the edits travel.

![TORCH: tracks with waveforms and markers above, the mixer with folders and buses below](docs/images/edit-and-mixer.png)

## Why TORCH

| | |
| --- | --- |
| **One live project** | Edits appear for everyone at once, and clips, fades and automation points are visible while they are still being dragged. |
| **Together or on your own** | **FULL COOP** shares transport, view and plugin windows. **SOLO VIEW** keeps your own, while edits stay shared. Everyone chooses for themselves. |
| **No server to set up** | Copy an invite, send it, and your partner presses JOIN. No VPN or router configuration. On a local network, open projects are listed automatically. |
| **Encrypted peer to peer** | The internet link is encrypted end to end between the computers. If no direct route exists, a relay carries the data without being able to read it. |
| **Missing a plugin? Still hear it** | **SYNC** asks a colleague's computer to render that track in the background and sends you the finished sound. |
| **Survives bad connections** | TORCH reconnects by itself, catches up on edits and resumes file transfers where they stopped. |

## Collaboration

- Remote cursors with name and colour, and playheads of the people working in SOLO VIEW
- Record a colleague's input remotely, after they allow it, and hear them while they play
- Several people can record at the same time, each on their own audio interface
- **Remote tracks** stream live playing or a full mix, in a low-latency or a high-quality mode
- **Live MIDI:** play a keyboard for everyone in the session; the notes run through the track's plugin on each person's own computer
- **MULTI REC:** one REC button starts recording for everyone at once
- **OFFER MY VIEW:** hand your own view to those working in FULL COOP, each accepts or declines
- **LATENCY SHIFT LOCAL:** when several computers in one room record and one is heard, takes are put where they sounded to the player
- Change the inputs and outputs of a colleague's sound card, after they allow it, and run a connection check before the session
- Take tracks, clips and plugins from your own variant of the project into the shared one
- Built-in voice chat with neural noise removal, text chat with files, camera and screen sharing
- Observer role, host handover, and clear conflict rules: if two people change the same thing at once, the host's version stays
- Undo history of your own, which leaves other people's later changes alone
- Files arrive in pieces from everyone who already has them, are verified by hash, and yield bandwidth to voice and edits

## Editing and recording

- Smart cursor for selecting, moving, trimming and fading, with crossfades drawn directly on the joint
- Playlists, loop recording into separate takes, OVERDUB, MERGE and QuickPunch
- Pencil for automation, tempo and the waveform itself, down to single samples; source files are never altered
- Warp with tempo detection, hits to grid, markers and three stretch modes, plus transposition
- Six-band EQ on every clip, silence removal, consolidate
- **NeuroRack:** drum pads with a sampler, slicing, choke groups, saved rack presets and a mixer channel per pad
- Computer keyboard as a MIDI input, `.mid` export
- Bars, time and samples rulers, a selection length field
- MIDI editor with velocity and controller lanes, quantise with swing, scale view and note retrigger
- Tempo curve, markers, grid down to 1/64 with triplets and dotted values
- Key layouts modelled on Pro Tools, Reaper, Studio One, FL Studio and Ableton Live, all remappable
- Touch screen support on Windows

## Mixing and routing

- VST3 hosting with crash-isolated scanning and automatic delay compensation
- ARA 2 for plugins such as Melodyne
- Folders that act as buses, aux tracks, pre and post fader sends, groups, routing matrix, multiple hardware outputs
- Automation of volume, pan, sends and plugin parameters, with live writing
- Level meters in dBFS with PEAK, RMS or both; 24 track colours in six brightnesses, track numbers
- Routing of audio, MIDI and OSC in one window; inputs, outputs and monitoring are saved with the project per computer
- Sidechain for plugins that have the input
- MIDI Clock and start/stop per device, OSC in and out with learn and THRU, and TouchDesigner plugins for sound, data and video
- Track freeze, MIDI mapping, Ableton Link, and following external MIDI Clock and MTC
- Rendering of mix, tracks and buses to WAV, FLAC or MP3, with LUFS or peak targets and a true-peak report

## TouchDesigner

TORCH feeds TouchDesigner on the same computer or on another one in the same network, without OSC setup, NDI or virtual sound cards:

- the sound of every track and the master, up to 64 tracks
- notes and controllers
- bar and position
- volume, pan, mute and solo

In the other direction, the **TORCH Video** TOP sends a picture from TouchDesigner into the video chat of the session, up to 1280 by 720 at 30 frames per second.

Open **SETTINGS > TouchDesigner...**, press **INSTALL PLUGIN**, restart TouchDesigner, press **SEND TO TOUCHDESIGNER** in TORCH and add the **TORCH** CHOP. For another computer switch on **NETWORK**; the connection has no password, so use it only in your own network. Details are in the [manual](docs/MANUAL.md#touchdesigner). The plugins' source is in [touchdesigner/](touchdesigner/).

## Moving projects

| Direction | Formats |
| --- | --- |
| Import | Pro Tools `.ptx` (10 and newer), Reaper `.rpp`, Ableton Live `.als`, Studio One `.song`, FL Studio `.flp` and `.zip` (12 and newer), Cubase `.dawproject` (14 and newer) |
| Export | AAF with embedded 24-bit audio, fades, clip gain and volume automation |

Tracks, clips, fades, MIDI, levels, sends, markers and VST3 settings are carried over where the source format allows it. After an import TORCH lists whatever could not be transferred. Built-in devices of other DAWs have no counterpart here.

## Assistant

Type or say what should happen, such as "vocal down 3 dB" or "loop bars 9 to 17". TORCH carries it out, shows each action, and undoes the whole request in one step. It works with a local model in LM Studio, with ChatGPT or Claude through your own API key, or with any server with an OpenAI-compatible API. Speech is recognised on your own computer by Whisper, with a one-time model download of 547 MB.

It also reads and edits notes, writes controllers and pitch bend, puts samples on the pads of a NeuroRack, adds audio files, keeps tracks as templates and renders the mix or single tracks.

**Other AI programs on the same computer**, such as Claude Code, can use the same commands over MCP. This is off until you switch it on, works only on your computer and needs a key. See the [manual](docs/MANUAL.md#other-ai-programs-on-this-computer-mcp).

## Requirements

- Windows, 64-bit
- An audio interface with an ASIO driver, or Windows Audio
- VST3 plugins are not included; each participant uses their own
- Headphones for voice chat, which has no echo cancellation

The source also contains a build script for macOS 11 and newer. Ready-made builds are published for Windows only.

## Installation

1. Download `TORCH-0.36.1-Windows.zip` from [Releases](../../releases).
2. Unpack it and start `TORCH.exe`. There is no installer.
3. If Windows Firewall asks, allow TORCH on your private network so that others can find your project.

The program is not code-signed, so Windows SmartScreen may show a warning on first launch. SHA-256 checksums are listed with each release.

| File | Purpose |
| --- | --- |
| `TORCH.exe` | The DAW |
| `TORCHLink.exe` | The internet connection, started by TORCH when needed |
| `TORCHServer.exe` | Optional: keeps a project available on an always-on computer |
| `TORCH-TouchDesigner.dll`, `TORCH-TouchDesigner-Video.dll` | Optional: the plugins for TouchDesigner |

## First session

1. Enter a name and press **NEW PROJECT**. You are now the host.
2. Click the torch at the top right and choose **Copy the invite**.
3. Your partner pastes it on the start screen and presses **JOIN**.

An invite is the key to your project, so send it only to people you want inside. Everyone in a session should use the same version. One session can have 0.35 and 0.36; older versions need to be updated. Projects from 0.30 and newer open.

**Manual:** [English](docs/MANUAL.md) · [Русский](docs/MANUAL.ru.md) · **What is new:** [CHANGELOG](CHANGELOG.md)

## Good to know

- TORCH is at version 0.36.1 and under active development. Keep backups of important work.
- The project is reachable while the host has it open, or permanently through `TORCHServer`.
- Audio is computed 150 ms ahead so that heavy plugins do not interrupt playback. The buffer is bypassed on record-ready tracks.
- Direct connections depend on both networks. Through a relay, edits work normally but large files are slow.

## Building from source

**Windows:** run `build-windows.bat`. It needs Visual Studio 2022 or newer with "Desktop development with C++".
**macOS:** run `build-mac.command`.

The first build downloads the libraries and takes a while. The design is described in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), in Russian.

## Licence

Copyright © 2026 Vladyslav Rybalkin (neurosound).

TORCH is licensed under the [GNU General Public License, version 3 or later](LICENSE). It comes **without any warranty**, and the author is not liable for damages arising from its use, to the extent permitted by applicable law; see sections 15 to 17 of the licence. The components it is built on are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The TouchDesigner plugins in [touchdesigner/](touchdesigner/) are separate programs that share no code with TORCH. They are under the MIT licence, except the files in `touchdesigner/derivative` (Derivative Inc., Shared Use License) and `touchdesigner/stb` (Sean Barrett, public domain or MIT); see [touchdesigner/LICENSE.txt](touchdesigner/LICENSE.txt). The interface fonts Space Grotesk, Geist Mono and IBM Plex Mono are under the SIL Open Font License 1.1, see [resources/fonts](resources/fonts).

Pro Tools, Reaper, Ableton Live, Studio One, FL Studio, Cubase, TouchDesigner, ChatGPT, Claude, Melodyne and other product names are trademarks of their owners. They are mentioned only to describe compatibility; TORCH is not affiliated with or endorsed by them. VST and ASIO are trademarks of Steinberg Media Technologies GmbH.
