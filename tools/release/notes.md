TORCH @VERSION@ for Windows, 64-bit.

**MUDAW: Multi User Digital Audio Workstation.** Several people record, edit and mix in one live project, over the local network or the internet.

### Rack
- **Warp markers as in Edit.** Drag a marker in the sound editor, and the sound is stretched on both sides of it, onto the beats of the project. The tempo at each marker is worked out by itself.
- **Markers always go in.** A double-click sets one and switches **WARP** on. If TORCH finds no tempo in the sound, it takes that of the project.
- **HIDE SOUND** hides the sound editor and gives its place to the pads.

### Video
- A screen is shared with 24 pictures in a second instead of 10, in 1080p or 720p.
- **Right-click your own picture** for resolution and pictures in a second. The chosen quality counts for everyone who watches.

### Assistant
- It can measure when asked: loudness, true peak and spectrum of the mix, of tracks or of the selected clips.
- It sees how far each knob goes, and draws smooth automation curves.
- The sign-in for Claude Code is now in **MODEL > Use Claude on your computer**.

### Fixed
- In Routing the mouse wheel scrolls over the whole window.
- Contains the fix of 0.36.5: TORCH could freeze when the tempo changed, above all with **EXT > MIDI** on.

### Install
1. Download `TORCH-@VERSION@-Windows.zip` below and unpack it.
2. Start `TORCH.exe`. There is no installer.

The program is not code-signed, so Windows SmartScreen may show a warning on first launch. The manual is included in English and Russian.

### Compatibility
- Works in one session with 0.36.4 and 0.36.5.
- Projects from 0.30 and newer open.

Изменения на русском: [CHANGELOG](https://github.com/neurosound9/torch/blob/main/CHANGELOG.md#что-нового-в-0366)

### SHA-256
```
@SUMS@
```

Licensed under GPLv3 or later, without any warranty. The source of this version is attached to the tag.
