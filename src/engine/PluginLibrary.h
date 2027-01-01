#pragma once
#include "../core/Effects.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <map>
#include <set>
#include <thread>

namespace nd
{
/** The VST3 plugins on this computer.

    Looking into a plugin means running its code, and some crash or hang when that happens.
    So every new file is opened by a second, invisible copy of the application. What it finds
    is kept in a file, and only new or changed plugins are looked at again: at the start the list
    is just compared with the folders. A few are opened at once.
*/
class PluginLibrary : public juce::ChangeBroadcaster
{
public:
    explicit PluginLibrary (juce::File listFile);
    ~PluginLibrary() override;

    struct Item
    {
        PluginRef ref;
        String maker;
        String kind;                                            ///< what the maker calls it, such as "Instrument|Synth"
    };
    std::vector<Item> all (bool withHidden = false) const;      ///< by maker, then name

    /** One that the menus do not show. Projects play it all the same. */
    bool isHidden (const PluginRef&) const;
    void setHidden (const PluginRef&, bool);

    /** The plugin on this computer that a project means, or nullptr. */
    std::unique_ptr<juce::PluginDescription> find (const PluginRef&) const;
    /** Whether it works on clips itself, like Melodyne. */
    bool isAra (const PluginRef&) const;

    /** Looks for new plugins in the background. Sends change messages on the way and at the end. */
    void scan (bool everythingAgain = false);
    bool isScanning() const                 { return scanning; }
    /** What is being looked at, for people who wait. */
    String getProgress() const;

    /** Where the system keeps its plugins, and the folders that somebody added. */
    static juce::FileSearchPath standardFolders();
    juce::StringArray ownFolders() const;
    /** What lies only in a folder that is gone from here is forgotten with the next scan. */
    void setOwnFolders (const juce::StringArray&);
    /** Files that were opened, and nothing came of it. */
    juce::StringArray failed() const;
    /** Opens these again, in the background. */
    void retry (const juce::StringArray& files);

    /** The part that runs in the second copy: opens one plugin file and writes down what is in it.
        Returns false if the command line does not ask for it. */
    static bool runScanner (const juce::StringArray& commandLine);

private:
    const juce::File listFile;
    juce::KnownPluginList list;
    struct Seen
    {
        String stamp;                           ///< size and time of the program inside
        int interrupted = 0;                    ///< how often Torch was closed while waiting for it
    };
    juce::StringArray own;
    std::set<String> hidden;                    ///< as PluginRef writes them
    std::map<String, Seen> seen;                ///< by path: every file that was opened, also those that crashed or held nothing
    std::thread worker;
    std::atomic<bool> scanning { false }, stop { false };
    mutable juce::CriticalSection lock;
    String progress;

    void load();
    void save() const;
    void look (const juce::StringArray& files);
    void open (const String& path);
    static String stamp (const juce::File&);
};
} // namespace nd
