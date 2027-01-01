#include "Assistant.h"

namespace nd::ai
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

/** What only Claude itself understands is not for other servers, and not for the file. */
var withoutBlocks (const var& message)
{
    if (message["blocks"].isVoid())
        return message;
    auto m = message.clone();
    m.getDynamicObject()->removeProperty ("blocks");
    return m;
}

String trimmed (const String& s, int longest)      { return s.length() > longest ? s.substring (0, longest) + "..." : s; }

/** The end of the JSON object that begins here, or -1. */
int endOfObject (const String& s, int from)
{
    int depth = 0;
    bool inText = false;
    for (int i = from; i < s.length(); ++i)
    {
        const auto c = s[i];
        if (inText)
        {
            if (c == '\\')          ++i;
            else if (c == '"')      inText = false;
        }
        else if (c == '"')          inText = true;
        else if (c == '{')          ++depth;
        else if (c == '}' && --depth == 0)
            return i + 1;
    }
    return -1;
}

/** Without everything from "from" to "to", which may be missing at the end. */
String without (String s, const char* from, const char* to)
{
    for (;;)
    {
        const auto a = s.indexOf (from);
        if (a < 0)
            return s;
        const auto b = s.indexOf (a, to);
        s = s.substring (0, a) + (b < 0 ? String() : s.substring (b + (int) strlen (to)));
    }
}
} // namespace

bool isStrong (const String& model, int room)
{
    if (room > 0 && room < 24000)
        return false;
    const auto name = model.toLowerCase().fromLastOccurrenceOf ("/", false, false);
    // "70b", "8x22b": billions of parameters
    for (int i = 1; i < name.length(); ++i)
        if (name[i] == 'b' && juce::CharacterFunctions::isDigit (name[i - 1]) && ! juce::CharacterFunctions::isLetterOrDigit (name[i + 1]))
        {
            int from = i;
            while (from > 0 && (juce::CharacterFunctions::isDigit (name[from - 1]) || name[from - 1] == '.'))
                --from;
            const auto size = name.substring (from, i).getDoubleValue() * (from > 0 && name[from - 1] == 'x' ? juce::jmax (1, std::abs (name.substring (0, from - 1).getTrailingIntValue())) : 1);
            return size >= 70;
        }
    if (name.contains ("nano") || name.contains ("gpt-3") || name.contains ("distill"))
        return false;
    for (auto* known : { "claude", "gpt-", "chatgpt", "gemini", "grok", "deepseek", "kimi", "mistral-large", "qwen-max", "qwen-plus", "glm-4", "glm-5" })
        if (name.contains (known))
            return true;
    return name.length() >= 2 && name[0] == 'o' && juce::CharacterFunctions::isDigit (name[1]);        // o3, o4-mini
}

//==============================================================================
void Assistant::Answer::add (const var& piece)
{
    if (const auto& e = piece["error"]; ! e.isVoid())
    {
        error = e.isObject() ? e["message"].toString() : e.toString();
        return;
    }
    auto* choices = piece["choices"].getArray();
    if (choices == nullptr || choices->isEmpty())
        return;
    const auto& choice = choices->getReference (0);
    if (const auto f = choice["finish_reason"].toString(); f.isNotEmpty())
        finish = f;
    const auto& delta = choice["delta"].isObject() ? choice["delta"] : choice["message"];
    if (delta["content"].isString())
        text << delta["content"].toString();
    if (auto* list = delta["tool_calls"].getArray())
        for (int i = 0; i < list->size(); ++i)
        {
            const auto& c = list->getReference (i);
            const auto at = c["index"].isVoid() ? (choice["delta"].isObject() && ! calls.empty() && c["id"].toString().isEmpty() ? (int) calls.size() - 1 : i) : (int) c["index"];
            if (at < 0 || at > 63)
                continue;
            if ((int) calls.size() <= at)
                calls.resize ((size_t) at + 1);
            auto& call = calls[(size_t) at];
            if (c["id"].toString().isNotEmpty())
                call.id = c["id"].toString();
            const auto& f = c["function"];
            if (f["name"].isString() && call.name != f["name"].toString())
                call.name << f["name"].toString();
            if (f["arguments"].isString())
                call.arguments << f["arguments"].toString();
            else if (f["arguments"].isObject())
                call.arguments = juce::JSON::toString (f["arguments"], true);
        }
}

void Assistant::Answer::findCallsInText()
{
    if (! calls.empty())
        return;
    for (int i = text.indexOfChar ('{'); i >= 0; i = text.indexOfChar (i, '{'))
    {
        const auto end = endOfObject (text, i);
        if (end < 0)
            return;
        const auto v = juce::JSON::parse (text.substring (i, end));
        const auto& o = v["function"].isObject() ? v["function"] : v;
        const auto name = o["name"].toString();
        if (! isTool (name))
        {
            ++i;                // perhaps inside of it
            continue;
        }
        auto args = o["arguments"].isVoid() ? o["parameters"] : o["arguments"];
        calls.push_back ({ {}, name, args.isString() ? args.toString() : juce::JSON::toString (args.isObject() ? args : object ({}), true) });
        text = text.substring (0, i) + text.substring (end);
    }
    if (! calls.empty())
        for (auto* mark : { "```json", "```tool_code", "```", "[TOOL_REQUEST]", "[END_TOOL_REQUEST]", "<tool_call>", "</tool_call>", "[", "]" })
            text = text.replace (mark, "");
}

String Assistant::Answer::forPeople() const
{
    auto s = without (text, "<think>", "</think>");
    s = without (s, "<|channel>thought", "<channel|>");
    if (const auto end = s.indexOf ("</think>"); end >= 0)
        s = s.substring (end + 8);
    return s.replace ("**", "").trim();
}

//============================================================================== the network
struct Assistant::Http
{
    std::unique_ptr<juce::WebInputStream> stream;
    std::atomic<bool> cancelled { false };

    void cancel()
    {
        cancelled = true;
        stream->cancel();
    }
};

void Assistant::request (const String& path, const var& body, int timeoutMs, std::function<void (int, String)> done, std::function<void (const var&)> piece, bool aside)
{
    auto url = juce::URL (base() + path);
    if (! body.isVoid())
        // the two spaces: JUCE on Linux sends an empty line too much before the body, which cuts off its end
        url = url.withPOSTData (juce::JSON::toString (body, true) + "  ");
    auto http = std::make_shared<Http>();
    http->stream = std::make_unique<juce::WebInputStream> (url, ! body.isVoid());
    http->stream->withConnectionTimeout (timeoutMs).withNumRedirectsToFollow (0)
        .withExtraHeaders ("Content-Type: application/json" + (speaksClaude() ? String ("\r\nanthropic-version: 2026-10-21") : String())
                           + (wanted.key.isEmpty() ? String() : (speaksClaude() ? "\r\nx-api-key: " : "\r\nAuthorization: Bearer ") + wanted.key));
    (aside ? besides : running) = http;

    juce::WeakReference<Assistant> weak (this);
    const auto deliver = [weak, http] (auto what)
    {
        juce::MessageManager::callAsync ([weak, http, what]
        {
            if (weak != nullptr && ! http->cancelled)
                what();
        });
    };
    network.addJob ([http, deliver, done, piece]
    {
        const bool there = http->stream->connect (nullptr);
        const auto status = there ? http->stream->getStatusCode() : 0;
        juce::MemoryOutputStream all;
        if (there && piece && status == 200)
        {
            // "data: {...}" line by line
            bool streamed = false;
            while (! http->cancelled && ! http->stream->isExhausted())
            {
                const auto line = http->stream->readNextLine();
                if (line.startsWith ("data:"))
                {
                    streamed = true;
                    const auto v = juce::JSON::parse (line.substring (5));
                    if (v.isObject())
                        deliver ([piece, v] { piece (v); });
                }
                else if (! streamed)
                    all << line << "\n";
            }
            if (! streamed)
                if (const auto v = juce::JSON::parse (all.toString()); v.isObject())
                    deliver ([piece, v] { piece (v); });
        }
        else if (there)
        {
            char block[2048];
            while (! http->cancelled && all.getDataSize() < (8u << 20))
            {
                const auto n = http->stream->read (block, sizeof (block));
                if (n <= 0)
                    break;
                all.write (block, (size_t) n);
            }
        }
        deliver ([done, status, text = all.toString()] { done (status, text); });
    });
}

String Assistant::base() const
{
    auto a = wanted.address.trim();
    if (a.isEmpty())
        a = usualAddress;
    if (! a.contains ("://"))
        a = "http://" + a;
    while (a.endsWithChar ('/'))
        a = a.dropLastCharacters (1);
    if (a.endsWith ("/chat/completions"))
        a = a.dropLastCharacters (17);
    return a.endsWith ("/v1") ? a.dropLastCharacters (3) : a;
}

bool Assistant::isOnThisComputer() const
{
    if (usesClaudeCode())
        return false;
    const auto host = juce::URL (base()).getDomain();
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

/** At Anthropic, and where others offer the same language, by custom under this path. */
bool Assistant::speaksClaude() const
{
    const auto url = base();
    return juce::URL (url).getDomain() == "api.anthropic.com" || url.endsWith ("/anthropic");
}

bool Assistant::isStrong() const
{
    using Level = Settings::Level;
    if (usesClaudeCode())
        return true;
    return wanted.level == Level::automatic ? ai::isStrong (currentModel(), modelRoom) : wanted.level == Level::strong;
}

//==============================================================================
Assistant::Assistant (Desk& d) : desk (d) {}

Assistant::~Assistant()
{
    if (running != nullptr)
        running->cancel();
    if (besides != nullptr)
        besides->cancel();
    network.removeAllJobs (true, 10000);
}

void Assistant::setSettings (const Settings& s)
{
    cancel();
    if (besides != nullptr)
        besides->cancel();
    wanted = s;
    model.clear();
    modelRoom = 0;
    withoutThinking = false;
    sendChangeMessage();
}

void Assistant::say (Line::Kind kind, const String& text)
{
    said.push_back ({ kind, text });
    if (said.size() > 400)
        said.erase (said.begin(), said.begin() + 100);
    sendChangeMessage();
}

void Assistant::tell (const String& text, Line::Help help)
{
    say (Line::Kind::problem, text);
    said.back().help = help;
}

void Assistant::showDone (const String& result)
{
    if (busy)
        return;
    sayDone (result);
    keep();
}

void Assistant::sayDone (const String& result)
{
    if (result.startsWith ("ERROR"))
        say (Line::Kind::failed, trimmed (result.fromFirstOccurrenceOf (": ", false, false), 160));
    else if (result.startsWith ("OK"))
        say (Line::Kind::done, trimmed (result.upToFirstOccurrenceOf ("\n", false, false).fromFirstOccurrenceOf (", ", false, false), 160));
}

void Assistant::problem (const String& text, Line::Help help)
{
    say (Line::Kind::problem, text);
    said.back().help = help;
    model.clear();                  // it is looked for again the next time
    finish();
}

void Assistant::finish()
{
    busy = false;
    doing.clear();
    running.reset();
    coder.reset();
    door.reset();
    answerShown = false;
    keep();
    sendChangeMessage();
}

void Assistant::dropRequest()
{
    while (! conversation.empty() && conversation.back()["role"].toString() != "user")
        conversation.pop_back();
    if (! conversation.empty())
        conversation.pop_back();
    keptFrom = juce::jmin (keptFrom, conversation.size());
}

void Assistant::cancel()
{
    if (running != nullptr)
        running->cancel();
    if (! busy)
        return;
    dropRequest();
    say (Line::Kind::problem, "Stopped.");
    finish();
}

void Assistant::forget()
{
    if (busy)
        cancel();
    conversation.clear();
    said.clear();
    thread.clear();
    keptFrom = 0;
    keep();
    sendChangeMessage();
}

//============================================================================== kept with the project
void Assistant::setFile (const juce::File& f)
{
    if (f == file)
        return;
    cancel();
    file = f;
    conversation.clear();
    said.clear();
    keptFrom = 0;
    const auto v = juce::JSON::parse (f);
    thread = v["claudeCode"].toString();
    if (auto* lines = v["lines"].getArray())
        for (auto& l : *lines)
            said.push_back ({ (Line::Kind) juce::jlimit (0, (int) Line::Kind::problem, (int) l["kind"]), l["text"].toString() });
    if (auto* all = v["conversation"].getArray())
        conversation.assign (all->begin(), all->end());
    while (! conversation.empty() && conversation.front()["role"].toString() != "user")
        conversation.erase (conversation.begin());
    sendChangeMessage();
}

void Assistant::keep() const
{
    if (file == juce::File() || ! file.getParentDirectory().isDirectory())
        return;
    if (said.empty() && conversation.empty())
    {
        file.deleteFile();
        return;
    }
    juce::Array<var> lines, all;
    for (auto& l : said)
        lines.add (object ({ { "kind", (int) l.kind }, { "text", l.text } }));
    // the longest conversations lose their beginning
    constexpr size_t most = 4000;
    for (size_t i = conversation.size() > most ? conversation.size() - most : 0; i < conversation.size(); ++i)
        all.add (withoutBlocks (conversation[i]));
    file.replaceWithText (juce::JSON::toString (object ({ { "lines", lines }, { "conversation", all }, { "claudeCode", thread } }), true));
}

String Assistant::read (const juce::File& f)
{
    String out;
    const auto v = juce::JSON::parse (f);
    if (auto* all = v["conversation"].getArray())
        for (auto& m : *all)
            if (const auto role = m["role"].toString(), text = m["content"].toString().trim(); text.isNotEmpty() && (role == "user" || role == "assistant"))
                out << (role == "user" ? "PERSON: " : "ASSISTANT: ") << text << "\n";
    return out;
}

void Assistant::ask (const String& text)
{
    if (busy || text.trim().isEmpty())
        return;
    say (Line::Kind::person, text.trim());
    busy = true;
    ++requests;
    rounds = 0;
    acted = pushed = answersBack = false;
    desk.begin();
    if (usesClaudeCode())
        return askClaudeCode (text.trim());
    prepare ([this, text = text.trim()] { beginRequest (text); });
}

void Assistant::beginRequest (const String& text)
{
    const bool strong = isStrong();
    song = describe (desk.doc(), desk.now(), strong ? 200 : 48);
    told = instructions (desk, strong, strong && ! mayLookIntoOtherProjects());
    toolList = tools (desk, mayLookIntoOtherProjects());
    conversation.push_back (object ({ { "role", "user" }, { "content", strong ? text : withWhatWasAsked (text) } }));
    if (strong)
    {
        // if it gets too long, half of it goes at once: a beginning that stays the same costs less
        const int most = modelRoom > 0 ? juce::jmax (14000, (modelRoom - 14000) * 3) : 240000;
        if (lengthFrom (keptFrom) > most)
            for (size_t i = keptFrom + 1; i < conversation.size(); ++i)
                if (conversation[i]["role"].toString() == "user")
                {
                    keptFrom = i;
                    if (lengthFrom (i) <= most / 2)
                        break;
                }
    }
    next();
}

//============================================================================== Claude Code does the whole request
namespace { constexpr const char* notSignedIn = "Claude Code is not signed in. Open it, sign in, and ask again."; }

void Assistant::askClaudeCode (const String& text)
{
    conversation.push_back (object ({ { "role", "user" }, { "content", text } }));
    const auto program = ClaudeCode::find();
    if (program == juce::File())
    {
        dropRequest();
        return problem ("Claude Code is not installed. Install it from claude.com/claude-code. Then ask again.");
    }
    const auto key = Mcp::newKey();
    door = std::make_unique<Mcp> (desk, key, 0, nullptr, Mcp::Manner { true, mayLookIntoOtherProjects() });
    if (! door->isRunning())
    {
        dropRequest();
        return problem ("Claude Code can't reach TORCH: there is no free port.");
    }
    ClaudeCode::Order o;
    o.program = program;
    o.folder = workFolder;
    o.request = describe (desk.doc(), desk.now(), 200) + "\nREQUEST: " + text;
    o.instructions = instructions (desk, true, ! mayLookIntoOtherProjects());
    o.address = door->address();
    o.key = key;
    o.model = wanted.model;
    o.conversation = thread;
    doing = "STARTING CLAUDE CODE";
    answerShown = false;
    coder = std::make_unique<ClaudeCode> (o, [this] (const ClaudeCode::Event& e) { heard (e); });
    sendChangeMessage();
}

void Assistant::heard (const ClaudeCode::Event& e)
{
    using Kind = ClaudeCode::Event::Kind;
    if (e.kind == Kind::begun)
    {
        thread = e.text;
        model = e.model;
        doing = "THINKING";
        if (e.paidByUse && ! std::exchange (saidPaid, true))
            tell ("Claude Code uses a key for the API here, which is paid for by use, and not a subscription.");
    }
    else if (e.kind == Kind::newText || e.kind == Kind::text)
    {
        // a new line for what comes after a tool
        if (e.kind == Kind::newText)
            answerShown = false;
        if (e.text.isEmpty())
            return;
        if (! answerShown)
            said.push_back ({ Line::Kind::answer, {} });
        answerShown = true;
        said.back().text = (said.back().text + e.text).replace ("**", "");       // here it is shown as it is
    }
    else if (e.kind == Kind::tool)
        doing = e.text.replaceCharacter ('_', ' ').toUpperCase();
    else if (e.kind == Kind::toolAnswer)
    {
        answerShown = false;
        doing = "THINKING";
        sayDone (e.text);
    }
    else if (e.kind == Kind::done)
    {
        conversation.push_back (object ({ { "role", "assistant" }, { "content", e.text } }));
        return finish();
    }
    else
    {
        // its conversations are kept on the computer where they were led
        if (thread.isNotEmpty() && e.text.containsIgnoreCase ("no conversation found"))
        {
            thread.clear();
            const auto again = conversation.back()["content"].toString();
            conversation.pop_back();
            coder.reset();
            tell ("Claude Code does not remember the earlier conversation of this project, so it begins a new one.");
            return askClaudeCode (again);
        }
        dropRequest();
        for (auto* sign : { "/login", "not logged in", "login expired", "login reached" })
            if (e.text.containsIgnoreCase (sign))
                return problem (notSignedIn, Line::Help::openClaudeCode);
        return problem ("Claude Code: " + trimmed (e.text, 400));
    }
    sendChangeMessage();
}

void Assistant::askWhetherSignedIn (std::function<void (bool)> then)
{
    juce::WeakReference<Assistant> weak (this);
    network.addJob ([weak, then, program = ClaudeCode::find()]
    {
        const bool yes = ClaudeCode::isSignedIn (program);
        juce::MessageManager::callAsync ([weak, then, yes]
        {
            if (weak != nullptr && weak->usesClaudeCode())
                then (yes);
        });
    });
}

void Assistant::lookAtClaudeCode()
{
    if (! usesClaudeCode() || busy)
        return;
    if (ClaudeCode::find() == juce::File())
        return tell ("Claude Code is not installed. Install it from claude.com/claude-code.");
    askWhetherSignedIn ([this] (bool yes)
    {
        if (! yes && ! busy)
            tell (notSignedIn, Line::Help::openClaudeCode);
    });
}

/** It can take a while in the browser, and nobody has to wait for it. */
void Assistant::waitForSignIn (int number, int timesLeft)
{
    juce::WeakReference<Assistant> weak (this);
    juce::Timer::callAfterDelay (3000, [weak, number, timesLeft]
    {
        if (weak == nullptr || weak->signIns != number)
            return;
        weak->askWhetherSignedIn ([weak, number, timesLeft] (bool yes)
        {
            if (weak->signIns != number)
                return;
            if (yes)
                weak->tell ("Claude Code is signed in. You can ask now.");
            else if (timesLeft > 1)
                weak->waitForSignIn (number, timesLeft - 1);
        });
    });
}

int Assistant::lengthFrom (size_t from) const
{
    int n = 0;
    for (size_t i = from; i < conversation.size(); ++i)
        n += juce::JSON::toString (withoutBlocks (conversation[i]), true).length();
    return n;
}

/** A short answer to a question means nothing by itself. A small model would take it for a new request and lose the first one,
    so both become one request, and the question is gone. */
String Assistant::withWhatWasAsked (const String& text)
{
    if (conversation.size() < 2)
        return text;
    const auto question = conversation.back(), request = conversation[conversation.size() - 2];
    if (question["role"].toString() != "assistant" || ! question["tool_calls"].isVoid() || request["role"].toString() != "user" || ! isQuestion (question["content"].toString()))
        return text;
    conversation.resize (conversation.size() - 2);
    answersBack = true;
    return request["content"].toString() + "\n(You asked: " + question["content"].toString() + "\nANSWER of the person: " + text + "\nNow carry out the request.)";
}

//============================================================================== which model
namespace
{
/** Services name everything they have, also what cannot talk. */
bool canTalk (const String& id)
{
    for (auto* other : { "embed", "whisper", "tts", "dall-e", "image", "audio", "realtime", "moderation", "transcribe", "sora", "davinci", "babbage" })
        if (id.containsIgnoreCase (other))
            return false;
    return true;
}

/** Nobody has chosen one: a Gemma, the newest GPT or Opus, or whatever comes first. */
String bestOf (const juce::StringArray& ids)
{
    String best;
    double score = -1;
    for (auto& id : ids)
    {
        const auto name = id.toLowerCase();
        double s = 0;
        if (name.contains ("gemma"))
            s = 1000;
        else if (name.contains ("opus"))
            s = 500;                    // the newest one is named first
        else if (name.startsWith ("gpt-"))
            s = 100 + name.substring (4).getDoubleValue() - 0.001 * name.length();
        if (s > score)
        {
            score = s;
            best = id;
        }
    }
    return best;
}
}

void Assistant::findModels (std::function<void (juce::StringArray, String)> ready)
{
    if (usesClaudeCode())
        return ready ({ "opus", "sonnet", "haiku" }, currentModel());      // its own names for the newest ones
    if (besides != nullptr)
        besides->cancel();
    const auto others = [this, ready]
    {
        request (speaksClaude() ? "/v1/models?limit=100" : "/v1/models", {}, 8000, [this, ready] (int, const String& text)
        {
            juce::StringArray names;
            const auto parsed = juce::JSON::parse (text);
            if (auto* all = parsed["data"].getArray())
                for (auto& m : *all)
                    if (const auto id = m["id"].toString(); canTalk (id))
                        names.add (id);
            ready (names, currentModel());
        }, {}, true);
    };
    if (isAService())
        return others();
    // LM Studio tells more than other servers do
    request ("/api/v1/models", {}, 4000, [this, ready, others] (int status, const String& body)
    {
        const auto v = juce::JSON::parse (body);
        if (auto* all = v["models"].getArray(); status == 200 && all != nullptr)
        {
            juce::StringArray names;
            String loaded;
            for (auto& m : *all)
                if (const auto type = m["type"].toString(); type != "embedding" && type != "decision")
                {
                    names.add (m["key"].toString());
                    if (auto* i = m["loaded_instances"].getArray(); i != nullptr && ! i->isEmpty() && loaded.isEmpty())
                        loaded = m["key"].toString();
                }
            return ready (names, wanted.model.isNotEmpty() ? wanted.model : loaded);
        }
        others();
    }, {}, true);
}

void Assistant::prepare (std::function<void()> then)
{
    if (model.isNotEmpty())
        return then();
    doing = "LOOKING FOR THE MODEL";
    sendChangeMessage();
    if (isAService())
        return prepareService (then);
    request ("/api/v1/models", {}, 4000, [this, then] (int status, const String& body)
    {
        if (status == 0)
            return isOnThisComputer() ? problem ("LM Studio does not answer. Open it, load a model and switch the server on: Developer, Status: Running.", Line::Help::startServer)
                                      : problem ("There is no answer from " + base() + ".");
        if (status == 401)
            return problem ("The server wants a key. Put it in under MODEL, Address and key.");

        const auto parsed = juce::JSON::parse (body);
        if (auto* all = parsed["models"].getArray(); status == 200 && all != nullptr)
        {
            // the chosen one, one that is loaded, a Gemma, or one that knows tools
            const var* best = nullptr;
            int bestScore = -1;
            for (auto& m : *all)
            {
                if (const auto type = m["type"].toString(); type == "embedding" || type == "decision")
                    continue;
                auto* loaded = m["loaded_instances"].getArray();
                const auto name = m["key"].toString();
                const auto score = (name == wanted.model ? 100 : 0) + (loaded != nullptr && ! loaded->isEmpty() ? 10 : 0)
                                 + (name.containsIgnoreCase ("gemma") ? 2 : 0) + ((bool) m["capabilities"]["trained_for_tool_use"] ? 1 : 0);
                if (score > bestScore)
                {
                    bestScore = score;
                    best = &m;
                }
            }
            if (best == nullptr)
                return problem ("LM Studio has no model yet. Download one there, such as Gemma.");
            const auto name = (*best)["key"].toString();
            const auto most = (int) (*best)["max_context_length"];
            if (auto* loaded = (*best)["loaded_instances"].getArray(); loaded != nullptr && ! loaded->isEmpty())
            {
                model = loaded->getReference (0)["id"].toString();
                if (model.isEmpty())
                    model = name;
                modelRoom = (int) loaded->getReference (0)["config"]["context_length"];
                return then();
            }
            return load (name, most, then);
        }

        prepareService (then);
    });
}

/** Some other server than LM Studio. */
void Assistant::prepareService (std::function<void()> then)
{
    modelRoom = 0;
    if (wanted.model.isNotEmpty())
    {
        model = wanted.model;
        return then();
    }
    request (speaksClaude() ? "/v1/models?limit=100" : "/v1/models", {}, 15000, [this, then] (int code, const String& text)
    {
        if (code == 0)
            return problem ("There is no answer from " + base() + ".");
        if (code == 401 || code == 403)
            return problem (wanted.key.isEmpty() ? "The server wants a key. Put it in under MODEL, Address and key." : "The server does not accept the key.");
        const auto parsed = juce::JSON::parse (text);
        juce::StringArray ids;
        if (auto* list = parsed["data"].getArray())
            for (auto& m : *list)
                if (const auto id = m["id"].toString(); canTalk (id))
                    ids.add (id);
        model = bestOf (ids);
        if (model.isEmpty())
            return problem ("There is no model at " + base() + ".");
        then();
    });
}

void Assistant::load (const String& name, int most, std::function<void()> then)
{
    doing = "LOADING " + name.fromLastOccurrenceOf ("/", false, false).toUpperCase();
    sendChangeMessage();
    const auto wish = ai::isStrong (name, 0) ? 2 * room : room;
    const auto length = most > 0 ? juce::jmin (most, wish) : wish;
    request ("/api/v1/models/load", object ({ { "model", name }, { "context_length", length } }), 300000, [this, name, length, then] (int status, const String& body)
    {
        const auto v = juce::JSON::parse (body);
        if (status != 200)
        {
            Answer a;
            a.add (v);
            return problem ("LM Studio could not load " + name + (a.error.isNotEmpty() ? ": " + trimmed (a.error, 200) : "."));
        }
        model = v["instance_id"].toString().isNotEmpty() ? v["instance_id"].toString() : name;
        modelRoom = length;
        then();
    });
}

void Assistant::help (Line::Help what)
{
    if (busy)
        return;
    for (auto& l : said)
        if (l.help == what)
            l.help = Line::Help::none;
    sendChangeMessage();
    if (what == Line::Help::startServer)
    {
        // the command line tool that comes with LM Studio
        const auto lms = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".lmstudio/bin/lms"
#if JUCE_WINDOWS
                                                                                                       ".exe"
#endif
                                                                                                       );
        if (! lms.existsAsFile())
            return tell ("LM Studio was not found in its usual place. Please switch its server on by hand: Developer, Status: Running.");
        busy = true;
        doing = "STARTING LM STUDIO";
        sendChangeMessage();
        juce::WeakReference<Assistant> weak (this);
        network.addJob ([weak, lms]
        {
            juce::ChildProcess p;
            const bool done = p.start (juce::StringArray { lms.getFullPathName(), "server", "start" }) && p.waitForProcessToFinish (30000) && p.getExitCode() == 0;
            juce::MessageManager::callAsync ([weak, done]
            {
                if (weak == nullptr || ! weak->busy)
                    return;
                weak->finish();
                weak->tell (done ? "LM Studio is running. Ask again." : "LM Studio could not be started. Please open it and switch its server on: Developer, Status: Running.");
            });
        });
    }
    else if (what == Line::Help::openClaudeCode)
    {
        const auto program = ClaudeCode::find();
        if (program == juce::File())
            return tell ("Claude Code is not installed. Install it from claude.com/claude-code.");
        if (! ClaudeCode::openToSignIn (program, workFolder))
            return tell ("The window of Claude Code could not be opened. Type this in a terminal: claude auth login");
        tell ("Claude Code opens in a window of its own, and your browser with it. Sign in there. TORCH notices when it is done.");
        waitForSignIn (++signIns, 200);
    }
    else if (what == Line::Help::moreRoom)
    {
        const auto old = model;
        busy = true;
        doing = "LOADING THE MODEL AGAIN";
        sendChangeMessage();
        request ("/api/v1/models", {}, 4000, [this] (int, const String& body)
        {
            String name, instance;
            int most = 0;
            const auto parsed = juce::JSON::parse (body);
            if (auto* all = parsed["models"].getArray())
                for (auto& m : *all)
                    if (auto* loaded = m["loaded_instances"].getArray(); loaded != nullptr && ! loaded->isEmpty() && name.isEmpty()
                        && (wanted.model.isEmpty() || wanted.model == m["key"].toString()))
                    {
                        name = m["key"].toString();
                        instance = loaded->getReference (0)["id"].toString();
                        most = (int) m["max_context_length"];
                    }
            if (name.isEmpty())
                return problem ("The model is not loaded any more. Ask again.");
            request ("/api/v1/models/unload", object ({ { "instance_id", instance } }), 60000, [this, name, most] (int, const String&)
            {
                load (name, most, [this] { finish(); tell ("The model has more room now. Ask again."); });
            });
        });
    }
}

//============================================================================== the conversation
juce::Array<var> Assistant::messages() const
{
    // For a weak model the last few requests are enough, and always from the beginning of one.
    size_t from = keptFrom;
    int people = 0, length = 0;
    for (size_t i = isStrong() ? 0 : conversation.size(); i-- > 0;)
    {
        length += juce::JSON::toString (conversation[i], true).length();
        if (conversation[i]["role"].toString() == "user")
        {
            if (people > 0 && (people >= 6 || length > 14000))
                break;
            ++people;
            from = i;
        }
    }
    juce::Array<var> out;
    out.add (object ({ { "role", "system" }, { "content", told } }));
    size_t last = from;
    for (size_t i = from; i < conversation.size(); ++i)
        if (conversation[i]["role"].toString() == "user")
            last = i;
    for (size_t i = from; i < conversation.size(); ++i)
        out.add (i != last ? speaksClaude() ? conversation[i] : withoutBlocks (conversation[i])
                           : object ({ { "role", "user" }, { "content", song + "\nREQUEST: " + conversation[i]["content"].toString() } }));
    return out;
}

void Assistant::next()
{
    if (++rounds > (isStrong() ? 60 : 12))
        return problem ("That took too many steps, so I stopped here.");
    doing = rounds == 1 ? "THINKING" : "WORKING";
    answer = {};
    reader = {};
    answerShown = false;
    sendChangeMessage();

    const bool native = speaksClaude();
    auto body = native ? claude::body (model, messages(), toolList)
                       : object ({ { "model", model }, { "messages", messages() }, { "tools", toolList }, { "stream", true } });
    if (! isAService())
    {
        // small models need a steady hand
        if (! isStrong())
            body.getDynamicObject()->setProperty ("temperature", 0.1);
        body.getDynamicObject()->setProperty ("max_tokens", isStrong() ? 8000 : 4000);
    }
    if (withoutThinking)
        body.getDynamicObject()->setProperty ("reasoning_effort", "none");
    request (native ? "/v1/messages" : "/v1/chat/completions", body, 300000, [this] (int status, const String& text) { answered (status, text); },
             [this, native] (const var& piece)
             {
                 if (native)
                 {
                     reader.add (piece);
                     answer.text = reader.text;
                 }
                 if (! native || ! piece["error"].isVoid())
                     answer.add (piece);
                 // shown while it is being written, unless it looks like a call
                 const auto text = answer.forPeople();
                 if (text.isEmpty() || text.startsWithChar ('{') || text.startsWithChar ('[') || text.startsWithChar ('`') || text.startsWithChar ('<'))
                     return;
                 if (! answerShown)
                     said.push_back ({ Line::Kind::answer, {} });
                 answerShown = true;
                 said.back().text = text;
                 sendChangeMessage();
             });
}

void Assistant::answered (int status, const String& body)
{
    if (status != 200 && answer.error.isEmpty())
        answer.add (juce::JSON::parse (body));
    if (status == 0 || status != 200 || answer.error.isNotEmpty())
    {
        if (answerShown)
            said.pop_back();
        answerShown = false;
        if (status == 400 && ! withoutThinking && answer.error.contains ("reasoning_effort"))
        {
            withoutThinking = true;
            return next();
        }
        dropRequest();
        if (status == 0)
            return isOnThisComputer() ? problem ("LM Studio does not answer any more. Is it still open, with a model loaded and its server on?", Line::Help::startServer)
                                      : problem ("The connection to the model was lost.");
        if (status == 401 || status == 403)
            return problem ("The server does not accept the key.");
        if (answer.error.containsIgnoreCase ("context") || answer.error.containsIgnoreCase ("n_keep") || answer.error.containsIgnoreCase ("too long"))
        {
            keptFrom = conversation.size();
            if (isStrong())
                return problem ("The conversation has become too long for the model. It does not see the older part any more. Ask again.");
            conversation.clear();
            keptFrom = 0;
            return problem ("The model has too little room" + (modelRoom > 0 ? " (" + String (modelRoom) + " tokens)" : String()) + ". It needs a context length of " + String (room) + ".",
                            isOnThisComputer() && modelRoom > 0 && modelRoom < room ? Line::Help::moreRoom : Line::Help::none);
        }
        return problem ("The model answered with an error" + (answer.error.isNotEmpty() ? ": " + trimmed (answer.error, 300) : " (" + String (status) + ")."));
    }

    if (speaksClaude())
    {
        answer.finish = reader.finish;
        for (auto& c : reader.calls())
            answer.calls.push_back ({ c.id, c.name, c.arguments });
        if (answer.finish == "refusal")
        {
            dropRequest();
            return problem ("The model declined to answer that.");
        }
    }
    else if (! isStrong())
        answer.findCallsInText();
    const auto text = answer.forPeople();
    answer.calls.erase (std::remove_if (answer.calls.begin(), answer.calls.end(), [] (auto& c) { return c.name.isEmpty(); }), answer.calls.end());

    if (answerShown)
    {
        if (text.isEmpty())     said.pop_back();
        else                    said.back().text = text;
    }
    else if (text.isNotEmpty())
        say (Line::Kind::answer, text);
    answerShown = false;

    if (answer.calls.empty())
    {
        if (text.isEmpty())
            return problem (answer.finish == "length" ? "The answer of the model was cut off." : "The model gave no answer. Try to say it in another way.");
        // One question is enough, and none about genres: it is told once to decide by itself
        if (! isStrong() && ! acted && ! pushed && (answersBack || asksForGenre (text)) && isQuestion (text) && ! conversation.empty() && conversation.back()["role"].toString() == "user")
        {
            pushed = true;
            said.pop_back();
            conversation.back() = object ({ { "role", "user" }, { "content", conversation.back()["content"].toString()
                                              + "\n(Do not ask anything. Choose whatever was not said yourself, and do it now with the tools.)" } });
            return next();
        }
        conversation.push_back (object ({ { "role", "assistant" }, { "content", text } }));
        return finish();
    }
    // a call that was cut off is not carried out by half
    if (answer.finish == "length" && ! juce::JSON::parse (answer.calls.back().arguments).isObject())
        answer.calls.back().arguments = "?";

    juce::Array<var> calls;
    for (auto& c : answer.calls)
    {
        if (c.id.isEmpty())
            c.id = "call_" + newId().substring (0, 12);
        // servers read these again, so they have to be right
        const auto good = c.arguments.trim().isEmpty() ? String ("{}") : juce::JSON::parse (c.arguments).isObject() ? c.arguments : String ("{}");
        calls.add (object ({ { "id", c.id }, { "type", "function" }, { "function", object ({ { "name", c.name }, { "arguments", good } }) } }));
    }
    auto message = object ({ { "role", "assistant" }, { "content", text }, { "tool_calls", calls } });
    if (speaksClaude())
        message.getDynamicObject()->setProperty ("blocks", reader.blocks());
    conversation.push_back (message);
    acted = true;
    carryOut (0);
}

void Assistant::carryOut (size_t call)
{
    if (call >= answer.calls.size())
        return next();
    const auto c = answer.calls[call];
    const auto arguments = c.arguments.trim().isEmpty() ? object ({}) : juce::JSON::parse (c.arguments);
    carriedOut (call, c.name == "other_projects" && ! mayLookIntoOtherProjects() ? String ("ERROR: the person has not allowed other projects")
                      : arguments.isObject() ? run (desk, c.name, arguments) : String ("ERROR: the arguments are no JSON object"));
}

void Assistant::carriedOut (size_t call, const String& result)
{
    if (desk.isBusy())
        return juce::Timer::callAfterDelay (50, [weak = juce::WeakReference<Assistant> (this), request = requests, call, result]
        {
            if (weak != nullptr && weak->busy && weak->requests == request)
                weak->carriedOut (call, result);
        });
    const auto text = answerAfter (desk, result);
    conversation.push_back (object ({ { "role", "tool" }, { "tool_call_id", answer.calls[call].id }, { "content", text } }));
    sayDone (text);
    carryOut (call + 1);
}
} // namespace nd::ai
