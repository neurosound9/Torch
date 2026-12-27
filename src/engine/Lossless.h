#pragma once
#include "../net/ProjectFolder.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <functional>
#include <map>
#include <set>

/** Audio is kept and sent as FLAC, which is smaller than WAV and gives back the same samples.
    It is played from an unpacked copy, because a compressed file cannot be read fast enough at the
    moment somebody presses play. */
namespace nd::lossless
{
using juce::File;
using juce::String;

/** Writes a FLAC with exactly the same samples, and reads it again to be sure. Returns false, and leaves
    nothing behind, if that is not possible (32-bit files) or does not make it smaller. */
bool toFlac (const File& source, const File& target);
/** Writes a WAV with exactly the same samples. */
bool toWav (const File& source, const File& target);

/** Writes one channel as a mono WAV with exactly the same samples. */
bool toMono (const File& source, int channel, const File& target);

/** Whether two files hold exactly the same samples, whatever they are packed in. */
bool same (const File&, const File&);

bool canBeCompressed (const String& fileName);      ///< WAV or AIFF
bool isCompressed (const String& fileName);         ///< FLAC, OGG...

/** Copies a file into the project, as FLAC if possible. Returns its shared name, or an empty string. */
String import (const File& source, ProjectFolder&, const File& unpackedFolder, ProjectFolder::Kind = ProjectFolder::Kind::audio, const String& title = {});

/** What is known of a shared file that is not here. */
struct Sought
{
    std::set<String> names;             ///< what it may be called, in lower case and without an extension
    double seconds = 0;                 ///< 0: not known
    juce::int64 size = 0;               ///< of the shared file itself. 0: not known
};
struct Search
{
    std::set<String> found;             ///< these are in the project now
    std::set<String> different;         ///< there was a file with this name and length, but it is not the same sound
    int seen = 0;                       ///< how many audio files there were
};
/** Looks through a folder, and the folders in it, for files that are missing in the project, and copies them there. By size, or by
    length, whatever they are called; in which format does not matter. Only the very same sound is taken. Takes its time. */
Search findSame (const File& folder, const std::map<String, Sought>&, ProjectFolder&, const std::function<bool()>& goOn = {});

/** The files the engine plays from. Unpacks in the background what is needed. */
class Unpacked : private juce::AsyncUpdater
{
public:
    /** "ready" is called on the message thread when something has been unpacked. */
    Unpacked (File folder, std::function<void()> ready);
    ~Unpacked() override;

    /** Before the owner goes away. */
    void stop();

    /** Where a shared file can be played from. The file may not exist yet. */
    File get (const String& sharedName, const File& shared);
    /** Another project. */
    void setFolder (const File& f)          { folder = f; busy.clear(); }
    File getFolder() const                  { return folder; }

private:
    File folder;
    const std::function<void()> ready;
    std::set<String> busy;              ///< and what cannot be read, so that it is not tried for ever
    juce::ThreadPool pool { juce::ThreadPoolOptions().withThreadName ("Torch unpack").withNumberOfThreads (2) };
    void handleAsyncUpdate() override       { ready(); }
};
} // namespace nd::lossless
