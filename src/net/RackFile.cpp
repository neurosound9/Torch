#include "RackFile.h"
#include "Wire.h"
#include "../core/Edits.h"
#include "../core/Pads.h"
#include "../core/Routing.h"

namespace nd
{
using juce::File;

String rackFile::rackIn (const Document& d)
{
    for (auto* t : d.tracks())
        if (routing::isRack (*t))
            return t->id;
    return {};
}

String trackFile::trackIn (const Document& d)
{
    for (auto* t : d.tracks())
        if (! pads::isPad (d, t->id))
            return t->id;
    return {};
}

/** What the two kinds of files have in common. "type" is also the name of the text in it. */
static juce::Result pack (const String& type, const File& target, const Document& d, const String& rackId, const std::function<File (const String&)>& fileFor, int* missing)
{
    edits::Wishes w;
    const Part part { false, true, true, false };
    w.tracks.push_back ({ rackId, {}, part });
    for (auto* p : pads::all (d, rackId))
        w.tracks.push_back ({ p->id, {}, part });
    Document alone;
    alone.apply ({ "preset", {}, edits::takeOver (alone, d, w, {}) });

    juce::ZipFile::Builder zip;
    const auto text = juce::JSON::toString (message (type == "rack" ? "neurorack" : "track", { { "version", protocolVersion }, { "entities", alone.toVar() } }), true);
    zip.addEntry (new juce::MemoryInputStream (text.toRawUTF8(), text.getNumBytesAsUTF8(), true), 6, type + ".json", juce::Time::getCurrentTime());
    int gone = 0;
    for (auto& name : edits::filesFor (d, w.tracks))
        if (const auto f = fileFor (name); f.existsAsFile())
            zip.addFile (f, f.hasFileExtension ("flac;ogg;mp3") ? 0 : 6, "files/" + name);
        else
            ++gone;
    if (missing != nullptr)
        *missing = gone;

    if (! target.getParentDirectory().createDirectory())
        return juce::Result::fail ("The folder for the presets cannot be made");
    juce::TemporaryFile temp (target);
    {
        juce::FileOutputStream out (temp.getFile());
        if (! out.openedOk() || ! zip.writeToStream (out, nullptr))
            return juce::Result::fail ("The preset cannot be written");
        out.flush();
        if (out.getStatus().failed())
            return out.getStatus();
    }
    return temp.overwriteTargetFileWithTemporary() ? juce::Result::ok() : juce::Result::fail ("The preset cannot be written");
}

static juce::Result unpack (const String& type, const juce::Result& failed, String (*in) (const Document&), const File& file, const File& folder, StoredProject& out)
{
    juce::ZipFile zip (file);
    const auto index = zip.getIndexOfFileName (type + ".json");
    if (index < 0 || zip.getEntry (index)->uncompressedSize > 64 * 1024 * 1024)
        return failed;
    const std::unique_ptr<juce::InputStream> text (zip.createStreamForEntry (index));
    const auto v = text != nullptr ? juce::JSON::parse (text->readEntireStreamAsString()) : juce::var();
    if ((int) v["version"] > protocolVersion)
        return juce::Result::fail ("This preset was made with a newer TORCH");
    if (! v.isObject() || ! Document::fromVar (v["entities"], out.doc) || in (out.doc).isEmpty())
        return failed;
    out.file = file;
    out.files.clear();
    folder.createDirectory();
    for (int i = 0; i < zip.getNumEntries(); ++i)
    {
        // only what is called like a shared file: no path can lead out of the folder
        const auto path = zip.getEntry (i)->filename;
        const auto name = path.fromFirstOccurrenceOf ("files/", false, false);
        if (path != "files/" + name || ! Document::isValidFileName (name))
            continue;
        const std::unique_ptr<juce::InputStream> data (zip.createStreamForEntry (i));
        const auto to = folder.getChildFile (name);
        juce::FileOutputStream o (to);
        if (data == nullptr || ! o.openedOk() || (o.writeFromInputStream (*data, -1) < 0))
            return juce::Result::fail ("The sounds of this preset cannot be unpacked");
        o.flush();
        if (o.getStatus().failed())
            return o.getStatus();
        out.files[name] = to;
    }
    return juce::Result::ok();
}

juce::Result rackFile::write (const File& target, const Document& d, const String& rackId, const std::function<File (const String&)>& fileFor, int* missing)
{
    auto* rack = d.find (rackId);
    if (rack == nullptr || ! routing::isRack (*rack))
        return juce::Result::fail ("This is not a Rack");
    return pack ("rack", target, d, rackId, fileFor, missing);
}

juce::Result rackFile::read (const File& file, const File& folder, StoredProject& out)
{
    return unpack ("rack", juce::Result::fail ("This is not a preset of a Rack, or it is damaged"), rackIn, file, folder, out);
}

juce::Result trackFile::write (const File& target, const Document& d, const String& trackId, const std::function<File (const String&)>& fileFor, int* missing)
{
    auto* t = d.find (trackId);
    if (t == nullptr || t->type != "track" || trackId == Document::masterId || t->str ("kind") == "folder" || pads::isPad (d, trackId))
        return juce::Result::fail ("Only a single track can be a template");
    return pack ("track", target, d, trackId, fileFor, missing);
}

juce::Result trackFile::read (const File& file, const File& folder, StoredProject& out)
{
    return unpack ("track", juce::Result::fail ("This is not a template of a track, or it is damaged"), trackIn, file, folder, out);
}

Changes edits::intoRack (const Document& here, const Changes& added, const String& rackId)
{
    auto* rack = here.find (rackId);
    if (rack == nullptr || ! routing::isRack (*rack))
        return {};
    auto now = here;
    Changes out;
    const auto also = [&] (const Changes& c)
    {
        now.apply ({ "scratch", {}, c });
        out.insert (out.end(), c.begin(), c.end());
    };
    std::vector<String> old;
    for (auto* p : pads::all (here, rackId))
        old.push_back (p->id);
    if (! old.empty())
        also (deleteTracks (now, old));
    for (auto* i : here.insertsOf (rackId))
        also ({ Change::del (i->id) });
    also (added);

    String fresh;
    for (auto* t : now.tracks())
        if (here.find (t->id) == nullptr && routing::isRack (*t))
            fresh = t->id;
    if (fresh.isEmpty())
        return {};
    const auto name = now.find (fresh)->str ("name");
    Changes moved;
    for (auto* p : pads::all (now, fresh))
        moved.push_back (Change::set (p->id, { { "folder", rackId } }));
    for (auto* i : now.insertsOf (fresh))
        moved.push_back (Change::set (i->id, { { "parent", rackId } }));
    also (moved);
    also (deleteTracks (now, { fresh }));
    const auto was = rack->str ("name");
    if (name.isNotEmpty() && (was.startsWith ("Rack") || was.startsWith ("NeuroRack") || was.startsWith ("Pad Rack")) && was.fromLastOccurrenceOf ("Rack", false, false).trim().containsOnly ("0123456789"))
        also ({ Change::set (rackId, { { "name", name } }) });
    return out;
}
} // namespace nd
