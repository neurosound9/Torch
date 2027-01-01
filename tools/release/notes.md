TORCH @VERSION@ for Windows, 64-bit.

**MUDAW: Multi User Digital Audio Workstation.** Several people record, edit and mix in one live project, over the local network or the internet.

### Fixed
- **Doubled hits:** with two people in a session, notes could sound two or three times, most of all in the Rack. TORCH jumped back a little to stay in time with the others. Now it evens out small differences by speed.
- **Rack:** many hits on one pad no longer click.
- **Plugin windows** stay above TORCH, but no longer above other programs.

### Rack (was NeuroRack)
- NeuroRack is now called **Rack**, and its track a **Rack track**. Old projects and presets open as before.
- **Layers:** up to eight sounds on a pad, together, by strength or in turn. Shift and drop adds one.
- **Sound:** FILTER, REVERSE, MONO, pan, a fade at the end. The knobs can be automated.
- **Loops** on a pad follow the tempo of the song (WARP).
- **REP** on every pad: it repeats while you hold it.
- **One plugin for several pads:** Instrument > From C2, or drag with Ctrl. Each pad keeps its own note.
- **CATCH AUDIO:** the sound of a pad is recorded as audio together with the track. Pads have playlists.
- **Window:** it can be resized, and undo and the other keys work in it. Several pads can be selected. The envelope is drawn on the wave. Previous and next sound, favourites, clips from Edit onto a pad, slices also as a MIDI clip.

### New
- **Plugin manager** (SETTINGS): your own plugin folders, search, hiding plugins from the menus, trying failed ones again.
- **Markers** can have a tempo of their own.
- **MIDI IN** has **None**. With **Add parallel**, MIDI IN and MIDI OUT can have several devices, each with its own channels.
- The torch on the INVITE button and in About burns while somebody else is in the session.

### Changed
- **Render:** the LEVEL setting is gone. Files have the level of the mix.

### Install
1. Download `TORCH-@VERSION@-Windows.zip` below and unpack it.
2. Start `TORCH.exe`. There is no installer.

The program is not code-signed, so Windows SmartScreen may show a warning on first launch. The manual is included in English and Russian.

### Compatibility
- Everyone in a session needs 0.36.2.
- Projects from 0.30 and newer open.

Изменения на русском: [CHANGELOG](https://github.com/neurosound9/torch/blob/main/CHANGELOG.md#что-нового-в-0362)

### SHA-256
```
@SUMS@
```

Licensed under GPLv3 or later, without any warranty. The source of this version is attached to the tag.
