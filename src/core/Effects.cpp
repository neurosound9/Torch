#include "Effects.h"
#include "Routing.h"
#include <cmath>

namespace nd
{
static double skewOf (const Knob& k)        { return std::log (0.5) / std::log ((k.middle - k.low) / (k.high - k.low)); }

double Knob::toValue (double p) const       { return low + (high - low) * std::pow (juce::jlimit (0.0, 1.0, p), 1.0 / skewOf (*this)); }
double Knob::toProportion (double v) const  { return std::pow (juce::jlimit (0.0, 1.0, (v - low) / (high - low)), skewOf (*this)); }

String Knob::text (double p) const
{
    const auto v = toValue (p);
    return (decimals > 0 ? String (v, decimals) : String (juce::roundToInt (v))) + unit;
}

const std::vector<Effect>& Effect::all()
{
    static const std::vector<Effect> list
    {
        { "eq", "EQ",
          { { "LOW",       " dB", -20, 20, 0, 0, 1 },       { "LOW FREQ",  " Hz", 20, 1000, 100, 150, 0 },
            { "MID",       " dB", -20, 20, 0, 0, 1 },       { "MID FREQ",  " Hz", 100, 10000, 1000, 1000, 0 },
            { "HIGH",      " dB", -20, 20, 0, 0, 1 },       { "HIGH FREQ", " Hz", 1000, 20000, 8000, 6000, 0 } } },
        { "comp", "COMP",
          { { "THRESHOLD", " dB", -40, 0, -12, -20, 1 },    { "RATIO",     ":1", 1, 20, 3, 4, 1 },
            { "ATTACK",    " ms", 0.3, 200, 10, 20, 1 },    { "RELEASE",   " ms", 10, 300, 100, 100, 0 },
            { "MAKEUP",    " dB", -10, 24, 0, 7, 1 } } },
        { "delay", "DELAY",
          { { "TIME",      " ms", 10, 2000, 350, 400, 0 },  { "FEEDBACK",  " dB", -30, -1, -10, -12, 1 },
            { "MIX",       " %", 0, 100, 25, 50, 0 } } },
        { "reverb", "REVERB",
          { { "SIZE",      " %", 0, 100, 50, 50, 0 },       { "DAMP",      " %", 0, 100, 50, 50, 0 },
            { "WIDTH",     " %", 0, 100, 100, 50, 0 },      { "MIX",       " %", 0, 100, 20, 50, 0 } } },
        { "sampler", "RACK",
          { { "GAIN",      " dB", -36, 24, 0, -6, 1 },      { "PITCH",     " st", -48, 48, 0, 0, 0 },
            { "FINE",      " ct", -50, 50, 0, 0, 0 },       { "START",     " %", 0, 100, 0, 50, 1 },
            { "END",       " %", 0, 100, 100, 50, 1 },      { "ATTACK",    " ms", 0, 2000, 0, 100, 1 },
            { "DECAY",     " ms", 1, 10000, 600, 600, 0 },  { "SUSTAIN",   " %", 0, 100, 100, 50, 0 },
            { "RELEASE",   " ms", 1, 10000, 50, 300, 0 },   { "VELOCITY",  " %", 0, 100, 50, 50, 0 },
            { "GATE",      "", 0, 1, 0, 0.5, 0 },           { "REVERSE",   "", 0, 1, 0, 0.5, 0 },
            { "MONO",      "", 0, 1, 0, 0.5, 0 },           { "WARP",      "", 0, 1, 0, 0.5, 0 },
            { "FADE OUT",  " ms", 0, 10000, 0, 300, 1 },    { "FILTER",    " %", -100, 100, 0, 0, 0 },
            { "PAN",       " %", -100, 100, 0, 0, 0 } }, true }
    };
    return list;
}

const Effect* Effect::find (const String& id)
{
    for (auto& e : all())
        if (id == e.id)
            return &e;
    return nullptr;
}

String PluginRef::toString() const
{
    return (instrument ? "vsti:" : "vst3:") + String::toHexString (uid) + ":" + name;
}

std::optional<PluginRef> PluginRef::parse (const String& s)
{
    if (! s.startsWith ("vst3:") && ! s.startsWith ("vsti:"))
        return {};
    const auto rest = s.substring (5);
    return PluginRef { rest.upToFirstOccurrenceOf (":", false, false).getHexValue32(), rest.fromFirstOccurrenceOf (":", false, false), s.startsWith ("vsti:") };
}

bool isInstrument (const String& id)
{
    if (const auto p = PluginRef::parse (id))   return p->instrument;
    auto* e = Effect::find (id);
    return e != nullptr && e->instrument;
}

String effectName (const String& id)
{
    if (auto p = PluginRef::parse (id))     return p->name;
    if (auto* e = Effect::find (id))        return e->name;
    return id;
}

Changes edits::addInsert (const Document& d, const String& trackId, const String& effectId, String* newInsertId)
{
    auto* track = d.find (trackId);
    auto* effect = Effect::find (effectId);
    if (track == nullptr || (effect == nullptr && ! PluginRef::parse (effectId)))
        return {};

    const bool instrument = isInstrument (effectId);
    if (instrument && track->str ("kind") != "midi")
        return {};

    const auto existing = d.insertsOf (trackId);
    Changes out;
    // a pad that played on the instrument of another one gets its own now. Effects have nothing to do there
    if (track->str ("from").isNotEmpty())
    {
        if (! instrument)
            return {};
        out.push_back (Change::set (trackId, { { "from", "" }, { "padKey", 60 } }));
    }
    const auto before = out.size();
    if (instrument)
        for (auto* i : existing)
            if (isInstrument (i->str ("effect")))
                out.push_back (Change::del (i->id));

    if (existing.size() - (out.size() - before) >= (size_t) maxInserts)
        return {};

    const auto order = existing.empty() ? 0.0 : instrument ? existing.front()->num ("order") - 1.0
                                                           : existing.back()->num ("order") + 1.0;
    Props p { { "parent", trackId }, { "effect", effectId }, { "on", true }, { "order", order } };
    if (effect != nullptr)
        for (size_t i = 0; i < effect->knobs.size(); ++i)
            p["p" + String (i)] = effect->knobs[i].toProportion (effect->knobs[i].initial);

    const auto id = newId();
    if (newInsertId != nullptr)
        *newInsertId = id;
    out.push_back (Change::add (id, "insert", p));
    return out;
}

Changes edits::replaceInsert (const Document& d, const String& insertId, const String& effectId, String* newInsertId)
{
    auto* old = d.find (insertId);
    if (old == nullptr || old->type != "insert")
        return {};
    if (isInstrument (effectId) != isInstrument (old->str ("effect")))
        return {};
    Document without = d;
    Transaction gone;
    gone.changes = { Change::del (insertId) };
    without.apply (gone);
    auto added = addInsert (without, old->parent(), effectId, newInsertId);
    if (added.empty())
        return {};
    added.back().props["order"] = old->num ("order");
    added.back().props["on"] = old->flag ("on");
    added.back().props["keyFrom"] = old->str ("keyFrom");
    added.insert (added.begin(), Change::del (insertId));
    return added;
}

/** Everything that hangs on an insert or a send, for its copy. */
static void copyChildren (const Document& d, const String& from, const String& to, Changes& out)
{
    for (auto* c : d.childrenOf (from))
    {
        auto p = c->props;
        p["parent"] = to;
        out.push_back (Change::add (c->type == "param" ? edits::paramId (to, c->str ("key")) : newId(), c->type, p));
    }
}

/** A number between the neighbours of a slot. "skip" is not counted. */
static double orderBefore (const std::vector<const Entity*>& all, int before, const String& skip)
{
    const Entity* left = nullptr;
    const Entity* right = nullptr;
    for (int i = 0; i < (int) all.size(); ++i)
        if (all[(size_t) i]->id != skip)
        {
            if (i < before)                 left = all[(size_t) i];
            else if (right == nullptr)      right = all[(size_t) i];
        }
    if (left == nullptr && right == nullptr)    return 0;
    if (left == nullptr)                        return right->num ("order") - 1;
    if (right == nullptr)                       return left->num ("order") + 1;
    return (left->num ("order") + right->num ("order")) / 2;
}

Changes edits::placeInsert (const Document& d, const String& insertId, const String& trackId, int before, bool copy)
{
    auto* e = d.find (insertId);
    auto* track = d.find (trackId);
    if (e == nullptr || e->type != "insert" || track == nullptr || track->type != "track")
        return {};
    const auto playsIt = [] (const Entity& i) { return isInstrument (i.str ("effect")); };
    const auto there = d.insertsOf (trackId);
    const bool same = e->parent() == trackId, instrument = playsIt (*e);
    if (instrument && (same || track->str ("kind") != "midi"))
        return {};                      // a track has one, and it comes first
    if (! instrument && ! there.empty() && playsIt (*there.front()))
        before = juce::jmax (1, before);
    if (same && ! copy)
    {
        const auto at = (int) (std::find (there.begin(), there.end(), e) - there.begin());
        if (before == at || before == at + 1)
            return {};
        return { Change::set (insertId, { { "order", orderBefore (there, before, insertId) } }) };
    }

    Changes out;
    if (track->str ("from").isNotEmpty())
        return {};
    if (instrument && ! there.empty() && playsIt (*there.front()))
        out.push_back (Change::del (there.front()->id));
    if (there.size() - out.size() >= (size_t) maxInserts)
        return {};
    const auto id = newId();
    auto p = e->props;
    p["parent"] = trackId;
    p["order"] = orderBefore (there, instrument ? 0 : before, {});
    out.push_back (Change::add (id, "insert", p));
    copyChildren (d, insertId, id, out);
    if (! copy)
        out.push_back (Change::del (insertId));
    return out;
}

Changes edits::placeSend (const Document& d, const String& sendId, const String& trackId, int before, bool copy)
{
    auto* e = d.find (sendId);
    if (e == nullptr || e->type != "send")
        return {};
    const auto there = d.childrenOfType (trackId, "send");
    if (e->parent() == trackId)
    {
        const auto at = (int) (std::find (there.begin(), there.end(), e) - there.begin());
        if (copy || before == at || before == at + 1)
            return {};                  // there is one for each bus
        return { Change::set (sendId, { { "order", orderBefore (there, before, sendId) } }) };
    }
    String id;
    auto out = addSend (d, trackId, e->str ("to"), &id);
    if (out.empty())
        return {};
    auto p = e->props;
    p["parent"] = trackId;
    p["order"] = orderBefore (there, before, {});
    out = { Change::add (id, "send", p) };
    copyChildren (d, sendId, id, out);
    if (! copy)
        out.push_back (Change::del (sendId));
    return out;
}

String edits::paramId (const String& insertId, const String& key)     { return insertId + "-" + key; }

Change edits::setParam (const Document& d, const String& insertId, const String& key, double value)
{
    const auto id = paramId (insertId, key);
    if (d.find (id) != nullptr)
        return Change::set (id, { { "value", value } });
    return Change::add (id, "param", { { "parent", insertId }, { "key", key }, { "value", value } });
}
} // namespace nd
