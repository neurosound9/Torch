#pragma once
#include "../core/Automation.h"
#include "../core/ExternalClock.h"
#include "../engine/ShowFeed.h"

namespace nd
{
/** One line in Routing > OSC: from another program to a control of TORCH, or the other way round. */
struct OscRow
{
    enum Kind { nothing, control, clock, everything };

    String id;
    bool in = true;
    int kind = nothing;
    automation::Target target;              ///< for "control"
    String address;                         ///< for "control", given once so that it stays when tracks are moved or renamed
    String ip;                              ///< in: who sends, empty for anybody. out: who gets it
    int port = 9000;                        ///< in: where TORCH listens. out: where the other one does
    bool thru = false;                      ///< in: what comes also goes on, with the "out" line that has this one in "from"
    String from;
    bool operator== (const OscRow&) const = default;

    bool isForAll() const                   { return kind != control || target.parent.isEmpty() || target.parent == "master"; }
    var toVar() const;
    static OscRow fromVar (const var&);
};

/** Tells other programs over OSC what TORCH does, and lets them steer it.

    A line for one control has an address of its own and values from 0 to 1. CLOCK: /torch/play, stop, bpm, beat (quarter notes), seconds, bar.
    EVERYTHING: the clock, /torch/record, and
    /torch/track/1/name, volume (dB), pan (-1 to 1), mute, solo, rec, level (dB), note (number, velocity), cc (number, value), bend
    /torch/master/volume, level
    The same addresses are understood, apart from name, level and the notes, and /torch/refresh. A track also goes by its name.
*/
class OscLink
{
public:
    OscLink();
    ~OscLink();
    void setRows (bool on, std::vector<OscRow>);
    const std::vector<OscRow>& rows() const     { return all; }
    bool isOn() const                           { return on; }
    /** Why nothing comes in here, or empty. */
    String problem (const OscRow&) const;

    /** What somebody wants: "play", "record", "beat", "bpm", "volume"... "track": number from 1 or name, "master", or empty. */
    struct Wish { String what, track; double value = 0; bool hasValue = false; };
    std::function<void (const Wish&)> onWish;
    std::function<void (const OscRow&, const Wish&)> onControl;

    /** On the message thread: does what has arrived. */
    void pump();
    /** The program that leads with a CLOCK line. "hasPlace": it also tells where it is, not only the tempo and when it plays. */
    ExternalClock::State leader (double now, bool& hasPlace) const;

    /** On the message thread, many times a second. Only what has changed is sent, and everything once in a while. "stands": 0 to 1, below 0 if
        the control is not there. */
    void send (const std::vector<ShowFeed::Entry>&, const ShowFeed::Clock&, ShowFeed&, const std::function<double (const automation::Target&)>& stands);

    /** For an address: only what every program can type. Cyrillic letters become latin ones. */
    static String part (const String& name);

    /** The bytes of a message, and back. */
    static juce::MemoryBlock pack (const String& address, const std::vector<var>& values);
    struct Message { String address; std::vector<var> values; juce::MemoryBlock bytes; };
    /** A packet can hold several. */
    static std::vector<Message> unpack (const void*, size_t);

private:
    struct Port;
    struct Way;
    struct Arrived { int port = 0; String ip; Message message; double at = 0; };
    std::map<int, std::unique_ptr<Port>> ports;
    std::map<String, std::unique_ptr<Way>> ways;            ///< by address and port
    std::vector<OscRow> all;
    bool on = false;

    juce::CriticalSection lock;
    std::vector<Arrived> arrived;
    void came (int port, const String& ip, const void*, size_t);
    Way& wayTo (const String& ip, int port);
    void tell (const OscRow&, const String& address, double value);

    std::map<String, float> sent;               ///< by line and address
    struct Turned { String ip; double at = 0; };
    std::map<automation::Target, Turned> turned;            ///< who last moved a control: it is not told to them again
    double allAt = 0, clockAt = 0, levelsAt = 0;

    struct { bool heard = false, running = false; double bpm = 0; int starts = 0; double beat = 0, at = -1.0e9; std::deque<double> offsets; } lead;
    void clockCame (const String& what, const Wish&, double at);
};
} // namespace nd
