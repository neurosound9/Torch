#include "MidiImport.h"
#include "Midi.h"

namespace nd
{
bool isMidiFile (const juce::File& f)       { return f.hasFileExtension ("mid;midi"); }

std::vector<MidiPart> readMidiFile (const juce::File& f, double bpm)
{
    juce::MidiFile file;
    juce::FileInputStream in (f);
    if (! in.openedOk() || ! file.readFrom (in))
        return {};
    const auto format = file.getTimeFormat();
    if (format == 0)
        return {};
    if (format < 0)
        file.convertTimestampTicksToSeconds();
    const auto toBeats = format > 0 ? 1.0 / format : bpm / 60;

    std::vector<MidiPart> out;
    for (int t = 0; t < file.getNumTracks(); ++t)
    {
        juce::MidiMessageSequence all (*file.getTrack (t));
        all.updateMatchedPairs();
        String name;
        std::map<int, MidiPart> channels;
        for (auto* e : all)
        {
            const auto& m = e->message;
            if (m.isTrackNameEvent() && name.isEmpty())
                name = m.getTextFromTextMetaEvent().trim();
            const auto at = m.getTimeStamp() * toBeats;
            if (m.isNoteOn())
            {
                const auto end = e->noteOffObject != nullptr ? e->noteOffObject->message.getTimeStamp() * toBeats : at + 0.25;
                auto& part = channels[m.getChannel()];
                part.notes.push_back ({ m.getNoteNumber(), m.getVelocity(), at, juce::jmax (0.015625, end - at) });
                part.length = juce::jmax (part.length, end);
            }
            else if (const auto c = midi::controlOf (m, at))
                channels[m.getChannel()].controls.push_back (*c);
        }
        if (name.isEmpty())
            name = f.getFileNameWithoutExtension();
        std::erase_if (channels, [] (auto& c) { return c.second.notes.empty(); });
        for (auto& [channel, part] : channels)
        {
            part.name = channels.size() > 1 ? name + " " + String (channel) : name;
            out.push_back (std::move (part));
        }
    }
    return out;
}

Changes edits::addMidiParts (const Document& d, const std::vector<MidiPart>& parts, const String& trackId, double beat, std::set<String>* added)
{
    Changes out;
    auto scratch = d;
    const auto also = [&] (Changes c)
    {
        scratch.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    auto* given = d.find (trackId);
    for (size_t i = 0; i < parts.size(); ++i)
    {
        auto& p = parts[i];
        auto track = trackId;
        if (i > 0 || given == nullptr || given->str ("kind") != "midi")
            also (addTrack (scratch, "midi", p.name, &track));
        const auto clip = newId();
        const auto bar = barLength (d);
        Changes c { Change::add (clip, "midi", { { "parent", track }, { "name", p.name }, { "start", juce::jmax (0.0, beat) },
                                                 { "length", juce::jmax (bar, std::ceil (p.length / bar - 1.0e-6) * bar) } }) };
        for (auto& n : p.notes)
            c.push_back (addNote (clip, n));
        for (auto& control : p.controls)
            c.push_back (addControl (clip, control));
        also (std::move (c));
        if (added != nullptr)
            added->insert (clip);
    }
    return out;
}
} // namespace nd
