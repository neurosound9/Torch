#include "Session.h"
#include "../core/Pads.h"
#include "../core/Routing.h"
#include "../net/RackFile.h"

using namespace juce;
using namespace nd;

/** Racks: presets, and the racks of Ableton Live. */

bool Session::isRack (const File& f)            { return f.hasFileExtension ("adg") || f.hasFileExtension (rackFile::extension); }

File Session::rackFolder() const
{
    const File chosen (preference ("rackFolder"));
    return chosen.isDirectory() ? chosen : ownProjects().getChildFile ("NeuroRack");
}

void Session::saveRack (const String& rack, const File& to)
{
    int missing = 0;
    const auto r = rackFile::write (to.withFileExtension (rackFile::extension), doc(), rack, [this] (const String& n) { return shared->files().fileFor (n); }, &missing);
    if (r.failed())
        return showMessage (r.getErrorMessage().toUpperCase());
    showMessage (missing > 0 ? "SAVED, BUT " + String (missing) + " FILE(S) ARE STILL ON THEIR WAY AND NOT IN IT" : "SAVED " + to.getFileNameWithoutExtension().toUpperCase() + " WITH ITS SOUNDS");
}

void Session::loadRack (const File& file, const String& rack)
{
    if (mayNot())
        return;
    const auto name = file.getFileNameWithoutExtension();
    const auto done = [this, name, rack]
    {
        showMessage (rack.isNotEmpty() ? name.toUpperCase() + " LOADED. UNDO BRINGS THE OLD PADS BACK" : "IMPORTED " + name.toUpperCase());
    };
    if (file.hasFileExtension ("adg"))
    {
        auto p = std::make_shared<ImportedProject>();
        if (! importing::readAbletonRack (file, *p))
            return showMessage ("THIS RACK OF ABLETON LIVE CANNOT BE READ");
        if (rack.isNotEmpty() && p->tracks.front().pads.empty())
            return showMessage ("THERE ARE NO PADS IN THIS RACK");
        return carryOver (p, "Ableton Live", rack);
    }

    auto from = std::make_shared<StoredProject>();
    // unpacked files live as long as somebody needs them
    const std::shared_ptr<File> folder (new File (File::createTempFile ("")), [] (File* f) { f->deleteRecursively(); delete f; });
    if (const auto r = rackFile::read (file, *folder, *from); r.failed())
        return showMessage (r.getErrorMessage().toUpperCase());

    edits::Wishes w;
    for (auto* t : from->doc.tracks())
        w.tracks.push_back ({ t->id, {}, {} });
    shareUnpacked (from, folder, "LOADING " + name.toUpperCase(), [this, from, w, rack, done] (auto& names)
    {
        const auto added = edits::takeOver (doc(), from->doc, w, names);
        const auto changes = rack.isEmpty() ? added : edits::intoRack (doc(), added, rack);
        if (changes.empty())
            return showMessage ("THERE IS NO RACK ANY MORE FOR THIS PRESET");
        perform (changes);
        done();
    });
}

void Session::shareUnpacked (std::shared_ptr<StoredProject> from, std::shared_ptr<File> folder, const String& title, std::function<void (const std::map<String, String>&)> done)
{
    Array<File> sounds;
    auto names = std::make_shared<std::map<String, String>>(), sources = std::make_shared<std::map<String, String>>();
    for (auto& [n, f] : from->files)
        if (this->folder().isHere (n))
            continue;
        else if (n.endsWith (".state"))
            (*names)[n] = client().addFile (f, ProjectFolder::Kind::plugins, "Preset.state");
        else
        {
            // a name that says something, instead of a long number
            auto title = f;
            for (auto& [id, e] : from->doc.all())
                if ((e.type == "insert" || e.type == "layer") && e.str ("sample") == n)
                    if (auto* pad = from->doc.find (e.parent()))
                    {
                        const auto better = folder->getChildFile (String (sounds.size())).getChildFile (File::createLegalFileName (pad->str ("name")) + f.getFileExtension());
                        if (better.getParentDirectory().createDirectory() && f.moveFileTo (better))
                            title = better;
                        break;
                    }
            sounds.add (title);
            (*sources)[title.getFullPathName()] = n;
        }
    share (sounds, [names, sources, folder, done] (auto shared)
    {
        for (auto& [path, n] : *sources)
            if (const auto s = shared.find (path); s != shared.end())
                (*names)[n] = s->second.name;
        std::erase_if (*names, [] (auto& n) { return n.second.isEmpty(); });
        done (*names);
    }, title);
}

//============================================================================== templates of tracks
File Session::templateFolder()
{
    const File chosen (preference ("templateFolder"));
    if (chosen.isDirectory())
        return chosen;
    const auto beside = folder().isOpen() ? folder().root().getSiblingFile ("Templates") : File();
    return beside.isDirectory() ? beside : ownProjects().getChildFile ("Templates");
}

Array<File> Session::templates()
{
    auto all = templateFolder().findChildFiles (File::findFiles, true);
    all.removeIf ([] (const File& f) { return ! f.hasFileExtension (trackFile::extension) && ! ImportedProject::isProject (f); });
    all.sort();
    return all;
}

Result Session::saveTemplate (const String& track, const File& to)
{
    int missing = 0;
    const auto r = trackFile::write (to, doc(), track, [this] (const String& n) { return shared->files().fileFor (n); }, &missing);
    if (r.wasOk() && missing > 0)
    {
        to.deleteFile();
        return Result::fail (String (missing) + " files of it are still on their way. Try again in a moment");
    }
    return r;
}

void Session::loadTemplate (const File& file, Arrival arrival)
{
    if (! file.hasFileExtension (trackFile::extension))
        return importProject (file, arrival);
    auto from = std::make_shared<StoredProject>();
    const std::shared_ptr<File> folder (new File (File::createTempFile ("")), [] (File* f) { f->deleteRecursively(); delete f; });
    if (const auto r = trackFile::read (file, *folder, *from); r.failed())
        return arrival.done (r.getErrorMessage(), {});
    edits::Wishes w;
    for (auto* t : from->doc.tracks())
        w.tracks.push_back ({ t->id, {}, {} });
    shareUnpacked (from, folder, "LOADING " + file.getFileNameWithoutExtension().toUpperCase(), [this, from, w, arrival] (auto& names)
    {
        perform (edits::takeOver (doc(), from->doc, w, names), arrival.step);
        arrival.done ({}, {});
    });
}
