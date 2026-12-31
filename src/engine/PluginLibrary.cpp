#include "PluginLibrary.h"

namespace nd
{
using juce::File;

namespace
{
constexpr int patience = 90000;             // ms for one file. Some copy protections take their time
constexpr const char* scanOption = "--look-into";

PluginRef refOf (const juce::PluginDescription& d)     { return { d.uniqueId, d.name, d.isInstrument }; }
}

PluginLibrary::PluginLibrary (File f) : listFile (std::move (f))     { load(); }

PluginLibrary::~PluginLibrary()
{
    stop = true;
    if (worker.joinable())
        worker.join();
}

juce::FileSearchPath PluginLibrary::folders()
{
    if (const auto own = juce::SystemStats::getEnvironmentVariable ("TORCH_PLUGINS", {}); own.isNotEmpty())
        return juce::FileSearchPath (own);
    return juce::VST3PluginFormat().getDefaultLocationsToSearch();
}

String PluginLibrary::stamp (const File& f)
{
    // Only the program itself. Many bundles hold thousands of presets and pictures, or write into themselves.
    const auto mark = [] (const File& x) { return String (x.getSize()) + ":" + String (x.getLastModificationTime().toMilliseconds()); };
    if (! f.isDirectory())
        return mark (f);
    juce::StringArray parts;
    for (auto& folder : f.getChildFile ("Contents").findChildFiles (File::findDirectories, false))
        if (folder.getFileName() != "Resources")
            for (auto& x : folder.findChildFiles (File::findFiles, false, "*.vst3;*.so;" + f.getFileNameWithoutExtension()))
                parts.add (folder.getFileName() + "/" + x.getFileName() + "=" + mark (x));
    parts.sort (false);
    return parts.isEmpty() ? mark (f) : parts.joinIntoString (" ");
}

void PluginLibrary::load()
{
    const auto xml = juce::parseXML (listFile);
    if (xml == nullptr)
        return;
    if (auto* known = xml->getChildByName ("KNOWNPLUGINS"))
        list.recreateFromXml (*known);
    if (auto* files = xml->getChildByName ("FILES"))
    {
        for (auto* e : files->getChildIterator())
            seen[e->getStringAttribute ("path")] = { e->getStringAttribute ("stamp"), e->getIntAttribute ("interrupted") };
        return;
    }
    // from a version before 0.16: what it knew stays known
    for (auto& d : list.getTypes())
        if (const File f (d.fileOrIdentifier); d.lastFileModTime == f.getLastModificationTime())
            seen[d.fileOrIdentifier] = { stamp (f), 0 };
    for (auto& line : juce::StringArray::fromLines (xml->getStringAttribute ("broken")))
        if (const auto path = line.upToLastOccurrenceOf ("|", false, false); path.isNotEmpty() && File (path).exists())
            seen[path] = { stamp (File (path)), 0 };
}

void PluginLibrary::save() const
{
    juce::XmlElement xml ("PLUGINS");
    if (auto known = list.createXml())
        xml.addChildElement (known.release());
    auto* files = xml.createNewChildElement ("FILES");
    for (auto& [path, s] : seen)
    {
        auto* e = files->createNewChildElement ("FILE");
        e->setAttribute ("path", path);
        e->setAttribute ("stamp", s.stamp);
        if (s.interrupted > 0)
            e->setAttribute ("interrupted", s.interrupted);
    }
    listFile.getParentDirectory().createDirectory();
    xml.writeTo (listFile);
}

std::vector<PluginLibrary::Item> PluginLibrary::all() const
{
    std::vector<Item> out;
    for (auto& d : list.getTypes())
        out.push_back ({ refOf (d), d.manufacturerName.trim(), d.category });
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b)
    {
        const auto c = a.maker.compareIgnoreCase (b.maker);
        return c < 0 || (c == 0 && a.ref.name.compareIgnoreCase (b.ref.name) < 0);
    });
    return out;
}

std::unique_ptr<juce::PluginDescription> PluginLibrary::find (const PluginRef& r) const
{
    for (auto& d : list.getTypes())
        if (d.uniqueId == r.uid)
            return std::make_unique<juce::PluginDescription> (d);
    for (auto& d : list.getTypes())         // some makers use other numbers on a Mac than on Windows
        if (d.name == r.name && d.isInstrument == r.instrument)
            return std::make_unique<juce::PluginDescription> (d);
    return nullptr;
}

bool PluginLibrary::isAra (const PluginRef& r) const
{
    const auto d = find (r);
    return d != nullptr && d->hasARAExtension;
}

String PluginLibrary::getProgress() const
{
    const juce::ScopedLock sl (lock);
    return progress;
}

void PluginLibrary::scan (bool everythingAgain)
{
    if (scanning)
        return;
    if (worker.joinable())
        worker.join();
    scanning = true;
    if (everythingAgain)
        seen.clear();               // what is known stays usable until its file has been opened again

    worker = std::thread ([this]
    {
        juce::VST3PluginFormat format;
        const auto files = format.searchPathsForPlugins (folders(), true, false);

        // plugins that were removed
        for (auto& d : list.getTypes())
            if (! format.doesPluginStillExist (d))
                list.removeType (d);
        for (auto i = seen.begin(); i != seen.end();)       // back again, for example with their disk, they are new
            i = File (i->first).exists() ? std::next (i) : seen.erase (i);

        look (files);
        scanning = false;
        sendChangeMessage();
    });
    sendChangeMessage();
}

void PluginLibrary::look (const juce::StringArray& files)
{
    juce::StringArray fresh;
    for (auto& path : files)
        if (const auto i = seen.find (path); i == seen.end() || i->second.stamp != stamp (File (path)) || i->second.interrupted == 1)
            fresh.add (path);
    if (fresh.isEmpty() || stop)
        return;

    // several at once: most of the time goes by with waiting for the disk and for copy protections
    std::atomic<int> next { 0 };
    std::vector<std::thread> helpers;
    const auto work = [&]
    {
        for (int i; ! stop && (i = next++) < fresh.size();)
        {
            {
                const juce::ScopedLock sl (lock);
                progress = "NEW PLUGINS " + String (i + 1) + "/" + String (fresh.size()) + ": " + File (fresh[i]).getFileNameWithoutExtension().toUpperCase();
            }
            sendChangeMessage();
            open (fresh[i]);
        }
    };
    for (int n = juce::jlimit (1, 4, juce::jmin (fresh.size(), juce::SystemStats::getNumCpus() / 2)); --n > 0;)
        helpers.emplace_back (work);
    work();
    for (auto& h : helpers)
        h.join();
}

/** Has one file opened by the second copy, and takes over what it finds. */
void PluginLibrary::open (const String& path)
{
    const auto mark = stamp (File (path));
    const auto result = File::createTempFile ("torchscan");
    const auto start = juce::Time::getMillisecondCounter();
    juce::ChildProcess child;
    if (child.start (juce::StringArray { File::getSpecialLocation (File::currentExecutableFile).getFullPathName(), scanOption, path, result.getFullPathName() }, 0))
    {
        bool ended = false;
        while (! (ended = ! child.isRunning()) && juce::Time::getMillisecondCounter() - start < (juce::uint32) patience && ! stop)
            juce::Thread::sleep (15);
        if (! ended)
            child.kill();
    }
    const auto xml = juce::parseXML (result);
    result.deleteFile();

    const juce::ScopedLock sl (lock);
    if (stop && xml == nullptr)
    {
        // Torch is being closed. A plugin that hangs would otherwise hold up every start: it gets one more chance
        if (juce::Time::getMillisecondCounter() - start > 5000)
        {
            auto& s = seen[path];
            s = { mark, s.stamp == mark ? s.interrupted + 1 : 1 };
            save();
        }
        return;
    }
    for (auto& d : list.getTypes())
        if (d.fileOrIdentifier == path)
            list.removeType (d);
    if (xml != nullptr)
        for (auto* e : xml->getChildIterator())
            if (juce::PluginDescription d; d.loadFromXml (*e))
                list.addType (d);
    seen[path] = { mark, 0 };
    save();
}

bool PluginLibrary::runScanner (const juce::StringArray& args)
{
    const auto at = args.indexOf (scanOption);
    if (at < 0 || at + 2 >= args.size())
        return false;

    juce::OwnedArray<juce::PluginDescription> found;
    juce::VST3PluginFormat().findAllTypesForFile (found, args[at + 1]);
    juce::XmlElement xml ("FOUND");
    for (auto* d : found)
        xml.addChildElement (d->createXml().release());
    xml.writeTo (File (args[at + 2]));
    return true;
}
} // namespace nd
