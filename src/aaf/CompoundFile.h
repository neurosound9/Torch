#pragma once
#include <juce_core/juce_core.h>
#include <functional>
#include <memory>
#include <vector>

namespace nd::aaf
{
/** An entry of a compound file (the format of old Office documents, and of AAF): a folder or a stream.
    Large streams are written by a function, so that hours of sound never have to be in memory. */
struct Entry
{
    juce::String name;
    juce::MemoryBlock classId { 16, true };     ///< folders only
    bool folder = true;
    std::vector<std::unique_ptr<Entry>> children;

    juce::MemoryBlock data;
    juce::int64 size = 0;
    std::function<bool (juce::OutputStream&)> writer;       ///< writes exactly "size" bytes, instead of "data"

    Entry& folderNamed (const juce::String&);               ///< found, or made
    void stream (const juce::String&, juce::MemoryBlock);
    void stream (const juce::String&, juce::int64 size, std::function<bool (juce::OutputStream&)>);
};

/** Writes the whole file at once. */
bool writeCompoundFile (const Entry& root, juce::OutputStream&);
} // namespace nd::aaf
