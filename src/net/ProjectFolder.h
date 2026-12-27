#pragma once
#include "../core/Document.h"
#include <map>
#include <mutex>
#include <set>

namespace nd
{
/** Everything that belongs to a project lies in one folder, which can be moved or copied as a whole:

        My Song/
            My Song.torch       the project itself
            Audio/              recordings and imported audio
            Renders/            exports
            Plugins/            settings of plugins
            Frozen/             finished sound of tracks, for people who don't have the plugins
            Chat/               files from the chat
            Backups/            older states of the project
            Data/               the list of files, and edits since the project was last written
            Cache/              can be deleted at any time

    Between programs a file is named after the SHA-256 of its contents. On disk it has a name that says something,
    and Data/files.txt knows which is which. Somebody may rename files or put them into subfolders: they are found
    again by their contents.

    Host and client of one program use the same object, from several threads.
*/
class ProjectFolder
{
public:
    enum class Kind { audio, plugins, frozen, chat };

    ProjectFolder() = default;
    explicit ProjectFolder (const juce::File& root)     { open (root); }

    /** Reads the list, and looks for files that are not where they were. */
    void open (const juce::File& root);
    juce::File root() const;
    bool isOpen() const                                 { return root() != juce::File(); }

    juce::File folder (const char* name) const          { return root().getChildFile (name); }
    juce::File renders() const                          { return folder ("Renders"); }
    juce::File backups() const                          { return folder ("Backups"); }
    juce::File recordings() const                       { return folder ("Recordings"); }
    juce::File data() const                             { return folder ("Data"); }
    juce::File cache() const                            { return folder ("Cache"); }

    /** Where a shared file lies. If it is not here, a path where there is nothing. */
    juce::File fileFor (const String& sharedName) const;
    bool isHere (const String& sharedName) const        { return fileFor (sharedName).existsAsFile(); }
    /** "Audio/Vocal 1.flac": tells the others what to call it. */
    String placeOf (const String& sharedName) const;

    /** For a file on its way. */
    juce::File partFor (const String& sharedName, const String& suffix = {}) const;
    /** A file that others may read while it is still being written. */
    struct Arriving
    {
        const juce::int64 size;
        const String place;

        Arriving (juce::File part, juce::int64 has, juce::int64 all, String p) : size (all), place (std::move (p)), at (std::move (part)), have (has) {}
        /** -1: it did not work out, 0: not there yet. */
        int read (juce::int64 from, void* to, int most);
        void reached (juce::int64 to);

    private:
        friend class ProjectFolder;
        std::mutex lock;
        juce::File at;
        std::unique_ptr<juce::FileInputStream> in;      ///< on Windows no open file can be moved or deleted, so not for longer than allowed
        juce::int64 have = 0;
        bool over = false, settled = false;             ///< settled: "at" is its place in the project
    };
    /** nullptr if somebody else is writing the same file already. */
    std::shared_ptr<Arriving> beginArriving (const String& sharedName, const juce::File& part, juce::int64 size, const String& place);
    void endArriving (const String& sharedName, const std::shared_ptr<Arriving>&);
    std::shared_ptr<Arriving> arriving (const String& sharedName) const;

    /** Moves a complete file to its place. The place may come from anybody: only its folder's kind and a safe name are used. */
    bool keep (const String& sharedName, const juce::File& complete, const String& place);

    /** Copies a file into the folder and returns its shared name, or an empty string. */
    String import (const juce::File& source, Kind, const String& title = {});

    /** Every shared file of a kind that is here. */
    std::vector<String> all (Kind) const;
    /** Moves a file to the recycle bin of the system, and forgets it. */
    bool discard (const String& sharedName);

    /** Where files were before they were copied into the project, on this computer. Not known for those that came from others. */
    void addOrigins (const std::vector<std::pair<String, juce::File>>&);
    std::multimap<String, juce::File> origins() const;
    /** Whether a file lies in the folder of this or any other Torch project. */
    bool isInAProject (const juce::File&) const;

    // ---- the project file
    static constexpr const char* extension = ".torch";
    /** The project file in a folder, or File() if there is none. */
    static juce::File projectFileIn (const juce::File& folder);
    /** What a project's list says is in its folder, as far as it is there. Changes nothing. */
    static std::map<String, juce::File> filesIn (const juce::File& folder);
    /** The number of the project in a file or folder: it stays the same wherever the project goes. */
    static String idOf (const juce::File& projectFile);
    /** Copies the project file to Backups, and lets the oldest copies go. */
    static void backUp (const juce::File& projectFile);
    /** Before a newer TORCH writes into a project for the first time: a copy as it was, which is never deleted, with what the journal had. */
    static void keepOld (const juce::File& projectFile, const juce::File& journal = {});

    /** Writes a project with everything that the document uses into a new folder. Takes its time. */
    juce::Result saveCopy (const Document&, const juce::File& target) const;
    static bool write (const juce::File& projectFile, const Document&, const String& id, const juce::var& more = {});

private:
    mutable std::mutex lock;
    juce::File top;
    std::map<String, String> places;            ///< shared name -> path from the root, with /
    std::set<String> taken;                     ///< the same paths in lower case
    mutable std::mutex onTheWay;                ///< for the next one; taken before "lock"
    std::map<String, std::shared_ptr<Arriving>> coming;

    juce::File originsFile() const              { return top.getChildFile ("Data/origins.txt"); }
    juce::File listFile() const                 { return top.getChildFile ("Data/files.txt"); }
    String freePlace (const String& wanted, const String& sharedName) const;
    void remember (const String& sharedName, const String& place);
    void findLost();
};
} // namespace nd
