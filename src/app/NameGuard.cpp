#include "NameGuard.h"
#include <juce_cryptography/juce_cryptography.h>
#include <juce_gui_basics/juce_gui_basics.h>

using namespace juce;

namespace
{
constexpr const char* proof = "3ae57cf56ce6b30810a5fad9cf7e4536ac4183e1c8a5af98f6f979792b150812";
constexpr int rounds = 50000;

String hashOf (const String& s)     { return SHA256 (s.toUTF8()).toHexString(); }

/** Something of its own for every computer, so that a copied settings file does not open the name elsewhere. */
String markOfThisComputer()         { return hashOf (String (proof) + SystemStats::getUniqueDeviceID()); }
}

bool nameGuard::isTaken (const String& name)
{
    String plain;
    const auto lower = name.toLowerCase();
    for (auto p = lower.getCharPointer(); ! p.isEmpty();)
    {
        auto c = p.getAndAdvance();
        if (c == 0x435 || c == 0x451)   c = 'e';        // Cyrillic
        if (c == 0x43e || c == '0')     c = 'o';
        if (c == 0x455 || c == '5')     c = 's';
        if (CharacterFunctions::isLetterOrDigit (c))
            plain << String::charToString (c);
    }
    return plain == "neurosound";
}

bool nameGuard::isRight (const String& password)
{
    auto s = "torch:neurosound:" + password.trim();
    for (int i = 0; i < rounds; ++i)
        s = hashOf (s);
    return s == proof;
}

bool nameGuard::isKnownHere (PropertiesFile& p)     { return p.getValue ("nameKey") == markOfThisComputer(); }

void nameGuard::remember (PropertiesFile& p)
{
    p.setValue ("nameKey", markOfThisComputer());
    p.saveIfNeeded();
}

void nameGuard::check (PropertiesFile& settings, const String& name, std::function<void()> goOn, std::function<void()> cancelled)
{
    if (! isTaken (name) || isKnownHere (settings))
        return goOn();

    static bool wrong = false;
    auto* w = new AlertWindow ("This name has a password", std::exchange (wrong, false) ? "That was not it. Try again, or take another name" : "TORCH asks for it once on every computer", MessageBoxIconType::NoIcon);
    w->addTextEditor ("password", {}, {}, true);
    w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    w->enterModalState (true, ModalCallbackFunction::create ([w, &settings, name, goOn, cancelled] (int result)
    {
        if (result != 1)
        {
            if (cancelled)
                cancelled();
        }
        else if (isRight (w->getTextEditorContents ("password")))
        {
            remember (settings);
            goOn();
        }
        else
        {
            wrong = true;
            check (settings, name, goOn, cancelled);
        }
    }), true);
    // the system gives a new window the keyboard a little later, so ask again then
    for (const int wait : { 0, 120, 400 })
        Timer::callAfterDelay (wait, [safe = Component::SafePointer<AlertWindow> (w)]
        {
            if (auto* e = safe != nullptr ? safe->getTextEditor ("password") : nullptr; e != nullptr && ! e->hasKeyboardFocus (true))
            {
                safe->toFront (true);
                e->grabKeyboardFocus();
            }
        });
}
