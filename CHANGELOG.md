# What is new

[Русский](#что-нового-в-0361)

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
