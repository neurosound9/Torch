#include "Setup.h"

namespace nd
{
using juce::String;
using juce::var;

juce::var Setup::toVar() const
{
    const auto object = [] (const auto& all, auto f)
    {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        for (auto& [track, x] : all)
            o->setProperty (track, f (x));
        return var (o.get());
    };
    const auto list = [] (const std::set<String>& all) { juce::Array<var> a; for (auto& x : all) a.add (x); return var (a); };
    const auto same = [] (auto& x) { return var (x); };
    juce::DynamicObject::Ptr o = new juce::DynamicObject();
    o->setProperty ("inputs", object (inputs, same));
    o->setProperty ("outputs", object (outputs, same));
    o->setProperty ("channels", object (channels, same));
    o->setProperty ("midi", object (midi, [] (auto& m)
    {
        juce::DynamicObject::Ptr one = new juce::DynamicObject();
        one->setProperty ("device", m.device);
        one->setProperty ("channel", m.channel);
        return var (one.get());
    }));
    const auto ports = [] (auto& all)
    {
        juce::Array<var> a;
        for (auto& p : all)
        {
            juce::DynamicObject::Ptr one = new juce::DynamicObject();
            one->setProperty ("device", p.device);
            one->setProperty ("channels", p.channels);
            a.add (one.get());
        }
        return var (a);
    };
    if (! parallelIn.empty())
        o->setProperty ("parallelIn", object (parallelIn, ports));
    if (! parallelOut.empty())
        o->setProperty ("parallelOut", object (parallelOut, ports));
    o->setProperty ("routes", object (routes, list));
    o->setProperty ("monitored", list (monitored));
    o->setProperty ("solo", list (solo));
    if (osc.isNotEmpty())
        o->setProperty ("osc", juce::JSON::parse (osc));
    juce::DynamicObject::Ptr known = new juce::DynamicObject();
    const auto add = [&] (const String& id) { if (const auto n = nameOf (id); n.isNotEmpty()) known->setProperty (id, n); };
    for (auto& [t, id] : inputs)    add (id);
    for (auto& [t, id] : outputs)   add (id);
    for (auto& [t, m] : midi)       add (m.device);
    for (auto* all : { &parallelIn, &parallelOut })
        for (auto& [t, some] : *all)
            for (auto& p : some)
                add (p.device);
    o->setProperty ("names", known.get());
    return o.get();
}

Setup Setup::fromVar (const var& v)
{
    Setup s;
    const auto each = [&v] (const char* key, auto f)
    {
        if (auto* o = v[key].getDynamicObject())
            for (auto& p : o->getProperties())
                f (p.name.toString(), p.value);
    };
    const auto list = [] (const var& all) { std::set<String> out; if (auto* a = all.getArray()) for (auto& x : *a) out.insert (x.toString()); return out; };
    each ("inputs", [&] (const String& t, const var& x)     { s.inputs[t] = x.toString(); });
    each ("outputs", [&] (const String& t, const var& x)    { s.outputs[t] = x.toString(); });
    each ("channels", [&] (const String& t, const var& x)   { s.channels[t] = juce::jlimit (0, 16, (int) x); });
    each ("midi", [&] (const String& t, const var& x)       { s.midi[t] = { x["device"].toString(), juce::jlimit (1, 16, (int) x["channel"]) }; });
    for (auto [key, to] : { std::pair ("parallelIn", &s.parallelIn), std::pair ("parallelOut", &s.parallelOut) })
        each (key, [to = to] (const String& t, const var& x)
        {
            auto& some = (*to)[t];
            if (auto* a = x.getArray())
                for (auto& p : *a)
                    some.push_back ({ p["device"].toString(), (int) p["channels"] & 0xffff });
        });
    each ("routes", [&] (const String& t, const var& x)     { s.routes[t] = list (x); });
    each ("names", [&] (const String& id, const var& x)     { s.names[id] = x.toString(); });
    s.monitored = list (v["monitored"]);
    s.solo = list (v["solo"]);
    if (v["osc"].isArray())
        s.osc = juce::JSON::toString (v["osc"], true);
    return s;
}

void Setup::keepOnly (const std::function<bool (const String&)>& isThere)
{
    const auto gone = [&] (auto& x) { return ! isThere (x.first); };
    std::erase_if (inputs, gone);
    std::erase_if (outputs, gone);
    std::erase_if (channels, gone);
    std::erase_if (midi, gone);
    std::erase_if (parallelIn, gone);
    std::erase_if (parallelOut, gone);
    std::erase_if (routes, gone);
    std::erase_if (monitored, [&] (auto& t) { return ! isThere (t); });
    std::erase_if (solo, [&] (auto& t) { return ! isThere (t); });
}

bool Setup::isSame (const String& a, const String& b)
{
    const auto plain = [] (String s)
    {
        s = s.toLowerCase();
        if (const auto rest = s.trimStart().trimCharactersAtStart ("0123456789"); rest.startsWith ("- ") || rest.startsWith (": "))
            s = rest.substring (2);                 // "2- UCX II Midi Port 1", as Windows calls the second one
        return s.retainCharacters ("abcdefghijklmnopqrstuvwxyz0123456789") + s.removeCharacters ("abcdefghijklmnopqrstuvwxyz0123456789 ()[]-_.:,/");
    };
    return a.isNotEmpty() && (a == b || (plain (a) == plain (b) && plain (a).isNotEmpty()));
}
} // namespace nd
