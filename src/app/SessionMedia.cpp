#include "Session.h"
#include "../core/Routing.h"
#include <juce_cryptography/juce_cryptography.h>

using namespace juce;
using namespace nd;

/** The files behind the clips: where they came from, bringing them in, finding lost ones, and clearing up.
    What is imported is always copied into the project, so what is left to do concerns the originals and what got lost. */

namespace
{
/** What a file and the clips that use it could be called on a disk. */
String nameOnly (const String& s)       { return s.trim().toLowerCase(); }

String countOf (int n, const char* what)    { return String (n) + " " + what + (n == 1 ? "" : "S"); }
}

std::set<String> Session::usedAudio() const
{
    std::set<String> out;
    for (auto& [id, e] : doc().all())
        if (const auto f = e.type == "audio" ? e.str ("file") : String(); f.isNotEmpty())
            out.insert (f);
    return out;
}

std::vector<String> Session::missingAudio() const
{
    std::vector<String> out;
    for (auto& f : usedAudio())
        if (! shared->files().isHere (f))
            out.push_back (f);
    return out;
}

std::vector<String> Session::unusedAudio()
{
    std::set<String> used;
    for (auto& [id, e] : doc().all())
        for (auto* key : { "file", "state", "origin", "sample", "frozen" })
            if (const auto f = e.str (key); f.isNotEmpty())
                used.insert (f);
    std::vector<String> out;
    for (auto& f : folder().all (ProjectFolder::Kind::audio))
        if (used.count (f) == 0)
            out.push_back (f);
    return out;
}

void Session::keepOrigins (const std::map<String, ImportedProject::Shared>& imported)
{
    std::vector<std::pair<String, File>> all;
    for (auto& [path, s] : imported)
        all.emplace_back (s.name, File (path));
    folder().addOrigins (all);
}

/** Puts files where others are missing. The same sound comes back by itself, another one takes its place in the clips. */
void Session::relink (std::map<String, File> found, std::function<void (int back)> done)
{
    Array<File> files;
    for (auto& [name, f] : found)
        files.add (f);
    share (files, [this, found, done] (auto made)
    {
        keepOrigins (made);
        Changes out;
        int back = 0;
        for (auto& [name, f] : found)
        {
            const auto s = made.find (f.getFullPathName());
            if (s == made.end())
                continue;
            ++back;
            if (s->second.name != name)
                for (auto& [id, e] : doc().all())
                    if (e.type == "audio" && e.str ("file") == name)
                        out.push_back (Change::set (id, { { "file", s->second.name }, { "source", s->second.seconds } }));
        }
        perform (out);
        wavesReady = false;
        sync();
        sendChangeMessage();
        if (done)
            done (back);
    }, "COPYING INTO THE PROJECT...");
}

void Session::copyMedia()
{
    const auto missing = missingAudio();
    if (missing.empty())
        return showMessage ("ALL MEDIA IS IN THE PROJECT FOLDER ALREADY", 6000);
    std::map<String, File> found;
    const auto origins = folder().origins();
    for (auto& name : missing)
        for (auto [i, end] = origins.equal_range (name); i != end; ++i)
            if (i->second.existsAsFile())
                found[name] = i->second;
    const auto told = [this, all = (int) missing.size()] (int back)
    {
        StringArray said;
        if (back > 0)   said.add (countOf (back, "FILE") + " COPIED INTO THE PROJECT");
        if (back < all) said.add (countOf (all - back, "FILE") + " STILL MISSING. TRY \"FIND MISSING\"");
        showMessage (said.joinIntoString (". "), 8000);
    };
    if (found.empty())
        return told (0);
    relink (found, told);
}

std::vector<std::pair<String, File>> Session::movableMedia()
{
    std::vector<std::pair<String, File>> out;
    for (auto& [name, file] : folder().origins())
        if (file.existsAsFile() && shared->files().isHere (name) && ! folder().isInAProject (file))
            out.push_back ({ name, file });
    return out;
}

/** The project has its copy already. An original only goes to the recycle bin if that copy holds exactly the same sound. */
void Session::moveMedia (std::vector<std::pair<String, File>> originals)
{
    if (originals.empty())
        return;
    showMessage ("CHECKING AND MOVING...", 1.0e9);
    importers.addJob ([originals, project = &folder(), weak = WeakReference<Session> (this)]
    {
        StringArray left;
        int moved = 0;
        for (auto& [name, file] : originals)
        {
            const auto copy = project->fileFor (name);
            if (! copy.existsAsFile() || ! (SHA256 (file).toHexString() == name.upToFirstOccurrenceOf (".", false, false) || lossless::same (file, copy)))
                left.add (file.getFullPathName() + ": not the same as the copy in the project, so it stays");
            else if (! file.moveToTrash())
                left.add (file.getFullPathName() + ": in use or write-protected");
            else
                ++moved;
        }
        MessageManager::callAsync ([weak, moved, left]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;
            s->showMessage (countOf (moved, "FILE") + " MOVED INTO THE PROJECT", 8000);
            if (! left.isEmpty())
                showReport ("Move media", "These files are in the project too, but the originals were left where they are:", left);
            s->sendChangeMessage();
        });
    });
}

/** Looks through a folder for files with the right name and length. */
void Session::findMissing (const File& where)
{
    struct Wanted { std::set<String> names; double seconds = 0; };
    std::map<String, Wanted> wanted;
    for (auto& f : missingAudio())
        wanted[f];
    if (wanted.empty())
        return showMessage ("NOTHING IS MISSING");
    for (auto& [id, e] : doc().all())
        if (const auto w = e.type == "audio" ? wanted.find (e.str ("file")) : wanted.end(); w != wanted.end())
        {
            w->second.names.insert (nameOnly (e.str ("name")));
            w->second.seconds = e.num ("source");
        }
    for (auto& [name, file] : folder().origins())
        if (const auto w = wanted.find (name); w != wanted.end())
            w->second.names.insert (nameOnly (file.getFileNameWithoutExtension()));

    showMessage ("LOOKING FOR MISSING FILES...", 1.0e9);
    importers.addJob ([where, wanted, weak = WeakReference<Session> (this)]
    {
        AudioFormatManager readable;
        readable.registerBasicFormats();
        std::map<String, File> found;
        for (auto& entry : RangedDirectoryIterator (where, true, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3"))
        {
            const auto f = entry.getFile();
            const auto name = nameOnly (f.getFileNameWithoutExtension());
            double seconds = -1;
            for (auto& [file, w] : wanted)
                if (found.count (file) == 0 && w.names.count (name) != 0)
                {
                    if (seconds < 0)
                    {
                        const std::unique_ptr<AudioFormatReader> r (readable.createReaderFor (f));
                        seconds = r != nullptr && r->sampleRate > 0 ? (double) r->lengthInSamples / r->sampleRate : 0;
                    }
                    if (seconds > 0 && std::abs (seconds - w.seconds) < 0.01)
                        found[file] = f;
                }
            if (found.size() == wanted.size())
                break;
        }
        MessageManager::callAsync ([weak, found, all = (int) wanted.size()]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;
            if (found.empty())
                return s->showMessage ("NONE OF THE MISSING FILES ARE IN THIS FOLDER", 8000);
            s->relink (found, [s, all] (int back) { s->showMessage (countOf (back, "FILE") + " FOUND" + (back < all ? ", " + String (all - back) + " STILL MISSING" : String()), 8000); });
        });
    });
}

/** What others are still sending, or cannot send: perhaps it is on this computer already, in another folder. Only the very same
    sound is taken, so nothing changes for the others. */
void Session::findLocally (const File& where)
{
    auto known = searchFolders();
    known.addIfNotAlreadyThere (where.getFullPathName());
    setPreference ("searchFolders", known.joinIntoString ("\n"));
    lookIn ({ where }, false);
}

StringArray Session::searchFolders() const
{
    auto all = StringArray::fromLines (preference ("searchFolders"));
    all.removeEmptyStrings();
    return all;
}

void Session::forgetSearchFolder (const String& path)
{
    auto known = searchFolders();
    known.removeString (path);
    setPreference ("searchFolders", known.joinIntoString ("\n"));
}

/** Before a file comes from the others: perhaps it is in one of the folders that were searched before, or in another project. */
void Session::lookBeforeLoading()
{
    std::set<String> fresh;
    for (auto& f : missingAudio())
        if (lookedFor.insert (f).second)
            fresh.insert (f);
    if (fresh.empty() || shared->getState() == Client::State::connecting)
        return;
    Array<File> where;
    for (auto& path : searchFolders())
        if (const File f (path); f.isDirectory())
            where.add (f);
    where.addIfNotAlreadyThere (projectsFolder (settings));
    for (auto& f : fresh)
        shared->files().hold (f, 20000);        // a slow disk must not hold it up for long
    lookIn (where, true);
}

/** "quiet": nobody asked, so it only says what it has found. */
void Session::lookIn (const Array<File>& where, bool quiet)
{
    std::map<String, lossless::Sought> sought;
    for (auto& f : missingAudio())
        sought[f].names.insert (nameOnly (shared->placeAtHost (f).fromLastOccurrenceOf ("/", false, false).upToLastOccurrenceOf (".", false, false)));
    if (sought.empty())
        return quiet ? void() : showMessage ("ALL AUDIO IS HERE ALREADY", 6000);
    for (auto& [id, e] : doc().all())
        if (const auto w = e.type == "audio" ? sought.find (e.str ("file")) : sought.end(); w != sought.end())
        {
            w->second.names.insert (nameOnly (e.str ("name")));
            w->second.seconds = e.num ("source");
        }
    for (auto& [name, file] : folder().origins())
        if (const auto w = sought.find (name); w != sought.end())
            w->second.names.insert (nameOnly (file.getFileNameWithoutExtension()));
    for (auto& t : shared->files().getTransfers())
        if (const auto w = t.up ? sought.end() : sought.find (t.name); w != sought.end())
            w->second.size = t.size;

    if (! quiet)
        showMessage ("LOOKING FOR " + countOf ((int) sought.size(), "FILE") + " IN " + where.getFirst().getFileName().toUpperCase() + "...", 1.0e9);
    importers.addJob ([where, quiet, sought, project = &folder(), of = shared->projectId(), weak = WeakReference<Session> (this)]
    {
        auto* job = ThreadPoolJob::getCurrentThreadPoolJob();
        lossless::Search result;
        auto left = sought;
        for (auto& folder : where)
        {
            const auto here = lossless::findSame (folder, left, *project, [job] { return job == nullptr || ! job->shouldExit(); });
            for (auto& f : here.found)
                left.erase (f);
            result.found.insert (here.found.begin(), here.found.end());
            result.different.insert (here.different.begin(), here.different.end());
        }
        for (auto& f : result.found)
            result.different.erase (f);
        MessageManager::callAsync ([weak, quiet, result, of, sought, all = (int) sought.size()]
        {
            auto* s = weak.get();
            if (s == nullptr || s->shared->projectId() != of)
                return;
            for (auto& f : result.found)
            {
                s->shared->files().cameOtherwise (f);
                s->shared->files().upload (f);              // the host may be without it as well. If not, it says so
            }
            for (auto& [f, w] : sought)
                s->shared->files().hold (f, 0);
            if (quiet && ! result.found.empty())
                s->showMessage (countOf ((int) result.found.size(), "FILE") + " WERE ON THIS COMPUTER ALREADY AND NEED NOT BE LOADED", 8000);
            if (quiet && result.found.empty())
                return;
            StringArray said { countOf ((int) result.found.size(), "FILE") + " OF " + String (all) + " FOUND" };
            if (! result.different.empty())
                said.add (countOf ((int) result.different.size(), "FILE") + " WITH THE SAME NAME AND LENGTH SOUND DIFFERENT AND WERE LEFT ALONE");
            if (! quiet)
                s->showMessage (said.joinIntoString (". "), 10000);
            s->wavesReady = false;
            s->sync();
            s->sendChangeMessage();
        });
    });
}

/** One missing file, chosen by hand: it may be another one, as long as it is long enough. */
void Session::replaceMissing (const String& name, const File& file)
{
    double needed = 0;
    for (auto& [id, e] : doc().all())
        if (e.type == "audio" && e.str ("file") == name)
            needed = jmax (needed, warp::endOf (e));
    const std::unique_ptr<AudioFormatReader> r (formats.createReaderFor (file));
    if (r == nullptr || r->sampleRate <= 0)
        return showMessage ("THIS FILE CANNOT BE READ");
    if ((double) r->lengthInSamples / r->sampleRate < needed - 0.01)
        return showMessage ("THIS FILE IS SHORTER THAN THE CLIPS THAT NEED IT", 8000);
    relink ({ { name, file } }, [this] (int back) { showMessage (back > 0 ? "FOUND" : "THIS FILE COULD NOT BE COPIED"); });
}

void Session::deleteUnused (const std::vector<String>& names)
{
    if (importers.getNumJobs() > 0 || recordWanted || audio->isRecording())
        return showMessage ("NOT WHILE FILES ARE COMING IN");
    const auto unused = unusedAudio();              // as it is now, not when the question was asked
    int gone = 0, wanted = 0;
    for (auto& n : names)
        if (std::find (unused.begin(), unused.end(), n) != unused.end())
        {
            ++wanted;
            gone += folder().discard (n) ? 1 : 0;
        }
    showMessage (countOf (gone, "FILE") + " MOVED TO THE RECYCLE BIN" + (gone < wanted ? ". THE OTHERS ARE IN USE" : ""), 8000);
    sendChangeMessage();
}

//============================================================================== one file out of many clips
void Session::consolidateSelection()
{
    if (mayNot())
        return;
    if (recordWanted || audio->isRecording())
        return showMessage ("NOT WHILE RECORDING");
    std::map<String, edits::Span> parts;
    if (! range.isEmpty())
        for (auto& lane : rangeLanes())
            parts[lane] = range.seconds;
    else
    {
        auto scratch = doc();
        for (auto& id : edits::withMates (scratch, selectedClips))
            if (auto* c = doc().find (id))
            {
                const auto s = edits::spanOf (doc(), *c);
                const auto [i, fresh] = parts.insert ({ c->parent(), s });
                if (! fresh)
                    i->second = { jmin (i->second.start, s.start), jmax (i->second.end, s.end) };
            }
    }

    struct Work
    {
        Changes changes;                                // of MIDI, which needs no file
        std::set<String> clips;                         // the new ones
        struct Part { String lane, clip, file; edits::Span span; consolidate::Recipe recipe; };
        std::vector<Part> parts;
        int left = 0;
        bool failed = false;
    };
    auto work = std::make_shared<Work>();
    for (auto& [lane, span] : parts)
    {
        String clip;
        if (auto changes = consolidate::joinNotes (doc(), lane, span, clip); ! changes.empty())
        {
            work->changes.insert (work->changes.end(), changes.begin(), changes.end());
            work->clips.insert (clip);
        }
        else if (auto r = consolidate::recipeFor (doc(), lane, span); ! r.pieces.empty())
            work->parts.push_back ({ lane, newId(), {}, span, std::move (r) });
    }
    const auto finish = [this, work]
    {
        if (work->failed)
            return showMessage ("CONSOLIDATE NEEDS ALL FILES OF THESE CLIPS, AND ONE IS STILL ON ITS WAY OR CANNOT BE READ", 8000);
        auto all = work->changes;
        for (auto& p : work->parts)
        {
            if (consolidate::recipeFor (doc(), p.lane, p.span).toText() != p.recipe.toText())
                return showMessage ("THE CLIPS WERE CHANGED MEANWHILE, SO NOTHING WAS CONSOLIDATED", 8000);
            const auto c = consolidate::replace (doc(), p.lane, p.span, p.file, p.recipe.title, p.clip);
            all.insert (all.end(), c.begin(), c.end());
            work->clips.insert (p.clip);
        }
        // the others learn how to make the file before they learn that they need it
        const bool alone = shared->getOthers().empty();
        for (auto& p : work->parts)
        {
            if (! alone)
                shared->sendNote (0, "consolidate", p.file, p.recipe.toText());
            uploadLater[p.file] = monotonicMs() + (alone ? 0 : 5 * 60 * 1000);
        }
        perform (all);
        if (range.isEmpty())
            selectClips (work->clips);
        showMessage ("CONSOLIDATED", 2500);
    };
    if (work->parts.empty())
        return work->changes.empty() ? showMessage ("SELECT CLIPS OR A RANGE FIRST") : finish();
    showMessage ("CONSOLIDATING...", 1.0e9);
    work->left = (int) work->parts.size();
    for (size_t i = 0; i < work->parts.size(); ++i)
        renderRecipe (work->parts[i].recipe, {}, [work, finish, i] (const String& file)
        {
            work->parts[i].file = file;
            work->failed = work->failed || file.isEmpty();
            if (--work->left == 0)
                finish();
        });
}

/** "done" comes on the message thread, without a name if it did not work. */
void Session::renderRecipe (const consolidate::Recipe& r, const String& wanted, std::function<void (const String&)> done)
{
    std::map<String, File> files;
    for (auto& p : r.pieces)
        files[p.sound] = soundFile (p.sound);
    if (r.pieces.empty() || std::any_of (files.begin(), files.end(), [] (auto& f) { return ! f.second.existsAsFile(); }))
        return (void) MessageManager::callAsync ([done, weak = WeakReference<Session> (this)] { if (weak != nullptr) done ({}); });
    ++consolidating;
    measureHealth();
    importers.addJob ([r, files, wanted, done, project = &folder(), of = shared->projectId(), weak = WeakReference<Session> (this)]
    {
        auto* job = ThreadPoolJob::getCurrentThreadPoolJob();
        const auto file = consolidate::make (r, files, *project, wanted, [job] { return job == nullptr || ! job->shouldExit(); });
        MessageManager::callAsync ([file, done, of, weak]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;
            --s->consolidating;
            s->measureHealth();
            if (s->shared->projectId() == of)
                done (file);
        });
    });
}

void Session::consolidateTold (const Client::Note& n)
{
    if (n.what == "consolidated")
    {
        if (const auto i = uploadLater.find (n.track); i != uploadLater.end())
            i->second = 0;                  // the host has it, or it has to be sent
        return;
    }
    if (n.what != "consolidate" || ! Document::isValidSharedFile (n.track) || shared->files().isHere (n.track))
        return;
    lookedFor.insert (n.track);             // nobody can have that file already
    shared->files().hold (n.track, 5 * 60 * 1000);
    renderRecipe (consolidate::Recipe::read (n.text), n.track, [this, file = n.track, from = n.from] (const String& made)
    {
        if (made == file)
        {
            shared->files().cameOtherwise (file);
            wavesReady = false;
            sync();
            sendChangeMessage();
        }
        shared->files().hold (file, 0);
        if (server != nullptr)
            shared->sendNote (from, "consolidated", file);
    });
}

void Session::followConsolidating()
{
    for (auto i = uploadLater.begin(); i != uploadLater.end();)
        if (monotonicMs() >= i->second)
        {
            shared->files().upload (i->first);      // asks first whether the host needs it
            i = uploadLater.erase (i);
        }
        else
            ++i;
}
