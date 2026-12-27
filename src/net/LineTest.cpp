#include "LineTest.h"
#include "Transfer.h"

namespace nd::lineTest
{
namespace
{
constexpr double span = 3000;               // ms, for each of the four parts
constexpr juce::int64 mostBytes = 256 << 20;
constexpr size_t frame = 1 << 15;

/** Bytes that nothing on the way can pack. */
struct Noise
{
    Noise() : bytes (frame * 8)     { juce::Random::getSystemRandom().fillBitsRandomly (bytes.getData(), bytes.getSize()); }
    juce::MemoryBlock bytes;
};

/** As much as goes through, for a while. */
bool flood (FrameSocket& s, const std::function<bool()>& goOn)
{
    const Noise noise;
    const auto start = monotonicMs();
    for (int i = 0; monotonicMs() - start < span; ++i)
        if (! goOn() || ! s.write (FrameKind::data, static_cast<const char*> (noise.bytes.getData()) + (size_t) (i % 8) * frame, frame))
            return false;
    return s.write (message ("end"));
}

/** Counts what arrives of it, without the first moment, in which a line only gets going. */
bool count (FrameSocket& s, const std::function<bool()>& goOn, double& rate)
{
    double first = 0, last = 0, all = 0, early = 0, earlyAt = 0;
    for (;;)
    {
        Frame f;
        if (! goOn() || ! s.read (f, 15000, frame * 2))
            return false;
        if (f.kind == FrameKind::json)
            break;
        last = monotonicMs();
        if (first <= 0)
            first = last;
        all += (double) f.payload.getSize();
        if (earlyAt <= 0 && last - first > 700)
        {
            earlyAt = last;
            early = all;
        }
    }
    const bool steady = earlyAt > 0 && last - earlyAt > 300;
    rate = steady ? (all - early) * 1000 / (last - earlyAt) : all * 1000 / juce::jmax (1.0, last - first);
    return true;
}

bool give (FrameSocket& s, juce::int64 size, const std::function<bool()>& goOn)
{
    const Noise noise;
    const auto length = (juce::int64) noise.bytes.getSize();
    Giving g { s, 0, size, [&] (juce::int64 at, void* to, int most)
               {
                   const auto from = at % length;
                   const auto n = (int) juce::jmin ((juce::int64) most, length - from);
                   std::memcpy (to, static_cast<const char*> (noise.bytes.getData()) + from, (size_t) n);
                   return n;
               }, goOn, [] { return Room(); }, [] (int, juce::int64) {}, {}, 0, {} };
    return g.run();
}

bool take (FrameSocket& s, juce::int64 size, const std::function<bool()>& goOn, double& rate)
{
    const juce::TemporaryFile temp (".part");
    const auto start = monotonicMs();
    double early = 0, earlyAt = 0;
    juce::int64 reached = 0;
    Taking t { s, temp.getFile(), 0, size, [&] (bool) { return goOn(); }, [&] (int, juce::int64 at)
               {
                   reached = at;
                   if (earlyAt <= 0 && monotonicMs() - start > 700)
                   {
                       earlyAt = monotonicMs();
                       early = (double) at;
                   }
               }, nullptr, [] { return Room(); } };
    if (! t.run())
        return false;
    const auto now = monotonicMs();
    const bool steady = earlyAt > 0 && now - earlyAt > 300;
    rate = steady ? ((double) reached - early) * 1000 / (now - earlyAt) : (double) reached * 1000 / juce::jmax (1.0, now - start);
    return true;
}

juce::int64 sizeFor (double rate)       { return juce::jlimit ((juce::int64) 65536, mostBytes, (juce::int64) (rate * span / 1000)); }
}

juce::var Result::toVar() const
{
    return message ("tested", { { "ok", ok }, { "ms", ms }, { "down", down }, { "up", up }, { "filesDown", filesDown }, { "filesUp", filesUp } });
}

Result Result::fromVar (const juce::var& v)
{
    const auto number = [&] (const char* name) { const auto x = (double) v[name]; return std::isfinite (x) ? juce::jlimit (0.0, 1.0e11, x) : 0.0; };
    return { v["ok"], number ("ms"), number ("down"), number ("up"), number ("filesDown"), number ("filesUp") };
}

std::optional<bool> answer (FrameSocket& s, const juce::var& m, const std::function<bool()>& goOn)
{
    const auto type = m["t"].toString();
    const auto size = juce::jlimit ((juce::int64) 1, mostBytes, (juce::int64) m["size"]);
    double rate = 0;
    if (type == "flood")
        return flood (s, goOn);
    if (type == "sink")
        return count (s, goOn, rate) && s.write (message ("rate", { { "rate", rate } }));
    if (type == "testGive")
        return give (s, size, goOn);
    if (type == "testTake")
        return take (s, size, goOn, rate) && s.write (message ("rate", { { "rate", rate } }));
    return {};
}

Result run (const ServerAddress& address, const std::function<bool()>& goOn)
{
    Result r;
    const auto s = address.connect (4000, [&] { return ! goOn(); });
    Frame f;
    if (s == nullptr || ! s->read (f, 5000, 65536))
        return r;
    if (! s->write (message ("hello", { { "version", protocolVersion }, { "role", "files" }, { "proof", proofOf (address.password, f.json()["challenge"].toString()) } }))
        || ! s->read (f, 5000, 65536) || f.json()["t"].toString() != "ready")
        return r;
    for (int i = 0; i < 8; ++i)
    {
        const auto start = monotonicMs();
        if (! s->write (message ("ping")) || ! s->read (f, 5000, 65536))
            return r;
        const auto took = monotonicMs() - start;
        r.ms = i == 0 ? took : juce::jmin (r.ms, took);
    }
    const auto told = [&] (double& rate)
    {
        if (! s->read (f, 20000, 65536))
            return false;
        rate = f.json()["rate"];
        return std::isfinite (rate);
    };
    r.ok = s->write (message ("flood")) && count (*s, goOn, r.down)
        && s->write (message ("sink")) && flood (*s, goOn) && told (r.up)
        && s->write (message ("testGive", { { "size", sizeFor (r.down) } })) && take (*s, sizeFor (r.down), goOn, r.filesDown)
        && s->write (message ("testTake", { { "size", sizeFor (r.up) } })) && give (*s, sizeFor (r.up), goOn) && told (r.filesUp);
    return r;
}
} // namespace nd::lineTest
