#include "Claude.h"

namespace nd::ai::claude
{
namespace
{
var object (std::initializer_list<std::pair<const char*, var>> values)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : values)
        o->setProperty (k, v);
    return o;
}

var textBlock (const String& s)     { return object ({ { "type", "text" }, { "text", s } }); }

void keepUntilHere (const var& block)
{
    if (auto* o = block.getDynamicObject())
        o->setProperty ("cache_control", object ({ { "type", "ephemeral" } }));
}
} // namespace

var body (const String& model, const juce::Array<var>& messages, const var& tools)
{
    int request = 0;
    for (int i = 0; i < messages.size(); ++i)
        if (messages.getReference (i)["role"].toString() == "user")
            request = i;

    String system;
    juce::Array<var> out;
    const auto add = [&out] (const char* role, const juce::Array<var>& blocks)
    {
        // answers of several tools belong into one message
        if (! out.isEmpty() && out.getReference (out.size() - 1)["role"].toString() == role)
            out.getReference (out.size() - 1)["content"].getArray()->addArray (blocks);
        else
            out.add (object ({ { "role", role }, { "content", blocks } }));
    };
    for (int i = 0; i < messages.size(); ++i)
    {
        const auto& m = messages.getReference (i);
        const auto role = m["role"].toString(), text = m["content"].toString();
        if (role == "system")
        {
            system << text;
            continue;
        }
        if (i == request && ! out.isEmpty())
            if (auto* before = out.getReference (out.size() - 1)["content"].getArray(); ! before->isEmpty())
                keepUntilHere (before->getLast());
        if (role == "user")
            add ("user", { textBlock (text) });
        else if (role == "tool")
            add ("user", { object ({ { "type", "tool_result" }, { "tool_use_id", m["tool_call_id"] }, { "content", text }, { "is_error", text.startsWith ("ERROR") } }) });
        else if (auto* own = m["blocks"].getArray(); own != nullptr && i > request)
            add ("assistant", *own);
        else
        {
            juce::Array<var> blocks;
            if (text.trim().isNotEmpty())
                blocks.add (textBlock (text));
            if (auto* calls = m["tool_calls"].getArray())
                for (auto& c : *calls)
                {
                    const auto input = juce::JSON::parse (c["function"]["arguments"].toString());
                    blocks.add (object ({ { "type", "tool_use" }, { "id", c["id"] }, { "name", c["function"]["name"] }, { "input", input.isObject() ? input : object ({}) } }));
                }
            if (! blocks.isEmpty())
                add ("assistant", blocks);
        }
    }

    juce::Array<var> named;
    if (auto* list = tools.getArray())
        for (auto& t : *list)
            named.add (object ({ { "name", t["function"]["name"] }, { "description", t["function"]["description"] }, { "input_schema", t["function"]["parameters"] } }));
    const auto told = textBlock (system);
    keepUntilHere (told);
    return object ({ { "model", model }, { "max_tokens", 16000 }, { "stream", true }, { "system", juce::Array<var> { told } }, { "tools", named }, { "messages", out },
                     { "cache_control", object ({ { "type", "ephemeral" } }) } });
}

//==============================================================================
void Reader::add (const var& event)
{
    const auto type = event["type"].toString();
    if (type == "message_delta")
    {
        if (const auto why = event["delta"]["stop_reason"].toString(); why.isNotEmpty())
            finish = why == "tool_use" ? "tool_calls" : why == "max_tokens" || why == "model_context_window_exceeded" ? "length" : why == "refusal" ? "refusal" : "stop";
        return;
    }
    const int at = event["index"];
    if (at < 0 || at > 999)
        return;
    if (type == "content_block_start" && event["content_block"].isObject())
    {
        all.resize (juce::jmax (all.size(), (size_t) at + 1));
        all[(size_t) at] = { event["content_block"].clone(), {} };
        text << event["content_block"]["text"].toString();
    }
    else if (type == "content_block_delta" && (size_t) at < all.size())
    {
        auto& b = all[(size_t) at];
        const auto& delta = event["delta"];
        const auto longer = [&b] (const char* key, const String& more) { b.content.getDynamicObject()->setProperty (key, b.content[key].toString() + more); };
        const auto kind = delta["type"].toString();
        if (kind == "text_delta")
        {
            longer ("text", delta["text"].toString());
            text << delta["text"].toString();
        }
        else if (kind == "thinking_delta")      longer ("thinking", delta["thinking"].toString());
        else if (kind == "signature_delta")     longer ("signature", delta["signature"].toString());
        else if (kind == "input_json_delta")    b.json << delta["partial_json"].toString();
    }
}

var Reader::blocks() const
{
    juce::Array<var> out;
    for (auto& b : all)
    {
        if (! b.content.isObject() || (b.content["type"].toString() == "text" && b.content["text"].toString().trim().isEmpty()))
            continue;
        auto c = b.content.clone();
        if (c["type"].toString() == "tool_use")
            if (const auto input = juce::JSON::parse (b.json); input.isObject())
                c.getDynamicObject()->setProperty ("input", input);
        out.add (c);
    }
    return out;
}

std::vector<Reader::Call> Reader::calls() const
{
    std::vector<Call> out;
    for (auto& b : all)
        if (b.content["type"].toString() == "tool_use")
            out.push_back ({ b.content["id"].toString(), b.content["name"].toString(), b.json });
    return out;
}
} // namespace nd::ai::claude
