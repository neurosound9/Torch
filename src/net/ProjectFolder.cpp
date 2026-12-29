#include "ProjectFolder.h"
#include "Wire.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
using juce::File;

namespace
{
constexpr const char* kinds[] { "Audio", "Plugins", "Frozen", "Chat" };
constexpr int keptBackups = 20;

String withoutExtension (const String& name)    { return name.upToFirstOccurrenceOf (".", false, false); }
String extensionOf (const String& name)         { return name.fromFirstOccurrenceOf (".", false, false); }

/** A name that every system accepts, without an extension. */
String safeName (const String& wanted)
{
    String out;
    for (auto p = wanted.getCharPointer(); ! p.isEmpty() && out.length() < 80; ++p)
        if (*p >= 32 && *p != 127 && ! String ("\"#@,;:<>*^|?\\/").containsChar (*p))
            out << String::charToString (*p);
    out = out.trimCharactersAtStart (" .").trimCharactersAtEnd (" .");

    // names of devices on Windows, whatever comes after a dot
    static const juce::StringArray devices { "con", "prn", "aux", "nul" };
    const auto stem = out.upToFirstOccurrenceOf (".", false, false).trim().toLowerCase();
    if (devices.contains (stem) || (stem.length() == 4 && (stem.startsWith ("com") || stem.startsWith ("lpt"))))
        out = "_" + out;
    return out.isEmpty() ? String ("File") : out;
}

/** Shared name -> path from the root. The folder may come from somebody else, so the list is not trusted to stay inside. */
std::map<String, String> listed (const File& top, const juce::StringArray& lines)
{
    std::map<String, String> out;
    for (auto& line : lines)
    {
        const auto name = line.upToFirstOccurrenceOf ("\t", false, false), place = line.fromFirstOccurrenceOf ("\t", false, false);
        if (Document::isValidSharedFile (name) && place.isNotEmpty() && ! place.contains ("..") && ! File::isAbsolutePath (place)
            && top.getChildFile (place).isAChildOf (top))
            out[name] = place;
    }
    return out;
}
}

//==============================================================================
void ProjectFolder::open (const File& root)
{
    const std::lock_guard<std::mutex> l (lock);
    top = root;
    places.clear();
    taken.clear();
    if (top == File())
        return;

    top.getChildFile ("Data").createDirectory();
    for (auto* kind : kinds)
        if (kind == kinds[0] || kind == kinds[1])
            top.getChildFile (kind).createDirectory();
    top.getChildFile ("Renders").createDirectory();

    juce::StringArray lines;
    lines.addLines (listFile().loadFileAsString());
    const bool isNew = ! listFile().existsAsFile();
    places = listed (top, lines);
    const bool lost = std::any_of (places.begin(), places.end(), [&] (auto& p) { return ! top.getChildFile (p.second).existsAsFile(); });
    for (auto& [name, place] : places)
        taken.insert (place.toLowerCase());
    if (isNew || lost)
        findLost();

    if (isNew || lost || lines.size() > (int) places.size() + 1)
    {
        String all;
        for (auto& [name, place] : places)
            all << name << "\t" << place << "\n";
        listFile().replaceWithText (all, false, false, "\n");
    }
}

/** Files that are not in the list are recognised by what is in them. */
void ProjectFolder::findLost()
{
    std::map<String, String> found;
    for (auto* kind : kinds)
        for (auto& e : juce::RangedDirectoryIterator (top.getChildFile (kind), true))
        {
            const auto f = e.getFile();
            const auto place = f.getRelativePathFrom (top).replaceCharacter ('\\', '/');
            const auto ext = f.getFileExtension().toLowerCase().substring (1).replace ("aif", "aiff").replace ("aifff", "aiff");
            if (taken.count (place.toLowerCase()) != 0 || ! Document::isValidSharedFile (String::repeatedString ("0", 64) + "." + ext))
                continue;
            found[juce::SHA256 (f).toHexString() + "." + ext] = place;
        }
    for (auto& [name, place] : found)
        if (const auto i = places.find (name); i == places.end() || ! top.getChildFile (i->second).existsAsFile())
        {
            if (i != places.end())
                taken.erase (i->second.toLowerCase());
            places[name] = place;
            taken.insert (place.toLowerCase());
        }
}

File ProjectFolder::root() const
{
    const std::lock_guard<std::mutex> l (lock);
    return top;
}

File ProjectFolder::fileFor (const String& name) const
{
    const std::lock_guard<std::mutex> l (lock);
    const auto i = places.find (name);
    return i != places.end() ? top.getChildFile (i->second) : top.getChildFile ("Cache/Missing").getChildFile (name);
}

String ProjectFolder::placeOf (const String& name) const
{
    const std::lock_guard<std::mutex> l (lock);
    const auto i = places.find (name);
    return i != places.end() ? i->second : String();
}

File ProjectFolder::partFor (const String& name, const String& suffix) const
{
    const auto folder = cache().getChildFile ("Transfers");
    folder.createDirectory();
    return folder.getChildFile (name + suffix + ".part");
}

/** The wanted place, made safe, with a number if there is something else already. */
String ProjectFolder::freePlace (const String& wanted, const String& sharedName) const
{
    auto kind = String (kinds[0]);
    for (auto* k : kinds)
        if (wanted.startsWith (String (k) + "/"))
            kind = k;
    const auto ext = "." + extensionOf (sharedName);
    auto stem = wanted.fromLastOccurrenceOf ("/", false, false);
    if (stem.endsWithIgnoreCase (ext))
        stem = stem.dropLastCharacters (ext.length());
    stem = safeName (stem);

    for (int n = 1;; ++n)
    {
        const auto place = kind + "/" + stem + (n > 1 ? " " + String (n) : String()) + ext;
        if (taken.count (place.toLowerCase()) == 0 && ! top.getChildFile (place).exists())
            return place;
    }
}

void ProjectFolder::remember (const String& name, const String& place)
{
    if (const auto old = places.find (name); old != places.end())
        taken.erase (old->second.toLowerCase());
    places[name] = place;
    taken.insert (place.toLowerCase());
    listFile().appendText (name + "\t" + place + "\n", false, false, nullptr);
}

int ProjectFolder::Arriving::read (juce::int64 from, void* to, int most)
{
    const std::lock_guard<std::mutex> l (lock);
    if (from >= have)
        return over ? -1 : 0;
    // stays open: a program that looks for viruses may read all of the file whenever it is opened
    if (in == nullptr)
        in = std::make_unique<juce::FileInputStream> (at);
    const juce::ScopeGuard notLonger { [this] { if (over && ! settled) in.reset(); } };
    if (in->failedToOpen() || ! in->setPosition (from))
    {
        in.reset();
        return -1;
    }
    const auto n = in->read (to, (int) juce::jmin ((juce::int64) most, have - from));
    return n > 0 ? n : -1;
}

void ProjectFolder::Arriving::reached (juce::int64 to)
{
    const std::lock_guard<std::mutex> l (lock);
    have = to;
}

std::shared_ptr<ProjectFolder::Arriving> ProjectFolder::beginArriving (const String& name, const File& part, juce::int64 size, const String& place)
{
    const std::lock_guard<std::mutex> l (onTheWay);
    auto& a = coming[name];
    if (a != nullptr)
        return {};
    a = std::make_shared<Arriving> (part, part.getSize(), size, place);
    return a;
}

void ProjectFolder::endArriving (const String& name, const std::shared_ptr<Arriving>& a)
{
    if (a == nullptr)
        return;
    {
        const std::lock_guard<std::mutex> l (a->lock);
        a->over = true;
        if (! a->settled)
            a->in.reset();
    }
    const std::lock_guard<std::mutex> l (onTheWay);
    if (const auto i = coming.find (name); i != coming.end() && i->second == a)
        coming.erase (i);
}

std::shared_ptr<ProjectFolder::Arriving> ProjectFolder::arriving (const String& name) const
{
    const std::lock_guard<std::mutex> l (onTheWay);
    const auto i = coming.find (name);
    return i != coming.end() ? i->second : nullptr;
}

bool ProjectFolder::keep (const String& name, const File& complete, const String& wanted)
{
    // whoever reads it while it moves goes on at the new place
    const auto read = arriving (name);
    std::unique_lock<std::mutex> hold;
    if (read != nullptr)
    {
        hold = std::unique_lock<std::mutex> (read->lock);
        read->in.reset();
    }
    const juce::ScopeGuard moved { [&]
    {
        if (read == nullptr || read->at.existsAsFile())
            return;
        read->at = fileFor (name);
        read->settled = true;
    } };
    const std::lock_guard<std::mutex> l (lock);
    if (top == File() || ! Document::isValidSharedFile (name))
        return false;
    if (const auto i = places.find (name); i != places.end() && top.getChildFile (i->second).existsAsFile())
    {
        complete.deleteFile();          // somebody else was faster
        return true;
    }
    if (const auto lost = places.find (name); lost != places.end())
        taken.erase (lost->second.toLowerCase());       // it can have its old name again
    const auto place = freePlace (wanted, name);
    const auto target = top.getChildFile (place);
    if (target.getParentDirectory().createDirectory().failed() || ! complete.moveFileTo (target))
        return false;
    remember (name, place);
    return true;
}

String ProjectFolder::import (const File& source, Kind kind, const String& title)
{
    auto ext = source.getFileExtension().toLowerCase().substring (1);
    if (ext == "aif")
        ext = "aiff";
    if (! isOpen() || ! source.existsAsFile() || source.getSize() == 0)
        return {};

    const auto name = juce::SHA256 (source).toHexString() + "." + ext;
    if (! Document::isValidSharedFile (name))
        return {};
    if (isHere (name))
        return name;

    // copied under another name first: a file with its final name is always complete
    const auto part = partFor (name, "." + newId());
    const auto called = title.isNotEmpty() ? title : source.getFileName();
    const auto stem = called.containsChar ('.') ? called.upToLastOccurrenceOf (".", false, false) : called;
    if (source.copyFileTo (part) && keep (name, part, String (kinds[(int) kind]) + "/" + stem.replaceCharacters ("/\\", "  ")))
        return name;
    part.deleteFile();
    return {};
}

std::vector<String> ProjectFolder::all (Kind kind) const
{
    const std::lock_guard<std::mutex> l (lock);
    std::vector<String> out;
    for (auto& [name, place] : places)
        if (place.startsWith (String (kinds[(int) kind]) + "/") && top.getChildFile (place).existsAsFile())
            out.push_back (name);
    return out;
}

bool ProjectFolder::discard (const String& name)
{
    const std::lock_guard<std::mutex> l (lock);
    const auto i = places.find (name);
    if (i == places.end() || ! top.getChildFile (i->second).moveToTrash())
        return false;
    taken.erase (i->second.toLowerCase());
    places.erase (i);
    String all;
    for (auto& [n, place] : places)
        all << n << "\t" << place << "\n";
    listFile().replaceWithText (all, false, false, "\n");
    return true;
}

void ProjectFolder::addOrigins (const std::vector<std::pair<String, File>>& more)
{
    const auto known = origins();
    const std::lock_guard<std::mutex> l (lock);
    if (top == File())
        return;
    String lines;
    for (auto& [name, file] : more)
    {
        const auto same = known.equal_range (name);
        if (! file.isAChildOf (top) && std::none_of (same.first, same.second, [&f = file] (auto& k) { return k.second == f; }))
            lines << name << "\t" << file.getFullPathName() << "\n";
    }
    if (lines.isNotEmpty())
        originsFile().appendText (lines, false, false, nullptr);
}

std::multimap<String, File> ProjectFolder::origins() const
{
    const std::lock_guard<std::mutex> l (lock);
    std::multimap<String, File> out;
    if (top == File())
        return out;
    juce::StringArray lines;
    lines.addLines (originsFile().loadFileAsString());
    for (auto& line : lines)
        if (const auto name = line.upToFirstOccurrenceOf ("\t", false, false), path = line.fromFirstOccurrenceOf ("\t", false, false);
            Document::isValidSharedFile (name) && File::isAbsolutePath (path))
            out.emplace (name, File (path));
    return out;
}

bool ProjectFolder::isInAProject (const File& f) const
{
    if (f.isAChildOf (root()))
        return true;
    for (auto folder = f.getParentDirectory();; folder = folder.getParentDirectory())
    {
        if (projectFileIn (folder) != File())
            return true;
        if (folder == folder.getParentDirectory())
            return false;
    }
}

//==============================================================================
File ProjectFolder::projectFileIn (const File& folder)
{
    // usually it is called like the folder. If somebody renamed one of them, it is the newest
    if (const auto usual = folder.getChildFile (folder.getFileName() + extension); usual.existsAsFile())
        return usual;
    File newest;
    for (auto& f : folder.findChildFiles (File::findFiles, false, String ("*") + extension))
        if (newest == File() || f.getLastModificationTime() > newest.getLastModificationTime())
            newest = f;
    return newest;
}

std::map<String, File> ProjectFolder::filesIn (const File& folder)
{
    juce::StringArray lines;
    lines.addLines (folder.getChildFile ("Data/files.txt").loadFileAsString());
    std::map<String, File> out;
    for (auto& [name, place] : listed (folder, lines))
        if (const auto f = folder.getChildFile (place); f.existsAsFile())
            out[name] = f;
    return out;
}

String ProjectFolder::idOf (const File& file)
{
    return file.existsAsFile() ? juce::JSON::parse (file)["id"].toString() : String();
}

bool ProjectFolder::write (const File& file, const Document& d, const String& id, const juce::var& more)
{
    juce::DynamicObject::Ptr o = more.isObject() ? more.getDynamicObject()->clone().release() : new juce::DynamicObject();
    o->setProperty ("t", "project");
    o->setProperty ("id", id);
    o->setProperty ("entities", d.toVar());
    // swapped in at once: there is never half a project
    return file.getParentDirectory().createDirectory().wasOk() && file.replaceWithText (juce::JSON::toString (juce::var (o.get()), true));
}

void ProjectFolder::backUp (const File& file)
{
    if (! file.existsAsFile())
        return;
    const auto folder = file.getSiblingFile ("Backups");
    folder.createDirectory();
    const auto stem = file.getFileNameWithoutExtension() + " ";
    const auto copy = folder.getChildFile (stem + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S") + extension);
    if (! file.copyFileTo (copy))
        return;
    auto all = folder.findChildFiles (File::findFiles, false, stem + "????-??-?? ??.??.??" + extension);
    juce::StringArray names;
    for (auto& f : all)
        names.add (f.getFileName());
    names.sort (false);
    for (int i = 0; i < names.size() - keptBackups; ++i)
        folder.getChildFile (names[i]).deleteFile();
}

void ProjectFolder::keepOld (const File& file, const File& journal)
{
    const int version = juce::JSON::parse (file)["version"];
    if (version <= 0 || version >= protocolVersion)
        return;
    const auto folder = file.getSiblingFile ("Backups");
    folder.createDirectory();
    const auto stem = file.getFileNameWithoutExtension() + " (before " + versionName + ")";
    auto copy = folder.getChildFile (stem + extension);
    for (int i = 2; copy.existsAsFile(); ++i)
    {
        if (copy.hasIdenticalContentTo (file))
            return;
        copy = folder.getChildFile (stem + " " + String (i) + extension);
    }
    if (file.copyFileTo (copy) && journal.getSize() > 0)
        journal.copyFileTo (copy.withFileExtension (".journal"));
}

juce::Result ProjectFolder::saveCopy (const Document& d, const File& target) const
{
    if (target.exists() && (! target.isDirectory() || target.getNumberOfChildFiles (File::findFilesAndDirectories) > 0))
        return juce::Result::fail ("There is something in this folder already");
    if (target == root() || target.isAChildOf (root()))
        return juce::Result::fail ("A copy cannot be inside the project");
    if (target.createDirectory().failed())
        return juce::Result::fail ("Cannot write to " + target.getFullPathName());

    ProjectFolder copy (target);
    int missing = 0;
    std::set<String> done;
    for (auto& [id, e] : d.all())
        for (auto* key : { "file", "state", "origin", "sample", "frozen" })
            if (const auto name = e.str (key); Document::isValidSharedFile (name) && done.insert (name).second)
            {
                const auto source = fileFor (name), part = copy.partFor (name);
                if (! source.existsAsFile())
                    ++missing;
                else if (! source.copyFileTo (part) || ! copy.keep (name, part, placeOf (name)))
                    return juce::Result::fail ("Could not copy " + source.getFileName());
            }
    copy.cache().deleteRecursively();
    if (! write (target.getChildFile (target.getFileName() + extension), d, newId()))
        return juce::Result::fail ("Cannot write to " + target.getFullPathName());
    return missing == 0 ? juce::Result::ok() : juce::Result::fail (String (missing) + " files are not on this computer yet and are missing in the copy");
}
} // namespace nd
