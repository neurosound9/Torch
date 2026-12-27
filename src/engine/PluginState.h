#pragma once
#include <juce_core/juce_core.h>

namespace nd
{
/** Text for everything a plugin saves apart from its knobs. Two states with the same text differ
    in knobs only, and those are shared one by one, so that two people can turn different knobs
    of one plugin at the same time. */
juce::String stateWithoutKnobs (const juce::MemoryBlock& hostState, bool* isReadable = nullptr);

/** What a plugin's setStateInformation takes, from the two blocks that a VST3 saves in any host. */
juce::MemoryBlock vst3State (const juce::MemoryBlock& component, const juce::MemoryBlock& controller);
} // namespace nd
