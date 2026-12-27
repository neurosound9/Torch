#pragma once
#include "ProjectFolder.h"
#include "Invite.h"
#include <memory>
#include <functional>
#include <set>

namespace nd
{
/** Copies files between the local project folder and the others in the background.

    A file is named after the SHA-256 of its contents, so it never changes, is sent
    once, and is checked after every transfer. Uploads and downloads have a thread and
    a connection each and pick up where they stopped after an interruption.
    Uploads go to the server. It may send a download on to another guest who has the file, or is just getting it.
*/
class FileSync
{
public:
    FileSync (ServerAddress, std::shared_ptr<ProjectFolder>);
    ~FileSync();

    void upload (const juce::String& name);
    void download (const juce::String& name);
    /** Not needed any more: also ends what is under way. What has arrived stays, and it can go on from there later. */
    void drop (const juce::String& name);
    /** Perhaps it comes another way: is not asked for before so many ms have passed. 0: it may come now. */
    void hold (const juce::String& name, double ms);
    /** It has been found on this computer and is in the project now: ends what is under way. */
    void cameOtherwise (const juce::String& name);
    /** The server has this file now, or the beginning of it: ask for it now instead of at the next retry. */
    void announced (const juce::String& name);
    /** Another project now: forgets what was still to be done. */
    void forgetAll();
    /** What is still to be done. */
    std::set<juce::String> uploading() const, downloading() const;

    /** The number the server knows us by. */
    void setPerson (int id)                         { *person = id; }
    /** Live sound is going around: files leave room for it. */
    void setTalking (bool b)                        { *talking = b; }

    bool isHere (const juce::String& name) const    { return folder->isHere (name); }
    juce::File fileFor (const juce::String& name) const { return folder->fileFor (name); }

    struct Progress
    {
        int uploads = 0, downloads = 0;             ///< files that are still to be sent and to be received
        double up = 0, down = 0;                    ///< bytes in a second, at the moment
        juce::int64 upLeft = 0, upAll = 0, downLeft = 0, downAll = 0;   ///< bytes, since there was last nothing to do. Files of unknown size do not count
    };
    Progress getProgress() const;

    /** One file on its way, or waiting for it. */
    struct Transfer
    {
        enum class State { active, queued, paused, done };      ///< paused: no longer needed when it was dropped
        juce::String name;
        bool up = false;
        State state = State::queued;
        juce::int64 size = 0, at = 0;               ///< size is 0 while it is not known
        double speed = 0;
        int from = 0;                               ///< the person who gives it to us, 0 for the server
    };
    /** Those under way first, then what waits, what is paused, and what is done since the queue was last empty. */
    std::vector<Transfer> getTransfers() const;
    /** Files to come of which the size is not known yet, and what to do when it is. */
    juce::StringArray sizesWanted (int most) const;
    void setSize (const juce::String& name, juce::int64 size);

private:
    class Worker;
    const ServerAddress address;
    const std::shared_ptr<ProjectFolder> folder;
    const std::shared_ptr<std::atomic<int>> person = std::make_shared<std::atomic<int>> (0);
    const std::shared_ptr<std::atomic<bool>> talking = std::make_shared<std::atomic<bool>> (false);
    std::unique_ptr<Worker> uploader, downloader;
};
} // namespace nd
