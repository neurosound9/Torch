#pragma once
#include "../engine/ShowFeed.h"

namespace nd
{
/** Tells other programs over OSC what TORCH does, and lets them steer it.

    /torch/play, /torch/record: 1 or 0. /torch/beat (quarter notes), /torch/seconds, /torch/bar, /torch/bpm
    /torch/track/1/name, volume (dB), pan (-1 to 1), mute, solo, rec, level (dB), note (number, velocity), cc (number, value), bend
    /torch/master/volume, level

    The same addresses are understood, apart from name, level and the notes, and /torch/stop and /torch/refresh. A track also goes by its name.
*/
class OscLink
{
public:
    struct Settings
    {
        bool receives = false, sends = false;
        int portIn = 9000, portOut = 9001;
        String address = "127.0.0.1";
        bool clock = true, mixer = true, levels = true, notes = true;
        bool operator== (const Settings&) const = default;
    };

    OscLink();
    ~OscLink();
    void setSettings (const Settings&);
    const Settings& settings() const            { return now; }
    /** Why nothing comes in or goes out, or empty. */
    String problem() const                      { return wrong; }

    /** What somebody wants: "play", "record", "beat", "bpm", "volume"... "track": number from 1 or name, "master", or empty. */
    struct Wish { String what, track; double value = 0; bool hasValue = false; };
    std::function<void (const Wish&)> onWish;

    /** On the message thread, many times a second. Only what has changed is sent, and everything once in a while. */
    void send (const std::vector<ShowFeed::Entry>&, const ShowFeed::Clock&, ShowFeed&);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    Settings now;
    String wrong;
    std::map<String, float> sent;
    double allAt = 0, clockAt = 0, levelsAt = 0;
};
} // namespace nd
