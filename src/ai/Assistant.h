#pragma once
#include "Tools.h"
#include <juce_events/juce_events.h>
#include <memory>

namespace nd::ai
{
/** Talks with a neural network and lets it use the tools.

    Any program or service that speaks the "chat completions" language will do. Without further settings that is
    LM Studio on this computer. Everything except the network happens on the message thread.
*/
class Assistant : public juce::ChangeBroadcaster
{
public:
    static constexpr const char* usualAddress = "http://127.0.0.1:1234";

    struct Settings
    {
        String address = usualAddress;
        String key;                 ///< for services that want one. Stays on this computer
        String model;               ///< empty: the one that is loaded, or a fitting one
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

    struct Line
    {
        enum class Kind { person, answer, done, failed, problem };
        Kind kind = Kind::answer;
        String text;
        enum class Help { none, startServer, moreRoom, speechModel } help = Help::none;     ///< what a button beside it does
    };
    const std::vector<Line>& lines() const      { return said; }
    /** Something for the person that does not come from the model. */
    void tell (const String&, Line::Help = Line::Help::none);

    /** Asks the server what it has. "ready" gets the names, and which one is in use. */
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
    void request (const String& path, const var& body, int timeoutMs, std::function<void (int status, String body)> done, std::function<void (const var&)> piece = {});
    void prepare (std::function<void()> then);
    void load (const String& model, int most, std::function<void()> then);
    String withWhatWasAsked (const String& text);
    void next();
    void answered (int status, const String& body);
    void finish();
    void problem (const String&, Line::Help = Line::Help::none);
    void say (Line::Kind, const String&);
    String base() const;
    bool isOnThisComputer() const;
    juce::Array<var> messages() const;

    Desk& desk;
    Settings wanted;
    String model;                               ///< the one in use, once it is known
    int modelRoom = 0;
    bool busy = false;
    String doing;
    std::vector<Line> said;
    std::vector<var> conversation;
    String song;                                ///< as it was when the request began
    int rounds = 0;
    bool answersBack = false;                   ///< this request answers a question of the model
    bool acted = false, pushed = false;         ///< it has used a tool; it was told to stop asking
    Answer answer;
    bool answerShown = false;

    std::shared_ptr<Http> running;
    juce::ThreadPool network { juce::ThreadPoolOptions().withThreadName ("Torch AI").withNumberOfThreads (2) };

    JUCE_DECLARE_WEAK_REFERENCEABLE (Assistant)
};
} // namespace nd::ai
