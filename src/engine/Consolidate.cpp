#include "Consolidate.h"
#include "../core/Fade.h"
#include "../core/Warp.h"
#include "ClipEq.h"
#include "Lossless.h"
#include "../net/Wire.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd::consolidate
{
namespace
{
constexpr int block = 65536;
constexpr double longest = 6 * 3600;

/** One piece while the file is being written, from the front to the back. */
struct Voice
{
    const Piece* piece = nullptr;
    std::unique_ptr<juce::AudioFormatReader> reader;
    juce::int64 from = 0, to = 0, next = 0;         // samples of the new file; the next one of the sound
    double ratio = 1;
    std::unique_ptr<ClipEqualiser> eq;
    std::array<juce::LagrangeInterpolator, 2> change;

    void add (juce::AudioBuffer<float>& out, juce::int64 start, double rate)
    {
        const auto first = juce::jmax (start, from), last = juce::jmin (start + out.getNumSamples(), to);
        const auto n = (int) (last - first);
        if (n <= 0)
            return;
        juce::AudioBuffer<float> mine (2, n);
        mine.clear();
        if (ratio == 1.0)
        {
            reader->read (&mine, 0, n, next, true, true);
            next += n;
        }
        else
        {
            juce::AudioBuffer<float> in (2, (int) std::ceil (n * ratio) + 8);
            in.clear();
            reader->read (&in, 0, in.getNumSamples(), next, true, true);
            int used = 0;
            for (int c = 0; c < 2; ++c)
                used = change[(size_t) c].process (ratio, in.getReadPointer (c), mine.getWritePointer (c), n);
            next += used;
        }
        if (eq != nullptr)
            eq->process (mine, 0, n);
        if (piece->side > 0)
            mine.copyFrom (2 - piece->side, 0, mine, piece->side - 1, 0, n);
        const auto level = juce::Decibels::decibelsToGain (piece->gain, -200.0);
        for (int i = 0; i < n; ++i)
        {
            const auto t = (double) (first - from + i) / rate;
            auto g = level;
            if (piece->fadeIn > 0)      g *= fades::gainAt (t / piece->fadeIn, piece->curveIn, piece->centreIn);
            if (piece->fadeOut > 0)     g *= fades::gainAt ((piece->length - t) / piece->fadeOut, piece->curveOut, piece->centreOut);
            for (int c = 0; c < out.getNumChannels(); ++c)
                out.addSample (c, (int) (first - start) + i, (float) (mine.getSample (c, i) * g));
        }
    }
};

/** -1 if it did not work, otherwise the highest peak. */
double render (const Recipe& r, const std::map<String, juce::File>& files, const juce::File& target, int bits, const std::function<bool()>& goOn)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::vector<std::unique_ptr<Voice>> voices;
    double rate = 0;
    int channels = 1;
    for (auto& p : r.pieces)
    {
        const auto f = files.find (p.sound);
        auto v = std::make_unique<Voice>();
        v->piece = &p;
        v->reader.reset (f != files.end() ? formats.createReaderFor (f->second) : nullptr);
        if (v->reader == nullptr || v->reader->sampleRate <= 0)
            return -1;
        rate = juce::jmax (rate, v->reader->sampleRate);
        channels = juce::jmax (channels, p.side > 0 ? 1 : juce::jmin (2, (int) v->reader->numChannels));
        voices.push_back (std::move (v));
    }
    if (rate <= 0)
        return -1;
    for (auto& v : voices)
    {
        v->from = std::llround (v->piece->at * rate);
        v->to = std::llround ((v->piece->at + v->piece->length) * rate);
        v->next = std::llround (v->piece->offset * v->reader->sampleRate);
        v->ratio = v->reader->sampleRate / rate;
        if (v->from < 0)                        // it begins before the stretch, and so may its fade
            v->next += std::llround ((double) -v->from * v->ratio);
        if (const auto eq = ClipEq::read (v->piece->eq); ! eq.doesNothing())
        {
            v->eq = std::make_unique<ClipEqualiser>();
            v->eq->prepare (rate);
            v->eq->set (eq);
        }
    }

    target.deleteFile();
    auto stream = std::make_unique<juce::FileOutputStream> (target);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> out (stream->openedOk() ? wav.createWriterFor (stream.get(), rate, (unsigned int) channels, bits, {}, 0) : nullptr);
    if (out == nullptr)
        return -1;
    stream.release();
    double peak = 0;
    const auto all = (juce::int64) std::llround (r.seconds * rate);
    for (juce::int64 at = 0; at < all; at += block)
    {
        if (! goOn())
            return -1;
        juce::AudioBuffer<float> b (channels, (int) juce::jmin ((juce::int64) block, all - at));
        b.clear();
        for (auto& v : voices)
            v->add (b, at, rate);
        peak = juce::jmax (peak, (double) b.getMagnitude (0, b.getNumSamples()));
        if (! out->writeFromAudioSampleBuffer (b, 0, b.getNumSamples()))
            return -1;
    }
    return peak;
}
}

String Recipe::toText() const
{
    juce::Array<juce::var> list;
    for (auto& p : pieces)
        list.add (message ("piece", { { "sound", p.sound }, { "at", p.at }, { "offset", p.offset }, { "length", p.length }, { "gain", p.gain }, { "eq", p.eq },
                                      { "fadeIn", p.fadeIn }, { "fadeOut", p.fadeOut }, { "centreIn", p.centreIn }, { "centreOut", p.centreOut },
                                      { "curveIn", p.curveIn }, { "curveOut", p.curveOut }, { "side", p.side } }));
    return juce::JSON::toString (message ("recipe", { { "seconds", seconds }, { "title", title }, { "pieces", list } }), true);
}

Recipe Recipe::read (const String& text)
{
    Recipe r;
    const auto v = juce::JSON::parse (text);
    const auto number = [] (const juce::var& x, double least, double most) { const auto d = (double) x; return std::isfinite (d) ? juce::jlimit (least, most, d) : least; };
    r.seconds = number (v["seconds"], 0, longest);
    r.title = v["title"].toString().substring (0, 200);
    if (auto* list = v["pieces"].getArray(); list != nullptr && list->size() <= 100000)
        for (auto& x : *list)
        {
            Piece p;
            p.sound = x["sound"].toString();
            if (! Document::isValidSharedFile (p.sound) && ! warp::isMade (p.sound))
                return {};
            p.at = number (x["at"], -longest, longest);
            p.offset = number (x["offset"], 0, 1.0e6);
            p.length = number (x["length"], 0, longest);
            p.gain = number (x["gain"], -60, 24);
            p.eq = x["eq"].toString();
            p.fadeIn = number (x["fadeIn"], 0, longest);
            p.fadeOut = number (x["fadeOut"], 0, longest);
            p.centreIn = number (x["centreIn"], 0.05, 0.95);
            p.centreOut = number (x["centreOut"], 0.05, 0.95);
            p.curveIn = juce::jlimit (0, 3, (int) x["curveIn"]);
            p.curveOut = juce::jlimit (0, 3, (int) x["curveOut"]);
            p.side = juce::jlimit (0, 2, (int) x["side"]);
            r.pieces.push_back (std::move (p));
        }
    return r;
}

/** Cuts the clips at both ends, so that every one of them lies inside or outside. */
static Changes cutAtEnds (Document& scratch, const String& lane, edits::Span span)
{
    Changes out;
    for (auto at : { span.start, span.end })
    {
        const auto c = edits::cutLane (scratch, lane, edits::secondsToBeats (scratch, at));
        scratch.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    }
    return out;
}

static std::vector<const Entity*> inside (const Document& d, const String& lane, const char* type, edits::Span span)
{
    std::vector<const Entity*> out;
    for (auto* c : d.childrenOfType (lane, type))
        if (const auto s = edits::spanOf (d, *c); (s.start + s.end) / 2 > span.start && (s.start + s.end) / 2 < span.end)
            out.push_back (c);
    std::stable_sort (out.begin(), out.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    return out;
}

Recipe recipeFor (const Document& d, const String& playlist, edits::Span span)
{
    Recipe r;
    r.seconds = span.end - span.start;
    auto all = d.childrenOfType (playlist, "audio");
    std::stable_sort (all.begin(), all.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    for (auto* c : all)
    {
        const auto s = edits::spanOf (d, *c);
        if (s.end <= span.start + 1.0e-6 || s.start >= span.end - 1.0e-6)
            continue;
        if (r.title.isEmpty())
            r.title = c->str ("name");
        if (c->flag ("muted"))
            continue;
        const auto sound = warp::soundOf (d, *c);
        r.pieces.push_back ({ sound.file, s.start - span.start, sound.offset, c->num ("length"), c->num ("gain"), c->num ("fadeIn"), c->num ("fadeOut"),
                              c->num ("centreIn"), c->num ("centreOut"), (int) c->num ("curveIn"), (int) c->num ("curveOut"), c->str ("eq"), (int) c->num ("side") });
    }
    // from the text, as everybody else reads it: not one digit may be different
    return Recipe::read (r.toText());
}

String make (const Recipe& r, const std::map<String, juce::File>& files, ProjectFolder& project, const String& wanted, const std::function<bool()>& goOn)
{
    const juce::TemporaryFile wav (".wav"), flac (".flac");
    auto peak = render (r, files, wav.getFile(), 24, goOn);
    if (peak > 1)                           // louder than a file of whole numbers can be
        peak = render (r, files, wav.getFile(), 32, goOn);
    if (peak < 0)
        return {};
    const auto file = lossless::toFlac (wav.getFile(), flac.getFile()) ? flac.getFile() : wav.getFile();
    if (wanted.isNotEmpty() && juce::SHA256 (file).toHexString() != wanted.upToFirstOccurrenceOf (".", false, false))
        return {};
    return project.import (file, ProjectFolder::Kind::audio, r.title + file.getFileExtension());
}

Changes replace (const Document& d, const String& playlist, edits::Span span, const String& file, const String& title, const String& clip)
{
    auto scratch = d;
    auto out = cutAtEnds (scratch, playlist, span);
    for (auto* c : inside (scratch, playlist, "audio", span))
        out.push_back (Change::del (c->id));
    const auto length = span.end - span.start;
    out.push_back (Change::add (clip, "audio", { { "parent", playlist }, { "name", title }, { "file", file }, { "start", edits::secondsToBeats (d, span.start) }, { "length", length }, { "source", length } }));
    return out;
}

Changes joinNotes (const Document& d, const String& lane, edits::Span span, String& clip)
{
    auto scratch = d;
    auto out = cutAtEnds (scratch, lane, span);
    const auto all = inside (scratch, lane, "midi", span);
    const auto first = std::find_if (all.begin(), all.end(), [] (auto* c) { return ! c->flag ("muted"); });
    if (first == all.end())
        return {};
    clip = (*first)->id;
    const auto from = edits::secondsToBeats (d, span.start), to = edits::secondsToBeats (d, span.end);
    for (auto* c : all)
    {
        if (! c->flag ("muted"))
            for (auto* n : scratch.childrenOf (c->id))
            {
                const auto at = n->num ("start"), end = c->num ("length");
                if (at >= end - 1.0e-9)
                {
                    out.push_back (Change::del (n->id));            // it was behind the end and could not be heard
                    continue;
                }
                const auto by = c->num ("start") - from;
                Props p { { "parent", clip }, { "start", juce::jmax (0.0, at + by) } };
                if (n->type == "note")
                {
                    p["length"] = juce::jmin (n->num ("length"), end - at);
                    if (n->num ("was") >= 0)
                        p["was"] = juce::jmax (0.0, n->num ("was") + by);
                }
                out.push_back (Change::set (n->id, p));
            }
        if (c->id != clip)
            out.push_back (Change::del (c->id));
    }
    out.push_back (Change::set (clip, { { "start", from }, { "length", to - from } }));
    return out;
}
} // namespace nd::consolidate
