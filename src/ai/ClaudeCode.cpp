#include "ClaudeCode.h"
#include <juce_events/juce_events.h>

namespace nd::ai
{
using juce::File;

namespace
{
constexpr const char* keyName = "TORCH_MCP_KEY";
constexpr const char* ourTools = "mcp__torch__";

var object (std::initializer_list<std::pair<const char*, var>> values)
{
    auto* o = new juce::DynamicObject();
    for (auto& [k, v] : values)
        o->setProperty (k, v);
    return o;
}

/** The text of an answer, which is a list of pieces or a text by itself. */
String textOf (const var& content)
{
    auto* all = content.getArray();
    if (all == nullptr)
        return content.toString();
    juce::StringArray out;
    for (auto& c : *all)
        if (c["type"].toString() == "text")
            out.add (c["text"].toString());
    return out.joinIntoString ("\n");
}
} // namespace

File ClaudeCode::find()
{
    const auto home = File::getSpecialLocation (File::userHomeDirectory);
   #if JUCE_WINDOWS
    const String name ("claude.exe");
    juce::Array<File> places { home.getChildFile (".local/bin"),
                               File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("npm/node_modules/@anthropic-ai/claude-code/bin") };
    const char* const between = ";";
   #else
    const String name ("claude");
    juce::Array<File> places { home.getChildFile (".local/bin"), home.getChildFile (".claude/local"), File ("/opt/homebrew/bin"), File ("/usr/local/bin") };
    const char* const between = ":";
   #endif
    for (auto& p : juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("PATH", {}), between, "\""))
        if (const auto path = p.unquoted().trim(); File::isAbsolutePath (path))
            places.add (File (path));
    // programs that were not started in a terminal do not have these in their PATH
   #if JUCE_WINDOWS
    for (int i = places.size(); --i >= 0;)
        places.add (places[i].getChildFile ("node_modules/@anthropic-ai/claude-code/bin"));
   #else
    for (auto& version : home.getChildFile (".nvm/versions/node").findChildFiles (File::findDirectories, false))
        places.add (version.getChildFile ("bin"));
   #endif
    for (auto& p : places)
        if (const auto f = p.getChildFile (name); f.existsAsFile())
            return f;
    return {};
}

bool ClaudeCode::openToSignIn (const File& program, const File& folder)
{
   #if JUCE_WINDOWS
    juce::ignoreUnused (folder);
    return program.startAsProcess ("auth login");       // a program for the console gets a window of its own
   #else
    // a terminal opens files that end like this
    folder.createDirectory();
    const auto script = folder.getChildFile ("Sign in.command");
    if (! script.replaceWithText ("#!/bin/sh\nexec '" + program.getFullPathName().replace ("'", "'\\''") + "' auth login\n", false, false, "\n") || ! script.setExecutePermission (true))
        return false;
   #if JUCE_MAC
    return script.startAsProcess();
   #else
    const File terminal ("/usr/bin/x-terminal-emulator");
    return terminal.existsAsFile() && terminal.startAsProcess ("-e \"" + script.getFullPathName() + "\"");
   #endif
   #endif
}

bool ClaudeCode::isSignedIn (const File& program)
{
    juce::ChildProcess p;
    if (! p.start (juce::StringArray { program.getFullPathName(), "auth", "status" }, juce::ChildProcess::wantStdOut))
        return false;
    if (! p.waitForProcessToFinish (15000))
    {
        p.kill();
        return false;
    }
    return (bool) juce::JSON::parse (p.readAllProcessOutput())["loggedIn"];
}

juce::StringArray ClaudeCode::arguments (const Order& o, const File& instructions)
{
    // the key itself is in the environment: what a program was started with can be seen by others
    const auto tools = object ({ { "mcpServers", object ({ { "torch", object ({ { "type", "http" }, { "url", o.address },
                                                                               { "headers", object ({ { "Authorization", "Bearer ${" + String (keyName) + "}" } }) } }) } }) } });
    juce::StringArray a { "-p", "--output-format", "stream-json", "--verbose", "--include-partial-messages",
                          "--tools", "", "--strict-mcp-config", "--mcp-config", juce::JSON::toString (tools, true), "--allowedTools", "mcp__torch",
                          "--permission-mode", "dontAsk", "--setting-sources", "", "--disable-slash-commands",
                          "--system-prompt-file", instructions.getFullPathName() };
    if (o.model.isNotEmpty())
        a.addArray (juce::StringArray { "--model", o.model });
    // it comes from the folder of the project, which somebody else may have made: a number and nothing else, no option and no file
    if (o.conversation.length() == 36 && o.conversation.containsOnly ("0123456789abcdefABCDEF-") && ! o.conversation.startsWithChar ('-'))
        a.addArray (juce::StringArray { "--resume", o.conversation });
    return a;
}

std::vector<ClaudeCode::Event> ClaudeCode::read (const String& line)
{
    using Kind = Event::Kind;
    const auto v = juce::JSON::parse (line);
    const auto type = v["type"].toString();
    if (! v.isObject() || v["parent_tool_use_id"].toString().isNotEmpty())
        return {};
    if (type == "system" && v["subtype"].toString() == "init")
    {
        auto* tools = v["tools"].getArray();
        if (tools == nullptr)
            return { { Kind::failed, "Claude Code does not say which tools it has, so it was stopped. Please update it." } };
        for (auto& t : *tools)
            if (! t.toString().startsWith (ourTools))
                return { { Kind::failed, "Claude Code came with a tool that is not from TORCH (" + t.toString() + "), so it was stopped." } };
        if (tools->isEmpty())
            return { { Kind::failed, "Claude Code could not reach the tools of TORCH." } };
        const auto paid = v["apiKeySource"].toString();
        return { { Kind::begun, v["session_id"].toString(), v["model"].toString(), paid.isNotEmpty() && paid != "none" } };
    }
    if (type == "stream_event")
    {
        const auto& e = v["event"];
        const auto what = e["type"].toString();
        if (what == "content_block_start")
        {
            const auto block = e["content_block"]["type"].toString();
            if (block == "text")
                return { { Kind::newText, e["content_block"]["text"].toString() } };
            if (block == "tool_use")
                return { { Kind::tool, e["content_block"]["name"].toString().replace (ourTools, "") } };
        }
        else if (what == "content_block_delta" && e["delta"]["type"].toString() == "text_delta")
            return { { Kind::text, e["delta"]["text"].toString() } };
    }
    else if (type == "user")
    {
        std::vector<Event> out;
        if (auto* all = v["message"]["content"].getArray())
            for (auto& c : *all)
                if (c["type"].toString() == "tool_result")
                    out.push_back ({ Kind::toolAnswer, textOf (c["content"]) });
        return out;
    }
    else if (type == "result")
    {
        if (! (bool) v["is_error"])
            return { { Kind::done, v["result"].toString() } };
        auto why = v["result"].toString();
        if (why.isEmpty())
            if (auto* all = v["errors"].getArray(); all != nullptr && ! all->isEmpty())
                why = all->getReference (0).toString();
        return { { Kind::failed, why.isNotEmpty() ? why : v["subtype"].toString() } };
    }
    return {};
}

ClaudeCode::ClaudeCode (const Order& o, std::function<void (const Event&)> t) : told (std::move (t))
{
    self = this;
    thread = std::thread ([this, o] { run (o); });
}

ClaudeCode::~ClaudeCode()
{
    {
        const juce::ScopedLock sl (lock);
        leaving = true;
        if (program != nullptr)
            program->stop();
    }
    thread.join();
}

void ClaudeCode::tell (const Event& e)
{
    juce::MessageManager::callAsync ([weak = self, e]
    {
        if (weak != nullptr)
            if (const auto f = weak->told)      // it may delete this
                f (e);
    });
}

void ClaudeCode::run (const Order& o)
{
    using Kind = Event::Kind;
    o.folder.createDirectory();
    const juce::TemporaryFile request (o.folder.getChildFile ("request.txt")), instructions (o.folder.getChildFile ("instructions.txt")), errors (o.folder.getChildFile ("errors.txt"));
    if (! request.getFile().replaceWithText (o.request, false, false, "\n") || ! instructions.getFile().replaceWithText (o.instructions, false, false, "\n"))
        return tell ({ Kind::failed, "TORCH can't write into " + o.folder.getFullPathName() + "." });

    Program::Order p;
    p.file = o.program;
    p.arguments = arguments (o, instructions.getFile());
    p.folder = o.folder;
    p.input = request.getFile();
    p.errors = errors.getFile();
    p.environment.set (keyName, o.key);
    p.environment.set ("CLAUDE_CODE_DISABLE_AUTO_MEMORY", "1");
    {
        const juce::ScopedLock sl (lock);
        if (leaving)
            return;
        program = Program::start (p);
    }
    if (program == nullptr)
        return tell ({ Kind::failed, "Claude Code could not be started." });

    std::string text;
    char block[16384];
    std::vector<Event> last;
    for (int n; (n = program->read (block, sizeof (block))) > 0;)
    {
        text.append (block, (size_t) n);
        size_t from = 0;
        for (size_t end; (end = text.find ('\n', from)) != std::string::npos; from = end + 1)
            for (auto& e : read (String::fromUTF8 (text.data() + from, (int) (end - from))))
            {
                if (e.kind == Kind::failed)
                {
                    program->stop();            // before anything else happens
                    return tell (e);
                }
                if (e.kind == Kind::done)
                    last = { e };               // it still writes the conversation down
                else
                    tell (e);
            }
        text.erase (0, from);
    }
    if (! last.empty())
        tell (last.front());
    else if (! leaving)
    {
        const auto why = errors.getFile().loadFileAsString().trim();
        tell ({ Kind::failed, why.isNotEmpty() ? why.substring (0, 400) : String ("Claude Code ended without an answer.") });
    }
}
} // namespace nd::ai
