#include "KeyPiano.h"
#include "Keymap.h"

#if JUCE_WINDOWS
 #include <windows.h>
#elif JUCE_MAC
 #include <ApplicationServices/ApplicationServices.h>
#elif JUCE_LINUX
 #include <X11/Xlib.h>
 #undef KeyPress
 #include <dlfcn.h>
#endif

using KeysDown = std::array<bool, KeyPiano::numKeys>;

//                                                          A     W     S     E     D     F     T     G     Y     H     U     J     K     O     L     P     ;     Z     X     C     V
static constexpr const char* letters =                     "AWSEDFTGYHUJKOLP;ZXCV";
#if JUCE_MAC
static constexpr int places[KeyPiano::numKeys] {            0,    13,   1,    14,   2,    3,    17,   5,    16,   4,    32,   38,   40,   31,   37,   35,   41,   6,    7,    8,    9 };
#else
static constexpr int places[KeyPiano::numKeys] {            0x1e, 0x11, 0x1f, 0x12, 0x20, 0x21, 0x14, 0x22, 0x15, 0x23, 0x16, 0x24, 0x25, 0x18, 0x26, 0x19, 0x27, 0x2c, 0x2d, 0x2e, 0x2f };
#endif

/** Which of them are down, and whether a key like Ctrl is. */
static KeysDown keysDown (bool& modified)
{
    KeysDown down {};
    modified = false;
   #if JUCE_WINDOWS
    const auto isDown = [] (int key) { return (GetAsyncKeyState (key) & 0x8000) != 0; };
    for (int i = 0; i < KeyPiano::numKeys; ++i)
        down[(size_t) i] = isDown ((int) MapVirtualKeyW ((UINT) places[i], MAPVK_VSC_TO_VK));
    modified = isDown (VK_CONTROL) || isDown (VK_MENU) || isDown (VK_SHIFT) || isDown (VK_LWIN) || isDown (VK_RWIN);
   #elif JUCE_MAC
    const auto isDown = [] (int key) { return CGEventSourceKeyState (kCGEventSourceStateHIDSystemState, (CGKeyCode) key); };
    for (int i = 0; i < KeyPiano::numKeys; ++i)
        down[(size_t) i] = isDown (places[i]);
    for (int key : { 54, 55, 56, 58, 59, 60, 61, 62 })
        modified = modified || isDown (key);
   #elif JUCE_LINUX
    static void* const x11 = dlopen ("libX11.so.6", RTLD_LAZY);
    if (x11 == nullptr)
        return down;
    static const auto open = reinterpret_cast<decltype (&XOpenDisplay)> (dlsym (x11, "XOpenDisplay"));
    static const auto query = reinterpret_cast<decltype (&XQueryKeymap)> (dlsym (x11, "XQueryKeymap"));
    static auto* const display = open (nullptr);
    char bits[32] {};
    if (display == nullptr)
        return down;
    query (display, bits);
    const auto isDown = [&bits] (int key) { key += 8; return ((bits[key / 8] >> (key % 8)) & 1) != 0; };
    for (int i = 0; i < KeyPiano::numKeys; ++i)
        down[(size_t) i] = isDown (places[i]);
    for (int key : { 0x1d, 0x2a, 0x36, 0x38, 97, 100, 125, 126 })
        modified = modified || isDown (key);
   #endif
    return down;
}

KeyPiano::KeyPiano (std::function<void (const juce::MidiMessage&)> p, std::function<void (const juce::String&)> c)
    : juce::Thread ("Torch keyboard"), play (std::move (p)), changed (std::move (c))
{
    sounding.fill (-1);
}

KeyPiano::~KeyPiano()       { setOn (false); }

void KeyPiano::setOn (bool on)
{
    if (on == isThreadRunning())
        return;
    if (on)
    {
        timerCallback();
        startTimerHz (30);
        was.fill (true);            // what is down already is no note
        startThread (juce::Thread::Priority::high);
        return;
    }
    stopTimer();
    stopThread (1000);
    end();
}

void KeyPiano::end()
{
    for (auto& s : sounding)
        if (s >= 0)
            play (juce::MidiMessage::noteOff (1, std::exchange (s, -1)));
}

void KeyPiano::run()
{
    while (! threadShouldExit())
    {
        bool modified = false;
        const auto down = keysDown (modified);
        look (down, mayPlay && ! modified);
        wait (4);
    }
}

/** Not while something is typed, and not while another program is in front. A plugin has the keyboard for itself without telling. */
void KeyPiano::timerCallback()
{
    auto* focus = juce::Component::getCurrentlyFocusedComponent();
    mayPlay = juce::Process::isForegroundProcess() && dynamic_cast<juce::TextInputTarget*> (focus) == nullptr
              && (focus != nullptr || (pluginInFront && pluginInFront()));
    if (told.exchange (false))
        changed ("COMPUTER KEYBOARD: C" + juce::String (octave.load()) + ", VELOCITY " + juce::String (velocity.load()));
}

void KeyPiano::look (const KeysDown& down, bool allowed)
{
    for (size_t i = 0; i < numKeys; ++i)
    {
        if (std::exchange (was[i], down[i]) == down[i])
            continue;
        if (i < numNotes)
        {
            if (sounding[i] >= 0)
                play (juce::MidiMessage::noteOff (1, std::exchange (sounding[i], -1)));
            if (const auto pitch = (octave + 1) * 12 + (int) i; down[i] && allowed && pitch < 128)
                play (juce::MidiMessage::noteOn (1, sounding[i] = pitch, (juce::uint8) velocity.load()));
        }
        else if (down[i] && allowed)
        {
            if (i < numNotes + 2)   octave = juce::jlimit (-1, 9, octave + (i == numNotes ? -1 : 1));
            else                    velocity = i == numNotes + 2 ? juce::jmax (1, velocity - 20) : juce::jmin (127, velocity == 1 ? 20 : velocity + 20);
            told = true;
        }
    }
}

bool KeyPiano::takes (const juce::KeyPress& k) const
{
    const auto key = keys::pressed (k);
    const auto code = key.getKeyCode();
    return isOn() && ! key.getModifiers().isAnyModifierKeyDown() && code > 0 && code < 128
        && juce::String (letters).containsChar (juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) code));
}
