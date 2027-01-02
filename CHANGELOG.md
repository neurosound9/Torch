# What is new

[Русский](#что-нового-в-0366)

## 0.36.6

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

### Compatibility
- Works in one session with 0.36.4 and 0.36.5. Projects from 0.30 and newer open.

## 0.36.5

### Fixed
- TORCH could freeze when the tempo changed while a Rack or a live MIDI track was in the project, above all with **EXT > MIDI** on.
- A MIDI device that is unplugged and plugged in again no longer puts TORCH at risk of a crash.

### Compatibility
- Works in one session with 0.36.4. Projects from 0.30 and newer open.

## 0.36.4

### Assistant
- **MODEL** opens at once. The list of models no longer makes it wait.
- **OPEN CLAUDE CODE:** if Claude Code is not signed in, this button opens it in a window of its own. You sign in there with your browser, without typing commands, and TORCH notices when it is done.

### Rack
- **Tempo markers inside a sound:** with WARP on, a double-click on the wave adds a marker with its own tempo. The tempo is written beside each marker; click it to change it. The field beside WARP is gone.
- **The mouse in the sound editor** works as in Edit: the upper half selects a new part, the lower half moves the selected part.
- A sound from the list goes quiet as soon as you drag it, click it again or press Esc.

### Compatibility
- Everyone in a session needs 0.36.4. Projects from 0.30 and newer open.

## 0.36.3

### Rack
- **REPEAT** is now beside the knobs instead of on the pad. Each pad has its own REPEAT with its own step. It also works from a keyboard.

### Recording
- The large **REC** no longer starts the song. It blinks, and **PLAY** starts the recording. While the song plays, it records at once as before. The keys for recording (F12 and others) still start right away.

### Assistant
- **Claude Code:** with a Claude subscription, the AI in the chat can work through your own Claude Code: **MODEL > Where it runs > Claude Code on this computer**. It only gets the commands of TORCH.
- "Create a track" makes one empty track, also from other AI programs.

### Compatibility
- Everyone in a session needs 0.36.3. Projects from 0.30 and newer open.

## 0.36.2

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

### Compatibility
- Everyone in a session needs 0.36.2. Projects from 0.30 and newer open.

## 0.36.1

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

### Compatibility
- One session can have 0.35 and 0.36. Projects from 0.30 and newer open.

## Что нового в 0.36.6

### Rack
- **Варп-маркеры как в Edit.** Тяните маркер в редакторе звука, и звук по обе стороны растягивается под доли проекта. Темп у каждого маркера считается сам.
- **Маркер ставится всегда.** Двойной щелчок ставит его и сам включает **WARP**. Если TORCH не нашёл темп звука, берётся темп проекта.
- **HIDE SOUND** прячет редактор звука и отдаёт его место пэдам.

### Видео
- Экран передаётся с 24 кадрами в секунду вместо 10, в 1080p или 720p.
- **Правая кнопка на своей картинке:** разрешение и число кадров в секунду. Выбор действует для всех, кто смотрит.

### Ассистент
- По просьбе измеряет громкость, истинный пик и спектр микса, дорожек или выделенных клипов.
- Видит, в каких пределах ходит каждая ручка, и рисует плавные кривые автоматизации.
- Вход в Claude Code теперь в меню **MODEL > Use Claude on your computer**.

### Исправлено
- В Routing колесо мыши листает во всём окне.
- Есть и исправление из 0.36.5: TORCH могла зависнуть при смене темпа, чаще всего при включённом **EXT > MIDI**.

### Совместимость
- Работает в одной сессии с 0.36.4 и 0.36.5. Проекты 0.30 и новее открываются.

## Что нового в 0.36.5

### Исправлено
- TORCH могла зависнуть при смене темпа, если в проекте есть Rack или живая MIDI-дорожка, чаще всего при включённом **EXT > MIDI**.
- MIDI-устройство, которое отключили и подключили снова, больше не может привести к падению TORCH.

### Совместимость
- Работает в одной сессии с 0.36.4. Проекты 0.30 и новее открываются.

## Что нового в 0.36.4

### Ассистент
- **MODEL** открывается сразу и больше не ждёт списка моделей.
- **OPEN CLAUDE CODE:** если в Claude Code ещё не выполнен вход, эта кнопка открывает его в отдельном окне. Вы входите там через браузер, без команд, а TORCH сам замечает, что вход выполнен.

### Rack
- **Темп-маркеры внутри звука:** при включённом WARP двойной щелчок по волне ставит маркер со своим темпом. Темп написан возле каждого маркера, щелчок по числу меняет его. Поля возле WARP больше нет.
- **Мышь в редакторе звука** работает как в Edit: в верхней половине выделяется новый участок, в нижней двигается выделенный.
- Звук из списка замолкает, как только вы его тащите, щёлкаете по нему ещё раз или нажимаете Esc.

### Совместимость
- 0.36.4 нужна всем участникам сессии. Проекты 0.30 и новее открываются.

## Что нового в 0.36.3

### Rack
- **REPEAT** теперь рядом с ручками, а не на пэде. У каждого пэда свой REPEAT со своей сеткой. Он работает и с клавиатуры.

### Запись
- Главный **REC** больше не запускает песню. Он мигает, а запись начинает **PLAY**. Во время воспроизведения он пишет сразу, как раньше. Клавиши записи (F12 и другие) по-прежнему начинают сразу.

### Ассистент
- **Claude Code:** с подпиской Claude ИИ в чате может работать через ваш Claude Code: **MODEL > Where it runs > Claude Code on this computer**. Ему доступны только команды TORCH.
- На «создай трек» появляется одна пустая дорожка, в том числе из других программ с ИИ.

### Совместимость
- 0.36.3 нужна всем участникам сессии. Проекты 0.30 и новее открываются.

## Что нового в 0.36.2

### Исправлено
- **Двойные удары:** когда в сессии двое, ноты могли звучать два или три раза, заметнее всего в Rack. TORCH немного отскакивал назад, чтобы идти вровень с остальными. Теперь небольшую разницу он выравнивает скоростью.
- **Rack:** много ударов подряд на одном пэде больше не щёлкают.
- **Окна плагинов** держатся над TORCH, но больше не над другими программами.

### Rack (раньше NeuroRack)
- NeuroRack теперь называется **Rack**, а его дорожка **Rack track**. Старые проекты и пресеты открываются как раньше.
- **Слои:** до восьми звуков на пэде, вместе, по силе или по очереди. Добавляются перетаскиванием с Shift.
- **Звук:** FILTER, REVERSE, MONO, панорама, фейд в конце. Ручки можно автоматизировать.
- **Лупы** на пэде идут за темпом песни (WARP).
- **REP** на каждом пэде: он повторяется, пока вы держите кнопку.
- **Один плагин на несколько пэдов:** Instrument > From C2 или перетаскивание с Ctrl. У каждого пэда своя нота.
- **CATCH AUDIO:** звук пэда записывается как аудио вместе с дорожкой. У пэдов есть плейлисты.
- **Окно:** меняет размер, в нём работают отмена и другие клавиши. Можно выделить несколько пэдов. Огибающая рисуется на волне. Предыдущий и следующий звук, избранное, клипы из Edit на пэд, нарезка ещё и в виде MIDI-клипа.

### Новое
- **Менеджер плагинов** (SETTINGS): свои папки с плагинами, поиск, скрытие плагинов из меню, повтор для тех, что не открылись.
- У **маркеров** может быть свой темп.
- В **MIDI IN** есть **None**. С **Add parallel** у MIDI IN и MIDI OUT может быть несколько устройств, у каждого свои каналы.
- Факел на кнопке INVITE и в About горит, пока в сессии есть кто-то ещё.

### Изменено
- **Рендер:** настройки LEVEL больше нет. Файлы получаются с уровнем микса.

### Совместимость
- Всем в сессии нужна 0.36.2. Проекты 0.30 и новее открываются.

## Что нового в 0.36.1

### Исправлено
- **Рендер:** Kontakt и похожие сэмплеры могли терять ноты в рендере, потому что сэмплы не успевали прочитаться с диска. Теперь рендер их ждёт. Это касается и заморозки.
- **Рендер:** плагин, который при рендере работает иначе, мог потом остаться с неправильной задержкой. Теперь он возвращается в обычный режим.

### Ассистент
- **Ноты:** видит ноты, которые уже есть, и может их менять. Раньше умел только писать новые.
- **Контроллеры:** пишет pitch bend, модуляцию, сустейн и другие контроллеры.
- **NeuroRack:** раскладывает сэмплы по пэдам.
- **Плагины:** находит по названию, фирме или типу. Если такого нет, говорит об этом, а не берёт другой.
- **Шаблоны дорожек:** сохраняет дорожку с инструментом, эффектами и настройками и потом добавляет её снова.
- **Аудиофайлы:** ставит файл на нужный такт и подгоняет луп под темп.
- **Рендер:** ждёт готового файла, говорит, где он и какая у него громкость, и может рендерить отдельные дорожки.
- На замороженной дорожке говорит, что ничего не изменилось.

### Другие программы с ИИ (MCP)
- Программы с ИИ на этом же компьютере, например Claude Code, могут управлять TORCH: CHAT > AI > MODEL > Other programs on this computer (MCP). Сначала выключено, только на этом компьютере и только с ключом. Ключ можно заменить в любой момент.

### Совместимость
- В одной сессии могут быть 0.35 и 0.36. Проекты 0.30 и новее открываются.
