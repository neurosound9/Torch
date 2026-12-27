#include "ChatLog.h"
#include "Wire.h"

namespace nd
{
static juce::int64 timeOf (const juce::var& m)     { return (juce::int64) m["time"]; }

juce::var ChatLog::checked (const juce::var& m)
{
    const auto id = m["id"].toString().substring (0, 64), attached = m["file"].toString(), text = m["text"].toString().trim().substring (0, longestText);
    if (id.isEmpty() || timeOf (m) <= 0 || (attached.isNotEmpty() && ! Document::isValidSharedFile (attached)) || (attached.isEmpty() && text.isEmpty()))
        return {};
    return message ("said", { { "id", id }, { "from", m["from"].toString().substring (0, 40) }, { "time", timeOf (m) }, { "text", text }, { "to", text.startsWith (m["to"].toString()) ? m["to"].toString() : juce::String() },
                              { "file", attached }, { "title", m["title"].toString().substring (0, 200) }, { "size", (juce::int64) m["size"] } });
}

void ChatLog::close()
{
    file = juce::File();
    messages.clear();
    ids.clear();
}

void ChatLog::open (const juce::File& f)
{
    close();
    file = f;
    const auto text = f.existsAsFile() ? f.loadFileAsString() : juce::String();
    if (text.isNotEmpty() && ! text.endsWithChar ('\n'))
        f.appendText ("\n", false, false, nullptr);         // it was cut off in the middle of a line
    juce::StringArray lines;
    lines.addLines (text);
    for (auto& line : lines)
        place (checked (juce::JSON::parse (line)));
}

bool ChatLog::add (const juce::var& said)
{
    const auto m = checked (said);
    if (! place (m))
        return false;
    if (isOpen())
        file.appendText (juce::JSON::toString (m, true) + "\n", false, false, nullptr);
    return true;
}

bool ChatLog::place (const juce::var& m)
{
    if (! m.isObject() || ! ids.insert (m["id"].toString()).second)
        return false;
    messages.insert (std::upper_bound (messages.begin(), messages.end(), timeOf (m), [] (juce::int64 t, auto& o) { return t < timeOf (o); }), m);
    return true;
}
} // namespace nd
