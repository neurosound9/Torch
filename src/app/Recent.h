#pragma once
#include <juce_data_structures/juce_data_structures.h>

/** The projects this person opened or joined, newest first. Kept in the personal settings. */
struct RecentProject
{
    juce::String title;
    juce::File file;                ///< the project file on this computer: of somebody else's project it is a copy
    juce::String invite;            ///< set if a colleague hosts it
    juce::int64 opened = 0;         ///< ms since 1970
    int missing = -1;               ///< how many files of a colleague's project have not arrived here yet. -1: not known

    static std::vector<RecentProject> load (juce::PropertiesFile& p)
    {
        std::vector<RecentProject> out;
        const auto all = juce::JSON::parse (p.getValue ("recent"));
        if (auto* a = all.getArray())
            for (auto& v : *a)
                if (const auto path = v["file"].toString(); juce::File::isAbsolutePath (path))
                    out.push_back ({ v["title"].toString(), juce::File (path), v["invite"].toString(), (juce::int64) v["opened"], (int) v.getProperty ("missing", -1) });
        return out;
    }

    static void save (juce::PropertiesFile& p, const std::vector<RecentProject>& all)
    {
        juce::Array<juce::var> a;
        for (auto& r : all)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("title", r.title);
            o->setProperty ("file", r.file.getFullPathName());
            o->setProperty ("invite", r.invite);
            o->setProperty ("opened", r.opened);
            o->setProperty ("missing", r.missing);
            a.add (juce::var (o));
        }
        p.setValue ("recent", juce::JSON::toString (juce::var (a), true));
        p.saveIfNeeded();
    }

    static void add (juce::PropertiesFile& p, RecentProject r)
    {
        auto all = load (p);
        // a copy that was opened without the colleague is still theirs
        for (auto& o : all)
            if (o.file == r.file)
            {
                if (r.invite.isEmpty())
                    r.invite = o.invite;
                if (r.missing < 0)
                    r.missing = o.missing;
            }
        all.erase (std::remove_if (all.begin(), all.end(), [&] (auto& o) { return o.file == r.file; }), all.end());
        r.opened = juce::Time::currentTimeMillis();
        all.insert (all.begin(), std::move (r));
        if (all.size() > 30)
            all.resize (30);
        save (p, all);
    }

    static void setMissing (juce::PropertiesFile& p, const juce::File& file, int missing)
    {
        auto all = load (p);
        for (auto& r : all)
            if (r.file == file && std::exchange (r.missing, missing) != missing)
                return save (p, all);
    }

    static void remove (juce::PropertiesFile& p, const juce::File& file)
    {
        auto all = load (p);
        all.erase (std::remove_if (all.begin(), all.end(), [&] (auto& o) { return o.file == file; }), all.end());
        save (p, all);
    }
};
