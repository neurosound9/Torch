#include "Pads.h"
#include "Edits.h"
#include "Effects.h"
#include "Routing.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd::pads
{
const Entity* rackOf (const Document& d, const String& trackId)
{
    auto* t = d.find (trackId);
    if (t == nullptr || ! routing::playsNotes (*t) || t->num ("pad") < 0)
        return nullptr;
    auto* f = d.find (routing::folderOf (d, trackId));
    return f != nullptr && routing::isRack (*f) ? f : nullptr;
}

bool isPad (const Document& d, const String& trackId)       { return rackOf (d, trackId) != nullptr; }
int noteOf (const Entity& pad)                              { return juce::roundToInt (pad.num ("pad")); }

std::vector<const Entity*> all (const Document& d, const String& rackId)
{
    std::vector<const Entity*> out;
    if (auto* r = d.find (rackId); r == nullptr || ! routing::isRack (*r))
        return out;
    for (auto* t : d.tracks())
        if (t->str ("folder") == rackId && isPad (d, t->id))
            out.push_back (t);
    std::stable_sort (out.begin(), out.end(), [] (auto* a, auto* b) { return noteOf (*a) < noteOf (*b); });
    return out;
}

std::map<int, const Entity*> of (const Document& d, const String& rackId)
{
    std::map<int, const Entity*> out;
    for (auto* p : all (d, rackId))
        out.emplace (noteOf (*p), p);
    return out;
}

String nameOfNote (int note)        { return juce::MidiMessage::getMidiNoteName (note, true, true, 4); }

String nameAt (const Document& d, const String& rackId, int note)
{
    const auto there = of (d, rackId);
    const auto i = there.find (note);
    return i != there.end() ? i->second->str ("name") : String();
}

int freeNote (const Document& d, const String& rackId, int from)
{
    const auto there = of (d, rackId);
    for (int n = juce::jmax (0, from); n < 128; ++n)
        if (there.count (n) == 0)
            return n;
    return -1;
}

const Entity* instrumentOf (const Document& d, const String& padId)
{
    for (auto* i : d.insertsOf (padId))
        if (isInstrument (i->str ("effect")))
            return i;
    return nullptr;
}

std::vector<const Entity*> chokedBy (const Document& d, const Entity& pad)
{
    std::vector<const Entity*> out;
    const auto group = juce::roundToInt (pad.num ("choke"));
    if (auto* rack = rackOf (d, pad.id); rack != nullptr && group > 0)
        for (auto* p : all (d, rack->id))
            if (p->id != pad.id && juce::roundToInt (p->num ("choke")) == group && noteOf (*p) != noteOf (pad))
                out.push_back (p);
    return out;
}

std::vector<juce::MidiMessage> forPad (int note, int key, bool choked, const juce::MidiMessage& m)
{
    if (! m.isNoteOnOrOff() && ! m.isAftertouch())
        return { m };                       // pedals, wheels and the like are for all of them
    if (m.getNoteNumber() == note)
    {
        auto mine = m;
        mine.setNoteNumber (key);
        return { mine };
    }
    if (m.isNoteOn() && choked)
        return { juce::MidiMessage::allSoundOff (m.getChannel()) };
    return {};
}
} // namespace nd::pads

namespace nd::edits
{
using namespace pads;

namespace
{
struct Steps
{
    Document now;
    Changes all;
    void add (const Changes& c)
    {
        now.apply ({ "scratch", {}, c });
        all.insert (all.end(), c.begin(), c.end());
    }
};

/** In the list below the rack the pads stand in the order of their notes. */
String padBehind (const Document& d, const String& rackId, int note, const String& without)
{
    for (auto* p : pads::all (d, rackId))
        if (noteOf (*p) > note && p->id != without)
            return p->id;
    return {};
}
}

Changes addPad (const Document& d, const String& rackId, int note, const String& name, String* newPadId)
{
    auto* rack = d.find (rackId);
    if (rack == nullptr || ! routing::isRack (*rack) || ! juce::isPositiveAndBelow (note, 128) || pads::of (d, rackId).count (note) != 0)
        return {};
    // made from both: if two people fill the same pad at once, there is still only one
    auto id = juce::SHA256 ((rackId + " pad " + String (note)).toUTF8()).toHexString().substring (0, 32);
    if (d.find (id) != nullptr)
        id = newId();
    if (newPadId != nullptr)
        *newPadId = id;
    Steps s { d, {} };
    s.add ({ Change::add (id, "track", { { "name", name.isNotEmpty() ? name : nameOfNote (note) }, { "kind", "midi" }, { "folder", rackId }, { "pad", note }, { "colour", rack->num ("colour") },
                                         { "order", d.tracks().empty() ? 0.0 : d.tracks().back()->num ("order") + 1 } }) });
    s.add (moveTracks (s.now, { id }, padBehind (s.now, rackId, note, id), rackId));
    return s.all;
}

Changes setSample (const Document& d, const String& padId, const String& file, const String& soundName)
{
    auto* pad = d.find (padId);
    if (pad == nullptr || pad->type != "track" || ! routing::playsNotes (*pad))
        return {};
    Steps s { d, {} };
    String insert;
    if (auto* i = instrumentOf (d, padId); i != nullptr && i->str ("effect") == sampler)
        insert = i->id;
    else
        s.add (addInsert (d, padId, sampler, &insert));
    Props p { { "sample", file } };
    // another sound begins and ends somewhere else
    if (auto* now = s.now.find (insert); now != nullptr && now->str ("sample").isNotEmpty())
        if (auto* e = Effect::find (sampler))
            for (auto k : { SamplerKnob::start, SamplerKnob::end })
                p["p" + String (k)] = e->knobs[(size_t) k].toProportion (e->knobs[(size_t) k].initial);
    s.add ({ Change::set (insert, p) });
    if (soundName.isNotEmpty())
        s.add ({ Change::set (padId, { { "name", soundName } }) });
    return s.all;
}

Changes samplesToPads (const Document& d, const String& rackId, int note, const std::vector<std::pair<String, String>>& files)
{
    Steps s { d, {} };
    bool first = true;
    for (auto& [file, name] : files)
    {
        String pad;
        if (const auto there = pads::of (s.now, rackId); first && there.count (note) != 0)
            pad = there.at (note)->id;          // dropped on it: this one gets the new sound
        else
        {
            const int at = freeNote (s.now, rackId, note);
            if (at < 0)
                break;
            s.add (addPad (s.now, rackId, at, name, &pad));
        }
        first = false;
        if (pad.isEmpty())
            break;
        s.add (setSample (s.now, pad, file, name));
    }
    return s.all;
}

Changes soundsOnPads (const Document& d, const String& rackId, const std::vector<PadSound>& sounds)
{
    // a group that nobody uses yet
    std::set<int> used, notes;
    for (auto& x : sounds)
        notes.insert (x.note);
    for (auto* p : pads::all (d, rackId))
        if (notes.count (noteOf (*p)) == 0)
            used.insert (juce::roundToInt (p->num ("choke")));
    int group = 1;
    while (group < 16 && used.count (group) != 0)
        ++group;
    Steps s { d, {} };
    for (auto& x : sounds)
    {
        String pad;
        if (const auto there = pads::of (s.now, rackId); there.count (x.note) != 0)
            pad = there.at (x.note)->id;
        else
            s.add (addPad (s.now, rackId, x.note, x.name, &pad));
        if (pad.isEmpty())
            continue;
        s.add (setSample (s.now, pad, x.file, x.name));
        if (x.chokes)
            s.add ({ Change::set (pad, { { "choke", group } }) });
    }
    return s.all;
}

Changes movePad (const Document& d, const String& padId, int note)
{
    auto* pad = d.find (padId);
    auto* rack = rackOf (d, padId);
    if (rack == nullptr || ! juce::isPositiveAndBelow (note, 128) || noteOf (*pad) == note)
        return {};
    const int was = noteOf (*pad);
    const auto there = pads::of (d, rack->id);
    Steps s { d, {} };
    const auto put = [&] (const String& id, int to)
    {
        s.add ({ Change::set (id, { { "pad", to } }) });
        s.add (moveTracks (s.now, { id }, padBehind (s.now, rack->id, to, id), rack->id));
    };
    if (const auto i = there.find (note); i != there.end())
        put (i->second->id, was);
    put (padId, note);
    return s.all;
}

Changes copyPad (const Document& d, const String& padId, int note)
{
    auto* pad = d.find (padId);
    auto* rack = rackOf (d, padId);
    if (rack == nullptr || ! juce::isPositiveAndBelow (note, 128) || noteOf (*pad) == note)
        return {};
    Steps s { d, {} };
    const auto there = pads::of (d, rack->id);
    if (const auto i = there.find (note); i != there.end())
        s.add (deleteTracks (d, { i->second->id }));
    const auto copies = duplicateTracks (s.now, { padId });
    String id;
    for (auto& c : copies)
        if (c.kind == Change::Kind::add && c.type == "track")
            id = c.id;
    s.add (copies);
    s.add ({ Change::set (id, { { "pad", note }, { "name", pad->str ("name") } }) });
    s.add (moveTracks (s.now, { id }, padBehind (s.now, rack->id, note, id), rack->id));
    return s.all;
}
} // namespace nd::edits
