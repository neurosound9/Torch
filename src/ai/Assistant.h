#pragma once
#include "Claude.h"
#include "ClaudeCode.h"
#include "Mcp.h"
#include "Tools.h"
#include <juce_events/juce_events.h>
#include <memory>

namespace nd::ai
{
/** Whether a model with this name can be trusted with more: to ask back, to plan longer work, to remember everything. "room": its tokens, or 0. */
bool isStrong (const String& model, int room);

/** Talks with a neural network and lets it use the tools.

    Any program or service that speaks the "chat completions" language will do, and Claude in its own. Without further settings that is
    LM Studio on this computer. Or Claude Code does the whole request, with the person's own subscription. Everything except the network happens on the message thread.
*/
class Assistant : public juce::ChangeBroadcaster
{
public:
    static constexpr const char* usualAddress = "http://127.0.0.1:1234";
    static constexpr const char* claudeCode = "claude-code";        ///< instead of an address

    struct Settings
    {
        String address = usualAddress;
        String key;                 ///< for services that want one. Stays on this computer
        String model;               ///< empty: the one that is loaded, or a fitting one
        enum class Level { automatic, strong, weak } level = Level::automatic;
        bool otherProjects = false; ///< a model that is not on this computer may see them, and what was said there
    };

    explicit Assistant (Desk&);
    ~Assistant() override;

    void setSettings (const Settings&);
    const Settings& settings() const            { return wanted; }

    /** One request. While another one runs it is ignored. */
    void ask (const String&);
    void cancel();
    bool isBusy() const                         { return busy; }
    /** What is going on, for people who wait. */
    String status() const                       { return doing; }
    void forget();
    /** Where the conversation of this project is kept. */
    void setFile (const juce::File&);
    /** How well the model understands: a weak one is led by the hand and only sees the last few requests. */
    bool isStrong() const;
    bool mayLookIntoOtherProjects() const       { return isStrong() && (isOnThisComputer() || wanted.otherProjects); }
    bool isOnThisComputer() const;
    bool usesClaudeCode() const                 { return wanted.address.trim() == claudeCode; }
    /** An empty folder that Claude Code works in. */
    void setWorkFolder (const juce::File& f)    { workFolder = f; }
    /** The one in use, once it is known. */
    String currentModel() const                 { return model.isNotEmpty() ? model : wanted.model; }
    /** What was said in the conversation in this file. */
    static String read (const juce::File&);

    struct Line
    {
        enum class Kind { person, answer, done, failed, problem };
        Kind kind = Kind::answer;
        String text;
        enum class Help { none, startServer, moreRoom, speechModel, openClaudeCode } help = Help::none;     ///< what a button beside it does
    };
    const std::vector<Line>& lines() const      { return said; }
    /** Something for the person that does not come from the model. */
    void tell (const String&, Line::Help = Line::Help::none);

    /** What a tool answered, as a line. Also for tools that a program outside has used; nothing while this one is at work itself. */
    void showDone (const String& answer);

    /** Looks whether Claude Code is there and signed in, and says so if it is not. */
    void lookAtClaudeCode();
    /** Asks the server what it has. "ready" gets the names, and which one is in use. Nothing comes if the settings change meanwhile, or if it is asked again. */
    void findModels (std::function<void (juce::StringArray, String current)> ready);
    /** The button beside a line. */
    void help (Line::Help);

    /** Room for tools, song and conversation, in tokens. */
    static constexpr int room = 16384;

    // ---- the parts that can be looked at without a network
    /** Collects an answer that comes in pieces. */
    struct Answer
    {
        String text, error, finish;
        struct Call { String id, name, arguments; };
        std::vector<Call> calls;

        void add (const var& piece);            ///< one "chat.completion.chunk", or a whole answer
        /** Small models sometimes write a call down as text. Then it is taken from there. */
        void findCallsInText();
        /** Without what the model thought to itself. */
        String forPeople() const;
    };

private:
    struct Http;
    void request (const String& path, const var& body, int timeoutMs, std::function<void (int status, String body)> done, std::function<void (const var&)> piece = {}, bool aside = false);
    void prepare (std::function<void()> then);
    void prepareService (std::function<void()> then);
    bool isAService() const                     { return speaksClaude() || base().startsWith ("https"); }
    void load (const String& model, int most, std::function<void()> then);
    void askClaudeCode (const String&);
    void heard (const ClaudeCode::Event&);
    /** "then" comes on the message thread, if it is still Claude Code that is asked. */
    void askWhetherSignedIn (std::function<void (bool)> then);
    void waitForSignIn (int number, int timesLeft);
    String withWhatWasAsked (const String& text);
    void next();
    void answered (int status, const String& body);
    /** The calls of the answer, from this one on. Each waits until the one before has really ended. */
    void carryOut (size_t call);
    void carriedOut (size_t call, const String& result);
    void finish();
    void problem (const String&, Line::Help = Line::Help::none);
    void say (Line::Kind, const String&);
    void sayDone (const String& answer);
    String base() const;
    bool speaksClaude() const;
    juce::Array<var> messages() const;
    void beginRequest (const String&);
    /** The last request leaves no trace in the conversation, apart from what was done. */
    void dropRequest();
    int lengthFrom (size_t) const;
    void keep() const;

    Desk& desk;
    Settings wanted;
    String model;                               ///< the one in use, once it is known
    int modelRoom = 0;
    bool busy = false;
    String doing;
    std::vector<Line> said;
    std::vector<var> conversation;
    // as they were when the request began: they stay the same until its end
    String song, told;
    var toolList;
    size_t keptFrom = 0;                        ///< a strong model gets the conversation from here on
    bool withoutThinking = false;               ///< some models of OpenAI want tools and thinking only apart
    juce::File file;
    int rounds = 0;
    int requests = 0;                           ///< so far, to know whether this is still the same one
    bool answersBack = false;                   ///< this request answers a question of the model
    bool acted = false, pushed = false;         ///< it has used a tool; it was told to stop asking
    Answer answer;
    claude::Reader reader;
    bool answerShown = false;

    juce::File workFolder;
    String thread;                              ///< the conversation that Claude Code has here
    std::unique_ptr<Mcp> door;                  ///< for one request, with a key of its own
    std::unique_ptr<ClaudeCode> coder;
    bool saidPaid = false;

    int signIns = 0;                            ///< only the last one is waited for

    std::shared_ptr<Http> running;
    std::shared_ptr<Http> besides;              ///< the question which models there are. It has nothing to do with a request
    juce::ThreadPool network { juce::ThreadPoolOptions().withThreadName ("Torch AI").withNumberOfThreads (2) };

    JUCE_DECLARE_WEAK_REFERENCEABLE (Assistant)
};
} // namespace nd::ai
