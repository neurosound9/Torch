#include "Session.h"
#include "../core/Pads.h"
#include "../core/Routing.h"
#include "../net/StoredProject.h"

using namespace juce;
using namespace nd;

/** What the assistant can reach. */
struct Session::Desk : ai::Desk
{
    explicit Desk (Session& x) : s (x) {}
    Session& s;
    String step;                                        ///< everything during one request is one step for undo

    void begin() override                               { step = "ai " + newId(); }
    const Document& doc() const override                { return s.doc(); }
    void perform (Changes c) override                   { s.perform (std::move (c), step); }
    void undo() override                                { s.undo(); begin(); }

    Now now() const override
    {
        Now n;
        n.beat = s.getBeat();
        n.playing = s.isPlaying();
        n.recording = s.isRecording();
        n.click = s.engine().isClickOn();
        n.loop = s.loop();
        n.track = s.selectedTrack;
        n.clips = s.selectedClips;
        n.solo = s.solo;
        n.armed = s.armed;
        return n;
    }

    void play() override                                { s.play(); }
    void stop() override
    {
        if (s.isRecording())
            s.toggleRecord();
        s.stop();
    }
    void record() override                              { s.toggleRecord(); }
    void locate (double beat) override                  { s.locate (beat); }
    void setLoop (const Loop& l) override               { s.setLoop (l); }
    void setClick (bool on) override                    { if (on != s.engine().isClickOn()) s.toggleClick(); }
    void setSolo (const String& t, bool on) override    { if (on != (s.solo.count (t) != 0)) s.toggleSolo (t); }
    void setArmed (const String& t, bool on) override   { if (on != s.isArmed (t)) s.toggleArmed (t); }
    bool canChangeTempo() override                      { return s.canChangeTempo(); }

    std::vector<Plugin> plugins() const override
    {
        std::vector<Plugin> out;
        for (auto& e : Effect::all())
            if (e.instrument)                       // the old effects only play on in projects that have them
                out.push_back ({ e.id, e.name });
        for (auto& i : s.library().all())
            out.push_back ({ i.ref.toString(), i.ref.name, i.maker, i.kind });
        return out;
    }

    std::vector<Knob> knobs (const String& insert) const override
    {
        std::vector<Knob> out;
        auto* e = doc().find (insert);
        if (auto* builtIn = e != nullptr ? Effect::find (e->str ("effect")) : nullptr)
        {
            for (size_t i = 0; i < builtIn->knobs.size(); ++i)
            {
                const auto key = "p" + String (i);
                out.push_back ({ key, builtIn->knobs[i].label, builtIn->knobs[i].text (e->num (key.toRawUTF8())) });
            }
            return out;
        }
        for (auto& [key, name] : s.engine().knobsOf (insert))
        {
            const automation::Target t { insert, key };
            out.push_back ({ key, name, s.engine().textOf (t, s.automatedValue (t)) });
        }
        return out;
    }

    String textOf (const String& insert, const String& key, double place) const override
    {
        auto* e = doc().find (insert);
        if (auto* builtIn = e != nullptr ? Effect::find (e->str ("effect")) : nullptr)
            return builtIn->knobs[(size_t) jlimit (0, (int) builtIn->knobs.size() - 1, key.substring (1).getIntValue())].text (place);
        return s.engine().textOf ({ insert, key }, place);
    }

    std::optional<double> placeOf (const String& insert, const String& key, const String& text) const override
    {
        return ai::placeFor (text, [&] (double v) { return textOf (insert, key, v); });
    }

    StringArray menu() const override                   { return s.menuItems ? s.menuItems (false) : StringArray(); }
    StringArray menuPlaces() const override             { return s.menuItems ? s.menuItems (true) : StringArray(); }
    bool asksFirst (const String& item) const override  { return cannotBeUndone().contains (item); }
    bool choose (const String& item) override           { return s.chooseMenuItem && s.chooseMenuItem (item); }

    void select (const std::vector<String>& tracks, const std::set<String>& clips, juce::Range<double> beats) override
    {
        if (! clips.empty())
            return s.selectClips (clips);
        if (tracks.empty())
            return;
        s.select (tracks.front(), {});
        s.selectedTracks = { tracks.begin(), tracks.end() };
        if (! beats.isEmpty())
        {
            Session::Range r;
            for (auto& t : tracks)
                if (auto* track = doc().find (t); track != nullptr && ! routing::isBus (*track) && ! pads::isPad (doc(), t))
                {
                    auto* playlist = doc().activePlaylist (t);
                    r.lanes.push_back (playlist != nullptr ? playlist->id : t);
                }
            r.seconds = { edits::beatsToSeconds (doc(), beats.getStart()), edits::beatsToSeconds (doc(), beats.getEnd()) };
            s.range = r;
        }
        s.ChangeBroadcaster::sendChangeMessage();
    }

    bool openPlugin (const String& insert) override
    {
        if (! s.openPlugin || PluginRef::parse (doc().find (insert)->str ("effect")) == std::nullopt)
            return false;
        s.openPlugin (insert);
        return true;
    }

    void freeze (const std::vector<String>& tracks, bool on) override      { s.setFrozen (tracks, on); }
    void hide (const std::vector<String>& tracks, bool on) override
    {
        for (auto& t : tracks)
            if (on) s.view.hiddenTracks.insert (t);
            else    s.view.hiddenTracks.erase (t);
        s.viewChanged();
    }

    bool splitToMono (const std::vector<String>& tracks) override
    {
        const bool any = std::any_of (tracks.begin(), tracks.end(), [this] (auto& t) { return s.isStereo (t); });
        if (any)
            s.splitToMono (tracks);
        return any;
    }

    void quantise (const std::set<String>& clips, double grid) override
    {
        auto q = s.quantiseSettings();
        if (grid > 0)
            q.step = grid;
        perform (midi::quantise (doc(), midi::notesIn (doc(), clips), q));
    }

    String render (const Render& r) override
    {
        RenderJob::Order o;
        o.from = edits::beatsToSeconds (doc(), r.beats.getStart());
        o.to = r.beats.isEmpty() ? s.lengthInSeconds() : edits::beatsToSeconds (doc(), r.beats.getEnd());
        if (o.to - o.from < 0.01)
            return "there is nothing in the song yet";
        o.plugins = r.plugins;
        o.finish.format = r.format == "mp3" ? finish::Format::mp3 : r.format == "flac" ? finish::Format::flac : finish::Format::wav;
        o.finish.bits = 24;
        const auto places = s.folder().renders();
        places.createDirectory();
        const auto title = File::createLegalFileName (s.projectTitle().isNotEmpty() ? s.projectTitle() : String ("Song"));
        o.items.push_back ({ {}, "The mix", places.getNonexistentChildFile (title, o.finish.extension()) });
        return s.startRender (std::move (o), [session = &s] (auto& results)
        {
            for (auto& x : results)
                session->showMessage (x.error.isEmpty() ? "RENDERED: " + x.file.getFileName() : "NOT RENDERED: " + x.error.toUpperCase());
        });
    }

    void chat (const String& text) override             { s.client().say (text); }

    String loadPads (const String& rack, const std::vector<PadFile>& sounds) override
    {
        if (s.mayNot())
            return "this person may only listen";
        std::vector<Session::PadFile> all;
        for (auto& x : sounds)
        {
            if (! x.file.existsAsFile())
                return "there is no file " + x.file.getFullPathName();
            if (! Session::isSound (x.file))
                return x.file.getFileName() + " is no sound. WAV, AIFF, FLAC, OGG and MP3 work";
            all.push_back ({ x.note, x.file, x.chokes });
        }
        ++loading->left;
        s.soundsOntoPads (rack, all, step, [l = loading] (StringArray missing)
        {
            --l->left;
            if (! missing.isEmpty())
                l->trouble = "these could not be loaded: " + missing.joinIntoString (", ");
        });
        return {};
    }

    struct Loading { int left = 0; String trouble; };
    const std::shared_ptr<Loading> loading = std::make_shared<Loading>();       ///< the files may take longer than this lives
    bool isBusy() const override                        { return loading->left > 0; }
    String takeTrouble() override                       { return std::exchange (loading->trouble, String()); }

    std::vector<Project> projects() const override
    {
        std::vector<Project> out;
        std::set<File> seen { s.server != nullptr ? s.server->file() : s.copyFile };
        const auto add = [&] (const File& f, const String& title)
        {
            if (f.existsAsFile() && seen.insert (f).second)
                out.push_back ({ title.isNotEmpty() ? title : f.getFileNameWithoutExtension(), f.getLastModificationTime().formatted ("%d.%m.%Y"), f });
        };
        for (auto& r : RecentProject::load (s.settings))
            add (r.file, r.title);
        for (auto& folder : s.ownProjects().findChildFiles (File::findDirectories, false))
            add (ProjectFolder::projectFileIn (folder), {});
        std::stable_sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.file.getLastModificationTime() > b.file.getLastModificationTime(); });
        return out;
    }

    bool read (const Project& p, Document& song, String& said) override
    {
        StoredProject other;
        if (StoredProject::read (p.file, other).failed())
            return false;
        song = std::move (other.doc);
        said = ai::Assistant::read (Session::assistantFile (p.file.getParentDirectory()));
        return true;
    }
};

void Session::startAssistant (const File& folder)
{
    desk = std::make_unique<Desk> (*this);
    helper = std::make_unique<ai::Assistant> (*desk);
    ears = std::make_unique<ai::Speech> (folder.getChildFile ("Speech"));
    ai::Assistant::Settings a;
    a.address = settings.getValue ("aiAddress", a.address);
    a.key = settings.getValue ("aiKey");
    a.model = settings.getValue ("aiModel");
    a.level = (ai::Assistant::Settings::Level) jlimit (0, 2, settings.getIntValue ("aiLevel"));
    a.otherProjects = settings.getBoolValue ("aiOtherProjects");
    helper->setSettings (a);
    if (shared->folder().isOpen())
        helper->setFile (assistantFile (shared->folder().root()));
    if (settings.getBoolValue ("mcpOn"))
        if (const auto error = startOutsideHelp(); error.isNotEmpty())
            helper->tell (error);
}

String Session::startOutsideHelp()
{
    auto key = settings.getValue ("mcpKey");
    if (key.isEmpty())
    {
        key = ai::Mcp::newKey();
        settings.setValue ("mcpKey", key);
        settings.saveIfNeeded();
    }
    outsideDesk = std::make_unique<Desk> (*this);
    outside = std::make_unique<ai::Mcp> (*outsideDesk, key, ai::Mcp::usualPort, [this] (const String& answer) { helper->showDone (answer); });
    if (outside->isRunning())
        return {};
    outside.reset();
    return "Other programs can't control this TORCH: port " + String (ai::Mcp::usualPort) + " is taken, perhaps by a second TORCH.";
}

void Session::setOutsideHelp (bool on)
{
    outside.reset();
    if (on)
        if (const auto error = startOutsideHelp(); error.isNotEmpty())
            helper->tell (error);
    settings.setValue ("mcpOn", outside != nullptr);
    settings.saveIfNeeded();
}

String Session::outsideHelpText() const
{
    if (outside == nullptr)
        return {};
    return "claude mcp add --transport http torch " + outside->address() + " --header \"Authorization: Bearer " + settings.getValue ("mcpKey") + "\"";
}

void Session::setAssistant (const ai::Assistant::Settings& a)
{
    settings.setValue ("aiAddress", a.address);
    settings.setValue ("aiKey", a.key);
    settings.setValue ("aiModel", a.model);
    settings.setValue ("aiLevel", (int) a.level);
    settings.setValue ("aiOtherProjects", a.otherProjects);
    settings.saveIfNeeded();
    helper->setSettings (a);
}

String Session::spokenLanguage() const
{
    if (const auto chosen = settings.getValue ("aiLanguage"); chosen.isNotEmpty())
        return chosen == "any" ? String() : chosen;
    return SystemStats::getDisplayLanguage().substring (0, 2).toLowerCase();
}

//==============================================================================
void Session::talkToAssistant()
{
    using Help = ai::Assistant::Line::Help;
    if (talking)
        return talked();
    if (helper->isBusy() || ears->isRecognising())
        return;
    if (! ai::Speech::isPossible())
        return helper->tell ("This processor is too old to recognise speech. Writing works.");
    if (ears->isDownloading())
        return;
    if (! ears->isHere())
        return helper->tell ("To understand speech, TORCH needs the Whisper model once: " + String (ai::Speech::megabytes) + " MB from Hugging Face. After that everything stays on this computer.", Help::speechModel);

    withVoiceDevice ([this] { beginTalking(); });
}

void Session::beginTalking()
{
    if (talking)
        return;
    const auto error = talk->open (voiceDevice().get());
    auto* device = talk->devices().getCurrentAudioDevice();
    if (device == nullptr || device->getActiveInputChannels().isZero())
    {
        talk->close();
        return helper->tell ("There is no microphone. Choose one under DEVICES, on the right side." + (error.isNotEmpty() ? " (" + error + ")" : String()));
    }
    talking = true;
    talkLevel = 0;
    pause = {};
    lastListen = Time::getMillisecondCounterHiRes();
    talk->beginListening();
    sendChangeMessage();
}

void Session::followTalk()
{
    const auto now = Time::getMillisecondCounterHiRes();
    if (! talking || now - lastListen < 100)
        return;
    talkLevel = talk->takeLoudness();
    const auto state = pause.add (talkLevel, (now - lastListen) / 1000);
    lastListen = now;
    if (state == ai::Pause::State::finished)
        talked();
    else if (state == ai::Pause::State::nothing)
    {
        stopTalking();
        helper->tell ("I heard nothing. Is the right microphone chosen under DEVICES?");
    }
}

void Session::stopTalking()
{
    if (! talking)
        return;
    talking = false;
    talk->endListening();
    talk->close();
    sendChangeMessage();
}

void Session::talked()
{
    talking = false;
    auto sound = ai::Speech::to16k (talk->endListening());
    talk->close();

    // words that nobody outside of a studio uses
    const auto language = spokenLanguage();
    String hint;
    if (language == "ru")
        hint = String (CharPointer_UTF8 ("Команда для музыкальной программы: дорожка, клип, плагин, громкость, панорама, компрессор, эквалайзер, ревербератор, темп, такт, маркер, луп, мьют, соло, посыл, автоматизация, децибел. "));
    String names;
    for (auto* t : doc().tracks())
        if (names.length() < 200)
            names << (names.isEmpty() ? "" : ", ") << t->str ("name");
    hint << names << ".";

    // the sound comes first
    const auto cores = jmax (1, SystemStats::getNumPhysicalCpus());
    ears->recognise (std::move (sound), language, hint, jlimit (1, 8, isPlaying() ? cores / 2 : cores - 1), [this] (String text, String error)
    {
        if (error.isNotEmpty())         helper->tell (error);
        else if (text.isEmpty())        helper->tell ("I could not understand that. Please say it again.");
        else                            helper->ask (text);
        sendChangeMessage();
    });
    sendChangeMessage();
}
