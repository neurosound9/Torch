#pragma once
#include "../core/LiveKeys.h"
#include "../net/Nearby.h"
#include "../engine/CarryOver.h"
#include "../engine/RenderJob.h"
#include "KeyPiano.h"
#include "Look.h"
#include "Recent.h"
#include "../core/Actions.h"
#include "../core/Draw.h"
#include "../core/Edits.h"
#include "../ai/Assistant.h"
#include "../ai/Mcp.h"
#include "../ai/Speech.h"
#include "../core/ControlMap.h"
#include "../core/Effects.h"
#include "../core/Midi.h"
#include "../core/MidiImport.h"
#include "../core/ProjectImport.h"
#include "../core/Setup.h"
#include "../engine/EngineBridge.h"
#include "../engine/Consolidate.h"
#include "../engine/Aiff.h"
#include "../engine/Lossless.h"
#include "../engine/ShowFeed.h"
#include "../engine/TrackFreezer.h"
#include "../engine/Warper.h"
#include "../net/Client.h"
#include "../net/LineTest.h"
#include "../net/OscLink.h"
#include "../net/ShowNet.h"
#include "../net/Server.h"
#include "../net/StoredProject.h"
#include "../voice/InputShare.h"
#include "../voice/VoiceChat.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include "WaveMaps.h"
#include <deque>

/** What this person sees. Personal, unless they switch the shared view on. */
struct ViewState
{
    double pixelsPerBeat = 24, firstBeat = 0;
    static constexpr double closest = 2.0e6;    ///< pixels for each beat: single samples are far apart
    double waveZoom = 1;                    ///< how much taller than they are the waves are drawn
    // the columns beside the tracks in Edit
    bool showInput = true, mixInput = false;  ///< the choice of what a track records from
    bool showArm = true, showMonitor = true;  ///< the buttons for recording and for input monitoring
    bool showInserts = true, showSends = false, showOutput = false, showGroup = false, showLevels = true, showComments = false, showPhase = true;
    bool showMaster = false;                ///< the master in Edit too. In Mix it is always there
    // the parts of the strips in Mix
    bool mixArm = true, mixMonitor = true;
    bool mixInserts = true, mixSends = false, mixOutput = false, mixGroup = false, mixComments = false, mixPhase = true;
    bool mixPeak = true, mixRms = true;     ///< what the meters show. With the peak also the highest one so far
    bool mixDelay = true;                   ///< by how many samples each channel delays
    // the rulers over the tracks, at least one. The counter shows the first of them
    enum class Unit { bars, time, samples };
    bool bars = true, seconds = false, samples = false;
    Unit unit() const                       { return bars ? Unit::bars : seconds ? Unit::time : Unit::samples; }
    bool shows (Unit u) const               { return u == Unit::bars ? bars : u == Unit::time ? seconds : samples; }
    void toggle (Unit);
    int numRulers() const                   { return (int) bars + (int) seconds + (int) samples; }
    int trackSize = 1;                      ///< 0 small, 1 medium, 2 large
    std::map<juce::String, int> trackHeights;       ///< tracks with a height of their own, in pixels
    void setTrackSize (int s)               { trackSize = s; trackHeights.clear(); }
    std::set<juce::String> closedFolders, hiddenTracks;

    juce::var toVar() const;
    static ViewState fromVar (const juce::var&);
};

/** One open project: everything the windows need, without any window. */
class Session : public juce::ChangeBroadcaster, private juce::ChangeListener, private juce::Timer
{
private:
    juce::AudioFormatManager formats;               // before the waves, which use it

public:
    struct Settings
    {
        juce::String userName;
        nd::ServerAddress address;
        juce::File hostFolder;          ///< set when hosting: the project's folder
        juce::File project;             ///< the project file in it, if there are several
    };

    /** Starts hosting or joins. Returns nullptr and an error text if hosting fails. */
    static std::unique_ptr<Session> open (Settings, juce::PropertiesFile&, juce::String& error, std::function<void (const juce::String& step)> onStep = {});
    /** Whether the project has come, or it is clear that it will not. */
    bool isLoaded() const                           { return loaded; }
    /** Something takes long and nothing moves meanwhile: what it is and how far, 0 to 1. Without a name: it is over. */
    std::function<void (const juce::String& what, double part)> onBusy;
    ~Session() override;

    nd::Client& client()                            { return *shared; }
    const nd::Document& doc() const                 { return shared->document(); }
    nd::EngineBridge& engine()                      { return *audio; }
    nd::PluginLibrary& library()                    { return *plugins; }
    nd::VoiceChat& voice()                          { return *talk; }

    void perform (nd::Changes, const juce::String& mergeKey = {});
    void undo()                                     { if (! mayNot()) keepingPlace ([this] { shared->undo(); }); }
    void redo()                                     { if (! mayNot()) keepingPlace ([this] { shared->redo(); }); }

    bool isHosting() const                          { return server != nullptr; }
    /** Everybody else goes on as before, but with this person as the host. The project stays where it is on every computer; only the connections move. */
    void handOver (int person);
    /** This program has to open something else: as the new host its own copy, or the project of the new host. */
    std::function<void (Settings)> onSwitch;
    /** What a colleague pastes to join. */
    juce::String makeInvite() const;
    /** Puts it on the clipboard. The first time this opens the way over the internet, which takes a moment. */
    void copyInvite();
    /** Whether colleagues can come over the internet. Stays as it is for all projects. */
    void setInternet (bool);
    bool isOnInternet() const                       { return internet != nullptr; }
    /** For the host: how that is going. For a guest: whether it is a direct way, if it leads over the internet. */
    juce::String internetText() const, wayText() const;
    /** How somebody's connection and files are. */
    struct Health
    {
        bool known = false, host = false;
        int ms = 0;                             ///< there and back between them and the host
        juce::String way;                       ///< "", "DIRECT" or "RELAY": over the internet, and how
        double loss = 0;                        ///< of the packets of live sound, in percent
        bool sound = false;                     ///< there is live sound to say that of
        int toSend = 0, toGet = 0;              ///< files
        bool weak = false;                      ///< nothing has been heard of them for a moment
        bool leads = false;                     ///< a machine at their TORCH leads: external sync is on
        bool consolidates = false;              ///< still renders what somebody has consolidated
        bool filesFirst = false;                ///< see setFilesFirst
        double up = 0, down = 0;                ///< bytes in a second
        juce::int64 upLeft = 0, upAll = 0, downLeft = 0, downAll = 0;   ///< bytes

        /** How much of all that has gone through, 0 to 1. */
        double done() const                     { return upAll + downAll > 0 ? 1.0 - (double) (upLeft + downLeft) / (double) (upAll + downAll) : 0.0; }
        bool inSync() const                     { return toSend + toGet == 0; }
        juce::Colour colour() const;
        /** What there is to say about it, line by line. */
        juce::StringArray lines() const;
        juce::var toVar() const;
        static Health fromVar (const juce::var&);
    };
    /** Of a person, or with 0 my own. */
    Health healthOf (int person) const;
    /** A file that goes from some people to others. 0 is me. */
    struct Transfer
    {
        using State = nd::FileSync::Transfer::State;
        struct Receiver
        {
            int person = 0;
            std::vector<int> from;
            State state = State::queued;
            juce::int64 size = 0, at = 0;
            double speed = 0;
        };
        juce::String name;                      ///< what a person calls it
        std::vector<int> from;
        std::vector<Receiver> to;
        State state = State::queued;            ///< of all: done when everybody has it
        juce::int64 size = 0, left = 0;         ///< left: for all of them together
        double speed = 0, part = 0;             ///< part: 0 to 1
    };
    std::vector<Transfer> getTransfers() const;
    /** The files that go around at the moment, all together: "3 files, 120 MB left, about 2 min". */
    juce::String transfersText() const;
    static juce::String speedText (double bytesInASecond), sizeText (juce::int64), waitText (double seconds);
    /** Who asks to be let in. */
    const std::vector<nd::Server::Visitor>& getVisitors() const    { return visitors; }
    void answerVisitor (int id, bool letIn);

    // ---- transport
    /** Plays at half speed, an octave lower, until it stops. Only for who listens alone. */
    void playHalfSpeed();
    bool isHalfSpeed() const                        { return slow; }
    /** FULL COOP: one transport, one place in the song, the same plugin windows. SOLO VIEW: a place and windows of one's own,
        and transport and columns too, unless this person chose to go on sharing them. */
    bool isTogether() const                         { return joined; }
    /** Whether my playhead is the one that all share, and not my own. */
    bool isAtSharedPlayhead() const                 { return follows(); }
    void setTogether (bool);
    /** Somebody in SOLO VIEW asks those who are together to take their view. Who does not want to, or does not answer, goes on alone. */
    void offerMyView();
    bool isOffering() const                         { return offering.until > 0; }
    static constexpr double offerTime = 30000;      ///< ms
    struct Offer { int from = 0; juce::String name; double until = 0; bool taken = false; };
    const std::optional<Offer>& offer() const       { return offered; }
    void answerOffer (bool take);
    /** What somebody who works in SOLO VIEW still shares: "Transport" or "View". */
    bool aloneShares (const juce::String& what) const       { return preference ("alone" + what) == "shared"; }
    void setAloneShares (const juce::String& what, bool);
    bool sharesTransport() const                    { return together; }
    bool sharesView() const                         { return joined || aloneShares ("View"); }
    /** The host has made this person somebody who only listens, watches and points. */
    /** Writes in the chat. "to": the name that the text begins with, if it is addressed to somebody. */
    void say (const juce::String& text, const juce::String& to = {});
    bool isObserver() const                         { return shared->amObserver(); }
    /** True, and says so, if this person is not allowed to change anything. */
    bool mayNot();
    bool isPlaying() const;
    double getBeat() const;
    void play();
    void stop();
    void locate (double beat);
    void setBpm (double);
    /** Tells everybody to draw anew. While only faders move, picture() stays the same: then clips and waves need not be drawn. */
    void sendChangeMessage()                    { ++pictures; ChangeBroadcaster::sendChangeMessage(); }
    int picture() const                         { return pictures; }
    /** False with a message if it cannot be changed by one number. */
    bool canPullTempo();
    /** What changes the tempo where the playhead is: the project, its only point or a marker. Empty: a curve. */
    juce::String tempoSource() const;
    /** Not while somebody records: what was played would end up in the wrong place. Says so. */
    bool canChangeTempo();
    void setLink (bool);

    /** What is played again and again, and recorded take by take. As shared as the transport. */
    const nd::Loop& loop() const                    { return together ? shared->transport().loop : localLoop; }
    void setLoop (nd::Loop);
    /** Switching it on without a range takes the selection, or the bars at the playhead. */
    void toggleLoop();

    // ---- recording, with this person's own sound card
    bool isArmed (const juce::String& trackId) const        { return armed.count (trackId) != 0; }
    void toggleArmed (const juce::String& trackId);
    /** For the host: takes a track away from whoever has armed it. */
    void freeTrack (const juce::String& trackId);
    /** Hears at once what a colleague plays into a track that they have armed. */
    void toggleListening (const juce::String& trackId);
    bool isListening (const juce::String& trackId) const    { return listening.count (trackId) != 0; }
    /** Who hears me play into this one. */
    juce::StringArray listenersOf (const juce::String& trackId) const;
    float listeningLevel (const juce::String& trackId)      { return inputShare->takeLevel (trackId); }
    /** What the track records from. Chosen for the track, or the first one that fits. */
    nd::EngineBridge::Input inputOf (const juce::String& trackId) const;
    /** "channel" is for MIDI: 1 to 16, or 0 for all; below 0 it stays as it is. */
    void setInput (const juce::String& trackId, const juce::String& inputId, int channel = -1);
    /** The outputs of this sound card that a track plays on, past the master. Personal. Empty id: none, or it is not there. */
    nd::EngineBridge::Output outputOf (const juce::String& trackId) const;
    void setOutput (const juce::String& trackId, const juce::String& outputId);
    /** The name of the output that is chosen but not here now, or nothing. */
    juce::String missingOutput (const juce::String& trackId) const;
    /** Input monitoring: the input is heard through the track, armed or not. On a MIDI track notes go through. Personal. */
    bool isMonitored (const juce::String& trackId) const    { return monitored.count (trackId) != 0; }
    void toggleMonitored (const juce::String& trackId);
    /** MIDI tracks: everybody else hears what I play here, through the plugins on their own computers. */
    bool isStreaming (const juce::String& trackId) const    { return streamed.count (trackId) != 0; }
    void toggleStreaming (const juce::String& trackId);
    /** Who plays for everybody on this track now. */
    juce::StringArray streamersOf (const juce::String& trackId) const;
    /** MIDI tracks: 1 to 16, or 0 for all channels of the device. */
    int inputChannel (const juce::String& trackId) const    { const auto i = setup.channels.find (trackId); return i != setup.channels.end() ? i->second : 0; }
    /** The synthesizer outside that a MIDI track plays. Personal, as these differ from one computer to another. */
    nd::EngineBridge::MidiTarget midiTargetOf (const juce::String& trackId) const;
    void setMidiTarget (const juce::String& trackId, nd::EngineBridge::MidiTarget);
    /** MIDI tracks: several devices at once, in or out. "ports": what is marked, also if the device is not here now. */
    bool isParallel (const juce::String& trackId, bool out) const       { return (out ? setup.parallelOut : setup.parallelIn).count (trackId) != 0; }
    /** Ticked: what was chosen so far stays, and more can be added. Not ticked any more: the first one stays. */
    void setParallel (const juce::String& trackId, bool out, bool on);
    /** What the track has in or out, whether it is one or several. */
    std::vector<nd::Setup::Port> portsOf (const juce::String& trackId, bool out) const;
    /** Marks one channel of a device, or takes the mark away. Channel 0: all of them. */
    void togglePort (const juce::String& trackId, bool out, const juce::String& device, int channel);
    /** "3", "ALL" or "1, 2, 10". */
    static juce::String channelsText (const nd::Setup::Port&);
    void setNoInput (const juce::String& trackId);

    // ---- pads that are recorded as sound
    /** A pad that plays a machine outside and is to be recorded: only such a one has an input of the sound card. */
    bool recordsInput (const juce::String& padId) const;
    bool isCaught (const juce::String& padId) const;
    void toggleCatch (const juce::String& padId);
    /** It will be recorded with the next REC, or is recorded now. */
    bool isCatching (const juce::String& padId) const;

    /** The name of it, or nothing. */
    juce::String midiTargetName (const juce::String& trackId) const;

    // ---- one record button for several people
    /** Everybody's: REC of any of them records on the armed tracks of all, also of those in SOLO VIEW. */
    bool isMultiRec() const;
    void setMultiRec (bool);
    /** LATENCY SHIFT LOCAL: people in one room listen to the computer of this one, or empty. */
    juce::String listensAt() const                  { return doc().project().str ("listenAt"); }
    void setLatencyShift (bool on);
    /** Mine: REC is only for the armed tracks of this colleague. Nothing: for my own. */
    juce::String recordsAt() const;
    void setRecordsAt (const juce::String& name);
    /** Whether REC is lit: I record, or somebody else does because I pressed it. */
    bool isRecIn() const                        { return isRecording() || ledRecording; }

    // ---- recording with a colleague's sound card
    /** Asks for the names of their inputs. They are here a moment later. */
    void askInputsOf (int person);
    const std::vector<nd::EngineBridge::Input>& inputsOf (int person) const;
    /** Arms a track on their computer, or lets it go. The first time in a session they are asked. */
    void armAt (int person, const juce::String& trackId, const juce::String& inputId, bool on);
    /** The input of a colleague that I have chosen for a track, instead of one of mine. */
    struct TheirInput { juce::String person, input, name; };
    const TheirInput* theirInput (const juce::String& trackId) const
    {
        const auto i = chosenThere.find (trackId);
        return i != chosenThere.end() ? &i->second : nullptr;
    }
    void setTheirInput (const juce::String& trackId, const TheirInput&);
    /** On the input that I chose for it there, or else the one it has there. */
    void armThere (int person, const juce::String& trackId);

    /** What a colleague's sound card is connected to, and how. A moment after askCardOf(). */
    struct Card
    {
        std::vector<nd::EngineBridge::Input> inputs;
        std::vector<nd::EngineBridge::Output> outputs;
        juce::String master;                                ///< the output of the master
        std::map<juce::String, juce::String> in, out;       ///< by track. No output: through the master
    };
    void askCardOf (int person)                             { shared->sendNote (person, "card?", {}); }
    const Card* cardOf (int person) const                   { const auto i = theirCards.find (person); return i != theirCards.end() ? &i->second : nullptr; }
    /** Changes it there at once. The first time in a session they are asked, once for this and for recording. */
    void connectAt (int person, const juce::String& trackId, bool output, const juce::String& id);
    std::function<void (int person)> onCard;
    /** Who may use my sound card, and how to end that. */
    juce::StringArray allowedHere() const;
    void allowNoLonger (const juce::String& name);

    /** Somebody wants that from me: ask the person here, and give the answer to the function. */
    std::function<void (const juce::String& who, const juce::String& track, const juce::String& input, std::function<void (bool)>)> onArmWish;
    /** Something is known now that a menu may be waiting for. */
    std::function<void (int person)> onInputsKnown;

    // ---- remote tracks: what I send to the others live
    using Route = std::set<juce::String>;       ///< tracks
    bool isMyRemote (const juce::String& trackId) const;
    void addRemote();
    const Route& routeOf (const juce::String& remote) const;
    void setRoute (const juce::String& remote, Route);
    void setRemoteMaster (const juce::String& remote, bool);
    void setRemoteQuality (const juce::String& remote, bool best);
    /** Whether this track gives something to my remote tracks now: it is heard from the sound card, armed, or something like that runs into it. */
    bool isLive (const juce::String& trackId) const;
    /** For the others: whether I hear it. */
    bool hearsRemote (const juce::String& remote) const     { return deaf.count (remote) == 0; }
    void toggleRemote (const juce::String& remote);
    struct RemoteState
    {
        juce::String owner;
        bool mine = false, here = false, streaming = false, direct = false;     ///< here: the owner is
        double delay = 0;                                   ///< ms from the instrument there to the speakers here
        juce::StringArray listeners;
    };
    RemoteState remoteState (const juce::String& remote) const;

    // ---- the wave while it is being recorded
    struct LiveWave
    {
        static constexpr int perSecond = 100;
        int first = 0;                                      ///< number of the first piece, counted from the beginning of the song
        std::vector<std::array<juce::int8, 2>> pieces;      ///< lowest and highest
        double at = 0;
    };
    /** Of a track, mine or somebody else's. nullptr: nothing is recorded there. */
    const LiveWave* liveWave (const juce::String& trackId) const
    {
        const auto i = liveWaves.find (trackId);
        return i != liveWaves.end() ? &i->second : nullptr;
    }
    /** The notes that are being recorded into a track, by me or somebody else. */
    struct LiveNotes
    {
        std::vector<nd::EngineBridge::LiveNote> notes;
        double began = 0, at = 0;
    };
    const std::vector<nd::EngineBridge::LiveNote>& notesBeingRecorded (const juce::String& trackId) const
    {
        static const std::vector<nd::EngineBridge::LiveNote> none;
        const auto i = liveNotes.find (trackId);
        return i != liveNotes.end() ? i->second.notes : none;
    }

    // ---- MIDI devices of this computer
    nd::MidiRules midiRules (bool output, const juce::String& device) const;
    void setMidiRules (bool output, const juce::String& device, const nd::MidiRules&);

    // ---- other programs on this computer, see SessionShow.cpp
    struct ShowSettings
    {
        bool on = false, sound = true, notes = true, clock = true, mixer = true;
        bool network = false;                       ///< also to other computers, and pictures from there
        std::set<juce::String> without;             ///< tracks that are not sent
    };
    const ShowSettings& showSettings() const        { return show; }
    void setShow (const ShowSettings&);
    bool isShowing() const;
    bool showIsTaken() const;
    const nd::ShowNet& showNet() const              { return *net; }
    /** The video chat shows what TouchDesigner sends. */
    void seeTouch (bool on);
    std::vector<nd::ShowFeed::Entry> tracksForOthers() const;
    bool isOscOn() const;
    void setOscOn (bool);
    const std::vector<nd::OscRow>& oscRows() const;
    void setOscRows (std::vector<nd::OscRow>);
    juce::String oscProblem (const nd::OscRow&) const;
    juce::String oscAddressFor (const nd::automation::Target&) const;
    juce::String nameOfOsc (const nd::OscRow&) const;
    /** Whether a key plays a note now instead of being a shortcut. */
    bool isPianoKey (const juce::KeyPress& k) const         { return piano != nullptr && piano->takes (k); }

    std::vector<nd::EngineBridge::Input> inputs() const     { return audio->getInputs(); }
    void inputsChanged();

    /** Starts a recording at once, or ends it. */
    void toggleRecord();
    /** The large record button: while the song stands it only gets ready, and play starts the recording. */
    void pressRecord();
    bool isRecordReady() const                              { return recordReady; }
    bool isRecording() const                                { return recordWanted; }
    double recordingToldAt = 0;                 ///< somebody else pressed the record button for all
    /** Bars that the click counts before a recording starts: 0, 1 or 2. Personal. */
    int countIn() const                                     { return juce::jlimit (0, 2, preference ("countIn").getIntValue()); }
    void setCountIn (int bars)                              { setPreference ("countIn", juce::String (bars)); sendChangeMessage(); }
    bool isCounting() const                                 { return counting.on; }
    /** How many beats are still to be counted. */
    double beatsToCount() const                             { return counting.on ? juce::jmax (0.0, counting.beat - audio->getBeat()) : 0.0; }
    /** Where the running recording began, in beats. */
    double recordStart() const                              { return recordedFrom; }
    /** While it plays, everything on the armed tracks is recorded, and REC only marks what is kept. */
    /** Where the folders of new projects go, and those with copies of colleagues' projects. Chosen in the start window. */
    static juce::File projectsFolder (juce::PropertiesFile&);

    bool isQuickPunch (const juce::String& track = {}) const;
    /** Merging: a recording goes into the playlist that is heard, and what it covers moves to a new one. Otherwise the old playlist
        stays as it is and the recording goes into a copy. */
    bool isMerging (const juce::String& track = {}) const;
    /** Notes that are played go into the clips that are there. Only for a MIDI track that was told so, at its own record button. */
    bool isAdding (const juce::String& track) const;
    void setAdding (const juce::String& track, bool on);
    /** Both are personal. Without a track it is the choice of the main record button. Tracks follow it as long as they have
        none of their own; it is not kept, so that every project begins with OVERDUB. */
    void setMerging (const juce::String& track, bool on);
    void setQuickPunch (const juce::String& track, bool on);
    void toggleQuickPunch()                                 { setQuickPunch ({}, ! isQuickPunch()); }
    bool hasOwnRecordMode (const juce::String& track) const { return recordModes.count (track) != 0; }
    /** The track follows the main record button again. Without a track: all of them. */
    void forgetRecordMode (const juce::String& track);
    /** What was punched in and out since playing began, in beats. */
    const std::vector<nd::edits::Span>& punched() const     { return punches; }
    void toggleClick();

    // ---- automation
    /** Moved controls are written only into lines that are armed, and while the small record button is on. Otherwise a control with a line
        sounds as long as somebody holds it, and goes back to its line. All of this is personal. */
    bool isLineArmed (const nd::automation::Target& t) const    { return armedLines.count (t) != 0; }
    void armLine (const nd::automation::Target&, bool on);
    bool isAutomating() const                                   { return automating; }
    void toggleAutomating();
    /** Merging: from the first movement on it writes until the song stops. Otherwise only while the control is held. */
    bool isAutomationMerging() const                            { return preference ("automationMode") == "merge"; }
    void setAutomationMerging (bool on)                         { setPreference ("automationMode", on ? "merge" : ""); sendChangeMessage(); }
    /** Whether the small button goes in and out while it plays. */
    bool isAutomationPunch() const                              { return preference ("automationPunch") == "on"; }
    void setAutomationPunch (bool on)                           { setPreference ("automationPunch", on ? "on" : ""); sendChangeMessage(); }
    /** The main record button takes the small one along, on and off. Not the other way round. */
    bool doesAutoFollow() const                                 { return preference ("recordsLinked") == "on"; }
    void setAutoFollows (bool on)                                  { setPreference ("recordsLinked", on ? "on" : ""); sendChangeMessage(); }
    void muteLine (const nd::automation::Target& t, bool on)    { perform (nd::automation::setMuted (doc(), t, on)); }

    /** Whether a line for this is shown under its track. Personal. */
    bool isLineShown (const nd::automation::Target& t) const    { return shownLines.count (t) != 0; }
    /** The shown lines of a plugin or a track. */
    std::vector<nd::automation::Target> linesOf (const juce::String& parent) const
    {
        std::vector<nd::automation::Target> out;
        std::copy_if (shownLines.begin(), shownLines.end(), std::back_inserter (out), [&] (auto& t) { return t.parent == parent; });
        return out;
    }
    void showLine (const nd::automation::Target&, bool);
    /** Has points, or its empty line is shown: then moving the control writes. */
    bool isAutomated (const nd::automation::Target&) const;
    /** Where the control stands at the playhead. */
    double automatedValue (const nd::automation::Target&) const;
    /** Moving an automated control by hand. While playing it writes the line, otherwise it lifts the whole line. */
    void touch (const nd::automation::Target&, double value);
    void letGo (const nd::automation::Target&);

    // ---- MIDI controllers, personal. ControlMap.h says what the targets are
    const nd::ControlMap& controls() const                  { return controlMap; }
    bool isMapping() const                                  { return mapping; }
    void setMapping (bool);
    /** The next control that is clicked in any window, or knob that is turned in a plugin, goes to "chosen". */
    void pickControl (std::function<void (const nd::automation::Target&)> chosen);
    bool isPicking() const                                  { return picked != nullptr; }
    /** Another machine leads: Torch starts and stops with its MIDI Clock or MIDI Timecode and takes over its tempo. */
    bool isExternal() const                                 { return external; }
    /** For the button: "MIDI", or what comes in. */
    juce::String externalText() const;
    /** SYNC and START/STOP of the MIDI inputs, all at once. */
    void setMidiSync (bool);
    bool isMidiSync() const                                 { return external && leadsTempo != byOsc; }
    /** The other one says it all: tempo, place, start and stop. */
    bool isExternalLocked() const                           { return isExternalWhole() && lead.kind != nd::ExternalClock::State::Kind::none; }
    bool isExternalHeard() const                            { return lead.kind != nd::ExternalClock::State::Kind::none || starter.kind != nd::ExternalClock::State::Kind::none; }
    /** Whose machine already leads the transport that I share, or nothing. */
    juce::String externalTakenBy() const;
    /** The control that the next movement of the hardware will be tied to. */
    const nd::automation::Target& toMap() const             { return nextToMap; }
    void chooseToMap (const nd::automation::Target&);
    void unmap (const nd::automation::Target&);
    void unmapAll();
    juce::String nameOfControl (const nd::automation::Target&) const;

    // ---- tracks with a plugin that is not on this computer
    enum class Freeze { notNeeded, wanted, waiting, playing, outdated, freezing, frozen, thawed };
    /** What there is instead of the missing plugins. "outdated" is still heard, "wanted" is not there.
        The last three are for tracks that somebody has frozen; "thawed" means that something was changed all the same. */
    Freeze freezeOf (const juce::String& trackId) const;
    /** Asks somebody who has the plugins for the finished sound of the track. */
    void askForSound (const juce::String& trackId);
    /** Renders the track, and from then on everybody plays that and the plugins rest. The clips and plugins are locked. */
    void setFrozen (const std::vector<juce::String>& tracks, bool);
    bool canBeFrozen (const juce::String& trackId) const;
    /** What this program is rendering for somebody else, or nothing. */
    juce::String freezingFor() const;

    // ---- tracks as they are shown
    struct Shown
    {
        const nd::Entity* track;
        int depth;
    };
    /** Without hidden ones and what is in closed folders. The same in Edit and Mix. */
    std::vector<Shown> shownTracks() const;
    /** The number of each track: its place in the song from top to bottom, also of hidden ones and those in closed folders. Pads have none. */
    std::map<juce::String, int> trackNumbers() const;
    void setShown (const juce::String& trackId, bool);
    void toggleFolder (const juce::String& folderId);
    /** Whether what is in this folder or rack is not shown. A rack is closed until somebody opens it. */
    bool isClosed (const nd::Entity& track) const;

    /** Mute, solo, record and fader go to the whole group of a track. */
    void toggleMute (const juce::String& trackId);
    /** Turns the phase over. */
    void togglePhase (const juce::String& trackId);
    /** The others keep their distance. "gesture" is the same during one movement. */
    void moveFader (const juce::String& trackId, const char* key, double value, const juce::String& gesture);

    // ---- autosaves
    static constexpr int usualAutosave = 5;
    int autosaveMinutes() const                     { const auto m = preference ("autosave").getIntValue(); return m > 0 ? m : usualAutosave; }
    void setAutosaveMinutes (int);
    /** Older states of this project, the newest first. Only for the host: the project lies there. */
    std::vector<std::pair<juce::Time, juce::File>> autosaves() const;
    /** Everything becomes as it was then, as one edit that can be undone. */
    void goBackTo (juce::Time, const juce::File& autosave);
    static juce::String autosaveName (juce::Time);
    /** The last time this project was open here, Torch ended without closing it. The time of the last edit, or nothing. */
    std::optional<juce::Time> wasCutOff;

    // ---- selection, personal
    juce::String selectedTrack, selectedClip;
    /** All of them, "selectedTrack" among them. */
    std::set<juce::String> selectedTracks;
    /** The plugin that was clicked last: Delete takes it out. Nothing as soon as something else is chosen. */
    juce::String selectedInsert;
    /** Somebody wants the silence cut out of the selected clips. */
    std::function<void()> onSilence;
    /** A crossfade that was clicked: the clip that ends and the one that begins. Then no clip is selected. */
    std::pair<juce::String, juce::String> selectedCross;
    void selectCross (const juce::String& track, const juce::String& first, const juce::String& second);
    void selectInsert (const juce::String& id)      { selectedInsert = id; ChangeBroadcaster::sendChangeMessage(); }
    /** With Ctrl one more or less, with Shift all up to here, otherwise only this one. */
    void selectTrack (const juce::String& trackId, juce::ModifierKeys = {});
    /** What a command on this track is meant for: the whole selection if it belongs to it. In the order shown. */
    std::vector<juce::String> meant (const juce::String& trackId) const;
    /** A stretch of time on one or several tracks. A lane is a playlist, or a MIDI track itself. */
    struct Range
    {
        std::vector<juce::String> lanes;
        nd::edits::Span seconds;
        bool isEmpty() const        { return lanes.empty(); }
    } range;
    /** The lanes of the range, and those of the tracks in the same edit group. */
    std::vector<juce::String> rangeLanes() const;
    bool hasSelection() const;
    void select (const juce::String& track, const juce::String& clip);
    /** "selectedClip" among them. */
    std::set<juce::String> selectedClips;
    /** One more or one less. */
    void toggleClip (const juce::String& track, const juce::String& clip);
    void selectClips (std::set<juce::String>);
    void selectAll();
    nd::edits::Block clipboard;
    /** A stretch of an automation line. While there is one, copying, cutting and deleting mean it. */
    struct LineRange
    {
        nd::automation::Target target;
        double from = 0, to = 0;            ///< beats
        bool isEmpty() const                { return to - from < 1.0e-6; }
    } lineRange;
    /** Where a copied stretch goes: the line under the mouse, or else the one it was selected in last. */
    std::optional<nd::automation::Target> lineUnderMouse;
    bool hasCopiedLine() const              { return ! lineClipboard.isEmpty(); }
    void copyLine();
    void deleteLine();
    void pasteLine (const nd::automation::Target&, double beat);
    void clearLine (const nd::automation::Target& t)    { perform (nd::automation::clear (doc(), t)); }

    /** How notes are brought onto the grid. Personal. */
    nd::midi::Quantise quantiseSettings() const;
    void setQuantiseSettings (const nd::midi::Quantise&);
    /** The hits of audio clips onto the grid of the tracks, the notes of MIDI clips as the settings say. */
    void quantiseClips (const std::set<juce::String>&);
    /** Shows these MIDI clips in the editor. Set by whoever owns the windows. */
    std::function<void (std::set<juce::String> clips)> openNotes;

    nd::Setup setup;                            ///< changed with setInput() and so on
    std::set<juce::String>& solo = setup.solo;
    void toggleSolo (const juce::String& trackId);

    /** Peak level in dB. Read once for all windows, because reading resets it. */
    float getTrackLevel (const juce::String& trackId) const;
    /** The same as RMS over about 300 ms. */
    float getTrackRms (const juce::String& trackId) const;
    /** How hard the last note was, 0 to 1. */
    float getNoteLevel (const juce::String& trackId) const;
    /** The tracks that were too loud since somebody looked. Personal. */
    std::set<juce::String> clipped;
    /** The highest level of each track since somebody clicked it. */
    std::map<juce::String, float> peaks;
    void forgetPeak (const juce::String& trackId, bool all);

    /** Opens the window of a plugin. Set by whoever owns the windows. */
    std::function<void (const juce::String& insertId)> openPlugin;

    // ---- view
    ViewState view;
    /** Where one is. Together everybody is at the same place. Zoom, beat and the size of the waves are taken from "view". */
    struct Place
    {
        double zoom = 24, first = 0, waves = 1;
        juce::String track;                 ///< the upper one that is seen in Edit, and how much of it is above the edge
        int offset = 0;
        bool mixer = true;                  ///< it is open
        juce::String strip;                 ///< the left one there
        int stripOffset = 0;
        /** The MIDI editor. */
        struct Keys
        {
            bool open = false;
            std::set<juce::String> clips;
            juce::String active;            ///< the one that new notes go into
            double zoom = 60, first = 0;    ///< like those of the tracks
            double top = 40, row = 13;      ///< the upper row that is seen, and the height of each
            juce::StringArray lanes;        ///< "velocity" or the key of a controller
            int laneHeight = 74;
        } keys;
        juce::var toVar() const;
        static Place fromVar (const juce::var&);
    } place;
    /** What the playback line does. The same for all whose transport is the shared one, a choice of one's own otherwise. */
    struct Modes
    {
        bool returns = false;               ///< when it stops: back to where playing began
        int scroll = 1;                     ///< while it plays: 0 the view stays, 1 it turns the page, 2 the line stays in the middle
        /** A click or a selection while it plays leaves the song alone: it only sets the pointer, and from there the next start plays.
            What the loop is changed to waits for the stop as well. */
        bool pointer = false;
        bool operator== (const Modes&) const = default;
        juce::var toVar() const;
        static Modes fromVar (const juce::var&);
    } modes;
    /** Goes up whenever somebody else has moved it. */
    int placesCome = 0;
    void setReturning (bool);
    void setScrolling (int);
    bool hasPointer() const                         { return modes.pointer; }
    void setPointer (bool);
    /** What a click on the timeline does: there at once, or only the pointer. */
    void clickAt (double beat);
    /** Set while it played and not used yet. */
    const std::optional<double>& pointer() const    { return pointerAt; }
    /** Where something is pasted, cut or trimmed: at the pointer if there is one, otherwise at the playback line. */
    double editBeat() const                         { return pointerAt.value_or (getBeat()); }
    /** The loop as it will be after the stop, or as it is. */
    const nd::Loop& shownLoop() const               { return loopLater ? *loopLater : loop(); }
    /** This stretch on all tracks that hold clips. */
    void selectTime (double beat1, double beat2);
    /** Playing begins where the selection begins and stops where it ends. Personal. */
    bool playsSelection() const                     { return preference ("playSelection") == "on"; }
    void setPlaysSelection (bool);
    /** What is selected, in beats: the range, or the selected clips. Empty: nothing. */
    juce::Range<double> selectedBeats() const;
    /** Call after moving it by hand. viewChanged() does that too. */
    void placeChanged();
    /** Whether this program turns the page while it plays, and the others follow. */
    bool leadsThePage() const;

    // ---- what the others are doing right now
    struct Pointer { juce::var where; double at = 0; };
    /** Their mice, by person. */
    std::map<int, Pointer> pointers;
    /** A click of somebody else in a plugin's window, as parts of the width and height. */
    struct PluginClick { juce::Point<float> place; double at; };
    /** Those that are still to be repeated here, by insert. */
    std::map<juce::String, std::vector<PluginClick>> pluginClicks;
    void pointAt (const juce::var& where);
    /** Shows the others what I am dragging. The edit itself is made when I let go. */
    void showDrag (const nd::Changes&);
    void endDrag();
    /** The document with everything in it that others are dragging at the moment. */
    const nd::Document& shownDoc() const;
    /** Who has this in their hand, or 0. */
    int whoHolds (const juce::String& entityId) const;
    std::vector<juce::String> heldBy (int person) const;
    /** Call after changing the view by hand. */
    void viewChanged();

    // ---- the pencil, personal
    enum class Pencil { off, free, line, wave, triangle };
    Pencil pencil = Pencil::off, lastPencil = Pencil::free;
    void setPencil (Pencil);
    /** What the pencil of the MIDI editor draws in the lanes of velocity and controllers. */
    Pencil lanePencil = Pencil::free;
    void setLanePencil (Pencil);
    /** Off, and back to the shape it had. */
    void togglePencil()                             { setPencil (pencil == Pencil::off ? lastPencil : Pencil::off); }
    /** The samples of a file as they are played, also while the changed copy is still being made. Returns nullptr if it is not here. */
    juce::AudioFormatReader* samplesOf (const juce::String& file);
    /** The file with these samples. It may not be here yet. */
    juce::File placeOfSound (const juce::String& file) const    { return soundFile (file); }
    /** What was drawn in a file. Kept, because it is asked for whenever a clip is painted. */
    const std::vector<nd::draw::Stroke>& strokesIn (const juce::String& file);
    /** Puts new samples into a sound file, for everybody. */
    void drawSamples (const juce::String& file, const nd::draw::Stroke&);

    // ---- grid
    static constexpr double wholeBar = -1;
    double grid = 1.0;          ///< in beats, 0: off, wholeBar: a bar
    double snap (double beat) const;
    /** The grid in beats, 0: off. */
    double gridStep() const;
    /** The same for notes, which are never placed more coarsely than sixteenths. */
    double noteStep() const;
    struct GridChoice { const char* name; double beats; };
    /** Straight, triplet and dotted values: the columns of the menu. */
    static const std::vector<std::vector<GridChoice>>& gridChoices();
    juce::String gridName() const;
    void setGrid (double beats);
    /** Off, and back to what it was. */
    void toggleGrid();
    /** A finer or coarser one of the same kind. */
    void stepGrid (int finer);

    // ---- markers
    std::vector<const nd::Entity*> markers() const;         ///< in their order in time
    void addMarker (double beat);
    /** 1: the next one after the playhead, -1: the one before. */
    void goToMarker (int direction);
    /** They are numbered in their order in time, from 1. */
    void goToMarkerNumber (int number);
    /** "3  Chorus", or only the number if nobody gave it a name. */
    static juce::String markerLabel (const nd::Entity&, int number);
    static juce::String tempoText (double bpm);
    /** From this marker on, up to the next one that has a tempo. 0: none of its own. */
    void setMarkerTempo (const juce::String& id, double bpm);

    // ---- click
    void setClickSettings (const nd::ClickSettings&);

    // ---- files
    /** Audio, or one project of another program. */
    // ---- the files behind the clips, see SessionMedia.cpp
    std::vector<juce::String> missingAudio() const;
    /** Audio in the folder of the project that nothing in it needs. */
    std::vector<juce::String> unusedAudio();
    /** Brings in what is missing, from where it once came. */
    void copyMedia();
    /** Files outside the project that it holds a copy of, by their shared names. */
    std::vector<std::pair<juce::String, juce::File>> movableMedia();
    void moveMedia (std::vector<std::pair<juce::String, juce::File>>);
    void findMissing (const juce::File& folder);
    /** The same for files that are still on their way from others. Takes only what is exactly the same sound. */
    void findLocally (const juce::File& folder);
    /** The folders that were looked through this way. From now on they are searched before a file is loaded, like the projects folder. */
    juce::StringArray searchFolders() const;
    juce::File ownProjects() const                  { return projectsFolder (settings); }
    void forgetSearchFolder (const juce::String& path);
    /** Measures the line to the host, or as the host the lines of all others one after the other, and tells the result. */
    void testLine();

    // ---- a look at everybody before it begins: SETTINGS > Connection check
    struct LineCheck { bool running = false; nd::lineTest::Result result; };
    /** What their sound card gets at this moment. */
    struct Signals
    {
        juce::String device;
        double rate = 0, at = 0;
        std::vector<std::pair<juce::String, float>> peaks;
    };
    /** Measures all lines one after the other, whoever asks. Everybody sees the results. */
    void checkLines();
    bool isCheckingLines() const                            { return testing || (! lines.empty() && std::any_of (lines.begin(), lines.end(), [] (auto& l) { return l.second.running; })); }
    /** Nothing as long as nobody has measured it. */
    const LineCheck* lineOf (int person) const              { const auto i = lines.find (person); return i != lines.end() ? &i->second : nullptr; }
    /** Everybody's program says for a few seconds what its inputs get. */
    void askForInputs();
    /** 0 is me. */
    const Signals* signalsOf (int person) const               { const auto i = theirSignals.find (person); return i != theirSignals.end() ? &i->second : nullptr; }
    void replaceMissing (const juce::String& name, const juce::File&);
    void deleteUnused (const std::vector<juce::String>& names);

    /** Sound, MIDI files and projects of other programs. */
    static bool canImport (const juce::File&);
    static bool isSound (const juce::File&);
    /** Each of them on a pad of its own, from this note on. */
    /** Says how many could not be taken, and why. */
    void tellUnread (const juce::Array<juce::File>&, const std::map<juce::String, nd::ImportedProject::Shared>&);
    void soundsToPads (const juce::String& rackId, int note, const juce::Array<juce::File>&);
    /** Onto one pad: in place of the sound of this layer, or each as one more. */
    void soundsToLayers (const juce::String& rack, int note, const juce::Array<juce::File>&, const juce::String& layer = {});
    /** Where a sound of the project came from, if it is still there. */
    juce::File originOf (const juce::String& sound) const;
    /** A clip is carried over the screen: whether the pads are there and would take it. "drop": they do. */
    std::function<bool (juce::Point<int> screen, const juce::String& clip, bool drop)> overPads;
    /** Each of them onto the pad of its note. */
    struct PadFile { int note = 0; juce::File file; bool chokes = false; };
    void soundsOntoPads (const juce::String& rackId, const std::vector<PadFile>&, const juce::String& mergeKey = {},
                         std::function<void (juce::StringArray notLoaded)> done = {});
    /** A preset of a Rack, or a rack of Ableton Live. */
    static bool isRack (const juce::File&);
    /** Where the presets lie, on this computer. */
    juce::File rackFolder() const;
    void saveRack (const juce::String& rackId, const juce::File& to);
    /** In place of the pads of this rack, or as a new track. */
    void loadRack (const juce::File&, const juce::String& rackId = {});
    /** The window with the pads of a rack. */
    std::function<void (const juce::String& rackId)> openPads;
    std::function<void()> openPluginManager;
    void importFiles (const juce::Array<juce::File>&, const juce::String& trackId, double beat);
    /** For whoever wants to know when something has been brought in. */
    struct Arrival
    {
        juce::String step;                                              ///< one step for undo together with others of this name
        std::function<void (const juce::String& trouble, const juce::StringArray& notes)> done;    ///< instead of a window with the notes
    };
    /** "bpm": the tempo they were made for, if they are to follow the song. */
    void importAudio (const juce::Array<juce::File>&, juce::String trackId, double beat, double bpm = 0, Arrival = {});
    void importProject (const juce::File&, Arrival = {});

    /** Templates: a track with its instrument, effects and settings, but without its clips. Projects of other programs work as well. They are beside the project, or with the own projects. */
    juce::File templateFolder();
    juce::Array<juce::File> templates();
    juce::Result saveTemplate (const juce::String& trackId, const juce::File& to);
    void loadTemplate (const juce::File&, Arrival);
    /** Takes tracks over from another TORCH project, with their files. */
    void takeOver (std::shared_ptr<nd::StoredProject>, const nd::edits::Wishes&);
    /** What this project was here just before the session of now took the place of it. Nothing without such a state. */
    std::shared_ptr<nd::StoredProject> ownVersion() const;
    /** Whether there is one, and it is not the same as what everybody has. */
    bool hasOwnVersion() const;
    /** A project that is to take the place of this one: of TORCH, or of another program. */
    static bool canOpen (const juce::File&);
    std::function<void (const juce::File&)> onOpenProject;
    /** All its tracks come into this one, in one step. A TORCH project or one of another program. */
    void addProject (const juce::File&);
    std::vector<RecentProject> recentProjects() const           { return RecentProject::load (settings); }
    /** Whether there is something with two channels on an audio track. */
    bool isStereo (const juce::String& trackId);
    /** Every one of these tracks becomes two below it, see edits::splitToMono. */
    void splitToMono (const std::vector<juce::String>& tracks);
    /** Says what is in the way, or nothing if it has begun. Until it is done the engine is silent and stays as it is;
        what the others change arrives, and is heard afterwards. */
    juce::String startRender (nd::RenderJob::Order, std::function<void (const std::vector<nd::RenderJob::Outcome>&)> done);
    void stopRender();
    const nd::RenderJob* renderJob() const          { return rendering.get(); }
    void exportAaf (const juce::File&);
    /** Turns the WAV files of an older project into FLAC, for everybody. */
    void compressAudio();
    double lengthInSeconds() const;
    const Wave* waveFor (const juce::String& file);
    /** Tells when more of a wave can be drawn. */
    WaveMaps waves { formats };

    // ---- warp
    /** The selected clip if it is audio, otherwise nullptr. */
    const nd::Entity* selectedAudio() const;
    /** The equaliser of the selected clip, below the tracks. Only here. */
    void showClipEq (bool);
    bool clipEqShown = false;
    /** Changes a clip together with its partners in an edit group. */
    void performWarp (const nd::Changes&, const juce::String& mergeKey = {});
    /** Sounds that are still being stretched. */
    int warping() const                             { return warper->waiting(); }
    bool isWarpReady (const nd::Entity& clip) const;
    /** Both listen to the file in the background first. */
    void detectTempo (const juce::String& clip);
    void quantiseClip (const juce::String& clip);

    // ---- editing with the current selection
    void deleteSelection();
    void splitAtCursor();
    /** "times" copies, one after the other. */
    void duplicateSelection (int times = 1);
    /** Of the clips meant: the chosen ones under the playhead, otherwise whatever is under it on the chosen tracks. With a range, its edges count. */
    void trimToCursor (bool end);
    void fadeToCursor (bool out);
    /** Fades across the edges of clips inside the range. */
    void fadeSelection();
    void healSelection();
    /** The selected part becomes one new file on every track. The others render it themselves. */
    void consolidateSelection();
    /** Moves the chosen clips, or the range, by the grid, or by the next larger step. */
    void nudge (int direction, bool larger);
    /** The next edge of a clip on the chosen tracks. */
    void goToEdge (int direction);
    /** The selection goes to the track above or below. */
    void moveSelectionToTrack (int direction);
    void goToEnd();
    void copySelection();
    void cutSelection();
    void paste();
    void pasteClips();

    const nd::ServerAddress& serverAddress() const      { return address; }
    void showMessage (const juce::String&, double forMs = 5000);
    juce::String getMessage() const;

    /** Calls back once the device of the voice chat is known to work. Not at all if it does not. */
    void beginTalking();
    void withVoiceDevice (std::function<void()>);
    bool isCheckingVoice() const                    { return checkingVoice; }
    /** The names of the devices whose drivers hang or crash. */
    static juce::String leftOutDevices();
    void setVoice (bool on);
    /** FILES SYNC PRIORITY MODE. Files get all the line can do. Who is in it cannot be in the voice chat or see videos; edits,
        the transport and the mouse still go through, and the settings of plugins less often. Until the program ends. */
    void setFilesFirst (bool on);
    bool isFilesFirst() const                       { return shared->isFilesFirst(); }
    /** False in that mode. Then the person is asked, and if they rather talk it goes off, and on "afterwards". */
    bool allowsTalk (std::function<void()> afterwards);
    std::function<void (std::function<void()> afterwards)> askFilesFirst;

    /** What everybody has done since this program came into the project. */
    const nd::actions::Log& actions() const         { return done; }

    // ---- the project's folder
    nd::ProjectFolder& folder()                     { return shared->folder(); }
    juce::String projectTitle() const               { return shared->projectTitle(); }
    /** Writes the project with everything it needs into a new folder. */
    void saveCopy (const juce::File& folder);

    // ---- the neural network that can use the program. Personal; what it changes in the song is there for everybody
    nd::ai::Assistant& assistant()                  { return *helper; }
    nd::ai::Speech& speech()                        { return *ears; }
    void setAssistant (const nd::ai::Assistant::Settings&);
    /** Lets programs on this computer, such as Claude Code, use the same tools. Off until somebody switches it on; it stays as it is for all projects. */
    void setOutsideHelp (bool);
    bool hasOutsideHelp() const                     { return outside != nullptr; }
    /** The settings that such a program wants, with the key. Not for others. */
    /** For when somebody has seen the old one. */
    void renewOutsideKey();
    juce::String outsideHelpText() const;
    /** The language somebody speaks to it: "ru", "en", "de", or empty for any. */
    juce::String spokenLanguage() const;
    /** Listens to the microphone of the voice chat, until it is called again or the person has finished. Then it asks. */
    void talkToAssistant();
    void stopTalking();                             ///< forgets what was heard
    bool isTalking() const                          { return talking; }
    float loudnessOfTalk() const                    { return talkLevel; }
    /** The menus of the program, set by whoever owns them. */
    std::function<juce::StringArray (bool withPlaces)> menuItems;
    std::function<bool (const juce::String&)> chooseMenuItem;
    static juce::StringArray cannotBeUndone()       { return { "Close project", "Forget all MIDI mappings", "Compress audio (FLAC)" }; }

    // ---- text chat. The messages are in client().chat()
    /** "temporary": made only for this, and deleted afterwards. */
    void sendInChat (const juce::Array<juce::File>&, bool temporary = false);
    void sendInChat (const juce::Image&);
    /** Gets the picture, video or sound from this address and sends it. "otherwise" if there is none. */
    void sendFromWeb (const juce::String& address, std::function<void()> otherwise);

    /** While the chat is open, nothing counts as unread. */
    void setChatOpen (bool);
    /** I am writing something: the others see that for a moment. */
    void tellTyping();
    /** Who else is writing now. */
    juce::StringArray whoTypes() const;
    int unreadMessages() const                      { return unread; }
    /** Somebody has written while the chat is closed. */
    std::function<void (const juce::String& from)> onUnread;

    // ---- the voice chat
    /** How loud this person is, only here: 0 to 2. */
    float voiceGain (const juce::String& name) const;
    void setVoiceGain (const juce::String& name, float);
    /** How loud I am for everybody, and whether noise is taken out of my voice. */
    float ownVoiceGain() const                      { return talk->cleaner.gain; }
    void setOwnVoiceGain (float);
    bool isVoiceClean() const                       { return talk->cleaner.removesNoise; }
    void setVoiceClean (bool);
    void saveDevices();
    /** The devices of the voice chat that are being waited for, or nothing. */
    const juce::String& missingVoiceDevices() const         { return voiceMissing; }
    std::unique_ptr<juce::XmlElement> voiceDevice() const   { return settings.getXmlValue ("voiceDevice"); }

    /** Small things that this person's program remembers. */
    juce::String preference (const juce::String& key) const                 { return settings.getValue (key); }
    void setPreference (const juce::String& key, const juce::String& v)     { settings.setValue (key, v); }

private:
    Session (Settings, juce::PropertiesFile&);
    const Wave* waveOf (const juce::String& name, const juce::File& source);

    juce::PropertiesFile& settings;
    std::unique_ptr<nd::Server> server;
    /** How somebody was when I last looked, see watchPeople. */
    struct Seen
    {
        bool voice = false, alone = false, observer = false, records = false, filesFirst = false, weak = false;
        int videos = 0;
        std::set<juce::String> armed;
    };
    std::map<juce::String, Seen> seenPeople;
    nd::Client::Transport toldTransport;
    nd::actions::Log done;
    void tell (const juce::String& person, const juce::String& text, const juce::String& key = {});
    void editsCame (const nd::Document& before, const nd::Transaction&);
    void transportCame();
    void watchPeople();
    std::unique_ptr<nd::Client> shared;
    std::unique_ptr<nd::PluginLibrary> plugins;
    std::unique_ptr<nd::lossless::Unpacked> unpacked;
    std::unique_ptr<nd::EngineBridge> audio;
    std::unique_ptr<nd::RenderJob> rendering;
    std::unique_ptr<nd::CarryOver> carrying;            ///< settings of old plugins, during an import
    /** Where the engine plays a shared file from. */
    juce::File soundFile (const juce::String& name) const   { return nd::warp::isMade (name) ? warper->get (name) : unpacked->get (name, shared->files().fileFor (name)); }
    std::unique_ptr<nd::warp::Warper> warper;
    /** The engine follows the document, and the files that are here. */
    void sync();
    /** Whether all of it can be heard here already. */
    bool isAllHere() const;
    std::unique_ptr<nd::VoiceChat> talk;

    std::unique_ptr<nd::InputShare> inputShare;     // so is this
    std::map<juce::String, juce::String> listening; ///< tracks, and whom I hear there
    void followInputs();
    std::set<juce::String> streamed;                ///< MIDI tracks that I play for everybody
    std::map<juce::String, nd::playing::Sender> keysOut;
    struct KeysIn
    {
        nd::playing::Receiver receiver;
        bool forAll = false;                        ///< not only for those who listen to an armed track
    };
    std::map<std::pair<int, juce::String>, KeysIn> keysIn;      ///< by person and track
    void played (const std::vector<std::pair<juce::String, juce::MidiMessage>>&);
    void followKeys();
    void keysTold (int from, const juce::String& track, const juce::String& text);
    void trackLost (const juce::String& track, const juce::String& by);
    void tellRecording (bool on);
    void couple();
    void followMultiRec();
    std::vector<double> roomShifts;                 ///< ms, during a recording: how far my copy is ahead of the one that is heard
    void followRoom();
    std::optional<double> heardHere() const;
    /** Says what it did. */
    juce::String shiftToRoom (std::vector<nd::EngineBridge::Recording>&);
    bool startsForOthers();
    juce::String recordsWhere;              ///< the name of the colleague whose tracks my REC is for
    bool ledRecording = false;              ///< they record because I said so, and I do not
    bool coupled = false;                   ///< in SOLO VIEW, but on the shared transport for this one recording
    double coupledAt = 0;
    std::optional<double> recordLater;      ///< from there, as soon as the shared transport stands there
    void recordingTold (bool on);

    static constexpr const char* observerText = "YOU ARE AN OBSERVER: YOU LISTEN, WATCH AND POINT. THE HOST CAN CHANGE THAT";
    juce::int64 lookedAt = -1;
    std::set<juce::String> lookedFor;           ///< on this computer, before they were loaded
    void lookBeforeLoading();
    void lookIn (const juce::Array<juce::File>&, bool quiet);
    std::map<int, juce::String> lineTests;      ///< who is asked, and what they said
    struct Own
    {
        std::shared_ptr<nd::StoredProject> project;
        juce::Time changed;
        juce::int64 comparedAt = -1;
        bool differs = false;
    };
    mutable Own own;
    bool testing = false, quietTest = false;
    std::map<int, LineCheck> lines;
    std::map<int, Signals> theirSignals;
    std::map<int, double> inputsAsked;          ///< by whom, and when the last time
    double inputsTold = 0;
    /** The highest value of each channel since it was looked at, only while somebody wants to know. */
    struct InputPeaks { std::atomic<bool> on { false }; std::array<std::atomic<float>, 64> channels {}; };
    std::shared_ptr<InputPeaks> inputPeaks = std::make_shared<InputPeaks>();
    void testLines();
    void lineIs (int person, const LineCheck&);
    void tellInputs();
    void inputsCame (int from, const juce::String& json);
    void runLineTest (std::function<void (const nd::lineTest::Result&)>);
    void lineTested (int person, const juce::String& result);
    juce::String lineText (const nd::lineTest::Result&, const juce::String& way, const juce::String& who) const;
    void showLineTests();
    bool joined = true, wasObserver = false;
    /** How it was before these ten seconds. */
    struct Hushed { bool voice = false, alone = false; std::set<juce::String> armed; };
    std::optional<Hushed> hushed;
    void followTransport (bool);
    void shareColumns();
    void viewCame();
    void placeCame();
    void modesCame();
    void changeModes (Modes);
    void useModes (Modes);
    void followModes();
    bool sharesModes() const                        { return joined || aloneShares ("Transport"); }
    bool modesShared = true;
    std::optional<Modes> ownModes;                  ///< for when they are not shared any more
    /** How it looked before I joined the others. */
    struct Look { ViewState view; Place place; };
    std::optional<Look> ownLook;
    void join (bool on, bool withMyView);
    void viewOffered (const nd::Client::Note&);
    void followOffers();
    struct { double until = 0; std::set<int> waiting; } offering;
    void peopleChanged();
    juce::String lastPointer;
    struct Holding { nd::Changes changes; double at = 0; };
    std::map<int, Holding> holding;                 ///< what is in the hands of the others
    mutable bool handsMoved = false;
    mutable nd::Document inHands;
    juce::var myDrag;
    double dragSentAt = 0;
    void liveCame (int from, const juce::String& key, const juce::var&);
    void followHandsOfOthers();

    std::unique_ptr<nd::InternetHost> internet;
    juce::String internetTold;
    double inviteWanted = 0;
    void followInternet();
    nd::ServerAddress address;
    /** No other Torch on this computer has the folder open. */
    std::unique_ptr<juce::InterProcessLock> folderLock;
    static std::unique_ptr<juce::InterProcessLock> lockFolder (const juce::File&);
    void projectCame();                 // signed in: a guest's folder is chosen now
    void folderChanged();
    /** A guest has a copy of the project file too. */
    void keepCopy (bool now);
    void keepView();
    juce::File viewFile() const         { return shared->folder().data().getChildFile ("view.json"); }
    /** What was said to the assistant in a project, on this computer only. */
    static juce::File assistantFile (const juce::File& projectFolder)      { return projectFolder.getChildFile ("Data").getChildFile ("assistant.json"); }
    bool viewWasChanged = false;
    bool checkingVoice = false;
    std::optional<Offer> offered;
    std::optional<double> pointerAt;
    std::optional<nd::Loop> loopLater;
    void followPointer();
    juce::File copyFile;
    juce::int64 copiedAt = -1;
    /** While the host changes. */
    struct Handing
    {
        int to = 0;                         ///< the host waits for this person. 0: nobody
        double since = 0;
        int asked = 0;                      ///< I am to be the host, says this person
        int port = 0;
        bool overInternet = false, moving = false;
    };
    Handing handing;
    bool talkAgain = false;                 ///< the voice chat goes on once the new host is there
    std::unique_ptr<nd::InternetHost> soon; ///< tells the id that this computer will have as the host
    void handingTold (const nd::Client::Note&);
    void followHanding();
    int consolidating = 0;                      ///< files that are being rendered here
    std::map<juce::String, double> uploadLater; ///< made by everybody, and sent only if the host has not got it by then
    void renderRecipe (const nd::consolidate::Recipe&, const juce::String& wanted, std::function<void (const juce::String& file)>);
    void consolidateTold (const nd::Client::Note&);
    void followConsolidating();
    void handingTo (const juce::String& name, const nd::ServerAddress&);
    void switchTo (const Settings&, int ms);
    int toldMissing = -1;                   ///< files of the copy that are not here yet, as the list of projects has it
    double lastCopy = 0;
    // what this person can undo, kept in the project folder
    juce::File historyFile() const;
    juce::File openMark() const         { return shared->folder().data().getChildFile ("open.txt"); }
    juce::String historyOf;             ///< the project whose steps have been read
    int historyKept = 0;                ///< its version when it was written last
    void readHistory();
    juce::String voiceMissing;          ///< devices of the voice chat that were told to be missing
    void watchVoiceDevices();
    void keepHistory();
    juce::String inviteText;
    std::unique_ptr<nd::NearbyHost> nearby;
    std::vector<nd::Server::Visitor> visitors;
    void followVoices();

    struct Asked { double since = 0; int person = 0; };     ///< person: who is doing it, 0 while nobody has answered
    std::map<juce::String, Asked> asked;                    ///< by track
    struct Order { juce::String track; int person = 0; double sampleRate = 48000; int tries = 0; };      ///< person 0: for myself, to freeze the track
    std::vector<Order> orders;                              ///< from the others; the first one is being done
    std::unique_ptr<nd::TrackFreezer> freezer;
    void noteArrived (const nd::Client::Note&);
    bool canFreeze (const juce::String& trackId) const;
    void followFreezing();
    void freezeNext();
    void frozen (const nd::Document& madeFrom, juce::File);
    juce::String nameOfPerson (int id) const;
    void fetchFrozen();

    /** Does something that may change the tempo. While playing, everybody stays on the beat that is heard now. */
    void keepingPlace (const std::function<void()>&);
    void documentChanged (const std::set<juce::String>& ids);
    /** Whether nothing but faders and pans has moved, on tracks that are known already. */
    bool onlyFadersMoved (const std::set<juce::String>& ids);
    int pictures = 0;
    std::map<juce::String, nd::Entity> knownTracks;     ///< as they were last time, without volume and pan
    nd::TempoMap knownTempo;

    bool together = true;
    bool slow = false;                      ///< then it does not follow the shared transport either
    bool follows() const                            { return together && ! slow; }
    bool localPlaying = false;
    double gridBefore = 1;
    double localBeat = 0, localSince = 0;       // position when not following the shared transport
    nd::Loop localLoop, engineLoop;
    double engineStarted = 0, lastCheck = 0, lastPresence = 0;
    /** Who plays alone hears no corrections: the clock follows the sound card by that many ms, until the transport is set anew. */
    double lateBy = 0;
    std::pair<double, double> lateSince, alignedTo;     ///< the transport they belong to: time, beat
    double late() const;
    juce::String lastPresenceText;
    Health health;
    double lastHealth = 0;
    int lostBefore = 0, arrivedBefore = 0;
    void measureHealth();
    /** What each of the others has said about their files, and when. */
    struct Told { std::vector<nd::FileSync::Transfer> files; double at = 0; };
    std::map<int, Told> theirTransfers;
    bool toldTransfers = false;
    void tellTransfers();
    std::map<juce::String, juce::String> titles;    ///< of files, by the beginning of their name. Also of those whose clips have gone
    void learnTitles();
    double offlineSince = 0;
    void stateChanged();

    std::set<nd::automation::Target> shownLines;
    struct Hand { nd::automation::Line movement; double first = 0, value = 0; bool writing = false, free = false; };     // free: nobody holds it any more
    std::map<nd::automation::Target, Hand> hands;
    void followHands();
    std::set<nd::automation::Target> armedLines;
    nd::automation::Stretch lineClipboard;          ///< only while it is newer than the copied clips
    std::optional<nd::automation::Target> lastLine;
    bool automating = false, automatingPlayed = false;
    void toggleRecordAlone();
    void stopAutomating();
    bool writes (const nd::automation::Target&) const;
    void write (const nd::automation::Target&, const Hand&);

    nd::ControlMap controlMap;
    bool mapping = false;
    std::function<void (const nd::automation::Target&)> picked;

    void followExternal();
    void stopAt (double beat);
    double playedFrom = 0;                          ///< where playing began, or was sent to since
    std::optional<double> playUntil, returnTo;      ///< the end of the selection; the place to return to once a recording is over
    void followSelectionEnd();
    void playFrom (double beat);
    double leadBeat() const;                ///< in the song
    bool external = false;
    juce::String leadsTempo, leadsStart;        ///< the inputs
    static constexpr const char* byOsc = "osc";
    static constexpr const char* byAnyMidi = "any";
    bool anyMidi = false;                       ///< no input is ticked, so the first that says something leads
    bool leadHasPlace = false;                  ///< OSC only: it also tells where it is
    bool isExternalWhole() const                { return leadsTempo.isNotEmpty() && leadsTempo == leadsStart && (leadsTempo != byOsc || leadHasPlace); }
    void lookWhoLeads();
    nd::ExternalClock::State lead, starter;
    int leadStarts = 0, leadLooks = 0;
    double pullError = 0, pullSpeed = 0;                    ///< how far the engine is behind the common time, and what is done about it, see pullIn()
    int pullLooks = 0, farLooks = 0;
    double leadError = 0, leadSpeed = 0, leadSince = 0, leadTempo = 0, leadTempoSince = 0;
    nd::automation::Target nextToMap;
    struct Turned { juce::String gesture; double at = 0; };
    std::map<nd::automation::Target, Turned> turned;        ///< by the hardware, a moment ago
    void midiCame (const juce::MidiMessage&);
    void press (const nd::automation::Target&);
    void turn (const nd::automation::Target&, double value);
    /** From 0 to 1, or -1 if the control is not in this project. */
    double standsAt (const nd::automation::Target&) const;
    void followTurned();
    void saveControls();

    std::set<juce::String> armed, deaf;
    std::set<juce::String>& monitored = setup.monitored;
    std::map<juce::String, Route>& routes = setup.routes;
    juce::File setupFile() const;
    void readSetup();
    void tidySetup();
    void keepSetup();
    void followSetup();
    void connectPorts();
    bool setupRead = false;
    double lastSetup = 0;
    nd::Setup keptSetup;
    juce::File keptAt;
    std::map<juce::String, juce::String> toldOutputs;                   ///< to the engine: what is here of it
    std::map<juce::String, std::vector<nd::EngineBridge::MidiTarget>> toldMidi;
    juce::String inputsHere;
    std::map<int, std::vector<nd::EngineBridge::Input>> theirInputs;
    std::set<int> mayArm;                   ///< persons who were allowed to
    std::map<juce::String, TheirInput> chosenThere;
    std::map<int, Card> theirCards;
    struct Lent { int to = 0; std::optional<juce::String> before; };
    std::map<juce::String, Lent> lent;      ///< tracks that somebody else has armed here, and the input I had chosen
    void giveBackInputs();
    void cardTold (const nd::Client::Note&);
    void askForCard (int person, const juce::String& trackId, const juce::String& input, std::function<void()> then);
    std::map<juce::String, LiveWave> liveWaves;
    std::map<juce::String, LiveNotes> liveNotes;
    double lastNotes = 0, allNotesSent = 0;
    void followLiveNotes();
    void notesCame (const juce::String& track, const juce::var&);
    std::map<juce::String, nd::MidiRules> midiIn, midiOut;
    std::unique_ptr<KeyPiano> piano;            ///< goes before the engine
    void followPiano();
    double lastWave = 0, onlySince = 0;
    void applyInputs (bool again = false);
    void followStreams (std::map<juce::String, nd::InputShare::Source>& out, std::map<juce::String, nd::InputShare::Whose>& in, std::set<juce::String>& tracks);
    void followLiveWaves();
    double lastRemotes = 0;
    juce::String seenRemotes;
    void waveCame (const juce::String& track, const juce::var&);
    void armWished (const nd::Client::Note&);
    void saveMap (const char* key, const juce::var&);
    ShowSettings show;
    std::unique_ptr<nd::ShowFeed> feed;             ///< the engine keeps a pointer to it
    std::unique_ptr<nd::OscLink> osc;
    std::unique_ptr<nd::ShowNet> net;
    bool seesTouch = false;
    std::vector<nd::ShowFeed::Entry> shownNow;
    bool shows = false;
    double lastShow = 0;
    std::pair<juce::String, std::pair<double, juce::String>> oscMoves;
    void startShow();
    void saveShow();
    void followShow();
    void oscWish (const nd::OscLink::Wish&);
    void startOsc (const juce::var& old);
    void readOscRows();
    double oscStands (const nd::automation::Target&) const;
    void oscControl (const nd::automation::Target&, const nd::OscLink::Wish&);
    juce::String oscStep (const juce::String& what);
    void readLiveSettings();
    bool recordWanted = false, recordReady = false;
    bool armForRecording();
    double recordedFrom = 0, lastBeat = 0;
    bool captureRefused = false;
    struct RecordMode { std::optional<bool> merge, punch; bool add = false; };
    RecordMode mainMode;
    std::map<juce::String, RecordMode> recordModes;         ///< of the tracks that have their own
    void changeRecordMode (const juce::String& track, const std::function<void (RecordMode&)>&);
    void keepRecordModes();
    void readRecordModes();
    /** One track with QuickPunch among the armed ones is enough: then all of them are recorded all the time. */
    bool wantsQuickPunch() const;
    std::vector<nd::edits::Span> punches;
    bool readyToRecord() const;
    nd::edits::TrackOrder trackOrder() const;
    std::set<juce::String> clipsAtCursor (double beat) const;
    std::vector<juce::String> lanesOfTracks() const;
    double nudgeStep (bool larger) const;
    /** Goes back to only playing, wherever a recording was not asked for. */
    void restartCapture();
    juce::String faderGesture;
    std::map<juce::String, double> faderDistance;
    void applyArmed();
    void beginRecording();
    /** While the click counts, only the engine runs. The transport starts when the first beat is reached. */
    struct { bool on = false, told = false; double beat = 0; } counting;
    void startCounting();
    void followCounting();
    void cancelCounting();
    void endRecording();
    void recorded (std::vector<nd::EngineBridge::Recording>);

    void prepareWaves();
    bool wavesReady = false;                ///< every sound in the song has its wave
    double nextWave = 0;
    std::map<juce::String, std::unique_ptr<juce::AudioFormatReader>> readers;       ///< of the files that are seen very closely
    std::map<juce::String, std::vector<nd::draw::Stroke>> strokes;                  ///< by the name of the changed copy

    std::map<juce::String, float> levels, rmsLevels;
    std::map<juce::String, float> noteLevels;
    struct Levels { double at = 0; std::map<juce::String, float> sounds, rms, notes; };
    std::deque<Levels> comingLevels;                ///< and when they are heard
    double lastLevels = 0;

    struct Desk;
    std::unique_ptr<nd::ai::Desk> desk;
    std::unique_ptr<nd::ai::Assistant> helper;
    std::unique_ptr<nd::ai::Desk> outsideDesk;      ///< with steps for undo of its own
    std::unique_ptr<nd::ai::Mcp> outside;
    juce::String startOutsideHelp();                ///< what went wrong, or nothing
    std::unique_ptr<nd::ai::Speech> ears;
    bool talking = false;
    float talkLevel = 0;
    double lastListen = 0;
    nd::ai::Pause pause;
    void followTalk();
    void startAssistant (const juce::File& settingsFolder);
    void talked();

    bool loaded = false;

    bool chatOpen = false;
    int unread = 0;
    void chatCame (const nd::Client::ChatMessage&, bool isNew);
    std::map<int, double> typing;           ///< by person: when they last did
    double toldTyping = 0;
    int seenTyping = 0;
    void followTyping();

    juce::String notice;
    double noticeUntil = 0;

    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void updateEngineTransport();
    void pullIn (double behind);
    void stopPulling();
    void sendPresence();
    bool hasAudioDevice() const;
    void share (juce::Array<juce::File>, std::function<void (std::map<juce::String, nd::ImportedProject::Shared>)>, const juce::String& title = "IMPORTING",
                std::function<void (const juce::File&, const nd::ImportedProject::Shared&)> each = {},
                nd::ProjectFolder::Kind = nd::ProjectFolder::Kind::audio, const juce::String& called = {},
                std::function<void (const juce::File&)> prepare = {});
    std::set<juce::String> usedAudio() const;
    void keepOrigins (const std::map<juce::String, nd::ImportedProject::Shared>& imported);
    void relink (std::map<juce::String, juce::File> found, std::function<void (int back)> done);
    const std::map<nd::automation::Target, nd::automation::Line>& movements() const;    ///< kept until the document changes
    mutable std::map<nd::automation::Target, nd::automation::Line> knownMovements;
    mutable bool knowsMovements = false;
    nd::ImportedProject::Insert insertFor (const nd::ImportedProject::Plugin&);
    std::unique_ptr<juce::PluginDescription> successorOf (const nd::ImportedProject::Plugin&) const;     ///< the VST3 of a plugin in another form
    void addImported (std::shared_ptr<nd::ImportedProject>, const juce::String& program, const juce::String& rack, Arrival = {});
    /** The files of something that was unpacked into this folder become shared ones. "done" gets their names here. */
    void shareUnpacked (std::shared_ptr<nd::StoredProject>, std::shared_ptr<juce::File> folder, const juce::String& title, std::function<void (const std::map<juce::String, juce::String>&)> done);
    void connectImported (const nd::ImportedProject::Places&);
    void carryOver (std::shared_ptr<nd::ImportedProject>, const juce::String& program, const juce::String& rack, Arrival = {});
    static void showReport (const juce::String& title, const juce::String& text, const juce::StringArray& lines);
    juce::ThreadPool importers { juce::jlimit (1, 6, juce::SystemStats::getNumCpus() - 1) };

    JUCE_DECLARE_WEAK_REFERENCEABLE (Session)
};
