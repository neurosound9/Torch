#pragma once
#include <juce_core/juce_core.h>
#include <map>
#include <set>

namespace nd
{
/** What the tracks of a project are connected to on one computer, and what is heard there. Everybody has their own sound card, so it
    lies beside the project, once for each computer. */
struct Setup
{
    struct Midi { juce::String device; int channel = 1; bool operator== (const Midi&) const = default; };

    std::map<juce::String, juce::String> inputs, outputs;       ///< by track: the ids of the ports
    std::map<juce::String, int> channels;                       ///< of MIDI inputs, 0: all
    std::map<juce::String, Midi> midi;                          ///< MIDI outputs
    /** Several MIDI devices on one track, each with channels of its own: bit 0 for the first one, 0 for all. A track that is in here has
        "parallel" ticked, and then the three maps above say nothing for it. */
    struct Port { juce::String device; int channels = 0; bool operator== (const Port&) const = default; };
    std::map<juce::String, std::vector<Port>> parallelIn, parallelOut;
    static constexpr const char* noInput = "none";              ///< in "inputs": no keyboard plays this track
    std::map<juce::String, std::set<juce::String>> routes;      ///< by remote track
    std::set<juce::String> monitored, solo;
    juce::String osc;                                           ///< the lines for its controls, see OscRow
    std::map<juce::String, juce::String> names;                 ///< of all these ports, for the time when they are not here
    bool operator== (const Setup&) const = default;

    juce::var toVar() const;
    static Setup fromVar (const juce::var&);
    /** Only what belongs to these tracks. The master counts too. */
    void keepOnly (const std::function<bool (const juce::String& track)>& isThere);

    /** The id for a port that is only known by its name, as from another program. */
    static juce::String called (const juce::String& name)       { return "name:" + name; }
    /** Which of the ports that are here is meant: the one with this id, or else the one with this name. -1: it is not here. */
    template <class Ports>
    int find (const juce::String& id, const Ports& ports) const
    {
        for (size_t i = 0; i < ports.size(); ++i)
            if (ports[i].id == id)
                return (int) i;
        const auto name = nameOf (id);
        for (size_t i = 0; name.isNotEmpty() && i < ports.size(); ++i)
            if (isSame (ports[i].name, name))
                return (int) i;
        return -1;
    }
    juce::String nameOf (const juce::String& id) const
    {
        const auto n = names.find (id);
        return n != names.end() ? n->second : id.startsWith ("name:") ? id.substring (5) : juce::String();
    }
    /** Programs and systems put numbers in front of the name of a MIDI port, or leave blanks out. */
    static bool isSame (const juce::String& a, const juce::String& b);
};
} // namespace nd
