#pragma once
#include "Document.h"
#include <optional>

namespace nd
{
/** One knob: stored as 0..1, shown in real units. */
struct Knob
{
    const char* label;
    const char* unit;
    double low, high, initial;
    double middle;          ///< value at half way, for a natural feel
    int decimals;

    double toValue (double proportion) const;
    double toProportion (double value) const;
    String text (double proportion) const;
};

/** The built-in effects. */
struct Effect
{
    const char* id;
    const char* name;
    std::vector<Knob> knobs;
    bool instrument = false;

    static const std::vector<Effect>& all();
    static const Effect* find (const String& id);
};

/** A VST3 plugin as a project names it. The programs themselves are on each person's computer. */
struct PluginRef
{
    int uid = 0;                ///< the plugin's own number, the same on every computer
    String name;
    bool instrument = false;

    String toString() const;    ///< what stands in an insert's "effect"
    static std::optional<PluginRef> parse (const String& effect);
};

/** The knobs of the built-in sampler, by number. */
namespace SamplerKnob
{
// "reverse" stands where older projects have a 0 for a knob that did not exist, and so do all that come after it up to "fadeOut"
enum { gain, pitch, fine, start, end, attack, decay, sustain, release, velocity, gate, reverse, mono, warp, fadeOut, filter, pan };
/** Those that each layer of a pad has for itself. The others count for all its layers. */
constexpr int ofLayer[] { gain, pitch, fine, start, end, reverse, warp, pan };
}

/** Whether this insert plays notes: a plugin, or the built-in sampler. */
bool isInstrument (const String& effect);

/** What the slot shows for an insert's "effect". */
String effectName (const String& id);

namespace edits
{
constexpr int maxInserts = 20;

/** A MIDI track has one instrument, always in the first slot: adding another replaces it. */
Changes addInsert (const Document&, const String& trackId, const String& effectId, String* newInsertId = nullptr);
/** Another plugin in the place of this one. Empty if it cannot stand there. */
Changes replaceInsert (const Document&, const String& insertId, const String& effectId, String* newInsertId = nullptr);
/** Puts an insert before the slot "before" (counted as they stand now) of this or another track, with its settings and automation.
    "copy" leaves the old one there. Empty if it can't go there, or stays where it is. */
Changes placeInsert (const Document&, const String& insertId, const String& trackId, int before, bool copy);

/** Sets one knob of a plugin. */
Change setParam (const Document&, const String& insertId, const String& key, double value);
String paramId (const String& insertId, const String& key);
}
} // namespace nd
