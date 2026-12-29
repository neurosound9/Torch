#pragma once
#include <juce_core/juce_core.h>
#include <functional>
#include <list>
#include <mutex>
#include <optional>

namespace nd
{
/** One file that comes from several people at once. Each of them is given a piece that keeps them busy for a few seconds, so
    whoever is faster gives more. What comes out is in order, as if it came from one. What somebody does not manage goes to the others.
    Times are in ms, sizes in bytes. From any thread. */
class Pieces
{
public:
    /** "out" gets the bytes one after the other; false ends it. */
    Pieces (juce::int64 from, juce::int64 size, std::function<bool (const void*, size_t)> out);

    struct Job { int id = 0; juce::int64 from = 0, to = 0; };
    /** The next piece for somebody who sends so fast (0: not known), while all together do "all". Nothing: there is nothing to do now, perhaps later. */
    std::optional<Job> take (double speed, double all, double now);
    /** The next bytes of a piece. False: somebody else does it now, or it is over. */
    bool arrived (int id, const void*, size_t, double now);
    /** What is missing of it goes back. */
    void failed (int id);

    bool isDone() const;
    /** Done, or it cannot be written. */
    bool isOver() const;
    juce::int64 has() const;                ///< all that has come, also what cannot be written yet

    static constexpr juce::int64 smallest = 256 << 10, biggest = 16 << 20, ahead = 96 << 20;
    static constexpr double lasts = 3000, patience = 6000;

private:
    struct Piece
    {
        int id = 0;                         ///< 0: nobody does it
        juce::int64 from = 0, to = 0, got = 0, out = 0;
        juce::MemoryBlock waits;            ///< from "out" to "got"
        double since = 0, last = 0;
    };
    mutable std::mutex lock;
    std::list<Piece> pieces;                ///< in order, without gaps, from the first byte that is not written yet to "next"
    juce::int64 next = 0;
    const juce::int64 size;
    std::function<bool (const void*, size_t)> out;
    int lastId = 0;
    bool broken = false;

    bool flush();
};
} // namespace nd
