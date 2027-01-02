#include "Session.h"
#include "../core/Freeze.h"
#include "../core/Pads.h"
#include "../core/Routing.h"
#include "../engine/Spectrum.h"
#include "../net/RackFile.h"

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
    String perform (Changes c) override
    {
        if (s.mayNot())
            return "this person may only listen";
        if (const auto why = whyFrozen (freeze::frozenTrackOf (doc(), c)); why.isNotEmpty())
            return why;
        s.perform (std::move (c), step);
        return {};
    }
    String whyFrozen (const String& track) const
    {
        auto* t = doc().find (track);
        return t != nullptr && t->flag ("freeze") ? "\"" + t->str ("name") + "\" is frozen, so nothing was changed. It has to be unfrozen first" : String();
    }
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

    String freeze (const std::vector<String>& tracks, bool on) override
    {
        if (s.mayNot())
            return "this person may only listen";
        s.setFrozen (tracks, on);
        return {};
    }
    void hide (const std::vector<String>& tracks, bool on) override
    {
        for (auto& t : tracks)
            if (on) s.view.hiddenTracks.insert (t);
            else    s.view.hiddenTracks.erase (t);
        s.viewChanged();
    }

    String splitToMono (const std::vector<String>& tracks) override
    {
        if (s.mayNot())
            return "this person may only listen";
        const bool any = std::any_of (tracks.begin(), tracks.end(), [this] (auto& t) { return s.isStereo (t); });
        if (! any)
            return "there is no stereo audio there";
        s.splitToMono (tracks);
        return {};
    }

    String quantise (const std::set<String>& clips, double grid) override
    {
        auto q = s.quantiseSettings();
        if (grid > 0)
            q.step = grid;
        return perform (midi::quantise (doc(), midi::notesIn (doc(), clips), q));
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
        if (r.tracks.empty())
            o.items.push_back ({ {}, "The mix", places.getNonexistentChildFile (title, o.finish.extension()) });
        std::set<File> taken;
        for (auto& id : r.tracks)
            if (auto* t = doc().find (id))
            {
                const auto name = title + " - " + File::createLegalFileName (t->str ("name"));
                auto file = places.getNonexistentChildFile (name, o.finish.extension());
                for (int n = 2; ! taken.insert (file).second; ++n)      // two tracks can have the same name
                    file = places.getNonexistentChildFile (name + " " + String (n), o.finish.extension());
                o.items.push_back ({ id, t->str ("name"), file });
            }
        const auto problem = s.startRender (std::move (o), [session = &s, l = loading] (auto& results)
        {
            StringArray wrong;
            for (auto& x : results)
            {
                session->showMessage (x.error.isEmpty() ? "RENDERED: " + x.file.getFileName() : "NOT RENDERED: " + x.error.toUpperCase());
                auto& m = x.measured;
                if (x.error.isEmpty())
                    l->news.add (x.file.getFullPathName() + ": " + String (m.seconds, 1) + " s"
                                 + (m.peak <= finish::silence ? String (", SILENT") : ", " + String (m.loudness, 1) + " LUFS, true peak " + String (m.truePeak, 1) + " dB" + (x.clipped ? ", CLIPPED" : "")));
                else
                    wrong.add (x.name + ": " + x.error);
            }
            l->rendering = false;
            l->end (wrong.joinIntoString ("; "));
        });
        if (problem.isEmpty())
        {
            ++loading->left;
            loading->rendering = true;
        }
        return problem;
    }

    String measure (const Render& r, bool spectrum) override
    {
        RenderJob::Order o;
        o.from = edits::beatsToSeconds (doc(), r.beats.getStart());
        o.to = r.beats.isEmpty() ? s.lengthInSeconds() : edits::beatsToSeconds (doc(), r.beats.getEnd());
        if (o.to - o.from < 0.01)
            return "there is nothing in the song yet";
        o.tail = false;
        o.finish.bits = 32;
        const auto place = File::getSpecialLocation (File::tempDirectory).getChildFile ("torch-measure-" + newId());
        if (! place.createDirectory())
            return "there is no room for it on this computer";
        if (r.tracks.empty())
            o.items.push_back ({ {}, "The mix", place.getChildFile ("mix.wav") });
        for (auto& id : r.tracks)
            if (auto* t = doc().find (id))
                o.items.push_back ({ id, t->str ("name"), place.getChildFile (String (o.items.size()) + ".wav") });
        const auto problem = s.startRender (std::move (o), [l = loading, place, spectrum] (auto& results)
        {
            l->rendering = false;
            // reading it again takes a moment for a long song
            Thread::launch ([l, place, spectrum, all = results]
            {
                StringArray lines, wrong;
                WavAudioFormat wav;
                for (auto& x : all)
                {
                    if (x.error.isNotEmpty())
                    {
                        wrong.add (x.name + ": " + x.error);
                        continue;
                    }
                    auto& m = x.measured;
                    auto line = x.name + ", " + String (m.seconds, 1) + " s: " + (m.peak <= finish::silence ? String ("SILENT") : String (m.loudness, 1) + " LUFS, true peak " + String (m.truePeak, 1) + " dB" + (x.clipped ? ", CLIPPED" : ""));
                    if (spectrum && m.peak > finish::silence)
                        if (std::unique_ptr<AudioFormatReader> reader (wav.createReaderFor (x.file.createInputStream().release(), true)); reader != nullptr)
                            line << "; " << spectrumOf (*reader).text();
                    lines.add (line);
                }
                place.deleteRecursively();
                MessageManager::callAsync ([l, lines, trouble = wrong.joinIntoString ("; ")]
                {
                    l->news.addArray (lines);
                    l->end (trouble);
                });
            });
        });
        if (problem.isNotEmpty())
        {
            place.deleteRecursively();
            return problem;
        }
        StringArray live;       // a silence that would be a riddle otherwise
        for (auto* t : doc().tracks())
            if (s.isMonitored (t->id) && ! s.inputOf (t->id).midi && (r.tracks.empty() || std::find (r.tracks.begin(), r.tracks.end(), t->id) != r.tracks.end()))
                live.add (t->str ("name"));
        if (! live.isEmpty())
            loading->news.add ("I is lit on " + live.joinIntoString (", ") + ": it plays its input, its clips are not in this");
        ++loading->left;
        loading->rendering = true;
        return {};
    }

    void chat (const String& text) override             { s.client().say (text); }

    String loadPads (const String& rack, const std::vector<PadFile>& sounds) override
    {
        if (s.mayNot())
            return "this person may only listen";
        if (const auto why = whyFrozen (rack); why.isNotEmpty())
            return why;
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
            l->end (missing.isEmpty() ? String() : "these could not be loaded: " + missing.joinIntoString (", "));
        });
        return {};
    }

    StringArray templates() const override
    {
        StringArray out;
        for (auto& f : s.templates())
            out.add (nameOf (f));
        return out;
    }

    String addTemplate (const String& name, const String& trackName) override
    {
        if (s.mayNot())
            return "this person may only listen";
        for (auto& f : s.templates())
            if (nameOf (f) == name)
            {
                std::set<String> before;
                for (auto* t : doc().tracks())
                    before.insert (t->id);
                ++loading->left;
                s.loadTemplate (f, { step, [l = loading, session = WeakReference<Session> (&s), before, trackName, key = step] (const String& trouble, const StringArray& notes)
                {
                    if (session == nullptr || trouble.isNotEmpty())
                        return l->end (trouble);
                    StringArray made;
                    for (auto* t : session->doc().tracks())
                        if (before.count (t->id) == 0 && ! pads::isPad (session->doc(), t->id))
                        {
                            const bool rename = made.isEmpty() && trackName.isNotEmpty();
                            StringArray with;
                            for (auto* x : session->doc().insertsOf (t->id))
                                with.add (effectName (x->str ("effect")));
                            made.add ("\"" + (rename ? trackName : t->str ("name")) + "\"" + (with.isEmpty() ? String() : " with " + with.joinIntoString (", ")));
                        }
                    if (trackName.isNotEmpty())
                        for (auto* t : session->doc().tracks())
                            if (before.count (t->id) == 0 && ! pads::isPad (session->doc(), t->id))
                            {
                                session->perform ({ Change::set (t->id, { { "name", trackName } }) }, key);
                                break;
                            }
                    if (made.isEmpty())
                        return l->end ("there was no track in it");
                    l->news.add ("Added " + made.joinIntoString ("; "));
                    l->news.addArray (notes);
                    l->end ({});
                } });
                return {};
            }
        return "there is no template " + name;
    }

    String saveTemplate (const String& track, const String& name) override
    {
        const auto file = s.templateFolder().getChildFile (File::createLegalFileName (name) + trackFile::extension);
        if (file.exists())
            return "there is already a template with this name. Take another one";
        const auto r = s.saveTemplate (track, file);
        return r.failed() ? r.getErrorMessage() : String();
    }

    String addAudio (const File& file, const String& track, double beat, double bpm) override
    {
        if (s.mayNot())
            return "this person may only listen";
        if (const auto why = whyFrozen (track); why.isNotEmpty())
            return why;                 // before the file is copied and goes to the others
        if (! file.existsAsFile())
            return "there is no file " + file.getFullPathName();
        if (! Session::isSound (file))
            return file.getFileName() + " is no sound. WAV, AIFF, FLAC, OGG and MP3 work";
        std::set<String> before;
        for (auto& [id, e] : doc().all())
            if (e.type == "audio")
                before.insert (id);
        ++loading->left;
        s.importAudio ({ file }, track, beat, bpm, { step, [l = loading, session = WeakReference<Session> (&s), before] (const String& trouble, const StringArray&)
        {
            bool there = false;
            if (session != nullptr && trouble.isEmpty())
                for (auto& [id, e] : session->doc().all())
                    if (e.type == "audio" && before.count (id) == 0)
                    {
                        there = true;
                        auto& d = session->doc();
                        auto* list = d.find (e.parent());
                        auto* t = list != nullptr ? d.find (list->parent()) : nullptr;
                        l->news.add ("It is " + String (e.num ("source"), 2) + " s long" + (t != nullptr ? ", on \"" + t->str ("name") + "\"" : String())
                                     + (e.flag ("warp") ? ", and follows the tempo, made for " + String (e.num ("tempo"), 1) + " BPM" : String()));
                    }
            l->end (trouble.isEmpty() && ! there ? String ("it could not be put there: the track was frozen or taken away in the meantime") : trouble);
        } });
        return {};
    }

    /** What still goes on. Files may take longer than this object lives. */
    struct Loading
    {
        int left = 0;
        bool rendering = false;
        String trouble;
        StringArray news;
        void end (const String& wrong)
        {
            --left;
            if (wrong.isNotEmpty())
                trouble = wrong;
        }
    };
    const std::shared_ptr<Loading> loading = std::make_shared<Loading>();

    bool isBusy() const override
    {
        // the person can stop a render, and then nobody tells
        if (loading->rendering && s.rendering == nullptr)
        {
            loading->rendering = false;
            loading->end ("the render was stopped");
        }
        return loading->left > 0;
    }

    After takeAfter() override
    {
        After a { loading->trouble, loading->news.joinIntoString ("\n") };
        loading->trouble.clear();
        loading->news.clear();
        return a;
    }

    String nameOf (const File& f) const
    {
        return f.getRelativePathFrom (s.templateFolder()).replaceCharacter ('\\', '/').upToLastOccurrenceOf (".", false, false);
    }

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
    helper->setWorkFolder (folder.getChildFile ("Claude Code"));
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

void Session::renewOutsideKey()
{
    outside.reset();                    // whoever is in with the old one is out
    settings.setValue ("mcpKey", ai::Mcp::newKey());
    setOutsideHelp (true);
    if (outside != nullptr)
        helper->tell ("There is a new key. The old one does not work any more: copy the command again.");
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
