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

const Entity* hostOf (const Document& d, const String& padId)
{
    auto* pad = d.find (padId);
    if (pad == nullptr || pad->str ("from").isEmpty() || pad->str ("from") == padId)
        return nullptr;
    auto* host = d.find (pad->str ("from"));
    auto* rack = rackOf (d, padId);
    return host != nullptr && rack != nullptr && rackOf (d, host->id) == rack && host->str ("from").isEmpty() ? host : nullptr;
}

std::vector<const Entity*> linkedTo (const Document& d, const String& padId)
{
    std::vector<const Entity*> out;
    if (auto* rack = rackOf (d, padId))
        for (auto* p : all (d, rack->id))
            if (p->str ("from") == padId && hostOf (d, p->id) != nullptr)
                out.push_back (p);
    return out;
}

std::vector<TempoMark> tempoMarksOf (const String& text)
{
    std::vector<TempoMark> out;
    for (auto& one : juce::StringArray::fromTokens (text, ";", ""))
        if (const TempoMark m { one.upToFirstOccurrenceOf (":", false, false).getDoubleValue(), one.fromFirstOccurrenceOf (":", false, false).getDoubleValue() };
            m.at > 0 && m.at < 1 && m.bpm >= slowest && m.bpm <= fastest && (int) out.size() < mostTempoMarks)
            out.push_back (m);
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.at < b.at; });
    return out;
}

String textOf (const std::vector<TempoMark>& marks)
{
    juce::StringArray out;
    for (auto& m : marks)
        out.add (String (m.at, 9) + ":" + String (m.bpm, 4));
    return out.joinIntoString (";");
}

std::vector<const Entity*> layersOf (const Document& d, const String& padId)
{
    auto* i = instrumentOf (d, padId);
    if (i == nullptr || i->str ("effect") != sampler)
        return {};
    std::vector<const Entity*> out { i };
    for (auto* l : d.childrenOfType (i->id, "layer"))
        if ((int) out.size() < mostLayers)
            out.push_back (l);
    return out;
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

std::vector<juce::MidiMessage> forPad (const std::map<int, int>& keys, bool choked, const juce::MidiMessage& m)
{
    if (! m.isNoteOnOrOff() && ! m.isAftertouch())
        return { m };                       // pedals, wheels and the like are for all of them
    if (const auto i = keys.find (m.getNoteNumber()); i != keys.end())
    {
        auto mine = m;
        mine.setNoteNumber (i->second);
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
    for (auto* l : s.now.childrenOfType (insert, "layer"))
        s.add ({ Change::del (l->id) });
    s.add (setLayerSound (s.now, insert, file, soundName));
    if (soundName.isNotEmpty())
        s.add ({ Change::set (padId, { { "name", soundName } }) });
    return s.all;
}

Changes setLayerSound (const Document& d, const String& layer, const String& file, const String& soundName)
{
    auto* e = d.find (layer);
    if (e == nullptr || (e->type != "layer" && (e->type != "insert" || e->str ("effect") != sampler)))
        return {};
    Props p { { "sample", file }, { "title", soundName }, { "loopTempo", 0 }, { "tempoMarks", String() } };
    // another sound begins and ends somewhere else
    if (e->str ("sample").isNotEmpty())
        for (auto k : { SamplerKnob::start, SamplerKnob::end })
        {
            auto& knob = Effect::find (sampler)->knobs[(size_t) k];
            p["p" + String (k)] = knob.toProportion (knob.initial);
        }
    return { Change::set (layer, p) };
}

Changes addLayer (const Document& d, const String& padId, const String& file, const String& soundName)
{
    const auto layers = layersOf (d, padId);
    if (layers.empty() || layers.front()->str ("sample").isEmpty())
        return setSample (d, padId, file, soundName);
    if ((int) layers.size() >= mostLayers)
        return {};
    return { Change::add (newId(), "layer", { { "parent", layers.front()->id }, { "sample", file }, { "title", soundName }, { "order", layers.back()->type == "layer" ? layers.back()->num ("order") + 1 : 0.0 },
                                              { "p0", Effect::find (sampler)->knobs[0].toProportion (0) } }) };
}

Changes clipOnPad (const Document& d, const String& rackId, int note, const String& clipId, double seconds, bool more, const String& layer)
{
    auto* c = d.find (clipId);
    if (c == nullptr || c->type != "audio" || seconds <= 0)
        return {};
    const auto file = c->str ("file");
    auto name = c->str ("name");
    if (name.isEmpty())
        name = "Clip";
    Steps s { d, {} };
    auto to = layer;
    if (to.isNotEmpty())
        s.add (setLayerSound (s.now, to, file, name));
    else
    {
        String pad;
        if (const auto there = pads::of (d, rackId); there.count (note) != 0)
            pad = there.at (note)->id;
        else
            s.add (addPad (s.now, rackId, note, name, &pad));
        if (pad.isEmpty())
            return {};
        const auto before = layersOf (s.now, pad).size();
        s.add (more ? addLayer (s.now, pad, file, name) : setSample (s.now, pad, file, name));
        const auto now = layersOf (s.now, pad);
        if (now.empty() || (more && before > 0 && now.size() == before && before >= (size_t) mostLayers))
            return {};
        to = more ? now.back()->id : now.front()->id;
    }
    const auto& knobs = Effect::find (sampler)->knobs;
    const auto at = [&] (int k, double time) { return std::pair ("p" + String (k), juce::var (knobs[(size_t) k].toProportion (juce::jlimit (0.0, 100.0, time / seconds * 100)))); };
    s.add ({ Change::set (to, { at (SamplerKnob::start, c->num ("offset")), at (SamplerKnob::end, c->num ("offset") + c->num ("length")) }) });
    return s.all;
}

Changes deleteLayer (const Document& d, const String& layer)
{
    auto* e = d.find (layer);
    if (e == nullptr)
        return {};
    if (e->type == "layer")
        return { Change::del (layer) };
    const auto others = d.childrenOfType (layer, "layer");
    if (e->type != "insert" || others.empty())
        return {};
    // the next one becomes the first
    auto p = others.front()->props;
    p.erase ("parent");
    p.erase ("order");
    return { Change::set (layer, p), Change::del (others.front()->id) };
}

Changes linkPads (const Document& d, const std::vector<String>& padIds, const String& wanted)
{
    Steps s { d, {} };
    if (wanted.isEmpty())
    {
        for (auto& id : padIds)
            if (auto* p = d.find (id); p != nullptr && p->str ("from").isNotEmpty())
                s.add ({ Change::set (id, { { "from", "" }, { "padKey", 60 } }) });
        return s.all;
    }
    auto* host = d.find (wanted);
    if (host != nullptr && hostOf (d, wanted) != nullptr)
        host = hostOf (d, wanted);
    auto* rack = host != nullptr ? rackOf (d, host->id) : nullptr;
    if (rack == nullptr)
        return {};
    const auto hostId = host->id;
    for (auto& id : padIds)
    {
        auto* pad = d.find (id);
        if (id == hostId || pad == nullptr || rackOf (d, id) != rack || pad->str ("from") == hostId)
            continue;
        // those that played on this one come along
        for (auto* p : linkedTo (s.now, id))
            s.add ({ Change::set (p->id, { { "from", hostId } }) });
        for (auto* i : s.now.insertsOf (id))
            s.add ({ Change::del (i->id) });
        Props p { { "from", hostId }, { "catch", false } };
        // as far from the other one as the pads are, until somebody chooses another
        if (juce::roundToInt (pad->num ("padKey")) == 60)
            p["padKey"] = juce::jlimit (0, 127, juce::roundToInt (host->num ("padKey")) + noteOf (*pad) - noteOf (*host));
        s.add ({ Change::set (id, p) });
    }
    return s.all;
}

Changes clipOfHits (const Document& d, const String& rackId, double beat, const std::vector<PadHit>& hits, const String& name, double length)
{
    auto* rack = d.find (rackId);
    if (rack == nullptr || ! routing::isRack (*rack) || hits.empty())
        return {};
    const auto from = beatsToSeconds (d, beat);
    const auto beats = [&] (double seconds) { return secondsToBeats (d, from + seconds) - beat; };
    const auto whole = juce::jmax (0.0625, beats (length));
    Steps s { d, {} };
    s.add (clearLane (d, rackId, { from, beatsToSeconds (d, beat + whole) }));
    const auto clip = newId();
    s.add ({ Change::add (clip, "midi", { { "parent", rackId }, { "name", name }, { "start", beat }, { "length", whole } }) });
    Changes notes;
    for (auto& h : hits)
    {
        PlayedNote n;
        n.pitch = h.note;
        n.start = beats (h.start);
        n.length = juce::jmax (0.02, beats (h.start + h.length) - n.start);
        n.velocity = h.velocity;
        notes.push_back (addNote (clip, n));
    }
    s.add (notes);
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
