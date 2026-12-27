#include "LiveKeys.h"

namespace nd::playing
{
using juce::MidiMessage;
using juce::String;

static constexpr int wheel = 128, pressure = 129, middle = 8192;
static int keyOf (int channel, int number)      { return channel * 256 + number; }

/** Those that spring back or are let go. The others stay where they are put, and are sent once. */
static bool isHeldControl (int number)          { return number == 1 || number == 2 || (number >= 64 && number <= 69) || number >= wheel; }
static int restOf (int number)                  { return number == wheel ? middle : 0; }

static MidiMessage controlMessage (int key, int value)
{
    const int channel = key / 256, number = key % 256;
    return number == wheel ? MidiMessage::pitchWheel (channel, value)
         : number == pressure ? MidiMessage::channelPressureChange (channel, value) : MidiMessage::controllerEvent (channel, number, value);
}

std::vector<MidiMessage> Held::follow (const MidiMessage& m)
{
    const int channel = m.getChannel();
    if (channel == 0 || m.getRawDataSize() > 3 || m.isProgramChange())
        return {};
    const auto put = [&] (int number, int value)
    {
        if (! isHeldControl (number))
            return;
        if (value == restOf (number))   controls.erase (keyOf (channel, number));
        else                            controls[keyOf (channel, number)] = value;
    };
    std::vector<MidiMessage> out;
    if (m.isNoteOn())
    {
        // the same key again: some instruments would count two and wait for two ends
        if (notes.count (keyOf (channel, m.getNoteNumber())) != 0)
            out.push_back (MidiMessage::noteOff (channel, m.getNoteNumber()));
        notes[keyOf (channel, m.getNoteNumber())] = m.getVelocity();
    }
    else if (m.isNoteOff())
        notes.erase (keyOf (channel, m.getNoteNumber()));
    else if (m.isAllNotesOff() || m.isAllSoundOff() || m.isResetAllControllers())
    {
        Held then (*this);
        if (m.isResetAllControllers())
            std::erase_if (then.controls, [&] (auto& c) { return c.first / 256 == channel; });
        else
            std::erase_if (then.notes, [&] (auto& n) { return n.first / 256 == channel; });
        out = leadingTo (then);
        *this = then;
        return out;
    }
    else if (m.isPitchWheel())          put (wheel, m.getPitchWheelValue());
    else if (m.isChannelPressure())     put (pressure, m.getChannelPressureValue());
    else if (m.isController())
    {
        if (m.getControllerNumber() >= 120)
            return {};
        put (m.getControllerNumber(), m.getControllerValue());
    }
    out.push_back (m);
    return out;
}

std::vector<MidiMessage> Held::leadingTo (const Held& there) const
{
    std::vector<MidiMessage> out;
    for (auto& [key, velocity] : notes)
        if (there.notes.count (key) == 0)
            out.push_back (MidiMessage::noteOff (key / 256, key % 256));
    for (auto& [key, value] : controls)
        if (there.controls.count (key) == 0)
            out.push_back (controlMessage (key, restOf (key % 256)));
    for (auto& [key, value] : there.controls)
        if (const auto mine = controls.find (key); mine == controls.end() || mine->second != value)
            out.push_back (controlMessage (key, value));
    for (auto& [key, velocity] : there.notes)
        if (notes.count (key) == 0)
            out.push_back (MidiMessage::noteOn (key / 256, key % 256, velocity));
    return out;
}

//==============================================================================
static String toText (const std::vector<MidiMessage>& all)
{
    String s;
    for (auto& m : all)
        s << String::toHexString (m.getRawData(), m.getRawDataSize(), 0) << ' ';
    return s.trimEnd();
}

/** It comes from outside: anything else than a message for a channel is left out. */
static std::vector<MidiMessage> fromText (const String& s)
{
    std::vector<MidiMessage> out;
    for (auto& word : juce::StringArray::fromTokens (s, " ", {}))
    {
        juce::MemoryBlock data;
        data.loadFromHexString (word);
        const auto* bytes = static_cast<const juce::uint8*> (data.getData());
        if (data.getSize() < 2 || data.getSize() > 3 || bytes[0] < 0x80 || bytes[0] >= 0xf0 || (int) data.getSize() != MidiMessage::getMessageLengthFromFirstByte (bytes[0]))
            continue;
        if (bytes[1] < 0x80 && (data.getSize() < 3 || bytes[2] < 0x80) && out.size() < 4096)
            out.push_back (MidiMessage (bytes, (int) data.getSize()));
    }
    return out;
}

void Sender::feed (const MidiMessage& m)
{
    for (auto& f : held.follow (m))
        fresh.push_back (f);
}

String Sender::take (double now)
{
    if (! fresh.empty())
        changed = now;
    // also some times after the last key was let go
    const auto wait = ! held.isEmpty() || now - changed < again * 5 ? again : sign;
    if (fresh.empty() && now - sent < wait)
        return {};
    sent = now;
    const auto text = String (++number) + "|" + toText (fresh) + "|" + toText (Held().leadingTo (held));
    fresh.clear();
    return text;
}

std::vector<MidiMessage> Receiver::receive (const String& text, double now)
{
    const auto parts = juce::StringArray::fromTokens (text, "|", {});
    if (parts.size() != 3 || parts[0].getLargeIntValue() <= number)
        return {};
    number = parts[0].getLargeIntValue();
    heard = now;
    std::vector<MidiMessage> out;
    for (auto& m : fromText (parts[1]))
        for (auto& f : held.follow (m))
            out.push_back (f);
    Held there;
    for (auto& m : fromText (parts[2]))
        there.follow (m);
    for (auto& m : held.leadingTo (there))
        out.push_back (m);
    held = there;
    return out;
}

std::vector<MidiMessage> Receiver::check (double now)
{
    return now - heard > patience ? end() : std::vector<MidiMessage>();
}

std::vector<MidiMessage> Receiver::end()
{
    return std::exchange (held, {}).leadingTo ({});
}
} // namespace nd::playing
