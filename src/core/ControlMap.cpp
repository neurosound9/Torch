#include "ControlMap.h"
#include <algorithm>
#include <cmath>

namespace nd
{
namespace
{
constexpr double nearEnough = 0.025;        // three steps of a controller
constexpr size_t most = 1000;
}

String ControlMap::Source::name() const
{
    return (note ? "KEY " + juce::MidiMessage::getMidiNoteName (number, true, true, 3) : "CC " + String (number))
         + (channel != 1 ? " CH " + String (channel) : String());
}

bool ControlMap::isButton (const Target& t)
{
    return t.parent.isEmpty() || t.key == "mute" || t.key == "solo" || t.key == "phase" || t.key == "arm";
}

std::optional<ControlMap::Source> ControlMap::sourceOf (const juce::MidiMessage& m)
{
    if (m.isController() && m.getControllerNumber() < 120)      return Source { false, m.getChannel(), m.getControllerNumber() };
    if (m.isNoteOn())                                           return Source { true, m.getChannel(), m.getNoteNumber() };
    return {};
}

void ControlMap::set (const Target& t, const Source& s)
{
    remove (t);
    if (all.size() >= most)
        all.erase (all.begin());                // of a project long gone
    all.push_back ({ t, s });
}

void ControlMap::remove (const Target& t)       { all.erase (std::remove_if (all.begin(), all.end(), [&] (auto& e) { return e.target == t; }), all.end()); }

const ControlMap::Source* ControlMap::find (const Target& t) const
{
    const auto i = std::find_if (all.begin(), all.end(), [&] (auto& e) { return e.target == t; });
    return i != all.end() ? &i->source : nullptr;
}

std::vector<ControlMap::Move> ControlMap::feed (const juce::MidiMessage& m, const std::function<double (const Target&)>& now)
{
    std::vector<Move> out;
    const auto source = sourceOf (m);
    if (! source)
        return out;
    const auto value = m.isNoteOn() ? m.getFloatVelocity() : m.getControllerValue() / 127.0;

    for (auto& e : all)
    {
        if (! (e.source == *source))
            continue;
        if (isButton (e.target))
        {
            // a button of a controller sends 127 when pressed and 0 when released
            if (source->note || (value >= 0.5 && e.last < 0.5))
                out.push_back ({ e.target, 1 });
            e.last = source->note ? -1 : value;
            continue;
        }
        const auto at = now (e.target);
        if (at < 0)
            continue;               // not in this project
        // somebody moved it in the meantime, by mouse or from another computer
        if (e.holds && std::abs (at - e.sent) > nearEnough)
            e.holds = false;
        if (! e.holds)
            e.holds = std::abs (value - at) <= nearEnough || (e.last >= 0 && (e.last - at) * (value - at) <= 0);
        e.last = value;
        if (e.holds)
            e.sent = value;
        out.push_back ({ e.target, value, ! e.holds });
    }
    return out;
}

var ControlMap::toVar() const
{
    juce::Array<var> list;
    for (auto& e : all)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("of", e.target.parent);
        o->setProperty ("key", e.target.key);
        o->setProperty ("note", e.source.note);
        o->setProperty ("channel", e.source.channel);
        o->setProperty ("number", e.source.number);
        list.add (o);
    }
    return list;
}

ControlMap ControlMap::fromVar (const var& v)
{
    ControlMap m;
    if (auto* list = v.getArray())
        for (auto& e : *list)
            if (e["key"].toString().isNotEmpty() && m.all.size() < most)
                m.all.push_back ({ { e["of"].toString(), e["key"].toString() },
                                   { (bool) e["note"], juce::jlimit (1, 16, (int) e["channel"]), juce::jlimit (0, 127, (int) e["number"]) } });
    return m;
}
} // namespace nd
