#include "OscLink.h"
#include "Wire.h"

namespace nd
{
var OscRow::toVar() const
{
    return message ("row", { { "id", id }, { "in", in }, { "kind", kind }, { "parent", target.parent }, { "key", target.key }, { "address", address },
                             { "ip", ip }, { "port", port }, { "thru", thru }, { "from", from } });
}

OscRow OscRow::fromVar (const var& v)
{
    OscRow r;
    r.id = v["id"].toString();
    r.in = v["in"];
    r.kind = juce::jlimit (0, (int) everything, (int) v["kind"]);
    r.target = { v["parent"].toString(), v["key"].toString() };
    r.address = v["address"].toString();
    r.ip = v["ip"].toString();
    r.port = juce::jlimit (1, 65535, (int) v["port"]);
    r.thru = v["thru"];
    r.from = v["from"].toString();
    return r;
}

//==============================================================================
/** Where somebody may send to. */
struct OscLink::Port : juce::Thread
{
    Port (OscLink& o, int n) : Thread ("Torch OSC in"), owner (o), number (n)
    {
        socket.setEnablePortReuse (false);          // alone: two programs on one port would take the messages away from each other
        if (isOpen = socket.bindToPort (n); isOpen)
            startThread (Priority::high);
    }
    ~Port() override
    {
        signalThreadShouldExit();
        socket.shutdown();
        stopThread (2000);
    }
    void run() override
    {
        juce::HeapBlock<char> data (65536);
        while (! threadShouldExit())
        {
            if (socket.waitUntilReady (true, 200) <= 0)
                continue;
            String ip;
            int from = 0;
            if (const int n = socket.read (data, 65536, false, ip, from); n > 0)
                owner.came (number, ip, data, (size_t) n);
        }
    }
    OscLink& owner;
    const int number;
    bool isOpen = false;
    juce::DatagramSocket socket;
};

/** To one other program. */
struct OscLink::Way
{
    void send (const juce::MemoryBlock& b)          { if (ip.isNotEmpty()) socket.write (ip, port, b.getData(), (int) b.getSize()); }
    String ip;
    int port = 0;
    juce::DatagramSocket socket;
};

OscLink::OscLink() = default;
OscLink::~OscLink()         { ports.clear(); }

OscLink::Way& OscLink::wayTo (const String& ip, int port)
{
    auto& w = ways[ip + ":" + String (port)];
    if (w == nullptr)
    {
        w = std::make_unique<Way>();
        w->ip = ip.equalsIgnoreCase ("localhost") ? String ("127.0.0.1") : ip;
        w->port = port;
    }
    return *w;
}

void OscLink::setRows (bool o, std::vector<OscRow> rows)
{
    std::set<int> wanted;
    for (auto& r : rows)
        if (o && r.in && (r.kind != OscRow::nothing || r.thru))
            wanted.insert (r.port);
    std::erase_if (ports, [&] (auto& p) { return wanted.count (p.first) == 0 || ! p.second->isOpen; });
    const auto leads = [] (auto& all) { return std::any_of (all.begin(), all.end(), [] (auto& r) { return r.in && r.kind == OscRow::clock; }); };
    if (! o || ! leads (rows))
        lead = {};
    {
        const juce::ScopedLock l (lock);
        all = std::move (rows);
        on = o;
        ways.clear();
    }
    for (auto p : wanted)
        if (ports.count (p) == 0)
            ports[p] = std::make_unique<Port> (*this, p);
    sent.clear();
}

String OscLink::problem (const OscRow& r) const
{
    if (! on || ! r.in)
        return {};
    const auto p = ports.find (r.port);
    return p != ports.end() && ! p->second->isOpen ? "Another program has port " + String (r.port) + ". Choose another one" : String();
}

/** On the thread of the port. What only goes on does not wait for the window. */
void OscLink::came (int port, const String& ip, const void* data, size_t size)
{
    auto messages = unpack (data, size);
    const juce::ScopedLock l (lock);
    for (auto& m : messages)
    {
        for (auto& r : all)
            if (r.in && r.thru && r.port == port && (r.ip.isEmpty() || r.ip == ip))
                if (r.kind == OscRow::control ? m.address == r.address : r.kind != OscRow::clock || (m.address.startsWith ("/torch/") && m.address.indexOfChar (7, '/') < 0))
                    for (auto& to : all)
                        if (! to.in && to.from == r.id && to.ip != ip)
                            wayTo (to.ip, to.port).send (m.bytes);
        if (arrived.size() < 20000)
            arrived.push_back ({ port, ip, std::move (m), monotonicMs() });
    }
}

void OscLink::pump()
{
    std::vector<Arrived> now;
    {
        const juce::ScopedLock l (lock);
        now.swap (arrived);
    }
    const auto rows = all;          // what is done may change them
    for (auto& a : now)
    {
        Wish w;
        if (! a.message.values.empty())
        {
            const auto& v = a.message.values[0];
            w.hasValue = true;
            w.value = v.isString() ? v.toString().getDoubleValue() : (double) v;
            if (! std::isfinite (w.value))
                continue;
        }
        const auto parts = juce::StringArray::fromTokens (a.message.address, "/", {});      // "", "torch", ...
        const bool ours = parts.size() > 2 && parts[1] == "torch";
        for (auto& r : rows)
        {
            if (! r.in || r.port != a.port || (r.ip.isNotEmpty() && r.ip != a.ip))
                continue;
            if (r.kind == OscRow::control && a.message.address == r.address)
            {
                turned[r.target] = { a.ip, a.at };
                if (onControl != nullptr)
                    onControl (r, w);
            }
            else if (r.kind == OscRow::clock && ours && parts.size() == 3)
                clockCame (parts[2], w, a.at);
            else if (r.kind == OscRow::everything && ours)
            {
                auto x = w;
                if (parts[2] == "track" && parts.size() == 5)
                {
                    x.track = juce::URL::removeEscapeChars (parts[3]);
                    x.what = parts[4];
                }
                else if (parts[2] == "master" && parts.size() == 4)
                {
                    x.track = "master";
                    x.what = parts[3];
                }
                else if (parts.size() == 3)
                    x.what = parts[2];
                else
                    continue;
                if (x.what == "refresh")
                    sent.clear();
                else if (onWish != nullptr)
                    onWish (x);
            }
        }
    }
}

//==============================================================================
void OscLink::clockCame (const String& what, const Wish& w, double at)
{
    const bool yes = ! w.hasValue || w.value > 0.5;
    const auto run = [&] (bool r) { if (r != lead.running) { lead.running = r; ++lead.starts; lead.offsets.clear(); } };
    if (what == "play")                         run (yes);
    else if (what == "stop")                    { if (yes) run (false); }
    else if (what == "bpm" && w.hasValue)       { if (w.value >= 10 && w.value <= 1000) lead.bpm = w.value; }
    else if (what == "beat" && w.hasValue)
    {
        const auto offset = w.value * 60000 / (lead.bpm > 0 ? lead.bpm : 120) - at;
        if (lead.running && ! lead.offsets.empty() && std::abs (offset - lead.offsets.back()) > 90)
        {
            ++lead.starts;              // it jumped
            lead.offsets.clear();
        }
        lead.offsets.push_back (offset);
        if (lead.offsets.size() > 40)
            lead.offsets.pop_front();
        lead.beat = w.value;
        lead.at = at;
    }
    else
        return;
    lead.heard = true;
}

ExternalClock::State OscLink::leader (double now, bool& hasPlace) const
{
    ExternalClock::State s;
    hasPlace = lead.at > 0 && (! lead.running || now - lead.at < 1000);
    if (! lead.heard)
        return s;
    s.kind = ExternalClock::State::Kind::clock;
    s.running = lead.running;
    s.bpm = lead.bpm;
    s.starts = lead.starts;
    s.at = lead.beat;
    if (lead.running && ! lead.offsets.empty())
    {
        // messages can only come late: those that came soonest are right
        auto sorted = std::vector<double> (lead.offsets.begin(), lead.offsets.end());
        const auto high = sorted.begin() + (std::ptrdiff_t) (sorted.size() * 3 / 4);
        std::nth_element (sorted.begin(), high, sorted.end());
        s.at = juce::jmax (0.0, (*high + now) / 60000 * (lead.bpm > 0 ? lead.bpm : 120));
    }
    return s;
}

//==============================================================================
void OscLink::tell (const OscRow& r, const String& address, double value)
{
    const auto v = (float) value;
    const auto key = r.id + address;
    if (const auto s = sent.find (key); s != sent.end() && s->second == v)
        return;
    sent[key] = v;
    wayTo (r.ip, r.port).send (pack (address, { value }));
}

void OscLink::send (const std::vector<ShowFeed::Entry>& tracks, const ShowFeed::Clock& clock, ShowFeed& feed, const std::function<double (const automation::Target&)>& stands)
{
    if (! on)
        return;
    const juce::ScopedLock l (lock);            // the ways
    const auto t = monotonicMs();
    // a packet can get lost, and somebody may begin to listen later
    if (t - allAt > 3000)
    {
        allAt = t;
        std::erase_if (sent, [&] (auto& s) { return ! s.first.startsWith ("-"); });
    }
    const bool place = t - clockAt > 15, levels = t - levelsAt > 45;
    if (place)
        clockAt = t;
    if (levels)
        levelsAt = t;
    std::map<String, float> peaks;
    std::vector<ShowFeed::Note> notes;
    if (std::any_of (all.begin(), all.end(), [] (auto& r) { return ! r.in && r.kind == OscRow::everything; }))
    {
        notes = feed.takeNotes (t + 4);
        if (levels)
            for (auto& e : tracks)
                peaks[e.id] = feed.takePeak (e.id);
    }

    for (auto& r : all)
    {
        if (r.in || r.from.isNotEmpty() || r.ip.isEmpty())
            continue;
        if (r.kind == OscRow::control)
        {
            const auto v = stands (r.target);
            if (v < 0)
                continue;
            // who turned it knows it already. Nothing goes back to them until it is moved by somebody else
            const auto by = turned.find (r.target);
            const auto kept = "-" + r.id + r.address;
            if (by != turned.end() && by->second.ip == wayTo (r.ip, r.port).ip)
            {
                if (t - by->second.at < 400)
                {
                    sent[kept] = (float) v;
                    continue;
                }
                if (const auto s = sent.find (kept); s != sent.end() && std::abs (s->second - (float) v) < 0.002f)
                    continue;
                turned.erase (by);
                sent.erase (kept);
            }
            tell (r, r.address, v);
            continue;
        }
        if (r.kind == OscRow::nothing)
            continue;
        tell (r, "/torch/play", clock.playing);
        tell (r, "/torch/bpm", clock.bpm);
        if (place)
        {
            tell (r, "/torch/beat", clock.beat);
            tell (r, "/torch/seconds", clock.seconds);
            tell (r, "/torch/bar", 1 + std::floor (juce::jmax (0.0, clock.beat) / clock.beatsInBar() + 1.0e-9));
        }
        if (r.kind != OscRow::everything)
            continue;
        tell (r, "/torch/record", clock.recording);
        auto& way = wayTo (r.ip, r.port);
        std::map<String, String> places;
        int number = 0;
        for (auto& e : tracks)
        {
            const bool master = e.kind == 3;
            const auto at = master ? String ("/torch/master/") : "/torch/track/" + String (++number) + "/";
            places[e.id] = at;
            if (const auto key = r.id + at + "name#" + e.name; ! master && sent.count (key) == 0)
            {
                sent[key] = 0;
                way.send (pack (at + "name", { e.name }));
            }
            tell (r, at + "volume", e.volume);
            if (! master)
            {
                tell (r, at + "pan", e.pan);
                tell (r, at + "mute", e.mute);
                tell (r, at + "solo", e.solo);
                tell (r, at + "rec", e.armed);
            }
            if (levels)
                tell (r, at + "level", juce::Decibels::gainToDecibels (peaks[e.id], -100.0f));
        }
        for (auto& n : notes)
            if (const auto at = places.find (n.track); at != places.end())
            {
                const auto& m = n.message;
                const auto two = [&] (const char* what, int a, int b) { way.send (pack (at->second + what, { a, b })); };
                if (m.isNoteOnOrOff())                              two ("note", m.getNoteNumber(), m.isNoteOn() ? m.getVelocity() : 0);
                else if (m.isAllNotesOff() || m.isAllSoundOff())    two ("note", -1, 0);
                else if (m.isController())                          two ("cc", m.getControllerNumber(), m.getControllerValue());
                else if (m.isPitchWheel())                          way.send (pack (at->second + "bend", { (double) (m.getPitchWheelValue() - 8192) / 8192 }));
            }
    }
}

//==============================================================================
String OscLink::part (const String& name)
{
    static const auto letters = []
    {
        std::map<juce::juce_wchar, String> m;
        const auto from = String::fromUTF8 ("абвгдеёжзийклмнопрстуфхцчшщъыьэюяіїєґ");
        const auto to = juce::StringArray::fromTokens ("a b v g d e e zh z i y k l m n o p r s t u f h c ch sh sch - y - e yu ya i i e g", " ", {});
        const auto large = String::fromUTF8 ("АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯІЇЄҐ");
        for (int i = 0; i < from.length(); ++i)
        {
            const auto t = to[i] == "-" ? String() : to[i];
            m[from[i]] = t;
            m[large[i]] = t.substring (0, 1).toUpperCase() + t.substring (1);
        }
        return m;
    }();
    String out;
    for (auto c : name.trim())
    {
        if (c < 128 && (juce::CharacterFunctions::isLetterOrDigit (c) || c == '-' || c == '_'))
            out << String::charToString (c);
        else if (const auto l = letters.find (c); l != letters.end())
            out << l->second;
        else if (out.isNotEmpty() && ! out.endsWithChar ('_'))
            out << "_";
    }
    return out.trimCharactersAtEnd ("_").substring (0, 40);
}

juce::MemoryBlock OscLink::pack (const String& address, const std::vector<var>& values)
{
    juce::MemoryOutputStream o;
    const auto text = [&] (const String& s) { o.write (s.toRawUTF8(), s.getNumBytesAsUTF8()); o.writeByte (0); while (o.getPosition() % 4 != 0) o.writeByte (0); };
    String types (",");
    for (auto& v : values)
        types << (v.isString() ? "s" : v.isInt() ? "i" : "f");
    text (address);
    text (types);
    for (auto& v : values)
        if (v.isString())       text (v.toString());
        else if (v.isInt())     o.writeIntBigEndian ((int) v);
        else                    o.writeFloatBigEndian ((float) v);
    return o.getMemoryBlock();
}

std::vector<OscLink::Message> OscLink::unpack (const void* data, size_t size)
{
    std::vector<Message> out;
    const auto* d = static_cast<const char*> (data);
    if (size < 4 || size % 4 != 0)
        return out;
    size_t at = 0;
    const auto text = [&] (String& s)
    {
        size_t end = at;
        while (end < size && d[end] != 0)
            ++end;
        if (end >= size)
            return false;
        s = String::fromUTF8 (d + at, (int) (end - at));
        at = (end / 4 + 1) * 4;
        return at <= size;
    };
    if (std::memcmp (d, "#bun", 4) == 0)
    {
        for (at = 16; at + 4 <= size;)
        {
            const auto n = (size_t) juce::ByteOrder::bigEndianInt (d + at);
            at += 4;
            if (n == 0 || n > size - at)
                break;
            for (auto& m : unpack (d + at, n))
                out.push_back (std::move (m));
            at += n;
        }
        return out;
    }
    Message m;
    String types;
    if (! text (m.address) || ! m.address.startsWithChar ('/'))
        return out;
    m.bytes.append (data, size);
    if (at < size && d[at] == ',' && text (types))
        for (auto t : types.substring (1))
        {
            const auto left = size - at;
            if (t == 'i' && left >= 4)          { m.values.push_back ((int) juce::ByteOrder::bigEndianInt (d + at)); at += 4; }
            else if (t == 'f' && left >= 4)     { m.values.push_back ((double) juce::readUnaligned<float> (std::array { juce::ByteOrder::swapIfLittleEndian (juce::readUnaligned<juce::uint32> (d + at)) }.data())); at += 4; }
            else if (t == 'h' && left >= 8)     { m.values.push_back ((juce::int64) juce::ByteOrder::bigEndianInt64 (d + at)); at += 8; }
            else if (t == 'd' && left >= 8)     { m.values.push_back (juce::readUnaligned<double> (std::array { juce::ByteOrder::swapIfLittleEndian (juce::readUnaligned<juce::uint64> (d + at)) }.data())); at += 8; }
            else if (t == 'T' || t == 'F')      m.values.push_back (t == 'T' ? 1 : 0);
            else if (String s; t == 's' && text (s))    m.values.push_back (s);
            else                                break;
        }
    out.push_back (std::move (m));
    return out;
}
} // namespace nd
