#include "Lossless.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd::lossless
{
namespace
{
constexpr int piece = 65536;

std::unique_ptr<juce::AudioFormatReader> open (const File& f)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (f));
}

struct Block
{
    explicit Block (int channels) : samples ((size_t) channels, std::vector<int> ((size_t) piece))
    {
        for (auto& s : samples)
            pointers.push_back (s.data());
    }
    bool read (juce::AudioFormatReader& r, juce::int64 at, int n)       { return r.read (pointers.data(), (int) pointers.size(), at, n, false); }
    bool isSame (const Block& o, int n) const
    {
        for (size_t c = 0; c < samples.size(); ++c)
            if (! std::equal (samples[c].begin(), samples[c].begin() + n, o.samples[c].begin()))
                return false;
        return true;
    }
    std::vector<std::vector<int>> samples;      // 32 bits, whatever the file has
    std::vector<int*> pointers;
};

template <typename Visit>
bool eachPiece (juce::int64 length, Visit visit)
{
    for (juce::int64 at = 0; at < length; at += piece)
        if (! visit (at, (int) juce::jmin ((juce::int64) piece, length - at)))
            return false;
    return true;
}

/** All channels, or only one of them. */
bool convert (juce::AudioFormatReader& in, juce::AudioFormat& format, const File& target, int bits, int only = -1)
{
    target.deleteFile();
    auto stream = std::make_unique<juce::FileOutputStream> (target);
    if (! stream->openedOk())
        return false;
    std::unique_ptr<juce::AudioFormatWriter> out (format.createWriterFor (stream.get(), in.sampleRate, only >= 0 ? 1 : in.numChannels, bits, {}, 5));
    if (out == nullptr)
        return false;
    stream.release();

    Block block ((int) in.numChannels);
    std::vector<const int*> from (block.pointers.begin(), block.pointers.end());
    if (only >= 0)
        from = { block.pointers[(size_t) only] };
    from.push_back (nullptr);
    return eachPiece (in.lengthInSamples, [&] (juce::int64 at, int n) { return block.read (in, at, n) && out->write (from.data(), n); });
}
}

bool same (const File& a, const File& b)
{
    auto x = open (a), y = open (b);
    if (x == nullptr || y == nullptr || x->numChannels != y->numChannels || x->sampleRate != y->sampleRate || x->lengthInSamples != y->lengthInSamples)
        return false;
    Block p ((int) x->numChannels), q ((int) x->numChannels);
    return eachPiece (x->lengthInSamples, [&] (juce::int64 at, int n) { return p.read (*x, at, n) && q.read (*y, at, n) && p.isSame (q, n); });
}

/** The FLAC that Torch makes of this sound. The same samples always give the same file, whatever they came in. */
static bool toOwnFlac (const File& source, const File& target)
{
    auto in = open (source);
    if (in == nullptr || in->usesFloatingPointData || in->lengthInSamples <= 0 || (in->bitsPerSample != 16 && in->bitsPerSample != 24))
        return false;
    juce::FlacAudioFormat flac;
    const bool worked = convert (*in, flac, target, (int) in->bitsPerSample) && same (source, target);
    if (! worked)
        target.deleteFile();
    return worked;
}

bool canBeCompressed (const String& name)   { return File::createFileWithoutCheckingPath (name).hasFileExtension ("wav;aif;aiff"); }
bool isCompressed (const String& name)      { return File::createFileWithoutCheckingPath (name).hasFileExtension ("flac;ogg;mp3"); }

bool toFlac (const File& source, const File& target)
{
    if (toOwnFlac (source, target) && target.getSize() < source.getSize())
        return true;
    target.deleteFile();
    return false;
}

bool toMono (const File& source, int channel, const File& target)
{
    auto in = open (source);
    if (in == nullptr || in->lengthInSamples <= 0 || ! juce::isPositiveAndBelow (channel, (int) in->numChannels))
        return false;
    target.getParentDirectory().createDirectory();
    juce::WavAudioFormat wav;
    // 32 bits in a WAV are floating point numbers
    const bool worked = convert (*in, wav, target, in->usesFloatingPointData ? 32 : juce::jlimit (16, 24, (int) in->bitsPerSample), channel);
    if (! worked)
        target.deleteFile();
    return worked;
}

bool toWav (const File& source, const File& target)
{
    auto in = open (source);
    if (in == nullptr || in->lengthInSamples <= 0)
        return false;

    // under another name until it is complete
    target.getParentDirectory().createDirectory();
    const auto temp = target.getSiblingFile ("part " + juce::Uuid().toString() + ".wav");
    juce::WavAudioFormat wav;
    bool worked = false;
    if (in->usesFloatingPointData)
    {
        auto stream = std::make_unique<juce::FileOutputStream> (temp);
        if (stream->openedOk())
            if (std::unique_ptr<juce::AudioFormatWriter> out { wav.createWriterFor (stream.get(), in->sampleRate, in->numChannels, 32, {}, 0) })
            {
                stream.release();
                worked = out->writeFromAudioReader (*in, 0, in->lengthInSamples) && out->flush();
            }
    }
    else
    {
        worked = convert (*in, wav, temp, (int) in->bitsPerSample) && same (source, temp);
    }
    worked = worked && (target.existsAsFile() || temp.moveFileTo (target));
    temp.deleteFile();
    return worked;
}

String import (const File& source, ProjectFolder& project, const File& unpacked, ProjectFolder::Kind kind, const String& title)
{
    const auto called = title.isNotEmpty() ? title : source.getFileName();
    if (source.hasFileExtension ("mp3"))
    {
        // not a format that everybody here can play, so it travels as what it sounds like
        const juce::TemporaryFile temp (".flac");
        auto in = open (source);
        if (in == nullptr || in->lengthInSamples <= 0)
            return {};
        auto stream = std::make_unique<juce::FileOutputStream> (temp.getFile());
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::AudioFormatWriter> out (flac.createWriterFor (stream.get(), in->sampleRate, in->numChannels, 16, {}, 5));
        if (out == nullptr)
            return {};
        stream.release();
        if (! out->writeFromAudioReader (*in, 0, in->lengthInSamples))
            return {};
        out.reset();
        return project.import (temp.getFile(), kind, called);
    }

    if (source.hasFileExtension ("flac"))
    {
        // packed again: then a colleague's WAV of the same sound becomes the same file, and nobody has to send it
        const juce::TemporaryFile temp (".flac");
        if (toOwnFlac (source, temp.getFile()))
            return project.import (temp.getFile(), kind, called);
    }

    if (canBeCompressed (source.getFileName()))
    {
        const juce::TemporaryFile temp (".flac");
        if (toFlac (source, temp.getFile()))
        {
            const auto name = project.import (temp.getFile(), kind, called);
            if (name.isNotEmpty())
            {
                // the original is the unpacked copy already
                const auto copy = unpacked.getChildFile (name.upToLastOccurrenceOf (".", false, false) + ".wav");
                if (source.hasFileExtension ("wav") && ! copy.existsAsFile() && unpacked.createDirectory().wasOk())
                    if (const auto part = copy.withFileExtension ("part"); source.copyFileTo (part))
                        part.moveFileTo (copy);
                return name;
            }
        }
    }
    return project.import (source, kind, called);
}

/** How long a file is. Whole folders are looked through again and again, so it is remembered until the file changes. */
static double secondsOf (const File& f)
{
    struct Known { juce::int64 size, changed; double seconds; };
    static std::mutex lock;
    static std::map<String, Known> all;
    const auto size = f.getSize(), changed = f.getLastModificationTime().toMilliseconds();
    {
        const std::lock_guard<std::mutex> l (lock);
        if (const auto i = all.find (f.getFullPathName()); i != all.end() && i->second.size == size && i->second.changed == changed)
            return i->second.seconds;
    }
    const auto r = open (f);
    const auto seconds = r != nullptr && r->sampleRate > 0 ? (double) r->lengthInSamples / r->sampleRate : 0.0;
    const std::lock_guard<std::mutex> l (lock);
    all[f.getFullPathName()] = { size, changed, seconds };
    return seconds;
}

Search findSame (const File& folder, const std::map<String, Sought>& sought, ProjectFolder& project, const std::function<bool()>& goOn)
{
    Search s;
    const auto hashOf = [] (const String& name) { return name.upToFirstOccurrenceOf (".", false, false); };
    const auto endingOf = [] (const String& name) { return name.fromFirstOccurrenceOf (".", false, false).toLowerCase(); };
    // many clips may be cut out of one file, so it is not packed again for each of them
    for (auto& entry : juce::RangedDirectoryIterator (folder, true, "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3"))
    {
        if (s.found.size() == sought.size() || (goOn && ! goOn()))
            break;
        ++s.seen;
        const auto f = entry.getFile();
        const auto size = f.getSize();
        const auto name = f.getFileNameWithoutExtension().trim().toLowerCase();
        const auto ending = f.getFileExtension().substring (1).toLowerCase();
        double seconds = -1;
        String hash, packed;
        const juce::TemporaryFile temp (".flac");
        for (auto& [wanted, w] : sought)
        {
            if (s.found.count (wanted) != 0)
                continue;
            const bool called = w.names.count (name) != 0;
            const bool sized = w.size > 0 && w.size == size && endingOf (wanted) == (ending == "aif" ? String ("aiff") : ending);
            const auto isAsLong = [&]
            {
                if (seconds < 0)
                    seconds = secondsOf (f);
                return seconds > 0 && std::abs (seconds - w.seconds) <= 0.001;
            };
            const bool asLong = w.seconds > 0 && isAsLong();
            if (! called && ! sized && ! asLong)
                continue;
            if (hash.isEmpty() && (sized || endingOf (wanted) != "flac" || ending == "flac"))
                hash = juce::SHA256 (f).toHexString();
            if (hash.isNotEmpty() && hash == hashOf (wanted))
            {
                if (project.import (f, ProjectFolder::Kind::audio) == wanted)
                    s.found.insert (wanted);
                continue;
            }
            if (w.seconds > 0 ? ! asLong : ! called || secondsOf (f) <= 0)
                continue;
            if (packed.isEmpty())
                packed = toOwnFlac (f, temp.getFile()) ? juce::SHA256 (temp.getFile()).toHexString() : String ("no");
            if (packed == hashOf (wanted) && project.import (temp.getFile(), ProjectFolder::Kind::audio, f.getFileNameWithoutExtension()) == wanted)
                s.found.insert (wanted);
            else if (called)
                s.different.insert (wanted);
        }
    }
    for (auto& f : s.found)
        s.different.erase (f);
    return s;
}

//==============================================================================
Unpacked::Unpacked (File f, std::function<void()> r) : folder (std::move (f)), ready (std::move (r)) {}

Unpacked::~Unpacked()     { stop(); }

void Unpacked::stop()
{
    pool.removeAllJobs (true, 30000);
    cancelPendingUpdate();
}

File Unpacked::get (const String& name, const File& shared)
{
    if (! isCompressed (name))
        return shared;

    const auto target = folder.getChildFile (name.upToLastOccurrenceOf (".", false, false) + ".wav");
    if (! target.existsAsFile() && shared.existsAsFile() && busy.insert (name).second)
        pool.addJob ([this, shared, target]
        {
            if (toWav (shared, target))
                triggerAsyncUpdate();
        });
    return target;
}
} // namespace nd::lossless
