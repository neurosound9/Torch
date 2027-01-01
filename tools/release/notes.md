TORCH @VERSION@ for Windows, 64-bit.

**MUDAW: Multi User Digital Audio Workstation.** Several people record, edit and mix in one live project, over the local network or the internet.

### Fixed
- **Render:** Kontakt and similar samplers could leave out notes in a render, because the samples were not read from the disk in time. The render now waits for them. This also applies to freezing.
- **Render:** a plugin that works differently while rendering could keep the wrong delay afterwards. It now goes back to normal.

### Assistant
- **Notes:** it sees the notes that are there and can change them. Before, it could only write new ones.
- **Controllers:** it writes pitch bend, modulation, sustain and other controllers.
- **NeuroRack:** it puts samples on the pads.
- **Plugins:** it finds them by name, maker or kind. If you do not have one, it says so instead of taking another.
- **Track templates:** it keeps a track with its instrument, effects and settings, and adds it again later.
- **Audio files:** it puts a file at a bar and fits a loop to the tempo.
- **Render:** it waits for the file, says where it is and how loud it is, and can render single tracks.
- On a frozen track it says that nothing was changed.

### Other AI programs (MCP)
- AI programs on the same computer, such as Claude Code, can control TORCH: CHAT > AI > MODEL > Other programs on this computer (MCP). Off at first, only on this computer, only with a key. The key can be replaced at any time.

### Install
1. Download `TORCH-@VERSION@-Windows.zip` below and unpack it.
2. Start `TORCH.exe`. There is no installer.

The program is not code-signed, so Windows SmartScreen may show a warning on first launch. The manual is included in English and Russian.

### Compatibility
- One session can have 0.35 and 0.36. Older versions need to be updated.
- Projects from 0.30 and newer open.

Изменения на русском: [CHANGELOG](https://github.com/neurosound9/torch/blob/main/CHANGELOG.md#что-нового-в-0361)

### SHA-256
```
@SUMS@
```

Licensed under GPLv3 or later, without any warranty. The source of this version is attached to the tag.
