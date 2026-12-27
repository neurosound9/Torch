#include "Keymap.h"

#if JUCE_WINDOWS
 #include <windows.h>
#endif

using namespace juce;

namespace keys
{
constexpr int kept = ModifierKeys::shiftModifier | ModifierKeys::ctrlModifier | ModifierKeys::altModifier | ModifierKeys::commandModifier;

/** The C library only knows how in the language that is set. */
static int lowerCase (int c)
{
    if ((c >= 0x410 && c <= 0x42f) || (c >= 0xc0 && c <= 0xde))     return c + 0x20;
    if (c >= 0x400 && c <= 0x40f)                                   return c + 0x50;
    return c == 0x490 ? 0x491 : c;
}

static int inPlace (int scan)
{
    switch (scan)
    {
        case 0x0c: return '-';      case 0x0d: return '=';
        case 0x1a: return '[';      case 0x1b: return ']';
        case 0x27: return ';';      case 0x28: return '\'';     case 0x29: return '`';
        case 0x2b: return '\\';
        case 0x33: return ',';      case 0x34: return '.';      case 0x35: return '/';
        default:   return 0;
    }
}

KeyPress onAmerican (const KeyPress& k, int scan, bool extended)
{
    auto code = k.getKeyCode();
    const auto mods = ModifierKeys (k.getModifiers().getRawFlags() & kept);
    if (code == KeyPress::returnKey && extended)
        return KeyPress (padEnter, mods, 0);
    if (scan == 0x53 && (code == '.' || code == ','))
        return KeyPress (KeyPress::numberPadDecimalPoint, mods, 0);

    if (code > 0x7f && code < 0x3000)
    {
        static const auto places = []
        {
            std::map<juce_wchar, int> m;
            const auto pair = [&] (const char* theirs, const char* ours)
            {
                for (auto t = CharPointer_UTF8 (theirs); ! t.isEmpty(); ++ours)
                    m[t.getAndAdvance()] = *ours;
            };
            pair ("\xd0\xb9\xd1\x86\xd1\x83\xd0\xba\xd0\xb5\xd0\xbd\xd0\xb3\xd1\x88\xd1\x89\xd0\xb7\xd1\x85\xd1\x8a", "QWERTYUIOP[]");                    // йцукенгшщзхъ
            pair ("\xd1\x84\xd1\x8b\xd0\xb2\xd0\xb0\xd0\xbf\xd1\x80\xd0\xbe\xd0\xbb\xd0\xb4\xd0\xb6\xd1\x8d", "ASDFGHJKL;'");                             // фывапролджэ
            pair ("\xd1\x8f\xd1\x87\xd1\x81\xd0\xbc\xd0\xb8\xd1\x82\xd1\x8c\xd0\xb1\xd1\x8e\xd1\x91", "ZXCVBNM,.`");                                      // ячсмитьбюё
            pair ("\xd1\x96\xd1\x97\xd1\x94\xd2\x91", "S]'\\");                                                                                          // іїєґ
            pair ("\xc3\xbc\xc3\xb6\xc3\xa4\xc3\x9f\xc2\xb4", "[;'-=");                                                                                  // üöäß´
            return m;
        }();
        if (const auto it = places.find ((juce_wchar) lowerCase (code)); it != places.end())
            code = it->second;
        else if (const auto place = inPlace (scan))
            code = place;
    }
    else if (scan == 0x35 && code == '.')
        code = '/';                 // the full stop of a Cyrillic layout
    else if (mods.isShiftDown())
    {
        // some systems tell the sign that Shift makes
        const auto at = String ("+{}:\"<>?_|").indexOfChar ((juce_wchar) code);
        if (at >= 0)
            code = "=[];',./-\\"[at];
    }
    if (code >= 'a' && code <= 'z')
        code -= 'a' - 'A';
    return KeyPress (code, mods, 0);
}

#if JUCE_WINDOWS
static LPARAM lastKey = 0;
static HHOOK hook = nullptr;

static LRESULT CALLBACK see (int code, WPARAM removed, LPARAM l)
{
    if (code >= 0 && removed == PM_REMOVE)
        if (auto* m = reinterpret_cast<const MSG*> (l); m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN)
            lastKey = m->lParam;
    return CallNextHookEx (hook, code, removed, l);
}

Watch::Watch()      { if (hook == nullptr) hook = SetWindowsHookExW (WH_GETMESSAGE, see, nullptr, GetCurrentThreadId()); }
Watch::~Watch()     { if (hook != nullptr) UnhookWindowsHookEx (hook); hook = nullptr; lastKey = 0; }

KeyPress pressed (const KeyPress& k)    { return onAmerican (k, (int) ((lastKey >> 16) & 0xff), ((lastKey >> 24) & 1) != 0); }
#else
Watch::Watch() {}
Watch::~Watch() {}
KeyPress pressed (const KeyPress& k)    { return onAmerican (k); }
#endif

bool same (const KeyPress& a, const KeyPress& b)
{
    // not the library's upper case: on Windows it only looks at 16 bits, and then "Num ." is the letter N
    const auto code = [] (const KeyPress& k) { const auto c = k.getKeyCode(); return c >= 'a' && c <= 'z' ? c - 32 : c; };
    return a.isValid() && code (a) == code (b) && (a.getModifiers().getRawFlags() & kept) == (b.getModifiers().getRawFlags() & kept);
}

static const std::vector<std::pair<int, const char*>>& names()
{
    static const std::vector<std::pair<int, const char*>> all { { KeyPress::spaceKey, "Space" }, { KeyPress::returnKey, "Enter" }, { padEnter, "Num Enter" }, { KeyPress::escapeKey, "Esc" },
        { KeyPress::backspaceKey, "Backspace" }, { KeyPress::deleteKey, "Del" }, { KeyPress::insertKey, "Ins" }, { KeyPress::tabKey, "Tab" }, { KeyPress::leftKey, "Left" },
        { KeyPress::rightKey, "Right" }, { KeyPress::upKey, "Up" }, { KeyPress::downKey, "Down" }, { KeyPress::pageUpKey, "Page Up" }, { KeyPress::pageDownKey, "Page Down" },
        { KeyPress::homeKey, "Home" }, { KeyPress::endKey, "End" }, { KeyPress::numberPadMultiply, "Num *" }, { KeyPress::numberPadDivide, "Num /" }, { '+', "Num +" }, { KeyPress::numberPadAdd, "Num +" }, { KeyPress::numberPadSubtract, "Num -" },
        { KeyPress::numberPadDecimalPoint, "Num ." }, { KeyPress::F1Key, "F1" }, { KeyPress::F2Key, "F2" }, { KeyPress::F3Key, "F3" }, { KeyPress::F4Key, "F4" }, { KeyPress::F5Key, "F5" },
        { KeyPress::F6Key, "F6" }, { KeyPress::F7Key, "F7" }, { KeyPress::F8Key, "F8" }, { KeyPress::F9Key, "F9" }, { KeyPress::F10Key, "F10" }, { KeyPress::F11Key, "F11" }, { KeyPress::F12Key, "F12" } };
    return all;
}

KeyPress read (const String& name)
{
    auto s = name.trim();
    int mods = 0;
    for (bool more = true; more;)
    {
        more = false;
        for (auto& [word, flag] : std::initializer_list<std::pair<const char*, int>> { { "Ctrl+", ModifierKeys::commandModifier }, { "Alt+", ModifierKeys::altModifier }, { "Shift+", ModifierKeys::shiftModifier } })
            if (s.startsWith (word) && s.length() > String (word).length())
            {
                s = s.substring (String (word).length());
                mods |= flag;
                more = true;
            }
    }
    for (auto& [code, word] : names())
        if (s == word)
            return KeyPress (code, mods, 0);
    if (s.startsWith ("Num ") && s.length() == 5 && CharacterFunctions::isDigit (s[4]))
        return KeyPress (KeyPress::numberPad0 + (s[4] - '0'), mods, 0);
    jassert (s.length() == 1);
    return s.length() == 1 ? KeyPress ((int) s[0], mods, 0) : KeyPress();
}

std::vector<KeyPress> readAll (const String& text)
{
    std::vector<KeyPress> out;
    auto rest = text;
    while (rest.isNotEmpty())
    {
        out.push_back (read (rest.contains (" | ") ? rest.upToFirstOccurrenceOf (" | ", false, false) : rest));
        rest = rest.fromFirstOccurrenceOf (" | ", false, false);
    }
    return out;
}

String nameOf (const KeyPress& k)
{
    if (! k.isValid())
        return {};
    const auto code = k.getKeyCode();
    const auto m = k.getModifiers();
    String s;
   #if JUCE_MAC
    if (m.isCommandDown())  s << "Cmd+";
    if (m.isCtrlDown())     s << "Ctrl+";
    if (m.isAltDown())      s << "Option+";
   #else
    if (m.isCtrlDown())     s << "Ctrl+";
    if (m.isAltDown())      s << "Alt+";
   #endif
    if (m.isShiftDown())    s << "Shift+";

    for (auto& [c, name] : names())
        if (c == code)
            return s + name;
    if (code >= KeyPress::numberPad0 && code <= KeyPress::numberPad0 + 9)
        return s + "Num " + String (code - KeyPress::numberPad0);
    if (code > 0x20 && code < 0x7f)
        return s + String::charToString (CharacterFunctions::toUpperCase ((juce_wchar) code));
    const auto text = KeyPress (code).getTextDescription();
    return s + text.substring (0, 1).toUpperCase() + text.substring (1);
}
} // namespace keys

//==============================================================================
static bool has (const Keymap::Keys& all, const KeyPress& k)
{
    return std::any_of (all.begin(), all.end(), [&] (auto& other) { return keys::same (other, k); });
}

void Keymap::add (const String& command, Keys standard)
{
    jassert (! knows (command));
    order.push_back (command);
    standards[allSets.front().id][command] = std::move (standard);
}

void Keymap::addSet (const String& id, const String& name, Table table)
{
    for (auto& [command, all] : table)
        jassert (knows (command));
    allSets.push_back ({ id, name });
    standards[id] = std::move (table);
}

void Keymap::useSet (const String& id)
{
    if (id == current || std::none_of (allSets.begin(), allSets.end(), [&] (auto& s) { return s.id == id; }))
        return;
    current = id;
    told();
}

static const Keymap::Keys& in (const std::map<String, Keymap::Keys>& table, const String& command)
{
    static const Keymap::Keys none;
    const auto it = table.find (command);
    return it != table.end() ? it->second : none;
}

const Keymap::Table& Keymap::mine() const
{
    static const Table none;
    const auto it = changed.find (current);
    return it != changed.end() ? it->second : none;
}

const Keymap::Table& Keymap::theirs() const
{
    static const Table none;
    const auto it = standards.find (current);
    return it != standards.end() ? it->second : none;
}

bool Keymap::knows (const String& command) const            { return std::find (order.begin(), order.end(), command) != order.end(); }
Keymap::Keys Keymap::standardOf (const String& command) const
{
    const auto it = standards.find (allSets.front().id);
    return it != standards.end() ? in (it->second, command) : Keys();
}

const Keymap::Keys& Keymap::of (const String& command) const
{
    if (const auto it = mine().find (command); it != mine().end() && knows (command))
        return it->second;
    return in (theirs(), command);
}

String Keymap::find (const KeyPress& k) const
{
    for (auto& c : order)
        if (has (of (c), k))
            return c;
    return {};
}

void Keymap::set (const String& command, Keys keys)
{
    const auto& standard = in (theirs(), command);
    if (keys.size() == standard.size() && std::equal (keys.begin(), keys.end(), standard.begin(), [] (auto& a, auto& b) { return keys::same (a, b); }))
        changed[current].erase (command);
    else
        changed[current][command] = std::move (keys);
    told();
}

String Keymap::assign (const String& command, const KeyPress& key, const KeyPress& old)
{
    if (! knows (command) || ! key.isValid())
        return {};
    String before;
    for (auto& c : order)
        if (c != command && has (of (c), key))
        {
            before = c;
            remove (c, key);
        }
    auto mine = of (command);
    if (! has (mine, key))
    {
        const auto place = std::find_if (mine.begin(), mine.end(), [&] (auto& k) { return keys::same (k, old); });
        if (place != mine.end())    *place = key;
        else                        mine.push_back (key);
        set (command, std::move (mine));
    }
    return before;
}

void Keymap::remove (const String& command, const KeyPress& key)
{
    if (! knows (command))
        return;
    auto mine = of (command);
    mine.erase (std::remove_if (mine.begin(), mine.end(), [&] (auto& k) { return keys::same (k, key); }), mine.end());
    set (command, std::move (mine));
}

void Keymap::reset (const String& command)
{
    changed[current].erase (command);
    const auto mine = of (command);
    for (auto& c : order)
        if (c != command)
            for (auto& k : mine)
                if (has (of (c), k))
                    remove (c, k);
    told();
}

String Keymap::toText() const
{
    DynamicObject::Ptr sets = new DynamicObject(), whole = new DynamicObject();
    for (auto& [id, table] : changed)
    {
        if (table.empty())
            continue;
        DynamicObject::Ptr o = new DynamicObject();
        for (auto& [command, all] : table)
        {
            Array<var> list;
            for (auto& k : all)
                list.add (String (k.getModifiers().getRawFlags() & keys::kept) + ":" + String (k.getKeyCode()));
            o->setProperty (command, list);
        }
        sets->setProperty (id, o.get());
    }
    whole->setProperty ("set", current);
    whole->setProperty ("sets", sets.get());
    return JSON::toString (whole.get(), true);
}

/** What was changed in one set. Commands that have another name now are found by the one they had. */
Keymap::Table Keymap::read (const var& v)
{
    static const std::map<String, String> renamed { { "Group the selected tracks", "VCA Group from the selected tracks" }, { "Group", "VCA Group" }, { "Export AAF for Pro Tools...", "Export AAF..." },
                                                    { "New remote track, to play to the others live", "New remote track" }, { "Hits of the clip to the grid", "Quantise to the grid" },
                                                    { "Line in the middle while playing", "Follow the line while playing" } };
    Table out;
    if (auto* o = v.getDynamicObject())
        for (auto& p : o->getProperties())
            if (auto* list = p.value.getArray())
            {
                Keys all;
                for (auto& x : *list)
                {
                    const auto s = x.toString();
                    const KeyPress k (s.fromFirstOccurrenceOf (":", false, false).getIntValue(), ModifierKeys (s.upToFirstOccurrenceOf (":", false, false).getIntValue() & keys::kept), 0);
                    if (k.isValid())
                        all.push_back (k);
                }
                const auto now = renamed.find (p.name.toString());
                out[now != renamed.end() ? now->second : p.name.toString()] = std::move (all);
            }
    return out;
}

void Keymap::fromText (const String& text)
{
    changed.clear();
    current = allSets.front().id;
    const auto parsed = JSON::parse (text);
    auto* o = parsed.getDynamicObject();
    if (o == nullptr)
        return;
    if (! o->hasProperty ("sets"))
        changed[current] = read (parsed);           // from before there were several sets
    else if (auto* all = o->getProperty ("sets").getDynamicObject())
        for (auto& p : all->getProperties())
            changed[p.name.toString()] = read (p.value);

    // a new version may use a key itself that somebody has given to something else: theirs counts
    for (auto& s : allSets)
    {
        current = s.id;
        auto& given = changed[current];
        const auto theirChoice = given;
        for (auto& c : order)
            if (theirChoice.count (c) == 0)
            {
                auto left = of (c);
                const auto before = left.size();
                std::erase_if (left, [&] (auto& k)
                {
                    return std::any_of (theirChoice.begin(), theirChoice.end(), [&] (auto& other) { return knows (other.first) && has (other.second, k); });
                });
                if (left.size() != before)
                    given[c] = std::move (left);
            }
    }
    const auto wanted = o->getProperty ("set").toString();
    current = std::any_of (allSets.begin(), allSets.end(), [&] (auto& s) { return s.id == wanted; }) ? wanted : allSets.front().id;
}
