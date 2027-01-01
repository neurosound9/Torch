#include "Session.h"
#include "../core/Pads.h"
#include "../engine/PluginState.h"
#include "../core/Freeze.h"
#include "../net/RackFile.h"
#include "../core/Routing.h"
#include "../aaf/AafExport.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr double presenceInterval = 100, driftCheckInterval = 1000, largestDrift = 0.04, largestPull = 0.15;

File usualProjectsFolder()
{
    return File::getSpecialLocation (File::userMusicDirectory).getChildFile ("Torch");
}
}

File Session::projectsFolder (PropertiesFile& p)
{
    const auto chosen = p.getValue ("projectsFolder");
    return File::isAbsolutePath (chosen) ? File (chosen) : usualProjectsFolder();
}

void ViewState::toggle (Unit u)
{
    auto& on = u == Unit::bars ? bars : u == Unit::time ? seconds : samples;
    if (! on || numRulers() > 1)
        on = ! on;
}

var ViewState::toVar() const
{
    const auto list = [] (const std::set<String>& ids) { Array<var> a; for (auto& id : ids) a.add (id); return var (a); };
    auto* heights = new DynamicObject();
    if (trackHeights.size() < 2000)         // of all projects ever
        for (auto& [id, h] : trackHeights)
            heights->setProperty (id, h);
    return message ("v", { { "heights", var (heights) }, { "zoom", pixelsPerBeat }, { "first", firstBeat }, { "waves", waveZoom }, { "inserts", showInserts }, { "sends", showSends }, { "routing", showOutput }, { "group", showGroup },
                           { "levels", showLevels }, { "comments", showComments }, { "phase", showPhase }, { "master", showMaster },
                           { "rec", showArm }, { "monitor", showMonitor }, { "input", showInput }, { "mixInput", mixInput }, { "mixRec", mixArm }, { "mixMonitor", mixMonitor }, { "mixInserts", mixInserts }, { "mixSends", mixSends }, { "mixRouting", mixOutput }, { "mixGroup", mixGroup }, { "mixComments", mixComments }, { "mixPhase", mixPhase }, { "mixDelay", mixDelay }, { "mixPeak", mixPeak }, { "mixRms", mixRms }, { "size", trackSize },
                           { "seconds", seconds && ! bars }, { "bars", bars }, { "time", seconds }, { "samples", samples }, { "closed", list (closedFolders) }, { "hidden", list (hiddenTracks) } });
}

ViewState ViewState::fromVar (const var& v)
{
    ViewState s;
    const auto list = [] (const var& a) { std::set<String> ids; if (auto* l = a.getArray()) for (auto& id : *l) ids.insert (id.toString()); return ids; };
    s.pixelsPerBeat = jlimit (1.0, closest, (double) v["zoom"]);
    s.firstBeat = jlimit (0.0, 100000.0, (double) v["first"]);
    s.waveZoom = jlimit (1.0, 64.0, (double) v["waves"]);
    s.showInserts = v["inserts"];
    s.showSends = v["sends"];
    s.showOutput = v["routing"];
    s.showGroup = v.getProperty ("group", v["routing"]);             // until 0.18 the two were one
    s.showLevels = v["levels"];
    s.showComments = v["comments"];
    s.showPhase = v["phase"];
    s.showMaster = v["master"];
    s.showArm = v.getProperty ("rec", true);
    s.showMonitor = v.getProperty ("monitor", true);
    s.showInput = v.getProperty ("input", true);
    s.mixInput = v["mixInput"];
    s.mixArm = v.getProperty ("mixRec", true);
    s.mixMonitor = v.getProperty ("mixMonitor", true);
    s.mixInserts = v["mixInserts"];
    s.mixSends = v["mixSends"];
    s.mixOutput = v["mixRouting"];
    s.mixGroup = v.getProperty ("mixGroup", v["mixRouting"]);
    s.mixComments = v["mixComments"];
    s.mixPhase = v["mixPhase"];
    s.mixDelay = v.getProperty ("mixDelay", true);
    s.mixPeak = v.getProperty ("mixPeak", true);
    s.mixRms = v.getProperty ("mixRms", true) || ! s.mixPeak;
    s.trackSize = jlimit (0, 2, (int) v["size"]);
    // up to 0.35.1 it was one of two
    s.seconds = v.getProperty ("time", v["seconds"]);
    s.samples = v["samples"];
    s.bars = v.getProperty ("bars", ! s.seconds) || (! s.seconds && ! s.samples);
    if (auto* h = v["heights"].getDynamicObject())
        for (auto& p : h->getProperties())
            s.trackHeights[p.name.toString()] = jlimit (40, 700, (int) p.value);
    s.closedFolders = list (v["closed"]);
    s.hiddenTracks = list (v["hidden"]);
    return s;
}

//==============================================================================
std::unique_ptr<Session> Session::open (Settings s, PropertiesFile& props, String& error, std::function<void (const String&)> onStep)
{
    const auto step = [&] (const char* what) { if (onStep) onStep (what); };
    std::unique_ptr<Server> server;
    std::unique_ptr<InterProcessLock> folderLock;
    String hostKey, invite;
    Time lastEdit;
    if (s.hostFolder == File())
        invite = nd::inviteFor (s.address);

    if (s.hostFolder != File())
    {
        step ("Reading the project");
        folderLock = lockFolder (s.hostFolder);
        if (folderLock == nullptr)
        {
            error = "This project is open in another TORCH already";
            return {};
        }
        hostKey = randomChallenge();
        // edits go there one by one
        for (auto& f : s.hostFolder.getChildFile ("Data").findChildFiles (File::findFiles, false, "*.journal"))
            lastEdit = jmax (lastEdit, f.getLastModificationTime());
        for (int port : { s.address.port, 0 })      // the usual port, or any free one
        {
            server = std::make_unique<Server> (Server::Options { s.hostFolder, s.address.password, port, {}, hostKey, s.project,
                                                                          (double) jmax (1, props.getIntValue ("autosave", usualAutosave)), true });
            const auto r = server->start();
            if (r.wasOk())
                break;
            error = r.getErrorMessage();
            server.reset();
        }
        if (server == nullptr)
            return {};
        s.address.host = "127.0.0.1";
        s.address.port = server->getPort();
    }

    std::unique_ptr<Session> session (new Session (s, props));
    const auto folder = server != nullptr ? server->folder() : std::make_shared<ProjectFolder>();
    if (server != nullptr)
        RecentProject::add (props, { server->file().getFileNameWithoutExtension(), server->file(), {} });
    session->folderLock = std::move (folderLock);
    session->inviteText = invite;
    session->server = std::move (server);
    session->shared = std::make_unique<Client> (s.address, s.userName, folder, hostKey);
    if (session->server != nullptr)
    {
        // it goes away when the project is closed
        const auto mark = session->openMark();
        if (mark.existsAsFile())
            session->wasCutOff = lastEdit;
        mark.replaceWithText ("This project is open, or TORCH did not come to its end the last time.\n");
    }

    auto* raw = session.get();
    session->plugins = std::make_unique<PluginLibrary> (props.getFile().getSiblingFile ("Torch plugins.xml"));
    session->plugins->addChangeListener (raw);
    session->unpacked = std::make_unique<lossless::Unpacked> (File(), [raw] { raw->sync(); raw->sendChangeMessage(); });
    session->warper = std::make_unique<warp::Warper> (File(), [raw] (const String& n) { return raw->soundFile (n); }, [raw] { raw->sync(); raw->sendChangeMessage(); });
    session->audio = std::make_unique<EngineBridge> ([raw] (const String& n) { return raw->soundFile (n); }, true, session->plugins.get());
    session->talk = std::make_unique<VoiceChat> (s.address, s.userName);
    session->address = s.address;
    if (session->server != nullptr)
        session->nearby = std::make_unique<NearbyHost> (session->server->file().getFileNameWithoutExtension(), s.userName, session->server->getPort());
    session->inputShare = std::make_unique<InputShare> (s.address, s.userName);
    session->audio->setInputListener ([share = session->inputShare.get(), peaks = session->inputPeaks] (auto* in, int channels, int n, double rate)
    {
        share->take (in, channels, n, rate);
        if (peaks->on)
            for (int c = 0; c < jmin (channels, (int) peaks->channels.size()); ++c)
                if (in[c] != nullptr)
                {
                    const auto r = FloatVectorOperations::findMinAndMax (in[c], n);
                    auto& top = peaks->channels[(size_t) c];
                    top = jmax (top.load(), -r.getStart(), r.getEnd());
                }
    });
    if (session->server != nullptr && props.getValue ("internet") == "yes" && LinkProgram::isHere())
        session->setInternet (true);

    step ("Starting the sound card");
    if (const auto fresh = DeviceGuard::get().remember (props.getFile().getSiblingFile (props.getFile().getFileNameWithoutExtension() + " devices.json")); ! fresh.empty())
    {
        StringArray names;
        for (auto& d : fresh)
            names.addIfNotAlreadyThere (d.name.isNotEmpty() ? d.name : d.type);
        session->showMessage ("THE LAST TIME TORCH DID NOT GET PAST THE DRIVER OF " + names.joinIntoString (", ").toUpperCase() + ", SO IT IS LEFT OUT NOW. SETTINGS > AUDIO DEVICES > RETRY", 15000);
    }
    if (auto xml = props.getXmlValue ("dawDevice"))
        session->audio->devices().initialise (256, 2, xml.get(), true);

    session->shared->onNote       = [raw] (auto& n) { raw->noteArrived (n); };
    session->shared->onDocument   = [raw] (auto& ids) { raw->documentChanged (ids); };
    session->shared->onFile       = [raw] (auto&) { raw->wavesReady = false; raw->sync(); raw->sendChangeMessage(); };
    session->shared->onChat       = [raw] (auto& m, bool isNew) { raw->chatCame (m, isNew); };
    session->shared->onPeople     = [raw] { raw->peopleChanged(); };
    session->shared->onState      = [raw] { raw->stateChanged(); };
    session->shared->onEdits      = [raw] (auto& before, auto& t) { raw->editsCame (before, t); };
    session->shared->onTransport  = [raw] { raw->transportCame(); raw->updateEngineTransport(); raw->sendChangeMessage(); };
    session->shared->onOverruled  = [raw] { raw->showMessage ("HOST CHANGED THIS AT THE SAME TIME. YOUR EDIT WAS CANCELLED"); };
    session->shared->onView       = [raw] { raw->viewCame(); };
    session->shared->onPlace      = [raw] { raw->placeCame(); };
    session->shared->onModes      = [raw] { raw->modesCame(); };
    session->shared->onLive       = [raw] (int from, auto& key, auto& data) { raw->liveCame (from, key, data); };
    session->shared->onTrackLost  = [raw] (auto& track, auto& by) { raw->trackLost (track, by); };
    session->shared->onProject    = [raw] { raw->projectCame(); };
    session->audio->onRecorded    = [raw] (auto r) { raw->recorded (std::move (r)); };
    session->controlMap = ControlMap::fromVar (JSON::parse (props.getValue ("controls")));
    session->audio->onMidi        = [raw] (auto& m) { raw->midiCame (m); };
    session->audio->onPlayed      = [raw] (auto& all) { raw->played (all); };
    session->audio->onLinkTempo   = [raw] (double bpm) { raw->setBpm (bpm); };
    session->audio->onAraPosition = [raw] (double beat) { raw->locate (beat); };
    session->audio->onLinkPlay    = [raw] (bool p) { if (p != raw->isPlaying()) { if (p) raw->play(); else raw->stop(); } };

    session->audio->setClickSettings (ClickSettings::fromVar (JSON::parse (props.getValue ("click"))));
    session->readRecordModes();
    session->readLiveSettings();
    if (const auto v = JSON::parse (props.getValue ("view")); v.hasProperty ("mixPhase"))
        session->view = ViewState::fromVar (v);
    if (folder->isOpen())
        session->folderChanged();
    session->grid = props.getDoubleValue ("grid", 1.0);
    session->modes.returns = session->preference ("onStop") == "return";
    session->modes.pointer = session->preference ("pointer") == "on";
    session->modes.scroll = session->preference ("scroll").isEmpty() ? 1 : jlimit (0, 2, session->preference ("scroll").getIntValue());
    for (auto [key, pencil] : { std::pair ("pencil", &session->lastPencil), std::pair ("lanePencil", &session->lanePencil) })
        if (const auto shape = session->preference (key).getIntValue(); shape > 0 && shape <= (int) Pencil::triangle)
            *pencil = (Pencil) shape;
    session->startShow();
    session->startAssistant (props.getFile().getParentDirectory());
    session->audio->onOpening = [raw] (auto& name, int done, int all)
    {
        if (raw->onBusy && (all > 1 || ! raw->loaded))
            raw->onBusy (done < all ? "Opening plugins: " + name : String(), (double) done / all);
    };
    step ("Looking for plugins");
    session->plugins->scan();
    session->startTimerHz (60);
    if (session->preference ("voiceAgain").isNotEmpty())
    {
        // the host has changed in the middle of a talk
        session->setPreference ("voiceAgain", {});
        session->talkAgain = true;
    }
    return session;
}

Session::Session (Settings, PropertiesFile& p) : settings (p)
{
    formats.registerBasicFormats();
}

std::unique_ptr<InterProcessLock> Session::lockFolder (const File& folder)
{
    auto l = std::make_unique<InterProcessLock> ("Torch" + String::toHexString (folder.getFullPathName().toLowerCase().hashCode64()));
    return l->enter (0) ? std::move (l) : nullptr;
}

void Session::folderChanged()
{
    unpacked->setFolder (folder().cache().getChildFile ("Unpacked"));
    warper->setFolder (folder().cache().getChildFile ("Warped"));
    audio->setRecordingFolder (folder().recordings());
    wavesReady = false;
    waves.setFolder (folder().isOpen() ? folder().cache().getChildFile ("Waves") : File());
    readers.clear();
    strokes.clear();

    setupRead = false;

    // how this project looked here the last time
    if (const auto v = JSON::parse (viewFile()); v.hasProperty ("mixPhase"))
        view = ViewState::fromVar (v);
    if (helper != nullptr)
        helper->setFile (folder().isOpen() ? assistantFile (folder().root()) : File());
}

void Session::keepView()
{
    if (folder().isOpen() && std::exchange (viewWasChanged, false))
        viewFile().replaceWithText (JSON::toString (view.toVar(), true));
}

void Session::projectCame()
{
    if (server != nullptr)
        return;

    keepCopy (true);                    // of the project that was open until now
    keepView();
    keepSetup();
    copyFile = File();
    toldMissing = -1;
    lookedAt = -1;
    lookedFor.clear();
    const auto title = File::createLegalFileName (projectTitle()).trim();
    auto place = projectsFolder (settings);
    if (! place.createDirectory())
        place = usualProjectsFolder();              // a drive that is not there today

    // the copy may be from the time when another folder was chosen
    std::vector<File> places { place, usualProjectsFolder() };
    for (auto& r : RecentProject::load (settings))
        places.push_back (r.file.getParentDirectory().getParentDirectory());
    for (auto& p : places)
        if (const auto root = p.getChildFile (title.isNotEmpty() ? title : String ("Song")); ProjectFolder::idOf (ProjectFolder::projectFileIn (root)) == shared->projectId())
        {
            place = p;
            break;
        }
    // it may have another name here: the folder was renamed, or this was the host until now
    std::vector<File> known;
    for (auto& r : RecentProject::load (settings))
        if (r.file.existsAsFile() && ProjectFolder::idOf (r.file) == shared->projectId())
            known.push_back (r.file.getParentDirectory());
    for (int n = 1 - (int) known.size(); n < 1000 && copyFile == File(); ++n)
    {
        // the folder this project had last time, or a new one
        const auto root = n < 1 ? known[(size_t) (n + (int) known.size() - 1)]
                                : place.getChildFile ((title.isNotEmpty() ? title : String ("Song")) + (n > 1 ? " " + String (n) : String()));
        const auto file = ProjectFolder::projectFileIn (root);
        if (root.exists() && ProjectFolder::idOf (file) != shared->projectId())
            continue;
        auto l = lockFolder (root);
        if (l == nullptr)
            continue;
        folderLock = std::move (l);
        copyFile = file != File() ? file : root.getChildFile (root.getFileName() + ProjectFolder::extension);
        folder().open (root);
        if (file.existsAsFile())
        {
            // it may hold edits of its own, from when it was open without the host
            // but not when it was the host's own until a moment ago
            const bool handedOver = preference ("handedOver") == shared->projectId(), own = JSON::parse (file)["uids"].size() > 0 && ! handedOver;
            if (! handedOver)
                ownVersion::keep (file, own);
            setPreference ("handedOver", {});
            ProjectFolder::keepOld (file);
            ProjectFolder::backUp (file);
            // edits that Torch had no time to write into it before it was cut off do not belong to what comes now
            for (auto& f : folder().data().findChildFiles (File::findFiles, false, "*.journal"))
                if (f.getSize() == 0 || ! f.moveFileTo (folder().backups().getNonexistentChildFile (f.getFileNameWithoutExtension(), ".journal")))
                    f.deleteFile();
            if (own)
                showMessage ("WHAT YOU CHANGED IN YOUR COPY ALONE IS KEPT: PROJECT > IMPORT DATA FROM YOUR PROJECT VERSION", 12000);
        }
        folderChanged();
        copiedAt = -1;
        lastCopy = 0;
        RecentProject::add (settings, { projectTitle(), copyFile, inviteText });
    }
}

//==============================================================================
File Session::historyFile() const
{
    return shared->folder().data().getChildFile ("undo " + String::toHexString (shared->userName().hashCode64()) + ".json");
}

/** As soon as the project is there. */
void Session::readHistory()
{
    if (shared->getState() != Client::State::online || ! folder().isOpen() || historyOf == shared->projectId())
        return;
    historyOf = shared->projectId();
    const auto v = JSON::parse (historyFile());
    if (v["project"].toString() == historyOf && ! shared->canUndo())
        shared->setUndoHistory (History::fromVar (v["steps"]));
    historyKept = shared->undoHistory().version();
    sendChangeMessage();
}

void Session::keepHistory()
{
    if (shared == nullptr || historyOf.isEmpty() || historyOf != shared->projectId() || ! folder().isOpen()
        || std::exchange (historyKept, shared->undoHistory().version()) == shared->undoHistory().version())
        return;
    historyFile().replaceWithText (JSON::toString (message ("undo", { { "project", historyOf }, { "steps", shared->undoHistory().toVar() } }), true));
}

void Session::setAutosaveMinutes (int minutes)
{
    setPreference ("autosave", String (jlimit (1, 60, minutes)));
    if (server != nullptr)
        server->setBackupMinutes (autosaveMinutes());
}

std::vector<std::pair<Time, File>> Session::autosaves() const
{
    std::vector<std::pair<Time, File>> out;
    if (server == nullptr)
        return out;
    const auto stem = server->file().getFileNameWithoutExtension() + " ";
    for (auto& f : shared->folder().backups().findChildFiles (File::findFiles, false, stem + "????-??-?? ??.??.??" + ProjectFolder::extension))
    {
        const auto t = f.getFileNameWithoutExtension().substring (stem.length());
        out.push_back ({ Time (t.substring (0, 4).getIntValue(), t.substring (5, 7).getIntValue() - 1, t.substring (8, 10).getIntValue(),
                               t.substring (11, 13).getIntValue(), t.substring (14, 16).getIntValue(), t.substring (17, 19).getIntValue()), f });
    }
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    return out;
}

void Session::goBackTo (Time time, const File& autosave)
{
    if (mayNot())
        return;
    Document then;
    if (! Document::fromVar (JSON::parse (autosave)["entities"], then))
        return showMessage ("THIS AUTOSAVE CANNOT BE READ");
    auto changes = doc().changesTo (then);
    if (changes.empty())
        return showMessage ("NOTHING HAS CHANGED SINCE THEN");
    perform (std::move (changes));
    showMessage ("BACK TO " + autosaveName (time) + ". UNDO BRINGS EVERYTHING BACK", 8000);
}

/** Today only the time. */
String Session::autosaveName (Time t)
{
    const auto now = Time::getCurrentTime();
    return t.formatted (t.getYear() == now.getYear() && t.getDayOfYear() == now.getDayOfYear() ? "%H:%M" : "%d.%m.%Y %H:%M");
}

std::shared_ptr<StoredProject> Session::ownVersion() const
{
    const auto project = server != nullptr ? server->file() : copyFile;
    const auto file = project == File() ? File() : ownVersion::fileFor (project);
    if (! file.existsAsFile())
        return {};
    if (own.project == nullptr || own.project->file != file || own.changed != file.getLastModificationTime())
    {
        own = { std::make_shared<StoredProject>(), file.getLastModificationTime() };
        if (StoredProject::read (file, *own.project).failed())
            own.project->doc = {};
        own.project->file = file;
    }
    return own.project;
}

bool Session::hasOwnVersion() const
{
    const auto v = ownVersion();
    if (v == nullptr || v->doc.tracks().empty())
        return false;
    if (own.comparedAt != shared->sequence())
    {
        own.comparedAt = shared->sequence();
        own.differs = ! v->doc.changesTo (doc()).empty();
    }
    return own.differs;
}

void Session::keepCopy (bool now)
{
    if (copyFile == File() || shared->getState() == Client::State::connecting)
        return;
    if (const int missing = (int) missingAudio().size(); std::exchange (toldMissing, missing) != missing)
        RecentProject::setMissing (settings, copyFile, missing);
    if (shared->sequence() == copiedAt)
        return;
    copiedAt = shared->sequence();
    auto write = [file = copyFile, d = doc(), id = shared->projectId(), seq = copiedAt]
    {
        ProjectFolder::write (file, d, id, message ("project", { { "version", protocolVersion }, { "seq", seq } }));
    };
    if (now)    write();
    else        importers.addJob (write);
}

void Session::saveCopy (const File& target)
{
    showMessage ("SAVING A COPY...", 1.0e9);
    importers.addJob ([this, target, d = doc(), weak = WeakReference<Session> (this)]
    {
        const auto result = folder().saveCopy (d, target);      // the jobs end before the folder does
        MessageManager::callAsync ([result, target, weak]
        {
            if (auto* s = weak.get())
                s->showMessage (result.wasOk() ? "SAVED IN " + target.getFullPathName() : result.getErrorMessage().toUpperCase(), 8000);
        });
    });
}

Session::~Session()
{
    stopTimer();
    rendering.reset();
    outside.reset();
    helper.reset();
    ears.reset();
    importers.removeAllJobs (true, 60000);
    keepCopy (true);
    keepView();
    keepSetup();
    keepHistory();
    if (server != nullptr)
        openMark().deleteFile();
    freezer.reset();
    warper->stop();
    unpacked->stop();
    saveDevices();
    internet.reset();
    inputShare->stop();
    talk.reset();
    piano.reset();
    audio.reset();
    plugins.reset();
    shared.reset();
    server.reset();
}

void Session::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == plugins.get() && ! plugins->isScanning())
    {
        fetchFrozen();              // something that was missing may be here now
        sync();
    }
    sendChangeMessage();
}

String Session::makeInvite() const
{
    auto addresses = ownAddresses();
    if (addresses.isEmpty())
        addresses.add ("127.0.0.1");
    ServerAddress a { addresses[0], settings.getValue ("hostPassword"), server != nullptr ? server->getPort() : defaultPort };
    addresses.remove (0);
    if (internet != nullptr && internet->getId().isNotEmpty())
        addresses.add (internet->getId());
    a.more = addresses;
    a.computer = thisComputer();
    return nd::inviteFor (a);
}

void Session::answerVisitor (int id, bool letIn)
{
    if (server != nullptr)
        server->answerVisitor (id, letIn);
    visitors.erase (std::remove_if (visitors.begin(), visitors.end(), [&] (auto& v) { return v.id == id; }), visitors.end());
    sendChangeMessage();
}

//==============================================================================
bool Session::hasAudioDevice() const        { return audio->devices().getCurrentAudioDevice() != nullptr; }

bool Session::isPlaying() const             { return follows() ? shared->transport().playing : localPlaying; }

double Session::getBeat() const
{
    if (! isPlaying())
        return follows() ? shared->transport().beat : localBeat;

    // Link nudges the engine, so then the engine knows best
    if ((audio->isLinkOn() || isExternalLocked()) && audio->isPlaying() && hasAudioDevice())
        return audio->getBeat();

    return follows() ? shared->sharedBeat (late())
                     : beatAfter (knownTempo, localBeat, (monotonicMs() - localSince) / 1000 * (slow ? 0.5 : 1.0), loop());
}

double Session::late() const
{
    const auto& t = shared->transport();
    return lateSince == std::pair (t.at, t.beat) ? lateBy : 0.0;
}

void Session::play()
{
    if (counting.on)
        return cancelCounting();
    if (std::exchange (recordReady, false))
    {
        toggleRecord();
        if (isRecIn() || counting.on || recordLater || isPlaying())
            return;
        sendChangeMessage();                // it could not, and has said why. Then it only plays
    }
    playUntil.reset();
    followPointer();
    const auto from = std::exchange (pointerAt, std::nullopt).value_or (getBeat());
    if (const auto chosen = selectedBeats(); playsSelection() && ! recordWanted && ! loop().isActive() && ! chosen.isEmpty())
    {
        playFrom (chosen.getStart());
        playUntil = chosen.getEnd();
        return;
    }
    // takes in a loop begin where it begins
    const bool fromStart = loop().isActive() && (recordWanted || (wantsQuickPunch() && readyToRecord()));
    playFrom (fromStart ? loop().from : loop().contain (from));
}

void Session::setPointer (bool on)
{
    if (mayNot())
        return;
    auto now = modes;
    now.pointer = on;
    changeModes (now);
    showMessage (on ? "WHILE IT PLAYS, A CLICK ONLY MOVES THE POINTER. THE NEXT START BEGINS THERE" : "WHILE IT PLAYS, A CLICK GOES THERE AT ONCE", 3000);
    sendChangeMessage();
}

void Session::clickAt (double beat)
{
    if (! hasPointer() || ! isPlaying())
        return locate (beat);
    pointerAt = jmax (0.0, beat);
    sendChangeMessage();
}

/** What was put off until it stops. */
void Session::followPointer()
{
    if (loopLater && ! isPlaying() && ! recordWanted)
        setLoop (*std::exchange (loopLater, std::nullopt));
}

void Session::selectTime (double beat1, double beat2)
{
    range = {};
    const auto a = jmin (beat1, beat2), b = jmax (beat1, beat2);
    if (b - a >= 1.0e-6)
    {
        selectedClip.clear();
        selectedClips.clear();
        selectedTracks.clear();
        for (auto& s : shownTracks())
        {
            const auto lane = routing::playsNotes (*s.track) ? s.track->id : s.track->str ("kind") != "audio" || doc().activePlaylist (s.track->id) == nullptr ? String() : doc().activePlaylist (s.track->id)->id;
            if (lane.isEmpty() || pads::isPad (doc(), s.track->id))
                continue;
            if (range.lanes.empty())
                selectedTrack = s.track->id;
            range.lanes.push_back (lane);
            selectedTracks.insert (s.track->id);
        }
        range.seconds = { edits::beatsToSeconds (doc(), a), edits::beatsToSeconds (doc(), b) };
    }
    sendChangeMessage();
}

void Session::playFrom (double beat)
{
    if (mayNot())
        return;
    playedFrom = beat;
    returnTo.reset();
    if (follows())
        shared->setTransport (true, beat, loop());
    else
    {
        localBeat = beat;
        localSince = monotonicMs();
        localPlaying = true;
        updateEngineTransport();
    }
    sendChangeMessage();
}

void Session::stop()
{
    if (std::exchange (recordReady, false))
        sendChangeMessage();
    if (! modes.returns || ! isPlaying() || counting.on)
        return stopAt (getBeat());
    if (recordWanted || audio->isRecording())
    {
        returnTo = playedFrom;          // what is being recorded ends where the line is now
        return stopAt (getBeat());
    }
    stopAt (playedFrom);
}

/** The line has reached the end of the selection, or may go back now after a recording. */
void Session::followSelectionEnd()
{
    followPointer();
    if (! isPlaying())
        playUntil.reset();
    else if (playUntil && getBeat() >= *playUntil)
    {
        const auto end = *std::exchange (playUntil, std::nullopt);
        stopAt (modes.returns ? playedFrom : end);
    }
    if (returnTo && ! isPlaying() && ! recordWanted && ! audio->isRecording())
        locate (*std::exchange (returnTo, std::nullopt));
}

juce::Range<double> Session::selectedBeats() const
{
    const auto& d = doc();
    if (! range.isEmpty())
        return { edits::secondsToBeats (d, range.seconds.start), edits::secondsToBeats (d, range.seconds.end) };
    double from = 1.0e12, to = -1;
    for (auto& id : selectedClips)
        if (auto* c = d.find (id))
        {
            from = jmin (from, c->num ("start"));
            to = jmax (to, edits::secondsToBeats (d, edits::spanOf (d, *c).end));
        }
    return to > from ? juce::Range<double> (from, to) : juce::Range<double>();
}

void Session::setReturning (bool on)
{
    if (mayNot())
        return;
    auto now = modes;
    now.returns = on;
    changeModes (now);
    showMessage (on ? "WHEN IT STOPS, THE LINE GOES BACK TO WHERE PLAYING BEGAN" : "WHEN IT STOPS, THE LINE STAYS THERE", 2500);
    sendChangeMessage();
}

void Session::setScrolling (int how)
{
    if (mayNot())
        return;
    auto now = modes;
    now.scroll = how;
    changeModes (now);
    showMessage (how == 0 ? "THE VIEW STAYS WHILE IT PLAYS" : how == 1 ? "THE VIEW TURNS THE PAGE WHILE IT PLAYS" : "THE LINE STAYS IN ITS PLACE, THE SONG MOVES", 2500);
    sendChangeMessage();
}

void Session::setPlaysSelection (bool on)
{
    setPreference ("playSelection", on ? "on" : "");
    if (! on)
        playUntil.reset();
    showMessage (on ? "ONLY THE SELECTION IS PLAYED" : "IT PLAYS ON PAST THE SELECTION", 2500);
    sendChangeMessage();
}

void Session::playHalfSpeed()
{
    if (isPlaying())
        return stop();
    if (mayNot())
        return;
    if (audio->isLinkOn() || external)
        return showMessage ("HALF SPEED WORKS WITHOUT LINK AND MIDI SYNC");
    if (together && ! shared->getOthers().empty())
        return showMessage ("HALF SPEED IS ONLY FOR ONE. SWITCH TO SOLO VIEW FIRST");
    const auto beat = loop().contain (getBeat());
    slow = true;
    audio->setHalfSpeed (true);
    playFrom (beat);
    showMessage ("HALF SPEED", 2500);
}

void Session::stopAt (double beat)
{
    if (! isPlaying())
        audio->endNotes();                  // STOP also ends a note that hangs, for an observer too
    if (mayNot())
        return;
    if (counting.on)
        return cancelCounting();
    if (slow)
    {
        localPlaying = false;
        localBeat = beat;
        updateEngineTransport();
        slow = false;
        audio->setHalfSpeed (false);
    }
    if (together)
        shared->setTransport (false, beat, loop());
    else
    {
        localBeat = beat;
        localPlaying = false;
        updateEngineTransport();
    }
    sendChangeMessage();
}

void Session::locate (double beat)
{
    if (recordWanted || mayNot())
        return;
    beat = jmax (0.0, isPlaying() ? loop().contain (beat) : beat);
    playedFrom = beat;
    playUntil.reset();
    pointerAt.reset();
    if (follows())
    {
        shared->setTransport (isPlaying(), beat, loop());
    }
    else
    {
        localBeat = beat;
        localSince = monotonicMs();
        if (audio->isRecording())
            audio->stop();              // what was punched in is kept, and it goes on from the new place in a moment
        else if (audio->isPlaying())
            audio->setBeat (beat);
    }
    sendChangeMessage();
}

void Session::setLoop (Loop l)
{
    if (recordWanted)
        return showMessage ("THE LOOP CANNOT BE CHANGED WHILE RECORDING");
    l.from = jmax (0.0, l.from);
    if (mayNot())
        return;
    if (hasPointer() && isPlaying())
    {
        if (l == loop())
            loopLater.reset();
        else
        {
            loopLater = l;
            showMessage ("THE LOOP CHANGES AFTER THE STOP", 2000);
        }
        return sendChangeMessage();
    }
    if (l == loop())
        return;
    const auto beat = isPlaying() ? l.contain (getBeat()) : getBeat();
    if (together)
        shared->setLoop (beat, l);
    if (! follows())
    {
        localBeat = beat;
        localSince = monotonicMs();
        if (! together)
            localLoop = l;
    }
    sendChangeMessage();
}

void Session::toggleLoop()
{
    auto l = shownLoop();
    l.on = ! l.on;
    if (l.on)
    {
        const auto take = [&] (edits::Span s) { l.from = edits::secondsToBeats (doc(), s.start); l.to = edits::secondsToBeats (doc(), s.end); };
        if (! range.isEmpty())                          take (range.seconds);
        else if (! l.hasRange() && ! selectedClips.empty())     take (edits::extentOf (doc(), selectedClips));
        if (! l.hasRange())
        {
            const auto bar = edits::barLength (doc());
            l.from = std::floor (getBeat() / bar + 1.0e-6) * bar;
            l.to = l.from + 4 * bar;
        }
    }
    setLoop (l);
}

void Session::followTransport (bool on)
{
    if (on == together)
        return;
    if (counting.on)
        cancelCounting();
    if (slow)
        stop();
    if (! on)
    {
        localBeat = getBeat();
        localLoop = loop();
        localPlaying = false;
    }
    together = on;
    updateEngineTransport();
    sendChangeMessage();
}

bool Session::canPullTempo()
{
    if (tempoSource().isNotEmpty())
        return canChangeTempo();
    showMessage ("THE TEMPO FOLLOWS ITS CURVE. PRESS CLICK TO CHANGE IT");
    return false;
}

String Session::tempoSource() const
{
    const auto beat = getBeat() + 1.0e-6;
    const auto points = doc().tempoPoints();
    const Entity* mark = nullptr;
    for (auto* m : doc().tempoMarkers())
        if (m->num ("start") <= beat)
            mark = m;
    if (mark != nullptr && std::none_of (points.begin(), points.end(), [&] (auto* p) { return p->num ("start") > mark->num ("start") && p->num ("start") <= beat; }))
        return mark->id;
    if (points.size() > 1 || mark != nullptr)
        return {};
    return points.empty() ? String (Document::projectId) : points.front()->id;
}

void Session::setBpm (double bpm)
{
    const auto source = tempoSource();
    if (source.isEmpty())
        return showMessage ("THE TEMPO FOLLOWS ITS CURVE. PRESS CLICK TO CHANGE IT");
    if (std::abs (bpm - doc().tempo().bpmAt (getBeat())) < 0.0005 || ! canChangeTempo())
        return;
    perform ({ Change::set (source, { { "bpm", bpm } }) }, "bpm");
}

bool Session::canChangeTempo()
{
    const auto& others = shared->getOthers();
    if (! recordWanted && ! audio->isRecording() && std::none_of (others.begin(), others.end(), [] (auto& o) { return ! o.recording.isEmpty(); }))
        return true;
    showMessage ("THE TEMPO CANNOT BE CHANGED WHILE SOMEBODY IS RECORDING");
    return false;
}

void Session::keepingPlace (const std::function<void()>& change)
{
    if (! follows() || ! isPlaying())
        return change();
    const auto before = doc().tempo();
    const auto beat = getBeat();
    change();
    if (! (doc().tempo() == before) && isPlaying())
        shared->setLoop (beat, loop());
}

bool Session::onlyFadersMoved (const std::set<String>& ids)
{
    bool only = ! ids.empty();
    for (auto& id : ids)
    {
        auto* t = doc().find (id);
        if (t == nullptr || t->type != "track")
        {
            only = false;
            knownTracks.erase (id);
            continue;
        }
        auto now = *t;
        for (auto* key : { "volume", "pan" })
            now.props.erase (key);
        auto& before = knownTracks[id];
        only = only && before == now;
        before = std::move (now);
    }
    return only;
}

void Session::documentChanged (const std::set<String>& ids)
{
    if (onlyFadersMoved (ids))
    {
        handsMoved = true;
        if (rendering == nullptr)
            audio->turnFaders (doc(), ids);
        return ChangeBroadcaster::sendChangeMessage();
    }
    knowsMovements = wavesReady = false;
    handsMoved = true;
    if (! (doc().tempo() == knownTempo))
    {
        // the time since play was pressed ran at the old tempo
        if (localPlaying)
        {
            localBeat = beatAfter (knownTempo, localBeat, (monotonicMs() - localSince) / 1000, localLoop);
            localSince = monotonicMs();
        }
        knownTempo = doc().tempo();
        lastCheck = 0;
    }
    if (std::erase_if (solo, [this] (auto& t) { return doc().find (t) == nullptr; }) > 0 && rendering == nullptr)
        audio->setSolo (solo);          // a solo that nobody sees would silence everything
    fetchFrozen();
    sync();
    sendChangeMessage();
}

void Session::setLink (bool on)
{
    if (on && external)
        return showMessage ("ONLY ONE CAN LEAD. SWITCH EXT > MIDI OFF FIRST", 7000);
    audio->setLink (on);
    sendChangeMessage();
}

/** From the ticks in MIDI DEVICES. */
void Session::lookWhoLeads()
{
    String tempo, start;
    for (auto& [id, r] : midiIn)
    {
        if (r.sync)     tempo = id;
        if (r.start)    start = id;
    }
    if (tempo.isNotEmpty() || start.isNotEmpty())
        anyMidi = false;
    else if (anyMidi)
        tempo = start = byAnyMidi;
    if (tempo.isEmpty() && start.isEmpty() && osc != nullptr && osc->isOn())
        for (auto& r : osc->rows())
            if (r.in && r.kind == OscRow::clock)
                tempo = start = byOsc;
    if (tempo == leadsTempo && start == leadsStart)
        return;
    leadsTempo = tempo;
    leadsStart = start;
    external = tempo.isNotEmpty() || start.isNotEmpty();
    if (external && audio->isLinkOn())
        audio->setLink (false);         // only one can lead
    lead = starter = {};
    leadStarts = -1;
    leadTempo = leadTempoSince = 0;
    audio->setSpeed (leadSpeed = 0);
    sendChangeMessage();
}

/** The button: the same as SYNC and START/STOP at the input that had them last, or at any. */
void Session::setMidiSync (bool on)
{
    if (on == isMidiSync())
        return;
    if (on && externalTakenBy().isNotEmpty())
        return showMessage (externalTakenBy().toUpperCase() + " HAS EXTERNAL SYNC ON", 5000);
    if (! on)
    {
        // what was ticked comes back with the next click
        DynamicObject::Ptr was = new DynamicObject();
        auto rules = midiIn;
        for (auto& [id, r] : rules)
            if (r.sync || r.start)
            {
                was->setProperty (id, String (r.sync ? "s" : "") + (r.start ? "t" : ""));
                r.sync = r.start = false;
                setMidiRules (false, id, r);
            }
        setPreference ("midiSyncWas", JSON::toString (var (was.get()), true));
        anyMidi = false;
    }
    else
    {
        bool found = false;
        const auto was = JSON::parse (preference ("midiSyncWas"));
        const auto here = audio->getMidiDevices (false);
        for (auto& d : here)
            if (const auto what = was[Identifier (d.id.isEmpty() ? "-" : d.id)].toString(); what.isNotEmpty())
            {
                auto r = midiRules (false, d.id);
                r.sync = r.sync || what.contains ("s");
                r.start = r.start || what.contains ("t");
                setMidiRules (false, d.id, r);
                found = true;
            }
        if (! found)
        {
            anyMidi = true;
            showMessage ("TORCH FOLLOWS MIDI CLOCK OR TIMECODE FROM ANY MIDI INPUT", 5000);
        }
    }
    audio->setMidiRules (midiIn, midiOut, anyMidi);
    lookWhoLeads();
    sendChangeMessage();
}

String Session::externalText() const
{
    using Kind = ExternalClock::State::Kind;
    if (lead.kind == Kind::timecode)                return "MTC";
    if (leadsTempo.isEmpty())                       return "START/STOP";
    return lead.bpm > 0 ? String (ExternalClock::tidy (lead.bpm), 1) + " BPM" : String ("... BPM");
}

String Session::externalTakenBy() const
{
    if (follows())
        for (auto& o : shared->getOthers())
            if (o.beat < 0 && (! external || o.id < shared->myId()) && healthOf (o.id).leads)
                return o.name;
    return {};
}

double Session::leadBeat() const
{
    return lead.kind == ExternalClock::State::Kind::timecode ? doc().tempo().beatAt (lead.at) : lead.at;
}

void Session::followExternal()
{
    if (! external || rendering != nullptr)
        return;
    if (externalTakenBy().isNotEmpty())
    {
        if (isExternalHeard())
        {
            lead = starter = {};
            audio->setSpeed (leadSpeed = 0);
            sendChangeMessage();
        }
        return;
    }
    const auto now = monotonicMs();
    const auto before = lead, startedBefore = starter;
    const bool byNet = leadsTempo == byOsc;
    const auto program = byNet ? osc->leader (now, leadHasPlace) : ExternalClock::State();
    const bool whole = isExternalWhole();
    starter = whole || leadsStart.isEmpty() ? ExternalClock::State() : byNet ? program : audio->externalStarter().at (now);
    lead = leadsTempo.isEmpty() ? ExternalClock::State() : byNet ? program : audio->externalClock().at (now);
    if (whole && lead.running)          // what is heard here belongs to what is heard there
        lead.at += (audio->soundDelay() - (byNet ? 0.0 : midiRules (false, leadsTempo).offset / 1000)) * (lead.kind == ExternalClock::State::Kind::clock ? (lead.bpm > 0 ? lead.bpm : doc().tempo().bpmAt (lead.at)) / 60 : 1.0);
    if (before.kind != lead.kind || before.running != lead.running || std::abs (before.bpm - lead.bpm) > 0.04)
        sendChangeMessage();
    if (starter.starts != startedBefore.starts || starter.running != startedBefore.running)
    {
        // it only starts and stops: from where the line stands
        if (starter.running && ! startedBefore.running && ! isPlaying())
            play();
        else if (! starter.running && startedBefore.running && isPlaying())
            stop();
    }
    if (lead.kind == ExternalClock::State::Kind::none)
    {
        if (whole && before.running && isPlaying())
            stop();                                 // the cable was pulled out
        return;
    }

    // the tempo, once it has settled
    const auto& others = shared->getOthers();
    const bool recording = recordWanted || audio->isRecording() || std::any_of (others.begin(), others.end(), [] (auto& o) { return ! o.recording.isEmpty(); });
    if (const auto bpm = ExternalClock::tidy (lead.bpm); lead.bpm > 0)
    {
        if (std::abs (bpm - leadTempo) > 0.011 || leadTempoSince == 0)
        {
            leadTempo = bpm;
            leadTempoSince = now;
        }
        else if (now - leadTempoSince > 400 && ! recording && doc().tempoPoints().size() <= 1 && std::abs (bpm - doc().tempo().bpmAt (0)) > 0.015 && bpm >= 20 && bpm <= 400)
            setBpm (bpm);
    }

    if (! whole)
    {
        if (lead.kind == ExternalClock::State::Kind::timecode && std::exchange (leadStarts, lead.starts) != lead.starts && ! isPlaying())
            locate (leadBeat());
        return;
    }
    if (leadStarts != lead.starts || before.running != lead.running)
    {
        leadStarts = lead.starts;
        leadSince = now;
        leadLooks = 0;
        leadError = 0;
        audio->setSpeed (leadSpeed = 0);
        if (lead.running)
        {
            // together everybody starts a moment later, see the server; the rest is corrected once it plays
            const auto& t = doc().tempo();
            if (! recordWanted || ! isPlaying())
                playFrom (loop().contain (t.beatAt (t.secondsAt (leadBeat()) + (together ? 0.3 : 0.0))));
        }
        else
        {
            // in one step: a stop needs a moment to arrive, and locate() would play on until then
            if (isPlaying())
                stopAt (recordWanted ? getBeat() : leadBeat());
            else if (std::abs (leadBeat() - getBeat()) > 0.01)
                locate (leadBeat());
        }
        return;
    }

    // Two clocks never run at exactly the same speed: a little faster or slower, and a jump only for what is far off.
    if (! lead.running || ! audio->isPlaying() || ! hasAudioDevice() || recordWanted || audio->isRecording() || loop().isActive() || now - leadSince < 400)
        return;
    const auto& t = doc().tempo();
    leadError += t.secondsAt (leadBeat()) - t.secondsAt (audio->getBeat());
    if (++leadLooks < 30)
        return;
    const auto error = leadError / leadLooks;
    leadLooks = 0;
    leadError = 0;
    if (std::abs (error) > (leadSpeed == 0 && now - leadSince < 1500 ? 0.012 : 0.08))
    {
        audio->setSpeed (leadSpeed = 0);
        return audio->setBeat (leadBeat());
    }
    const auto* device = audio->devices().getCurrentAudioDevice();
    const auto least = 100.5 / jmax (32, device != nullptr ? const_cast<AudioIODevice*> (device)->getCurrentBufferSizeSamples() : 512);
    if (leadSpeed == 0 ? std::abs (error) > 0.005 : error * leadSpeed <= 0 || std::abs (error) < 0.0015)
        audio->setSpeed (leadSpeed = leadSpeed == 0 ? std::copysign (jmax (0.3, least), error) : 0.0);
}

/** Brings the engine back to the common time by playing a little faster or slower: a jump would play the last hits again, or leave some
    out. Called with each look at it; a single look may be wrong by a few ms. */
void Session::pullIn (double behind)
{
    pullError += behind;
    if (++pullLooks < 30)
        return;
    const auto error = pullError / pullLooks;
    pullError = 0;
    pullLooks = 0;
    if (pullSpeed == 0 ? std::abs (error) < 0.012 : error * pullSpeed <= 0 || std::abs (error) < 0.003)
        return stopPulling();
    // less than one sample for each block does nothing
    const auto* device = audio->devices().getCurrentAudioDevice();
    const auto least = 100.5 / jmax (32, device != nullptr ? const_cast<AudioIODevice*> (device)->getCurrentBufferSizeSamples() : 512);
    audio->setSpeed (pullSpeed = std::copysign (jlimit (jmax (0.3, least), jmax (1.0, least), std::abs (error) * 100 / 6), error));
}

void Session::stopPulling()
{
    pullError = 0;
    pullLooks = 0;
    if (std::exchange (pullSpeed, 0.0) != 0)
        audio->setSpeed (0);
}

/** Brings the engine to where the transport is. */
void Session::updateEngineTransport()
{
    if (rendering != nullptr)
        return;
    if (pullSpeed != 0 && (! isPlaying() || ! audio->isPlaying() || recordWanted || audio->isRecording() || audio->isLinkOn() || isExternalLocked() || engineLoop != loop()))
        stopPulling();
    if (counting.on)
        return followCounting();
    if (! isPlaying())
    {
        if (audio->isPlaying())
        {
            audio->stop();
            endRecording();
        }
        else if (recordWanted && recordingToldAt > 0 && monotonicMs() - recordingToldAt > 1500)
            endRecording();             // whoever said so has changed their mind
        captureRefused = false;
        punches.clear();
        audio->setBeat (getBeat());
        return;
    }

    const auto now = monotonicMs();
    if (slow && ((together && ! shared->getOthers().empty()) || audio->isLinkOn() || external))
        return stop();          // somebody else came: from here on it is common time
    if (follows() && shared->serverNow() < shared->transport().at)
    {
        if (audio->isPlaying())
            audio->stop();
        return;                 // agreed to start in a moment; the timer comes back
    }

    const auto& loop = this->loop();
    // above 0: the engine is behind
    const auto behindBy = [&] { const auto& t = doc().tempo(); return inSeconds (t, loop).distance (t.secondsAt (getBeat()), t.secondsAt (audio->getBeat())); };
    const auto away = [&] { return std::abs (behindBy()); };

    if (! audio->isPlaying())
    {
        audio->setLoop (engineLoop = loop);
        punches.clear();
        // Nobody has to be kept in time with: it begins exactly there, not some ms later
        if (follows() ? shared->getOthers().empty() && ! recordWanted : true)
            if (const auto passed = follows() ? shared->serverNow() - shared->transport().at : now - localSince; passed >= 0 && passed < 60)
            {
                if (follows())
                {
                    lateBy = passed;
                    lateSince = { shared->transport().at, shared->transport().beat };
                }
                else
                    localSince = now;
            }
        const bool atStart = ! loop.isActive() || std::abs (getBeat() - loop.from) < 0.25;
        if (recordWanted)
            beginRecording();
        else if (! (wantsQuickPunch() && ! slow && atStart && readyToRecord() && audio->record (getBeat(), true)))
            audio->play (getBeat());
        engineStarted = lastCheck = now;
        alignedTo = { shared->transport().at, shared->transport().beat };
        return;
    }

    if (engineLoop != loop)
    {
        // somebody else changed it: a recording ends with the loop that it began with
        if (audio->isRecording())
        {
            audio->stop();
            return endRecording();
        }
        audio->setLoop (engineLoop = loop);
        lastCheck = 0;
    }

    const auto beat = getBeat();
    if (recordWanted && loop.isActive() && beat < lastBeat)
        recordedFrom = loop.from;           // the next time round
    lastBeat = beat;

    if (wantsQuickPunch() && ! slow && ! audio->isRecording() && ! captureRefused && readyToRecord() && now - engineStarted > 200)
        captureRefused = ! audio->record (beat, true);

    // A recording runs straight through. If somebody jumps elsewhere, it ends there.
    if (recordWanted || audio->isRecording())
    {
        if (now - engineStarted > 700 && away() > 0.5)
        {
            if (audio->isQuickPunching())       // it starts again from the new place
                audio->stop();
            else
                audio->stopRecording();
            endRecording();
        }
        return;
    }

    // Two sound cards never run at exactly the same speed, and the line to the others is not always the same.
    if (follows() && ! shared->getOthers().empty() && ! audio->isLinkOn() && ! isExternalLocked() && hasAudioDevice() && now - engineStarted > 700)
    {
        if (late() != 0)
            lateBy = 0;                     // somebody listens along: back to the common time
        alignedTo = { shared->transport().at, shared->transport().beat };
        const auto behind = behindBy();
        if (std::abs (behind) < largestPull)
            return pullIn (behind);
        // somebody jumped elsewhere, or this computer stood still for a moment. Not for a single wrong look
        if (++farLooks < 3)
            return;
        farLooks = 0;
        stopPulling();
        return audio->setBeat (getBeat());
    }
    farLooks = 0;
    if (! audio->isLinkOn() && ! isExternalLocked() && hasAudioDevice() && now - engineStarted > 700 && now - lastCheck > driftCheckInterval)
    {
        lastCheck = now;
        const std::pair here (shared->transport().at, shared->transport().beat);
        if (const auto distance = away(); distance > largestDrift)
        {
            // Nobody has to be kept in time with: the clock follows the sound. A jump would be heard.
            const auto& t = doc().tempo();
            auto behind = t.secondsAt (getBeat()) - t.secondsAt (audio->getBeat());
            if (std::abs (behind) - distance > 0.001)       // one of them is already at the beginning of the loop again
                behind = behind > 0 ? -distance : distance;
            if (distance > 1 || (follows() && alignedTo != here))
                audio->setBeat (getBeat());
            else if (follows())
            {
                lateBy = late() + behind * 1000;
                lateSince = here;
            }
            else
                localSince += behind * 1000 * (slow ? 2 : 1);
        }
        alignedTo = here;
    }
}

//==============================================================================
void Session::showLine (const automation::Target& t, bool show)
{
    if (show)   shownLines.insert (t);
    else        shownLines.erase (t);
    sendChangeMessage();
}

bool Session::isAutomated (const automation::Target& t) const
{
    return isLineShown (t) || movements().count (t) != 0;
}

double Session::automatedValue (const automation::Target& t) const
{
    if (const auto h = hands.find (t); h != hands.end())
        return h->second.value;
    // every fader asks many times a second
    const auto line = movements().find (t);
    const auto resting = audio->restingValue (doc(), t);
    return line == movements().end() ? resting : automation::valueAt (line->second, getBeat(), resting);
}

const std::map<automation::Target, automation::Line>& Session::movements() const
{
    if (! knowsMovements)
    {
        knownMovements = automation::allLines (doc());
        knowsMovements = true;
    }
    return knownMovements;
}

bool Session::writes (const automation::Target& t) const      { return automating && isPlaying() && isLineArmed (t) && ! isObserver(); }

void Session::touch (const automation::Target& t, double value)
{
    if (auto h = hands.find (t); h != hands.end())
    {
        h->second.value = value;
        h->second.free = false;
    }
    else
    {
        Hand hand;
        hand.first = automatedValue (t);
        hand.value = value;
        hand.writing = writes (t);
        hands[t] = hand;
    }
    audio->hold (t, value);
}

void Session::letGo (const automation::Target& t)
{
    const auto h = hands.find (t);
    if (h == hands.end())
        return;
    if (h->second.writing && isAutomationMerging() && isPlaying())
    {
        h->second.free = true;          // it stays there until the song stops
        return;
    }
    const auto hand = h->second;
    hands.erase (h);
    write (t, hand);
    audio->release (doc(), t);
    sendChangeMessage();
}

void Session::write (const automation::Target& t, const Hand& hand)
{
    if (hand.writing)
        perform (automation::write (doc(), t, hand.movement, audio->restingValue (doc(), t)));
    else if (movements().count (t) != 0)
    {
        if (std::abs (hand.value - hand.first) > 0.002 && ! mayNot())
            showMessage ("THIS FOLLOWS ITS AUTOMATION. TO CHANGE THE LINE, PRESS REC ON IT AND THE SMALL REC AT THE TRANSPORT", 6000);
    }
    else if (auto* e = doc().find (t.parent); e != nullptr && e->type == "track")
        perform ({ Change::set (t.parent, { { t.key, t.key == "volume" ? automation::decibelsOf (hand.value) : hand.value * 2 - 1 } }) });
    else if (e != nullptr)
        perform ({ edits::setParam (doc(), t.parent, t.key, hand.value) });
}

void Session::armLine (const automation::Target& t, bool on)
{
    if (on)     armedLines.insert (t);
    else        armedLines.erase (t);
    sendChangeMessage();
}

void Session::toggleAutomating()
{
    if (mayNot())
        return;
    if (automating)
        return stopAutomating();
    for (auto i = armedLines.begin(); i != armedLines.end();)
        i = doc().find (i->parent) != nullptr ? std::next (i) : armedLines.erase (i);
    if (armedLines.empty())
        return showMessage ("PRESS REC ON AN AUTOMATION LINE FIRST. LINES ARE SHOWN WITH THE BUTTON AUTO OF A TRACK");
    if (isPlaying() && ! isAutomationPunch())
        return showMessage ("SWITCH ON QUICKPUNCH TO GO IN WHILE IT PLAYS: RIGHT-CLICK THE SMALL REC");
    automating = true;
    automatingPlayed = isPlaying();
    if (! isPlaying())
        play();
    sendChangeMessage();
}

void Session::stopAutomating()
{
    followHands();
    automating = automatingPlayed = false;
    followHands();                      // what was written goes into the song now
    sendChangeMessage();
}

//==============================================================================
double Session::standsAt (const automation::Target& t) const
{
    auto* e = doc().find (t.parent);
    if (e == nullptr)
        return -1;
    if (e->type == "insert" && e->props.count (t.key) != 0)       // a knob of a built-in effect
        return e->num (t.key.toRawUTF8());
    if (e->type != "track" && e->type != "send" && e->type != "insert")
        return -1;
    return isAutomated (t) ? automatedValue (t) : audio->restingValue (doc(), t);
}

void Session::midiCame (const MidiMessage& m)
{
    if (rendering != nullptr)
        return;
    if (isObserver())
        return;
    if (mapping && picked == nullptr)
    {
        const auto source = ControlMap::sourceOf (m);
        if (nextToMap.key.isEmpty() || ! source)
            return;
        controlMap.set (nextToMap, *source);
        saveControls();
        showMessage (source->name() + " MOVES " + nameOfControl (nextToMap).toUpperCase(), 1.0e9);
        return sendChangeMessage();
    }
    for (auto& move : controlMap.feed (m, [this] (auto& t) { return standsAt (t); }))
    {
        if (ControlMap::isButton (move.target))
            press (move.target);
        else if (! move.waiting)
            turn (move.target, move.value);
        else if (noticeUntil < monotonicMs() + 2000)
            showMessage (nameOfControl (move.target).toUpperCase() + " STANDS " + (standsAt (move.target) > move.value ? "HIGHER" : "LOWER") + ". TURN IT THERE TO TAKE OVER", 1500);
    }
}

void Session::press (const automation::Target& t)
{
    if (t.key == "play")        return isPlaying() ? stop() : play();
    if (t.key == "stop")        return stop();
    if (t.key == "record")      return pressRecord();
    if (t.key == "loop")        return toggleLoop();
    if (t.key == "click")       return toggleClick();
    if (t.key == "start")       return locate (0);
    if (doc().find (t.parent) == nullptr)
        return;
    if (t.key == "mute")        toggleMute (t.parent);
    else if (t.key == "phase")  togglePhase (t.parent);
    else if (t.key == "solo")   toggleSolo (t.parent);
    else if (t.key == "arm")    toggleArmed (t.parent);
}

void Session::turn (const automation::Target& t, double value)
{
    auto& now = turned[t];
    if (now.gesture.isEmpty())
        now.gesture = newId();
    now.at = monotonicMs();

    auto& e = *doc().find (t.parent);
    const bool plugin = e.type == "insert" && e.props.count (t.key) == 0;
    if (e.type == "insert" && ! plugin)
        return perform ({ Change::set (t.parent, { { t.key, value } }) }, now.gesture);
    if (isAutomated (t))
    {
        touch (t, value);
        if (plugin)
            audio->setKnob (t, value);
        return sendChangeMessage();
    }
    if (plugin)                 perform ({ edits::setParam (doc(), t.parent, t.key, value) }, now.gesture);
    else if (t.key == "volume") moveFader (t.parent, "volume", automation::decibelsOf (value), now.gesture);
    else if (t.key == "level")  perform ({ Change::set (t.parent, { { "level", automation::decibelsOf (value) } }) }, now.gesture);
    else                        perform ({ Change::set (t.parent, { { t.key, value * 2 - 1 } }) }, now.gesture);
}

/** The hardware never says that it has been let go. */
void Session::followTurned()
{
    for (auto i = turned.begin(); i != turned.end();)
    {
        if (monotonicMs() - i->second.at < 700) { ++i; continue; }
        const auto t = i->first;
        i = turned.erase (i);
        letGo (t);
    }
}

void Session::saveControls()        { settings.setValue ("controls", JSON::toString (controlMap.toVar(), true)); }

void Session::setMapping (bool on)
{
    if (mapping == on)
        return;
    mapping = on;
    picked = nullptr;
    nextToMap = {};
    showMessage (on ? "MIDI MAPPING: CLICK A CONTROL, THEN MOVE A KNOB OR PRESS A KEY" : "", on ? 1.0e9 : 0);
    sendChangeMessage();
}

void Session::pickControl (std::function<void (const automation::Target&)> chosen)
{
    setMapping (true);
    picked = std::move (chosen);
    showMessage ("CLICK A FADER, A KNOB OR A BUTTON, OR TURN A KNOB IN A PLUGIN. ESC: NOTHING", 1.0e9);
    sendChangeMessage();
}

void Session::chooseToMap (const automation::Target& t)
{
    if (picked != nullptr)
    {
        const auto tell = picked;
        setMapping (false);
        return tell (t);
    }
    if (! mapping || nextToMap == t)
        return;
    nextToMap = t;
    showMessage (nameOfControl (t).toUpperCase() + ": NOW MOVE A KNOB OR PRESS A KEY", 1.0e9);
    sendChangeMessage();
}

void Session::unmap (const automation::Target& t)
{
    controlMap.remove (t);
    saveControls();
    sendChangeMessage();
}

void Session::unmapAll()
{
    controlMap.clear();
    saveControls();
    sendChangeMessage();
}

String Session::nameOfControl (const automation::Target& t) const
{
    auto* e = doc().find (t.parent);
    if (e == nullptr)
        return t.key == "start" ? String ("to the start") : t.key;
    if (e->type == "send")
        e = doc().find (e->parent());
    const auto owner = e->type == "insert" ? effectName (e->str ("effect")) : e->str ("name");
    if (e->type == "insert" && e->props.count (t.key) != 0)
    {
        auto* effect = Effect::find (e->str ("effect"));
        const auto n = (size_t) t.key.substring (1).getIntValue();
        return owner + " " + (effect != nullptr && n < effect->knobs.size() ? String (effect->knobs[n].label) : t.key);
    }
    return owner + " " + (ControlMap::isButton (t) ? t.key : audio->nameOf (t));
}

/** Notes where the moved controls are while the song plays. */
void Session::followHands()
{
    const auto beat = getBeat();
    std::vector<automation::Target> over;
    for (auto& [target, hand] : hands)
    {
        const bool jumped = ! hand.movement.empty() && beat < hand.movement.back().beat;
        if (hand.writing && (! writes (target) || jumped))
        {
            write (target, hand);       // what comes now is a new movement
            hand.movement.clear();
            hand.writing = false;
            hand.first = hand.value;
            if (hand.free)
            {
                over.push_back (target);
                continue;
            }
        }
        if (writes (target))
        {
            hand.writing = true;
            hand.movement.push_back ({ beat, hand.value });
        }
    }
    for (auto& t : over)
    {
        hands.erase (t);
        audio->release (doc(), t);
    }
    if (automating && isPlaying())
        automatingPlayed = true;
    else if (automating && automatingPlayed)
    {
        automating = automatingPlayed = false;
        sendChangeMessage();
    }
}

void Session::timerCallback()
{
    shared->pump();
    followSetup();
    followOffers();
    loaded = loaded || shared->getState() != Client::State::connecting;
    updateEngineTransport();
    if (wasObserver != isObserver())
        peopleChanged();
    followHanding();
    followConsolidating();
    followMultiRec();
    if (recordReady && isPlaying() && audio->isPlaying())
        toggleRecord();                     // somebody else, or another program, has pressed play
    followRoom();
    followHands();
    followTurned();
    followVoices();
    followLiveWaves();
    followLiveNotes();
    followShow();
    followFreezing();
    followTalk();
    followHandsOfOthers();
    followInputs();
    followKeys();
    followInternet();
    if (server != nullptr)
        if (auto now = server->getVisitors(); now != visitors)
        {
            visitors = std::move (now);
            sendChangeMessage();
        }
    prepareWaves();
    followExternal();
    followSelectionEnd();
    if (rendering == nullptr)
        audio->followTempo();

    const auto now = monotonicMs();
    if (now - lastCopy > 30000)
    {
        lastCopy = now;
        keepCopy (false);
        keepView();
    keepSetup();
        keepHistory();
    }
    readHistory();
    if ((juce::int64) std::exchange (lookedAt, (juce::int64) shared->sequence()) != (juce::int64) shared->sequence())
        lookBeforeLoading();
    if (now - lastHealth > (health.inSync() ? 2000 : 1000))
    {
        measureHealth();
        watchVoiceDevices();
    }
    followTyping();
    if (now - lastPresence > presenceInterval)
    {
        lastPresence = now;
        sendPresence();
        watchPeople();
    }

    if (! inputsAsked.empty())
        tellInputs();
    if (now - lastLevels > 35)
    {
        lastLevels = now;
        auto& fresh = comingLevels.emplace_back();
        fresh.at = now + audio->getStock() * 1000;       // the engine is ahead of what is heard
        for (auto* t : doc().tracksAndMaster())
        {
            auto level = audio->getTrackLevel (t->id), rms = audio->getTrackRms (t->id);
            // an armed track shows what is recorded, also if it is not heard here
            if (isArmed (t->id) && t->str ("kind") == "audio")
            {
                level = jmax (level, Decibels::gainToDecibels (audio->takeInputLevel (t->id), -100.0f));
                rms = jmax (rms, audio->getInputRms (t->id));
            }
            if (isMyRemote (t->id))
            {
                level = Decibels::gainToDecibels (inputShare->takeLevel (t->id), -100.0f);
                rms = inputShare->getRms (t->id);
            }
            fresh.sounds[t->id] = level;
            fresh.rms[t->id] = rms;
            if (routing::playsNotes (*t))
                fresh.notes[t->id] = audio->takeHardestNote (t->id);
        }
        while (! comingLevels.empty() && comingLevels.front().at <= now)
        {
            levels = std::move (comingLevels.front().sounds);
            rmsLevels = std::move (comingLevels.front().rms);
            noteLevels = std::move (comingLevels.front().notes);
            for (auto& [track, level] : levels)
            {
                if (level > -0.0001f)       // as far as 24 bits go
                    clipped.insert (track);
                if (auto& highest = peaks.try_emplace (track, -100.0f).first->second; level > highest)
                    highest = level;
            }
            comingLevels.pop_front();
        }
    }

    if (noticeUntil > 0 && now > noticeUntil)
    {
        noticeUntil = 0;
        notice.clear();
        sendChangeMessage();
    }
}

void Session::sendPresence()
{
    StringArray recording;
    if (recordWanted)
        for (auto& t : armed)
            recording.add (t);
    const auto beat = follows() ? -1.0 : getBeat(), speed = follows() || ! isPlaying() ? 0.0 : slow ? 0.5 : 1.0;
    const auto sounds = listensAt().isNotEmpty() && listensAt() == shared->userName() ? heardHere() : std::nullopt;
    const auto text = String (beat, 2) + String (speed, 1) + selectedTrack + selectedClip + recording.joinIntoString (" ") + String (recording.isEmpty() ? 0.0 : recordedFrom, 3) + (joined ? "" : "alone")
                      + JSON::toString (health.toVar(), true) + (sounds ? String (roundToInt (*sounds * 2)) : String());
    if (text == lastPresenceText)
        return;
    lastPresenceText = text;
    shared->sendPresence (beat, selectedTrack, selectedClip, recording, recordedFrom, ! joined, health.toVar(), speed, sounds);
}

void Session::select (const String& track, const String& clip)
{
    lineRange = {};
    selectedInsert = {};
    selectedCross = {};
    selectedTrack = track;
    selectedClip = clip;
    selectedClips.clear();
    if (clip.isNotEmpty())
        selectedClips.insert (clip);
    selectedTracks.clear();
    if (track.isNotEmpty())
        selectedTracks.insert (track);
    sendChangeMessage();
}

void Session::selectCross (const String& track, const String& first, const String& second)
{
    select (track, {});
    range = {};
    selectedCross = { first, second };
}

void Session::selectClips (std::set<String> clips)
{
    lineRange = {};
    selectedInsert = {};
    selectedCross = {};
    range = {};
    selectedClips = std::move (clips);
    if (selectedClips.count (selectedClip) == 0)
        selectedClip = selectedClips.empty() ? String() : *selectedClips.begin();
    selectedTracks.clear();
    for (auto& id : selectedClips)
        if (auto* c = doc().find (id))
            selectedTracks.insert (edits::trackOf (doc(), c->parent()));
    if (auto* c = doc().find (selectedClip))
        selectedTrack = edits::trackOf (doc(), c->parent());
    sendChangeMessage();
}

void Session::toggleClip (const String& track, const String& clip)
{
    selectedInsert = {};
    selectedCross = {};
    auto all = selectedClips;
    if (all.erase (clip) == 0)
    {
        all.insert (clip);
        selectedClip = clip;
        selectedTrack = track;
    }
    selectClips (std::move (all));
}

void Session::selectAll()
{
    std::set<String> all;
    for (auto& t : trackOrder())
    {
        auto* list = doc().activePlaylist (t);
        for (auto* c : doc().childrenOf (list != nullptr ? list->id : t))
            if (c->type == "audio" || c->type == "midi")
                all.insert (c->id);
    }
    selectClips (std::move (all));
}

bool Session::hasSelection() const
{
    return ! lineRange.isEmpty() || ! range.isEmpty() || std::any_of (selectedClips.begin(), selectedClips.end(), [this] (auto& c) { return doc().find (c) != nullptr; });
}

edits::TrackOrder Session::trackOrder() const
{
    edits::TrackOrder out;
    for (auto& t : shownTracks())
        out.push_back (t.track->id);
    return out;
}

void Session::selectTrack (const String& id, ModifierKeys mods)
{
    selectedInsert = {};
    selectedCross = {};
    selectedClip.clear();
    selectedClips.clear();
    if (mods.isShiftDown() && selectedTrack.isNotEmpty())
    {
        bool inside = false;
        for (auto& t : shownTracks())
        {
            const bool edge = t.track->id == id || t.track->id == selectedTrack;
            if (inside || edge)
                selectedTracks.insert (t.track->id);
            if (edge && id != selectedTrack)
                inside = ! inside;
        }
    }
    else if (mods.isCommandDown())
    {
        if (selectedTracks.erase (id) == 0)
            selectedTracks.insert (id);
        selectedTrack = selectedTracks.count (id) != 0 ? id : selectedTracks.empty() ? String() : *selectedTracks.begin();
    }
    else return select (id, {});
    sendChangeMessage();
}

std::vector<String> Session::meant (const String& id) const
{
    if (selectedTracks.count (id) == 0 || selectedTracks.size() < 2)
        return { id };
    std::vector<String> out;
    for (auto& p : routing::tree (doc()))
        if (selectedTracks.count (p.track->id) != 0)
            out.push_back (p.track->id);
    return out;
}

std::map<String, int> Session::trackNumbers() const
{
    std::map<String, int> out;
    for (auto& p : routing::tree (doc()))
        if (! pads::isPad (doc(), p.track->id))
            out.emplace (p.track->id, (int) out.size() + 1);
    return out;
}

std::vector<Session::Shown> Session::shownTracks() const
{
    std::vector<Shown> out;
    int closed = -1;            // depth of the closed or hidden folder that we are in
    for (auto& p : routing::tree (doc()))
    {
        if (closed >= 0 && p.depth > closed)
            continue;
        closed = -1;
        const bool folder = routing::holds (*p.track), hidden = view.hiddenTracks.count (p.track->id) != 0;
        if (folder && (hidden || isClosed (*p.track)))
            closed = p.depth;
        if (! hidden)
            out.push_back ({ p.track, p.depth });
    }
    return out;
}

void Session::setShown (const String& id, bool on)
{
    if (on)     view.hiddenTracks.erase (id);
    else        view.hiddenTracks.insert (id);
    viewChanged();
}

bool Session::isClosed (const Entity& track) const
{
    return routing::holds (track) && (view.closedFolders.count (track.id) != 0) != routing::isRack (track);
}

void Session::toggleFolder (const String& id)
{
    if (view.closedFolders.erase (id) == 0)
        view.closedFolders.insert (id);
    viewChanged();
}

void Session::togglePhase (const String& id)
{
    auto* t = doc().find (id);
    if (t == nullptr || t->id == Document::masterId)
        return;
    Changes c;
    for (auto& i : meant (id))          // a group does not share this: turning only one of its microphones over is the point
        if (i != Document::masterId)
            c.push_back (Change::set (i, { { "phase", ! t->flag ("phase") } }));
    perform (c);
}

void Session::toggleMute (const String& id)
{
    auto* t = doc().find (id);
    if (t == nullptr)
        return;
    Changes c;
    for (auto& i : routing::linked (doc(), id, "mute"))
        c.push_back (Change::set (i, { { "mute", ! t->flag ("mute") } }));
    perform (c);
}

void Session::moveFader (const String& id, const char* key, double value, const String& gesture)
{
    auto* t = doc().find (id);
    if (t == nullptr)
        return;
    const bool pan = String (key) == "pan";
    if (gesture.isEmpty() || gesture != faderGesture)
    {
        faderGesture = gesture;
        faderDistance.clear();
        for (auto& i : routing::linked (doc(), id, key))
            if (i != id && ! isAutomated ({ i, key }))
                faderDistance[i] = doc().find (i)->num (key) - t->num (key);
    }
    Changes c { Change::set (id, { { key, value } }) };
    for (auto& [i, away] : faderDistance)
        if (doc().find (i) != nullptr)
            c.push_back (Change::set (i, { { key, jlimit (pan ? -1.0 : -60.0, pan ? 1.0 : 6.0, value + away) } }));
    perform (c, gesture);
}

std::vector<String> Session::rangeLanes() const
{
    auto out = range.lanes;
    for (auto& lane : range.lanes)
        if (auto* p = doc().find (lane); p != nullptr && (p->type != "playlist" || doc().activePlaylist (p->parent()) == p))
            for (auto& t : routing::linked (doc(), edits::trackOf (doc(), lane), "edit"))
            {
                auto* list = doc().activePlaylist (t);
                const auto other = list != nullptr ? list->id : t;
                if (std::find (out.begin(), out.end(), other) == out.end())
                    out.push_back (other);
            }
    return out;
}

void Session::toggleSolo (const String& id)
{
    const bool on = solo.count (id) == 0;
    for (auto& i : routing::linked (doc(), id, "solo"))
    {
        if (on)     solo.insert (i);
        else        solo.erase (i);
    }
    if (rendering == nullptr)
        audio->setSolo (solo);
    sendChangeMessage();
}

float Session::getTrackLevel (const String& id) const
{
    const auto l = levels.find (id);
    return l != levels.end() ? l->second : -100.0f;
}

float Session::getTrackRms (const String& id) const
{
    const auto l = rmsLevels.find (id);
    return l != rmsLevels.end() ? l->second : -100.0f;
}

void Session::forgetPeak (const String& id, bool all)
{
    if (all)
    {
        clipped.clear();
        peaks.clear();
        return;
    }
    clipped.erase (id);
    peaks.erase (id);
}

float Session::getNoteLevel (const String& id) const
{
    const auto l = noteLevels.find (id);
    return l != noteLevels.end() ? l->second : 0.0f;
}

void Session::viewChanged()
{
    if (! view.mixPeak && ! view.mixRms)
        view.mixPeak = true;            // a meter has to show something
    shareColumns();
    placeChanged();

    // what is shown beside the tracks and in the mixer is remembered, but not where one is in this song
    auto kept = view;
    kept.closedFolders.clear();
    kept.hiddenTracks.clear();
    kept.trackHeights.clear();
    viewWasChanged = true;              // the rest is remembered in the project
    kept.pixelsPerBeat = ViewState().pixelsPerBeat;
    kept.firstBeat = 0;
    kept.waveZoom = 1;
    setPreference ("view", JSON::toString (kept.toVar(), true));
    sendChangeMessage();
}

double Session::gridStep() const         { return grid < 0 ? edits::barLength (doc()) : grid; }

double Session::noteStep() const
{
    auto step = grid < 0 ? 0.25 : grid;
    while (step > 0.2501)
        step /= 2;
    return step;
}

const std::vector<std::vector<Session::GridChoice>>& Session::gridChoices()
{
    static const std::vector<std::vector<GridChoice>> all {
        { { "BAR", wholeBar }, { "1/2", 2 }, { "1/4", 1 }, { "1/8", 0.5 }, { "1/16", 0.25 }, { "1/32", 0.125 }, { "1/64", 0.0625 } },
        { { "1/2 T", 4.0 / 3 }, { "1/4 T", 2.0 / 3 }, { "1/8 T", 1.0 / 3 }, { "1/16 T", 0.5 / 3 }, { "1/32 T", 0.25 / 3 } },
        { { "1/2 .", 3 }, { "1/4 .", 1.5 }, { "1/8 .", 0.75 }, { "1/16 .", 0.375 } } };
    return all;
}

String Session::gridName() const
{
    for (auto& column : gridChoices())
        for (auto& c : column)
            if (std::abs (c.beats - grid) < 1.0e-6)
                return c.name;
    return "OFF";
}

void Session::setGrid (double beats)
{
    if (beats == 0 && grid != 0)
        gridBefore = grid;
    grid = beats;
    settings.setValue ("grid", grid);
    sendChangeMessage();
}

void Session::toggleGrid()      { setGrid (grid == 0 ? gridBefore : 0); }

void Session::stepGrid (int finer)
{
    if (grid == 0)
        return toggleGrid();
    for (auto& column : gridChoices())
        for (int i = 0; i < (int) column.size(); ++i)
            if (std::abs (column[(size_t) i].beats - grid) < 1.0e-6)
                return setGrid (column[(size_t) jlimit (0, (int) column.size() - 1, i + finer)].beats);
}

double Session::snap (double beat) const
{
    const auto step = gridStep();
    return jmax (0.0, step > 0 ? std::round (beat / step) * step : beat);
}

//==============================================================================
std::vector<const Entity*> Session::markers() const
{
    std::vector<const Entity*> out;
    for (auto& [id, e] : doc().all())
        if (e.type == "marker")
            out.push_back (&e);
    std::sort (out.begin(), out.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start") || (a->num ("start") == b->num ("start") && a->id < b->id); });
    return out;
}

void Session::addMarker (double beat)
{
    const auto all = markers();
    for (auto* m : all)
        if (std::abs (m->num ("start") - beat) < 0.01)
            return;                     // the key was pressed twice
    beat = jmax (0.0, beat);
    perform ({ Change::add (newId(), "marker", { { "name", "Marker " + String (all.size() + 1) }, { "start", beat }, { "colour", trackColour ((int) all.size()) } }) });
    const auto number = 1 + std::count_if (all.begin(), all.end(), [&] (auto* m) { return m->num ("start") < beat; });
    showMessage ("MARKER " + String (number) + " IN BAR " + String ((int) std::floor (beat / edits::barLength (doc()) + 1.0e-6) + 1));
}

void Session::goToMarkerNumber (int number)
{
    const auto all = markers();
    if (! isPositiveAndBelow (number - 1, (int) all.size()))
        return showMessage ("THERE IS NO MARKER " + String (number));
    locate (all[(size_t) number - 1]->num ("start"));
    showMessage ("MARKER " + markerLabel (*all[(size_t) number - 1], number));
}

String Session::markerLabel (const Entity& m, int number)
{
    const auto name = m.str ("name");
    const bool plain = name.startsWith ("Marker ") && name.substring (7).containsOnly ("0123456789");
    const auto text = plain ? String (number) : String (number) + "  " + name;
    return m.num ("bpm") > 0 ? text + "  " + tempoText (m.num ("bpm")) : text;
}

String Session::tempoText (double bpm)
{
    return String (bpm, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
}

void Session::setMarkerTempo (const String& id, double bpm)
{
    if (bpm != 0 && (bpm < 20 || bpm > 400))
        return showMessage ("A NUMBER FROM 20 TO 400, PLEASE");
    if (canChangeTempo())
        perform ({ Change::set (id, { { "bpm", bpm } }) });
}

void Session::goToMarker (int direction)
{
    const auto now = getBeat();
    const auto all = markers();
    if (direction > 0)
    {
        for (auto* m : all)
            if (m->num ("start") > now + 0.01)
                return locate (m->num ("start"));
        return;
    }
    // while playing, the one just passed is not what is meant
    const auto margin = isPlaying() ? 0.7 * doc().tempo().bpmAt (now) / 60 : 0.01;
    for (auto m = all.rbegin(); m != all.rend(); ++m)
        if ((*m)->num ("start") < now - margin)
            return locate ((*m)->num ("start"));
    locate (0);
}

void Session::setClickSettings (const ClickSettings& s)
{
    audio->setClickSettings (s);
    settings.setValue ("click", JSON::toString (s.toVar(), true));
    sendChangeMessage();
}

//==============================================================================
void Session::applyArmed()
{
    giveBackInputs();
    applyInputs (true);
    shared->sendArmed (armed);          // from now on they are taken for the others
    sync();            // an armed track does not play its finished sound
    sendChangeMessage();
}

void Session::toggleArmed (const String& id)
{
    if (recordWanted)
        return;
    if (mayNot())
        return;
    const bool on = armed.count (id) == 0;
    if (const auto* there = theirInput (id))
        for (auto& o : shared->getOthers())
            if (o.name == there->person)
            {
                if (o.armed.count (id) != 0)    return armAt (o.id, id, {}, false);
                if (on)                         return armThere (o.id, id);
            }
    if (auto* owner = shared->ownerOf (id); on && owner != nullptr)
        return showMessage (owner->name.toUpperCase() + " RECORDS ON THIS TRACK" + (shared->amHost() ? ". RIGHT-CLICK THE DOT TO FREE IT" : ""));
    if (auto* t = doc().find (id); on && t != nullptr && t->flag ("freeze"))
        return showMessage (t->str ("name").toUpperCase() + " IS FROZEN. UNFREEZE IT FIRST");
    if (on && routing::isInactive (doc(), id))
        return showMessage ("THIS TRACK IS INACTIVE. RIGHT-CLICK IT TO MAKE IT ACTIVE");
    if (auto* t = doc().find (id); t != nullptr && routing::isRemote (*t))
        return showMessage ("NOTHING CAN BE RECORDED ON A REMOTE TRACK");
    const auto canRecord = [this] (const String& i)
    {
        if (inputOf (i).id.isNotEmpty())
            return true;
        const auto inside = pads::all (doc(), i);           // a rack without a keyboard can still catch the sound of its pads
        return std::any_of (inside.begin(), inside.end(), [this] (auto* p) { return isCaught (p->id); });
    };
    if (on && ! canRecord (id))
        return showMessage (setup.inputs.count (id) != 0 && setup.inputs.at (id) == Setup::noInput ? "MIDI IN OF THIS TRACK IS SET TO NONE" : "NO INPUT. CHOOSE A SOUND CARD IN SETTINGS > AUDIO DEVICES");
    for (auto& i : routing::linked (doc(), id, "arm"))
    {
        auto* t = doc().find (i);
        if (! on)
            armed.erase (i);
        else if (t != nullptr && ! routing::isBus (*t) && ! routing::isRemote (*t) && ! pads::isPad (doc(), i) && ! t->flag ("freeze") && shared->ownerOf (i) == nullptr && canRecord (i))
            armed.insert (i);
    }
    applyArmed();
    restartCapture();
}

void Session::inputsChanged()       { applyArmed(); }

void Session::pressRecord()
{
    if (std::exchange (recordReady, false))
        return sendChangeMessage();
    if (isPlaying() || isRecIn() || counting.on || recordLater)
        return toggleRecord();
    if (mayNot())
        return;
    if (slow)
        return showMessage ("RECORDING WORKS AT FULL SPEED ONLY");
    if (! startsForOthers() && recordsAt().isEmpty() && ! armForRecording())
        return;
    recordReady = true;
    showMessage ("READY TO RECORD. PLAY STARTS IT", 3000);
    sendChangeMessage();
}

/** The chosen track, if none is armed yet. false: there is nothing to record on. */
bool Session::armForRecording()
{
    if (auto* t = doc().find (selectedTrack); ! readyToRecord() && t != nullptr && ! routing::isBus (*t))
    {
        auto* rack = pads::rackOf (doc(), selectedTrack);
        toggleArmed (rack != nullptr ? rack->id : selectedTrack);
    }
    if (! readyToRecord())
        showMessage ("PRESS R ON THE TRACK THAT YOU WANT TO RECORD");
    return readyToRecord();
}

void Session::toggleRecord()
{
    recordReady = false;
    const auto on = [this] { return recordWanted || counting.on; };
    const bool was = on();
    toggleRecordAlone();
    if (! doesAutoFollow() || was == on())
        return;
    if (was)
        return stopAutomating();
    automating = ! armedLines.empty();
    automatingPlayed = false;
    sendChangeMessage();
}

void Session::toggleRecordAlone()
{
    if (mayNot())
        return;
    if (counting.on)
    {
        tellRecording (false);
        return cancelCounting();
    }
    if (ledRecording && ! recordWanted)
    {
        tellRecording (false);
        return sendChangeMessage();
    }
    if (recordWanted && ! audio->isQuickPunching())
    {
        tellRecording (false);
        audio->stopRecording();     // playback goes on
        return endRecording();
    }
    if (slow)
        return showMessage ("RECORDING WORKS AT FULL SPEED ONLY");
    if (audio->isQuickPunching() && recordsAt().isEmpty())
    {
        recordWanted = ! recordWanted;
        tellRecording (recordWanted);
        audio->punch (recordWanted);
        if (recordWanted)
            recordedFrom = getBeat();
        else
            punches.push_back ({ recordedFrom, getBeat() });
        return sendChangeMessage();
    }

    for (auto i = armed.begin(); i != armed.end();)
        i = doc().find (*i) != nullptr ? std::next (i) : armed.erase (i);
    const auto where = recordsAt();
    const bool others = startsForOthers();
    if (where.isNotEmpty() && ! others)
        return showMessage (where.toUpperCase() + " HAS NO TRACK READY TO RECORD. RIGHT-CLICK THE RED DOT OF A TRACK TO SWITCH IT ON THERE", 6000);
    if (others && ! together)
    {
        // first everybody's transport goes to where I am
        const auto l = loop();
        const auto from = isPlaying() || ! l.isActive() ? getBeat() : l.from;
        couple();
        shared->setTransport (false, from, l);
        recordLater = from;
        return;
    }
    if (others && (armed.empty() || where.isNotEmpty()))
    {
        couple();
        if (! isPlaying())
            play();
        tellRecording (true);
        return sendChangeMessage();
    }
    if (! armForRecording())
        return;
    if (loop().isActive() && inSeconds (doc().tempo(), loop()).length() < EngineBridge::shortestRecordedLoop)
        return showMessage ("A LOOP TO RECORD IN HAS TO BE LONGER THAN 2 SECONDS");

    if (others)
        couple();
    recordWanted = true;
    recordedFrom = isPlaying() || ! loop().isActive() ? getBeat() : loop().from;
    if (audio->isPlaying())
        beginRecording();
    else if (! isPlaying())
    {
        if (countIn() > 0 && hasAudioDevice() && ! audio->isLinkOn() && ! external)     // those two say when it starts
            startCounting();
        else
            play();
    }
    if (! counting.on)
        tellRecording (true);           // otherwise when it is counted
    sendChangeMessage();
}

void Session::startCounting()
{
    const auto& p = doc().project();
    const auto beats = jmin (EngineBridge::longestCountIn, countIn() * jmax (1.0, p.num ("sigNum")) * 4 / jmax (1.0, p.num ("sigDen")));
    audio->setLoop (engineLoop = loop());
    punches.clear();
    if (! audio->record (recordedFrom, wantsQuickPunch(), beats))
    {
        recordWanted = false;
        return showMessage ("RECORDING COULD NOT START. CHECK SETTINGS > AUDIO DEVICES");
    }
    audio->punch (true);
    counting = { true, false, recordedFrom };
}

void Session::cancelCounting()
{
    const auto [on, told, beat] = std::exchange (counting, {});
    audio->stop();
    if (told)
        shared->setTransport (false, beat, loop());
    endRecording();
}

void Session::followCounting()
{
    // somebody else pressed play, or the sound card has gone
    if (! audio->isRecording() || (! counting.told && isPlaying()))
        return cancelCounting();

    const auto& t = doc().tempo();
    const auto now = audio->getBeat();
    // in a loop it may already be at the beginning again
    const auto left = now < counting.beat + 8 ? t.secondsAt (counting.beat) - t.secondsAt (now) : 0.0;
    if (! follows())
    {
        if (left > 0)
            return;
        localBeat = counting.beat;
        localSince = monotonicMs() + left * 1000;
        localPlaying = true;
    }
    else
    {
        // everybody starts a moment after it was said, see the server
        if (! counting.told && left < 0.3)
        {
            counting.told = true;
            tellRecording (true);
            shared->setTransport (true, counting.beat, loop());
        }
        if (! isPlaying() || shared->serverNow() < shared->transport().at || left > 0)
        {
            if (left < -3)
            {
                showMessage ("THE HOST DOES NOT ANSWER");
                cancelCounting();
            }
            return;
        }
        if (shared->getOthers().empty())
        {
            lateBy = shared->serverNow() - shared->transport().at + left * 1000;
            lateSince = { shared->transport().at, shared->transport().beat };
        }
    }
    counting = {};
    lastBeat = getBeat();
    engineStarted = lastCheck = monotonicMs();
    alignedTo = { shared->transport().at, shared->transport().beat };
    sendChangeMessage();
}

void Session::beginRecording()
{
    recordedFrom = getBeat();
    roomShifts.clear();
    engineStarted = monotonicMs();
    if (audio->record (recordedFrom, wantsQuickPunch()))
        return audio->punch (true);
    recordWanted = false;
    if (! audio->isPlaying())
        audio->play (getBeat());
    showMessage ("RECORDING COULD NOT START. CHECK SETTINGS > AUDIO DEVICES");
}

void Session::endRecording()
{
    recordWanted = false;
    recordingToldAt = 0;
    sendChangeMessage();
}

bool Session::readyToRecord() const
{
    return std::any_of (armed.begin(), armed.end(), [this] (auto& t) { return doc().find (t) != nullptr; });
}

bool Session::wantsQuickPunch() const
{
    return std::any_of (armed.begin(), armed.end(), [this] (auto& t) { return doc().find (t) != nullptr && isQuickPunch (t); });
}

bool Session::isQuickPunch (const String& track) const
{
    const auto i = recordModes.find (track);
    return i != recordModes.end() && i->second.punch ? *i->second.punch : mainMode.punch.value_or (false);
}

bool Session::isMerging (const String& track) const
{
    const auto i = recordModes.find (track);
    return i != recordModes.end() && i->second.merge ? *i->second.merge : mainMode.merge.value_or (false);
}

void Session::setMerging (const String& track, bool on)
{
    changeRecordMode (track, [on] (RecordMode& m) { m.merge = on; m.add = false; });
}

bool Session::isAdding (const String& track) const
{
    const auto i = recordModes.find (track);
    return i != recordModes.end() && i->second.add;
}

void Session::setAdding (const String& track, bool on)
{
    changeRecordMode (track, [on] (RecordMode& m) { m.add = on; });
}

void Session::setQuickPunch (const String& track, bool on)
{
    if (recordWanted)
        return showMessage ("STOP RECORDING FIRST");
    changeRecordMode (track, [on] (RecordMode& m) { m.punch = on; });
    restartCapture();
}

/** Tracks that are armed together also have the same mode. */
void Session::changeRecordMode (const String& track, const std::function<void (RecordMode&)>& change)
{
    if (track.isEmpty())
        change (mainMode);
    else
        for (auto& t : routing::linked (doc(), track, "arm"))
            change (recordModes[t]);
    keepRecordModes();
}

void Session::forgetRecordMode (const String& track)
{
    if (recordWanted)
        return showMessage ("STOP RECORDING FIRST");
    if (track.isEmpty())
        for (auto* t : doc().tracks())
            recordModes.erase (t->id);
    else
        for (auto& t : routing::linked (doc(), track, "arm"))
            recordModes.erase (t);
    keepRecordModes();
    restartCapture();
}

void Session::keepRecordModes()
{
    DynamicObject::Ptr all = new DynamicObject();
    for (auto& [track, m] : recordModes)
        all->setProperty (track, (m.add ? "add " : "") + String (m.merge ? *m.merge ? "merge " : "overdub " : "") + String (m.punch ? *m.punch ? "punch" : "plain" : ""));
    settings.setValue ("recordModes", JSON::toString (var (all.get()), true));
    sendChangeMessage();
}

void Session::readRecordModes()
{
    if (const auto kept = JSON::parse (settings.getValue ("recordModes")); auto* o = kept.getDynamicObject())
        for (auto& p : o->getProperties())
        {
            const auto words = StringArray::fromTokens (p.value.toString(), false);
            RecordMode m;
            if (words.contains ("merge") || words.contains ("overdub"))     m.merge = words.contains ("merge");
            if (words.contains ("punch") || words.contains ("plain"))       m.punch = words.contains ("punch");
            m.add = words.contains ("add");
            if (m.merge || m.punch || m.add)
                recordModes[p.name.toString()] = m;
        }
}

void Session::restartCapture()
{
    if (! recordWanted && audio->isQuickPunching())
        audio->stopRecording();         // the timer begins again if it is still wanted
    captureRefused = false;
}

void Session::toggleClick()
{
    audio->setClick (! audio->isClickOn());
    sendChangeMessage();
}

void Session::recorded (std::vector<EngineBridge::Recording> all)
{
    if (! audio->isRecording())
        endRecording();
    punches.clear();
    const auto moved = shiftToRoom (all);
    Array<File> files;
    std::vector<EngineBridge::Recording> takes;
    for (auto& r : all)
    {
        if (r.file == File())
        {
            // the button Q on the track
            if (auto* t = doc().find (r.track); t != nullptr && t->flag ("inQuantise"))
            {
                midi::Quantise q;
                q.step = t->num ("inGrid");
                q.strength = t->num ("inStrength");
                midi::quantise (r.notes, q);
            }
            const auto from = edits::secondsToBeats (doc(), r.start), to = edits::secondsToBeats (doc(), r.start + r.length);
            keepingPlace ([&]
            {
                perform (isAdding (r.track) ? edits::addPlayed (doc(), r.track, from, to, r.notes, r.controls)
                                            : edits::addPlayedTake (doc(), r.track, from, to, r.notes, r.controls, isMerging (r.track)));
            });
            continue;
        }
        files.add (r.file);
        takes.push_back (r);
    }
    if (files.isEmpty())
    {
        if (moved.isNotEmpty())
            showMessage (moved, 6000);
        return;
    }

    std::set<String> merged;            // as it is now: saving may take a moment
    for (auto& r : takes)
        if (isMerging (r.track))
            merged.insert (r.track);
    share (files, [this, takes, merged, moved] (auto shared)
    {
        // one undo step for everything that was recorded together
        Changes out;
        auto scratch = doc();
        size_t most = 0;
        for (auto& r : takes)
        {
            const auto s = shared.find (r.file.getFullPathName());
            if (s == shared.end())
            {
                showMessage ("A RECORDING COULD NOT BE SAVED. IT IS STILL IN " + r.file.getParentDirectory().getFullPathName());
                continue;
            }
            const auto take = (merged.count (r.track) != 0 ? edits::mergeTakes : edits::addTakes) (scratch, r.track, s->second.name, s->second.seconds, r.takes);
            if (take.empty())
                continue;       // somebody deleted the track: the file stays in the folder
            scratch.apply ({ "scratch", {}, take });
            out.insert (out.end(), take.begin(), take.end());
            r.file.deleteFile();
            if (! r.punched)
                most = jmax (most, r.takes.size());
        }
        folder().recordings().deleteFile();         // only if it is empty
        keepingPlace ([&] { client().perform (out); });      // also if somebody froze the track meanwhile
        if (most > 1)
            showMessage (String ((int) most) + " TAKES. EACH IS IN A PLAYLIST OF ITS OWN", 8000);
        else if (moved.isNotEmpty())
            showMessage (moved, 6000);
    }, "SAVING THE RECORDING...");
}

void Session::compressAudio()
{
    // an ARA plugin remembers what was done to a file by the name of the file
    std::set<String> kept;
    for (auto* t : doc().tracks())
        for (auto* i : doc().insertsOf (t->id))
            if (audio->isAra (i->id))
                for (auto* p : doc().childrenOfType (t->id, "playlist"))
                    for (auto* c : doc().childrenOf (p->id))
                        kept.insert (c->str ("file"));

    std::set<String> names;
    for (auto& [id, e] : doc().all())
        if (const auto f = e.type == "audio" ? e.str ("file") : String(); f.isNotEmpty() && lossless::canBeCompressed (f) && kept.count (f) == 0 && shared->files().isHere (f))
            names.insert (f);
    if (names.empty())
        return showMessage ("ALL AUDIO IS COMPRESSED ALREADY");

    Array<File> files;
    for (auto& n : names)
        files.add (shared->files().fileFor (n));

    share (files, [this, names] (auto made)
    {
        std::map<String, String> renamed;
        int64 before = 0, after = 0;
        for (auto& n : names)
            if (const auto s = made.find (shared->files().fileFor (n).getFullPathName()); s != made.end() && s->second.name != n)
            {
                renamed[n] = s->second.name;
                before += shared->files().fileFor (n).getSize();
                after += shared->files().fileFor (s->second.name).getSize();
            }

        Changes out;
        for (auto& [id, e] : doc().all())       // as it is now: somebody may have cut a clip meanwhile
            if (e.type == "audio" || e.type == "stroke")
                if (const auto r = renamed.find (e.str ("file")); r != renamed.end())
                    out.push_back (Change::set (id, { { "file", r->second } }));
        shared->performQuietly (out);
        showMessage (out.empty() ? String ("THIS AUDIO CANNOT BE COMPRESSED WITHOUT LOSS")
                                 : String ((int) renamed.size()) + " FILES COMPRESSED: " + File::descriptionOfSizeInBytes (after).toUpperCase()
                                   + " INSTEAD OF " + File::descriptionOfSizeInBytes (before).toUpperCase());
    }, "COMPRESSING...");
}

bool Session::isAllHere() const
{
    for (auto* t : doc().tracks())
        if (auto* p = doc().activePlaylist (t->id))
            for (auto* c : doc().childrenOf (p->id))
                if (const auto f = warp::soundOf (doc(), *c).file; f.isNotEmpty() && ! soundFile (f).existsAsFile())
                    return false;
    return true;
}

//==============================================================================
/** Copies files into the shared folder off the message thread, several at once, and calls back with their shared
    names: "each" after every file, "done" with those that worked. */
void Session::share (Array<File> files, std::function<void (std::map<String, ImportedProject::Shared>)> done, const String& title,
                     std::function<void (const File&, const ImportedProject::Shared&)> each, ProjectFolder::Kind kind, const String& called,
                     std::function<void (const File&)> prepare)
{
    struct Job
    {
        std::map<String, ImportedProject::Shared> result;
        int left = 0, all = 0;
    };
    auto job = std::make_shared<Job>();
    std::set<File> once (files.begin(), files.end());
    job->left = job->all = (int) once.size();
    if (once.empty())
        return done ({});
    showMessage (title + (job->all > 1 ? " 0 OF " + String (job->all) : String()), 1.0e9);

    for (auto& f : once)
        importers.addJob ([f, job, title, kind, called, prepare, project = &folder(), unpackedTo = unpacked->getFolder(), done, each, weak = WeakReference<Session> (this)]
        {
            ImportedProject::Shared r;
            if (prepare)
                prepare (f);
            if (const auto reader = aiff::open (f))
                r.seconds = (double) reader->lengthInSamples / reader->sampleRate;
            if (r.seconds > 0)
            {
                const TemporaryFile place ("");
                const auto source = aiff::usual (f, place.getFile());
                if (source.existsAsFile())
                    r.name = lossless::import (source, *project, unpackedTo, kind, called.isEmpty() && source != f ? f.getFileNameWithoutExtension() + ".wav" : called);
                if (source != f)
                    place.getFile().deleteRecursively();
            }

            MessageManager::callAsync ([f, r, job, title, done, each, weak]
            {
                auto* s = weak.get();
                if (s == nullptr)
                    return;
                if (r.name.isNotEmpty())
                {
                    s->shared->files().upload (r.name);
                    job->result[f.getFullPathName()] = r;
                    if (each)
                        each (f, r);
                }
                if (--job->left > 0)
                    return s->showMessage (title + " " + String (job->all - job->left) + " OF " + String (job->all), 1.0e9);
                s->showMessage ({});
                done (job->result);
            });
        });
}

bool Session::isSound (const File& f)       { return f.hasFileExtension ("wav;aif;aiff;aifc;flac;ogg;mp3"); }

void Session::soundsToPads (const String& rack, int note, const Array<File>& files)
{
    if (mayNot() || files.isEmpty())
        return;
    share (files, [this, rack, note, files] (auto shared)
    {
        std::vector<std::pair<String, String>> all;
        for (auto& f : files)
            if (const auto s = shared.find (f.getFullPathName()); s != shared.end())
                all.push_back ({ s->second.name, f.getFileNameWithoutExtension() });
        keepOrigins (shared);
        if (! all.empty())
            if (const auto changes = edits::samplesToPads (doc(), rack, note, all); ! changes.empty())
                perform (changes);
        tellUnread (files, shared);
    }, "LOADING THE SOUNDS");
}

void Session::soundsToLayers (const String& rack, int note, const Array<File>& files, const String& layer)
{
    if (mayNot() || files.isEmpty())
        return;
    share (files, [this, rack, note, files, layer] (auto shared)
    {
        keepOrigins (shared);
        Changes all;
        auto now = doc();
        const auto add = [&] (const Changes& c) { now.apply ({ "scratch", {}, c }); all.insert (all.end(), c.begin(), c.end()); };
        bool full = false;
        for (auto& f : files)
            if (const auto s = shared.find (f.getFullPathName()); s != shared.end())
            {
                const auto title = f.getFileNameWithoutExtension();
                if (layer.isNotEmpty())
                {
                    // the only sound of a pad gives it its name
                    auto* e = now.find (layer);
                    if (e != nullptr && e->type == "insert" && pads::layersOf (now, e->parent()).size() == 1)
                        add (edits::setSample (now, e->parent(), s->second.name, title));
                    else
                        add (edits::setLayerSound (now, layer, s->second.name, title));
                    break;
                }
                const auto there = pads::of (now, rack);
                if (there.count (note) == 0)
                    add (edits::samplesToPads (now, rack, note, { { s->second.name, title } }));
                else if (const auto c = edits::addLayer (now, there.at (note)->id, s->second.name, title); ! c.empty())
                    add (c);
                else
                    full = true;
            }
        if (! all.empty())
            perform (all);
        if (full)
            showMessage ("A PAD HAS UP TO " + String (pads::mostLayers) + " SOUNDS");
        tellUnread (files, shared);
    }, "LOADING THE SOUNDS");
}

File Session::originOf (const String& sound) const
{
    File found;
    const auto all = shared->folder().origins();
    for (auto [i, end] = all.equal_range (sound); i != end; ++i)
        if (i->second.existsAsFile())
            found = i->second;
    return found;
}

void Session::soundsOntoPads (const String& rack, const std::vector<PadFile>& sounds, const String& mergeKey, std::function<void (StringArray)> done)
{
    if (mayNot() || sounds.empty())
        return;
    Array<File> files;
    for (auto& x : sounds)
        files.addIfNotAlreadyThere (x.file);
    share (files, [this, rack, sounds, files, mergeKey, done] (auto shared)
    {
        std::vector<edits::PadSound> all;
        for (auto& x : sounds)
            if (const auto s = shared.find (x.file.getFullPathName()); s != shared.end())
                all.push_back ({ x.note, s->second.name, x.file.getFileNameWithoutExtension(), x.chokes });
        if (! all.empty())
            if (const auto changes = edits::soundsOnPads (doc(), rack, all); ! changes.empty())
                perform (changes, mergeKey);
        tellUnread (files, shared);
        if (done)
        {
            const auto there = pads::of (doc(), rack);
            StringArray missing;
            for (auto& x : sounds)
                if (shared.count (x.file.getFullPathName()) == 0 || there.count (x.note) == 0)
                    missing.addIfNotAlreadyThere (x.file.getFileName());
            done (missing);
        }
    }, "LOADING THE SOUNDS");
}

void Session::tellUnread (const Array<File>& files, const std::map<String, ImportedProject::Shared>& shared)
{
    int failed = 0, locked = 0;
    for (auto& f : files)
        if (shared.count (f.getFullPathName()) == 0)
            ++(aiff::isProtected (f) ? locked : failed);
    if (locked > 0)
        showMessage (String (locked) + " SOUND(S) OF AN ABLETON PACK ARE ENCRYPTED, ONLY LIVE OPENS THEM. EXPORT THEM THERE AS WAV", 9000);
    else if (failed > 0)
        showMessage (String (failed) + " FILE(S) COULD NOT BE READ. WAV, AIFF, FLAC, OGG AND MP3 WORK", 7000);
}

bool Session::canImport (const File& f)
{
    return isSound (f) || isMidiFile (f) || isRack (f) || ImportedProject::isProject (f);
}

void Session::importFiles (const Array<File>& files, const String& trackId, double beat)
{
    Array<File> audio;
    std::vector<MidiPart> parts;
    int failed = 0;
    for (auto& f : files)
    {
        if (ImportedProject::isProject (f))
            return importProject (f);
        if (isRack (f))
        {
            loadRack (f, doc().find (trackId) != nullptr && routing::isRack (*doc().find (trackId)) ? trackId : String());
            continue;
        }
        if (! isMidiFile (f))
        {
            audio.add (f);
            continue;
        }
        const auto read = readMidiFile (f, doc().tempo().bpmAt (beat));
        failed += read.empty() ? 1 : 0;
        parts.insert (parts.end(), read.begin(), read.end());
    }
    if (! parts.empty())
    {
        std::set<String> added;
        perform (edits::addMidiParts (doc(), parts, trackId, beat, &added));
        selectClips (added);
    }
    if (failed > 0)
        showMessage (String (failed) + " MIDI FILE(S) WITHOUT NOTES, OR THEY COULD NOT BE READ");
    if (! audio.isEmpty())
        importAudio (audio, trackId, beat);
}

void Session::importAudio (const Array<File>& files, String trackId, double beat, double bpm, Arrival arrival)
{
    share (files, [this, files, trackId, beat, bpm, arrival] (auto shared)
    {
        keepOrigins (shared);
        // Onto an audio track, one after the other. Anywhere else, a new track for each file.
        auto* target = doc().find (trackId);
        const bool ontoTrack = target != nullptr && holdsAudio (*target) && ! (doc().activePlaylist (trackId) != nullptr && doc().activePlaylist (trackId)->flag ("live")) && doc().activePlaylist (trackId) != nullptr;
        auto at = beat;
        Changes out;
        auto scratch = doc();

        for (auto& f : files)
        {
            const auto s = shared.find (f.getFullPathName());
            if (s == shared.end())
                continue;

            const auto name = f.getFileNameWithoutExtension();
            String track = trackId;
            if (! ontoTrack)
            {
                auto add = edits::addTrack (scratch, "audio", name, &track);
                scratch.apply ({ "scratch", {}, add });
                out.insert (out.end(), add.begin(), add.end());
            }
            const auto clip = newId();
            out.push_back (Change::add (clip, "audio", { { "parent", scratch.activePlaylist (track)->id }, { "name", name }, { "file", s->second.name },
                                                         { "start", at }, { "length", s->second.seconds }, { "source", s->second.seconds } }));
            if (bpm > 0)
            {
                scratch.apply ({ "scratch", {}, { out.back() } });
                const auto follow = warp::setTempo (scratch, clip, bpm);
                scratch.apply ({ "scratch", {}, follow });
                out.insert (out.end(), follow.begin(), follow.end());
            }
            if (ontoTrack)
                at = edits::secondsToBeats (doc(), edits::beatsToSeconds (doc(), at) + s->second.seconds);
        }
        perform (out, arrival.step);
        tellUnread (files, shared);
        if (arrival.done)
            arrival.done (shared.empty() ? String ("this file can't be read. WAV, AIFF, FLAC, OGG and MP3 work") : String(), {});
    });
}

void Session::addProject (const File& file)
{
    if (mayNot())
        return;
    if (ImportedProject::isProject (file))
        return importProject (file);
    auto from = std::make_shared<StoredProject>();
    if (const auto r = StoredProject::read (file, *from); r.failed())
        return showMessage (r.getErrorMessage().toUpperCase());
    edits::Wishes w;
    for (auto* t : from->doc.tracks())
        w.tracks.push_back ({ t->id, {}, {} });
    if (w.tracks.empty())
        return showMessage ("THERE ARE NO TRACKS IN THIS PROJECT");
    takeOver (from, w);
}

void Session::takeOver (std::shared_ptr<StoredProject> from, const edits::Wishes& wishes)
{
    if (mayNot())
        return;
    Array<File> sounds;
    auto names = std::make_shared<std::map<String, String>>();
    auto sources = std::make_shared<std::map<String, String>>();       // path -> name there
    int missing = 0;
    for (auto& name : edits::filesFor (from->doc, wishes.tracks))
    {
        const auto i = from->files.find (name);
        if (folder().isHere (name))
            continue;
        if (i == from->files.end())
            ++missing;
        else if (name.endsWith (".state"))
            (*names)[name] = client().addFile (i->second, ProjectFolder::Kind::plugins, i->second.getFileName());
        else
        {
            sounds.add (i->second);
            (*sources)[i->second.getFullPathName()] = name;
        }
    }
    share (sounds, [this, from, wishes, names, sources, missing] (auto shared) mutable
    {
        for (auto& [path, name] : *sources)
            if (const auto s = shared.find (path); s != shared.end())
                (*names)[name] = s->second.name;
            else
                ++missing;
        std::erase_if (*names, [] (auto& n) { return n.second.isEmpty(); });
        perform (edits::takeOver (doc(), from->doc, wishes, *names));
        showMessage (missing > 0 ? String (missing) + " FILE(S) ARE MISSING IN THE FOLDER OF THAT PROJECT"
                                 : "IMPORTED " + String ((int) wishes.tracks.size()) + " TRACK(S) FROM " + from->file.getFileNameWithoutExtension().toUpperCase());
    }, "IMPORTING FROM " + from->file.getFileNameWithoutExtension().toUpperCase() + ":");
}

bool Session::canOpen (const File& f)       { return f.hasFileExtension (ProjectFolder::extension) || ImportedProject::isProject (f); }

bool Session::isStereo (const String& trackId)
{
    for (auto* p : doc().playlistsOf (trackId))
        for (auto* c : doc().childrenOfType (p->id, "audio"))
            if (auto* r = c->num ("side") == 0 ? samplesOf (c->str ("file")) : nullptr; r != nullptr && r->numChannels > 1)
                return true;
    return false;
}

void Session::splitToMono (const std::vector<String>& tracks)
{
    const auto step = "split " + newId();
    for (auto& id : tracks)
    {
        if (! isStereo (id))
            continue;
        std::set<String> mono;
        for (auto& f : edits::filesOf (doc(), id))
            if (auto* r = samplesOf (f); r != nullptr && r->numChannels < 2)
                mono.insert (f);
        perform (edits::splitToMono (doc(), id, mono), step);
    }
}

/** A plugin of another program's project: the same one here if possible, with its settings. */
std::unique_ptr<PluginDescription> Session::successorOf (const ImportedProject::Plugin& p) const
{
    if (p.native || p.format == "VST3" || p.format == "JS")
        return {};
    const auto all = plugins->all();
    auto same = all.end();
    for (auto i = all.begin(); i != all.end(); ++i)
    {
        if (p.uid != 0 && i->ref.uid == p.uid)
            return plugins->find (i->ref);
        if (ImportedProject::Plugin::isSameName (i->ref.name, p.name) && (same == all.end() || (i->ref.instrument == p.instrument && same->ref.instrument != p.instrument)))
            same = i;
    }
    return same != all.end() ? plugins->find (same->ref) : nullptr;
}

ImportedProject::Insert Session::insertFor (const ImportedProject::Plugin& p)
{
    if (p.format != "VST3")
    {
        const auto same = successorOf (p);
        if (p.native)
            return { {}, {}, p.name + ": exists only in " + p.format };
        if (same == nullptr)
            return { {}, {}, p.name + ": " + p.format + ", and TORCH plays VST3" };
        const PluginRef ref { same->uniqueId, same->name, same->isInstrument };
        if (! p.carried.isEmpty())
            return { ref.toString(), shared->addState (p.carried, ref.name), {} };
        return { ref.toString(), {}, p.name + ": was " + p.format + ". The VST3 is there instead, with its basic settings" + (p.old.isEmpty() ? "" : ", it did not take the old ones") };
    }

    PluginRef ref { p.uid, p.name, p.instrument };
    String note;
    if (const auto here = plugins->find (ref))
        ref = { here->uniqueId, here->name, here->isInstrument };
    else if (! plugins->isScanning())
        note = p.name + ": not on this computer. Its place and settings are kept";

    ImportedProject::Insert out { ref.toString(), {}, note };
    if (p.readable)
        out.state = shared->addState (vst3State (p.component, p.controller), ref.name);
    if (out.state.isEmpty())
        out.note = p.name + ": its settings could not be read";
    return out;
}

/** A list that can be longer than the window. */
void Session::showReport (const String& title, const String& text, const StringArray& lines)
{
    auto* list = new TextEditor();
    list->setMultiLine (true);
    list->setReadOnly (true);
    list->setCaretVisible (false);
    list->setFont (look::font (13.0f, false));
    list->setText (lines.joinIntoString ("\n"));
    list->setSize (640, jlimit (90, 360, 24 + 20 * lines.size()));
    auto* w = new AlertWindow (title, text, MessageBoxIconType::NoIcon);
    if (! lines.isEmpty())
        w->addCustomComponent (list);
    w->addButton ("OK", 0, KeyPress (KeyPress::returnKey), KeyPress (KeyPress::escapeKey));
    w->enterModalState (true, ModalCallbackFunction::create ([keep = std::shared_ptr<TextEditor> (list)] (int) {}), true);
}

void Session::importProject (const File& file, Arrival arrival)
{
    const auto failed = [&] (const String& text)
    {
        showMessage (text);
        if (arrival.done)
            arrival.done (text.toLowerCase(), {});
    };
    const auto program = ImportedProject::programOf (file);
    auto p = std::make_shared<ImportedProject>();
    if (! ImportedProject::read (file, *p))
        return failed ("THIS " + program.toUpperCase() + " PROJECT CANNOT BE READ" + (file.hasFileExtension ("ptx") ? ". PRO TOOLS 10 AND LATER WORK" : ""));
    if (p->tracks.empty())
        return failed ("THERE ARE NO TRACKS IN THIS " + program.toUpperCase() + " PROJECT");
    carryOver (p, program, {}, arrival);
}

/** With "rack", the pads of the first track take the place of those there. */
void Session::carryOver (std::shared_ptr<ImportedProject> p, const String& program, const String& rack, Arrival arrival)
{
    if (carrying != nullptr)
    {
        showMessage ("ANOTHER IMPORT IS STILL RUNNING");
        if (arrival.done)
            arrival.done ("another import is still running", {});
        return;
    }

    // settings of VST2 plugins become those of their VST3 first, and automated knobs are looked up
    std::vector<CarryOver::Order> orders;
    auto slots = std::make_shared<std::vector<ImportedProject::Plugin*>>();
    const auto collect = [&] (std::vector<ImportedProject::Plugin>& chain)
    {
        for (auto& x : chain)
            if (! x.old.isEmpty() || x.asksForKnobs())
                if (const auto here = x.format == "VST3" ? plugins->find ({ x.uid, x.name, x.instrument }) : successorOf (x))
                {
                    orders.push_back ({ *here, x.old, {}, {} });
                    slots->push_back (&x);
                }
    };
    for (auto& t : p->tracks)
    {
        collect (t.plugins);
        for (auto& pad : t.pads)
            collect (pad.plugins);
    }
    collect (p->masterPlugins);
    if (orders.empty())
        return addImported (p, program, rack, arrival);
    showMessage ("TAKING OVER PLUGIN SETTINGS...");
    carrying = std::make_unique<CarryOver> (std::move (orders), [this] (int done, int all)
    {
        showMessage ("TAKING OVER PLUGIN SETTINGS " + String (done) + "/" + String (all));
    },
    [this, p, slots, program, rack, arrival] (std::vector<CarryOver::Order>& ready)
    {
        for (size_t i = 0; i < ready.size(); ++i)
        {
            (*slots)[i]->carried = std::move (ready[i].state);
            (*slots)[i]->knobs = std::move (ready[i].knobs);
        }
        const auto keepProject = p;             // what was captured goes away with the object
        const auto keepProgram = program, keepRack = rack;
        const auto keepArrival = arrival;
        auto* const session = this;
        carrying.reset();
        session->addImported (keepProject, keepProgram, keepRack, keepArrival);
    });
}

void Session::addImported (std::shared_ptr<ImportedProject> p, const String& program, const String& rack, Arrival arrival)
{
    // The tracks are there at once, and every file's clips as soon as it has been copied. All of it is one step for undo.
    const auto step = arrival.step.isNotEmpty() ? arrival.step : "import " + newId();
    auto places = std::make_shared<ImportedProject::Places>();
    const auto tracks = p->tracksFor (doc(), *places, [this] (auto& x) { return insertFor (x); }, &p->skipped);
    perform (rack.isNotEmpty() ? edits::intoRack (doc(), tracks, rack) : tracks, step);
    connectImported (*places);

    Array<File> files;
    for (auto& f : p->files())
        files.add (f);

    // a big project has hundreds of files: their clips come in groups
    struct Waiting { Changes changes; uint32 since = 0; };
    auto waiting = std::make_shared<Waiting>();

    share (files, [this, p, program, waiting, step, rack, arrival] (auto shared)
    {
        perform (std::exchange (waiting->changes, {}), step);
        keepOrigins (shared);
        for (auto& [path, sides] : p->joined)
            File (path).deleteFile();
        auto left = p->skipped;
        for (auto& f : p->files())
            if (shared.count (f.getFullPathName()) == 0)
                left.add (f.getFileName() + ": cannot be read" + (program == "Ableton Live" && f.hasFileExtension ("aif;aiff") ? ". Sounds from Ableton's own packs are often protected, and only Live opens them. Freeze and flatten the track there, or export it" : ""));
        const auto pads = p->tracks.size() == 1 ? p->tracks.front().pads.size() : 0;
        showMessage (rack.isNotEmpty() || (pads > 0 && p->numItems() == 0) ? "LOADED " + p->tracks.front().name.toUpperCase() + " WITH " + String ((int) pads) + " PADS"
                                                                          : "IMPORTED " + String ((int) p->tracks.size()) + " TRACKS WITH " + String (p->numItems()) + " CLIPS");
        if (arrival.done)
            arrival.done ({}, left);
        else if (! left.isEmpty())
            showReport (program + " import", (rack.isNotEmpty() ? "Loaded " + p->tracks.front().name : "Imported " + String ((int) p->tracks.size()) + (p->tracks.size() == 1 ? " track" : " tracks")) + ". Not everything could be taken over as it was:", left);
    }, "IMPORTING THE " + program.toUpperCase() + " PROJECT:", [this, p, places, step, waiting] (auto& sound, auto& shared)
    {
        for (auto& c : p->clipsOf (sound, shared, *places))
            waiting->changes.push_back (c);
        if (const auto now = Time::getMillisecondCounter(); now - waiting->since > 1500)
        {
            perform (std::exchange (waiting->changes, {}), step);
            waiting->since = Time::getMillisecondCounter();
        }
    },
       ProjectFolder::Kind::audio, {}, [p] (auto& sound) { p->prepare (sound); });
}

double Session::lengthInSeconds() const
{
    double end = 0;
    for (auto& [id, e] : doc().all())
        if (e.type == "audio" || e.type == "midi")
            end = jmax (end, edits::spanOf (doc(), e).end);
    return end;
}

String Session::startRender (RenderJob::Order order, std::function<void (const std::vector<RenderJob::Outcome>&)> done)
{
    if (rendering != nullptr)
        return "Another render is still running";
    if (! isAllHere())
        return "Some audio is not ready yet. Try again in a moment";
    if (recordWanted || audio->isRecording())
        return "Not while recording";
    if (! follows() && isPlaying())
        stop();                     // the others go on playing, and I join in again afterwards
    if (audio->isPlaying())
        audio->stop();
    sync();
    rendering = std::make_unique<RenderJob> (*audio, doc(), std::move (order), [this, done = std::move (done)] (auto& results)
    {
        const auto tell = done;     // it goes away with the job
        const auto all = results;
        stopRender();
        tell (all);
    });
    sendChangeMessage();
    return {};
}

void Session::stopRender()
{
    if (rendering == nullptr)
        return;
    rendering.reset();
    audio->setSolo (solo);
    sync();
    updateEngineTransport();
    sendChangeMessage();
}

void Session::exportAaf (const File& f)
{
    if (! isAllHere())
        return showMessage ("SOME AUDIO IS NOT READY YET. TRY AGAIN IN A MOMENT");
    if (isPlaying())
        stop();

    f.getParentDirectory().createDirectory();
    aaf::Input input;
    input.fileFor = [this] (const String& n) { return soundFile (n); };
    OwnedArray<TemporaryFile> rendered;
    for (auto* t : doc().tracks())
        if (t->str ("kind") == "midi" && ! doc().childrenOfType (t->id, "midi").empty())
        {
            auto* file = rendered.add (new TemporaryFile (".wav"));
            if (! audio->render (file->getFile(), lengthInSeconds() + 1.0, t->id))
                return showMessage ("EXPORT FAILED. " + t->str ("name").toUpperCase() + " COULD NOT BE TURNED INTO SOUND");
            input.rendered[t->id] = file->getFile();
        }
    const auto error = aaf::write (doc(), input, f.withFileExtension ("aaf"));
    showMessage (error.isEmpty() ? "EXPORTED " + f.withFileExtension ("aaf").getFileName().toUpperCase() : error);
}

/** Reads the waves that nobody has looked at yet, one after the other, while the disk has nothing better to do. */
void Session::prepareWaves()
{
    const auto now = monotonicMs();
    if (wavesReady || now < nextWave || isPlaying() || rendering != nullptr)
        return;
    nextWave = now + 100;
    if (waves.isBusy())
        return;
    bool waiting = false;
    for (auto& [id, e] : doc().all())
        if (const auto file = e.type == "audio" ? e.str ("file") : String(); file.isNotEmpty() && ! waves.has (file))
        {
            if (auto* w = waveFor (file); w != nullptr && ! w->isReady())
                return;
            waiting = waiting || ! waves.has (file);     // the file is still on its way
        }
    wavesReady = ! waiting;
    if (waiting)
        nextWave = now + 2000;
}

const Wave* Session::waveFor (const String& file)
{
    // with what was drawn in it, as soon as that copy is there and has been read
    if (const auto drawn = draw::soundOf (doc(), file); drawn != file)
        if (auto* w = waveOf (drawn, soundFile (drawn)); w != nullptr && w->isReady())
            return w;
    return waveOf (file, shared->files().fileFor (file));
}

const Wave* Session::waveOf (const String& name, const File& source)
{
    // of the copies with drawings only the newest is of any use
    if (! waves.has (name) && draw::isDrawn (name))
    {
        std::set<String> used { name };
        for (auto& [id, e] : doc().all())
            if (e.type == "stroke")
                used.insert (draw::soundOf (doc(), e.str ("file")));
        waves.forget ([&] (const String& n) { return draw::isDrawn (n) && used.count (n) == 0; });
    }
    return waves.get (name, source);
}

void Session::setPencil (Pencil p)
{
    pencil = p;
    if (p != Pencil::off && p != lastPencil)
        setPreference ("pencil", String ((int) (lastPencil = p)));
    sendChangeMessage();
}

void Session::setLanePencil (Pencil p)
{
    if (p != Pencil::off)
        setPreference ("lanePencil", String ((int) (lanePencil = p)));
    sendChangeMessage();
}

AudioFormatReader* Session::samplesOf (const String& file)
{
    if (auto i = readers.find (file); i != readers.end())
        return i->second.get();
    const auto source = soundFile (file);
    if (file.isEmpty() || ! source.existsAsFile())
        return nullptr;
    std::unique_ptr<AudioFormatReader> reader (formats.createReaderFor (source));
    if (reader == nullptr || reader->sampleRate <= 0)
        return nullptr;
    if (readers.size() > 20)            // files stay open only while they are looked at
        readers.clear();
    return (readers[file] = std::move (reader)).get();
}

const std::vector<draw::Stroke>& Session::strokesIn (const String& file)
{
    static const std::vector<draw::Stroke> none;
    const auto name = draw::soundOf (doc(), file);
    if (name == file)
        return none;
    if (auto i = strokes.find (name); i != strokes.end())
        return i->second;
    if (strokes.size() > 50)
        strokes.clear();
    return strokes[name] = draw::strokesOf (doc(), file);
}

void Session::drawSamples (const String& file, const draw::Stroke& stroke)
{
    // an ARA plugin remembers what was done to a file by the name of the file, and the copy has another one
    for (auto& [id, e] : doc().all())
        if (e.type == "audio" && e.str ("file") == file)
            if (auto* playlist = doc().find (e.parent()))
                for (auto* i : doc().insertsOf (playlist->parent()))
                    if (audio->isAra (i->id))
                        return showMessage ("NOT WHILE AN ARA PLUGIN WORKS WITH THIS SOUND: ITS EDITS WOULD BE LOST");
    perform (draw::add (doc(), file, stroke));
}

//==============================================================================
void Session::sync()
{
    warper->follow (doc());
    if (rendering == nullptr)
        audio->sync (doc());
}

const Entity* Session::selectedAudio() const
{
    auto* c = doc().find (selectedClip);
    return c != nullptr && c->type == "audio" ? c : nullptr;
}

void Session::showClipEq (bool show)
{
    clipEqShown = show;
    sendChangeMessage();
}

void Session::performWarp (const Changes& c, const String& mergeKey)    { perform (edits::forPartners (doc(), c), mergeKey); }

bool Session::isWarpReady (const Entity& c) const
{
    return ! warp::needsRecipe (doc(), c) || warper->get (warp::recipeOf (doc(), c).name()).existsAsFile();
}

void Session::detectTempo (const String& id)
{
    auto* c = doc().find (id);
    if (c == nullptr)
        return;
    const auto file = soundFile (c->str ("file"));
    if (! file.existsAsFile())
        return showMessage ("THIS SOUND IS NOT HERE YET. TRY AGAIN IN A MOMENT");
    showMessage ("LISTENING FOR THE TEMPO...", 1.0e9);
    const auto from = c->num ("offset"), to = from + c->num ("length");
    importers.addJob ([file, id, from, to, weak = WeakReference<Session> (this)]
    {
        const auto bpm = warp::findTempo (file, from, to);
        MessageManager::callAsync ([weak, id, bpm]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;
            if (bpm <= 0)
                return s->showMessage ("NO CLEAR BEAT IN THIS CLIP. TYPE ITS TEMPO INSTEAD");
            s->performWarp (warp::setTempo (s->doc(), id, bpm));
            s->showMessage ("THIS CLIP WAS MADE AT " + String (bpm, 2) + " BPM. HALF OR DOUBLE: CLIP MENU", 8000);
        });
    });
}

midi::Quantise Session::quantiseSettings() const
{
    midi::Quantise q;
    const auto v = JSON::parse (preference ("quantise"));
    if (! v.isObject())
        return q;
    q.step = jlimit (0.015625, 4.0, (double) v["step"]);
    q.strength = jlimit (0.0, 1.0, (double) v["strength"]);
    q.swing = jlimit (0.0, 1.0, (double) v["swing"]);
    q.starts = v["starts"];
    q.ends = v["ends"];
    return q;
}

void Session::setQuantiseSettings (const midi::Quantise& q)
{
    setPreference ("quantise", JSON::toString (message ("quantise", { { "step", q.step }, { "strength", q.strength }, { "swing", q.swing }, { "starts", q.starts }, { "ends", q.ends } }), true));
}

void Session::quantiseClips (const std::set<String>& clips)
{
    perform (midi::quantise (doc(), midi::notesIn (doc(), clips), quantiseSettings()));
    for (auto& id : clips)
        if (auto* c = doc().find (id); c != nullptr && c->type == "audio" && gridStep() > 0)
            quantiseClip (id);
}

void Session::quantiseClip (const String& id)
{
    auto* c = doc().find (id);
    if (c == nullptr)
        return;
    if (gridStep() <= 0)
        return showMessage ("CHOOSE A GRID FIRST");
    const auto file = soundFile (c->str ("file"));
    if (! file.existsAsFile())
        return showMessage ("THIS SOUND IS NOT HERE YET. TRY AGAIN IN A MOMENT");
    showMessage ("LOOKING FOR HITS...", 1.0e9);
    importers.addJob ([file, id, weak = WeakReference<Session> (this)]
    {
        const auto hits = warp::findHits (file);
        MessageManager::callAsync ([weak, id, hits]
        {
            auto* s = weak.get();
            if (s == nullptr)
                return;
            // warp on and the pins are one step for undo
            const auto step = "quantise " + newId();
            s->performWarp (warp::setOn (s->doc(), id, true), step);
            const auto c = warp::quantise (s->doc(), id, hits, s->gridStep());
            s->performWarp (c, step);
            s->showMessage (c.empty() ? "NO HITS IN THIS CLIP" : "HITS MOVED TO THE GRID");
        });
    });
}

//==============================================================================
void Session::copyLine()
{
    lineClipboard = automation::copy (doc(), lineRange.target, lineRange.from, lineRange.to);
    lastLine = lineRange.target;
    if (lineClipboard.isEmpty())
        showMessage ("THERE IS NO AUTOMATION TO COPY HERE");
}

void Session::deleteLine()
{
    perform (automation::remove (doc(), lineRange.target, lineRange.from, lineRange.to));
}

void Session::pasteLine (const automation::Target& t, double beat)
{
    if (doc().find (t.parent) == nullptr || lineClipboard.isEmpty())
        return;
    perform (automation::paste (doc(), t, lineClipboard, beat, audio->restingValue (doc(), t)));
    lastLine = t;
    lineRange = { t, beat, beat + lineClipboard.length };
    sendChangeMessage();
}

void Session::deleteSelection()
{
    if (! lineRange.isEmpty())
        return deleteLine();
    if (const auto [first, second] = std::exchange (selectedCross, {}); first.isNotEmpty() && range.isEmpty())
        return perform (edits::forPartners (doc(), edits::removeCross (doc(), first, second)));
    Changes all;
    if (! range.isEmpty())
    {
        for (auto& lane : rangeLanes())
            for (auto& c : edits::clearLane (doc(), lane, range.seconds))
                all.push_back (c);
    }
    else
    {
        for (auto& id : selectedClips)
            if (doc().find (id) != nullptr)
                all.push_back (Change::del (id));
        all = edits::forGroup (doc(), all);
    }
    perform (all);
}

void Session::cutSelection()
{
    copySelection();
    deleteSelection();
}

void Session::splitAtCursor()
{
    auto scratch = doc();
    Changes all;
    const auto also = [&] (Changes c)
    {
        scratch.apply ({ "scratch", {}, c });
        all.insert (all.end(), c.begin(), c.end());
    };

    if (! range.isEmpty())
    {
        // cut out the selected piece: a split at both edges
        for (auto& lane : rangeLanes())
            for (auto at : { range.seconds.start, range.seconds.end })
                also (edits::cutLane (scratch, lane, edits::secondsToBeats (scratch, at)));
    }
    else
    {
        auto clips = selectedClips;
        for (auto& id : selectedClips)
            if (auto* c = doc().find (id))
            {
                for (auto& other : routing::partners (doc(), id))
                    clips.insert (other);
                if (const auto s = edits::spanOf (doc(), *c), at = edits::Span { edits::beatsToSeconds (doc(), editBeat()), 0 }; at.start > s.start && at.start < s.end)
                    for (auto& lane : edits::lanesWithout (doc(), id))
                        also (edits::cutLane (scratch, lane, editBeat()));
            }
        for (auto& id : clips)
            also (edits::split (scratch, id, editBeat()));
    }
    perform (all);
}

void Session::copySelection()
{
    if (! lineRange.isEmpty())
        return copyLine();
    auto scratch = doc();
    const auto clips = range.isEmpty() ? edits::withMates (scratch, selectedClips) : std::set<String>();
    auto b = range.isEmpty() ? edits::copyClips (scratch, clips, trackOrder()) : edits::copyRange (doc(), rangeLanes(), range.seconds, trackOrder());
    if (b.isEmpty())
        return;
    clipboard = std::move (b);
    lineClipboard = {};
}

void Session::duplicateSelection (int times)
{
    // right behind itself, and then it is the copies that are selected
    const auto order = trackOrder();
    const bool wasRange = ! range.isEmpty();
    auto cut = doc();
    const auto clips = wasRange ? std::set<String>() : edits::withMates (cut, selectedClips);
    const auto lanes = rangeLanes();
    const auto block = wasRange ? edits::copyRange (doc(), lanes, range.seconds, order) : edits::copyClips (cut, clips, order);
    const auto where = wasRange ? range.seconds : edits::extentOf (doc(), selectedClips);
    std::set<String> tracks, added;
    if (wasRange)
        for (auto& lane : lanes)
            tracks.insert (edits::trackOf (doc(), lane));
    else
        for (auto& id : clips)
            if (auto* c = cut.find (id))
                tracks.insert (edits::trackOf (cut, c->parent()));
    const auto first = std::find_if (order.begin(), order.end(), [&] (auto& t) { return tracks.count (t) != 0; });
    if (first == order.end() || block.isEmpty())
        return;
    auto scratch = doc();
    Changes all;
    const auto from = edits::secondsToBeats (doc(), where.start), to = edits::secondsToBeats (doc(), where.end);
    for (int i = 0; i < times; ++i)
    {
        std::set<String> now;
        const auto c = edits::paste (scratch, block, *first, to + i * (to - from), order, &now);
        scratch.apply ({ "scratch", {}, c });
        all.insert (all.end(), c.begin(), c.end());
        added.insert (now.begin(), now.end());
    }
    perform (all);
    if (wasRange)
        range.seconds = { where.end, edits::beatsToSeconds (doc(), to + times * (to - from)) };
    else
        selectClips (added);
    sendChangeMessage();
}

//==============================================================================
std::vector<String> Session::lanesOfTracks() const
{
    std::vector<String> out;
    for (auto& t : selectedTracks.empty() ? std::set<String> { selectedTrack } : selectedTracks)
        if (doc().find (t) != nullptr)
        {
            auto* list = doc().activePlaylist (t);
            out.push_back (list != nullptr ? list->id : t);
        }
    return out;
}

std::set<String> Session::clipsAtCursor (double beat) const
{
    const auto isHere = [&] (const Entity& c)
    {
        return (c.type == "audio" || c.type == "midi") && c.num ("start") < beat - 1.0e-6 && edits::secondsToBeats (doc(), edits::spanOf (doc(), c).end) > beat + 1.0e-6;
    };
    std::set<String> out;
    if (range.isEmpty())
        for (auto& id : selectedClips)
            if (auto* c = doc().find (id); c != nullptr && isHere (*c))
                out.insert (id);
    if (out.empty())
        for (auto& lane : range.isEmpty() ? lanesOfTracks() : rangeLanes())
            for (auto* c : doc().childrenOf (lane))
                if (isHere (*c))
                    out.insert (c->id);
    return out;
}

void Session::trimToCursor (bool end)
{
    const auto at = range.isEmpty() ? editBeat() : edits::secondsToBeats (doc(), end ? range.seconds.end : range.seconds.start);
    Changes all;
    for (auto& id : clipsAtCursor (at))
    {
        auto* c = doc().find (id);
        const auto c1 = edits::trim (doc(), id, end ? c->num ("start") : at, end ? at : edits::secondsToBeats (doc(), edits::spanOf (doc(), *c).end));
        all.insert (all.end(), c1.begin(), c1.end());
    }
    if (all.empty())
        return showMessage ("PUT THE PLAYHEAD INSIDE A CLIP");
    perform (edits::forGroup (doc(), all));
}

void Session::fadeToCursor (bool out)
{
    const auto at = range.isEmpty() ? editBeat() : edits::secondsToBeats (doc(), out ? range.seconds.start : range.seconds.end);
    Changes all;
    for (auto& id : clipsAtCursor (at))
        if (auto* c = doc().find (id); c->type == "audio")
        {
            const auto time = warp::timeOfBeat (doc(), *c, at) - c->num ("offset"), length = c->num ("length");
            if (out)    all.push_back (Change::set (id, { { "fadeOut", length - time }, { "fadeIn", jmin (c->num ("fadeIn"), time) } }));
            else        all.push_back (Change::set (id, { { "fadeIn", time }, { "fadeOut", jmin (c->num ("fadeOut"), length - time) } }));
        }
    if (all.empty())
        return showMessage ("PUT THE PLAYHEAD INSIDE AN AUDIO CLIP");
    perform (edits::forPartners (doc(), all));
}

void Session::fadeSelection()
{
    Changes all;
    if (! range.isEmpty())
        for (auto& lane : rangeLanes())
        {
            const auto c = edits::fadeRange (doc(), lane, range.seconds);
            all.insert (all.end(), c.begin(), c.end());
        }
    if (all.empty())
        return showMessage ("SELECT A RANGE ACROSS THE EDGE OF A CLIP TO FADE IT");
    perform (all);
}

void Session::healSelection()
{
    auto clips = selectedClips;
    if (! range.isEmpty())
    {
        clips.clear();
        for (auto& lane : rangeLanes())
            for (auto* c : doc().childrenOf (lane))
                if (c->type == "audio" || c->type == "midi")
                    if (const auto s = edits::spanOf (doc(), *c); s.end > range.seconds.start - 1.0e-6 && s.start < range.seconds.end + 1.0e-6)
                        clips.insert (c->id);
    }
    else if (clips.size() == 1)
    {
        // the cut that is nearest is the one at its edges
        auto* one = doc().find (*clips.begin());
        if (one != nullptr)
            for (auto* c : doc().childrenOf (one->parent()))
                if ((c->type == "audio" || c->type == "midi") && (std::abs (edits::secondsToBeats (doc(), edits::spanOf (doc(), *c).end) - one->num ("start")) < 1.0e-4
                                                                  || std::abs (edits::secondsToBeats (doc(), edits::spanOf (doc(), *one).end) - c->num ("start")) < 1.0e-4))
                    clips.insert (c->id);
    }
    if (range.isEmpty())
        for (auto& id : std::set<String> (clips))
            for (auto& other : routing::partners (doc(), id))
                clips.insert (other);
    const auto all = edits::heal (doc(), clips);
    if (all.empty())
        return showMessage ("NOTHING TO JOIN: ONLY PIECES OF THE SAME CLIP FIT TOGETHER");
    perform (all);
    std::set<String> left;
    for (auto& id : selectedClips)
        if (doc().find (id) != nullptr)
            left.insert (id);
    if (range.isEmpty() && left != selectedClips)
    {
        if (left.empty())
            for (auto& c : all)
                if (c.kind == Change::Kind::set && doc().find (c.id) != nullptr && doc().find (c.id)->type != "note")
                    left.insert (c.id);
        selectClips (left);
    }
}

double Session::nudgeStep (bool larger) const
{
    if (gridStep() <= 0)
        return (larger ? 0.1 : 0.01) * doc().tempo().bpmAt (getBeat()) / 60;       // hundredths of a second
    if (! larger)
        return gridStep();
    for (auto& column : gridChoices())
        for (size_t i = 0; i < column.size(); ++i)
            if (std::abs (column[i].beats - grid) < 1.0e-6)
                return i == 0 || column[i - 1].beats < 0 ? edits::barLength (doc()) * (i == 0 ? 4 : 1) : column[i - 1].beats;
    return 4 * gridStep();
}

void Session::nudge (int direction, bool larger)
{
    auto by = direction * nudgeStep (larger);
    if (! range.isEmpty())
    {
        const auto from = edits::secondsToBeats (doc(), range.seconds.start), to = edits::secondsToBeats (doc(), range.seconds.end);
        by = jmax (by, -from);
        range.seconds = { edits::beatsToSeconds (doc(), from + by), edits::beatsToSeconds (doc(), to + by) };
        locate (from + by);
        return sendChangeMessage();
    }
    for (auto& id : selectedClips)
        if (auto* c = doc().find (id))
            by = jmax (by, -c->num ("start"));
    Changes all;
    for (auto& id : selectedClips)
        if (auto* c = doc().find (id))
            all.push_back (Change::set (id, { { "start", c->num ("start") + by } }));
    if (all.empty())
        return locate (jmax (0.0, getBeat() + by));
    all = edits::forPartners (doc(), all);
    perform (edits::placeOver (doc(), all, edits::movedBy (all)));
}

void Session::goToEdge (int direction)
{
    if (const auto at = edits::nextEdge (doc(), lanesOfTracks(), getBeat(), direction))
        locate (*at);
    else if (direction < 0)
        locate (0);
}

void Session::moveSelectionToTrack (int direction)
{
    const auto order = trackOrder();
    const auto next = [&] (const String& track) -> String
    {
        const auto it = std::find (order.begin(), order.end(), track);
        const auto to = it == order.end() ? -1 : (int) (it - order.begin()) + direction;
        return isPositiveAndBelow (to, (int) order.size()) ? order[(size_t) to] : String();
    };
    if (order.empty())
        return;
    const auto to = next (selectedTrack);
    if (to.isEmpty() && std::find (order.begin(), order.end(), selectedTrack) != order.end())
        return;
    std::vector<String> lanes;
    for (auto& lane : range.lanes)
    {
        const auto t = next (edits::trackOf (doc(), lane));
        if (t.isEmpty())
            return;
        auto* list = doc().activePlaylist (t);
        lanes.push_back (list != nullptr ? list->id : t);
    }
    range.lanes = lanes;
    select (to.isEmpty() ? order.front() : to, {});
}

void Session::goToEnd()         { locate (edits::secondsToBeats (doc(), lengthInSeconds())); }

void Session::paste()
{
    if (hasCopiedLine())
    {
        if (const auto to = lineUnderMouse ? lineUnderMouse : lastLine)
            pasteLine (*to, snap (editBeat()));
        return;
    }
    pasteClips();
}

void Session::pasteClips()
{
    if (clipboard.isEmpty())
        return;
    std::set<String> added;
    perform (edits::paste (doc(), clipboard, selectedTrack, snap (editBeat()), trackOrder(), &added));
    if (added.empty())
        return showMessage ("SELECT A TRACK OF THE SAME KIND TO PASTE ON");
    selectClips (added);
}

void Session::showMessage (const String& m, double forMs)
{
    notice = m;
    noticeUntil = monotonicMs() + forMs;
    sendChangeMessage();
}

String Session::getMessage() const
{
    return notice.isEmpty() && plugins->isScanning() ? plugins->getProgress() : notice;
}

void Session::setVoice (bool on)
{
    if (on && shared->isHushed())
        return showMessage ("THE VOICE CHAT OPENS AGAIN IN A MOMENT");
    if (on && ! allowsTalk ([this] { setVoice (true); }))
        return;
    if (on)
    {
        if (! talk->isRunning())
            withVoiceDevice ([this]
            {
                const auto error = talk->start (voiceDevice().get(), shared->myId());
                if (error.isNotEmpty())
                    showMessage ("VOICE: " + error.toUpperCase());
                sendChangeMessage();
            });
    }
    else
    {
        saveDevices();
        talk->stop();
    }
    sendChangeMessage();
}

/** Tries the device in a second copy of TORCH first: a broken driver must not take the song with it. */
void Session::withVoiceDevice (std::function<void()> then)
{
    if (talk->isOpen())
        return then();
    if (std::exchange (checkingVoice, true))
        return;
    DeviceGuard::Pair p;
    if (const auto xml = voiceDevice())
    {
        const auto both = xml->getStringAttribute ("audioDeviceName");
        p = { xml->getStringAttribute ("deviceType"), xml->getStringAttribute ("audioOutputDeviceName", both), xml->getStringAttribute ("audioInputDeviceName", both) };
    }
    DeviceGuard::get().check (p, [weak = WeakReference<Session> (this), then = std::move (then)] (bool good)
    {
        if (weak == nullptr)
            return;
        weak->checkingVoice = false;
        if (good)
            return then();
        weak->showMessage ("VOICE: DRIVER ERROR. " + leftOutDevices().toUpperCase() + " DOES NOT WORK AND IS LEFT OUT. CHOOSE ANOTHER ONE IN SETTINGS > AUDIO DEVICES", 12000);
    });
    sendChangeMessage();
}

String Session::leftOutDevices()
{
    StringArray names;
    for (auto& d : DeviceGuard::get().leftOut())
        names.addIfNotAlreadyThere (d.name.isNotEmpty() ? d.name : d.type);
    return names.joinIntoString (", ");
}

/** A folder of its own for a file that is only needed until it is in the project. */
static const String passingName ("Torch chat ");

static File passingFile (const String& name)
{
    const auto folder = File::getSpecialLocation (File::tempDirectory).getChildFile (passingName + newId());
    folder.createDirectory();
    return folder.getChildFile (name);
}

static void removePassing (const File& f)
{
    if (const auto folder = f.getParentDirectory(); f != File() && folder.getFileName().startsWith (passingName))
        folder.deleteRecursively();
}

void Session::sendInChat (const Image& picture)
{
    const auto file = passingFile ("Picture " + Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S") + ".png");
    bool written = false;
    if (FileOutputStream out (file); out.openedOk())
        written = PNGImageFormat().writeImageToStream (picture, out);
    if (written)
        return sendInChat ({ file }, true);
    removePassing (file);
    showMessage ("COULD NOT SAVE THE PICTURE");
}

void Session::sendFromWeb (const String& address, std::function<void()> otherwise)
{
    showMessage ("GETTING IT FROM THE INTERNET...");
    importers.addJob ([address, otherwise, weak = WeakReference<Session> (this)]
    {
        constexpr int64 largest = 200 << 20;
        static const std::map<String, String> endings { { "image/gif", "gif" }, { "image/png", "png" }, { "image/jpeg", "jpg" }, { "image/webp", "webp" }, { "image/bmp", "bmp" },
                                                        { "video/mp4", "mp4" }, { "video/webm", "webm" }, { "video/quicktime", "mov" },
                                                        { "audio/mpeg", "mp3" }, { "audio/mp4", "m4a" }, { "audio/wav", "wav" }, { "audio/x-wav", "wav" }, { "audio/wave", "wav" },
                                                        { "audio/flac", "flac" }, { "audio/x-flac", "flac" }, { "audio/ogg", "ogg" } };
        const URL url (address);
        StringPairArray headers;
        File file;
        if (auto in = url.createInputStream (URL::InputStreamOptions (URL::ParameterHandling::inAddress).withConnectionTimeoutMs (10000).withNumRedirectsToFollow (5).withResponseHeaders (&headers)))
            if (const auto kind = endings.find (headers["Content-Type"].upToFirstOccurrenceOf (";", false, false).trim().toLowerCase()); kind != endings.end())
            {
                auto name = File::createLegalFileName (URL::removeEscapeChars (url.getFileName()).upToFirstOccurrenceOf ("?", false, false)).upToLastOccurrenceOf (".", false, false).substring (0, 60);
                if (name.isEmpty())
                    name = "Picture";
                file = passingFile (name + "." + kind->second);
                bool whole = false;
                if (FileOutputStream out (file); out.openedOk())
                {
                    out.writeFromInputStream (*in, largest);
                    whole = in->isExhausted() && out.getPosition() > 0;
                }
                if (! whole)
                {
                    removePassing (file);
                    file = File();
                }
            }
        MessageManager::callAsync ([file, otherwise, weak]
        {
            if (weak == nullptr)
                removePassing (file);
            else if (file != File())
                weak->sendInChat ({ file }, true);
            else
                otherwise();
        });
    });
}

void Session::sendInChat (const Array<File>& files, bool temporary)
{
    for (auto& f : files)
    {
        if (! Document::isValidSharedFile (String::repeatedString ("0", 64) + f.getFileExtension().toLowerCase().replace (".aif", ".aiff").replace ("aifff", "aiff")))
        {
            showMessage (f.getFileName().toUpperCase() + ": THIS KIND OF FILE CANNOT BE SENT. PACK IT AS A ZIP");
            if (temporary)
                removePassing (f);
            continue;
        }
        showMessage ("SENDING " + f.getFileName().toUpperCase() + "...");
        importers.addJob ([f, temporary, project = &folder(), weak = WeakReference<Session> (this)]
        {
            const auto name = project->import (f, ProjectFolder::Kind::chat);
            const auto size = f.getSize();
            if (temporary)
                removePassing (f);
            MessageManager::callAsync ([f, name, size, weak]
            {
                if (auto* s = weak.get())
                {
                    if (name.isEmpty())     s->showMessage ("COULD NOT READ " + f.getFileName().toUpperCase());
                    else                    s->shared->say ({}, name, f.getFileName(), size);
                }
            });
        });
    }
}

void Session::setChatOpen (bool open)
{
    chatOpen = open;
    if (open)
        unread = 0;
    sendChangeMessage();
}

void Session::chatCame (const Client::ChatMessage& m, bool isNew)
{
    // it is written now
    for (auto i = typing.begin(); isNew && i != typing.end();)
        i = nameOfPerson (i->first) == m.from ? typing.erase (i) : std::next (i);
    if (m.file.isNotEmpty() && ! shared->chatFiles().isHere (m.file))
        shared->chatFiles().download (m.file);
    if (isNew)
        tell (m.from, m.file.isNotEmpty() ? "Sent \"" + m.title + "\" in the chat" : String ("Wrote in the chat"), m.file.isNotEmpty() ? String() : String ("chat"));
    if (isNew && ! chatOpen && m.from != shared->userName())
    {
        ++unread;
        if (onUnread)
            onUnread (m.from);
        showMessage (m.from.toUpperCase() + ": " + (m.text.isNotEmpty() ? m.text.replaceCharacter ('\n', ' ').substring (0, 80) : m.title));
    }
    sendChangeMessage();
}

//==============================================================================
String Session::nameOfPerson (int id) const
{
    for (auto& o : shared->getOthers())
        if (o.id == id)
            return o.name;
    return {};
}

void Session::perform (Changes c, const String& mergeKey)
{
    if (mayNot())
        return;
    if (auto* t = doc().find (freeze::frozenTrackOf (doc(), c)))
        return showMessage (t->str ("name").toUpperCase() + " IS FROZEN. UNFREEZE IT FIRST");
    keepingPlace ([&] { shared->perform (std::move (c), mergeKey); });
}

bool Session::canBeFrozen (const String& id) const
{
    auto* t = doc().find (id);
    return t != nullptr && t->type == "track" && (t->str ("kind") == "audio" || t->str ("kind") == "midi") && ! routing::isRack (*t) && ! pads::isPad (doc(), id);
}

void Session::setFrozen (const std::vector<String>& ids, bool on)
{
    for (auto& id : ids)
    {
        if (! canBeFrozen (id))
            continue;
        auto* t = doc().find (id);
        const auto order = std::find_if (orders.begin(), orders.end(), [&] (auto& o) { return o.track == id && o.person == 0; });
        if (! on)
        {
            if (order != orders.end() && order != orders.begin())
                orders.erase (order);
            else if (order != orders.end())
                order->tries = -1;                      // it is being made: then it is not used
            if (t->flag ("freeze"))
                shared->performQuietly ({ Change::set (id, { { "freeze", false } }) });
        }
        else if (order != orders.end())
            order->tries = jmax (0, order->tries);
        else if (t->str ("frozen").isNotEmpty() && soundFile (t->str ("frozen")).existsAsFile() && freeze::soundKey (doc(), id) == t->str ("frozenSound"))
            shared->performQuietly ({ Change::set (id, { { "freeze", true } }) });      // nothing has changed since the last time
        else if (! canFreeze (id))
        {
            const auto missing = audio->missingOn (doc(), id).joinIntoString (" AND ").toUpperCase();
            showMessage (edits::isKeyed (doc(), id) ? String ("A TRACK WITH A SIDECHAIN CAN NOT BE FROZEN: IT NEEDS THE OTHER TRACK") : missing.isNotEmpty() ? "THIS TRACK NEEDS " + missing : String ("SOME AUDIO IS NOT HERE YET. TRY AGAIN IN A MOMENT"));
        }
        else
        {
            if (armed.erase (id) != 0)
                applyArmed();
            auto* device = audio->devices().getCurrentAudioDevice();
            orders.push_back ({ id, 0, device != nullptr ? jlimit (44100.0, 192000.0, device->getCurrentSampleRate()) : 48000.0 });
            if (freezer == nullptr)
                freezeNext();
        }
    }
    sendChangeMessage();
}

Session::Freeze Session::freezeOf (const String& id) const
{
    auto* t = doc().find (id);
    if (t != nullptr && std::any_of (orders.begin(), orders.end(), [&] (auto& o) { return o.track == id && o.person == 0 && o.tries >= 0; }))
        return Freeze::freezing;
    if (t != nullptr && t->flag ("freeze"))
    {
        if (audio->isFrozen (id))
            return Freeze::frozen;
        if (audio->missingOn (doc(), id).isEmpty())
            return soundFile (t->str ("frozen")).existsAsFile() || freeze::clipsKey (doc(), id) != t->str ("frozenClips") ? Freeze::thawed : Freeze::waiting;
    }
    if (t == nullptr || audio->missingOn (doc(), id).isEmpty())
        return Freeze::notNeeded;
    if (asked.count (id) != 0)
        return Freeze::waiting;
    if (audio->isFrozen (id))
        return freeze::soundKey (doc(), id) == t->str ("frozenSound") ? Freeze::playing : Freeze::outdated;
    const auto file = t->str ("frozen");
    return file.isNotEmpty() && ! soundFile (file).existsAsFile() && freeze::clipsKey (doc(), id) == t->str ("frozenClips")
             ? Freeze::waiting : Freeze::wanted;
}

/** The finished sound is only fetched by people who need it. */
void Session::fetchFrozen()
{
    for (auto* t : doc().tracks())
        if (const auto file = t->str ("frozen"); file.isNotEmpty() && ! shared->files().isHere (file) && (t->flag ("freeze") || ! audio->missingOn (doc(), t->id).isEmpty()))
            shared->fetch (file);
}

void Session::askForSound (const String& id)
{
    if (asked.count (id) != 0)
        return;
    asked[id] = { monotonicMs(), 0 };
    shared->sendNote (0, "canYou", id);
    sendChangeMessage();
}

bool Session::canFreeze (const String& id) const
{
    const auto part = freeze::only (doc(), id);
    if (part.find (id) == nullptr || edits::isKeyed (doc(), id) || ! audio->missingOn (doc(), id).isEmpty())
        return false;
    for (auto& [key, e] : part.all())
        for (auto& file : e.type == "audio" ? StringArray { warp::soundOf (part, e).file } : e.type == "insert" ? StringArray { e.str ("state"), e.str ("origin"), e.str ("sample") } : e.type == "layer" ? StringArray { e.str ("sample") } : StringArray())
            if (file.isNotEmpty() && ! soundFile (file).existsAsFile())
                return false;
    return true;
}

void Session::noteArrived (const Client::Note& n)
{
    if (n.what == "keys")
        return keysTold (n.from, n.track, n.text);
    if (n.what == "record")
        return recordingTold (n.text == "on");
    if (n.what == "card?" || n.what == "card" || n.what == "connect")
        return cardTold (n);
    if (n.what == "signals?")
    {
        inputsAsked[n.from] = monotonicMs();
        return tellInputs();
    }
    if (n.what == "signals")
        return inputsCame (n.from, n.text);
    if (n.what == "checkLines")
        return server != nullptr ? checkLines() : void();
    if (n.what == "line")
    {
        const auto* p = shared->personCalled (n.from);
        const auto v = JSON::parse (n.text);
        if (p != nullptr && p->host)
            lineIs (v["person"], { (bool) v["running"], lineTest::Result::fromVar (v["result"]) });
        return;
    }
    if (n.what.startsWith ("view"))
        return viewOffered (n);
    if (n.what == "typing")
    {
        typing[n.from] = monotonicMs();
        return followTyping();
    }
    if (n.what == "becomeHost" || n.what == "readyToHost" || n.what == "newHost")
        return handingTold (n);
    if (n.what.startsWith ("consolidate"))
        return consolidateTold (n);
    if (n.what == "testLine" || n.what == "lineTested")
        return lineTested (n.from, n.what == "testLine" ? String() : n.text);
    if (n.what.startsWith ("arm") || n.what.startsWith ("inputs"))
        return armWished (n);
    const auto mine = asked.find (n.track);
    if (n.what == "canYou")
    {
        if (canFreeze (n.track))
            shared->sendNote (n.from, "iCan", n.track);
    }
    else if (n.what == "iCan")
    {
        if (mine != asked.end() && mine->second.person == 0)       // the first one to answer does it
        {
            mine->second.person = n.from;
            auto* device = audio->devices().getCurrentAudioDevice();       // made for my sound card
            shared->sendNote (n.from, "please", n.track, String (device != nullptr ? device->getCurrentSampleRate() : 48000.0));
            showMessage (nameOfPerson (n.from).toUpperCase() + "'S TORCH IS PREPARING THIS TRACK FOR YOU");
        }
    }
    else if (n.what == "please")
    {
        orders.push_back ({ n.track, n.from, jlimit (44100.0, 192000.0, n.text.getDoubleValue()) });
        if (freezer == nullptr)
            freezeNext();
    }
    else if (n.what == "done" || n.what == "sorry")
    {
        if (mine != asked.end() && mine->second.person == n.from)
            asked.erase (mine);
        if (n.what == "sorry")
            showMessage (nameOfPerson (n.from).toUpperCase() + "'S TORCH COULD NOT PREPARE THIS TRACK");
    }
    sendChangeMessage();
}

void Session::freezeNext()
{
    freezer.reset();
    while (! orders.empty() && ! canFreeze (orders.front().track))
    {
        if (orders.front().person != 0)
            shared->sendNote (orders.front().person, "sorry", orders.front().track);
        orders.erase (orders.begin());
    }
    if (orders.empty())
        return sendChangeMessage();

    const auto part = freeze::only (doc(), orders.front().track);
    freezer = std::make_unique<TrackFreezer> (part, orders.front().sampleRate, plugins.get(),
                                              [this] (const String& n) { return soundFile (n); },
                                              [this, part] (File f) { frozen (part, f); });
    sendChangeMessage();
}

void Session::frozen (const Document& madeFrom, File file)
{
    const auto order = orders.front();
    const auto next = [this]
    {
        orders.erase (orders.begin());
        freezeNext();
    };
    const bool mine = order.person == 0;
    // somebody worked on it in the meantime: once more, but not for ever
    if (const bool changed = freeze::soundKey (doc(), order.track) != freeze::soundKey (madeFrom, order.track); mine && file != File() && (changed || order.tries < 0))
    {
        file.deleteFile();
        file = File();
        if (order.tries >= 0 && order.tries < 3)
            orders.insert (orders.begin() + 1, { order.track, 0, order.sampleRate, order.tries + 1 });
        else if (order.tries >= 0)
            showMessage ("THE TRACK CHANGED WHILE IT WAS BEING FROZEN. TRY AGAIN");
    }
    else if (mine && file == File())
        showMessage ("THIS TRACK COULD NOT BE FROZEN");
    if (file == File())
    {
        if (! mine)
            shared->sendNote (order.person, "sorry", order.track);
        MessageManager::callAsync ([next, weak = WeakReference<Session> (this)] { if (weak != nullptr) next(); });      // not inside the freezer
        return;
    }

    share ({ file }, [this, order, madeFrom, file, next] (auto here)
    {
        const auto s = here.find (file.getFullPathName());
        if (s != here.end() && doc().find (order.track) != nullptr)
        {
            auto change = freeze::result (madeFrom, order.track, s->second.name, s->second.seconds);
            if (order.person == 0 && orders.front().tries >= 0 && freeze::soundKey (doc(), order.track) == freeze::soundKey (madeFrom, order.track))
                change.props["freeze"] = true;
            shared->performQuietly ({ change });
        }
        if (order.person != 0)
            shared->sendNote (order.person, s != here.end() ? "done" : "sorry", order.track);
        file.deleteFile();
        next();
    }, "PREPARING A TRACK...", {}, ProjectFolder::Kind::frozen, doc().find (order.track) != nullptr ? doc().find (order.track)->str ("name") : String());
}

void Session::followFreezing()
{
    const auto now = monotonicMs();
    for (auto i = asked.begin(); i != asked.end();)
    {
        const auto missing = audio->missingOn (doc(), i->first);
        const bool nobody = i->second.person == 0 && now - i->second.since > 4000;
        const bool left = i->second.person != 0 && nameOfPerson (i->second.person).isEmpty();
        if (nobody || left || missing.isEmpty())
        {
            if (nobody)
                showMessage ("NOBODY HERE HAS " + missing.joinIntoString (" AND ").toUpperCase() + " RIGHT NOW");
            else if (left)
                showMessage ("THE CONNECTION BROKE OFF. PRESS SYNC AGAIN");
            i = asked.erase (i);
            sendChangeMessage();
        }
        else ++i;
    }
}

String Session::freezingFor() const
{
    auto* t = freezer != nullptr && ! orders.empty() ? doc().find (orders.front().track) : nullptr;
    if (t != nullptr && orders.front().person == 0)
        return "FREEZING " + t->str ("name").toUpperCase() + "  " + String (roundToInt (freezer->getProgress() * 100)) + "%";
    return t == nullptr ? String()
         : "PREPARING " + t->str ("name").toUpperCase() + " FOR " + nameOfPerson (orders.front().person).toUpperCase() + "  " + String (roundToInt (freezer->getProgress() * 100)) + "%";
}

/** They are never replaced by others. What is missing is said once, and when it is there again. */
void Session::watchVoiceDevices()
{
    if (talk->isOpen())
        talk->watch();
    const auto now = talk->missingDevices().joinIntoString (", ").toUpperCase();
    if (now == voiceMissing)
        return;
    if (now.isNotEmpty())
        showMessage ("VOICE: " + now + " IS NOT THERE. TORCH WAITS FOR IT AND TAKES NOTHING ELSE", 10000);
    else if (talk->isOpen())
        showMessage ("VOICE: " + voiceMissing + " IS BACK");
    voiceMissing = now;
    sendChangeMessage();
}

void Session::saveDevices()
{
    if (auto xml = audio->devices().createStateXml())
        settings.setValue ("dawDevice", xml.get());
    if (talk->isOpen())
        if (auto xml = talk->chosenDevices())
            settings.setValue ("voiceDevice", xml.get());
    settings.saveIfNeeded();
}
