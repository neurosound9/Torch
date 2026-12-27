#pragma once
#include "../core/Document.h"
#include <set>
#include <vector>

namespace nd
{
/** The text chat of a project, in the order of its dates. Everybody has all of it in their own folder, as one line of JSON for each
    message, so it can be read without the host, and what somebody wrote in the meantime finds its place later. */
class ChatLog
{
public:
    /** What is there already in the file. */
    void open (const juce::File&);
    void close();
    bool isOpen() const                                 { return file != juce::File(); }

    /** False if it is known already, or is not a message. Writes it down at once. */
    bool add (const juce::var& said);
    bool knows (const juce::String& id) const           { return ids.count (id) != 0; }
    /** The oldest first: "id", "from", "time" (ms since 1970), "text", and "file", "title", "size" of an attachment. */
    const std::vector<juce::var>& all() const           { return messages; }

    /** Only what belongs into a message, or nothing if it is none. */
    static juce::var checked (const juce::var&);
    static constexpr int longestText = 4000;

private:
    juce::File file;
    std::vector<juce::var> messages;
    std::set<juce::String> ids;
    bool place (const juce::var&);
};
} // namespace nd
