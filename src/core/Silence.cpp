#include "Silence.h"
#include "Warp.h"
#include <juce_audio_basics/juce_audio_basics.h>

namespace nd::silence
{
using edits::Span;

std::vector<Span> loudParts (const std::vector<float>& peaks, double from, double step, const Settings& s)
{
    const auto limit = juce::Decibels::decibelsToGain (s.threshold, -120.0);
    const auto end = from + step * (double) peaks.size();
    std::vector<Span> sound;
    for (size_t i = 0; i < peaks.size(); ++i)
    {
        if (peaks[i] <= limit)
            continue;
        const Span here { from + step * (double) i, from + step * (double) (i + 1) };
        if (! sound.empty() && here.start - sound.back().end < s.shortest)
            sound.back().end = here.end;
        else
            sound.push_back (here);
    }

    std::vector<Span> out;
    for (size_t i = 0; i < sound.size(); ++i)
    {
        // silence at the edges of the clip counts as well, if it is long enough
        Span p { sound[i].start - s.before, sound[i].end + s.after };
        if (i == 0 && sound[i].start - from < s.shortest)                       p.start = from;
        if (i + 1 == sound.size() && end - sound[i].end < s.shortest)           p.end = end;
        p = { juce::jmax (from, p.start), juce::jmin (end, p.end) };
        if (! out.empty() && p.start <= out.back().end)
            out.back().end = p.end;
        else
            out.push_back (p);
    }
    return out;
}

double suggestedThreshold (const std::vector<float>& peaks)
{
    // absolute silence says nothing about the room
    std::vector<double> db;
    for (auto p : peaks)
        if (p > 1.0e-5f)
            db.push_back (juce::Decibels::gainToDecibels ((double) p, -100.0));
    if (db.empty())
        return Settings().threshold;
    std::sort (db.begin(), db.end());
    const auto at = [&] (double part) { return db[(size_t) (part * (double) (db.size() - 1))]; };
    const auto room = at (0.1), music = at (0.95);
    // if it is loud all the time, there is no room to be heard
    const auto between = music - room < 15 ? music - 40 : room + (music - room) * 0.35;
    return std::round (juce::jlimit (-72.0, -18.0, between));
}

Changes strip (const Document& d, const String& id, const std::vector<Span>& loud, std::set<String>* pieces)
{
    auto* c = d.find (id);
    if (c == nullptr || c->type != "audio")
        return {};

    const auto pins = warp::pinsOf (*c);
    const auto from = c->num ("offset"), to = from + c->num ("length");
    std::vector<Span> parts;        // clip seconds
    for (auto& l : loud)
        if (const Span p { juce::jmax (from, warp::timeAt (pins, l.start)), juce::jmin (to, warp::timeAt (pins, l.end)) }; p.length() > fade * 2)
            parts.push_back (p);

    if (parts.empty())
        return { Change::del (id) };
    const auto isEdge = [] (double a, double b) { return std::abs (a - b) < edits::shortest; };
    if (parts.size() == 1 && isEdge (parts[0].start, from) && isEdge (parts[0].end, to))
    {
        if (pieces != nullptr)
            pieces->insert (id);
        return {};
    }

    Changes out;
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const auto& part = parts[i];
        auto p = c->props;
        p["offset"] = part.start;
        p["length"] = part.length();
        const bool first = isEdge (part.start, from), last = isEdge (part.end, to);
        if (! first)
        {
            p["start"] = edits::secondsToBeats (d, warp::secondsAt (d, *c, part.start));
            p["fadeIn"] = fade;  p["curveIn"] = 0;  p["centreIn"] = 0.5;
        }
        if (! last)
        {
            p["fadeOut"] = fade; p["curveOut"] = 0; p["centreOut"] = 0.5;
        }
        p["fadeIn"] = juce::jmin ((double) p["fadeIn"], part.length() / 2);
        p["fadeOut"] = juce::jmin ((double) p["fadeOut"], part.length() / 2);
        const auto piece = i == 0 ? id : newId();
        if (i == 0)
        {
            p.erase ("parent");
            out.push_back (Change::set (id, p));
        }
        else
            out.push_back (Change::add (piece, "audio", p));
        if (pieces != nullptr)
            pieces->insert (piece);
    }
    return out;
}
} // namespace nd::silence
