#pragma once
#include <juce_data_structures/juce_data_structures.h>
#include <functional>

/** One name belongs to somebody, and only opens with a password. This keeps colleagues from taking it for a joke, no more:
    a password this short can be found out by anybody who really wants to. */
namespace nameGuard
{
/** Also in capitals, with spaces, or with letters that only look the same. */
bool isTaken (const juce::String& name);
bool isRight (const juce::String& password);

/** Whether this computer has been told the password. */
bool isKnownHere (juce::PropertiesFile&);
void remember (juce::PropertiesFile&);

/** Goes on at once if the name is free or the password known here, and otherwise once it has been entered. */
void check (juce::PropertiesFile&, const juce::String& name, std::function<void()> goOn, std::function<void()> cancelled = {});
}
