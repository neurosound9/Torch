#pragma once
#include "../core/Document.h"

/** The language of Claude itself. Its "chat completions" are meant for trying things out only, and there the whole
    conversation would be paid for again with every step. */
namespace nd::ai::claude
{
/** The request, from messages and tools as "chat completions" knows them.
    What came before the current request, instructions and tools are read from the cache. */
var body (const String& model, const juce::Array<var>& messages, const var& tools);

/** Collects the pieces of an answer. */
class Reader
{
public:
    void add (const var& event);
    /** As it has to be sent back while the same request goes on, thoughts included. */
    var blocks() const;

    String text, finish;                                ///< finish: "stop", "tool_calls", "length" or "refusal"
    struct Call { String id, name, arguments; };
    std::vector<Call> calls() const;

private:
    struct Block { var content; String json; };
    std::vector<Block> all;
};
} // namespace nd::ai::claude
