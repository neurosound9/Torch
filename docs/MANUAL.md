# TORCH

**MUDAW: Multi User Digital Audio Workstation.** Make music in coop.

A multi-user DAW: several people work in one project at the same time. Version 0.36.6. Everyone in a session needs 0.36.4 or newer. Projects from 0.30 and newer open.

## Getting started

1. Whoever opens the project enters a name and presses **NEW PROJECT** or **OPEN...**, or clicks a project in the **RECENT PROJECTS** list. This person becomes the host.
2. **On the same network.** On the second computer the project appears by itself on the start screen under **OPEN IN YOUR NETWORK NOW**, with the name of the host and of their computer. The colleague clicks it and the host presses **LET IN**. While the connection is being made, it can be stopped with **CANCEL** or Esc. Whatever has already arrived stays, and next time the transfer continues from there.
3. **Over the internet.** The host clicks the torch at the top right, chooses **Copy the invite** and sends the copied text to the colleague. The colleague pastes all of it on the start screen and presses **JOIN**. No server of your own, VPN or router setup is needed.

After the first visit the project stays in the colleague's recent list. **JOIN** connects to the host without questions and downloads only what is still missing. **MY COPY** opens your own copy, even when the host is not there. Beside it you can see whether you already have all the files.

The name **neurosound** is taken: TORCH asks for its password, once on every computer.

If the computers do not see each other, allow TORCH in Windows Firewall on the host's computer. The name of the open project, the host's name and the computer's name are visible to everyone on the same network; nobody can enter without the host's permission. Discovery uses UDP port 47801.

### How the internet connection works

- A small program, **TORCHLink**, connects the computers. TORCH starts and closes it by itself. If the TORCHLink file is not beside TORCH, TORCH takes it out of itself and puts it into its settings folder.
- The two computers find each other through the public relays of the [iroh](https://iroh.computer) project and then connect directly. The guest's header then says **DIRECT**.
- If a direct connection cannot be made, the data goes through a relay: **RELAY, FILES ARE SLOW**. Edits and transport work, large files are transferred slowly.
- Everything is encrypted between the two computers. The relay sees IP addresses and the amount of data, but not the content. The public relays come with no guarantee of service.
- TORCHLink asks the router to open a port by itself (UPnP), if the router can do that.
- An invite is the key to the project: send it only to the people you are inviting. **Reachable over the internet** in the torch menu switches off access from outside.
- **Weak connection.** If nothing arrives from a person for a few seconds, **WEAK CONNECTION** appears beside their name, but they stay in the project. After a break TORCH comes back in by itself, catches up on edits and continues files from the same place, and nothing done in the meantime is lost. A person disappears from the list after a minute without a connection or when they close TORCH.
- If the connection fails, TORCH says on the start screen what exactly is in the way.

The project is available while the host has the program open. To keep it available all the time, run `TORCHServer --folder=<folder>` on a computer that is always on. The password is taken from the variable `TORCH_PASSWORD`, and the invite has the form `address:port/password`. The host is then whoever has been in the session longest.

## Together and separately

The **FULL COOP / SOLO VIEW** switch at the top right; everyone has their own.

| | FULL COOP | SOLO VIEW |
| --- | --- | --- |
| Start, stop, position, loop | shared | your own |
| Scrolling and zoom in Edit and the mixer, whether the mixer is open | shared | your own |
| Plugin windows, their pages and tabs | open and switch for everyone | other people's do not open |
| Columns, height and hidden tracks | shared | your own |
| Timeline modes (RETURN, FOLLOW, POINTER) | shared | your own, or shared if transport is shared |
| Edits in the project | visible to everyone at once | visible to everyone at once |

- **SOLO VIEW can be adjusted.** A right-click on **SOLO VIEW** switches on shared transport or a shared view. Scrolling and plugin windows are always your own there.
- **Your view is not lost.** When you switch to FULL COOP the screen becomes shared, and when you return to SOLO VIEW everything is as you had it before: zoom, columns, hidden tracks.
- **OFFER MY VIEW.** A right-click on **FULL COOP** offers those in FULL COOP your view from SOLO VIEW. Each of them gets a card with **ACCEPT** and **SOLO VIEW** for 30 seconds: whoever accepts sees your view, whoever chooses SOLO VIEW keeps their own.
- If two people move the screen at the same time, it follows the one who started first.
- **Your colleagues' mice** are visible in the project with name and colour. A mouse is tied to the track and the place in the song, so it points correctly in a window of another size too. If your mixer or chat is in a separate window and your colleague's is at the bottom of the main one, the mouse is on the same fader or button. It is not visible over plugin windows.
- **Time lines.** In SOLO VIEW you can see where the others are playing right now: a thin line in the person's colour with their name. It moves with them and does not affect your transport. Those working in FULL COOP see the lines of those who have gone to SOLO VIEW.
- **Clicks in plugins.** In FULL COOP a click in a plugin window is repeated on your colleagues' computers in the same place of that plugin: a page, a tab, a list. Knobs are still sent as values, so nothing is triggered twice. File dialogs and account logins are not sent. Some plugins may not accept such a click.
- **Edits are visible in motion:** your colleague sees a clip, a fade or an automation point while you are still dragging it. The edit itself is made when you release the mouse.
- **Tooltips** on the buttons can be switched off in the SETTINGS menu (**Show tooltips**), for you only. Who the host is and the delay of each plugin remain visible even then.
- Hover over a name to see in the tooltip who the host is. **SETTINGS > Make somebody else the host** hands this role to another person: after a few seconds everybody connects to them, and the former host stays as a participant and may leave. This is not available during recording. The torch at the top right burns while there are at least two people in the session.
- **Observer.** The host clicks a participant's name in the header and switches on **Observer**. An observer listens, watches and points with the mouse, but changes nothing. Chat and voice work for them. On the Mac, knobs in plugin windows are not locked for an observer yet, but their movements do not reach the others.

## The project folder

The start window shows under **NEW PROJECT** where the folders of new projects go, and the **CHANGE** button beside it changes the place. Copies of your colleagues' projects appear there too. Projects that already exist stay where they were. Until you choose something, it is `Torch` in your Music folder.

Every project has its own folder with everything it needs:

| What | Where |
| --- | --- |
| The project itself | `Name.torch`, this is the file to open |
| Recordings and imported sound | `Audio`, files are named after the tracks and the source files |
| Finished mixes and tracks | `Renders` |
| Plugin settings | `Plugins` |
| Sound for **SYNC** | `Frozen` |
| Chat attachments | `Chat` |
| Earlier states | `Backups`: on opening and every few minutes if something has changed, the last 20. How often is set in **PROJECT > Autosave** |
| Internal files | `Data` |
| Temporary files, may be deleted while the project is closed | `Cache` |

- You can move and rename the folder as a whole. Files inside `Audio` can be renamed too: TORCH recognises them by their content.
- Your colleagues get the same complete folder in their folder for new projects. Without the host it is opened by **MY COPY** in the recent list. Edits from such a copy do not get into the shared project by themselves: when you connect again, the project will be as the host has it, and your variant stays in `Backups`.
- **Your own variant of the project.** If you worked in your own copy and then connected to the shared one, and they differ, **Import data from your project version** appears in the PROJECT menu. There you can take the tracks, clips, plugins and automation you need from your variant. The button also appears when another person has become the host.
- **PROJECT > Save a copy with all files** saves the project with all its files to another folder, **Show the project folder** opens the folder.
- To return to an earlier state, choose it in **PROJECT > Go back to an autosave**. This is an ordinary edit: it can be undone. A file from `Backups` can also be opened; it is then placed alongside as a separate project.
- Undo steps are stored with the project: after closing and opening it, undo and redo continue from the same place.
- If TORCH was not closed properly, it says so the next time you open the project and offers the autosaves.
- Projects from versions before 0.12 do not open. TORCH does not touch them. Projects from 0.30 open without loss; before the first opening in the new version the previous file is kept in `Backups` for good.
- **PROJECT > Recent projects** opens a recent project straight from the header; the current one is saved.

## The Edit window

The cursor changes its role depending on the place on the clip:

| Place | Action |
| --- | --- |
| Upper half | Select a range, also on several tracks at once |
| Lower half | Move the clip. With Ctrl: off the grid. With Alt: a copy. With Alt and Shift: move the sound inside the clip |
| Edges | Trimming |
| Small squares in the upper corners | Fades |
| The dB number at the lower left | Clip volume |

A clip dragged onto another covers it. What lies under it is trimmed, and a 5 ms micro crossfade is placed at the joint so that there is no click. The same happens with a clip edge pulled over its neighbour, a copy made with Alt and a move along the grid. What was cut off is not lost: the edge can be pulled back out. A clip that is covered completely is deleted, and Ctrl+Z brings it back. A long crossfade is made over a selection with the **F** key and then changed by dragging its edges. A right-click on it changes the curve: EVEN (straight), EQUAL POWER (without a dip in volume), DIP (with a dip) or SOFT (smooth). The crossing point can be dragged with the mouse within the crossfade, and "Centre to the middle" returns it to the middle. The curve of ordinary fades is changed in the same way.

**Crossfade with the mouse.** Where two clips stand directly side by side, move the mouse to the upper corner and pull down: the crossfade grows to both sides of the joint for as long as the clips have sound beyond their edges. Pulling sideways in the same place makes an ordinary fade of one clip. A finished crossfade can be taken and dragged left and right: it moves as a whole, one clip gets longer and the other shorter, while the sound itself stays in its place. It does not go beyond the recorded sound of the clip. A click on a crossfade selects it; Delete or Backspace removes only the crossfade, the clips stay.

**Files with the mouse.** Drag a sound or MIDI file from Explorer onto a track: you can see where it will land. In an empty place each file gets a track of its own.

**A project with the mouse.** A project from TORCH or another program (.ptx, .rpp, .als, .song, .flp, .zip) dropped into Edit opens in place of the current one. The current one is saved. A project from another program becomes a new TORCH project, and the original is not changed. If others are in the session, TORCH asks: **New session** (the host moves together with everyone; anybody else leaves alone and the session goes on), **Add** (the tracks are added to the shared project, the tempo stays) or **Cancel**.

**Playback line.** The button with a line beside the tempo slides out the modes:

- **RETURN:** after stopping, the line returns to where playback began (the N key). Without it, the line stays where it stopped.
- **FOLLOW:** the line stands at a third of the screen from the left and the song moves under it. Without it the screen turns the page behind the line.
- **SELECTION:** playback starts at the beginning of the selection and ends at its end.
- **LOOP** switches the loop on. The button with the modes is lit while it is on. If both the loop and SELECTION are on, the loop is used.
- **POINTER:** clicks and selections during playback do not interrupt it. They set a separate line, and the next start begins from it. A double-click on the ruler jumps there at once.

**Pencil.** The **PENCIL** button slides out the shapes: freehand, straight line, wave, triangle. The period of the wave and the triangle equals the grid step, and the mouse sets their height. You can draw automation, tempo and the sound itself. In the MIDI editor the same shapes work on velocity and controllers.

**Wave height.** VIEW > **WAVE ZOOM** makes the waves larger on the screen only; the sound does not change. A double-click returns to x1.

**Cutting out silence.** Right-click a clip > **Cut the silence out**. The threshold is found automatically, and the waveform shows at once what will go. The pieces stay in their places, the files are not changed.

**Selection.** Drag the mouse over the upper half of clips or over empty space down across the tracks, and the range is selected on all of them. The playback line stays where it was put. If you drag from the line itself or from the pointer, the selection starts exactly there, even off the grid. The selection is shown inverted: a dark background, the wave in the track colour. A Shift-click extends it. A Ctrl-click (Cmd on the Mac) collects several clips, a Shift-click takes all clips up to that place. Deleting, copying, duplicating, splitting and moving work with everything selected. Pasting replaces what lies in that place.

**Grid.** The **GRID** button: from a bar down to 1/64, triplets and dotted notes. F4 or a right-click on the button switches the grid off and on. While Ctrl is held, dragging ignores the grid.

**Loop.** Drag the mouse along the ruler with the bar numbers. If the loop is off, this selects a range on all tracks, shown on the ruler as a grey strip. If it is on, it sets the loop, an empty frame on the ruler, which can be moved and pulled by its edges. **LOOP** among the line modes (Ctrl+Shift+L or 4 on the numeric keypad) switches it on and off, and if something is selected, takes the selection. While the loop is on, it follows a new selection. In FULL COOP the loop is shared by everyone.

**The keys** are the same as in Pro Tools wherever both programs have the command. In the keys window (**F1**) another layout can be chosen at the top: Reaper, Studio One, FL Studio or Ableton Live. Where TORCH has no such command, the key is empty. Your changes are stored separately for each layout. The table below is for Pro Tools. Num is the numeric keypad on the right. A Russian or Ukrainian keyboard layout does not get in the way. On the Mac, Cmd works in place of Ctrl.

| Key | Action |
| --- | --- |
| Space, Num 0 | Start and stop |
| Ctrl+Space, F12, Num 3 | Record |
| Enter, Ctrl+Enter | To the start, to the end |
| Num 1, Num 2 | A bar back, a bar forward |
| Num 4, Num 6, Num 7 | Loop, QuickPunch, click |
| Num Enter (Shift+Enter on a laptop) | Set a marker |
| Num . and a number | Go to a marker |
| Ctrl+Left, Ctrl+Right | Marker back, forward |
| Tab, Ctrl+Tab | Clip edge ahead, behind |
| B, Ctrl+H | Split, heal again |
| A, S | Trim the start, the end to the cursor |
| Shift+Space | Playback at half speed, the sound an octave lower |
| D, G, F | Fade from the start to the cursor, from the cursor to the end, crossfade over the selection |
| Z, X, C, V, also with Ctrl | Undo, cut, copy, paste |
| Ctrl+D, Alt+R | Duplicate, repeat several times |
| , and . | Move by a grid step. M and / by a larger step |
| P and ; | Selection to the track above, below |
| R and T | Zoom out, in. E shows the selection and goes back |
| F4, F10 | Grid, pencil |
| Shift+M, S, R, I | Mute, solo, ready to record, hear the input |
| Alt+Shift+Up, Down | Clip a semitone up, down |
| Ctrl+= | Mixer |

The full list: **SETTINGS > Keys and mouse** or F1. Any key can be changed there: click it and press the new one. The plus adds another one. If the key was taken, the program says by what. Your keys are stored on your computer; your colleagues keep their own. There are two pages at the top of the window: **EDIT** and **MIDI EDITOR**. The MIDI editor's keys apply while you work in it, so the same key can mean different things. Transport is common to both.

Half speed does not work together with LINK, EXT, during recording, or in FULL COOP if there are others in the session.

**Touch screen.** A tap is a click. One finger in Edit and in the MIDI editor moves the window itself. To move or trim a clip or a note, tap it first, then drag. To select an area, hold your finger on an empty place and drag. A long press on a clip or a button replaces the right mouse button. Two fingers change the zoom: side by side in time, one above the other the height of tracks or notes. With the pencil on, the finger draws. In the mixer you can move several faders at once, each with its own finger. Clip edges, fades and small buttons are caught with a wide margin under a finger. Works on Windows; in plugin windows the plugin itself handles touches.

**Mouse.** Alt and a click (or a double-click) on a knob or fader returns it to the middle or to 0 dB. With Ctrl held, faders and pan move 10 times slower; you can also press it in the middle of a movement. Edit is scrolled with the bars at the bottom and on the right. Ctrl and the wheel change the zoom, Alt and the wheel the height of the tracks, Alt, Shift and the wheel the height of the waves on the screen.

**Markers.** The **ADD** button under the word MARKERS, to the left of the ruler, sets a marker under the cursor, also during playback. The arrow beside it opens the list. Markers are numbered from left to right. They can be moved with the mouse, a double-click changes the name, Alt and a click deletes.

**Tempo of a marker.** Right-click a marker, **Tempo...**: from there to the next marker with a tempo the song goes at that speed. It moves together with the marker. **No tempo of its own** takes it away.

**Bars, time and samples.** The **BARS**, **TIME** and **SAMPLES** buttons to the left of the ruler each switch on their own ruler; all three can be on at once. The counter at the top shows the first of those switched on. In FULL COOP the choice is shared, in SOLO VIEW it is your own. Snapping stays musical; lines by the second or by samples are visible when the grid is off (**GRID > OFF**) and **BARS** is off.

**Tempo.** Drag the tempo number up or down with the mouse, with Ctrl by tenths. A click lets you type an exact number.

**Colours.** Right-click a track or a marker, **Colour**: 24 colours, each in six brightnesses, or any other through **Any colour**. Clips can have a colour of their own. New tracks take colours in the order they are created: the 24 main ones, then the same in other brightnesses, repeating only after the 168th. The colour stays with the track when it is moved or neighbouring tracks are deleted. The interface itself has no colours, only the material is coloured.

**Track numbers** beside the name in Edit and the mixer: the place of the track in the song from top to bottom.

**Levels.** The scale is in dBFS: 0 at the top is the limit. Green, yellow above -6 dBFS; the red light above it stays on after an overload until clicked. The mixer's **VIEW** window chooses what is shown: **PEAK**, **RMS** or both at once, as at first start. Together, RMS is the bright part of the bar and PEAK the pale part above it. With **PEAK** the highest level of the channel is written under the meter; a click resets it, with Alt on all channels. To the left of the fader is its own scale in dB. MIDI notes are yellow.

**Colleagues.** Each mouse has its own colour, and the same dot stands by the name at the top.

**Track height.** Drag the lower edge of its header. Selected tracks change together, with Alt all at once, a double-click returns the normal height.

**The mode button** on an audio track opens a menu: **Playlists**, **Warp**, **ARA**. It says what is in use at the moment.

**Playlists.** Below the track its playlists open up, with one empty row. Drop a clip into it and it becomes a new playlist, and the next empty row appears below. What you hear is what lies on the track itself: drag a clip there, or select a range in a playlist and press **TO MAIN**. A double-click on a playlist's name puts it in place of the one you hear as a whole. Right-click: rename, copy what you hear, delete.

**Clip menu.** Right-click an audio or MIDI clip: **Copy**, **Paste** (at the playback line), **Cut**, **Mute**. It applies to all selected clips.

**Consolidate** (CLIP menu, Alt+Shift+3) gathers the selected range into one file per track. Fades, crossfades, clip volume, warp and Clip EQ go into it; the track's plugins, fader and automation do not. Everyone in the session computes the same file on their own computer, so it does not travel over the network. While a colleague is computing, **CONSOLIDATES** stands beside their name. The previous files stay, and Ctrl+Z brings everything back. MIDI clips are simply joined.

**Transposing.** Right-click a clip, the **Transpose** row: an octave and a semitone down and up. The menu does not close, so you can listen to the result straight away. A click on the number lets you type your own, for sound also with cents. All selected clips change; in MIDI clips the notes move.

**Clip equaliser** (right-click a clip > Clip EQ, also in the CLIP and ARA menus). Every clip has six bands of its own. The panel at the bottom shows the curve over the spectrum of the clip. Move the points with the mouse; the wheel changes the width, the right button switches a band on and off, a double-click resets it. If several clips are selected, all of them change. A clip with an equaliser is marked EQ. The equaliser does not go into AAF.

**New track.** Right-click an empty place in Edit to open the list: Audio, MIDI, Rack, Aux, Remote or a folder. A double-click does not create tracks. **TRACK > Several new tracks...** creates several at once: kind, number, mono or stereo.

**MIDI.** A double-click on an empty place of a MIDI track, or right-click > **New MIDI clip here**, creates a clip. A double-click on the clip opens the editor at the bottom of the window; **WINDOW** takes it out into a separate window.

- The **PENCIL** button in the editor decides what the mouse does in an empty place (the pencil in Edit does not depend on it). **On:** a click places a note, dragging on makes it longer, and you select with a frame while holding Ctrl. **Off:** the mouse selects notes with a frame, and a double-click places a new note. In both cases a note is moved by its middle, its edges change the length, a double-click on a note deletes it, and Alt while dragging copies it. TORCH remembers the setting.
- Note names are written on every key, the octave number only on C.
- Below the notes are lanes for values: velocity, pitch bend, pedal and other controllers.
- When a key is chosen, only its notes are visible. Notes of the clip that are not in the key stay where they are, and their rows are red. Dragging up and down moves by scale degrees.
- A range can be selected with the mouse on the editor's ruler. It is the same as in Edit: a frame for the loop, a grey strip for the selection.
- **Export:** a right-click on a MIDI clip or track saves a `.mid`.
- **Retrig** in the NOTES menu (right-click a note) gives a note a step from 1/4 to 1/64, including triplets. Then use Alt and the wheel over that note: forward adds copies along the grid, back removes them. Every note has its own step. Anywhere else, Alt and the wheel change the height of the rows.
- Delete and Backspace delete notes. **STOP** silences everything that is still sounding, even if nothing is playing.
- Quantising (Ctrl+0) works with the selected notes in the editor and with whole clips in Edit: grid, strength, swing, starts and ends. **AS PLAYED** brings back what was played. A right-click on **QUANTISE** opens the settings. The **Q** button on a MIDI track aligns notes already while recording; a right-click on it chooses the grid and strength.
- **A right-click on a note** opens the **NOTES** menu right below it. **Transpose...** moves the selected notes (or all of them) by a number of semitones, up or down.
- In **FULL COOP** the editor is open for everyone, and you can see a colleague moving notes.

## If the sound crackles

TORCH computes the sound 150 ms ahead, so heavy plugins do not disturb playback. The turn of a knob is heard with the same delay. When a track is ready to record (red dot) or **LINK** is on, there is no reserve, so that there is no delay on the input. Then everything depends on the buffer size of the sound card.

**SETTINGS > Audio devices** shows the load (LOAD) and how many times the sound was not ready in time (DROPOUTS). If the number grows, increase the buffer of the sound card.

**Broken driver.** TORCH first tries a voice chat device in a second, invisible copy of the program. If the driver hangs or crashes, it happens there. Such a device turns grey in the list with the mark **DRIVER ERROR**, and TORCH does not touch it again until you press **RETRY**. If TORCH closed while opening a card for the DAW, it also stays switched off at the next start.

## Mixer

The mixer lies at the bottom of the window. Its upper edge changes the height. Drag it by the strip at the top and it becomes a separate window. To bring it back, drag it by the same strip to the lower edge of the TORCH window or press **DOCK**. The mouse wheel does not change volume and pan.

## Tracks, folders and routing

- **A folder** (TRACK > New folder) is both a group of tracks on the screen and a bus: their common sound goes through its fader and plugins. Drag tracks in and out by their headers.
- **An aux** is a track without clips: sends go to it, or outputs are directed to it.
- **Sends:** up to five per track, before or after the fader; the volume of a send can be automated.
- **OUT:** where the track goes. This is the master, a folder, an aux or another pair of outputs of the sound card.
- **A group** (Cmd/Ctrl-click several tracks, then **TRACK > VCA Group from the selected tracks**): volume, pan, mute, solo, record and clip edits can be shared. The name is asked for at once; later a right-click on the group button changes it. What exactly is shared is switched on item by item in the group's menu (the button with its name in the mixer or Edit; it can be shown through VIEW). **GROUPS** in the VIEW panel is a list of all groups, where they are switched on and off. Clip edits on one track of a group are repeated on the others if editing is switched on in the group. Volume and pan keep the difference between the tracks.
- **The master output** is chosen on its channel in the mixer (VIEW > OUTPUT) or in the ROUTING window. It is personal: everyone has their own sound card. The first pair is the default.
- **The master** is in the mixer; in Edit it is switched on through VIEW. Plugins and automation work on it.
- **VIEW** at the left in the Edit window opens a panel that slides out from the left and stays open; **VIEW** in the mixer opens a small window of its own. They are set separately: what is visible in the tracks and what is visible in the channels. The list of hidden tracks is one for both Edit and the mixer. A hidden track keeps playing.
- **DELAY** in the mixer shows by how many samples the plugins delay the channel; hover over it to see each plugin and the milliseconds. TORCH shifts the other channels by itself, so everything sounds together. It can be removed through the mixer's VIEW.
- **Split to mono** (right-click a stereo track): two mono tracks appear below it, .L and .R, with all clips, fades and playlists, panned left and right. Together they sound exactly like the original without plugins, which is why they stand 6 dB lower. The original stays with its plugins and is muted. This happens at once: each new track takes one channel from the same file, and no new files are created or transferred.
- **Phase:** the button with a crossed circle on the track and in the mixer inverts the phase after the inserts. It can also be hidden through VIEW.
- **A send in use:** a click on the dot changes where it goes; **Delete** is there too. A click on the name opens the fader and **PRE / POST**.
- **Make inactive** and **Hide** (right-click a track, or VIEW) are different things. An inactive track is grey, sounds for nobody and does not use the processor. A hidden one is not visible, but plays. Both can be used together.
- **The right button** on a plugin or send switches it off and on. Dragging moves it to another place or another track, with Alt it is copied together with its settings and automation.
- **Plugin and send slots:** up to five in one column, more than five in two columns of the same total width, and if there are more than ten, the channel grows upwards. No more than 20 plugins and 20 sends per track. Plugins are placed on the master in the same way.
- **Folders** are folded with the triangle to the left of the channel's name, in Edit and the mixer at once. The coloured line at the top shows which channels lie in the folder.
- **The height of the mixer** never gets smaller than what is needed to see a whole channel.
- **Markers** are described above, in the Edit section.

**Several outputs of the sound card.** Switch on the pairs you need in **SETTINGS > Audio devices**, and they appear in the **OUT** menu. The master plays on the first pair that is on. A track you have sent to another pair bypasses the master, and only on your computer: everyone's sound cards are different. This does not affect export.

## Media data: all clips and files

**VIEW > Media data** opens a table of all audio and MIDI clips of the project, including those in inactive playlists: track, start, length, file, format, size, and for MIDI the number of notes. A click on a heading sorts, the search looks through all columns, a double-click shows the clip in the project. Right-click: show the file in its folder, listen, rename.

- **LISTEN** or Space plays the clip on its own, without the track's plugins.
- **COPY MEDIA TO CURRENT FOLDER** brings back into the project folder what is missing there, from where it once came. Importing always copies files into the project anyway, so usually there is nothing to copy.
- **MOVE MEDIA TO CURRENT FOLDER** does the same and moves the originals to the recycle bin. Before that every file is compared with the copy in the project, and TORCH shows the folders and asks: projects of other programs will no longer find these files. TORCH remembers originals since version 0.19. MP3 files stay in place, as does everything in the folder of any TORCH project.
- **FIND MISSING** looks for lost files in the chosen folder by name and length. A single file can be pointed out by hand with a right-click.
- **DELETE UNUSED** moves audio files of the project that no clip needs to the recycle bin.

## ROUTING: all connections in one table

**VIEW > Routing** (Alt+Shift+R in the Pro Tools layout, Alt+R in Reaper) opens the window: tracks in rows, destinations in columns, a click connects. Drag the mouse down a column to connect several tracks at once. The mouse wheel scrolls up and down. Selected tracks change together.

- **OUTPUTS:** the master, folders and aux tracks (a solid square, shared by everyone) and the additional outputs of your sound card (a framed square, only for you).
- **INPUTS:** which input the track records from, only for you.
- **SENDS:** sends to aux tracks and folders; a second click removes the send.
- **MY SOUND CARD:** here you can choose a colleague and change the inputs and outputs on their sound card. The first time in a session they have to press **Allow**.
- **MIDI IN** and **MIDI OUT:** the device and channel of every MIDI track and pad, only for you. **None** means no keyboard plays this track. With **Add parallel** ticked in the menu, one track can have several devices, each with the channels you choose; in this table that is several marks in a row.
- **OSC IN** and **OSC OUT:** described below, in the OSC section.

**What is saved with the project.** Sound card inputs and outputs, MIDI IN and MIDI OUT with their channels, **I** monitoring and solo are kept in the project folder separately for each computer (`Data/Setup`). If a device is not there now, its name stays with the mark **NOT HERE** and returns together with it. Record-ready is always off on opening.

Where there is no square, the connection would close the sound into a loop.

## Freeze: freezing a track

Right-click a track, **Freeze**, or TRACK > Freeze or unfreeze the selected tracks. TORCH computes the sound of the track with its plugins and unloads them to free the processor. While the track has the light blue **FROZEN** button, its clips and plugins cannot be changed, but volume, pan and sends work. A click on FROZEN or **Unfreeze** brings everything back as it was. Freezing is shared by everyone in the session.

## Warp

The **CLIP** menu (or right-click an audio clip):

- **Warp** stretches the clip to the tempo of the project. **Find its tempo** detects the tempo of the recording itself; it can also be typed by hand (**Its tempo**).
- **Hits to the grid** puts the hits onto the grid.
- The markers on the clip are moved with the mouse. A double-click in the strip with the name adds or deletes a marker.
- Three modes: for rhythmic sound, for complex sound, and like tape, where the pitch changes together with the speed. The pitch can be changed separately.

The source file does not change. The stretched sound is computed in the background, which takes time with long recordings.

## CLICK

The **CLICK** button slides out the metronome panel at the left above the tracks, and the tracks move down: ready-made sounds or a file of your own, metre up to 7/8 and complex groupings, the volume of the beat, the accents and the subdivision. Only you hear the metronome.

## EXT: synchronising over MIDI

The **EXT** button in the header slides out three: **MIDI**, **LINK** (Ableton Link) and **MIDI MAP** (mapping). It is lit while at least one of them is on. **MIDI**: TORCH follows another device or program. The button switches **SYNC** and **START/STOP** on and off at the inputs from **SETTINGS > MIDI devices**: at those where they were on last time, and if they were on nowhere, TORCH listens to all MIDI inputs. It understands MIDI Clock (start, stop, continue, position, tempo) and MIDI Timecode (24, 25, 29.97, 30 frames). Switch on sending MIDI Clock or MTC on the other side. When the signal has arrived and is playing, the button is green and shows the tempo or **MTC**.

- The tempo of the project becomes the tempo of the MIDI Clock if the project has no tempo curve and nobody is recording.
- The hour in MTC is not taken into account: 01:00:00:00 is the start of the song.
- During recording and in a loop TORCH starts together with the leading device but does not adjust on the way.
- **MIDI** and **LINK** do not work together. MIDI Clock can be sent in **SETTINGS > MIDI devices**.

## MIDI mapping

1. Press **EXT > MIDI MAP** (Cmd/Ctrl + M). Everything that can be assigned lights up.
2. Click a fader, pan, button or send. For a plugin's knob, turn it in the plugin window.
3. Turn a knob or press a key on the controller. Esc finishes.

So that the volume does not jump, the controller's knob starts to act when it reaches the current value. Assignments are personal. Endless encoders are not supported yet.

## Recording

1. Choose the input of the track with the **IN 1** button (or **MIDI** on a MIDI track) and press the red dot on the track: it is ready to record. On a very low track the dot is beside the name.
2. Press **REC**. It blinks: ready. **PLAY** or Space starts the recording. During playback, **REC** starts and ends the recording at once, and playback goes on. The keys Ctrl+Space, F12 and Num 3 start recording right away, without PLAY.

**Hearing the input.** The **I** button on the track plays the sound of the input through its plugins. On a MIDI track it lets the notes from the keyboard through. The buttons are hidden through **VIEW**: **MON** is monitoring, **INPUT** is the choice of the sound card input.

**Playing for everyone over MIDI.** Right-click **I** on a MIDI track, then **Stream MIDI to others**. Everyone in the session hears at once what you play on the keyboard, through the plugin of this track on their own computer. There is no need to record or to press the red button. An orange dot on **I** means that sending is on. The others see a dot in your colour there. TORCH constantly compares which keys and pedals you are holding, so a lost note or its end is put right at once. If the connection breaks, the notes end by themselves.

**Recording a colleague.** The track's input button also shows your colleagues' inputs, and a right-click on the red dot shows the list of people. The first time in a session the colleague has to press **Allow**, and they can see that their track is ready to record. When you end the recording, the colleague's track gets its previous input back.

**MULTI REC.** Right-click the main **REC** button. Normally it records only on your armed tracks. With **MULTI REC** on, the **REC** button of any participant starts recording for everyone at once, in FULL COOP and in SOLO VIEW. The switch is shared, and the button then carries the letter M. **Only at ...** in the same menu records only at the chosen person.

**AUTO FOLLOWS REC** is in the same menu: the main button switches automation writing on and off together with itself.

**LATENCY SHIFT LOCAL** is there too: for people sitting in one room who listen to one computer and record on several. It is switched on by the person whose computer is heard, and the name is shown in the menu. During recording TORCH compares by how many milliseconds the computers differ and puts every take where it sounded to the player. After recording you can see by how much the take was moved. When everyone listens to their own TORCH, the mode must be off.

**MIDI inputs and outputs.** The input button chooses the device and the channel. A MIDI track without an instrument has one output, **MIDI OUT**: device and channel. With an instrument there are two outputs: for sound and for MIDI.

**Count-in.** Right-click **REC** or the **CLICK** button: one or two bars are clicked before recording, and the **REC** button shows how many beats are left. Stop cancels it. The count-in is personal and off at first. It does not exist with LINK and EXT.

**In a loop.** If **LOOP** is on, every pass becomes a separate take in a playlist of its own. The last complete one is heard. The loop must be longer than two seconds. MIDI passes are gathered in one clip.

**Record modes: right-click REC.** On the main **REC** button the mode is chosen for all tracks at once, on the red button of a track only for that track. A track with a choice of its own keeps it; **As the main record button** returns it to the common one. After starting the program, the main button is always on OVERDUB. The mode is visible on the button itself: one circle is OVERDUB, two circles on top of each other MERGE, the letter P is QuickPunch, and the number in the corner of the main button is the count-in bars.

**OVERDUB** (the default) puts the new recording on top of the old clip. **MERGE** moves the covered part of the old clip into a new playlist at the same place. Both work for MIDI, and MIDI tracks now have playlists too. The record button of a MIDI track also has **ADD**: new notes are added to the notes of the clip.

**QuickPunch** is switched on in the same menu with its own tick, together with OVERDUB or MERGE. During playback, **REC** switches recording on and off instantly, as many times as you like. All that time the track with the red dot is recorded in full, so the edges of the punches can later be pulled out in both directions. If **REC** was never pressed, nothing is saved.

**The pencil** (**PENCIL** or **F10**) draws freehand, a straight line or a wave. The length of the wave equals the grid step, the height depends on how far up or down you move the mouse. You can draw on automation lines (the **A** button on the track), on the tempo curve and in the sound itself.

**Drawing in the sound.** Zoom in on the clip (Ctrl and the wheel) until about half a second of sound is left in the window, and draw over the wave, for example a straight line across a click. For exact edits you can zoom in down to single samples. In stereo the channel under the mouse is drawn. The source file does not change: the edit is visible in all clips of that file, is undone with Ctrl+Z, and the clip menu removes all such edits at once. While there is an ARA plugin on the track, its sound cannot be drawn in.

**The tempo curve** is visible in the timeline while the **CLICK** panel is open. A click places a point, the point can be dragged, a double-click deletes it, the right button gives an exact number and the choice between a smooth transition and a jump, **CLEAR** removes the curve. MIDI, the click and clips with warp follow the tempo; ordinary audio is not stretched. While somebody is recording, the tempo cannot be changed.

A new take is placed on the track, and what was under it stays in the previous playlist. Every participant can record with their own sound card, even at the same time on different tracks. A finished take is sent to everyone at once. You can hear your own input through the program if you switch on **Hear … through TORCH** in the input menu. The input and the record-ready state are personal.

**Who records what.** A track that a colleague has made ready to record has a frame in their colour with their name, and it cannot be taken. The host can release it with a right-click on the dot. While the recording runs, the region grows on everyone's screen. **MULTI REC** switches on simultaneous recording at several people.

**Hearing a colleague during recording.** A track taken by a colleague has a button with headphones. It plays the sound of their input through the fader and plugins of this track. It works in both directions and is off at first. For the person playing, the same headphones light up on their track, and the tooltip says who is listening. The sound arrives with the delay of the network, but the recordings of both land exactly in place in the project.

**SETTINGS > MIDI devices.** For each device separately: whether to pass notes, controllers, pitch bend, aftertouch and program change, as well as **SYNC**, **START/STOP** and an offset in milliseconds or samples. SYNC on an input means that TORCH follows the clock of that device, on an output that it sends MIDI Clock there. START/STOP decides separately whether start and stop are passed on. SysEx is not transferred. A following drum machine gets an ordinary start from the beginning of the song, and from the middle it comes in exactly at the next bar; until then it is silent.

**Computer keyboard.** Choose **Computer keyboard** as the input of a MIDI track. A S D F G H J K are the white keys, W E T Y U the black ones, Z and X change the octave, C and V the velocity. The letters play while such a track is ready to record or is being monitored; shortcuts with Ctrl and the space bar work as usual.

**Notes during recording** appear in the clip as you play, for all participants.

## Rack

**TRACK > New Rack track** creates a track whose notes are played by separate pads, like Drum Rack in Ableton Live. The **PADS** button opens its window. Up to version 0.36.1 it was called NeuroRack.

- Drop sounds onto the pads or right-click a pad. Several files at once fill the pads in order. Instead of a sample you can put your own VST instrument on a pad. A clip from Edit can be dragged onto a pad too: the pad plays exactly the part that the clip plays.
- **The window** can be resized and keeps its size and place. Ctrl+Z and the other keys work in it. A pad struck higher up with the mouse sounds louder.
- **Several pads at once:** Ctrl or Shift and a click select them. Knobs, colour, output, CHOKE and REPEAT then count for all of them, Delete empties them.
- **Sound.** Volume, pitch, pan, start and end, envelope, **FILTER** (left takes the highs, right the lows), velocity sensitivity, **REVERSE**, **GATE** or playing to the end, **MONO** (a new hit ends the one before). The knobs of a pad can be automated.
- **Sound editor.** The mouse wheel zooms in down to single samples. Start, end, attack, decay, release and the fade at the end are dragged on the wave. As in Edit, dragging in the upper half selects a new part, and in the lower half it moves the selected part without changing its length. Shift and a click makes it longer or shorter. A line shows where it plays. Start and end snap to where the wave crosses zero, so that they do not click. **<** and **>** put the previous or next sound of the folder on the pad.
- **Layers.** Shift and drop adds another sound to a pad, up to eight. Each has its own volume, pitch, pan, start, end, **M** and **S**. They play **TOGETHER**, **BY STRENGTH** or **IN TURN**.
- **WARP.** A loop on a pad follows the tempo of the song and keeps its pitch. TORCH finds its tempo and writes it on the wave; if it finds none, it takes the tempo of the project. Click the number to correct it.
- **Warp markers.** Double-click the wave: a marker appears, and **WARP** goes on by itself if it was off. Drag the marker as in Edit: the sound under it moves along, and everything up to the next marker on both sides is stretched or squeezed. The lines behind the wave are the beats of the project; markers snap to them, with Ctrl they go anywhere. The tempo at each marker is worked out by itself. Click its number to type it, take that of the project, have it found, or say how many beats the part lasts. A double-click on a marker deletes it.
- **HIDE SOUND** hides the sound editor, and the pads become larger. **SHOW SOUND** brings it back.
- **REPEAT**, beside the knobs: while it is lit, the pad is repeated as long as you hold it, with the mouse or on a keyboard. Each pad has its own REPEAT and its own step, in the button below it. What you play that way is recorded as ordinary notes. Notes in clips are not repeated.
- **Slicing.** Right-click a pad with a sound: cut at the attacks, at beats or into equal parts. The borders are moved on the wave, and the finished pieces go onto free pads. With **CLIP** you also get a MIDI clip that plays the loop from its pieces.
- **One plugin for several pads.** Right-click a pad, **Instrument > From C2**, or drag it with Ctrl onto the pad that holds the plugin. It then plays that plugin, with its own note, which **PLAYS** changes. So C and A of a synthesizer can lie side by side. Such a pad has no effects or recorded audio of its own: its sound is on the pad with the plugin.
- **CHOKE:** pads with the same number cut each other off, for example an open and a closed hi-hat.
- Every pad is its own channel: plugins, sends, volume, pan, mute, solo, output and its own **MIDI OUT**. The plus to the left of the track name opens them out in Edit and the mixer.
- **CATCH AUDIO** on a pad's row in Edit: when the Rack track records, the sound of this pad is recorded as audio too. Every take goes onto a new playlist of the pad. What lies there plays instead of the notes; on the playlist **LIVE** the pad is played by notes as before. It is recorded before the effects and the fader. For a pad that plays a machine over MIDI OUT, choose there the input that the machine comes back on.
- **An empty pad** can have a MIDI OUT and a sound output too: handy when an external machine plays.
- Pads take WAV, AIFF (`.aif`, `.aiff`, `.aifc`, any bit depth), FLAC, OGG and MP3. Samples from Ableton's own packs are encrypted and only Live opens them: export them to WAV there.
- **Presets and files** are on the left: saved racks (`.neurorack` with their sounds) lie in the NeuroRack folder beside your projects. A double-click loads a rack in place of the current pads, Undo brings the previous ones back. A click on a sound plays it. It stops when you drag it, click it again or press Esc. The star beside a sound puts it on the page **FAV**. Drum Rack presets from Ableton (`.adg`) open there too, if their sounds are on the computer and not protected.
- In the mixer, a Rack track has the **PADS** button instead of the first plugin slot.
- A rack and its pads cannot be frozen.

## Sidechain

If a plugin has a sidechain input, its window has a **SIDECHAIN** button: choose the track that drives it, for example the kick for a compressor on the bass. The sound is taken after that track's plugins and fader, and the track can be muted and will still drive the plugin. A track with a sidechain cannot be frozen.

**Selection length.** The small window beside the transport counter. The buttons in it switch between bars, beats and hundredths (**BARS**), minutes and seconds (**TIME**) and samples (**SMP**). The selected range is counted, or the selected clips if there is none.

## VST3 plugins

On the first start the program finds all installed VST3 plugins by itself. After that, at startup it only compares the list with the folders and opens only new and updated plugins, several at once and in the background. Everything else is in the plugin manager, see below. The plugins are in the menu of an empty slot, sorted by manufacturer. If you have installed a new plugin, open **Plugin manager...** there and press **SCAN NEW**. Instruments appear on MIDI tracks and replace the built-in synthesiser. TORCH no longer has effects of its own, apart from the clip equaliser, ARA and Rack; in old projects that use them they keep playing. A click on the name opens the plugin window. A click on the yellow dot at the left opens a menu: replace, remove, switch off. A right-click switches it off straight away, Delete removes the selected plugin.

- Plugins are not built into the program: every participant must have their own installed.
- Whoever does not have a plugin sees its name with a question mark. The sound passes by it, the settings are kept. The finished sound of such a track can be obtained with the **SYNC** button.
- Knobs, presets and everything the plugin keeps in its settings are sent to all participants. Two people can turn different knobs of one plugin at the same time.
- If a plugin remembers only the path to a file (as NeuroGrain and most samplers do), the file must lie at the same path on the colleague's computer.
- A plugin that crashes during the check is skipped, and the program goes on without it.

**Plugin manager** (**SETTINGS > Plugin manager...**, also at the end of the plugin menus). On the left are the folders: those of the system and your own, which you add with the button or drop there. **SCAN NEW** opens only what is new, **SCAN ALL** everything again. On the right is the list, with a search. A plugin without its tick is not in the menus, but projects that use it still play it. **FAILED** shows those that could not be opened, and they can be tried again. All this counts for this computer only.

Plugin windows stay above the main window of TORCH, but other programs can cover them.

## ARA: Melodyne and similar

A plugin with ARA support is placed in a slot of an audio track like any other. It sees all clips of the track at once, nothing has to be recorded into it, and its window and the TORCH clips move together.

- Edits belong to the file. The clip can be cut, moved and duplicated, the edits stay, and all pieces of this file on the track sound the same.
- Edits are sent to everyone who has the plugin. The others press **SYNC**.
- One ARA plugin works per track, and it stands before the others. Clip volume and fades are applied after it. In place of a crossfade, clips on such a track meet in the middle.
- If you change the warp of a clip, it is a new file for the plugin, and the edits have to be made again. So do warp first, then ARA.
- While **R** is on, the plugin has no effect.

## SYNC: the sound of a plugin you do not have

On a track where you lack a plugin, the **SYNC** button appears. Press it, and the program of a colleague who has all the plugins of this track computes its sound in the background and sends it to you. The colleague presses nothing, and their playback does not stop.

- **SYNCED:** you hear the finished sound with all plugins. Volume, pan, mute and solo work as usual.
- **SYNC lights up again:** the plugins, their knobs or the clips have changed. If only plugins have changed, the previous sound plays until you press it. If it was clips, notes or tempo, the track plays live without the missing plugin.
- The finished sound is stored in the project. It also plays when the colleague is not online.
- There is no finished sound for folders, aux tracks and the master, only for ordinary tracks.
- A MIDI track with **R** switched on plays live, so that it can be played from the keyboard.

## Automation

The **A** button on the track opens a list: volume, pan and plugin knobs. The chosen line appears under the track. A click places a point, it can be moved, a double-click deletes it.

**Recording movements.** Switch on the red button on the line itself and the small **REC** with the letter A beside the large one in the transport. Otherwise a knob during playback only sounds while you hold it, and returns to the line. A right-click on the small REC chooses the mode: **OVERDUB** writes while you hold the knob, **MERGE** from the first movement until stop, **QuickPunch** switches recording on and off on the way. A right-click on the large REC links the two buttons. **M** on the line switches it off, the points stay.

**A part of a line.** Select it with the mouse: the right button copies, pastes at the playback line (also onto another track or knob) and deletes. Ctrl+C, Ctrl+V and Delete work. **Clean all** removes the whole curve of this line. When a clip is moved, the line stays in place.

## Sound over the network

**A remote track** (**TRACK > New remote track**) sends the others what you are playing right now. The **ROUTE** button on it chooses what goes out:
- **TRACKS:** the outputs of the tracks, folders and aux tracks you are playing through, together with plugins. To send an input of the sound card, choose it on an ordinary track and switch on monitoring. What sounds from clips in Edit is not sent. If a track is ready to record but monitoring is off, the others hear it and you do not.
- **MASTER:** your whole mix. While a colleague listens to such a track, their own playback is silent.

On your side a remote track has no fader and no output. For the others it is an ordinary channel with an output and plugins but without an input, and nothing can be recorded onto it. Edit shows who is sending and with what delay. The headphones button switches listening on and off. Somebody else's remote track cannot be directed into yours, so there is never a loop.

**LIVE** (the default) keeps the delay as small as possible, **QUALITY** sends with a reserve of about 0.3 seconds and in better quality. Between two people the sound goes directly; if there are more participants, it goes between guests through the host.

**Voice chat.** Noise around the microphone is removed by a neural network on your own computer; the **NO NOISE** button switches it off. It does not touch the tracks. If the chosen microphone or output is lost, TORCH waits for it and does not switch to another. The slider beside a colleague's name changes the volume for you only, your own one changes it for everyone.

## File size

New recordings, imports and sound for SYNC are compressed to FLAC at once. It takes less space, is sent faster and returns the sound bit for bit. 32-bit float WAV, OGG and MP3 stay as they are. Files on a track with an ARA plugin are not touched either.

**PROJECT > Compress audio (FLAC)** compresses what already lies in the project, for all participants. The previous WAV files stay in the `Audio` folder, because undo may refer to them.

The program plays from an unpacked copy in the `Cache` folder. It can be deleted while the program is closed: it will be created again.

## How files are transferred

- **From everyone at once.** A file arrives in pieces from everyone who already has it. Whoever has the faster line gives more. Those who are still receiving the file already pass the finished pieces on. If somebody disappears, the others take over their pieces. Files under 1 MB come from one person. Every file is checked at the end.
- **Conversation comes first.** TORCH constantly measures what everyone's line can really do, in both directions. Voices, video, edits and transport get as much as they need at that minute, with a reserve. Everything else goes to files, and the share changes together with the line. If the connection lags by itself (bad Wi-Fi, a tunnel), files understand this and do not stop. They always have a small speed of about 100 kbit/s. When nobody is talking, files go at full speed.
- **FILES SYNC PRIORITY MODE.** The button on the **TRANSFERS** page raises files to the highest priority: they get the full speed of your line. You leave the voice chat and videos close. If you press **JOIN VOICE**, TORCH says that the mode is on and offers to switch it off. Edits, transport, the mouse and knobs work; plugin settings are sent less often. The mode applies only to you; your colleagues see **FILES FIRST** beside your name. After a restart it is off.
- **A deleted clip is not transferred.** If a clip has been removed from Edit, its file is no longer sent to anyone. After an undo the transfer continues from the same place. A file that another clip or playlist needs goes on.
- **How much is left.** Hover over a person at the top of the window: you see how many per cent of their files have been transferred and are left, how many megabytes that is and roughly how long it takes. You can see this for everyone, not only for the host.
- **Is the file already on your computer?** On the **TRANSFERS** page press **LOOK FOR AUDIO IN LOCAL FOLDER** and choose a folder. TORCH compares the name, size and length, whether WAV or FLAC, and then the sound itself. What matches goes into the project at once and is not downloaded any more. Another take with the same name is not taken, while the same sound under another name is found. A right-click on the button remembers folders: TORCH looks in them and in the projects folder by itself before downloading.
- **TEST** in the same place shows whether the connection is direct, what the line can do in both directions and how much of it files get.
- **Check before a session.** **SETTINGS > Connection check** shows for everyone the ping, the speed in both directions (**MEASURE THE SPEED**), the sound card and the signal on its inputs.
- **Each file separately.** **VIEW > Media data**, **TRANSFERS**, the **AUDIO MIDI FILES** page: name, size, per cent, speed, time left, from whom to whom (one line per file, there can be several people), and what is happening to the file now (being transferred, queued, paused because the clip was deleted, weak connection, done). The overall total is at the top, and the files being transferred right now come first.
- **Who does what.** The **ACTIONS** page is there too: time, name and action of everyone, the newest at the top. It shows edits, start and stop, recording, entering and leaving the voice chat, everything except mouse movements. The list begins at the moment you entered the project.

## Render

**PROJECT > Render...** (Ctrl+Alt+B). On the left, mark what you need: the mix, single tracks, folders, aux tracks or everything at once. Every mark gives a file of its own. On the right:

- **PART:** the whole song, the selection, the loop, or from marker to marker.
- **PLUGINS:** **WITH** all processing, **WITHOUT** effects on tracks, buses and the master. Instruments on MIDI tracks play anyway; volume, pan and fades stay.
- **FORMAT:** WAV, FLAC or MP3, with the bit depth or bit rate beside it.
- Under **MORE:** sample rate, tail (cut it off or let it ring out), stereo or mono.
- **NAME** and **FOLDER:** name and folder. The default is `Renders` in the project. Finished files are not overwritten; a new one gets a number.

After rendering you see the loudness and true peak of each file. The level is that of the mix.

Samplers such as Kontakt get the time they need to read their samples from the disk, so that no notes are missing. After a render all plugins start afresh.

## Import from another TORCH project

**PROJECT > Import from TORCH project...** Choose the project, mark the tracks and what to take from each: clips (**CLIPS**), plugins with settings (**PLUGINS**), volume, pan and sends (**MIX**), automation (**AUTO**). **ONTO** shows where it goes: to a new track or to one of yours. On your audio track the clips become a new playlist, the previous one stays. Markers and tempo are switched on separately. All of this together is one undo step, and the source project does not change.

## Export to AAF

- **PROJECT > Export AAF** saves tracks, clips, their position, fades, the volume of clips and tracks, and volume automation. The sound is embedded in the file itself, 24 bit. A stereo track becomes two, `.L` and `.R`. MIDI tracks are transferred as finished sound.
- Pan, mute, plugins of audio tracks, spare playlists, MIDI notes, folders, aux tracks, sends and the master do not go into AAF.

## What is shared and what is personal

- **Shared:** clips, notes, volume, pan, mute, plugins, folders, sends, groups, markers, comments, automation, the chosen playlist, tempo.
- **Personal:** solo, grid, selection, undo, metronome, inputs, sound card outputs, MIDI mapping, the record-ready state, which automation lines are shown.
- **Switchable:** transport with the loop, the view, scrolling and plugin windows (**FULL COOP / SOLO VIEW**).

**If two people change the same thing without seeing each other's edit, the host's version stays.** The second participant's edit is undone as a whole, and the program tells them so.

## Chat: voice, text, pictures and video

The **CHAT** button slides out the panel on the right. **WINDOW** or dragging by the dots takes it out into a separate window.

- **Voice:** **JOIN** switches it on, **MIC** switches the microphone off. Beside it you see who is in the voice chat. **DEVICES** opens the choice of devices: the DAW and the chat have different ones, for example ASIO for the DAW and Windows Audio for a laptop's microphone. There is no echo cancellation, so headphones are needed.
- **Video:** **SHARE VIDEO** shows the others your camera or screen, up to two at once. The pictures are in the chat; **WINDOW** or dragging takes any of them out into a separate window, a double-click there makes it full screen, **X** hides somebody else's and stops your own. Voice and edits are always more important: on a weak line the video becomes smaller and less frequent by itself, and files make way for it. What nobody sees is not sent. Video is not recorded anywhere.
- **Quality of your video:** right-click your own picture for resolution and pictures in a second. On **Auto** a screen is sent with 24 pictures in a second, in 1080p or 720p. What you choose counts for everyone who watches, and TORCH remembers it. If the line or the computer cannot keep up, less is sent for a while.
- **SEE TOUCH** shows everyone in the session a picture from TouchDesigner, see the TouchDesigner section.
- **Text:** Enter sends, Shift + Enter starts a new line. A right-click on a name puts it at the start of your message. Everyone sees the message. Links open with a click.
- **Files:** drag them onto the panel from Explorer or a browser, paste them with Ctrl+V or press **+**. Pictures are visible at once, GIFs move, video and the rest open with a click in the usual program. Programs (`.exe` and the like) are not sent.
- **New messages:** while the chat is closed, the **CHAT** button blinks and shows their number, and a small "Byl'k" in the colour of the person who wrote appears at your mouse for half a second.
- Sound from the chat can be dragged straight onto a track.
- Right-click: copy the text, save the file to Downloads, insert the sound into the project.

The conversation with pictures and files is stored in everyone's project folder (`Data/chat.jsonl` and `Chat`), so it is also visible in your own copy without the host. Whoever comes later receives everything that was there before. If somebody has messages that the others do not have, they go into their place by date, and none appears twice. The conversation does not go into a copy made by saving a copy of the project. When the panel is closed, the button shows the number of new messages.

## AI: control by words and voice

CHAT, the AI tab. You write or say what to do ("make the vocal 3 dB quieter", "loop bars 9 to 17"), and a neural network does it in the project. Every action is visible under the request. Everything done for one request is taken back with one Ctrl+Z.

1. Open LM Studio, load a model (for example Gemma) and switch on the server: Developer, Status: Running. If the server is off, TORCH offers the START LM STUDIO button.
2. TORCH finds the model by itself. Under **MODEL > Where it runs** you can choose LM Studio, ChatGPT, Claude or your own address of a server with an API like OpenAI's. ChatGPT and Claude need a paid API key; an ordinary subscription does not include it. The key is stored only on your computer and does not go into the project.
3. Voice: TALK or F9. The microphone is the same as for the voice chat (DEVICES), and you do not need to join the conversation. When you stop talking, the request is sent by itself. While you talk to the AI, the people in the voice chat do not hear you.
4. Speech is recognised by Whisper on your computer. On the first press TORCH offers to download the model once, 547 MB. Language: MODEL, I speak.

The AI can do almost everything that can be done with the mouse and the keys: transport, tempo, tracks, the mixer, groups and folders, sends, plugins and their knobs, automation, clips, selection, freezing, Split to mono, markers, rendering, chat messages and menu commands. It knows where things are: ask "where is the grid setting?" and it answers or opens it. It writes a MIDI part when you ask for one. It does not ask about genre, and if a request is incomplete, it asks no more than one question. Before anything that cannot be undone, TORCH itself asks you. Only you see the conversation with the AI; everyone sees the result in the project.

**Claude Code.** If you have a Claude subscription, TORCH can use it instead of a paid API key. Install Claude Code from claude.com/claude-code. Then choose **MODEL > Use Claude on your computer > With your own subscription**. If you are not signed in yet, choose **Sign in** in the same menu: Claude Code opens in a window of its own, you sign in there with your browser, and TORCH notices when it is done. TORCH starts your own Claude Code in the background for each request; it never sees your account. Requests count towards the limits of your subscription. In TORCH it only has the commands of TORCH: it cannot read your files or run programs. What it is told about the song goes to Anthropic, but no sound. STOP ends it at once, and one Ctrl+Z takes back the whole request.

**Measuring.** The AI cannot hear, but it can measure. Ask for it, for example "how loud is the chorus?" or "is there too much bass in the selected clips?": it then tells the loudness, the true peak and, if you want, the spectrum of the mix or of single tracks. It takes as long as a render, playback stops for it, and no file is left. Without being asked it measures nothing. It also sees how far each knob goes, and it can draw automation as a smooth curve.

**Strong and simple models.** TORCH recognises the level of the model by itself; it can be changed in **MODEL > How good the model is**. A strong model remembers the whole conversation of this project, also after closing, understands complex requests better and, on request, looks into your other projects and the AI conversations in them. With a simple model everything works as before: the smaller it is, the shorter and clearer the requests should be. If the model does not run on your computer, it does not see other projects until you switch on **Other projects and their chats**: their contents then go to that company. The conversation is kept in the project folder on your computer, and **CLEAR** deletes it.

**Notes and controllers.** The AI sees the notes that are already there and can change them: move, transpose, make them longer, louder or less mechanical, or remove them. It writes pitch bend, the modulation wheel, the sustain pedal and other controllers into a clip.

**Samples and audio files.** Say which sound files belong on which pads, and the AI puts them into a Rack. It also puts an audio file at a bar and fits a loop to the tempo if you tell it the loop's own tempo. It needs the whole path, such as `D:\Kit\kick.wav`, without `..` in it. Files on other computers are refused. Like any file you add, the sound goes to everybody in the session.

**Plugins by name.** The AI looks for a plugin by name, maker or kind. If you do not have it, it says so and does not take a similar one.

**Track templates.** Set up a track with its instrument, effects and settings and ask the AI to save it as a template. Later "add Rhodes" brings the track back, ready to play, without its clips. There are no ready-made templates, and there is no button for them yet, only the AI. They lie in the `Templates` folder beside the project folder if there is one, otherwise in `Templates` in the folder for new projects. A project of another program in that folder works as a template too.

**Rendering.** The AI waits until the file is ready and then says where it is and how loud it is. It can also render single tracks.

A frozen track stays as it is: the AI says that it has to be unfrozen first.

### Other AI programs on this computer (MCP)

An AI program outside TORCH, such as Claude Code, can work in the open project with the same commands. This is off at first.

1. CHAT, the AI tab, **MODEL > Other programs on this computer (MCP) > Allow them to control TORCH**.
2. In the same place choose **Copy the command for Claude Code (contains the key)** and run it in a terminal. Other programs need the address and the key from this command.
3. To end it, take the tick away. **Make a new key, the old one stops working** shuts out whoever has the old key; copy the command again afterwards.

- Only programs on this computer get in, and only with the key. Do not give the key to anybody.
- The permission stays on after a restart and applies to every project you open.
- Such a program can do what the AI in TORCH can: change the project, write to the chat, start a recording and add sound files from your computer, which then go to everybody in the session. It cannot read documents or look into your other projects.
- Each of its actions appears in the AI tab and is one step for Ctrl+Z.
- If two TORCH are open, the first one is controlled.

## OSC

**SETTINGS > OSC** switches OSC on and off, and the connections are set up in **VIEW > Routing**, on the **OSC IN** and **OSC OUT** tabs. The **ROUTE** button adds a row, and each has its own port.

- **IN:** on the left the sender's address (empty: any) and port, on the right what to move. Press the field and click any fader, button or knob in TORCH, or turn a plugin knob. The copy icon puts the OSC address of this row on the clipboard. Values run from 0 to 1.
- **OUT:** on the left a knob or button, on the right the IP and port of the program that should know where it stands.
- **THRU** in an IN row creates a row in OUT, and everything that arrives goes on there. It is not sent back to the IP the value came from.
- Instead of a knob you can choose **CLOCK** (start, stop, tempo, position) or **EVERYTHING**: then the addresses for the whole project at once work, `/torch/play`, `/torch/bpm`, `/torch/beat`, `/torch/track/1/volume` and so on. A track can be named by number or by name.

## TouchDesigner

TORCH sends TouchDesigner the sound of every track, notes and controllers, the bar and the position, volume, pan, mute and solo, on the same computer or on another one in the same network. No OSC, NDI or virtual sound cards are needed for this. In return TORCH receives a picture for the video chat.

1. **SETTINGS > TouchDesigner...**, the **INSTALL PLUGIN** button. It copies `TORCH-TouchDesigner.dll` and `TORCH-TouchDesigner-Video.dll`, which lie beside TORCH, into TouchDesigner's plugin folder (`Documents/Derivative/Plugins`).
2. Restart TouchDesigner and allow both plugins when it asks.
3. In TORCH press **SEND TO TOUCHDESIGNER** and choose what to send. **ALL TRACKS** lets you remove unnecessary tracks.
4. In TouchDesigner add the **TORCH** CHOP. The **Show** parameter chooses sound, notes, bar or mixer, **Tracks** the tracks you need.

**Another computer.** Switch on **NETWORK** in the same window, and the address of this computer appears there. Copy both plugins to the computer with TouchDesigner into the same folder and enter the address in the **Address** parameter. Only the sound of the tracks chosen in the plugin goes over the network. The clocks of two computers drift apart, and the plugin adjusts the speed imperceptibly. If the sound breaks up, for example over Wi-Fi, increase **Delay**. Windows may ask whether to allow TORCH access to the network: private networks are needed. Switch on NETWORK only in your own network: this connection has no password.

**Picture to the chat.** In TouchDesigner add the **TORCH Video** TOP and connect to it what you want to show. In TORCH open the chat and press **SEE TOUCH**. Everyone in the session sees the picture, up to 1280 by 720 and up to 30 frames per second, less on a weak line.

Up to 64 tracks and the master. Only one open TORCH on a computer sends. The plugins are separate programs with their own licence, which lies in `touchdesigner/LICENSE.txt`.

## Importing projects: Pro Tools, Studio One, Ableton Live, FL Studio, Reaper, Cubase

Drag a project file into Edit and it opens as a new project. Through **PROJECT > Import audio or project** it is added to the open one. Tracks, folders and buses, clips with trims, fades and volume, MIDI notes, volume and pan with their automation, sends and markers are transferred. VST3 plugins are transferred with their settings. If a plugin is not on the computer, its place and settings are kept. In place of a VST2, a VST3 with the same name is used, and it receives the previous settings if it understands them. Most plugins do, the rest go into the list. After the import the program shows a list of what could not be transferred. The other program's project file itself does not change, and TORCH does not save back to these formats.

The audio must lie where the other program left it, so copy the project folder as a whole.

| Program | File | What is not transferred |
| --- | --- | --- |
| Pro Tools 10 and newer | `.ptx` | AAX plugins: a VST3 with the same name is used if there is one, but with default settings. Plugin automation, metre changes, VCAs without a group, video, spare playlists with notes. Inactive tracks stay inactive. Multichannel tracks use their first two channels |
| Studio One | `.song` | Built-in Studio One plugins |
| Ableton Live | `.als` | Session View clips, built-in Live effects and racks, except Drum Rack. Routing is carried over: MIDI devices and channels, sound card inputs and outputs, Monitor In. A Drum Rack becomes a Rack: pads, samples and their settings, choke, chains and third-party VST3. Of multisamples the first zone is taken |
| Cubase 14 and newer | `.dawproject` | The project is first saved in Cubase itself: File > Export > DAWproject. The `.cpr` file cannot be read. Whatever Cubase did not write there will not be here either, for example automation |
| FL Studio 12 and newer | `.flp`, `.zip` from the export | FL's built-in synthesisers and effects, the mixer equaliser, automation other than mixer volume and pan and plugin knobs, reverse. It is better to bounce such tracks to audio before importing |
| Reaper | `.rpp` | Automation items, automation of mute, sends and the master, metre changes, reverse, JS plugins, plugins on clips, the wet/dry knob. Reaper's own plugins (ReaEQ, ReaComp and others) have no VST3, so they stay in the list too |

**FL Studio.** Audio clips of one playlist track with a common mixer channel become a track, every instrument becomes a MIDI track, and patterns become clips on it. Notes are placed an octave higher than written in the FL file, so that C5 stays C5. A mixer channel that several tracks go to becomes a bus. TORCH has no sampler, so every hit of a sample becomes an audio clip. Chords on a sampler remain notes without sound. The most reliable is the archive from **File > Export > Zipped loop package**: it contains all the sounds as well.

Muted clips are transferred from all programs and stay silent: they are grey and marked MUTED. To switch such a clip on or mute any other: **CLIP > Mute the clip**, Ctrl+Shift+M or a right-click on the clip.

**Pro Tools.** Mix and Edit groups are transferred. A VCA and a group are the same thing here, so a VCA becomes a TORCH group with its name, and its volume, mute and automation are added to the faders of its tracks. A track belongs to only one group.

Tempo changes are transferred from Pro Tools, Reaper, Studio One and Ableton Live, plugin automation from Reaper, Ableton Live, Studio One and FL Studio. TORCH recognises a knob by its number in the VST3 or by name. If it is not certain, the line is not placed and the knob goes into the list. An FL Studio project contains only the ordinal number of a knob without a name, so check such knobs after the import: the list names them.

Plugins of the master are taken only if there was nothing in the project yet. Crossfades and warp are transferred where the project itself has them, but may sound a little different: all programs have different stretching algorithms.

## Building

You only need to build it if there is no ready-made program. On Windows the file `TORCH.exe` is enough, nothing has to be installed.

Windows: `build-windows.bat`. It needs Visual Studio 2022 or newer with the "Desktop development with C++" component; the script finds CMake inside it by itself. Everything is built in the folder `torch-build` in the root of the same drive. Mac: `build-mac.command`. The first build downloads JUCE, Tracktion Engine, Opus, Ableton Link, Rubber Band, the ARA SDK, whisper.cpp and the ASIO SDK and takes a long time. If the download breaks off, start the build again.

## Licence

GPLv3 or later. JUCE is used under the AGPLv3, Tracktion Engine and the ASIO SDK under the GPLv3, Ableton Link and Rubber Band under the GPLv2 or later, the ARA SDK under Apache 2.0, LAME (MP3 writing) under the LGPL, whisper.cpp and the Whisper model under MIT, RNNoise (voice noise removal) and OpenH264 (video) under BSD. The fonts Space Grotesk, Geist Mono and IBM Plex Mono are under the SIL Open Font License 1.1; the licence texts are in [resources/fonts](../resources/fonts). VST3 plugins are not part of the program and have their own licences. Whoever you give the program to must also be given access to the source code. The full list: [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md).

How the program is built inside is described in [ARCHITECTURE.md](ARCHITECTURE.md) (in Russian).
