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

void Assistant::request (const String& path, const var& body, int timeoutMs, std::function<void (int, String)> done, std::function<void (const var&)> piece)
{
    auto url = juce::URL (base() + path);
    if (! body.isVoid())
        // the two spaces: JUCE on Linux sends an empty line too much before the body, which cuts off its end
        url = url.withPOSTData (juce::JSON::toString (body, true) + "  ");
    auto http = std::make_shared<Http>();
    http->stream = std::make_unique<juce::WebInputStream> (url, ! body.isVoid());
    http->stream->withConnectionTimeout (timeoutMs).withNumRedirectsToFollow (0)
        .withExtraHeaders ("Content-Type: application/json" + (wanted.key.isNotEmpty() ? "\r\nAuthorization: Bearer " + wanted.key : String()));
    running = http;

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
    const auto host = juce::URL (base()).getDomain();
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

//==============================================================================
Assistant::Assistant (Desk& d) : desk (d) {}

Assistant::~Assistant()
{
    if (running != nullptr)
        running->cancel();
    network.removeAllJobs (true, 10000);
}

void Assistant::setSettings (const Settings& s)
{
    cancel();
    wanted = s;
    model.clear();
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
    answerShown = false;
    sendChangeMessage();
}

void Assistant::cancel()
{
    if (running != nullptr)
        running->cancel();
    if (! busy)
        return;
    // an answer that was not finished leaves no trace, apart from what was done
    while (! conversation.empty() && conversation.back()["role"].toString() != "user")
        conversation.pop_back();
    if (! conversation.empty())
        conversation.pop_back();
    say (Line::Kind::problem, "Stopped.");
    finish();
}

void Assistant::forget()
{
    if (busy)
        cancel();
    conversation.clear();
    said.clear();
    sendChangeMessage();
}

void Assistant::ask (const String& text)
{
    if (busy || text.trim().isEmpty())
        return;
    say (Line::Kind::person, text.trim());
    busy = true;
    rounds = 0;
    acted = pushed = answersBack = false;
    desk.begin();
    prepare ([this, text = text.trim()]
    {
        song = describe (desk);
        conversation.push_back (object ({ { "role", "user" }, { "content", withWhatWasAsked (text) } }));
        next();
    });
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
void Assistant::findModels (std::function<void (juce::StringArray, String)> ready)
{
    // LM Studio tells more than other servers do
    request ("/api/v1/models", {}, 4000, [this, ready] (int status, const String& body)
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
        request ("/v1/models", {}, 8000, [this, ready] (int, const String& text)
        {
            juce::StringArray names;
            const auto parsed = juce::JSON::parse (text);
            if (auto* all = parsed["data"].getArray())
                for (auto& m : *all)
                    if (const auto id = m["id"].toString(); ! id.containsIgnoreCase ("embed"))
                        names.add (id);
            ready (names, wanted.model.isNotEmpty() ? wanted.model : model);
        });
    });
}

void Assistant::prepare (std::function<void()> then)
{
    if (model.isNotEmpty())
        return then();
    doing = "LOOKING FOR THE MODEL";
    sendChangeMessage();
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

        // some other server
        modelRoom = 0;
        if (wanted.model.isNotEmpty())
        {
            model = wanted.model;
            return then();
        }
        request ("/v1/models", {}, 15000, [this, then] (int code, const String& text)
        {
            if (code == 401 || code == 403)
                return problem ("The server wants a key. Put it in under MODEL, Address and key.");
            const auto parsedList = juce::JSON::parse (text);
            if (auto* list = parsedList["data"].getArray())
            {
                String first;
                for (auto& m : *list)
                    if (const auto id = m["id"].toString(); ! id.containsIgnoreCase ("embed"))
                    {
                        if (first.isEmpty())
                            first = id;
                        if (model.isEmpty() && id.containsIgnoreCase ("gemma"))
                            model = id;
                    }
                if (model.isEmpty())
                    model = first;
            }
            if (model.isEmpty())
                return problem ("There is no model at " + base() + ".");
            then();
        });
    });
}

void Assistant::load (const String& name, int most, std::function<void()> then)
{
    doing = "LOADING " + name.fromLastOccurrenceOf ("/", false, false).toUpperCase();
    sendChangeMessage();
    const auto length = most > 0 ? juce::jmin (most, room) : room;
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
    // The last few requests are enough, and always from the beginning of one.
    size_t from = 0;
    int people = 0, length = 0;
    for (size_t i = conversation.size(); i-- > 0;)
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
    out.add (object ({ { "role", "system" }, { "content", instructions (desk) } }));
    size_t last = from;
    for (size_t i = from; i < conversation.size(); ++i)
        if (conversation[i]["role"].toString() == "user")
            last = i;
    for (size_t i = from; i < conversation.size(); ++i)
        out.add (i != last ? conversation[i]
                           : object ({ { "role", "user" }, { "content", song + "\nREQUEST: " + conversation[i]["content"].toString() } }));
    return out;
}

void Assistant::next()
{
    if (++rounds > 12)
        return problem ("That took too many steps, so I stopped here.");
    doing = rounds == 1 ? "THINKING" : "WORKING";
    answer = {};
    answerShown = false;
    sendChangeMessage();

    auto body = object ({ { "model", model }, { "messages", messages() }, { "tools", tools (desk) }, { "stream", true } });
    if (! base().startsWith ("https"))
    {
        // small models need a steady hand
        body.getDynamicObject()->setProperty ("temperature", 0.1);
        body.getDynamicObject()->setProperty ("max_tokens", 4000);
    }
    request ("/v1/chat/completions", body, 300000, [this] (int status, const String& text) { answered (status, text); },
             [this] (const var& piece)
             {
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
        if (! conversation.empty() && conversation.back()["role"].toString() == "user")
            conversation.pop_back();
        else
            conversation.clear();
        if (status == 0)
            return isOnThisComputer() ? problem ("LM Studio does not answer any more. Is it still open, with a model loaded and its server on?", Line::Help::startServer)
                                      : problem ("The connection to the model was lost.");
        if (status == 401 || status == 403)
            return problem ("The server does not accept the key.");
        if (answer.error.containsIgnoreCase ("context") || answer.error.containsIgnoreCase ("n_keep") || answer.error.containsIgnoreCase ("too long"))
        {
            conversation.clear();
            return problem ("The model has too little room" + (modelRoom > 0 ? " (" + String (modelRoom) + " tokens)" : String()) + ". It needs a context length of " + String (room) + ".",
                            isOnThisComputer() && modelRoom > 0 && modelRoom < room ? Line::Help::moreRoom : Line::Help::none);
        }
        return problem ("The model answered with an error" + (answer.error.isNotEmpty() ? ": " + trimmed (answer.error, 300) : " (" + String (status) + ")."));
    }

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
        if (! acted && ! pushed && (answersBack || asksForGenre (text)) && isQuestion (text) && ! conversation.empty() && conversation.back()["role"].toString() == "user")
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
    conversation.push_back (object ({ { "role", "assistant" }, { "content", text }, { "tool_calls", calls } }));
    acted = true;
    for (auto& c : answer.calls)
    {
        const auto arguments = c.arguments.trim().isEmpty() ? object ({}) : juce::JSON::parse (c.arguments);
        const auto result = arguments.isObject() ? run (desk, c.name, arguments) : String ("ERROR: the arguments are no JSON object");
        conversation.push_back (object ({ { "role", "tool" }, { "tool_call_id", c.id }, { "content", result } }));
        if (result.startsWith ("ERROR"))
            say (Line::Kind::failed, trimmed (result.fromFirstOccurrenceOf (": ", false, false), 160));
        else if (result.startsWith ("OK"))
            say (Line::Kind::done, trimmed (result.fromFirstOccurrenceOf (", ", false, false), 160));
    }
    next();
}
} // namespace nd::ai
