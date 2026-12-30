#include "ExternalClock.h"

namespace nd
{
using Kind = ExternalClock::State::Kind;

void ExternalClock::reset()
{
    const juce::ScopedLock l (lock);
    leader = -1;
    lastHeard = -1.0e9;
    kind = Kind::none;
    running = ticked = false;
    ticks.clear();
    offsets.clear();
    count = -1;
    startBeat = 0;
    nextPiece = 0;
}

void ExternalClock::feed (int device, const juce::MidiMessage& m, double now)
{
    int hours, minutes, seconds, frames;
    juce::MidiMessage::SmpteTimecodeType type;
    const bool full = m.isFullFrame();
    const bool clock = m.isMidiClock() || m.isMidiStart() || m.isMidiStop() || m.isMidiContinue() || m.isSongPositionPointer();
    if (! clock && ! full && ! m.isQuarterFrame())
        return;

    const juce::ScopedLock l (lock);
    if (device != leader)
    {
        if (now - lastHeard < silence)
            return;
        reset();
        leader = device;
    }
    const auto wanted = clock ? Kind::clock : Kind::timecode;
    if (kind != wanted)
    {
        // who sends both means the clock: it knows the tempo
        if (kind == Kind::clock && now - lastHeard < silence)
            return;
        reset();
        leader = device;
        kind = wanted;
    }
    if (now - lastHeard > silence)
    {
        ticks.clear();
        offsets.clear();
        nextPiece = 0;
        if (kind == Kind::timecode || m.isMidiClock())
            running = running && kind == Kind::clock && now - lastHeard < 2 * silence;
    }
    lastHeard = now;

    if (m.isMidiClock())
        tick (now);
    else if (m.isMidiStart())
    {
        startBeat = 0;
        count = -1;
        running = true;
        ++starts;
    }
    else if (m.isMidiContinue())
    {
        if (! running)
        {
            startBeat += (double) juce::jmax<juce::int64> (0, count + 1) / 24;
            count = -1;
        }
        running = true;
        ++starts;
    }
    else if (m.isMidiStop())
    {
        startBeat += (double) juce::jmax<juce::int64> (0, count + 1) / 24;
        count = -1;
        running = false;
        ++starts;
    }
    else if (m.isSongPositionPointer())
    {
        startBeat = m.getSongPositionPointerMidiBeat() / 4.0;
        count = -1;
        ++starts;
    }
    else if (full)
    {
        m.getFullFrameParameters (hours, minutes, seconds, frames, type);
        offsets.clear();
        nextPiece = 0;
        running = false;
        ++starts;
        timecodeAt (secondsOf (hours, minutes, seconds, frames, (int) type), now);
    }
    else
        quarterFrame (m.getQuarterFrameSequenceNumber(), m.getQuarterFrameValue(), now);
}

void ExternalClock::tick (double now)
{
    // where it should have come. Several strange ones in a row are a new tempo
    if (ticks.size() > 6)
    {
        const auto l = line();
        const auto step = 1 / l.slope;
        const auto due = ticks.back() + (l.value - (double) (ticks.size() - 1)) * -step + step;
        strange = std::abs (now - due) > juce::jmax (4.0, step * 0.3) ? strange + 1 : 0;
        if (strange >= 4)
        {
            while (ticks.size() > 3)
                ticks.pop_front();
            strange = 0;
        }
    }
    ticked = true;
    ticks.push_back (now);
    if (ticks.size() > longest)
        ticks.pop_front();
    if (running)
        ++count;
}

/** The number of the tick, by time: least squares. */
ExternalClock::Line ExternalClock::line() const
{
    const auto n = (double) ticks.size();
    double st = 0, si = 0, stt = 0, sti = 0;
    const auto zero = ticks.back();
    for (size_t i = 0; i < ticks.size(); ++i)
    {
        const auto t = ticks[i] - zero;
        st += t;
        si += (double) i;
        stt += t * t;
        sti += t * (double) i;
    }
    const auto below = n * stt - st * st;
    if (below <= 0)
        return { 1.0, n - 1 };
    const auto slope = (n * sti - st * si) / below;
    return { juce::jmax (1.0e-6, slope), (si - slope * st) / n };
}

double ExternalClock::secondsOf (int hours, int minutes, int seconds, int frames, int type)
{
    // whole hours are only a number for the tape: a song usually begins at 01:00:00:00
    juce::ignoreUnused (hours);
    const double rates[] { 24, 25, 30000.0 / 1001, 30 };
    const auto rate = rates[type & 3];
    const auto whole = juce::roundToInt (rate);
    auto all = (minutes * 60 + seconds) * whole + frames;
    if ((type & 3) == 2)            // drop frame leaves out two numbers each minute, except each tenth
        all -= 2 * (minutes - minutes / 10);
    return all / rate;
}

void ExternalClock::quarterFrame (int piece, int value, double now)
{
    if (piece != nextPiece)
    {
        nextPiece = 0;
        if (piece != 0)
            return;
    }
    pieces[piece] = value;
    nextPiece = (piece + 1) % 8;
    if (piece != 7)
        return;
    const auto two = [&] (int i) { return pieces[i] | (pieces[i + 1] << 4); };
    const auto type = (pieces[7] >> 1) & 3;
    const double rates[] { 24, 25, 30000.0 / 1001, 30 };
    // the first of the eight pieces came when the time was that: seven quarters of a frame ago
    if (! running)
        ++starts;
    running = true;
    timecodeAt (secondsOf (two (6) & 31, two (4) & 63, two (2) & 63, two (0) & 31, type) + 1.75 / rates[type], now);
}

void ExternalClock::timecodeAt (double seconds, double now)
{
    const auto offset = seconds * 1000 - now;
    if (! offsets.empty() && std::abs (offset - offsets.back()) > 60)
    {
        offsets.clear();
        ++starts;
    }
    offsets.push_back (offset);
    if (offsets.size() > 30)
        offsets.pop_front();
}

ExternalClock::State ExternalClock::at (double now) const
{
    const juce::ScopedLock l (lock);
    State s;
    s.starts = starts;
    if (kind == Kind::none || (kind == Kind::clock && running && ! ticked))
    {
        s.kind = kind;          // it only says start and stop: silence means nothing
        s.running = running;
        s.at = startBeat;
        return s;
    }
    if (now - lastHeard > (kind == Kind::timecode && running ? 200 : 600000))
        return s;               // a machine that stands still may say nothing for a long time
    s.kind = kind;
    if (kind == Kind::timecode)
    {
        s.running = running;
        double sum = 0;
        for (auto o : offsets)
            sum += o;
        if (! offsets.empty())
            s.at = juce::jmax (0.0, (sum / (double) offsets.size() + (running ? now : lastHeard)) / 1000);
        return s;
    }

    const bool ticking = ! ticks.empty() && now - ticks.back() < silence;
    s.running = running && (ticking || ! ticked);
    s.at = startBeat + (double) juce::jmax<juce::int64> (0, count) / 24;
    if (ticks.size() > 6 && ticking)
    {
        const auto line_ = line();
        if (ticks.size() >= 24)
            s.bpm = line_.slope * 60000 / 24;
        // the newest tick is number "count"; the line knows better when it should have come
        if (s.running && count >= 0)
            s.at = juce::jmax (0.0, startBeat + ((double) count + line_.value - (double) (ticks.size() - 1) + line_.slope * (now - ticks.back())) / 24);
    }
    return s;
}

double ExternalClock::tidy (double bpm)
{
    for (auto step : { 1.0, 0.5, 0.1 })
        if (const auto near_ = std::round (bpm / step) * step; std::abs (bpm - near_) < bpm * 0.0002)
            return near_;
    return std::round (bpm * 100) / 100;
}
} // namespace nd
