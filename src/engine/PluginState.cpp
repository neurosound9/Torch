#include "PluginState.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
namespace
{
void removeKnobs (juce::XmlElement& e)
{
    for (auto* child = e.getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();
        if (child->hasTagName ("PARAM") && child->hasAttribute ("id") && child->hasAttribute ("value"))
            e.removeChildElement (child, true);
        else
            removeKnobs (*child);
        child = next;
    }
}

juce::String digest (const void* data, size_t size)     { return juce::SHA256 (data, size).toHexString(); }
}

juce::String stateWithoutKnobs (const juce::MemoryBlock& hostState, bool* isReadable)
{
    if (isReadable != nullptr)
        *isReadable = false;
    // The host wraps a VST3's state in XML, and the state of many JUCE plugins, the Neuro ones too, is XML again,
    // with <PARAM id="" value=""/> for every knob.
    const auto outer = juce::AudioProcessor::getXmlFromBinary (hostState.getData(), (int) hostState.getSize());
    if (outer != nullptr)
        if (auto* component = outer->getChildByName ("IComponent"))
        {
            juce::MemoryBlock inside;
            inside.fromBase64Encoding (component->getAllSubText().trim());
            if (const auto state = juce::AudioProcessor::getXmlFromBinary (inside.getData(), (int) inside.getSize()))
            {
                if (isReadable != nullptr)
                    *isReadable = true;
                removeKnobs (*state);
                const auto text = state->toString (juce::XmlElement::TextFormat().singleLine());
                return digest (text.toRawUTF8(), text.getNumBytesAsUTF8());
            }
        }
    return digest (hostState.getData(), hostState.getSize());
}

juce::MemoryBlock vst3State (const juce::MemoryBlock& component, const juce::MemoryBlock& controller)
{
    juce::XmlElement state ("VST3PluginState");
    state.createNewChildElement ("IComponent")->addTextElement (component.toBase64Encoding());
    if (! controller.isEmpty())
        state.createNewChildElement ("IEditController")->addTextElement (controller.toBase64Encoding());
    juce::MemoryBlock out;
    juce::AudioProcessor::copyXmlToBinary (state, out);
    return out;
}
} // namespace nd
