#include "Pieces.h"

namespace nd
{
Pieces::Pieces (juce::int64 from, juce::int64 all, std::function<bool (const void*, size_t)> o) : next (from), size (all), out (std::move (o)) {}

std::optional<Pieces::Job> Pieces::take (double speed, double all, double now)
{
    const std::lock_guard<std::mutex> l (lock);
    if (broken)
        return {};
    const auto give = [&] (Piece& p) -> std::optional<Job>
    {
        p.id = ++lastId;
        p.since = p.last = now;
        return Job { p.id, p.from + p.got, p.to };
    };
    // what somebody did not get done is needed first
    for (auto& p : pieces)
        if (p.id == 0 && p.from + p.got < p.to)
            return give (p);

    const auto first = pieces.empty() ? next : pieces.front().from + pieces.front().out;
    if (next < size && next - first < ahead)
    {
        const auto left = size - next;
        auto most = speed > 0 ? speed * lasts / 1000 : (double) smallest * 2;
        // towards the end everybody gets so much that all finish together
        if (speed > 0 && all > speed)
            most = juce::jmin (most, (double) left * speed / all);
        auto length = juce::jlimit (smallest, biggest, (juce::int64) most);
        if (left - length < smallest)
            length = left;
        Piece p;
        p.from = next;
        p.to = next = next + length;
        pieces.push_back (std::move (p));
        return give (pieces.back());
    }

    // nothing is left to begin with: I may be faster than somebody who still works
    for (auto i = pieces.begin(); i != pieces.end(); ++i)
    {
        const auto left = i->to - i->from - i->got;
        if (left <= 0)
            continue;
        const auto took = now - i->since;
        const auto theirs = i->got > 0 && took > 0 ? (double) i->got / took : 0.0;      // in a ms
        const bool stands = now - i->last > patience;
        const bool slow = speed > 0 && took > 1500 && (double) left / juce::jmax (0.001, theirs) > 2 * (double) left * 1000 / speed + 1000;
        if (stands || slow)
            return give (*i);
    }
    return {};
}

bool Pieces::flush()
{
    while (! pieces.empty() && ! broken)
    {
        auto& p = pieces.front();
        if (p.waits.getSize() > 0)
        {
            broken = ! out (p.waits.getData(), p.waits.getSize());
            p.out += (juce::int64) p.waits.getSize();
            p.waits.reset();
        }
        if (p.from + p.out < p.to)
            break;
        pieces.pop_front();
    }
    return ! broken;
}

bool Pieces::arrived (int id, const void* data, size_t n, double now)
{
    const std::lock_guard<std::mutex> l (lock);
    for (auto i = pieces.begin(); i != pieces.end(); ++i)
        if (i->id == id)
        {
            n = (size_t) juce::jmin ((juce::int64) n, i->to - i->from - i->got);
            i->waits.append (data, n);
            i->got += (juce::int64) n;
            i->last = now;
            const bool goesOn = i->from + i->got < i->to;
            if (! goesOn)
                i->id = -1;
            if (i == pieces.begin() && ! flush())
                return false;
            return true;
        }
    return false;
}

void Pieces::failed (int id)
{
    const std::lock_guard<std::mutex> l (lock);
    for (auto& p : pieces)
        if (p.id == id)
            p.id = 0;
}

bool Pieces::isDone() const
{
    const std::lock_guard<std::mutex> l (lock);
    return ! broken && next >= size && pieces.empty();
}

bool Pieces::isOver() const
{
    const std::lock_guard<std::mutex> l (lock);
    return broken || (next >= size && pieces.empty());
}

juce::int64 Pieces::has() const
{
    const std::lock_guard<std::mutex> l (lock);
    auto n = next;
    for (auto& p : pieces)
        n -= p.to - p.from - p.got;
    return n;
}
} // namespace nd
