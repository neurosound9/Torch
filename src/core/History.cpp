#include "History.h"

namespace nd
{
/** A number that has been in a file may be different in its last digit. */
static bool same (const var& a, const var& b)
{
    if (a.isDouble() || b.isDouble())
        return std::abs ((double) a - (double) b) <= 1.0e-9 * std::max (1.0, std::abs ((double) a));
    return a == b;
}

UndoStep UndoStep::of (const Document& before, const Transaction& t)
{
    UndoStep s;
    s.inverse = before.inverseOf (t);

    auto after = before;
    after.apply (t);

    // What came and went within this one step never was in the project, so it does not come back either.
    std::erase_if (s.inverse, [&] (const Change& c) { return before.find (c.id) == nullptr && after.find (c.id) == nullptr; });

    for (auto& c : t.changes)
        if (c.kind == Change::Kind::set || c.type == "param")
            if (auto* e = after.find (c.id))
                for (auto& [k, v] : c.props)
                    if (auto i = e->props.find (k); i != e->props.end())
                        s.written[{ c.id, k }] = i->second;
    return s;
}

Changes UndoStep::takeBack (const Document& now, const String& author) const
{
    Changes out;
    for (auto& c : inverse)
    {
        auto* e = now.find (c.id);

        if (c.kind == Change::Kind::add)
        {
            if (e == nullptr)
                out.push_back (c);
        }
        else if (c.kind == Change::Kind::set)
        {
            // An item that this very step brings back is not there yet. The step may have changed it before it took it away.
            if (e == nullptr)
            {
                for (auto& a : out)
                    if (a.kind == Change::Kind::add && a.id == c.id)
                        for (auto& [k, v] : c.props)
                            a.props[k] = v;
                continue;
            }

            Props mine;
            for (auto& [k, v] : c.props)
                if (auto w = written.find ({ c.id, k }); w != written.end() && same (e->props.at (k), w->second))
                    mine[k] = v;
            if (! mine.empty())
                out.push_back (Change::set (c.id, mine));
        }
        else if (e != nullptr)
        {
            // a knob that somebody has turned again since
            if (auto w = written.find ({ c.id, "value" }); w != written.end() && e->type == "param" && ! same (e->props.at ("value"), w->second))
                continue;

            bool othersInside = false;
            std::vector<const Entity*> queue { e };
            while (! queue.empty() && ! othersInside)
            {
                auto* x = queue.back();
                queue.pop_back();
                othersInside = x->author != author;
                for (auto* child : now.childrenOf (x->id))
                    queue.push_back (child);
            }
            if (! othersInside)
                out.push_back (c);
        }
    }
    return out;
}

//==============================================================================
void History::record (const Document& before, const Transaction& t, const String& mergeKey)
{
    Step s { UndoStep::of (before, t), mergeKey, { t.uid } };
    undone.clear();
    ++changes;

    if (mergeKey.isNotEmpty() && ! done.empty() && done.back().mergeKey == mergeKey)
    {
        // keep the oldest "before" values, remember the newest "after" values
        auto& step = done.back().undo;
        Changes more;
        for (auto c : s.undo.inverse)
        {
            if (c.kind == Change::Kind::set)
            {
                for (auto i = c.props.begin(); i != c.props.end();)
                    i = step.written.count ({ c.id, i->first }) != 0 ? c.props.erase (i) : std::next (i);
                if (c.props.empty())
                    continue;
            }
            more.push_back (c);         // something this gesture had not touched before
        }
        step.inverse.insert (step.inverse.begin(), more.begin(), more.end());

        for (auto& [k, v] : s.undo.written)
            done.back().undo.written[k] = v;
        done.back().uids.insert (t.uid);
        return;
    }

    done.push_back (std::move (s));
    if (done.size() > 500)
        done.erase (done.begin());
}

//==============================================================================
var History::toVar() const
{
    constexpr size_t mostSteps = 200, mostChanges = 20000;
    const auto listOf = [&] (const std::vector<Step>& from)
    {
        // from the newest one back
        juce::Array<var> list;
        size_t total = 0;
        for (auto s = from.rbegin(); s != from.rend() && (size_t) list.size() < mostSteps; ++s)
        {
            total += s->undo.inverse.size() + s->undo.written.size();
            if (total > mostChanges)
                break;
            juce::Array<var> inverse, written, uids;
            for (auto& c : s->undo.inverse)
                inverse.add (c.toVar());
            for (auto& [where, value] : s->undo.written)
                written.add (juce::Array<var> { where.first, where.second, value });
            for (auto& u : s->uids)
                uids.add (u);
            auto* o = new juce::DynamicObject();
            o->setProperty ("inverse", inverse);
            o->setProperty ("written", written);
            o->setProperty ("uids", uids);
            list.insert (0, o);
        }
        return list;
    };
    auto* o = new juce::DynamicObject();
    o->setProperty ("done", listOf (done));
    o->setProperty ("undone", listOf (undone));
    return o;
}

History History::fromVar (const var& v)
{
    History h;
    for (auto [list, key] : { std::pair (&h.done, "done"), std::pair (&h.undone, "undone") })
        if (auto* steps = v[key].getArray())
            for (auto& s : *steps)
            {
                Step step;
                bool good = true;
                if (auto* inverse = s["inverse"].getArray())
                    for (auto& c : *inverse)
                    {
                        Change change;
                        good = good && Change::fromVar (c, change);
                        step.undo.inverse.push_back (std::move (change));
                    }
                if (auto* written = s["written"].getArray())
                    for (auto& w : *written)
                        step.undo.written[{ w[0].toString(), w[1].toString() }] = w[2];
                if (auto* uids = s["uids"].getArray())
                    for (auto& u : *uids)
                        step.uids.insert (u.toString());
                if (good && ! step.undo.inverse.empty() && ! step.uids.empty())
                    list->push_back (std::move (step));
            }
    return h;
}

void History::forget (const String& uid)
{
    ++changes;
    for (auto* list : { &done, &undone })
        for (auto i = list->begin(); i != list->end();)
        {
            i->uids.erase (uid);
            if (i->uids.empty())    i = list->erase (i);
            else                    ++i;
        }
}

Changes History::step (const Document& now, const String& user, std::vector<Step>& from, std::vector<Step>& to)
{
    while (! from.empty())
    {
        const auto s = std::move (from.back());
        from.pop_back();

        if (auto out = s.undo.takeBack (now, user); ! out.empty())
        {
            to.push_back ({ UndoStep::of (now, { "undo", user, out }), {}, s.uids });
            return out;
        }
        // everything in this step was overtaken by others: go on to the previous one
    }
    return {};
}
} // namespace nd
