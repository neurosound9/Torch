#include "SteadyDevice.h"

namespace nd
{
using juce::String;

SteadyDevice::Names SteadyDevice::namesIn (const juce::XmlElement& x)
{
    const auto both = x.getStringAttribute ("audioDeviceName");
    return { x.getStringAttribute ("deviceType"), both.isNotEmpty() ? both : x.getStringAttribute ("audioInputDeviceName"),
             both.isNotEmpty() ? both : x.getStringAttribute ("audioOutputDeviceName") };
}

String SteadyDevice::told() const
{
    const auto x = manager.createStateXml();
    return x != nullptr ? x->toString() : String();
}

String SteadyDevice::open (const juce::XmlElement* saved)
{
    right = false;
    isOpen = true;
    away = {};
    stalled = 0;
    String error;
    if (saved != nullptr && saved->hasTagName ("DEVICESETUP") && namesIn (*saved) != Names())
    {
        byUser = true;
        settings = std::make_unique<juce::XmlElement> (*saved);
        wanted = namesIn (*settings);
        error = manager.initialise (numIn, numOut, settings.get(), false);
    }
    else
    {
        byUser = false;
        error = manager.initialise (numIn, numOut, nullptr, true);
        const auto now = manager.getAudioDeviceSetup();
        wanted = { manager.getCurrentAudioDeviceType(), now.inputDeviceName, now.outputDeviceName };
        settings = std::make_unique<juce::XmlElement> ("DEVICESETUP");
        settings->setAttribute ("deviceType", wanted.type);
        settings->setAttribute ("audioInputDeviceName", wanted.in);
        settings->setAttribute ("audioOutputDeviceName", wanted.out);
    }
    applied = told();
    check (false);
    return missing().isEmpty() ? String() : error;
}

void SteadyDevice::close()
{
    isOpen = false;
    right = false;
    manager.closeAudioDevice();
}

bool SteadyDevice::isHere (const String& name, bool input) const
{
    if (name.isEmpty())
        return true;
    for (auto* t : manager.getAvailableDeviceTypes())
        if (t->getTypeName() == wanted.type)
            for (auto& n : t->getDeviceNames (input))
                if (n.trim().equalsIgnoreCase (name.trim()))
                    return true;
    return false;
}

String SteadyDevice::apply (const Names& n)
{
    if (n.in.isEmpty() && n.out.isEmpty())
    {
        manager.closeAudioDevice();
        return {};
    }
    auto x = *settings;
    x.removeAttribute ("audioDeviceName");
    x.setAttribute ("deviceType", n.type);
    x.setAttribute ("audioInputDeviceName", n.in);
    x.setAttribute ("audioOutputDeviceName", n.out);
    const auto error = manager.initialise (numIn, numOut, &x, false);
    applied = told();
    return error;
}

void SteadyDevice::check (bool look)
{
    if (! isOpen)
        return;

    // somebody has chosen something else in the settings
    if (const auto now = told(); now != applied)
    {
        applied = now;
        if (auto x = manager.createStateXml())
        {
            auto names = namesIn (*x);
            if (names.type == wanted.type)
            {
                // what is not there cannot have been taken away on purpose
                if (names.in.isEmpty() && away.in.isNotEmpty())     names.in = wanted.in;
                if (names.out.isEmpty() && away.out.isNotEmpty())   names.out = wanted.out;
            }
            byUser = byUser || names != wanted;
            wanted = names;
            settings = std::move (x);
        }
    }

    if (look && (away.in.isNotEmpty() || away.out.isNotEmpty()))
        for (auto* t : manager.getAvailableDeviceTypes())
            if (t->getTypeName() == wanted.type)
                t->scanForDevices();

    const Names possible { wanted.type, isHere (wanted.in, true) ? wanted.in : String(), isHere (wanted.out, false) ? wanted.out : String() };
    const auto runs = [&]
    {
        auto* device = manager.getCurrentAudioDevice();
        const auto now = manager.getAudioDeviceSetup();
        return device != nullptr && device->isOpen() && Names { manager.getCurrentAudioDeviceType(), now.inputDeviceName, now.outputDeviceName } == possible;
    };
    auto good = runs();
    if (good && ! manager.getCurrentAudioDevice()->isPlaying())
    {
        // it may be starting again by itself
        if (look && ++stalled > 2)
        {
            manager.closeAudioDevice();
            good = false;
        }
    }
    else
        stalled = 0;
    const bool nothingLeft = possible.in.isEmpty() && possible.out.isEmpty();
    // one that is there but cannot be opened is tried again now and then only
    if (! good && (look || nothingLeft || Names { {}, away.in, away.out } != Names { {}, wanted.in, wanted.out }))
    {
        apply (possible);
        good = ! nothingLeft && runs();
    }
    away = { {}, possible.in != wanted.in || ! good ? wanted.in : String(), possible.out != wanted.out || ! good ? wanted.out : String() };
    right = good;
}

juce::StringArray SteadyDevice::missing() const
{
    juce::StringArray out;
    if (isOpen)
        for (auto& n : { away.out, away.in })
            if (n.isNotEmpty())
                out.addIfNotAlreadyThere (n);
    return out;
}

std::unique_ptr<juce::XmlElement> SteadyDevice::chosen() const
{
    if (! byUser || settings == nullptr)
        return {};
    auto x = std::make_unique<juce::XmlElement> (*settings);
    x->removeAttribute ("audioDeviceName");
    x->setAttribute ("deviceType", wanted.type);
    x->setAttribute ("audioInputDeviceName", wanted.in);
    x->setAttribute ("audioOutputDeviceName", wanted.out);
    return x;
}
} // namespace nd
