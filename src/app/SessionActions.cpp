#include "Session.h"
#include "NameGuard.h"

using namespace juce;
using namespace nd;

//============================================================================== what everybody does
void Session::tell (const String& person, const String& text, const String& key)
{
    done.add (Time::currentTimeMillis(), person, { text, key });
}

void Session::editsCame (const Document& before, const Transaction& t)
{
    for (auto& line : actions::describe (before, t, [this] (const String& insert, const String& key) { return audio->nameOf ({ insert, key }); }))
        done.add (Time::currentTimeMillis(), t.author, line);
}

void Session::transportCame()
{
    const auto t = shared->transport();
    const auto was = std::exchange (toldTransport, t);
    // somebody has started it, or sent the line somewhere else while it plays
    const bool sameLoop = t.loop.on == was.loop.on && std::abs (t.loop.from - was.loop.from) + std::abs (t.loop.to - was.loop.to) < 1.0e-6;
    if (t.playing && (! was.playing || (sameLoop && std::abs (t.beat - beatAfter (doc().tempo(), was.beat, jmax (0.0, t.at - was.at) / 1000, was.loop)) > 0.7)))
        playedFrom = t.beat;
    if (t.by.isEmpty() || was.at <= 0)          // it was like this before I came
        return;
    if (t.playing != was.playing)
        tell (t.by, t.playing ? "Started playing" : "Stopped playing");
    if (t.loop.on != was.loop.on)
        tell (t.by, t.loop.on ? "Switched the loop on" : "Switched the loop off");
    else if (std::abs (t.loop.from - was.loop.from) + std::abs (t.loop.to - was.loop.to) > 1.0e-6)
        tell (t.by, "Moved the loop", "loop");
    else if (t.playing == was.playing && ! t.playing && std::abs (t.beat - was.beat) > 1.0e-6)
        tell (t.by, "Went to another place in the song", "locate");
}

/** Whatever has no message of its own shows in how somebody is now, and how they were a moment ago. */
void Session::watchPeople()
{
    if (shared->getState() != Client::State::online)
        return;
    std::map<String, Seen> now;
    now[shared->userName()] = { talk->isRunning(), ! joined, isObserver(), recordWanted, isFilesFirst(), false, 0, armed };
    for (auto& o : shared->getOthers())
        now[o.name] = { o.voice != 0, o.alone, o.observer, ! o.recording.isEmpty(), healthOf (o.id).filesFirst, o.weak, (int) o.videos.size(), o.armed };

    const auto before = std::exchange (seenPeople, now);
    const bool first = before.empty();
    for (auto& [name, a] : before)
        if (now.count (name) == 0)
            tell (name, "Left the project");
    for (auto& [name, p] : now)
    {
        const auto i = before.find (name);
        if (i == before.end())
        {
            if (! first)
                tell (name, "Came into the project");
            continue;
        }
        const auto& was = i->second;
        const auto change = [&, &person = name] (bool a, bool b, const char* on, const char* off) { if (a != b) tell (person, b ? on : off); };
        change (was.voice, p.voice, "Joined the voice chat", "Left the voice chat");
        change (was.alone, p.alone, "Switched to SOLO VIEW", "Switched to FULL COOP");
        change (was.observer, p.observer, "Only listens and watches now", "Can edit again");
        change (was.records, p.records, "Started recording", "Stopped recording");
        change (was.filesFirst, p.filesFirst, "Switched FILES SYNC PRIORITY MODE on", "Switched FILES SYNC PRIORITY MODE off");
        change (was.weak, p.weak, "Lost the connection", "Is connected again");
        if (p.videos != was.videos)
            tell (name, p.videos > was.videos ? "Shares a video" : "Stopped a video");
        for (auto& t : p.armed)
            if (was.armed.count (t) == 0)
                if (auto* track = doc().find (t))
                    tell (name, "Got track \"" + track->str ("name") + "\" ready to record");
    }
}

//============================================================================== files before everything else
void Session::setFilesFirst (bool on)
{
    if (on == isFilesFirst())
        return;
    shared->setFilesFirst (on);
    if (server != nullptr)
        server->setFilesFirst (on);
    if (on && talk->isRunning())
        setVoice (false);
    showMessage (on ? "FILES SYNC PRIORITY MODE: FILES GET ALL THE SPEED THERE IS. NO VOICE CHAT AND NO VIDEOS MEANWHILE" : "FILES SYNC PRIORITY MODE IS OFF. THE VOICE CHAT IS OPEN AGAIN", 6000);
    measureHealth();
    sendChangeMessage();
}

//============================================================================== the chat
/** The words of the joke that only one name may make. */
static bool sendsAway (const String& text)
{
    const auto letters = text.toLowerCase().replaceCharacter (0x451, 0x435).removeCharacters (" \t\n.,!?-");
    return letters.contains (String (CharPointer_UTF8 ("пошелнахуй")));
}

void Session::say (const String& text, const String& to)
{
    shared->say (text, {}, {}, 0, to);
    if (to.isEmpty() || ! nameGuard::isTaken (shared->userName()) || ! sendsAway (text))
        return;
    for (auto& o : shared->getOthers())
        if (o.name == to)
            return shared->hush (o.id);
}

bool Session::allowsTalk (std::function<void()> afterwards)
{
    if (! isFilesFirst())
        return true;
    if (askFilesFirst)
        askFilesFirst (std::move (afterwards));
    else
        showMessage ("FILES SYNC PRIORITY MODE IS ON. SWITCH IT OFF IN MEDIA DATA, TRANSFERS TO TALK AGAIN");
    return false;
}

//============================================================================== how fast the line is
void Session::runLineTest (std::function<void (const lineTest::Result&)> done)
{
    importers.addJob ([to = address, done, weak = WeakReference<Session> (this)]
    {
        auto* job = ThreadPoolJob::getCurrentThreadPoolJob();
        const auto result = lineTest::run (to, [job] { return job == nullptr || ! job->shouldExit(); });
        MessageManager::callAsync ([weak, done, result] { if (weak != nullptr) done (result); });
    });
}

void Session::testLine()
{
    if (testing)
        return;
    if (server == nullptr)
    {
        if (shared->getState() != Client::State::online)
            return showMessage ("THERE IS NO CONNECTION TO THE HOST AT THE MOMENT");
        testing = true;
        showMessage ("MEASURING THE LINE TO THE HOST, ABOUT 15 SECONDS...", 60000);
        return runLineTest ([this] (const lineTest::Result& r)
        {
            testing = false;
            showMessage ("THE LINE HAS BEEN MEASURED");
            showReport ("Test of the line", lineText (r, healthOf (0).way, "the host"), {});
        });
    }
    quietTest = false;
    testLines();
}

void Session::checkLines()
{
    if (testing)
        return;
    if (server == nullptr)
    {
        if (shared->getState() != Client::State::online)
            return showMessage ("THERE IS NO CONNECTION TO THE HOST AT THE MOMENT");
        return shared->sendNote (0, "checkLines", {});
    }
    quietTest = true;
    testLines();
}

/** What a line can do is known now, or it is being measured. The host tells everybody. */
void Session::lineIs (int person, const LineCheck& check)
{
    lines[person] = check;
    if (server != nullptr)
        shared->sendNote (0, "line", {}, JSON::toString (message ("line", { { "person", person }, { "running", check.running }, { "result", check.result.toVar() } }), true));
    sendChangeMessage();
}

/** The host's side: one line after the other. */
void Session::testLines()
{
    lineTests.clear();
    for (auto& o : shared->getOthers())
        lineTests[o.id] = {};
    if (lineTests.empty())
        return showMessage ("NOBODY ELSE IS HERE, SO THERE IS NO LINE TO MEASURE");
    // one after the other, or they would share the line
    testing = true;
    showMessage ("MEASURING THE LINES OF ALL OTHERS, ABOUT 15 SECONDS EACH...", 60000);
    lineIs (lineTests.begin()->first, { true, {} });
    shared->sendNote (lineTests.begin()->first, "testLine", {});
    Timer::callAfterDelay (60000 * (int) lineTests.size(), [weak = WeakReference<Session> (this)] { if (weak != nullptr && weak->testing && weak->server != nullptr) weak->showLineTests(); });
}

/** Either the host asks me to measure, or somebody whom I asked has done it. */
void Session::lineTested (int person, const String& result)
{
    if (result.isEmpty())
    {
        const auto* p = shared->personCalled (person);
        if (server == nullptr && p != nullptr && p->host)
            runLineTest ([this, person] (const lineTest::Result& r) { shared->sendNote (person, "lineTested", {}, JSON::toString (r.toVar(), true)); });
        return;
    }
    if (! testing || lineTests.count (person) == 0)
        return;
    const auto* p = shared->personCalled (person);
    lineIs (person, { false, lineTest::Result::fromVar (JSON::parse (result)) });
    lineTests[person] = lineText (lineTest::Result::fromVar (JSON::parse (result)), healthOf (person).way, p != nullptr ? p->name : String ("Somebody who has left"));
    for (auto& [id, text] : lineTests)
        if (text.isEmpty() && shared->personCalled (id) != nullptr)
        {
            lineIs (id, { true, {} });
            return shared->sendNote (id, "testLine", {});
        }
    showLineTests();
}

void Session::showLineTests()
{
    testing = false;
    showMessage ("THE LINES HAVE BEEN MEASURED");
    for (auto& [id, check] : std::map<int, LineCheck> (lines))
        if (check.running)
            lineIs (id, {});            // no answer
    if (quietTest)
        return;
    StringArray all;
    for (auto& [id, text] : lineTests)
        all.add (text.isNotEmpty() ? text : String ("No answer from ") + (shared->personCalled (id) != nullptr ? shared->personCalled (id)->name : String ("somebody who has left")));
    showReport ("Test of the line", all.joinIntoString ("\n\n"), {});
}

//============================================================================== what comes in at everybody's sound card
void Session::askForInputs()
{
    inputsAsked[0] = monotonicMs();
    shared->sendNote (0, "signals?", {});
    tellInputs();
}

/** To those who asked a moment ago. */
void Session::tellInputs()
{
    const auto now = monotonicMs();
    std::erase_if (inputsAsked, [now] (auto& a) { return now - a.second > 4000; });
    inputPeaks->on = ! inputsAsked.empty();
    if (inputsAsked.empty() || now - inputsTold < 150)
        return;
    inputsTold = now;
    std::array<float, 64> peaks;
    for (size_t c = 0; c < peaks.size(); ++c)
        peaks[c] = inputPeaks->channels[c].exchange (0);
    Array<var> all;
    for (auto& i : inputs())
        if (! i.midi && ! i.stereo && all.size() < 32)
            if (const auto c = audio->channelsOf (i.id); c.size() == 1 && isPositiveAndBelow (c[0], (int) peaks.size()))
                all.add (message ("input", { { "name", i.name }, { "peak", std::round (peaks[(size_t) c[0]] * 1000) / 1000 } }));
    auto* device = audio->devices().getCurrentAudioDevice();
    const auto text = JSON::toString (message ("inputs", { { "device", device != nullptr ? device->getName() : String() }, { "rate", device != nullptr ? device->getCurrentSampleRate() : 0.0 }, { "all", all } }), true);
    for (auto& [who, when] : inputsAsked)
        if (who == 0)   inputsCame (0, text);
        else            shared->sendNote (who, "signals", {}, text);
}

void Session::inputsCame (int from, const String& json)
{
    const auto v = JSON::parse (json);
    Signals all { v["device"].toString().substring (0, 80), v["rate"], monotonicMs(), {} };
    if (auto* a = v["all"].getArray())
        for (auto& i : *a)
            if (all.peaks.size() < 32)
                all.peaks.push_back ({ i["name"].toString().substring (0, 40), jlimit (0.0f, 4.0f, (float) i["peak"]) });
    theirSignals[from] = std::move (all);
}

/** "to" and "from" as the one sees it who measured, which is always the guest. */
String Session::lineText (const lineTest::Result& r, const String& way, const String& who) const
{
    const bool host = server != nullptr;
    StringArray s { who.substring (0, 1).toUpperCase() + who.substring (1) + ": " + (way == "DIRECT" ? "direct connection over the internet" : way == "RELAY" ? "through a RELAY" : "no relay, the same network or an open port")
                    + (r.ok ? ", there and back in " + String (roundToInt (r.ms)) + " ms" : String()) };
    if (! r.ok)
        s.add ("The test did not get through. The connection broke off or is very slow.");
    else
    {
        const auto line = [&] (const String& name, double all, double files)
        {
            s.add (name + ": the line can do " + speedText (all) + ", files get " + speedText (files) + " (" + String (roundToInt (jmin (1.0, files / jmax (1.0, all)) * 100)) + "%)");
        };
        line (host ? "From you" : "To you", r.down, r.filesDown);
        line (host ? "To you" : "From you", r.up, r.filesUp);
        if (way == "RELAY")
            s.add ("The relay is the limit: the two computers do not reach each other directly.");
    }
    return s.joinIntoString ("\n");
}
