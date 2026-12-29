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

bool writeMidiFile (const Document& d, const std::vector<String>& clips, bool fromStart, const juce::File& to)
{
    constexpr int ticks = 960;
    std::map<String, std::vector<const Entity*>> byTrack;
    std::vector<String> order;
    double from = 1.0e12;
    for (auto& id : clips)
        if (auto* c = d.find (id); c != nullptr && c->type == "midi")
        {
            auto* holder = d.find (c->parent());
            const auto track = holder != nullptr && holder->type == "playlist" ? holder->parent() : c->parent();
            if (byTrack.count (track) == 0)
                order.push_back (track);
            byTrack[track].push_back (c);
            from = juce::jmin (from, c->num ("start"));
        }
    if (byTrack.empty())
        return false;
    if (fromStart)
        from = 0;
    const auto at = [from] (juce::MidiMessage m, double beat) { m.setTimeStamp (juce::jmax (0.0, std::round ((beat - from) * ticks))); return m; };

    juce::MidiFile file;
    file.setTicksPerQuarterNote (ticks);
    juce::MidiMessageSequence master;
    const auto& tempo = d.tempo();
    master.addEvent (juce::MidiMessage::timeSignatureMetaEvent (juce::jmax (1, (int) d.project().num ("sigNum")), juce::jmax (1, (int) d.project().num ("sigDen"))));
    master.addEvent (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (6.0e7 / tempo.bpmAt (from))));
    for (auto& s : tempo.steps())
        if (s.beat > from)
            master.addEvent (at (juce::MidiMessage::tempoMetaEvent (juce::roundToInt (6.0e7 / s.bpm)), s.beat));
    file.addTrack (master);

    for (auto& id : order)
    {
        auto* track = d.find (id);
        juce::MidiMessageSequence out;
        if (track != nullptr)
            out.addEvent (juce::MidiMessage::textMetaEvent (3, track->str ("name")));
        for (auto* c : byTrack[id])
        {
            const auto start = c->num ("start"), length = c->num ("length");
            for (auto* e : d.childrenOfType (c->id, "cc"))
                if (e->num ("start") < length)
                    out.addEvent (at (midi::messageOf (e->str ("key"), e->num ("value"), 1), start + e->num ("start")));
            for (auto* n : d.childrenOfType (c->id, "note"))
                if (n->num ("start") < length)
                {
                    const auto pitch = juce::jlimit (0, 127, (int) n->num ("pitch"));
                    const auto begin = at (juce::MidiMessage::noteOn (1, pitch, (juce::uint8) juce::jlimit (1, 127, juce::roundToInt (n->num ("velocity")))), start + n->num ("start"));
                    auto end = at (juce::MidiMessage::noteOff (1, pitch), start + juce::jmin (length, n->num ("start") + n->num ("length")));
                    end.setTimeStamp (juce::jmax (end.getTimeStamp(), begin.getTimeStamp() + 1));
                    out.addEvent (begin);
                    out.addEvent (end);
                }
        }
        out.sort();
        file.addTrack (out);
    }
    juce::TemporaryFile temporary (to);
    {
        juce::FileOutputStream stream (temporary.getFile());
        if (! stream.openedOk() || ! file.writeTo (stream, 1))
            return false;
    }
    return temporary.overwriteTargetFileWithTemporary();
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
