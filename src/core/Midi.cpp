#include "Midi.h"

namespace nd::midi
{
using edits::PlayedControl;
using edits::PlayedNote;

std::optional<PlayedControl> controlOf (const juce::MidiMessage& m, double beat)
{
    if (m.isPitchWheel())
        return PlayedControl { "bend", beat, m.getPitchWheelValue() / 16384.0 };
    if (m.isChannelPressure())
        return PlayedControl { "pressure", beat, m.getChannelPressureValue() / 127.0 };
    if (m.isController() && m.getControllerNumber() < 120)      // the others are commands to the device
        return PlayedControl { String (m.getControllerNumber()), beat, m.getControllerValue() / 127.0 };
    return {};
}

juce::MidiMessage messageOf (const String& key, double value, int channel)
{
    const auto seven = juce::jlimit (0, 127, juce::roundToInt (value * 127));
    if (key == "bend")          return juce::MidiMessage::pitchWheel (channel, juce::jlimit (0, 16383, juce::roundToInt (value * 16384)));
    if (key == "pressure")      return juce::MidiMessage::channelPressureChange (channel, seven);
    return juce::MidiMessage::controllerEvent (channel, juce::jlimit (0, 119, key.getIntValue()), seven);
}

double restOf (const String& key)
{
    if (key == "bend" || key == "10")   return 0.5;
    if (key == "7" || key == "11")      return 1;
    return 0;
}

String controlName (const String& key)
{
    if (key == "bend")                  return "PITCH BEND";
    if (key == "pressure")              return "PRESSURE";
    if (key == "64")                    return "SUSTAIN";
    const auto name = juce::String (juce::MidiMessage::getControllerName (key.getIntValue()));
    return name.isEmpty() ? "CC " + key : "CC " + key + "  " + name.upToFirstOccurrenceOf (" (", false, false).toUpperCase();
}

const juce::StringArray& usualControls()
{
    static const juce::StringArray all { "bend", "64", "1", "11", "7", "10", "74", "71", "2", "pressure" };
    return all;
}

//==============================================================================
const std::vector<Grid>& grids()
{
    static const std::vector<Grid> all { { "1/4", 1 }, { "1/8", 0.5 }, { "1/16", 0.25 }, { "1/32", 0.125 }, { "1/64", 0.0625 },
                                         { "1/4 T", 2.0 / 3 }, { "1/8 T", 1.0 / 3 }, { "1/16 T", 0.5 / 3 }, { "1/32 T", 0.25 / 3 }, { "1/64 T", 0.125 / 3 },
                                         { "1/4 D", 1.5 }, { "1/8 D", 0.75 }, { "1/16 D", 0.375 }, { "1/32 D", 0.1875 }, { "1/64 D", 0.09375 } };
    return all;
}

double nearest (double beat, const Quantise& q)
{
    const auto line = [&] (juce::int64 n) { return (double) n * q.step + (n % 2 != 0 ? q.swing * q.step / 3 : 0.0); };
    const auto about = (juce::int64) std::floor (beat / q.step);
    auto best = line (juce::jmax ((juce::int64) 0, about));
    for (auto n = juce::jmax ((juce::int64) 0, about - 1); n <= about + 2; ++n)
        if (std::abs (line (n) - beat) < std::abs (best - beat))
            best = line (n);
    return best;
}

/** Start and length of a note, both in beats of the song. */
static std::pair<double, double> quantised (double start, double length, const Quantise& q)
{
    const auto to = [&] (double at) { return at + (nearest (at, q) - at) * q.strength; };
    const auto end = start + length;
    const auto newStart = q.starts ? to (start) : start;
    if (! q.ends)
        return { newStart, length };
    auto newEnd = to (end);
    if (newEnd - newStart < 0.015625)
        newEnd = newStart + juce::jmax (0.015625, juce::jmin (q.step, length));
    return { newStart, newEnd - newStart };
}

Changes quantise (const Document& d, const std::vector<String>& notes, const Quantise& q)
{
    Changes out;
    for (auto& id : notes)
    {
        auto* n = d.find (id);
        auto* clip = n != nullptr && n->type == "note" ? d.find (n->parent()) : nullptr;
        if (clip == nullptr || q.step <= 0)
            continue;
        const auto origin = clip->num ("start");
        const bool before = n->num ("was") >= 0;
        const auto was = before ? n->num ("was") : n->num ("start"), wasLength = before ? n->num ("wasLength") : n->num ("length");
        const auto [start, length] = quantised (origin + was, wasLength, q);
        const auto at = juce::jmax (0.0, start - origin);
        if (std::abs (at - n->num ("start")) < 1.0e-9 && std::abs (length - n->num ("length")) < 1.0e-9)
            continue;
        out.push_back (Change::set (id, { { "start", at }, { "length", length }, { "was", was }, { "wasLength", wasLength } }));
    }
    return out;
}

void quantise (std::vector<PlayedNote>& notes, const Quantise& q)
{
    if (q.step <= 0)
        return;
    for (auto& n : notes)
    {
        const auto [start, length] = quantised (n.start, n.length, q);
        n.was = n.start;
        n.wasLength = n.length;
        n.start = juce::jmax (0.0, start);
        n.length = length;
    }
}

Changes restoreTiming (const Document& d, const std::vector<String>& notes)
{
    Changes out;
    for (auto& id : notes)
        if (auto* n = d.find (id); n != nullptr && n->type == "note" && n->num ("was") >= 0)
            out.push_back (Change::set (id, { { "start", n->num ("was") }, { "length", n->num ("wasLength") }, { "was", -1 }, { "wasLength", -1 } }));
    return out;
}

//==============================================================================
const std::vector<Grid>& retrigSizes()
{
    static const std::vector<Grid> all { { "1/4", 1.0 }, { "1/8", 0.5 }, { "1/16", 0.25 }, { "1/32", 0.125 }, { "1/64", 0.0625 },
                                         { "1/4 T", 2.0 / 3 }, { "1/8 T", 1.0 / 3 }, { "1/16 T", 0.5 / 3 }, { "1/32 T", 0.25 / 3 }, { "1/64 T", 0.125 / 3 } };
    return all;
}

const Entity* retrigSource (const Document& d, const String& note)
{
    auto* n = d.find (note);
    if (n == nullptr || n->type != "note")
        return nullptr;
    auto* source = n->str ("of").isNotEmpty() ? d.find (n->str ("of")) : nullptr;
    return source != nullptr && source->type == "note" && source->parent() == n->parent() ? source : n;
}

/** In the order in which they sound. */
static std::vector<const Entity*> repeatsOf (const Document& d, const Entity& source)
{
    std::vector<const Entity*> out;
    for (auto* n : d.childrenOfType (source.parent(), "note"))
        if (n->str ("of") == source.id && n->id != source.id)
            out.push_back (n);
    std::sort (out.begin(), out.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start") || (a->num ("start") == b->num ("start") && a->id < b->id); });
    return out;
}

Changes setRetrig (const Document& d, const std::vector<String>& notes, double step)
{
    Changes out;
    std::set<String> done;
    for (auto& id : notes)
    {
        auto* source = retrigSource (d, id);
        if (source == nullptr || ! done.insert (source->id).second)
            continue;
        const auto repeats = repeatsOf (d, *source);
        Props p { { "retrig", step } };
        if (step <= 0)
        {
            p["full"] = -1;
            for (auto* r : repeats)
                out.push_back (Change::set (r->id, { { "of", String() } }));
        }
        else if (! repeats.empty())
        {
            const auto full = source->num ("full") >= 0 ? source->num ("full") : source->num ("length");
            const auto length = juce::jmin (full, step);
            p["length"] = length;
            p["full"] = full;
            for (size_t i = 0; i < repeats.size(); ++i)
                out.push_back (Change::set (repeats[i]->id, { { "start", source->num ("start") + (double) (i + 1) * step }, { "length", length } }));
        }
        out.push_back (Change::set (source->id, p));
    }
    return out;
}

Changes roll (const Document& d, const String& note, int by)
{
    auto* source = retrigSource (d, note);
    const auto step = source != nullptr ? source->num ("retrig") : 0.0;
    if (step <= 0 || by == 0)
        return {};
    const auto repeats = repeatsOf (d, *source);
    const auto full = source->num ("full") >= 0 ? source->num ("full") : source->num ("length");
    const auto length = juce::jmin (full, step);
    if (by < 0)
    {
        if (repeats.empty())
            return {};
        Changes out { Change::del (repeats.back()->id) };
        if (repeats.size() == 1)
            out.push_back (Change::set (source->id, { { "length", full }, { "full", -1 } }));
        return out;
    }
    const auto start = source->num ("start") + (double) (repeats.size() + 1) * step;
    if (auto* clip = d.find (source->parent()); clip == nullptr || start > clip->num ("length") - 1.0e-6)
        return {};
    Changes out;
    if (repeats.empty())
        out.push_back (Change::set (source->id, { { "length", length }, { "full", full } }));
    out.push_back (Change::add (newId(), "note", { { "parent", source->parent() }, { "pitch", source->num ("pitch") }, { "velocity", source->num ("velocity") },
                                                   { "start", start }, { "length", length }, { "of", source->id } }));
    return out;
}

Changes transpose (const Document& d, const std::vector<String>& notes, int by)
{
    Changes out;
    for (auto& id : notes)
        if (auto* n = d.find (id); n != nullptr && n->type == "note" && by != 0)
        {
            const auto pitch = n->num ("pitch") + by;
            if (pitch < 0 || pitch > 127)
                return {};          // all of them or none, or the chord would change
            out.push_back (Change::set (id, { { "pitch", pitch } }));
        }
    return out;
}

Changes stepInScale (const Document& d, const std::vector<String>& notes, int by, int root, int scale)
{
    Changes out;
    for (auto& id : notes)
        if (auto* n = d.find (id); n != nullptr && n->type == "note" && by != 0)
        {
            auto pitch = (int) n->num ("pitch");
            do
                pitch += by > 0 ? 1 : -1;
            while (pitch >= 0 && pitch <= 127 && ! isInScale (pitch, root, scale));
            if (pitch < 0 || pitch > 127)
                return {};
            out.push_back (Change::set (id, { { "pitch", pitch } }));
        }
    return out;
}

/** The notes with the places they have in the song, the first one first. */
static std::vector<std::pair<double, const Entity*>> inOrder (const Document& d, const std::vector<String>& notes)
{
    std::vector<std::pair<double, const Entity*>> out;
    for (auto& id : notes)
        if (auto* n = d.find (id); n != nullptr && n->type == "note")
            if (auto* clip = d.find (n->parent()))
                out.push_back ({ clip->num ("start") + n->num ("start"), n });
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.first < b.first; });
    return out;
}

Changes legato (const Document& d, const std::vector<String>& notes)
{
    Changes out;
    const auto all = inOrder (d, notes);
    for (size_t i = 0; i < all.size(); ++i)
        for (size_t k = i + 1; k < all.size(); ++k)
            if (const auto length = all[k].first - all[i].first; length > 0.03 && all[k].second->parent() == all[i].second->parent())
            {
                if (std::abs (length - all[i].second->num ("length")) > 1.0e-9)
                    out.push_back (Change::set (all[i].second->id, { { "length", length }, { "was", -1 }, { "wasLength", -1 } }));
                break;
            }
    return out;
}

Changes humanise (const Document& d, const std::vector<String>& notes, double time, double velocity, juce::Random& random)
{
    Changes out;
    // two of them together are close to how people miss a beat: small differences are more frequent
    const auto about = [&] { return random.nextDouble() + random.nextDouble() - 1; };
    for (auto& [at, n] : inOrder (d, notes))
    {
        const bool before = n->num ("was") >= 0;
        out.push_back (Change::set (n->id, { { "start", juce::jmax (0.0, n->num ("start") + about() * time) },
                                             { "velocity", juce::jlimit (1.0, 127.0, std::round (n->num ("velocity") + about() * velocity)) },
                                             { "was", before ? n->num ("was") : n->num ("start") }, { "wasLength", before ? n->num ("wasLength") : n->num ("length") } }));
    }
    return out;
}

std::vector<String> notesIn (const Document& d, const std::set<String>& clips)
{
    std::vector<String> out;
    for (auto& clip : clips)
        for (auto* n : d.childrenOfType (clip, "note"))
            out.push_back (n->id);
    return out;
}

Changes writeControl (const Document& d, const String& clip, const String& key, const std::vector<draw::Dot>& drawn)
{
    auto* c = d.find (clip);
    if (c == nullptr || drawn.empty())
        return {};
    const auto from = juce::jmax (0.0, drawn.front().beat), to = juce::jmax (from, drawn.back().beat);
    Changes out;
    auto after = restOf (key), last = -1.0;
    for (auto* e : d.childrenOfType (clip, "cc"))
    {
        if (e->str ("key") != key)
            continue;
        const auto at = e->num ("start");
        if (at <= to + 1.0e-9 && at > last)
        {
            last = at;
            after = e->num ("value");
        }
        if (at >= from - 1.0e-9 && at <= to + 1.0e-9)
            out.push_back (Change::del (e->id));
    }
    // steps as fine as a controller has them, but not closer in time than one can hear
    constexpr double closest = 1.0 / 32;
    const bool toggles = key == "64";
    double value = -1, at = -1;
    for (auto& p : drawn)
    {
        const auto v = toggles ? (p.value >= 0.5 ? 1.0 : 0.0) : std::round (juce::jlimit (0.0, 1.0, p.value) * 127) / 127;
        if (v == value || (at >= 0 && p.beat - at < closest && &p != &drawn.back()))
            continue;
        value = v;
        at = juce::jmax (0.0, p.beat);
        out.push_back (Change::add (newId(), "cc", { { "parent", clip }, { "key", key }, { "start", at }, { "value", value } }));
    }
    if (to - from > closest && std::abs (after - value) > 0.004 && to + closest < c->num ("length"))
        out.push_back (Change::add (newId(), "cc", { { "parent", clip }, { "key", key }, { "start", to + closest }, { "value", after } }));
    return out;
}

//==============================================================================
namespace
{
struct Scale { const char* name; int notes; };      // the lowest bit is the root
constexpr int bits (std::initializer_list<int> all)
{
    int b = 0;
    for (int n : all)
        b |= 1 << n;
    return b;
}
constexpr Scale scales[] {
    { "No scale", 0xfff }, { "Major", bits ({ 0, 2, 4, 5, 7, 9, 11 }) }, { "Minor", bits ({ 0, 2, 3, 5, 7, 8, 10 }) },
    { "Harmonic minor", bits ({ 0, 2, 3, 5, 7, 8, 11 }) }, { "Melodic minor", bits ({ 0, 2, 3, 5, 7, 9, 11 }) },
    { "Dorian", bits ({ 0, 2, 3, 5, 7, 9, 10 }) }, { "Phrygian", bits ({ 0, 1, 3, 5, 7, 8, 10 }) }, { "Lydian", bits ({ 0, 2, 4, 6, 7, 9, 11 }) },
    { "Mixolydian", bits ({ 0, 2, 4, 5, 7, 9, 10 }) }, { "Locrian", bits ({ 0, 1, 3, 5, 6, 8, 10 }) },
    { "Major pentatonic", bits ({ 0, 2, 4, 7, 9 }) }, { "Minor pentatonic", bits ({ 0, 3, 5, 7, 10 }) }, { "Blues", bits ({ 0, 3, 5, 6, 7, 10 }) } };
}

const juce::StringArray& scaleNames()
{
    static const auto names = [] { juce::StringArray a; for (auto& s : scales) a.add (s.name); return a; }();
    return names;
}

bool isInScale (int pitch, int root, int scale)
{
    if (! juce::isPositiveAndBelow (scale, (int) std::size (scales)))
        return true;
    return (scales[scale].notes >> ((pitch - root + 120) % 12) & 1) != 0;
}
} // namespace nd::midi
