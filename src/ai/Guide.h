#pragma once
#include <juce_core/juce_core.h>

namespace nd::ai
{
/** Where things are in the program, for what is not in a menu: "what: where". */
const juce::StringArray& guide();

/** The lines of a list that fit the words best, the best first. Empty if none does. */
juce::StringArray fitting (const juce::StringArray& lines, const juce::String& words, int most);
} // namespace nd::ai
