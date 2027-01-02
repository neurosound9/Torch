#include "aaf/AafExport.h"
#include "ai/Assistant.h"
#include "ai/Mcp.h"
#include "core/LiveKeys.h"
#include "app/Keymap.h"
#include "app/KeyPiano.h"
#include "engine/ClockOut.h"
#include "core/Setup.h"
#include "net/Pieces.h"
#include "app/Gif.h"
#include "app/WaveMaps.h"
#include "app/NameGuard.h"
#include "app/Recent.h"
#include "app/Touch.h"
#include "ai/Speech.h"
#include "app/KeySets.h"
#include "engine/Consolidate.h"
#include "net/LineTest.h"
#include "core/Actions.h"
#include "core/History.h"
#include "core/Midi.h"
#include "core/MidiImport.h"
#include "core/Silence.h"
#include "core/Edits.h"
#include "core/Conflict.h"
#include "core/Effects.h"
#include "core/ControlMap.h"
#include "core/Routing.h"
#include "core/ProjectImport.h"
#include "engine/EngineBridge.h"
#include "engine/ClipEq.h"
#include "engine/PluginState.h"
#include "net/Nearby.h"
#if TORCH_LINK_INSIDE
 #include <TorchLinkData.h>
#endif
#include "net/ChatLog.h"
#include "video/VideoLink.h"
#include "net/Client.h"
#include "net/Server.h"
#include "net/StoredProject.h"
#include "app/WindowInput.h"
#include "voice/InputShare.h"
#include "voice/Cleaner.h"
#include "voice/SteadyDevice.h"
#include "core/Fade.h"
#include "core/Freeze.h"
#include "engine/Aiff.h"
#include "engine/Lossless.h"
#include "engine/Warper.h"
#include "engine/TrackFreezer.h"
#include "engine/AheadDevice.h"
#include "engine/CarryOver.h"
#include "engine/RenderJob.h"
#include "net/OscLink.h"
#include "../touchdesigner/TorchNet.h"
#include "net/ShowNet.h"
#include "voice/DeviceGuard.h"
#include "core/Pads.h"
#include "core/Slices.h"
#include "net/RackFile.h"
#include "engine/Sampler.h"
#include <juce_cryptography/juce_cryptography.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include <iostream>
#undef near    // windows.h, which TorchShare.h includes, makes them macros
#undef far

using namespace nd;
using juce::File;

static int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (! (x)) { ++failures; std::cout << "FAILED " << __FILE__ << ":" << __LINE__ << "  " #x << std::endl; } } while (false)

static bool isNear (double a, double b, double tolerance = 1.0e-5)   { return std::abs (a - b) <= tolerance; }

struct TempFolder
{
    File f = File::createTempFile ("nnt");
    TempFolder()        { f.createDirectory(); }
    ~TempFolder()       { f.deleteRecursively(); }
};

static const auto comp1 = PluginRef { 0x1234abcd, "Comp: One", false }.toString(), synth1 = PluginRef { -5, "Synth", true }.toString();

static Transaction tx (Changes c, String who = "A")     { return { newId(), who, std::move (c) }; }


/** One audio track with one ten-second clip. */
struct Fixture
{
    Document d;
    String track, playlist, clip = "clip";

    Fixture()
    {
        d.apply (tx (edits::addTrack (d, "audio", "Vox", &track)));
        playlist = d.activePlaylist (track)->id;
        d.apply (tx ({ Change::add (clip, "audio", { { "parent", playlist }, { "start", 4.0 }, { "length", 10.0 }, { "source", 10.0 },
                                                     { "file", String::repeatedString ("a", 64) + ".wav" } }) }));
    }
};

//==============================================================================
static void testDocument()
{
    Fixture f;
    auto& d = f.d;
    CHECK (d.find (f.clip) != nullptr);
    CHECK (isNear (d.find (f.clip)->num ("length"), 10));

    d.apply (tx ({ Change::set (f.clip, { { "gain", 1000.0 }, { "nonsense", 1 }, { "file", "../../etc/passwd" } }) }));
    CHECK (isNear (d.find (f.clip)->num ("gain"), 24));
    CHECK (d.find (f.clip)->props.count ("nonsense") == 0);
    CHECK (Document::isValidFileName (d.find (f.clip)->str ("file")));

    // audio can't be put on a track directly, and a note needs a MIDI clip
    CHECK (d.apply (tx ({ Change::add ("x", "audio", { { "parent", f.track } }) })).empty());
    CHECK (d.apply (tx ({ Change::add ("x", "note", { { "parent", f.clip } }) })).empty());
    CHECK (d.apply (tx ({ Change::set ("nobody", { { "start", 1 } }) })).empty());

    Document copy;
    CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (d.toVar())), copy));
    CHECK (copy == d);
    CHECK (copy.fingerprint() == d.fingerprint());

    d.apply (tx ({ Change::del (f.track) }));
    CHECK (d.all().size() == 2);            // the project and the master, which can't be deleted
    d.apply (tx ({ Change::del (Document::masterId), Change::del (Document::projectId) }));
    CHECK (d.all().size() == 2);
}

static void testWarp()
{
    using namespace warp;
    // ---- clips
    Fixture f;
    auto& d = f.d;
    const auto clip = [&]() -> const Entity& { return *d.find (f.clip); };
    const auto does = [&] (Changes c) { d.apply (tx (std::move (c))); };
    const auto file = clip().str ("file");
    CHECK (toText (parse ("0:0;1500000:1250000;900:5;nonsense;2000000:x;3000000:3000000")) == "0:0;1500000:1250000;3000000:3000000");
    CHECK (soundOf (d, clip()).file == file);
    does (setOn (d, f.clip, true));
    CHECK (isNear (clip().num ("tempo"), 120) && ! needsRecipe (d, clip()) && isNear (edits::spanOf (d, clip()).length(), 10));
    does (setTempo (d, f.clip, 100));                       // 10 s at 100 are 16.667 beats, at 120 they take 8.333 s
    CHECK (needsRecipe (d, clip()) && isNear (edits::spanOf (d, clip()).length(), 10.0 * 100 / 120));
    does ({ Change::set (Document::projectId, { { "bpm", 100 } }) });
    CHECK (! needsRecipe (d, clip()) && isNear (edits::spanOf (d, clip()).length(), 10));
    does ({ Change::set (Document::projectId, { { "bpm", 200 } }) });
    CHECK (isNear (edits::spanOf (d, clip()).length(), 5));
    does ({ Change::set (Document::projectId, { { "bpm", 120 } }) });
    does ({ Change::set (Document::projectId, { { "multiRec", true } }) });         // MULTI REC belongs to the project
    CHECK (d.project().flag ("multiRec"));

    // cutting: the same sound, and the two halves meet at the same place of the file
    const auto whole = soundOf (d, clip());
    const auto cut = edits::split (d, f.clip, 10);
    does (cut);
    const auto& right = *d.find (cut[1].id);
    CHECK (soundOf (d, clip()).file == whole.file && soundOf (d, right).file == whole.file);
    CHECK (isNear (soundOf (d, right).offset, 3) && isNear (edits::spanOf (d, right).start, 5) && isNear (edits::spanOf (d, right).end, 2 + 10.0 * 100 / 120));
    does (edits::trim (d, right.id, 11, 100));
    CHECK (isNear (soundOf (d, right).offset, 3.5) && isNear (edits::spanOf (d, right).end, 2 + 10.0 * 100 / 120, 1.0e-4));
    does (edits::trim (d, f.clip, 0, 100));
    CHECK (isNear (clip().num ("start"), 4) && isNear (clip().num ("length"), 10, 1.0e-4));

    // pins
    does (addPin (d, f.clip, 8));                           // 2 s of the song in, 2.4 s of the file
    auto pins = pinsOf (clip());
    CHECK (pins.size() == 3 && isNear (pins[1].source, 2.4) && isNear (pins[1].time, 2.4));
    does (movePin (d, f.clip, 1, 9));
    pins = pinsOf (clip());
    CHECK (isNear (pins[1].source, 2.4) && isNear (pins[1].time, 3.0) && isNear (sourceAt (pins, 1.5), 1.2) && isNear (timeAt (pins, 1.2), 1.5));
    CHECK (isNear (endOf (clip()), 10) && isNear (sourceAt (pins, 12), 12));
    CHECK (needsRecipe (d, clip()) && soundOf (d, clip()).file != whole.file);
    does (movePin (d, f.clip, 1, 500));
    CHECK (pinsOf (clip()).size() == 3 && pinsOf (clip())[1].time < 10);
    does (deletePin (d, f.clip, 1));
    CHECK (clip().str ("pins").isEmpty());
    // hits a little beside the grid
    does (setTempo (d, f.clip, 120));
    does (quantise (d, f.clip, { 0.52, 0.98, 1.53, 1.6, 2.0 }, 1));
    pins = pinsOf (clip());
    CHECK (pins.size() == 6);
    for (size_t i = 1; i < 5; ++i)
        CHECK (isNear (pins[i].time, 0.5 * (double) i) && isNear (pins[i].source, std::vector<double> { 0, 0.52, 0.98, 1.53, 2.0 }[i]));
    does (setOn (d, f.clip, false));
    CHECK (soundOf (d, clip()).file == file && isNear (clip().num ("length"), 10));

    // ---- sound
    TempFolder folder;
    constexpr double rate = 48000;
    const auto save = [&] (const char* name, double seconds, auto sample)
    {
        juce::AudioBuffer<float> b (2, (int) (seconds * rate));
        for (int i = 0; i < b.getNumSamples(); ++i)
            for (int c = 0; c < 2; ++c)
                b.setSample (c, i, (float) sample (i / rate, c));
        const auto to = folder.f.getChildFile (name);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (to), rate, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return to;
    };
    const auto load = [] (const File& from)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (from));
        juce::AudioBuffer<float> b (2, r != nullptr ? (int) r->lengthInSamples : 0);
        if (r != nullptr)
            r->read (&b, 0, b.getNumSamples(), 0, true, true);
        return b;
    };
    const auto frequency = [&] (const juce::AudioBuffer<float>& b)
    {
        int ups = 0;
        const int from = b.getNumSamples() / 4, to = from * 3;
        for (int i = from; i < to; ++i)
            ups += b.getSample (0, i) <= 0 && b.getSample (0, i + 1) > 0 ? 1 : 0;
        return ups * rate / (to - from);
    };
    const auto sine = save ("sine.wav", 4, [] (double t, int) { return 0.4 * std::sin (juce::MathConstants<double>::twoPi * 440 * t); });
    const auto made = folder.f.getChildFile ("made.wav");
    for (int mode : { rhythmic, complex, repitch })
        for (double scale : { 0.75, 1.5 })
        {
            made.deleteFile();
            Recipe r { "x.wav", mode, 0, scale, 0, 4, {} };
            CHECK (make (r, sine, made));
            const auto b = load (made);
            CHECK (std::abs (b.getNumSamples() - 4 * scale * rate) < 2);
            const auto hz = frequency (b);
            CHECK (isNear (hz, mode == repitch ? 440 / scale : 440, 3));
            CHECK (isNear (b.getMagnitude (0, b.getNumSamples() / 4, b.getNumSamples() / 2), 0.4, 0.06));
        }
    {
        made.deleteFile();
        CHECK (make ({ "x.wav", rhythmic, 12, 1, 0, 4, {} }, sine, made));
        CHECK (isNear (frequency (load (made)), 880, 6));
        std::atomic<bool> stop { true };
        made.deleteFile();
        CHECK (! make ({ "x.wav", rhythmic, 12, 1, 0, 4, {} }, sine, made, &stop) && ! made.existsAsFile());
        CHECK (folder.f.getNumberOfChildFiles (File::findFiles) == 1);
    }

    // a drum loop of 2 bars at 97 bpm, a little loose, with a quiet hat between the beats
    const std::vector<double> loose { 0, 0.018, -0.02, 0.012, 0.0, -0.015, 0.02, -0.01 };
    std::vector<double> places;
    for (size_t i = 0; i < 8; ++i)
        places.push_back ((double) i * 60 / 97 + loose[i]);
    juce::Random random (5);
    const auto loop = save ("loop.wav", 8 * 60.0 / 97, [&] (double t, int)
    {
        double s = 0;
        for (auto p : places)
            if (t >= p && t < p + 0.25)
                s += std::exp (-(t - p) * 25) * (0.5 * std::sin (juce::MathConstants<double>::twoPi * 90 * (t - p)) + 0.35 * (random.nextDouble() - 0.5));
        const auto hat = std::fmod (t + 30.0 / 97, 60.0 / 97);
        return s + 0.08 * std::exp (-hat * 90) * (random.nextDouble() - 0.5);
    });
    const auto bpm = findTempo (loop, 0, 8 * 60.0 / 97);
    std::cout << "tempo " << bpm << std::endl;
    CHECK (isNear (bpm, 97, 0.05));
    const auto hits = findHits (loop);
    std::cout << hits.size() << " hits";
    for (auto h : hits) std::cout << " " << h;
    std::cout << std::endl;
    for (auto p : places)
        CHECK (std::any_of (hits.begin(), hits.end(), [p] (double h) { return isNear (h, p, 0.004); }));

    // ...put on the grid of a song at 120, through everything
    Fixture g;
    g.d.apply (tx ({ Change::set (g.clip, { { "start", 0 }, { "length", 8 * 60.0 / 97 }, { "source", 8 * 60.0 / 97 } }) }));
    g.d.apply (tx (setTempo (g.d, g.clip, bpm)));
    g.d.apply (tx (quantise (g.d, g.clip, hits, 1)));
    CHECK (isNear (edits::spanOf (g.d, *g.d.find (g.clip)).length(), 4, 0.001));
    bool ready = false;
    Warper warper (folder.f.getChildFile ("Warped"), [&] (const String&) { return loop; }, [&] { ready = true; });
    warper.follow (g.d);
    CHECK (warper.waiting() == 1);
    for (int i = 0; i < 200 && ! ready; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (ready && warper.waiting() == 0);
    EngineBridge e ([&] (const String& n) { return isMade (n) ? warper.get (n) : loop; }, false);
    e.sync (g.d);
    const auto song = folder.f.getChildFile ("song.wav");
    CHECK (e.render (song, 4.2));
    const auto found = findHits (song);
    for (int i = 0; i < 8; ++i)
    {
        double nearest = 10;
        for (auto h : found)
            if (std::abs (h - i * 0.5) < std::abs (nearest))
                nearest = h - i * 0.5;
        std::cout << "  hit " << i << " is off by " << nearest * 1000 << " ms" << std::endl;
        CHECK (std::abs (nearest) < 0.008);        // hits are found in steps of 6 ms
    }

    // microphones in an edit group are stretched alike
    Document m;
    String a, b;
    m.apply (tx (edits::addTrack (m, "audio", "Kick", &a)));
    m.apply (tx (edits::addTrack (m, "audio", "Over", &b)));
    m.apply (tx (edits::groupTracks (m, { a, b }, "Drums")));
    for (auto& [id, t] : { std::pair<String, String> { "k", a }, { "o", b } })
        m.apply (tx ({ Change::add (id, "audio", { { "parent", m.activePlaylist (t)->id }, { "length", 10 }, { "source", 10 }, { "file", file } }) }));
    m.apply (tx (edits::forPartners (m, setTempo (m, "k", 90))));
    m.apply (tx (edits::forPartners (m, quantise (m, "k", { 0.6, 1.4 }, 1))));
    CHECK (m.find ("o")->str ("pins").isNotEmpty() && m.find ("o")->str ("pins") == m.find ("k")->str ("pins") && m.find ("o")->num ("tempo") == 90);
}

static void testLiveKeys()
{
    using juce::MidiMessage;
    const auto on = [] (int pitch, int channel = 1) { return MidiMessage::noteOn (channel, pitch, (juce::uint8) 90); };
    const auto off = [] (int pitch, int channel = 1) { return MidiMessage::noteOff (channel, pitch); };

    // the end of a note comes with the next message, whatever got lost
    {
        playing::Sender s;
        playing::Receiver r;
        s.feed (on (60));
        CHECK (r.receive (s.take (0), 0).size() == 1);
        s.feed (off (60));
        CHECK (s.take (10).isNotEmpty());                   // lost
        CHECK (s.take (100).isEmpty());                     // nothing new, not yet
        const auto ends = r.receive (s.take (250), 250);
        CHECK (ends.size() == 1 && ends[0].isNoteOff() && ends[0].getNoteNumber() == 60);
        CHECK (r.receive (s.take (460), 460).empty() && r.check (5000).empty() && ! r.isGone (5000) && r.isGone (7000));
    }
    // half of everything gets lost: in the end nothing sounds, and while keys are held just these do
    {
        juce::Random random (5);
        playing::Sender s;
        playing::Receiver r;
        playing::Held there, here;
        double now = 0;
        const auto carry = [&] (bool sure)
        {
            if (const auto t = s.take (now); t.isNotEmpty() && (sure || random.nextBool()))
                for (auto& m : r.receive (t, now))
                    here.follow (m);
            now += 20;
        };
        for (int i = 0; i < 4000; ++i)
        {
            const int pitch = 40 + random.nextInt (30), channel = 1 + random.nextInt (2), what = random.nextInt (8);
            const auto m = what < 3 ? on (pitch, channel) : what < 6 ? off (pitch, channel)
                         : what == 6 ? MidiMessage::controllerEvent (channel, 64, random.nextInt (128)) : MidiMessage::pitchWheel (channel, random.nextInt (16384));
            there.follow (m);
            s.feed (m);
            carry (false);
            if (i % 500 == 499)
            {
                for (int n = 0; n < 12; ++n)
                    carry (true);
                CHECK (here.notes == there.notes && here.controls == there.controls);
            }
        }
        s.feed (MidiMessage::allNotesOff (1));
        s.feed (MidiMessage::allNotesOff (2));
        carry (true);
        CHECK (here.notes.empty() && ! here.controls.empty());
        for (auto& m : r.check (now + 2000))                // the line is cut
            here.follow (m);
        CHECK (here.isEmpty());
        carry (true);                                       // and there again
        for (int n = 0; n < 12; ++n)
            carry (true);
        CHECK (here.controls == there.controls);
    }
    // from outside: nothing old, nothing broken
    {
        playing::Receiver r;
        CHECK (r.receive ("5|903c64|903c64", 0).size() == 1 && r.receive ("5|904064|", 0).empty() && r.receive ("4|904064|", 0).empty());
        CHECK (r.receive ("x", 0).empty() && r.receive ("6|f07ef7 90 zz 903cff|903c64", 0).empty() && r.end().size() == 1);
    }
}

static void testControls()
{
    using juce::MidiMessage;
    using Target = automation::Target;
    const Target volume { "t", "volume" }, pan { "t", "pan" }, mute { "t", "mute" }, play { {}, "play" };
    std::map<Target, double> stands { { volume, 0.5 }, { pan, 0.5 } };
    const auto now = [&] (const Target& t) { const auto i = stands.find (t); return i != stands.end() ? i->second : -1.0; };
    ControlMap m;
    const auto cc = [&] (int number, int value, int channel = 1)
    {
        auto moves = m.feed (MidiMessage::controllerEvent (channel, number, value), now);
        for (auto& x : moves)
            if (! x.waiting && ! ControlMap::isButton (x.target))
                stands[x.target] = x.value;
        return moves;
    };
    m.set (volume, *ControlMap::sourceOf (MidiMessage::controllerEvent (1, 7, 0)));
    m.set (mute, { false, 1, 20 });
    m.set (play, { true, 10, 36 });
    CHECK (! ControlMap::sourceOf (MidiMessage::noteOff (1, 60)) && ! ControlMap::sourceOf (MidiMessage::noteOn (1, 60, (juce::uint8) 0)));
    CHECK (m.find (volume)->name() == "CC 7" && m.find (play)->name() == "KEY C1 CH 10" && m.find (pan) == nullptr);

    // nothing jumps: the fader is taken over when the knob passes it
    CHECK (cc (7, 10).at (0).waiting && cc (7, 40).at (0).waiting && isNear (stands[volume], 0.5));
    CHECK (! cc (7, 70).at (0).waiting && isNear (stands[volume], 70 / 127.0));
    CHECK (! cc (7, 127).at (0).waiting && isNear (stands[volume], 1));
    stands[volume] = 0.2;                                   // moved with the mouse
    CHECK (cc (7, 120).at (0).waiting && isNear (stands[volume], 0.2));
    CHECK (! cc (7, 20).at (0).waiting);
    CHECK (cc (7, 20, 2).empty() && cc (8, 20).empty());

    // buttons: once for each press
    CHECK (cc (20, 127).size() == 1 && cc (20, 0).empty() && cc (20, 127).size() == 1);
    CHECK (m.feed (MidiMessage::noteOn (10, 36, 0.1f), now).size() == 1 && m.feed (MidiMessage::noteOn (10, 36, 0.1f), now).size() == 1);
    CHECK (m.feed (MidiMessage::noteOff (10, 36), now).empty());

    // one source for a control, several controls for a source, and a control of another project
    m.set (pan, { false, 1, 7 });
    m.set ({ "elsewhere", "volume" }, { false, 1, 7 });
    CHECK (cc (7, 20).size() == 2);
    m.set (volume, { false, 1, 9 });
    CHECK (cc (7, 20).size() == 1 && m.size() == 5);
    const auto copy = ControlMap::fromVar (juce::JSON::parse (juce::JSON::toString (m.toVar())));
    CHECK (copy.size() == 5 && *copy.find (play) == *m.find (play) && *copy.find (volume) == *m.find (volume));
    m.remove (play);
    CHECK (m.find (play) == nullptr && ControlMap::fromVar ("nonsense").size() == 0);

    // through the engine
    TempFolder folder;
    EngineBridge e ([] (const String&) { return File(); }, false);
    std::vector<int> came;
    e.onMidi = [&] (const MidiMessage& x) { came.push_back (x.getControllerValue()); };
    juce::AudioBuffer<float> audio (2, 256);
    juce::MidiBuffer midi;
    for (int i = 0; i < 100; ++i)
        midi.addEvent (MidiMessage::controllerEvent (1, 7, i), i);
    midi.addEvent (MidiMessage::noteOff (1, 60), 200);
    e.process (audio, midi, 48000);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    CHECK (came.size() == 2 && came.back() == 99);          // a fast fader is thinned out, its end always comes
}

static void testRouting()
{
    using namespace routing;
    Document d;
    const auto track = [&] (const char* id, const char* kind, Props more = {})
    {
        more["kind"] = kind;
        more["name"] = id;
        more["order"] = (double) d.tracks().size();
        d.apply (tx ({ Change::add (id, "track", more) }));
    };
    const auto names = [&] { String s; for (auto& p : tree (d)) s << String::repeatedString (">", p.depth) << p.track->id << " "; return s.trim(); };
    const auto out = [&] (const char* id) { return resolve (d).output.at (id); };
    track ("kick", "audio"); track ("snare", "audio"); track ("bass", "midi"); track ("rev", "aux"); track ("dly", "aux");

    // folders: they take what is inside with them
    String drums;
    d.apply (tx (edits::putInFolder (d, { "kick", "snare" }, "Drums", &drums)));
    CHECK (names().replace (drums, "D") == "D >kick >snare bass rev dly");
    CHECK (out ("kick") == drums && out (drums.toRawUTF8()) == "master");
    d.apply (tx (edits::moveTracks (d, { "bass" }, "snare", drums)));
    CHECK (names().replace (drums, "D") == "D >kick >bass >snare rev dly");
    d.apply (tx (edits::moveTracks (d, { drums }, {}, {})));
    CHECK (names().replace (drums, "D") == "rev dly D >kick >bass >snare");
    CHECK (edits::moveTracks (d, { drums }, "kick", drums).empty());
    CHECK (edits::moveTracks (d, { "rev" }, {}, "dly").empty());
    d.apply (tx (edits::moveTracks (d, { "kick" }, {}, drums)));
    CHECK (names().replace (drums, "D") == "rev dly D >bass >snare >kick");
    d.apply (tx (edits::moveTracks (d, { "bass" }, "rev", {})));
    CHECK (names().replace (drums, "D") == "bass rev dly D >snare >kick");

    // outputs and sends, without circles
    d.apply (tx (edits::setOutput (d, "kick", "rev")));
    CHECK (out ("kick") == "rev");
    d.apply (tx (edits::setOutput (d, "kick", "master")));
    CHECK (out ("kick") == "master");
    CHECK (edits::setOutput (d, "kick", "snare").empty());
    String send;
    d.apply (tx (edits::addSend (d, "snare", "rev", &send)));
    CHECK (d.find (send) != nullptr && resolve (d).sends.size() == 1);
    CHECK (edits::addSend (d, "snare", "rev").empty());
    CHECK (edits::addSend (d, "snare", "bass").empty() && edits::addSend (d, "snare", "master").empty());
    d.apply (tx (edits::addSend (d, "rev", "dly")));
    CHECK (edits::addSend (d, "dly", "rev").empty() && edits::setOutput (d, "dly", "rev").empty());
    // ...even if two people make the two halves of one at once
    d.apply (tx ({ Change::set ("dly", { { "output", "rev" } }) }));
    {
        const auto g = resolve (d);
        CHECK (g.sends.size() + (g.output.at ("dly") == "rev" ? 1u : 0u) == 2);
        CHECK (! (g.reaches ("rev", "dly") && g.reaches ("dly", "rev")));
    }
    d.apply (tx ({ Change::set ("dly", { { "output", "" } }) }));

    // solo
    const auto heard = [&] (std::set<String> solo) { String s; for (auto& id : audible (resolve (d), solo)) s << (id == drums ? String ("D") : id) << " "; return s; };
    d.apply (tx (edits::setOutput (d, "kick", {})));
    CHECK (heard ({ "bass" }) == "bass master ");
    CHECK (heard ({ "snare" }).contains ("rev") && heard ({ "snare" }).contains ("dly") && heard ({ "snare" }).contains ("D") && ! heard ({ "snare" }).contains ("kick"));
    CHECK (heard ({ drums }).contains ("kick") && heard ({ drums }).contains ("snare") && ! heard ({ drums }).contains ("bass"));
    CHECK (heard ({ "rev" }).contains ("snare") && ! heard ({ "rev" }).contains ("kick"));

    // copies keep to themselves, a deleted folder lets go of what was in it, and sends to it go away
    const auto before = d.fingerprint();
    d.apply (tx (edits::duplicateTracks (d, { drums })));
    CHECK (d.tracks().size() == 9);
    CHECK (resolve (d).sends.size() == 3);
    {
        const auto t = tree (d);
        CHECK (t.size() == 9 && t[6].track->str ("name") == "Drums copy" && t[7].depth == 1 && folderOf (d, t[7].track->id) == t[6].track->id);
        d.apply (tx (edits::deleteTracks (d, { t[6].track->id, t[7].track->id, t[8].track->id })));
    }
    CHECK (d.fingerprint() == before);
    d.apply (tx (edits::deleteTracks (d, { drums, "rev" })));
    CHECK (names() == "bass dly snare kick" && resolve (d).sends.empty());

    // two folders put into each other at the same time
    track ("f1", "folder"); track ("f2", "folder");
    d.apply (tx ({ Change::set ("f1", { { "folder", "f2" } }), Change::set ("f2", { { "folder", "f1" } }) }));
    CHECK (tree (d).size() == 6 && folderOf (d, "f1").isEmpty() && folderOf (d, "f2") == "f1");

    // everything survives a file
    d.apply (tx (edits::groupTracks (d, { "snare", "kick" }, "Drums")));
    d.apply (tx ({ Change::add ("m", "marker", { { "name", "Verse" }, { "start", 16 } }), Change::set (Document::masterId, { { "volume", -3 } }) }));
    Document copy;
    CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (d.toVar())), copy) && copy == d);
    CHECK (isNear (copy.master().num ("volume"), -3));
}

static void testGroups()
{
    using namespace routing;
    Fixture f;
    auto& d = f.d;
    d.apply (tx (edits::duplicateTracks (d, { f.track })));
    const auto other = d.tracks()[1]->id;
    const auto twin = d.childrenOf (d.activePlaylist (other)->id)[0]->id;
    CHECK (twin != f.clip && partners (d, f.clip).empty());
    d.apply (tx (edits::groupTracks (d, { f.track, other }, "Both")));
    CHECK (linked (d, f.track, "volume").size() == 2 && linked (d, f.track, "pan").size() == 1 && partners (d, f.clip) == std::vector<String> { twin });

    d.apply (tx (edits::forPartners (d, edits::split (d, f.clip, 8))));
    d.apply (tx (edits::forPartners (d, { Change::set (f.clip, { { "start", d.find (f.clip)->num ("start") + 1 }, { "fadeIn", 0.1 } }) })));
    CHECK (isNear (d.find (twin)->num ("start"), d.find (f.clip)->num ("start")) && isNear (d.find (twin)->num ("fadeIn"), 0.1));
    d.apply (tx (edits::forPartners (d, { Change::del (f.clip) })));
    CHECK (d.find (twin) == nullptr);

    const auto group = d.find (f.track)->str ("group");
    d.apply (tx ({ Change::set (group, { { "volume", 0 }, { "pan", 1 } }) }));       // each thing on its own
    CHECK (linked (d, f.track, "volume").size() == 1 && linked (d, f.track, "pan").size() == 2 && linked (d, f.track, "mute").size() == 2);
    d.apply (tx ({ Change::set (group, { { "mix", 0 } }) }));                         // as older versions wrote it
    CHECK (linked (d, f.track, "pan").size() == 1 && linked (d, f.track, "edit").size() == 2);
    d.apply (tx ({ Change::set (group, { { "on", 0 } }) }));
    CHECK (linked (d, f.track, "volume").size() == 1 && linked (d, f.track, "edit").size() == 1);
    d.apply (tx (edits::ungroup (d, { other })));
    CHECK (d.find (group) == nullptr && d.find (other)->str ("group").isEmpty());
}

/** What people do, in words. */
static void testActions()
{
    Document d;
    String track, midi;
    const auto say = [&d] (const Changes& c)
    {
        juce::StringArray lines;
        const Transaction t { newId(), "Anna", c };
        for (auto& l : actions::describe (d, t))
            lines.add (l.whole());
        d.apply (t);
        return lines.joinIntoString ("; ");
    };
    CHECK (say (edits::addTrack (d, "audio", "Vox", &track)) == "Added track \"Vox\"");
    CHECK (say (edits::addTrack (d, "midi", "Bass", &midi)) == "Added track \"Bass\"");
    const auto lane = d.activePlaylist (track)->id;
    const auto file = String::repeatedString ("a", 64) + ".wav";
    CHECK (say ({ Change::add ("one", "audio", { { "parent", lane }, { "file", file }, { "name", "Take 1" } }) }) == "Added audio clip \"Take 1\" on \"Vox\" at bar 1");
    say ({ Change::add ("two", "audio", { { "parent", lane }, { "file", file }, { "name", "Take 2" }, { "start", 8 } }) });
    CHECK (say ({ Change::set ("one", { { "start", 2 } }) }) == "Moved audio clip \"Take 1\" on \"Vox\": from bar 1 to bar 1, beat 3");
    CHECK (say ({ Change::set ("one", { { "start", 3 } }), Change::set ("two", { { "start", 9 } }) }) == "Moved 2 audio clips by +1 beats");
    CHECK (say ({ Change::set (track, { { "volume", -3.5 } }) }) == "Volume of track \"Vox\": from 0.0 dB to -3.5 dB");
    CHECK (say ({ Change::set (track, { { "mute", true } }) }) == "Muted track \"Vox\"");
    CHECK (say ({ Change::set (track, { { "name", "Voice" } }) }) == "Renamed track \"Vox\" to \"Voice\"");
    say ({ Change::add ("part", "midi", { { "parent", midi }, { "name", "Riff" } }) });
    CHECK (say ({ Change::add ("n1", "note", { { "parent", "part" }, { "pitch", 60 } }) }) == "Added note C4 in \"Riff\" on \"Bass\" at bar 1");
    CHECK (say ({ Change::add ("n2", "note", { { "parent", "part" } }), Change::add ("n3", "note", { { "parent", "part" } }) }) == "Added 2 notes");
    String insert;
    CHECK (say (edits::addInsert (d, track, Effect::all().front().id, &insert)) == "Added plugin \"" + String (Effect::all().front().name) + "\" on \"Voice\"");
    CHECK (say ({ Change::set (insert, { { "p0", 0.3 } }) }).startsWith ("Turned a knob of plugin"));
    CHECK (say ({ Change::set (Document::projectId, { { "bpm", 90 } }) }) == "Changed the tempo: from 120.00 to 90.00 BPM");
    // a whole track goes with everything on it, and that is one action
    CHECK (say ({ Change::del (midi) }) == "Deleted track \"Bass\"");
    CHECK (say ({ Change::del ("nothing") }).isEmpty() && say ({ Change::set (track, { { "frozenLength", 3 } }) }).isEmpty());

    actions::Log log;
    log.add (1000, "Anna", { "Volume: 1", "v" });
    log.add (1500, "Boris", { "Something", "x" });
    log.add (2000, "Anna", { "Volume: 2", "v" });
    CHECK (log.all().size() == 2 && log.all().front().text == "Volume: 2");
    // a knob on its way tells where it began
    log.clear();
    log.add (1000, "Anna", { "Pan", "p", "centre", "10% left" });
    log.add (1500, "Anna", { "Pan", "p", "10% left", "20% left" });
    CHECK (log.all().size() == 1 && log.all().front().text == "Pan: from centre to 20% left");
    log.add (1600, "Anna", { "Volume: 2", "v" });
    log.add (6000, "Anna", { "Volume: 3", "v" });
    log.add (6100, "Anna", { "Other", "o" });
    log.add (6200, "Anna", { "Volume: 4", "v" });
    CHECK (log.all().size() == 5);
    for (int i = 0; i < 3000; ++i)
        log.add (10000 + i, "Anna", { "Same", {} });
    CHECK (log.all().size() == actions::Log::most);
}

/** Changes to notes, clips and lines that came with 0.31. */
static void testRegions()
{
    Document d;
    const auto put = [&d] (const Changes& c) { d.apply (tx (c)); };

    // ---- a note that repeats itself
    String midi;
    put (edits::addTrack (d, "midi", "Bass", &midi));
    put ({ Change::add ("part", "midi", { { "parent", midi }, { "start", 4 }, { "length", 4 } }),
           Change::add ("n", "note", { { "parent", "part" }, { "pitch", 40 }, { "velocity", 90 }, { "start", 1 }, { "length", 1.5 } }) });
    CHECK (midi::roll (d, "n", 1).empty());
    put (midi::setRetrig (d, { "n" }, 0.5));
    CHECK (isNear (d.find ("n")->num ("length"), 1.5));
    put (midi::roll (d, "n", 1));
    CHECK (d.childrenOfType ("part", "note").size() == 2 && isNear (d.find ("n")->num ("length"), 0.5));
    String repeat;
    for (auto* n : d.childrenOfType ("part", "note"))
        if (n->id != "n")
            repeat = n->id;
    CHECK (isNear (d.find (repeat)->num ("start"), 1.5) && (int) d.find (repeat)->num ("velocity") == 90 && midi::retrigSource (d, repeat)->id == "n");
    // the wheel over a repeat turns the same note
    for (int i = 0; i < 20; ++i)
        put (midi::roll (d, repeat, 1));
    CHECK (d.childrenOfType ("part", "note").size() == 6);      // up to the end of the clip
    put (midi::setRetrig (d, { repeat }, 0.25));
    auto last = 0.0;
    for (auto* n : d.childrenOfType ("part", "note"))
        last = juce::jmax (last, n->num ("start"));
    CHECK (isNear (last, 2.25) && isNear (d.find (repeat)->num ("length"), 0.25));
    for (int i = 0; i < 20; ++i)
        put (midi::roll (d, "n", -1));
    CHECK (d.childrenOfType ("part", "note").size() == 1 && isNear (d.find ("n")->num ("length"), 1.5));
    put (midi::roll (d, "n", 1));
    put (midi::setRetrig (d, { "n" }, 0));
    CHECK (d.childrenOfType ("part", "note").size() == 2 && midi::roll (d, "n", -1).empty());

    // ---- MIDI takes: a new clip, and the old one stays in another playlist
    const std::vector<edits::PlayedNote> played { { 50, 100, 5.0, 1.0 } };
    CHECK (d.heardPlaylist (midi) == nullptr || d.childrenOfType (d.heardPlaylist (midi)->id, "midi").empty());
    put (edits::addPlayedTake (d, midi, 4, 8, played, {}, false));
    CHECK (d.childrenOfType (midi, "midi").size() == 1 && d.childrenOfType (midi, "midi").front()->id != "part");
    CHECK (d.find ("part") != nullptr && d.find (d.find ("part")->parent())->type == "playlist");
    CHECK (d.childrenOfType (d.childrenOfType (midi, "midi").front()->id, "note").size() == 1);
    const auto old = d.find ("part")->parent();
    put (edits::activatePlaylist (d, old));
    CHECK (d.find ("part")->parent() == midi && d.childrenOfType (midi, "midi").size() == 1 && d.heardPlaylist (midi)->id == old);
    // merging: only what the new clip covers goes away
    put (edits::addPlayedTake (d, midi, 6, 8, { { 52, 100, 6.0, 1.0 } }, {}, true));
    const auto heard = d.childrenOfType (midi, "midi");
    CHECK (heard.size() == 2);
    auto from = 100.0, to = 0.0;
    for (auto* c : heard)
        from = juce::jmin (from, c->num ("start")), to = juce::jmax (to, c->num ("start") + c->num ("length"));
    CHECK (isNear (from, 4) && isNear (to, 8));

    // ---- a stretch of automation
    String track;
    put (edits::addTrack (d, "audio", "Vox", &track));
    const automation::Target volume { track, "volume" }, pan { track, "pan" };
    put (automation::addPoint (volume, 0, 0.0, "p1"));
    put (automation::addPoint (volume, 8, 0.8, "p2"));
    const auto stretch = automation::copy (d, volume, 2, 4);
    CHECK (isNear (stretch.length, 2) && isNear (automation::valueAt (stretch.line, 0, 9), 0.2) && isNear (automation::valueAt (stretch.line, 2, 9), 0.4));
    put (automation::paste (d, pan, stretch, 10, 0.5));
    const auto line = automation::lineOf (d, pan);
    CHECK (isNear (automation::valueAt (line, 11, 9), 0.3) && isNear (automation::valueAt (line, 9.9, 9), 0.5) && isNear (automation::valueAt (line, 12.1, 9), 0.5));
    put (automation::remove (d, pan, 10, 12));
    CHECK (isNear (automation::valueAt (automation::lineOf (d, pan), 9.5, 0.5), 0.5) && isNear (automation::valueAt (automation::lineOf (d, pan), 13, 0.5), 0.5));
    CHECK (automation::allLines (d).count (volume) == 1);
    put (automation::setMuted (d, volume, true));
    CHECK (automation::isMuted (d, volume) && automation::allLines (d).count (volume) == 0 && automation::lineOf (d, volume).size() == 2);
    put (automation::setMuted (d, volume, false));
    CHECK (automation::allLines (d).count (volume) == 1);

    // ---- tracks edited together, whose clips begin and end at different places
    String a, b;
    put (edits::addTrack (d, "audio", "A", &a));
    put (edits::addTrack (d, "audio", "B", &b));
    const auto laneA = d.activePlaylist (a)->id, laneB = d.activePlaylist (b)->id;
    const auto file = String::repeatedString ("a", 64) + ".wav";
    put ({ Change::add ("ca", "audio", { { "parent", laneA }, { "file", file }, { "start", 4 }, { "length", 2.0 }, { "source", 10.0 } }),
           Change::add ("cb", "audio", { { "parent", laneB }, { "file", file }, { "start", 2 }, { "length", 4.0 }, { "source", 10.0 } }) });
    put (edits::groupTracks (d, { a, b }, "Both"));
    // beats 4 to 8 at 120 are 2 seconds
    const auto spans = [&d] (const String& lane)
    {
        std::map<int, int> out;
        for (auto* c : d.childrenOfType (lane, "audio"))
            out[juce::roundToInt (c->num ("start"))] = juce::roundToInt (c->num ("start") + c->num ("length") * 2);
        return out;
    };
    const auto deleted = edits::forGroup (d, { Change::del ("ca") });
    auto copy = d;
    copy.apply (tx (deleted));
    std::swap (copy, d);
    CHECK (spans (laneA).empty() && (spans (laneB) == std::map<int, int> { { 2, 4 }, { 8, 10 } }));
    std::swap (copy, d);
    put (edits::forGroup (d, { Change::set ("ca", { { "start", 24 } }) }));
    CHECK ((spans (laneA) == std::map<int, int> { { 24, 28 } }) && (spans (laneB) == std::map<int, int> { { 2, 4 }, { 8, 10 }, { 24, 28 } }));

    // ---- MIDI clips become one
    {
        Document m;
        String lane;
        m.apply (tx (edits::addTrack (m, "midi", "Keys", &lane)));
        m.apply (tx ({ Change::add ("a", "midi", { { "parent", lane }, { "start", 2 }, { "length", 2 } }), Change::add ("b", "midi", { { "parent", lane }, { "start", 6 }, { "length", 4 } }),
                       Change::add ("a1", "note", { { "parent", "a" }, { "start", 1 }, { "length", 3 }, { "pitch", 60 } }), Change::add ("a2", "note", { { "parent", "a" }, { "start", 3 }, { "length", 1 }, { "pitch", 61 } }),
                       Change::add ("b1", "note", { { "parent", "b" }, { "start", 0.5 }, { "length", 1 }, { "pitch", 62 } }) }));
        String one;
        const auto span = edits::Span { edits::beatsToSeconds (m, 0), edits::beatsToSeconds (m, 8) };
        const auto was = m;
        const auto joined = tx (consolidate::joinNotes (m, lane, span, one));
        m.apply (joined);
        {
            History h;
            h.record (was, joined, {});
            auto back = m;
            back.apply (tx (h.undo (back, joined.author)));
            CHECK (back == was);
            back.apply (tx (h.redo (back, joined.author)));
            CHECK (back == m);
        }
        CHECK (one == "a" && isNear (m.find ("a")->num ("start"), 0) && isNear (m.find ("a")->num ("length"), 8) && m.childrenOfType (lane, "midi").size() == 2);
        CHECK (isNear (m.find ("a1")->num ("start"), 3) && isNear (m.find ("a1")->num ("length"), 1) && m.find ("a2") == nullptr && m.find ("b1")->parent() == "a" && isNear (m.find ("b1")->num ("start"), 6.5));
    }
}

/** A project that 0.30 has saved, with everything in it that 0.30 could write. Every later version reads it without a loss. */
/** Each track gets the next colour of the palette, and keeps it. */
static void testTrackColours()
{
    Document d;
    const auto make = [&] { const auto c = edits::addTrack (d, "audio", "T"); d.apply ({ "t", "Anna", c }); return c.front().id; };
    const auto colourOf = [&] (const String& id) { return (int) d.find (id)->num ("colour"); };
    std::vector<String> ids;
    for (int i = 0; i < 30; ++i)
        ids.push_back (make());
    for (int i = 0; i < 24; ++i)
        CHECK (colourOf (ids[(size_t) i]) == anyColour + trackPalette[i]);
    CHECK (colourOf (ids[24]) == anyColour + trackShade (0, 1) && colourOf (ids[29]) == anyColour + trackShade (5, 1));

    // deleted: the others stay as they are, and its number is not given again
    const auto before = colourOf (ids[5]);
    const Transaction gone { "t", "Anna", { Change::del (ids[3]) } };
    const auto back = d.inverseOf (gone);
    d.apply (gone);
    CHECK (colourOf (ids[5]) == before && nextTrackNumber (d) == 30);
    // brought back it has its colour, which does not count again. Neither does a copy
    d.apply ({ "t", "Anna", back });
    CHECK (colourOf (ids[3]) == anyColour + trackPalette[3] && nextTrackNumber (d) == 30);
    d.apply ({ "t", "Anna", { Change::add ("copy", "track", { { "name", "Copy" }, { "colour", colourOf (ids[3]) } }) } });
    CHECK (nextTrackNumber (d) == 30 && colourOf (make()) == anyColour + trackShade (6, 1));
    // one's own colour stays, and moving changes nothing
    d.apply ({ "t", "Anna", { Change::set (ids[0], { { "colour", anyColour + 0x123456 }, { "order", 99 } }) } });
    CHECK (colourOf (ids[0]) == anyColour + 0x123456 && colourOf (ids[1]) == anyColour + trackPalette[1]);

    // 168 different ones, then from the beginning
    std::set<int> all;
    for (int i = 0; i < 168; ++i)
        all.insert ((int) trackColour (i));
    CHECK (all.size() == 168 && isNear (trackColour (168), trackColour (0)));
}

static void testOldProjects()
{
    TempFolder t;
    const auto folder = t.f.getChildFile ("Old song");
    CHECK (File (TORCH_TESTS_FOLDER).getChildFile ("projects/0.30/Old song").copyDirectoryTo (folder));
    const auto file = folder.getChildFile ("Old song.torch");
    const auto original = file.loadFileAsString();
    const auto written = juce::JSON::parse (original);
    const auto entities = written["entities"];
    CHECK ((int) written["version"] == 23 && entities.size() == 33);

    const auto lost = [&] (const Document& d)
    {
        int out = 0;
        for (auto& e : *entities.getArray())
        {
            auto* now = d.find (e["id"].toString());
            const auto props = e["p"];
            if (now == nullptr || now->type != e["type"].toString() || now->author != e["by"].toString() || props.getDynamicObject() == nullptr)
            {
                std::cout << "lost " << e["id"].toString() << std::endl;
                ++out;
                continue;
            }
            for (auto& p : props.getDynamicObject()->getProperties())
                if (auto i = now->props.find (p.name.toString()); i == now->props.end() || ! (i->second == p.value || isNear (i->second, p.value, p.value.isString() ? -1 : 1.0e-9)))
                {
                    std::cout << "changed " << e["id"].toString() << " " << p.name.toString() << std::endl;
                    ++out;
                }
        }
        return out;
    };

    StoredProject read;
    CHECK (StoredProject::read (file, read).wasOk() && lost (read.doc) == 0 && read.doc.all().size() == 33);
    CHECK (read.files.size() == 5);
    for (auto& [name, f] : read.files)
        CHECK (f.existsAsFile());
    // what 0.30 wrote on frozen tracks still fits: these are its own numbers
    CHECK (freeze::clipsKey (read.doc, "voice") == "97b7c2df27a957277bfbf830e1aa5518" && freeze::soundKey (read.doc, "voice") == "e2ab1c086291f42b744e3a0710246d1c");
    CHECK (freeze::soundKey (read.doc, "pads") == "3545120c8921107a4cf37a93347d1350");
    CHECK (freeze::soundKey (read.doc, "drums") == "7a8be5795ff8d4d34525e6f6bd26d6da");
    CHECK (freeze::soundKey (read.doc, "aux1") == "bd10dc5ff063e1da23d3949b37dbd30c");
    CHECK (file.loadFileAsString() == original);
    {
        // the counting begins with the tracks that are there, and what is frozen stays so with every new one
        auto d = read.doc;
        const auto many = (int) d.tracks().size();
        CHECK (many > 0 && nextTrackNumber (d) == many);
        const auto key = freeze::soundKey (d, "voice");
        d.apply ({ "t", "Anna", edits::addTrack (d, "audio", "New") });
        CHECK (nextTrackNumber (d) == many + 1 && freeze::soundKey (d, "voice") == key);
    }

    // opened and closed twice: nothing is lost, and there is one copy as it was
    for (int i = 0; i < 2; ++i)
    {
        Server s ({ folder, "secret", 0, "127.0.0.1", "" });
        CHECK (s.start().wasOk() && s.file() == file);
        s.stop();
        CHECK (StoredProject::read (file, read).wasOk() && lost (read.doc) == 0 && read.doc.all().size() == 33);
        CHECK ((int) juce::JSON::parse (file)["version"] == protocolVersion);
    }
    const auto kept = folder.getChildFile ("Backups").findChildFiles (File::findFiles, false, "*(before*");
    CHECK (kept.size() == 1 && kept[0].loadFileAsString() == original && kept[0].getFileName() == String ("Old song (before ") + versionName + ").torch");
    for (int i = 10; i < 50; ++i)
        folder.getChildFile ("Backups/Old song 2020-01-01 10.00." + String (i) + ".torch").replaceWithText ("x");
    ProjectFolder::backUp (file);
    CHECK (kept[0].existsAsFile() && StoredProject::read (kept[0], read).wasOk() && lost (read.doc) == 0 && read.files.size() == 5);
}

static void testHistory()
{
    Fixture f;
    auto& d = f.d;
    History h;

    auto doIt = [&] (Changes c, String key = {}) { auto t = tx (c); h.record (d, t, key); d.apply (t); };
    auto undo = [&] { d.apply (tx (h.undo (d, "A"))); };
    auto redo = [&] { d.apply (tx (h.redo (d, "A"))); };

    const auto start = d.fingerprint();
    doIt (edits::split (d, f.clip, 8));
    const auto afterSplit = d.fingerprint();
    undo();     CHECK (d.fingerprint() == start);
    redo();     CHECK (d.fingerprint() == afterSplit);
    undo();     CHECK (d.fingerprint() == start);

    doIt ({ Change::del (f.track) });
    CHECK (d.tracks().empty());
    undo();     CHECK (d.fingerprint() == start);

    // a fader drag is one step
    for (int i = 1; i <= 5; ++i)
        doIt ({ Change::set (f.track, { { "volume", -i } }) }, "drag1");
    undo();     CHECK (isNear (d.find (f.track)->num ("volume"), 0));
    redo();     CHECK (isNear (d.find (f.track)->num ("volume"), -5));
    undo();

    CHECK (PluginRef::parse (comp1)->uid == 0x1234abcd && PluginRef::parse (comp1)->name == "Comp: One" && ! PluginRef::parse (comp1)->instrument);
    CHECK (PluginRef::parse (synth1)->uid == -5 && PluginRef::parse (synth1)->instrument && ! PluginRef::parse ("eq"));

    // one gesture in a plugin: knobs that were never touched before, then its state
    String comp;
    doIt (edits::addInsert (d, f.track, comp1, &comp));
    const auto fresh = d.fingerprint();
    const auto state = String::repeatedString ("b", 64) + ".state";
    doIt ({ edits::setParam (d, comp, "11", 0.2) }, "g");
    doIt ({ edits::setParam (d, comp, "11", 0.3), edits::setParam (d, comp, "12", 0.9) }, "g");
    doIt ({ Change::set (comp, { { "state", state } }) }, "g");
    CHECK (d.childrenOf (comp).size() == 2 && isNear (d.find (edits::paramId (comp, "11"))->num ("value"), 0.3));
    undo();     CHECK (d.fingerprint() == fresh);
    redo();     CHECK (d.childrenOf (comp).size() == 2 && d.find (comp)->str ("state") == state);

    // somebody else has turned one of the two knobs since: that one stays
    d.apply (tx ({ edits::setParam (d, comp, "12", 0.5) }, "B"));
    undo();
    CHECK (d.find (edits::paramId (comp, "11")) == nullptr && isNear (d.find (edits::paramId (comp, "12"))->num ("value"), 0.5));
    d.apply (tx ({ Change::del (comp) }));
    CHECK (d.childrenOf (comp).empty() && d.find (edits::paramId (comp, "12")) == nullptr);
    doIt ({ Change::set (f.track, { { "pan", 0.5 } }) });

    // B moves the clip after me: my undo must not take B's move back
    doIt ({ Change::set (f.clip, { { "start", 10 }, { "gain", -3 } }) });
    d.apply (tx ({ Change::set (f.clip, { { "start", 20 } }) }, "B"));
    undo();
    CHECK (isNear (d.find (f.clip)->num ("start"), 20));
    CHECK (isNear (d.find (f.clip)->num ("gain"), 0));

    // my track with somebody else's playlist in it stays
    String mine;
    doIt (edits::addTrack (d, "audio", "New", &mine));
    d.apply (tx (edits::newPlaylist (d, mine), "B"));
    h.undo (d, "A");
    CHECK (d.find (mine) != nullptr);
}

static void testPlaylists()
{
    Fixture f;
    auto& d = f.d;
    const auto second = [&] (const String& id) { return edits::spanOf (d, *d.find (id)); };

    // 120 bpm: beat 4 is 2 s, so the clip covers 2..12 s
    CHECK (isNear (second (f.clip).start, 2));
    CHECK (isNear (second (f.clip).end, 12));

    d.apply (tx (edits::duplicatePlaylist (d, f.track)));
    CHECK (d.playlistsOf (f.track).size() == 2);
    auto* take2 = d.activePlaylist (f.track);
    CHECK (take2->str ("name") == "Vox.02");
    CHECK (d.childrenOf (take2->id).size() == 1);

    d.apply (tx (edits::newPlaylist (d, f.track)));
    const auto main = d.activePlaylist (f.track)->id;
    CHECK (d.childrenOf (main).empty());

    // comp: 3..5 s from the first playlist, then 4..6 s again
    d.apply (tx (edits::copyRangeToActive (d, f.playlist, { 3, 5 })));
    CHECK (d.childrenOf (main).size() == 1);
    CHECK (isNear (d.childrenOf (main)[0]->num ("offset"), 1));
    d.apply (tx (edits::copyRangeToActive (d, f.playlist, { 4, 6 })));
    CHECK (d.childrenOf (main).size() == 2);
    double total = 0;
    for (auto* c : d.childrenOf (main))
        total += c->num ("length");
    CHECK (isNear (total, 3));

    // the first playlist was only read
    CHECK (isNear (second (f.clip).length(), 10));

    // a hole in the middle leaves two parts that still line up with the source
    d.apply (tx (edits::clearRange (d, f.playlist, { 5, 6 })));
    CHECK (d.childrenOf (f.playlist).size() == 2);
    for (auto* c : d.childrenOf (f.playlist))
        CHECK (isNear (edits::spanOf (d, *c).start - c->num ("offset"), 2));

    d.apply (tx (edits::activatePlaylist (d, f.playlist)));
    CHECK (d.activePlaylist (f.track)->id == f.playlist);
    d.apply (tx (edits::deletePlaylist (d, f.playlist)));
    CHECK (d.activePlaylist (f.track) != nullptr && d.activePlaylist (f.track)->id != f.playlist);

    while (d.playlistsOf (f.track).size() > 1)
        d.apply (tx (edits::deletePlaylist (d, d.activePlaylist (f.track)->id)));
    CHECK (edits::deletePlaylist (d, d.activePlaylist (f.track)->id).empty());

    // trimming stops at the ends of the source file
    Fixture g;
    g.d.apply (tx (edits::trim (g.d, g.clip, 6, 1000)));
    CHECK (isNear (edits::spanOf (g.d, *g.d.find (g.clip)).start, 3));
    CHECK (isNear (edits::spanOf (g.d, *g.d.find (g.clip)).end, 12));
    g.d.apply (tx (edits::trim (g.d, g.clip, 0, 24)));
    CHECK (isNear (edits::spanOf (g.d, *g.d.find (g.clip)).start, 2));

    // overlapping clips get a crossfade
    Fixture x;
    x.d.apply (tx (edits::paste (x.d, edits::copyClip (x.d, x.clip), x.track, 28)));       // 14..24 s
    String other;
    for (auto* c : x.d.childrenOf (x.playlist))
        if (c->id != x.clip)
            other = c->id;
    x.d.apply (tx (edits::withCrossfades (x.d, { Change::set (other, { { "start", 23 } }) }, other)));     // 11.5 s
    CHECK (isNear (x.d.find (x.clip)->num ("fadeOut"), 0.5) && isNear (x.d.find (other)->num ("fadeIn"), 0.5));
    CHECK (isNear (x.d.find (x.clip)->num ("fadeIn"), 0));

    // a clip that is put on another one covers it: what lies under it goes, and the joints get a micro fade
    {
        Document o;
        const auto clip = [&] (const String& id, double start, double offset, double length, Props more = {})
        {
            Props p { { "parent", "lane" }, { "file", "a.wav" }, { "source", 100 }, { "start", start }, { "offset", offset }, { "length", length } };
            for (auto& [k, v] : more)
                p[k] = v;
            return Change::add (id, "audio", p);
        };
        // 120 bpm: a beat is half a second. a: 0..4 s, b: 5..9 s, c: 10..20 s
        const auto fresh = [&]
        {
            o = {};
            o.apply (tx ({ Change::add ("t", "track", { { "kind", "audio" }, { "playlist", "lane" } }), Change::add ("lane", "playlist", { { "parent", "t" } }),
                           clip ("a", 0, 10, 4), clip ("b", 10, 20, 4), clip ("c", 20, 30, 10) }));
        };
        const auto move = [&] (const String& id, double beat) { const Changes c { Change::set (id, { { "start", beat } }) }; o.apply (tx (edits::placeOver (o, c, edits::movedBy (c)))); };
        const auto span = [&] (const String& id) { return edits::spanOf (o, *o.find (id)); };
        const auto micro = edits::microFade;

        fresh();
        move ("b", 6);                                              // 3..7 s
        CHECK (isNear (span ("b").start, 3) && isNear (span ("b").end, 7) && isNear (span ("a").end, 3 + micro) && isNear (span ("a").start, 0));
        CHECK (isNear (o.find ("a")->num ("fadeOut"), micro) && isNear (o.find ("b")->num ("fadeIn"), micro) && isNear (o.find ("b")->num ("fadeOut"), 0) && isNear (o.find ("b")->num ("offset"), 20));
        move ("b", 24);                                             // 12..16 s, in the middle of c
        CHECK (o.childrenOf ("lane").size() == 4 && isNear (span ("c").start, 10) && isNear (span ("c").end, 12 + micro));
        for (auto* x : o.childrenOf ("lane"))
            if (x->id != "a" && x->id != "b" && x->id != "c")
                CHECK (isNear (edits::spanOf (o, *x).start, 16 - micro) && isNear (edits::spanOf (o, *x).end, 20) && isNear (x->num ("offset"), 36 - micro) && isNear (x->num ("fadeIn"), micro) && isNear (x->num ("fadeOut"), 0));
        fresh();
        move ("c", 8);                                              // 4..14 s: b is gone, a only touches it
        CHECK (o.find ("b") == nullptr && isNear (span ("a").end, 4) && isNear (o.find ("a")->num ("fadeOut"), 0));

        // an edge that is pulled does the same, but a crossfade that somebody made keeps being one
        fresh();
        const auto pull = [&] (const String& id, double from, double to) { const auto c = edits::trim (o, id, from, to); o.apply (tx (edits::placeOver (o, c, edits::movedBy (c), true))); };
        pull ("a", 0, 12);
        CHECK (isNear (span ("a").end, 6) && isNear (span ("b").start, 6 - micro) && isNear (o.find ("b")->num ("offset"), 21 - micro));
        fresh();
        o.apply (tx (edits::withCrossfades (o, { Change::set ("b", { { "start", 6 } }) }, "b")));      // 3..7 s, a second over a
        CHECK (isNear (o.find ("b")->num ("fadeIn"), 1));
        pull ("b", 6, 13);
        CHECK (isNear (o.find ("b")->num ("fadeIn"), 1) && isNear (o.find ("a")->num ("fadeOut"), 1) && isNear (span ("a").end, 4) && isNear (span ("b").end, 6.5));
        pull ("b", 7, 13);
        CHECK (isNear (o.find ("b")->num ("fadeIn"), 0.5) && isNear (o.find ("a")->num ("fadeOut"), 0.5) && isNear (span ("a").end, 4));
        // both together: nothing changes between them. On another clip, the crossfade's long fade does not come along
        const Changes both { Change::set ("a", { { "start", 100 } }), Change::set ("b", { { "start", 107 } }) };
        o.apply (tx (edits::placeOver (o, both, edits::movedBy (both))));
        CHECK (isNear (o.find ("b")->num ("fadeIn"), 0.5) && isNear (o.find ("a")->num ("length"), 4));
        move ("b", 30);
        CHECK (isNear (span ("c").end, 15 + micro) && isNear (o.find ("b")->num ("fadeIn"), micro));
    }

    // MIDI split: a held note continues on the other side
    String t;
    g.d.apply (tx (edits::addTrack (g.d, "midi", "Keys", &t)));
    g.d.apply (tx ({ Change::add ("m", "midi", { { "parent", t }, { "start", 4 }, { "length", 8 } }),
                     Change::add ("n1", "note", { { "parent", "m" }, { "start", 3 }, { "length", 2 } }),
                     Change::add ("n2", "note", { { "parent", "m" }, { "start", 6 }, { "length", 1 } }) }));
    g.d.apply (tx (edits::split (g.d, "m", 8)));
    CHECK (g.d.childrenOf (t).size() == 2);
    CHECK (isNear (g.d.find ("n1")->num ("length"), 1));
    CHECK (isNear (g.d.find ("n2")->num ("start"), 2));
    CHECK (g.d.childrenOf (g.d.find ("n2")->parent()).size() == 2);
}

/** The server's decision, without a network. */
struct Referee
{
    Document d;
    HostRule rule;
    juce::int64 seq = 0;

    HostRule::Verdict receive (Changes c, bool host, juce::int64 base)
    {
        Transaction t { newId(), host ? "Host" : "Guest", std::move (c), base };
        auto v = rule.judge (d, t, host);
        if (! v.accepted)
            return v;
        t.changes.insert (t.changes.begin(), v.takeBackFirst.begin(), v.takeBackFirst.end());
        rule.forget (v.overruled);
        t.seq = ++seq;
        rule.remember (d, t, host);
        d.apply (t);
        return v;
    }
};

static void testConflicts()
{
    Referee r;
    String track;
    r.receive (edits::addTrack (r.d, "audio", "Vox", &track), true, 0);
    r.receive ({ Change::add ("c", "audio", { { "parent", r.d.activePlaylist (track)->id }, { "start", 4 }, { "length", 10 }, { "source", 10 } }) }, true, 1);
    const auto seen = r.seq;

    // host first, then a guest who had not seen it: the guest's edit is cancelled as a whole
    r.receive ({ Change::set ("c", { { "start", 8 } }) }, true, seen);
    CHECK (! r.receive ({ Change::set ("c", { { "length", 3 }, { "gain", -6 } }) }, false, seen).accepted);
    CHECK (isNear (r.d.find ("c")->num ("length"), 10) && isNear (r.d.find ("c")->num ("gain"), 0));

    // having seen it, the guest may edit
    CHECK (r.receive ({ Change::set ("c", { { "start", 9 } }) }, false, r.seq).accepted);
    CHECK (isNear (r.d.find ("c")->num ("start"), 9));

    // guest first, twice, host has seen neither: both go, and the other values are back too
    const auto before = r.seq;
    const auto text = r.d.fingerprint();
    r.receive ({ Change::set ("c", { { "start", 1 }, { "length", 5 }, { "offset", 2 } }) }, false, before);
    r.receive ({ Change::set ("c", { { "start", 2 } }) }, false, before + 1);
    r.receive ({ Change::set (track, { { "volume", -9 } }) }, false, before + 2);
    CHECK (r.receive ({ Change::set ("c", { { "start", 12 } }) }, true, before).overruled.size() == 2);
    CHECK (isNear (r.d.find ("c")->num ("start"), 12));
    CHECK (isNear (r.d.find ("c")->num ("length"), 10) && isNear (r.d.find ("c")->num ("offset"), 0));
    CHECK (isNear (r.d.find (track)->num ("volume"), -9));     // not the same thing: it stays

    // a guest deletes what the host is working on: it comes back
    const auto s2 = r.seq;
    r.receive ({ Change::del (track) }, false, s2);
    CHECK (r.d.find ("c") == nullptr);
    r.receive ({ Change::set ("c", { { "gain", -2 } }) }, true, s2);
    CHECK (r.d.find ("c") != nullptr && isNear (r.d.find ("c")->num ("gain"), -2) && isNear (r.d.find ("c")->num ("start"), 12));

    // the host deletes, the guest was still moving it
    const auto s3 = r.seq;
    r.receive ({ Change::del (track) }, true, s3);
    CHECK (! r.receive ({ Change::set ("c", { { "start", 0 } }) }, false, s3).accepted);
    CHECK (text.isNotEmpty() && r.d.tracks().empty());

    // both touch the same knob of a plugin for the first time: the host's value, whoever was first
    String t2, comp;
    r.receive (edits::addTrack (r.d, "midi", "Keys", &t2), true, r.seq);
    r.receive (edits::addInsert (r.d, t2, comp1, &comp), true, r.seq);
    const auto knob = [&] (const char* key, double v) { return Changes { Change::add (edits::paramId (comp, key), "param", { { "parent", comp }, { "key", key }, { "value", v } }) }; };
    const auto s4 = r.seq;
    CHECK (r.receive (knob ("1", 0.1), false, s4).accepted);
    CHECK (r.receive (knob ("1", 0.9), true, s4).overruled.size() == 1);
    CHECK (isNear (r.d.find (edits::paramId (comp, "1"))->num ("value"), 0.9));
    CHECK (! r.receive (knob ("1", 0.2), false, s4).accepted);
    CHECK (r.receive (knob ("2", 0.4), false, s4).accepted);        // another knob: no conflict
    CHECK (r.receive (knob ("1", 0.3), false, r.seq).accepted && isNear (r.d.find (edits::paramId (comp, "1"))->num ("value"), 0.3));

    // a MIDI track has one instrument, in the first slot; an audio track has none
    r.receive (edits::addInsert (r.d, t2, "NeuroS38"), true, r.seq);
    r.receive (edits::addInsert (r.d, t2, synth1), true, r.seq);
    CHECK (r.d.insertsOf (t2).size() == 2 && r.d.insertsOf (t2).front()->str ("effect") == synth1);
    String audioTrack;
    r.receive (edits::addTrack (r.d, "audio", "Vox", &audioTrack), true, r.seq);
    CHECK (edits::addInsert (r.d, audioTrack, "NeuroS38").empty());

    // the memory of the host's edits survives a restart
    HostRule loaded;
    loaded.fromVar (juce::JSON::parse (juce::JSON::toString (r.rule.toVar())));
    CHECK (! loaded.judge (r.d, { "u", "Guest", { Change::set ("c", { { "start", 0 } }) }, s3 }, false).accepted);
}

/** Tempo changes and the lines of volume and pan. */
static void testReaperMoves()
{
    TempFolder t;
    const auto rpp = t.f.getChildFile ("song.rpp");
    rpp.replaceWithText (R"(<REAPER_PROJECT 0.1 "7.0/win64" 1700000000
  TEMPO 100 4 4
  <TEMPOENVEX
    ACT 0 -1
    PT 0 120 1 262147 0 1
    PT 4 120 0
    PT 12 60 1
    PT 20 90 1 262148 0 1
  >
  <TRACK {A}
    NAME Keys
    VOLPAN 0.5 0.25 -1 -1 1
    AUTOMODE 0
    <VOLENV2
      ACT 1 -1
      VOLTYPE 1
      PT 0 1 1
      PT 4 0.5 0
      PT 12 2 0
    >
    <PANENV2
      ACT 1 -1
      PT 0 0 0
      PT 4 1 0
    >
    <MUTEENV
      PT 0 1 1
      PT 4 0 1
    >
    <ITEM
      POSITION 12
      LENGTH 10
      LOOP 0
      SOFFS 1
      <SOURCE MIDI
        HASDATA 1 960 QN
        E 960 90 3c 40
        E 480 80 3c 00
        E 8160 90 3e 40
        E 960 80 3e 00
      >
    >
  >
  <TRACK {B}
    NAME Still
    VOLPAN 0.5 0.25 -1 -1 1
    AUTOMODE 1
    <VOLENV2
      PT 0 1 1
      PT 4 1 0
    >
    <PANENV2
      ACT 0 -1
      PT 0 0 0
      PT 4 1 0
    >
  >
>
)");
    ImportedProject p;
    CHECK (ImportedProject::read (rpp, p) && p.tracks.size() == 2);
    TempoMap m;
    m.set (p.bpm, p.tempo);
    // 8 beats at 120, then 8 seconds from 120 down to 60: that is 12 beats, half of the way at 90 bpm after 4 seconds
    CHECK (isNear (m.beatAt (4), 8) && isNear (m.beatAt (8), 15, 0.001) && isNear (m.bpmAt (15), 90, 0.05) && isNear (m.beatAt (12), 20, 0.001) && isNear (m.secondsAt (20), 12, 0.0005));
    CHECK (isNear (m.beatAt (20), 28, 0.001) && isNear (m.bpmAt (28.1), 90) && isNear (m.bpmAt (27.9), 60));
    CHECK (p.beatsInBar == 3 && p.beatUnit == 4 && p.skipped.joinIntoString ("|").contains ("time signature"));

    // the item begins in the first second of its notes, which is one beat there
    CHECK (p.tracks[0].midi.size() == 1);
    if (p.tracks[0].midi.size() == 1)
    {
        const auto& midi = p.tracks[0].midi[0];
        CHECK (isNear (midi.position, 20, 0.001) && isNear (midi.length, 11, 0.001));
        const auto before = 20 - m.beatAt (11);
        CHECK (before > 1.0 && before < 1.1 && midi.notes.size() == 1 && isNear (midi.notes[0].start, 10 - before + 0.0, 0.01));
    }

    auto& volume = p.tracks[0].automation["volume"];
    CHECK (isNear (automation::valueAt (volume, 7.9, 0), automation::faderOf (-6.02), 0.002) && isNear (automation::valueAt (volume, 8.01, 0), automation::faderOf (-12.04), 0.01));
    CHECK (isNear (automation::valueAt (volume, 20, 0), automation::faderOf (0), 0.002));
    // above 0 is on the left there. The fader stands a little to the right before it
    auto& pan = p.tracks[0].automation["pan"];
    CHECK (isNear (automation::valueAt (pan, 0, 0), 0.625) && isNear (automation::valueAt (pan, 8, 0), 0.125));
    CHECK (p.skipped.joinIntoString ("|").contains ("Automation on \"Keys\": mute"));
    CHECK (p.tracks[1].automation.empty() && isNear (p.tracks[1].volumeDb, 0, 0.01) && isNear (p.tracks[1].pan, 0.25) && p.skipped.size() == 2);

    Document d;
    ImportedProject::Places places;
    d.apply (tx (p.tracksFor (d, places)));
    CHECK (isNear (d.tempo().secondsAt (28), 20, 0.0005) && automation::targetsOf (d, d.tracks()[0]->id).size() == 2);
    const auto line = automation::lineOf (d, { d.tracks()[0]->id, "volume" });
    CHECK (line.size() > 3 && line[1].beat < line[2].beat && line[1].value > line[2].value && isNear (line[2].beat, 8, 0.01));
}

static void testReaper()
{
    testReaperMoves();
    TempFolder t;
    juce::WavAudioFormat wav;
    t.f.getChildFile ("Media").createDirectory();
    for (auto* name : { "Media/vox 1.wav", "Media/vox 2.wav", "bass.wav" })
    {
        juce::AudioBuffer<float> b (1, 48000 * 4);
        b.clear();
        b.setSample (0, 0, (float) String (name).length() / 100);
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (t.f.getChildFile (name)), 48000, 1, 16, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }

    const auto rpp = t.f.getChildFile ("song.rpp");
    rpp.replaceWithText (R"(<REAPER_PROJECT 0.1 "7.0/win64" 1700000000
  RIPPLE 0
  TEMPO 90 4 4
  <TRACK {AAAA}
    NAME "Lead Vox"
    VOLPAN 0.5 -0.25 -1 -1 1
    MUTESOLO 0 0 0
    <ITEM
      POSITION 2.5
      LENGTH 3
      FADEIN 1 0.01 0 1 0 0 0
      FADEOUT 1 0.5 0 1 0 0 0
      MUTE 0 0
      NAME "take one"
      VOLPAN 1 0 1 -1
      SOFFS 0.75
      PLAYRATE 1 1 0 -1 0 0.0025
      <SOURCE WAVE
        FILE "Media\vox 1.wav"
      >
      TAKE SEL
      NAME 'take "two"'
      SOFFS 0.25
      PLAYRATE 1 1 0 -1 0 0.0025
      <SOURCE WAVE
        FILE "D:\Old Disk\Song\Media\vox 2.wav"
      >
    >
    <ITEM
      POSITION 10
      LENGTH 1
      PLAYRATE 1.5 1 0
      <SOURCE WAVE
        FILE "bass.wav"
      >
    >
  >
  <TRACK {BBBB}
    NAME Bass
    MUTESOLO 1 0 0
    <ITEM
      POSITION 0
      LENGTH 60
      <SOURCE WAVE
        FILE "bass.wav"
      >
    >
    <ITEM
      POSITION 3
      LENGTH 1
      <SOURCE MIDI
        HASDATA 1 960 QN
      >
    >
  >
>
)");

    // the raw string keeps both backslashes, REAPER writes one
    rpp.replaceWithText (rpp.loadFileAsString().replace ("\\\\", "\\"));

    ImportedProject p;
    CHECK (ImportedProject::read (rpp, p));
    CHECK (isNear (p.bpm, 90));
    CHECK (p.tracks.size() == 2);
    CHECK (p.files().size() == 3);
    CHECK (p.skipped.isEmpty());
    CHECK (p.tracks[1].midi.size() == 1 && p.numItems() == 5);

    ProjectFolder project (t.f.getChildFile ("shared"));
    std::map<String, ImportedProject::Shared> shared;
    for (auto& f : p.files())
        shared[f.getFullPathName()] = { project.import (f, ProjectFolder::Kind::audio), 4.0 };

    Document d;
    d.apply (tx (p.toChanges (d, shared)));
    CHECK (isNear (d.project().num ("bpm"), 90));
    CHECK (d.tracks().size() == 3);         // the bass has audio and MIDI
    auto* vox = d.tracks()[0];
    CHECK (vox->str ("name") == "Lead Vox");
    CHECK (isNear (vox->num ("volume"), -6.02, 0.01) && isNear (vox->num ("pan"), -0.25));
    CHECK (d.playlistsOf (vox->id).size() == 2);
    auto clips = d.childrenOf (d.activePlaylist (vox->id)->id);
    std::sort (clips.begin(), clips.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    CHECK (clips.size() == 2);
    // the one that plays 1.5 times as fast
    CHECK (isNear (edits::spanOf (d, *clips[1]).start, 10) && isNear (edits::spanOf (d, *clips[1]).length(), 1) && isNear (clips[1]->num ("length"), 1.5));
    CHECK (isNear (warp::recipeOf (d, *clips[1]).scale, 1 / 1.5) && (int) clips[1]->num ("stretch") == warp::rhythmic);
    CHECK (clips[0]->str ("name") == "take \"two\"");
    CHECK (isNear (edits::spanOf (d, *clips[0]).start, 2.5) && isNear (clips[0]->num ("length"), 3) && isNear (clips[0]->num ("offset"), 0.25));
    CHECK (isNear (clips[0]->num ("fadeOut"), 0.5));
    auto* bass = d.tracks()[1];
    CHECK (bass->flag ("mute"));
    CHECK (isNear (d.childrenOf (d.activePlaylist (bass->id)->id)[0]->num ("length"), 4));     // not past the end of the file

    // into a project with another tempo: the seconds stay
    Document other;
    other.apply (tx (edits::addTrack (other, "midi", "Keys")));
    other.apply (tx (p.toChanges (other, shared)));
    CHECK (isNear (other.project().num ("bpm"), 120));
    auto* v2 = other.tracks()[1];
    {
        std::set<double> starts;
        for (auto* c : other.childrenOf (other.activePlaylist (v2->id)->id))
            starts.insert (std::round (edits::spanOf (other, *c).start * 1000) / 1000);
        CHECK (starts == (std::set<double> { 2.5, 10.0 }));
    }

    CHECK (! ImportedProject::read (t.f.getChildFile ("bass.wav"), p));

    // folders, a bus with sends, notes and markers
    rpp.replaceWithText (R"(<REAPER_PROJECT 0.1 "7.0/win64" 1700000000
  TEMPO 120 4 4
  MARKER 1 8 Verse 0
  MARKER 2 16 "Chorus one" 1
  MARKER 2 24 "" 1
  <TRACK {A}
    NAME Drums
    ISBUS 1 1
  >
  <TRACK {B}
    NAME Kick
    ISBUS 0 0
    <ITEM
      POSITION 1
      LENGTH 4
      LOOP 1
      NAME beat
      SOFFS 0
      PLAYRATE 1 1 0
      <SOURCE MIDI
        HASDATA 1 960 QN
        E 0 90 24 7f
        E 480 80 24 00
        e 480 90 26 40
        E 240 90 26 00
        E 720 b0 7b 00
      >
    >
  >
  <TRACK {C}
    NAME Snare
    ISBUS 2 -1
  >
  <TRACK {D}
    NAME Reverb
    AUXRECV 1 0 0.5 0 0 0
    AUXRECV 2 3 1 0 0 0
  >
  <TRACK {E}
    NAME Empty
  >
>
)");
    CHECK (ImportedProject::read (rpp, p));
    CHECK (p.skipped.isEmpty() && p.markers.size() == 2 && p.markers[1].name == "Chorus one");
    Document e;
    e.apply (tx (p.toChanges (e, {})));
    const auto places = routing::tree (e);
    CHECK (places.size() == 5);
    CHECK (places[0].track->str ("kind") == "folder" && places[1].depth == 1 && places[2].depth == 1 && places[3].depth == 0);
    CHECK (places[3].track->str ("kind") == "aux" && places[4].track->str ("kind") == "audio");
    const auto g = routing::resolve (e);
    CHECK (g.sends.size() == 2 && g.output.at (places[1].track->id) == places[0].track->id);
    const auto beat = e.childrenOfType (places[1].track->id, "midi");
    CHECK (beat.size() == 1 && isNear (beat[0]->num ("start"), 2) && isNear (beat[0]->num ("length"), 8));
    const auto notes = e.childrenOf (beat[0]->id);
    CHECK (notes.size() == 8);              // two beats of notes, four times
    int kicks = 0;
    for (auto* n : notes)
        if (n->num ("pitch") == 36)
        {
            CHECK (isNear (n->num ("length"), 0.5) && n->num ("velocity") == 127 && isNear (std::fmod (n->num ("start"), 2.0), 0));
            ++kicks;
        }
    CHECK (kicks == 4);
}

//==============================================================================
template <typename Condition>
static bool pumpUntil (std::vector<Client*> clients, Condition done, int timeoutMs = 10000)
{
    const auto end = monotonicMs() + timeoutMs;
    while (monotonicMs() < end)
    {
        for (auto* c : clients)
            c->pump();
        if (done())
            return true;
        juce::Thread::sleep (2);
    }
    return false;
}

struct Session
{
    TempFolder folder;
    std::unique_ptr<Server> server;
    int port = 0;

    Session()           { open(); }

    void open()
    {
        server = std::make_unique<Server> (Server::Options { folder.f.getChildFile ("server"), "secret", port, "127.0.0.1", "host key" });
        const auto r = server->start();
        CHECK (r.wasOk());
        port = server->getPort();
    }

    ServerAddress address (String password = "secret") const    { return { "127.0.0.1", password, port }; }
    std::unique_ptr<Client> join (String name)
    {
        auto c = std::make_unique<Client> (address(), name, folder.f.getChildFile (name), name == "Anna" ? "host key" : "");
        CHECK (pumpUntil ({ c.get() }, [&] { return c->getState() == Client::State::online; }));
        return c;
    }
};

static void testNetwork()
{
    Session s;

    {
        Client wrong (s.address ("guess"), "X", s.folder.f.getChildFile ("X"));
        CHECK (pumpUntil ({ &wrong }, [&] { return wrong.getState() == Client::State::refused; }));
        CHECK (wrong.getRefusal() == "password");
    }

    {
        const auto line = lineTest::run (s.address(), [] { return true; });
        std::cout << "    line: " << line.ms << " ms, down " << line.down / 1.0e6 << " MB/s, files " << line.filesDown / 1.0e6 << ", up " << line.up / 1.0e6 << ", files " << line.filesUp / 1.0e6 << "\n";
        CHECK (line.ok && line.down > 1.0e6 && line.up > 1.0e6 && line.filesDown > 1.0e5 && line.filesUp > 1.0e5 && line.ms < 1000);
        const auto same = lineTest::Result::fromVar (line.toVar());
        CHECK (same.ok && isNear (same.down, line.down, 1));
        CHECK (! lineTest::run (s.address ("guess"), [] { return true; }).ok);
    }

    auto a = s.join ("Anna"), b = s.join ("Boris");
    const auto quiet = [&] { return a->getNumUnsent() == 0 && b->getNumUnsent() == 0
                                 && a->document().fingerprint() == s.server->fingerprint()
                                 && b->document().fingerprint() == s.server->fingerprint(); };

    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->getOthers().size() == 1 && b->getOthers().size() == 1; }));

    String track;
    a->perform (edits::addTrack (a->document(), "midi", "Keys", &track));
    a->perform ({ Change::add ("m", "midi", { { "parent", track }, { "length", 64 } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->document().find ("m") != nullptr; }));

    // both hammer on the same things without waiting for each other
    juce::Random r (1);
    for (int i = 0; i < 1500; ++i)
    {
        for (auto* c : { a.get(), b.get() })
        {
            auto notes = c->document().childrenOf ("m");
            const auto pick = [&] { return notes[(size_t) r.nextInt ((int) notes.size())]->id; };
            const int action = r.nextInt (10);

            if (action < 4 || notes.empty())
                c->perform ({ Change::add (newId(), "note", { { "parent", "m" }, { "pitch", r.nextInt (128) }, { "start", r.nextDouble() * 60 } }) });
            else if (action < 7)
                c->perform ({ Change::set (pick(), { { "start", r.nextDouble() * 60 }, { "pitch", r.nextInt (128) } }) });
            else if (action < 8)
                c->perform ({ Change::del (pick()) });
            else if (action < 9)
                c->undo();
            else
                c->redo();
        }
        if (r.nextInt (3) == 0) a->pump();
        if (r.nextInt (5) == 0) b->pump();
    }
    CHECK (pumpUntil ({ a.get(), b.get() }, quiet, 30000));
    CHECK (a->document().childrenOf ("m").size() > 10);

    // the same fader at the same moment: Anna is the host
    int overruled = 0;
    b->onOverruled = [&] { ++overruled; };
    a->onOverruled = [&] { overruled += 1000; };
    CHECK (a->amHost() && ! b->amHost());
    for (int i = 0; i < 6; ++i)
    {
        // whoever is first, neither has seen the other's edit
        auto& first = i % 2 == 0 ? *a : *b;
        auto& second = i % 2 == 0 ? *b : *a;
        first.perform ({ Change::set (track, { { "volume", &first == a.get() ? -10 - i : -40 } }) });
        juce::Thread::sleep (30);
        second.perform ({ Change::set (track, { { "volume", &second == a.get() ? -10 - i : -40 } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, quiet));
        CHECK (isNear (a->document().find (track)->num ("volume"), -10 - i));
    }
    CHECK (overruled == 6);

    // transport: both compute the same position from the shared clock
    a->setTransport (true, 8);
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->transport().playing && a->transport().playing; }));
    pumpUntil ({ a.get(), b.get() }, [] { return false; }, 2500);
    CHECK (isNear (a->sharedBeat(), b->sharedBeat(), 0.02));      // 10 ms at 120 bpm
    CHECK (a->sharedBeat() > 11 && a->sharedBeat() < 13);

    // the server goes away; both go on working and meet again
    s.server->stop();
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->getState() == Client::State::offline && b->getState() == Client::State::offline; }));
    a->perform ({ Change::set (track, { { "name", "Offline A" } }) });
    b->perform ({ Change::set (track, { { "volume", -7 } }) });
    b->perform ({ Change::add ("late", "note", { { "parent", "m" }, { "start", 1 } }) });
    CHECK (a->getNumUnsent() == 1 && b->getNumUnsent() == 2);
    s.open();
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->getState() == Client::State::online && b->getState() == Client::State::online && quiet(); }, 20000));
    CHECK (a->document().find ("late") != nullptr);
    CHECK (a->document().find (track)->str ("name") == "Offline A");
    CHECK (isNear (a->document().find (track)->num ("volume"), -7));

    // the chat, with a picture; what is written offline is sent later and only once
    int news = 0;
    b->onChat = [&] (auto&, bool isNew) { news += isNew ? 1 : 0; };
    const auto image = s.folder.f.getChildFile ("Kick mic.JPG");
    image.replaceWithText ("not really a picture");
    const auto name = a->folder().import (image, ProjectFolder::Kind::chat);
    CHECK (name.endsWith (".jpg") && Document::isValidSharedFile (name) && ! Document::isValidFileName (name));
    CHECK (a->folder().import (File::getSpecialLocation (File::currentExecutableFile), ProjectFolder::Kind::chat).isEmpty() && ! Document::isValidSharedFile (String::repeatedString ("a", 64) + ".exe"));
    a->say (String::fromUTF8 ("  Привет, 100% 🎸  "));
    a->say ({}, name, image.getFileName(), image.getSize());
    CHECK (a->chat().size() == 2 && a->chat()[0].time == 0);
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->chat().size() == 2 && a->chat()[1].time != 0; }));
    CHECK (b->chat()[0].text == String::fromUTF8 ("Привет, 100% 🎸") && b->chat()[0].from == "Anna" && b->chat()[1].title == "Kick mic.JPG" && news == 2);
    b->chatFiles().download (name);
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->chatFiles().isHere (name); }));
    s.server->stop();
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->getState() == Client::State::offline && a->getState() == Client::State::offline; }));
    b->say ("later");
    s.open();
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->chat().size() == 3 && b->chat().back().time != 0 && quiet(); }, 20000));
    CHECK (b->chat().size() == 3 && a->chat().back().text == "later");
    auto late = s.join ("Clara");
    CHECK (pumpUntil ({ late.get() }, [&] { return late->chat().size() == 3; }));
    late.reset();

    // everybody has the whole chat in their own folder. Clara opens her copy alone, writes something and comes back
    const auto claras = s.folder.f.getChildFile ("Clara/Data/chat.jsonl");
    ChatLog log;
    log.open (claras);
    CHECK (log.all().size() == 3 && log.all()[0]["text"].toString() == String::fromUTF8 ("Привет, 100% 🎸") && log.all()[1]["file"].toString() == name);
    const auto between = ((juce::int64) log.all()[1]["time"] + (juce::int64) log.all()[2]["time"]) / 2;
    const auto alone = message ("said", { { "id", "alone" }, { "from", "Clara" }, { "time", between }, { "text", "written alone" } });
    CHECK (log.add (alone) && ! log.add (alone) && log.all().size() == 4 && log.all()[2]["id"].toString() == "alone");
    CHECK (! log.add (message ("said", { { "id", "bad" }, { "from", "x" }, { "time", 5 }, { "file", "../evil.exe" } })) && ! log.add (message ("said", { { "id", "none" }, { "time", 5 } })));
    claras.appendText ("{\"id\":\"half", false, false, nullptr);          // the power went off
    news = 0;
    late = s.join ("Clara");
    CHECK (pumpUntil ({ a.get(), b.get(), late.get() }, [&] { return a->chat().size() == 4 && b->chat().size() == 4 && late->chat().size() == 4; }));
    CHECK (b->chat()[2].text == "written alone" && b->chat()[2].from == "Clara" && a->chat()[2].text == "written alone" && news == 0);
    late->say ("back again");
    CHECK (pumpUntil ({ a.get(), b.get(), late.get() }, [&] { return b->chat().size() == 5 && late->chat().back().time != 0; }));
    late.reset();
    for (auto* who : { "Clara", "server", "Boris" })
    {
        log.open (s.folder.f.getChildFile (who).getChildFile ("Data/chat.jsonl"));
        CHECK (log.all().size() == 5 && log.all().back()["text"].toString() == "back again" && log.knows ("alone"));
    }

    // a half-written line at the end of the journal is ignored
    const auto before = s.server->fingerprint();
    s.server->stop();
    s.folder.f.getChildFile ("server/Data/server.journal").appendText ("{\"uid\":\"broken");
    s.open();
    CHECK (s.server->fingerprint() == before);
}

/** How much two pictures of the same size differ, 0 to 255. */
static double difference (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds() || ! a.isValid())
        return 255;
    double sum = 0;
    int n = 0;
    for (int y = 0; y < a.getHeight(); y += 3)
        for (int x = 0; x < a.getWidth(); x += 3, ++n)
        {
            const auto p = a.getPixelAt (x, y), q = b.getPixelAt (x, y);
            sum += std::abs (p.getRed() - q.getRed()) + std::abs (p.getGreen() - q.getGreen()) + std::abs (p.getBlue() - q.getBlue());
        }
    return sum / 3 / n;
}

static void testVideo()
{
    // colours and sizes
    juce::Image image;
    auto picture = VideoSource::testPicture (1280, 720, false);
    CHECK (picture->grab (image) && image.getWidth() == 1280);
    {
        // what is sent: as chosen if the line and the computer allow it, and less if not
        const auto is = [] (const VideoStep& s, int h, double fps) { return s.height == h && s.fps == fps; };
        CHECK (is (videoStepFor (true, {}, 2500000, 0, {}), 720, 24) && is (videoStepFor (true, {}, 4000000, 0, {}), 1080, 24) && is (videoStepFor (true, {}, 4000000, 30, {}), 720, 24));
        CHECK (videoStepFor (true, {}, 200000, 0, {}).fps == 3 && is (videoStepFor (true, { 1080, 30 }, 6000000, 0, {}), 1080, 30) && is (videoStepFor (true, { 1080, 24 }, 2000000, 0, {}), 1080, 15));
        CHECK (is (videoStepFor (true, { 0, 10 }, 2000000, 0, {}), 1080, 10) && is (videoStepFor (false, {}, 700000, 0, {}), 540, 20) && is (videoStepFor (false, {}, 300000, 0, {}), 360, 20));
        // not to and fro
        const auto small = videoStepFor (true, {}, 2500000, 0, {});
        CHECK (is (videoStepFor (true, {}, 3200000, 0, small), 720, 24) && is (videoStepFor (true, {}, 3200000, 0, { 1920, 1080, 24 }), 1080, 24));
    }
    const auto yuv = Yuv::from (image, 1280, 720);
    CHECK (yuv.width == 1280 && yuv.height == 720 && difference (yuv.toImage (1280, 720), image.convertedToFormat (juce::Image::RGB)) < 3);
    const auto small = Yuv::from (image, 640, 640);
    CHECK (small.width == 640 && small.height == 360 && Yuv::from (image, 4000, 4000).width == 1280);
    CHECK (yuv.toImage (320, 320).getWidth() == 320 && yuv.toImage (320, 320).getHeight() == 180);
    CHECK (difference (yuv.toImage (640, 360), small.toImage (640, 360)) < 4);
    CHECK (Yuv::from (juce::Image (juce::Image::ARGB, 1365, 767, true), 1920, 1080).width == 1364 && Yuv::from ({}, 100, 100).width == 0);

    // what goes in comes out, and one that is missing does not matter if the next one stands alone
    {
        VideoEncoder encoder (640, 360, false, 15, 600000);
        VideoDecoder decoder;
        CHECK (encoder.isOk());
        Yuv in, out;
        bool key = false;
        int seen = 0, keys = 0;
        size_t bytes = 0;
        for (int i = 0; i < 45; ++i)
        {
            picture->grab (image);
            in = Yuv::from (image, 640, 360);
            const auto data = encoder.encode (in, i == 30, key, i * 1000.0 / 15);
            bytes += data.size();
            keys += ! data.empty() && key;
            if (i == 0)
                CHECK (key);
            if (i >= 20 && i < 30)
                continue;
            seen += ! data.empty() && decoder.decode (data.data(), data.size(), out);
        }
        std::cout << "video: " << bytes * 8 / 3 / 1000 << " kbit/s for 600, " << seen << " of 35 seen, " << keys << " keys" << std::endl;
        CHECK (keys == 2 && seen > 25 && bytes * 8 / 3 < 900000);
        CHECK (difference (in.toImage (640, 360), out.toImage (640, 360)) < 12);
        const char rubbish[] = "\0\0\0\1this is no video at all";
        CHECK (! VideoDecoder().decode (rubbish, sizeof (rubbish), out));
        VideoEncoder wrong (640, 360, true, 5, 600000);
        CHECK (wrong.encode (Yuv::from (image, 320, 180), false, key, 0).empty());
    }

    // a late answer is noticed once
    InFlight flight;
    flight.sent (1, 0);
    flight.sent (2, 10);
    flight.got (1, 30);
    flight.got (2, 40);
    CHECK (flight.isEmpty() && ! flight.takeSlow());
    flight.sent (3, 100);
    CHECK (! flight.isFull (500) && flight.isFull (1000));
    flight.got (3, 700);
    CHECK (flight.takeSlow() && ! flight.takeSlow() && ! flight.isFull (1000));

    // Anna shows her screen and her camera. Boris watches both, Clara only one
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris"), c = s.join ("Clara");
    const std::initializer_list<Client*> all { a.get(), b.get(), c.get() };
    auto camera = std::make_unique<VideoSender> (s.address(), "Anna", a->myId(), 1, VideoSource::testPicture (1280, 720, false));
    auto screen = std::make_unique<VideoSender> (s.address(), "Anna", a->myId(), 2, VideoSource::testPicture (1920, 1080, true));
    const auto shown = [&] { for (auto& p : b->getOthers()) if (p.name == "Anna") return p.videos; return std::vector<Client::Person::Video>(); };
    CHECK (pumpUntil (all, [&] { return shown().size() == 2; }));
    CHECK (shown().size() == 2 && shown()[0].slot == 1 && shown()[0].title == "Test picture" && ! shown()[0].isScreen && shown()[1].slot == 2 && shown()[1].isScreen);
    CHECK (pumpUntil (all, [&] { return camera->getPreview().isValid() && screen->getPreview().isValid(); }));
    CHECK (camera->getSent() == 0 && camera->getPreview().getWidth() == 640);        // nobody watches yet

    auto b1 = std::make_unique<VideoWatcher> (s.address(), "Boris", b->myId(), a->myId(), 1);
    auto b2 = std::make_unique<VideoWatcher> (s.address(), "Boris", b->myId(), a->myId(), 2);
    CHECK (pumpUntil (all, [&] { return b1->getCount() > 10 && b2->getCount() > 5; }, 15000));
    CHECK (camera->getWatching() == 1 && b1->getImage().getWidth() == 640 && b1->getImage().getHeight() == 360);
    b2->setWanted (4000, 4000);
    screen->setQuality ({ 1080, 10 });
    CHECK (pumpUntil (all, [&] { return b2->getImage().getWidth() == 1920; }, 10000));
    CHECK ((screen->getStep() == VideoStep { 1920, 1080, 10 }));
    screen->setQuality ({ 720, 24 });
    CHECK (pumpUntil (all, [&] { return b2->getImage().getWidth() == 1280; }, 10000));
    {
        const auto count = b2->getCount();
        pumpUntil (all, [] { return false; }, 3000);
        std::cout << "video: 720p, " << (b2->getCount() - count) / 3 << " pictures in a second" << std::endl;
        CHECK (b2->getCount() - count > 30);
    }
    // whoever comes later sees it soon
    auto c1 = std::make_unique<VideoWatcher> (s.address(), "Clara", c->myId(), a->myId(), 1);
    CHECK (pumpUntil (all, [&] { return c1->getCount() > 3; }, 6000));
    CHECK (camera->getWatching() == 2);
    c1->setWanted (320, 180);
    b1->setWanted (320, 180);
    CHECK (pumpUntil (all, [&] { return c1->getImage().getWidth() == 320 && b1->getImage().getWidth() == 320; }));
    CHECK (difference (c1->getImage(), b1->getImage()) < 20);

    // somebody who cannot keep up gets less of it, sees it go on, and the rate goes down
    const auto before = camera->getRate();
    VideoWatcher::slowness = 400;
    const auto from = c1->getCount(), sentBefore = camera->getSent();
    pumpUntil (all, [&] { return camera->getRate() < before / 2; }, 15000);
    std::cout << "video: rate " << before << " -> " << camera->getRate() << ", " << camera->getSent() - sentBefore << " sent, " << c1->getCount() - from << " seen" << std::endl;
    CHECK (camera->getRate() < before / 2 && c1->getCount() > from);
    VideoWatcher::slowness = 0;
    const auto low = camera->getRate();
    CHECK (pumpUntil (all, [&] { return camera->getRate() > low * 5 / 4; }, 25000));
    const auto again = c1->getCount();
    CHECK (pumpUntil (all, [&] { return c1->getCount() > again + 10; }, 5000));

    // when nobody watches any more, nothing is sent
    b1.reset();
    c1.reset();
    CHECK (pumpUntil (all, [&] { return camera->getWatching() == 0; }));
    const auto rest = camera->getSent();
    pumpUntil (all, [] { return false; }, 700);
    CHECK (camera->getSent() == rest);

    // the connection breaks and comes back
    s.server->stop();
    pumpUntil (all, [&] { return ! screen->isConnected(); });
    CHECK (! screen->isConnected());
    s.open();
    const auto seen = b2->getCount();
    CHECK (pumpUntil (all, [&] { return b2->getCount() > seen + 3; }, 20000));

    screen.reset();
    camera.reset();
    CHECK (pumpUntil (all, [&] { return shown().empty() && b->getOthers().size() == 2; }, 20000));
    b2.reset();

    // only looks what there is. The camera stays off, and the screen is nobody's business
    for (auto& choice : VideoSource::available())
        CHECK (choice.id.isNotEmpty() && choice.name.isNotEmpty());
    String problem;
    CHECK (VideoSource::open ("camera 99 nothing", problem) == nullptr && problem.isNotEmpty());
    CHECK (VideoSource::open ("screen 99", problem) == nullptr || ! juce::SystemStats::getOperatingSystemName().contains ("Windows"));
}

/** The way REAPER writes a VST3: a header with 2 inputs and 2 outputs, then two blocks, in lines of base64. */
static String reaperState (const juce::MemoryBlock& component, const juce::MemoryBlock& controller)
{
    juce::MemoryOutputStream header, state;
    header.writeInt (1234);
    header.writeInt ((int) 0xfeed5eee);
    for (int side = 0; side < 2; ++side)
    {
        header.writeInt (2);
        header.writeInt64 (1);
        header.writeInt64 (2);
    }
    state.writeInt ((int) component.getSize());
    state.writeInt (1);
    state << component;
    state.writeInt ((int) controller.getSize());
    state.writeInt (0);
    state << controller;
    header.writeInt ((int) state.getDataSize());
    header.writeInt (1);
    header.writeInt (0x10ffff);

    String out = juce::Base64::toBase64 (header.getData(), header.getDataSize()) + "\n";
    const auto* bytes = static_cast<const char*> (state.getData());
    for (size_t at = 0; at < state.getDataSize(); at += 96)
        out << juce::Base64::toBase64 (bytes + at, juce::jmin ((size_t) 96, state.getDataSize() - at)) << "\n";
    const char name[] = "\0Program 1\0\x10\0\0";
    return out + juce::Base64::toBase64 (name, sizeof (name) - 1) + "\n";
}

/** Four seconds of mono with one sample at the start that tells files apart. */
static void writeTone (const File& f, float first, int channels = 1)
{
    f.getParentDirectory().createDirectory();
    juce::AudioBuffer<float> b (channels, 48000 * 4);
    b.clear();
    b.setSample (0, 0, first);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), 48000, (unsigned int) channels, 16, {}, 0));
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

/** What becomes of a project in an empty document. */
static Document documentOf (const ImportedProject& p, double seconds = 4)
{
    std::map<String, ImportedProject::Shared> shared;
    for (auto& f : p.files())
        shared[f.getFullPathName()] = { f.getFileName(), seconds };
    Document d;
    d.apply (tx (p.toChanges (d, shared)));
    return d;
}

static std::vector<const Entity*> clipsOn (const Document& d, const String& track)
{
    for (auto* t : d.tracks())
        if (t->str ("name") == track && d.activePlaylist (t->id) != nullptr)
        {
            auto clips = d.childrenOf (d.activePlaylist (t->id)->id);
            std::sort (clips.begin(), clips.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
            return { clips.begin(), clips.end() };
        }
    return {};
}

/** What a set says about the sound card and MIDI ports, and racks with several chains. */
static void testAbletonPorts()
{
    TempFolder t;
    if (const auto real = juce::SystemStats::getEnvironmentVariable ("TORCH_ALS", {}); real.isNotEmpty())
    {
        ImportedProject p;
        CHECK (ImportedProject::read (File (real), p));
        for (auto& x : p.tracks)
        {
            std::cout << x.name << ": in " << x.ports.audioIn << x.ports.midiIn << " " << x.ports.channelIn << ", out " << x.ports.audioOut << " | " << x.ports.midiOut << " " << x.ports.channelOut
                      << (x.ports.monitored ? ", I" : "") << ", pan " << x.pan << ", pads " << x.pads.size() << "\n";
            for (auto& l : x.layers)
                std::cout << "    layer: pads " << l.pads.size() << ", plugins " << l.plugins.size() << ", " << l.volumeDb << " dB, pan " << l.pan << "\n";
        }
        for (auto& s : p.skipped)
            std::cout << "- " << s << "\n";
    }
    const auto to = [] (const char* what, const String& where) { return String ("<") + what + "><Target Value=\"" + where + "\"/></" + what + ">"; };
    const auto synth = [] (const char* name) { return String ("<PluginDevice><On><Manual Value=\"true\"/></On><PluginDesc><Vst3PluginInfo><Name Value=\"") + name + "\"/><DeviceType Value=\"" + (String (name).startsWith ("Synth") ? "1" : "2") + "\"/></Vst3PluginInfo></PluginDesc></PluginDevice>"; };
    const auto chain = [] (const String& devices, const char* volume, const char* pan, int low, int high)
    {
        return String ("<InstrumentBranch><DeviceChain><MidiToAudioDeviceChain><Devices>") + devices + "</Devices></MidiToAudioDeviceChain></DeviceChain><ZoneSettings><KeyRange><Min Value=\"" + String (low) + "\"/><Max Value=\"" + String (high)
               + "\"/></KeyRange></ZoneSettings><MixerDevice><Speaker><Manual Value=\"true\"/></Speaker><Volume><Manual Value=\"" + volume + "\"/></Volume><Panorama><Manual Value=\"" + pan + "\"/></Panorama></MixerDevice></InstrumentBranch>";
    };
    const auto rack = [] (const String& chains) { return "<InstrumentGroupDevice><On><Manual Value=\"true\"/></On><Branches>" + chains + "</Branches></InstrumentGroupDevice>"; };
    const auto notes = String ("<MainSequencer><MonitoringEnum Value=\"0\"/><ClipTimeable><ArrangerAutomation><Events><MidiClip><CurrentStart Value=\"0\"/><CurrentEnd Value=\"4\"/><Notes><KeyTracks>"
        "<KeyTrack><MidiKey Value=\"40\"/><Notes><MidiNoteEvent Time=\"0\" Duration=\"1\" Velocity=\"90\"/></Notes></KeyTrack><KeyTrack><MidiKey Value=\"80\"/><Notes><MidiNoteEvent Time=\"1\" Duration=\"1\" Velocity=\"90\"/></Notes></KeyTrack>"
        "</KeyTracks></Notes></MidiClip></Events></ArrangerAutomation></ClipTimeable></MainSequencer>");
    const auto file = t.f.getChildFile ("ports.als");
    file.replaceWithText ("<?xml version=\"1.0\"?>\n<Ableton MajorVersion=\"5\"><LiveSet><Tracks>"
        "<MidiTrack Id=\"1\"><Name><EffectiveName Value=\"Out\"/></Name><DeviceChain>" + to ("MidiInputRouting", "MidiIn/External.Dev:UCX II Midi Port 1{2A39-3F82-0-in-0}/4")
        + to ("MidiOutputRouting", "MidiOut/External.Dev:UCX II Midi Port 1{2A39-3F82-0-out-0}/15") + to ("AudioOutputRouting", "AudioOut/External/S3") + "<MainSequencer><MonitoringEnum Value=\"0\"/></MainSequencer></DeviceChain></MidiTrack>"
        "<AudioTrack Id=\"2\"><Name><EffectiveName Value=\"Back\"/></Name><DeviceChain>" + to ("AudioInputRouting", "AudioIn/External/M4") + to ("AudioOutputRouting", "AudioOut/External/M5")
        + "<MainSequencer><MonitoringEnum Value=\"1\"/></MainSequencer></DeviceChain></AudioTrack>"
        "<MidiTrack Id=\"3\"><Name><EffectiveName Value=\"Both\"/></Name><DeviceChain>" + to ("MidiInputRouting", "MidiIn/External.Dev:FromPush/-1") + to ("MidiOutputRouting", "MidiOut/None") + to ("AudioOutputRouting", "AudioOut/Main") + notes
        + "<DeviceChain><Devices>" + rack (chain (rack (chain (synth ("Synth A"), "1", "-0.5", 0, 127) + chain (synth ("Synth B") + synth ("Echo"), "0.5", "0.25", 0, 60)), "0.5", "0", 0, 127)
                                          + chain (synth ("Synth C"), "1", "0", 70, 127)) + synth ("Hall") + "</Devices></DeviceChain></DeviceChain></MidiTrack>"
        "</Tracks></LiveSet></Ableton>");
    ImportedProject p;
    CHECK (ImportedProject::read (file, p) && p.tracks.size() == 3);
    if (p.tracks.size() != 3)
        return;
    const auto& a = p.tracks[0].ports, & b = p.tracks[1].ports, & c = p.tracks[2].ports;
    CHECK (a.midiIn == "UCX II Midi Port 1" && a.channelIn == 5 && a.midiOut == "UCX II Midi Port 1" && a.channelOut == 16 && a.audioOut == "OUT 7+8" && a.monitored);
    CHECK (b.audioIn == "IN 5" && b.audioOut == "OUT 5+6" && isNear (p.tracks[1].pan, 1) && ! b.monitored && b.midiOut.isEmpty());
    CHECK (c.midiIn == "FromPush" && c.channelIn == 0 && c.midiOut.isEmpty() && c.audioOut.isEmpty());
    CHECK (p.skipped.joinIntoString ("|").contains ("output 6 alone") && p.skipped.joinIntoString ("|").contains ("every chain is a track"));

    const auto& both = p.tracks[2];
    CHECK (both.plugins.size() == 2 && both.plugins[0].name == "Synth A" && both.plugins[1].name == "Hall" && isNear (both.volumeDb, -6.02, 0.01) && isNear (both.pan, -0.5));
    CHECK (both.layers.size() == 2);
    if (both.layers.size() == 2)
    {
        const auto& in = both.layers[0], & far1 = both.layers[1];
        CHECK (in.plugins.size() == 3 && in.plugins[0].name == "Synth B" && in.plugins[1].name == "Echo" && in.plugins[2].name == "Hall");
        CHECK (isNear (both.volumeDb + in.volumeDb, -12.04, 0.01) && isNear (both.pan + in.pan, 0.25) && in.zone.high == 60);
        CHECK (far1.plugins.size() == 2 && far1.plugins[0].name == "Synth C" && isNear (both.volumeDb + far1.volumeDb, 0, 0.01) && isNear (both.pan + far1.pan, 0) && far1.zone.low == 70);
    }
    Document d;
    ImportedProject::Places places;
    d.apply (tx (p.tracksFor (d, places)));
    CHECK (d.tracks().size() == 5 && places.ports.size() == 5);
    const auto count = [&] (const String& name) { int n = 0; for (auto* k : d.tracks()) if (k->str ("name") == name) for (auto* m : d.childrenOfType (k->id, "midi")) n += (int) d.childrenOfType (m->id, "note").size(); return n; };
    CHECK (count ("Both") == 2 && count ("Both 2") == 1 && count ("Both 3") == 1);
    for (auto& [id, ports] : places.ports)
        CHECK (d.find (id) != nullptr);
}

static void testAbleton()
{
    testAbletonPorts();
    TempFolder t;
    writeTone (t.f.getChildFile ("Samples/Imported/loop.wav"), 0.1f);
    writeTone (t.f.getChildFile ("Samples/Imported/shot.wav"), 0.2f);

    const auto audio = [] (const char* name, double from, double to, const char* file, const String& inside)
    {
        return "<AudioClip Time=\"" + String (from) + "\"><CurrentStart Value=\"" + String (from) + "\"/><CurrentEnd Value=\"" + String (to) + "\"/><Name Value=\"" + name + "\"/>" + inside
               + "<SampleRef><FileRef><RelativePath Value=\"Samples/Imported/" + file + "\"/><Path Value=\"C:\\Somewhere Else\\" + file + "\"/></FileRef><DefaultDuration Value=\"192000\"/><DefaultSampleRate Value=\"48000\"/></SampleRef></AudioClip>";
    };
    const auto mixer = [] (const String& volume, const String& pan, const String& more = {})
    {
        return "<Mixer><Volume><Manual Value=\"" + volume + "\"/><AutomationTarget Id=\"900\"/></Volume><Pan><Manual Value=\"" + pan + "\"/><AutomationTarget Id=\"901\"/></Pan><Speaker><Manual Value=\"true\"/></Speaker>" + more + "</Mixer>";
    };
    const auto sequencer = [] (const String& clips) { return "<MainSequencer><Sample><ArrangerAutomation><Events>" + clips + "</Events></ArrangerAutomation></Sample></MainSequencer>"; };
    const String out = "<AudioOutputRouting><Target Value=\"AudioOut/Master\"/></AudioOutputRouting>";

    const String even = "<IsWarped Value=\"true\"/><WarpMode Value=\"4\"/><PitchCoarse Value=\"-2\"/><WarpMarkers><WarpMarker SecTime=\"0\" BeatTime=\"0\"/><WarpMarker SecTime=\"0.03\" BeatTime=\"0.05\"/></WarpMarkers>";
    const String set = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Ableton MajorVersion=\"5\"><LiveSet><Tracks>"
        "<GroupTrack Id=\"7\"><Name><EffectiveName Value=\"Drums\"/></Name><DeviceChain>" + mixer ("0.5", "0") + "<AudioOutputRouting><Target Value=\"AudioOut/Master\"/></AudioOutputRouting></DeviceChain></GroupTrack>"
        "<AudioTrack Id=\"8\"><Name><EffectiveName Value=\"Loop\"/></Name><Color Value=\"14\"/><TrackGroupId Value=\"7\"/>"
        "<AutomationEnvelopes><Envelopes><AutomationEnvelope Id=\"0\"><EnvelopeTarget><PointeeId Value=\"900\"/></EnvelopeTarget><Automation><Events>"
        "<FloatEvent Time=\"-63072000\" Value=\"1\"/><FloatEvent Time=\"4\" Value=\"1\"/><FloatEvent Time=\"8\" Value=\"0.5\"/></Events></Automation></AutomationEnvelope></Envelopes></AutomationEnvelopes>"
        "<DeviceChain>" + mixer ("1", "-0.5", "<Sends><TrackSendHolder Id=\"0\"><Send><Manual Value=\"0.5\"/></Send><Active Value=\"true\"/></TrackSendHolder></Sends>")
        + "<AudioOutputRouting><Target Value=\"AudioOut/GroupTrack\"/></AudioOutputRouting>"
        + sequencer (audio ("beat", 4, 10, "loop.wav", even + "<Loop><LoopStart Value=\"0\"/><LoopEnd Value=\"4\"/><StartRelative Value=\"0\"/><LoopOn Value=\"true\"/></Loop>")
                     + audio ("shot", 16, 18, "shot.wav", "<IsWarped Value=\"false\"/><SampleVolume Value=\"0.5\"/><Loop><LoopStart Value=\"0.25\"/><LoopEnd Value=\"2\"/><LoopOn Value=\"false\"/></Loop><Fades><FadeInLength Value=\"0.1\"/></Fades>")
                     + audio ("gone", 20, 22, "missing.wav", even)
                     + audio ("human", 24, 28, "loop.wav", "<IsWarped Value=\"true\"/><WarpMarkers><WarpMarker SecTime=\"0\" BeatTime=\"0\"/><WarpMarker SecTime=\"1\" BeatTime=\"2\"/><WarpMarker SecTime=\"2.5\" BeatTime=\"4\"/><WarpMarker SecTime=\"2.52\" BeatTime=\"4.04\"/></WarpMarkers><Loop><LoopStart Value=\"0\"/><LoopEnd Value=\"4\"/><LoopOn Value=\"false\"/></Loop>"))
        + "</DeviceChain></AudioTrack>"
        "<MidiTrack Id=\"9\"><Name><EffectiveName Value=\"Bass\"/></Name><TrackGroupId Value=\"-1\"/>"
        "<AutomationEnvelopes><Envelopes><AutomationEnvelope Id=\"0\"><EnvelopeTarget><PointeeId Value=\"950\"/></EnvelopeTarget><Automation><Events>"
        "<FloatEvent Time=\"-63072000\" Value=\"0\"/><FloatEvent Time=\"4\" Value=\"0\"/><FloatEvent Time=\"8\" Value=\"1\"/></Events></Automation></AutomationEnvelope></Envelopes></AutomationEnvelopes>"
        "<DeviceChain>" + mixer ("1", "0") + out +
        "<MainSequencer><ClipTimeable><ArrangerAutomation><Events><MidiClip Time=\"2\"><CurrentStart Value=\"2\"/><CurrentEnd Value=\"8\"/><Name Value=\"line\"/>"
        "<Loop><LoopStart Value=\"0\"/><LoopEnd Value=\"4\"/><StartRelative Value=\"1\"/><LoopOn Value=\"true\"/></Loop><Notes><KeyTracks><KeyTrack><MidiKey Value=\"36\"/><Notes>"
        "<MidiNoteEvent Time=\"0\" Duration=\"0.5\" Velocity=\"90\"/><MidiNoteEvent Time=\"3\" Duration=\"2\" Velocity=\"60\"/><MidiNoteEvent Time=\"2\" Duration=\"1\" Velocity=\"60\" IsEnabled=\"false\"/></Notes></KeyTrack></KeyTracks></Notes></MidiClip></Events></ArrangerAutomation></ClipTimeable></MainSequencer>"
        "<DeviceChain><Devices><PluginDevice><On><Manual Value=\"true\"/></On><PluginDesc><Vst3PluginInfo><Name Value=\"Synth\"/><DeviceType Value=\"1\"/><Preset><Vst3Preset>"
        "<Uid><Fields.0 Value=\"1\"/><Fields.1 Value=\"2\"/><Fields.2 Value=\"3\"/><Fields.3 Value=\"-4\"/></Uid><ProcessorState>\n 0A0B\n 0C</ProcessorState></Vst3Preset></Preset></Vst3PluginInfo></PluginDesc><ParameterList><PluginFloatParameter Id=\"0\"><ParameterName Value=\"Cutoff\"/><ParameterId Value=\"7\"/><ParameterValue><Manual Value=\"0\"/>"
        "<MidiControllerRange><Min Value=\"0\"/><Max Value=\"2\"/></MidiControllerRange><AutomationTarget Id=\"950\"/></ParameterValue></PluginFloatParameter></ParameterList></PluginDevice>"
        "<Eq8><On><Manual Value=\"false\"/></On></Eq8></Devices></DeviceChain></DeviceChain></MidiTrack>"
        "<ReturnTrack Id=\"10\"><Name><EffectiveName Value=\"A-Hall\"/></Name><DeviceChain>" + mixer ("1", "0") + out + "</DeviceChain></ReturnTrack>"
        "</Tracks><MasterTrack><DeviceChain><Mixer><Tempo><Manual Value=\"100\"/></Tempo><TimeSignature><Manual Value=\"299\"/></TimeSignature><Volume><Manual Value=\"1\"/></Volume></Mixer></DeviceChain></MasterTrack>"
        "<SendsPre><SendPreBool Id=\"0\" Value=\"true\"/></SendsPre>"
        "<Locators><Locators><Locator><Time Value=\"16\"/><Name Value=\"Drop\"/></Locator></Locators></Locators></LiveSet></Ableton>";

    // the way Live writes it: packed
    const auto als = t.f.getChildFile ("song.als");
    {
        juce::FileOutputStream file (als);
        juce::GZIPCompressorOutputStream gz (&file, 6, false, juce::GZIPCompressorOutputStream::windowBitsGZIP);
        gz << set;
    }
    CHECK (ImportedProject::isProject (als) && ImportedProject::programOf (als) == "Ableton Live");
    ImportedProject p;
    CHECK (ImportedProject::read (als, p));
    CHECK (isNear (p.bpm, 100) && p.beatsInBar == 3 && p.beatUnit == 8);        // 299 = 3 * 99 + 2
    CHECK (p.tracks.size() == 4);
    CHECK (p.skipped.size() == 1 && p.skipped[0].contains ("missing.wav"));
    const auto cutoff = std::find_if (p.tracks.begin(), p.tracks.end(), [] (auto& x) { return x.name == "Bass"; });
    CHECK (cutoff != p.tracks.end() && cutoff->plugins.size() == 2 && cutoff->plugins[0].moves.size() == 1);
    if (cutoff != p.tracks.end() && ! cutoff->plugins[0].moves.empty())
    {
        const auto& x = cutoff->plugins[0];
        CHECK (x.asksForKnobs() && x.moves[0].index == 7 && x.moves[0].name == "Cutoff" && isNear (automation::valueAt (x.moves[0].line, 6, 0), 0.25));
    }
    CHECK (p.tracks[0].isFolder && p.tracks[1].folder == 0 && p.tracks[1].colour == 0xff3636 && p.tracks[3].isBus);
    CHECK (p.tracks[3].receives.size() == 1 && p.tracks[3].receives[0].from == 1 && p.tracks[3].receives[0].pre);
    const auto& synth = p.tracks[2].plugins;
    CHECK (synth.size() == 2 && synth[0].format == "VST3" && synth[0].instrument && synth[0].readable && synth[0].component.getSize() == 3);
    CHECK (synth[0].uid == ImportedProject::Plugin::uidOf ("000000010000000200000003FFFFFFFC"));
    CHECK (synth[1].native && synth[1].name == "EQ Eight" && ! synth[1].on);

    const auto d = documentOf (p);
    CHECK (d.tracks().size() == 4 && (int) d.project().num ("sigNum") == 3 && (int) d.project().num ("sigDen") == 8);
    const auto clips = clipsOn (d, "Loop");
    CHECK (clips.size() == 4);          // the loop goes round one and a half times
    if (clips.size() == 4)
    {
        CHECK (isNear (clips[0]->num ("start"), 4) && isNear (edits::spanOf (d, *clips[0]).length(), 4 * 0.6) && isNear (clips[0]->num ("tempo"), 100) && isNear (clips[0]->num ("pitch"), -2));
        CHECK ((int) clips[0]->num ("stretch") == warp::complex);
        CHECK (isNear (clips[1]->num ("start"), 8) && isNear (clips[1]->num ("offset"), 0) && isNear (edits::spanOf (d, *clips[1]).length(), 2 * 0.6));
        CHECK (! clips[2]->flag ("warp") && isNear (clips[2]->num ("offset"), 0.25) && isNear (clips[2]->num ("length"), 1.2) && isNear (clips[2]->num ("gain"), -6.02, 0.01) && isNear (clips[2]->num ("fadeIn"), 0.1));
        // beat 2 is at second 1, beat 4 at 2.5
        const auto pins = warp::parse (clips[3]->str ("pins"));
        CHECK (pins.size() >= 3 && isNear (edits::spanOf (d, *clips[3]).length(), 4 * 0.6));
        CHECK (isNear (warp::sourceAt (pins, 2 * 60 / clips[3]->num ("tempo")), 1, 0.01) && isNear (warp::sourceAt (pins, 4 * 60 / clips[3]->num ("tempo")), 2.5, 0.01));
    }
    CHECK (d.childrenOfType (d.tracks()[1]->id, "point").size() == 3);
    {
        const automation::Target volume { d.tracks()[1]->id, "volume" };
        const auto all = automation::allLines (d);
        CHECK (all.count (volume) == 1 && all.at (volume) == automation::lineOf (d, volume));
    }
    CHECK (p.tracks[2].midi.size() == 1);
    const auto& notes = p.tracks[2].midi[0].notes;
    // from beat 1 of the loop: 3 (cut at 4), then from the beginning 0 and nothing at 3, where the clip ends
    CHECK (notes.size() == 2);
    if (notes.size() == 2)
        CHECK (isNear (notes[0].start, 2) && isNear (notes[0].length, 1) && isNear (notes[1].start, 3) && notes[1].pitch == 36 && notes[1].velocity == 90);
    CHECK (std::any_of (d.all().begin(), d.all().end(), [] (auto& e) { return e.second.type == "marker" && e.second.str ("name") == "Drop" && isNear (e.second.num ("start"), 16); }));

    als.replaceWithText ("no set");
    CHECK (! ImportedProject::read (als, p));
}

/** A project of FL Studio, event by event. */
struct FlEvents
{
    juce::MemoryOutputStream out;

    FlEvents& b (int id, int v)             { out.writeByte ((char) id); out.writeByte ((char) v); return *this; }
    FlEvents& w (int id, int v)             { out.writeByte ((char) id); out.writeShort ((short) v); return *this; }
    FlEvents& d (int id, int v)             { out.writeByte ((char) id); out.writeInt (v); return *this; }
    FlEvents& data (int id, const juce::MemoryBlock& m)
    {
        out.writeByte ((char) id);
        auto n = m.getSize();
        do
        {
            out.writeByte ((char) ((n & 0x7f) | (n > 127 ? 0x80 : 0)));
            n >>= 7;
        } while (n > 0);
        out << m;
        return *this;
    }
    FlEvents& text (int id, const String& s)
    {
        juce::MemoryOutputStream m;
        for (auto p = s.toUTF16(); ! p.isEmpty();)
            m.writeShort ((short) p.getAndAdvance());
        m.writeShort (0);
        return data (id, m.getMemoryBlock());
    }
    static juce::MemoryBlock ints (std::initializer_list<int> all)
    {
        juce::MemoryOutputStream m;
        for (auto v : all)
            m.writeInt (v);
        return m.getMemoryBlock();
    }
    /** beats, key, velocity */
    static void note (juce::MemoryOutputStream& m, int channel, double start, double length, int key, int velocity, int flags = 0)
    {
        m.writeInt (juce::roundToInt (start * 96));
        m.writeShort ((short) (0x4000 | flags));
        m.writeShort ((short) channel);
        m.writeInt (juce::roundToInt (length * 96));
        m.writeShort ((short) key);
        m.writeShort (0);
        for (auto v : { 120, 0, 64, 0, 64, velocity, 128, 128 })
            m.writeByte ((char) v);
    }
    /** "size" is the one of the version. */
    static void clip (juce::MemoryOutputStream& m, double start, double length, int lane, int number, float from, float to, int flags = 0x40, size_t size = 32)
    {
        const auto before = m.getDataSize();
        m.writeInt (juce::roundToInt (start * 96));
        m.writeShort (20480);
        m.writeShort ((short) number);
        m.writeInt (juce::roundToInt (length * 96));
        m.writeShort ((short) (499 - lane));
        m.writeShort (0);
        m.writeShort (0x78);
        m.writeShort ((short) flags);
        m.writeInt ((int) 0x80806440);
        if (number > 20480)
        {
            m.writeInt (from < 0 ? -1 : juce::roundToInt (from * 96));
            m.writeInt (to < 0 ? -1 : juce::roundToInt (to * 96));
        }
        else
        {
            m.writeFloat (from);
            m.writeFloat (to);
        }
        m.writeRepeatedByte (0, size - (m.getDataSize() - before));
    }
    static void part (juce::MemoryOutputStream& m, int id, const juce::MemoryBlock& content)
    {
        m.writeInt (id);
        m.writeInt64 ((juce::int64) content.getSize());
        m << content;
    }
    static juce::MemoryBlock vst3 (const String& name, const juce::MemoryBlock& component)
    {
        juce::MemoryOutputStream state, m;
        state.writeInt (1);
        part (state, 1, juce::MemoryBlock (64, true));
        part (state, 3, component);
        part (state, 4, juce::MemoryBlock (8, true));
        m.writeInt (12);
        // 01234567-89AB-CDEF-0011223344556677 the way Windows keeps it
        juce::MemoryBlock id;
        id.loadFromHexString ("67452301AB89EFCD0011223344556677");
        part (m, 52, id);
        part (m, 54, { name.toRawUTF8(), name.getNumBytesAsUTF8() });
        part (m, 53, state.getMemoryBlock());
        return m.getMemoryBlock();
    }
    static juce::MemoryBlock vst2 (const juce::MemoryBlock& own, const std::vector<float>& knobs)
    {
        juce::MemoryOutputStream state, m;
        state.writeInt (-9);
        state.writeInt (own.isEmpty() ? -507 : -499);
        state.writeByte (-1);
        for (auto v : { (int) own.getSize(), 0, 0 })
            state.writeInt (v);
        if (own.isEmpty())
        {
            state.writeInt ((int) knobs.size());
            state.writeInt (0);
            for (auto k : knobs)
                state.writeFloat (k);
        }
        state << own;
        m.writeInt (9);
        part (m, 51, ints ({ 0x41424344 }));
        part (m, 54, { "Old", 3 });
        part (m, 53, state.getMemoryBlock());
        return m.getMemoryBlock();
    }
    void mixer (juce::MemoryOutputStream& m, int base, int insert, int slot, int what, int value)
    {
        m.writeInt (0);
        m.writeByte ((char) what);
        m.writeByte (0x1f);
        m.writeShort ((short) ((base + insert) << 6 | slot));
        m.writeInt (value);
    }
    void save (const File& f)
    {
        juce::MemoryOutputStream m;
        m << "FLhd";
        m.writeInt (6);
        m.writeShort (0);
        m.writeShort (5);
        m.writeShort (96);
        m << "FLdt";
        m.writeInt ((int) out.getDataSize());
        m << out.getMemoryBlock();
        f.replaceWithData (m.getData(), m.getDataSize());
    }
};

static void testFlStudio()
{
    // for a look at a real one: what becomes of it
    if (const auto real = juce::SystemStats::getEnvironmentVariable ("TORCH_FL", {}); real.isNotEmpty())
    {
        ImportedProject p;
        CHECK (ImportedProject::read (File (real), p));
        std::cout << p.bpm << " bpm, " << p.beatsInBar << "/" << p.beatUnit << ", master " << p.masterDb << " dB\n";
        const auto chain = [] (auto& all)
        {
            for (auto& x : all)
                std::cout << "      " << x.format << " " << x.name << (x.on ? "" : " (off)") << " wet " << x.wet << ", uid " << x.uid << ", settings " << x.component.getSize() << "/" << x.old.block.getSize() << "/" << x.old.knobs.size() << "\n";
        };
        chain (p.masterPlugins);
        for (size_t n = 0; n < p.tracks.size(); ++n)
        {
            auto& t = p.tracks[n];
            std::cout << n << " " << t.name << (t.isBus ? " (bus)" : t.isMidi ? " (midi)" : "") << ": " << t.volumeDb << " dB, pan " << t.pan << (t.mute ? ", muted" : "") << ", to " << t.output << ", receives " << t.receives.size() << "\n";
            chain (t.plugins);
            for (auto& i : t.items)
                std::cout << "      at " << i.beat << " for " << i.length << " s from " << i.offset << " rate " << i.rate << " pitch " << i.pitch << " " << i.gainDb << " dB " << i.name << "\n";
            for (auto& m : t.midi)
                std::cout << "      at " << m.position << " for " << m.length << ": " << m.notes.size() << " notes, " << m.name << "\n";
            for (auto& [key, line] : t.automation)
                std::cout << "      " << key << " " << line.size() << " points\n";
        }
        for (auto& s : p.skipped)
            std::cout << "  - " << s << "\n";
        return;
    }

    TempFolder t;
    writeTone (t.f.getChildFile ("kick.wav"), 0.5f);
    writeTone (t.f.getChildFile ("loop.wav"), 0.5f);
    double seconds = 0;
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (t.f.getChildFile ("loop.wav")));
        seconds = (double) r->lengthInSamples / r->sampleRate;
    }

    for (const bool newest : { false, true })
    {
        FlEvents e;
        e.data (199, { newest ? "25.1.5.4976" : "20.5.0.1142", 12 }).d (156, 100000).b (17, 3).b (18, 4);
        {
            juce::MemoryOutputStream drums, line;
            FlEvents::note (drums, 0, 0, 0, 60, 127);
            FlEvents::note (drums, 0, 1, 0, 60, 100);
            FlEvents::note (drums, 0, 1.25, 0, 72, 127);
            FlEvents::note (drums, 3, 2, 0, 62, 90);
            FlEvents::note (line, 2, 0, 1, 48, 100);
            FlEvents::note (line, 2, 1, 4, 50, 80);
            FlEvents::note (line, 2, 1, 1, 55, 80, 8);
            FlEvents::note (line, 2, 6, 1, 52, 80);
            e.w (65, 1).data (224, drums.getMemoryBlock()).w (65, 2).data (224, line.getMemoryBlock()).w (65, 2).text (193, "Verse");
        }
        const auto target = [&] (int n) { newest ? e.w (104, n) : e.b (22, n); };
        const auto channel = [&] (int n, int kind, const String& name, int insert, int volume = 10000, int pan = 6400)
        {
            e.w (64, n).b (21, kind).text (201, "").text (203, name).b (0, 1);
            target (insert);
            e.data (219, FlEvents::ints ({ pan, volume, 0, 256, 0, 0 }));
        };
        const auto stretch = [&] (float units, int cents, int mode)
        {
            juce::MemoryOutputStream m;
            m.writeRepeatedByte (0, 96);
            newest ? m.writeFloat (units) : m.writeInt ((int) units);
            for (auto v : { cents, 0, mode })
                m.writeInt (v);
            m.writeRepeatedByte (0, 45);
            e.data (215, m.getMemoryBlock());
        };
        channel (0, 0, "Kick", 1, 12800);
        e.text (196, "%FLStudioFactoryData%\\Data\\Patches\\kick.wav");
        channel (1, 4, juce::CharPointer_UTF8 ("Петля"), 2);
        e.text (196, "C:\\Users\\someone\\loop.wav");
        stretch (768, 300, -1);                 // four beats
        e.w (64, 2).b (21, 2).text (201, "Fruity Wrapper").data (212, juce::MemoryBlock (52, true)).text (203, "Synth");
        target (3);
        e.data (213, FlEvents::vst3 ("Synth", { "\1\2\3", 3 })).data (219, FlEvents::ints ({ 6400, 10000, 0, 256, 0, 0 }));
        channel (3, 0, "Snare", 1);
        e.text (196, "D:\\gone.wav");
        channel (4, 5, "Loop volume", 0, 12800, 0);
        {
            juce::MemoryOutputStream m;
            m.writeRepeatedByte (0, 17);
            m.writeInt (2);
            for (auto [by, value] : { std::pair<double, double> { 0, 1 }, { 4, 0 } })
            {
                m.writeDouble (by);
                m.writeDouble (value);
                m.writeInt64 (0);
            }
            e.data (234, m.getMemoryBlock());
        }
        {
            const auto base = newest ? 448 : 128;
            juce::MemoryOutputStream m;
            // the fader of an insert, the second knob of the plugin in its second slot, and a knob of the synth, whose number ends like the one of a fader
            for (auto [what, target] : { std::pair<int, int> { 0x1fc0, (base + 2) << 6 }, { 0x8001, (base + 2) << 6 | 1 }, { 0x80c0, 2 } })
            {
                m.writeShort (0);
                m.writeShort (4);
                m.writeInt (0);
                m.writeShort ((short) what);
                m.writeShort ((short) target);
                m.writeInt64 (0);
            }
            e.data (227, m.getMemoryBlock());
        }
        e.w (99, 0).text (241, "Arrangement");
        {
            juce::MemoryOutputStream m;
            const size_t size = newest ? 80 : 32;
            FlEvents::clip (m, 0, 3, 5, 20480 + 1, -1, -1, 0x40, size);
            FlEvents::clip (m, 3, 6, 6, 20480 + 2, 1, 7, 0x40, size);
            FlEvents::clip (m, 0, 4, 0, 1, -1, -1, 0x40, size);
            FlEvents::clip (m, 2, 2, 0, 1, 250, 500, 0x40, size);
            FlEvents::clip (m, 8, 2, 0, 1, -1, -1, 0x2040, size);
            FlEvents::clip (m, 4, 4, 8, 4, 0, 4, 0x40, size);
            e.data (233, m.getMemoryBlock());
        }
        for (int lane = 1; lane <= 3; ++lane)
        {
            juce::MemoryBlock m (66, true);
            m[0] = (char) lane;
            m[12] = 1;
            e.data (238, m);
            if (lane == 1)
                e.text (239, "Loops");
        }
        e.w (100, 0).d (148, 96 * 9).text (205, "Drop");

        // the master with an old plugin, drums, loop, synth with a send, hall
        const auto insert = [&] (const String& name, std::initializer_list<int> to, const std::function<void()>& plugins = {}, int flags = 0x4c)
        {
            e.data (236, FlEvents::ints ({ 0, flags, 0 }));
            if (name.isNotEmpty())
                e.text (204, name);
            if (plugins)
                plugins();
            for (int slot = 0; slot < 10; ++slot)
                if (slot > 1)
                    e.w (98, slot);
            juce::MemoryBlock m (newest ? 6 : 127, true);
            for (auto n : to)
                m[n] = 1;
            e.data (235, m);
        };
        const auto plugin = [&] (const String& name, const juce::MemoryBlock& settings, int slot)
        {
            e.text (201, "Fruity Wrapper").data (212, juce::MemoryBlock (52, true)).text (203, name).data (213, settings).w (98, slot);
        };
        insert ({}, {}, [&] { plugin ("Old", FlEvents::vst2 ({ "own", 3 }, {}), 0); });
        insert ("Drums", { 0 });
        insert ("Loop", { 0 }, [&] { e.text (201, "Fruity Limiter").data (213, juce::MemoryBlock (8, true)).w (98, 0); plugin ("Knobs", FlEvents::vst2 ({}, { 0.25f, 0.75f }), 1); });
        insert ("Lead", { 0, 4, 1 });
        insert ("Hall", { 0 }, {}, 0x44);
        {
            juce::MemoryOutputStream m;
            const auto base = newest ? 448 : 128;
            e.mixer (m, 256, 0, 0, 0, 12800);
            for (int n = 0; n < 5; ++n)
                e.mixer (m, base, n, 0, 192, n == 2 ? 6400 : 12800);
            e.mixer (m, base, 2, 1, 0, 0);
            e.mixer (m, base, 2, 1, 1, 6400);
            e.mixer (m, base, 3, 0, 193, -3200);
            e.mixer (m, base, 3, 0, 64 + 4, 6400);
            e.mixer (m, base, 3, 0, 64 + 1, 0);
            e.data (225, m.getMemoryBlock());
        }

        const auto flp = t.f.getChildFile ("song.flp");
        e.save (flp);
        CHECK (ImportedProject::isProject (flp) && ImportedProject::programOf (flp) == "FL Studio");
        ImportedProject p;
        CHECK (ImportedProject::read (flp, p));
        CHECK (isNear (p.bpm, 100) && p.beatsInBar == 3 && p.markers.size() == 1 && p.markers[0].name == "Drop" && isNear (p.markers[0].beat, 9));
        CHECK (p.masterPlugins.size() == 1 && p.masterPlugins[0].format == "VST2" && p.masterPlugins[0].old.id == 0x41424344 && p.masterPlugins[0].old.block == juce::MemoryBlock ("own", 3));

        const auto named = [&] (const String& name) -> const ImportedProject::Track*
        {
            const auto i = std::find_if (p.tracks.begin(), p.tracks.end(), [&] (auto& x) { return x.name == name; });
            return i != p.tracks.end() ? &*i : nullptr;
        };
        const auto numberOf = [&] (const ImportedProject::Track* x) { return (int) (x - p.tracks.data()); };
        const auto *kick = named ("Kick"), *snare = named ("Snare"), *synth = named ("Synth"), *loop = named ("Loops"), *second = named ("Loops 2"), *drums = named ("Drums"), *hall = named ("Hall"), *both = named ("Loop");
        CHECK (kick && snare && synth && loop && second && drums && hall && both && p.tracks.size() == 8);
        if (! (kick && snare && synth && loop && second && drums && hall && both))
            return;

        // the notes of a sampler become clips, an octave higher is twice as fast, and the next one ends the last one
        CHECK (kick->items.size() == 3 && ! kick->isMidi && isNear (kick->items[0].gainDb, 0, 0.01) && isNear (kick->items[1].gainDb, -3.01, 0.05) && isNear (kick->items[2].rate, 2));
        CHECK (isNear (kick->items[1].beat, 1) && isNear (kick->items[1].length, 0.15) && kick->output == numberOf (drums) && drums->isBus && snare->output == numberOf (drums));
        CHECK (snare->isMidi && snare->midi.size() == 1 && snare->midi[0].notes.size() == 1 && snare->midi[0].notes[0].pitch == 74);

        CHECK (synth->isMidi && synth->midi.size() == 1 && synth->midi[0].name == "Verse" && isNear (synth->midi[0].position, 3) && isNear (synth->pan, -0.5));
        const auto& notes = synth->midi[0].notes;
        CHECK (notes.size() == 2 && notes[0].pitch == 62 && isNear (notes[0].start, 0) && isNear (notes[0].length, 4) && isNear (notes[1].start, 5) && isNear (notes[1].length, 1));
        CHECK (synth->plugins.size() == 1 && synth->plugins[0].instrument && synth->plugins[0].format == "VST3" && synth->plugins[0].readable && synth->plugins[0].component == juce::MemoryBlock ("\1\2\3", 3));
        CHECK (synth->plugins[0].uid == ImportedProject::Plugin::uidOf ("0123456789ABCDEF0011223344556677"));
        CHECK (synth->output == ImportedProject::toMaster && hall->receives.size() == 1 && hall->receives[0].from == numberOf (synth) && isNear (hall->receives[0].gainDb, -12.7, 0.05) && hall->mute);

        // four beats of 0.6 s for the whole file, and two clips at once on two tracks that share an insert
        CHECK (loop->items.size() == 2 && ! loop->items[0].muted && loop->items[1].muted && isNear (loop->items[1].beat, 8) && second->items.size() == 1 && loop->output == numberOf (both) && isNear (both->volumeDb, -12.7, 0.05));
        CHECK (loop->items[0].name == juce::CharPointer_UTF8 ("Петля") && isNear (loop->items[0].rate, seconds / 2.4, 1.0e-4) && loop->items[0].keepsPitch && isNear (loop->items[0].pitch, 3) && isNear (second->items[0].offset, 0.25));
        CHECK (both->plugins.size() == 2 && both->plugins[0].native && both->plugins[1].old.knobs == std::vector<float> ({ 0.25f, 0.75f }) && ! both->plugins[1].on && isNear (both->plugins[1].wet, 0.5));
        const auto& line = both->automation.at ("volume");
        CHECK (isNear (automation::decibelsOf (automation::valueAt (line, 4, 0)), 5.57, 0.1) && isNear (automation::decibelsOf (automation::valueAt (line, 6, 0)), -9.2, 0.3) && automation::valueAt (line, 8, 1) < 0.01);
        CHECK (both->plugins[0].moves.empty() && both->plugins[1].moves.size() == 1 && synth->plugins[0].moves.size() == 1);
        if (both->plugins[1].moves.size() == 1 && synth->plugins[0].moves.size() == 1)
        {
            auto knobs = both->plugins[1];
            const auto& move = knobs.moves[0];
            CHECK (move.index == 1 && synth->plugins[0].moves[0].index == 0xc0 && knobs.asksForKnobs() && synth->plugins[0].asksForKnobs());
            CHECK (isNear (automation::valueAt (move.line, 4, 0), 1) && isNear (automation::valueAt (move.line, 6, 0), 0.5) && isNear (automation::valueAt (move.line, 8, 1), 0));
            CHECK (knobs.knobFor (move).isEmpty());
            knobs.knobs = { { "7", "Drive" }, { "9", "Tone" } };
            CHECK (knobs.knobFor (move) == "9");
        }

        const auto all = p.skipped.joinIntoString ("\n");
        CHECK (all.contains ("gone.wav") && ! all.contains ("muted clip") && all.contains ("sidechain") && p.skipped.size() == 3);
        const auto d = documentOf (p);
        CHECK (d.tracks().size() == 8 && clipsOn (d, "Kick").size() == 3);
        CHECK (clipsOn (d, "Loops").size() == 2 && ! clipsOn (d, "Loops")[0]->flag ("muted") && clipsOn (d, "Loops")[1]->flag ("muted") && isNear (edits::spanOf (d, *clipsOn (d, "Loops")[0]).length(), 2.4, 0.01));

        // the way FL Studio exports it, and a zip that is something else
        const auto packed = t.f.getChildFile ("packed").getChildFile ("song.zip"), other = t.f.getChildFile ("other.zip");
        packed.getParentDirectory().createDirectory();
        for (auto& [zip, withProject] : { std::pair<File, bool> { packed, true }, { other, false } })
        {
            juce::ZipFile::Builder builder;
            for (auto* name : { "kick.wav", "loop.wav" })
                builder.addFile (t.f.getChildFile (name), 5, "../" + String (name));
            if (withProject)
                builder.addFile (flp, 5, "song.flp");
            zip.deleteFile();
            juce::FileOutputStream out (zip);
            builder.writeToStream (out, nullptr);
        }
        CHECK (ImportedProject::isProject (packed) && ! ImportedProject::isProject (other));
        ImportedProject q;
        CHECK (ImportedProject::read (packed, q) && q.tracks.size() == 8 && q.files().size() == 2 && q.numItems() == p.numItems());

        // whatever is broken must not take the program down
        juce::MemoryBlock whole;
        flp.loadFileAsData (whole);
        juce::Random random (4);
        for (int i = 0; i < 300; ++i)
        {
            auto broken = whole;
            for (int k = 0; k < 6; ++k)
                broken[22 + random.nextInt ((int) broken.getSize() - 22)] = (char) random.nextInt (256);
            if (i % 3 == 0)
                broken.setSize ((size_t) random.nextInt ((int) whole.getSize()));
            flp.replaceWithData (broken.getData(), broken.getSize());
            ImportedProject x;
            if (ImportedProject::read (flp, x))
                documentOf (x);
        }
    }
}

/** The binary JSON of Studio One. */
static juce::MemoryBlock ubjson (const juce::var& v)
{
    juce::MemoryOutputStream out;
    std::function<void (const juce::var&)> write = [&] (const juce::var& x)
    {
        const auto text = [&] (const String& s) { out.writeByte ('i'); out.writeByte ((char) s.length()); out << s; };
        if (auto* list = x.getArray())
        {
            out.writeByte ('[');
            for (auto& i : *list)
                write (i);
            out.writeByte (']');
        }
        else if (auto* o = x.getDynamicObject())
        {
            out.writeByte ('{');
            for (auto& i : o->getProperties())
            {
                text (i.name.toString());
                write (i.value);
            }
            out.writeByte ('}');
        }
        else if (x.isInt())     { out.writeByte ('i'); out.writeByte ((char) (int) x); }
        else if (x.isDouble())  { out.writeByte ('D'); out.writeDoubleBigEndian (x); }
        else                    { out.writeByte ('S'); text (x.toString()); }
    };
    write (v);
    return out.getMemoryBlock();
}

static void testStudioOne()
{
    TempFolder t;
    writeTone (t.f.getChildFile ("Media/tone.wav"), 0.1f);
    juce::ZipFile::Builder zip;
    const auto add = [&] (const String& name, const juce::MemoryBlock& m) { zip.addEntry (new juce::MemoryInputStream (m, true), 6, name, {}); };
    const auto addText = [&] (const String& name, const String& s) { add (name, { s.toRawUTF8(), s.getNumBytesAsUTF8() }); };
    const auto id = [] (int n) { return "{00000000-0000-0000-0000-00000000000" + String (n) + "}"; };

    addText ("Song/song.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Song><Attributes x:id=\"Root\"><Attributes x:id=\"timeContext\">"
        "<TempoMap x:id=\"tempoMap\"><TempoMapSegment start=\"0\" end=\"4\" tempo=\"0.5\"/><TempoMapSegment start=\"4\" end=\"100000000\" tempo=\"1\"/></TempoMap>"
        "<TimeSignatureMap x:id=\"timeSignatureMap\"><TimeSignatureMapSegment numerator=\"3\" denominator=\"4\"/></TimeSignatureMap></Attributes>"
        "<List x:id=\"Tracks\">"
        "<MarkerTrack trackID=\"{M}\"><MarkerEvent start=\"4\" name=\"Verse\" markerType=\"0\"/><MarkerEvent start=\"0\" name=\"Start\" markerType=\"1\"/></MarkerTrack>"
        "<FolderTrack trackID=\"{F}\" name=\"Band\"/>"
        "<MediaTrack trackID=\"{T}\" name=\"Tone\" mediaType=\"Audio\" parentFolder=\"{F}\" color=\"FF2A72FF\" tempoFollow=\"2\" materialMode=\"0\"><UID x:id=\"channelID\" uid=\"" + id (1) + "\"/>"
        "<List x:id=\"Events\"><AudioEvent start=\"1\" length=\"2\" offset=\"0.5\" clipID=\"{C}\" name=\"tone\" transpose=\"3\"><Attributes x:id=\"volumeCurve\" level=\"0.5\" fadeIn.length=\"0.25\"/></AudioEvent>"
        "<AudioEvent start=\"9\" length=\"1\" clipID=\"{C}\" name=\"quiet\" mute=\"1\"/></List>"
        "<List x:id=\"AutomationRegionList\"><AutomationRegion identity=\"param:///AudioMixer/" + id (1) + "/volume\"><Url x:id=\"points\" url=\"media:///Envelopes/v.env\"/></AutomationRegion>"
        "<AutomationRegion title=\"Size\" identity=\"param:///AudioMixer/" + id (2) + "/Inserts/{S}/vstp-2\"><Url x:id=\"points\" url=\"media:///Envelopes/v.env\"/></AutomationRegion>"
        "<AutomationRegion title=\"Gone\" identity=\"param:///Synths/{X}/vstp7\"><Url x:id=\"points\" url=\"media:///Envelopes/v.env\"/></AutomationRegion></List></MediaTrack>"
        "<MediaTrack trackID=\"{K}\" name=\"Keys\" mediaType=\"Music\"><UID x:id=\"channelID\" uid=\"" + id (5) + "\"/>"
        "<List x:id=\"Events\"><MusicPart start=\"2\" length=\"4\" offset=\"1\" clipID=\"{N}\" name=\"chords\"/></List></MediaTrack>"
        "</List></Attributes></Song>");
    addText ("Song/mediapool.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MediaPool><AudioClip mediaID=\"{C}\"><Url x:id=\"path\" url=\"file:///Q:/Old%20Songs/Song/Media/tone.wav\"/>"
        "<Attributes x:id=\"tempoMap\"><AudioTempoMapSegment tempo=\"0.5\"/></Attributes></AudioClip><MusicClip mediaID=\"{N}\"><Url x:id=\"dataPath\" url=\"media:///Performances/n.music\"/></MusicClip></MediaPool>");
    addText ("Devices/audiomixer.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<AudioMixer><Attributes x:id=\"channels\"><ChannelGroup name=\"AudioTrack\">"
        "<AudioTrackChannel label=\"Tone\" gain=\"0.5\"><UID x:id=\"uniqueID\" uid=\"" + id (1) + "\"/><Attributes x:id=\"Panner\" panX1=\"0.75\"/><Connection x:id=\"destination\" objectID=\"" + id (3) + "/Input\"/>"
        "<Attributes x:id=\"Sends\"><Attributes x:id=\"a\" name=\"Send 1\" level=\"0.5\" prefader=\"1\"><Connection x:id=\"destination\" objectID=\"" + id (2) + "/Input\"/></Attributes></Attributes></AudioTrackChannel></ChannelGroup>"
        "<ChannelGroup name=\"AudioEffect\"><AudioEffectChannel label=\"Hall\"><UID x:id=\"uniqueID\" uid=\"" + id (2) + "\"/>"
        "<Attributes x:id=\"Inserts\"><Attributes x:id=\"b\" name=\"FX01\"><Attributes x:id=\"ghostData\"><Attributes x:id=\"classInfo\" name=\"Verb\" subCategory=\"VST3\" classID=\"{00000001-0000-0002-0000-0003FFFFFFFC}\"/></Attributes>"
        "<Attributes x:id=\"deviceData\" name=\"Verb\"><UID x:id=\"uniqueID\" uid=\"{S}\"/></Attributes>"
        "<String x:id=\"presetPath\" text=\"Presets/Channels/Hall/1.vstpreset\"/></Attributes>"
        "<Attributes x:id=\"c\" name=\"FX02\" bypass=\"1\"><Attributes x:id=\"ghostData\"><Attributes x:id=\"classInfo\" name=\"Pro EQ\" subCategory=\"(Native)\"/></Attributes></Attributes></Attributes></AudioEffectChannel></ChannelGroup>"
        "<ChannelGroup name=\"AudioGroup\"><AudioGroupChannel label=\"Bus 1\"><UID x:id=\"uniqueID\" uid=\"" + id (3) + "\"/><Connection x:id=\"destination\" objectID=\"" + id (4) + "/Input\"/></AudioGroupChannel></ChannelGroup>"
        "<ChannelGroup name=\"AudioOutput\"><AudioOutputChannel label=\"Main\"><UID x:id=\"uniqueID\" uid=\"" + id (4) + "\"/></AudioOutputChannel></ChannelGroup></Attributes></AudioMixer>");
    addText ("Devices/musictrackdevice.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MusicTrackDevice><Attributes x:id=\"channels\"><ChannelGroup name=\"MusicTrack\"><MusicTrackChannel label=\"Keys\" transpose=\"12\"><UID x:id=\"uniqueID\" uid=\"" + id (5) + "\"/></MusicTrackChannel></ChannelGroup></Attributes></MusicTrackDevice>");
    add ("Performances/n.music", ubjson (juce::JSON::parse (R"({"events": [{"start": 0.5, "length": 1.0, "pitch": 40, "velocity": 0.5}, {"start": 1.5, "length": 9.0, "pitch": 60, "velocity": 1.0}]})")));
    add ("Envelopes/v.env", ubjson (juce::JSON::parse (R"({"events": [{"start": 0.0, "value": 0.31622776}, {"start": 4.0, "value": 0.1}]})")));
    {
        juce::MemoryOutputStream preset;        // a header of 48 bytes, both parts, the list
        preset << "VST3";
        preset.writeInt (1);
        preset << "000000010000000200000003FFFFFFFC";
        preset.writeInt64 (53);
        preset << "abcde" << "List";
        preset.writeInt (2);
        preset << "Comp"; preset.writeInt64 (48); preset.writeInt64 (3);
        preset << "Cont"; preset.writeInt64 (51); preset.writeInt64 (2);
        add ("Presets/Channels/Hall/1.vstpreset", preset.getMemoryBlock());
    }
    const auto song = t.f.getChildFile ("song.song");
    {
        juce::FileOutputStream out (song);
        CHECK (zip.writeToStream (out, nullptr));
    }

    ImportedProject p;
    CHECK (ImportedProject::read (song, p));
    CHECK (isNear (p.bpm, 120) && p.tempo.size() == 2 && p.beatsInBar == 3);
    CHECK (p.tracks.size() == 5);           // the folder, two tracks, the effect channel and the bus
    if (p.tracks.size() != 5)
        return;
    CHECK (p.skipped.size() == 1 && p.skipped[0].contains ("Gone"));
    CHECK (p.tracks[1].items.size() == 2 && ! p.tracks[1].items[0].muted && p.tracks[1].items[1].muted);
    CHECK (p.tracks[0].isFolder && p.tracks[1].folder == 0 && p.tracks[1].output == 4 && p.tracks[4].name == "Bus 1");
    CHECK (p.tracks[3].isBus && p.tracks[3].receives.size() == 1 && isNear (p.tracks[3].receives[0].gainDb, -6.02, 0.01) && p.tracks[3].receives[0].pre);
    CHECK (p.tracks[1].colour == 0xff722a && isNear (p.tracks[1].pan, -0.5) && isNear (p.tracks[1].volumeDb, -6.02, 0.01));
    const auto& fx = p.tracks[3].plugins;
    CHECK (fx.size() == 2 && fx[0].readable && fx[0].component.toString() == "abc" && fx[0].controller.toString() == "de" && fx[0].uid == ImportedProject::Plugin::uidOf ("000000010000000200000003FFFFFFFC"));
    CHECK (fx.size() == 2 && fx[1].native && ! fx[1].on);
    CHECK (fx.size() == 2 && fx[0].moves.size() == 1 && fx[0].moves[0].name == "Size" && fx[0].knobFor (fx[0].moves[0]) == "4294967294" && isNear (automation::valueAt (fx[0].moves[0].line, 4, 0), 0.1));
    CHECK (p.markers.size() == 1 && p.markers[0].name == "Verse");
    const auto& notes = p.tracks[2].midi[0].notes;
    CHECK (notes.size() == 1 && notes[0].pitch == 72 && notes[0].velocity == 127 && isNear (notes[0].start, 0.5) && isNear (notes[0].length, 3.5));
    const auto& line = p.tracks[1].automation["volume"];
    CHECK (line.size() == 2 && isNear (line[0].value, automation::faderOf (0), 0.001) && isNear (line[1].value, automation::faderOf (-10), 0.001));

    const auto d = documentOf (p);
    const auto clips = clipsOn (d, "Tone");
    CHECK (clips.size() == 2);
    if (clips.size() == 2)
    {
        CHECK (! clips[0]->flag ("muted") && clips[1]->flag ("muted"));
        CHECK (isNear (clips[0]->num ("start"), 1) && isNear (clips[0]->num ("tempo"), 120) && isNear (clips[0]->num ("offset"), 0.25) && isNear (clips[0]->num ("length"), 1));
        CHECK (isNear (clips[0]->num ("pitch"), 3) && isNear (clips[0]->num ("fadeIn"), 0.125) && isNear (clips[0]->num ("gain"), -6.02, 0.01));
    }
    song.replaceWithText ("no zip");
    CHECK (! ImportedProject::read (song, p));
}

/** Writes the blocks of a Pro Tools session. */
struct PtBlock
{
    juce::MemoryOutputStream out;
    explicit PtBlock (int type)                 { out.writeShort ((short) type); }
    PtBlock (const PtBlock& other)              { out.write (other.out.getData(), other.out.getDataSize()); }
    PtBlock& u8 (int v)                         { out.writeByte ((char) v); return *this; }
    PtBlock& u16 (int v)                        { out.writeShort ((short) v); return *this; }
    PtBlock& u32 (int v)                        { out.writeInt (v); return *this; }
    PtBlock& u64 (juce::int64 v)                { out.writeInt64 (v); return *this; }
    PtBlock& zeros (int n)                      { out.writeRepeatedByte (0, (size_t) n); return *this; }
    PtBlock& text (const String& s)             { out.writeInt ((int) s.getNumBytesAsUTF8()); out << s; return *this; }
    PtBlock& add (const PtBlock& b)             { put (out, b); return *this; }
    static void put (juce::MemoryOutputStream& to, const PtBlock& b)
    {
        to.writeByte ('Z');
        to.writeShort (1);
        to.writeInt ((int) b.out.getDataSize());
        to.write (b.out.getData(), b.out.getDataSize());
    }
};

static void testProTools()
{
    TempFolder t;
    for (auto* name : { "vox.L.wav", "vox.R.wav", "bass.wav" })
        writeTone (t.f.getChildFile ("Audio Files").getChildFile (name), String (name).contains (".R") ? 0.5f : 0.25f);
    constexpr juce::int64 zero = 1000000000000;

    juce::MemoryOutputStream body;
    const auto put = [&] (const PtBlock& b) { PtBlock::put (body, b); };
    put (PtBlock (0x1028).zeros (2).u32 (48000));

    PtBlock files (0x103a);
    files.zeros (9).text ("Audio Files").zeros (4);
    for (auto* name : { "vox.L.wav", "vox.R.wav", "bass.wav" })
        files.u8 (2).u32 (0).text (name).u32 (0x45564157);
    put (PtBlock (0x1004).add (files));

    // name, place in the file, length, number of the gain, number of the file
    const auto clip = [] (const String& name, int offset, int length, int gain, int file)
    {
        PtBlock head (0x2628);
        head.text (name).u8 (0).u8 (0x40).u8 (0x40).u8 (0).u8 (8).u32 (offset).u32 (length).zeros (8);
        head.u8 (0xfe).u8 (0xff).zeros (31).u32 (gain);
        return PtBlock (0x2629).add (head).u32 (file);
    };
    put (PtBlock (0x262a).u32 (4).add (clip ("vox.L", 4800, 48000, 0, 0)).add (clip ("vox.R", 4800, 48000, 0, 1)).add (clip ("bass-01", 0, 48000, -1, 2)).add (clip ("bass-02", 72000, 48000, -1, 2)));
    PtBlock gains (0x2637);
    gains.u32 (1).u8 (1).u8 (0x46).u8 (1).u8 (0).u8 (0x16).zeros (21);
    gains.out.writeFloat (-3.5f);
    put (gains);

    // 0: a crossfade of 4800 samples, half of it before. 1: fade out of 2400
    put (PtBlock (0x2630).u32 (2).add (PtBlock (0x262f).zeros (5).u8 (0x22).zeros (2).u16 (2400).u16 (4800).u8 (1)).add (PtBlock (0x262f).zeros (5).u8 (0x22).zeros (2).u16 (2400).u16 (0).u8 (2)));

    // a group of one second: the second half of the first bass clip and the first half of the other one
    {
        PtBlock head (0x2628);
        head.text ("bass.grp").u8 (0).u8 (0x50).u8 (0x40).u8 (0x44).u8 (8);
        head.u32 ((int) (juce::uint32) ((zero + 24000) & 0xffffffff)).u8 ((int) ((zero + 24000) >> 32)).u32 (48000).zeros (16);
        put (PtBlock (0x262c).u32 (1).add (PtBlock (0x262b).add (head).u8 (0).u32 (1).zeros (4)));
    }
    const auto event = [] (int index, juce::int64 at, bool group = false, bool muted = false, bool fade = false)
    {
        PtBlock e (0x104f);
        e.u8 (muted ? 1 : 0).u8 (0).u32 (index).u8 (0).u64 (at).u8 (3).u8 (0xfe).u8 (0xff).u8 (group ? 1 : 0).zeros (16);
        return PtBlock (0x1050).add (e).u8 (fade ? 1 : 0).u8 (1).u8 (1);
    };
    put (PtBlock (0x2424).u32 (2).add (PtBlock (0x2423).u32 (0).text ("another")).add (PtBlock (0x2423).u32 (1).text ("bass.grp")));
    put (PtBlock (0x2426).u32 (2).add (PtBlock (0x2425).u32 (1).u8 (0).u32 (0)).add (PtBlock (0x2425).u32 (1).u8 (0).u32 (1)));
    put (PtBlock (0x2428).add (PtBlock (0x1054).u32 (2).add (PtBlock (0x1052).text ("?").u32 (0)).add (PtBlock (0x1052).text ("?").u32 (2).add (event (2, zero)).add (event (3, zero + 48000)))));

    const auto at = [] (int samples) { return zero + (juce::int64) samples * 40; };
    put (PtBlock (0x1054).u32 (4)
             .add (PtBlock (0x1052).text ("Vox").u32 (1).add (event (0, at (96000))))
             .add (PtBlock (0x1052).text ("Vox").u32 (1).add (event (1, at (96000))))
             .add (PtBlock (0x1052).text ("Bass").u32 (6).add (event (2, at (0))).add (event (0, at (48000), false, false, true)).add (event (3, at (48000))).add (event (1, at (96000), false, false, true))
                       .add (event (0, at (144000), true)).add (event (2, at (480000), false, true)))
             .add (PtBlock (0x1052).text ("Bass.01").u32 (1).add (event (2, at (24000)))));
    put (PtBlock (0x1015).u32 (3).add (PtBlock (0x1014).text ("Vox").u8 (0).u32 (2).u16 (0).u16 (1)).add (PtBlock (0x1014).text ("Bass.01").u8 (0).u32 (1).u16 (3)).add (PtBlock (0x1014).text ("Bass").u8 (0).u32 (1).u16 (2)));

    // tracks: volume in tenths of a dB, pan in percent, path of the output, path of the input
    const auto strip = [] (int type, int volume, int left, int right, int to, int from, std::vector<int> lists, int sendTo = -1, int sendLevel = 0)
    {
        const auto slot = [] (int level, int l, int r, int path) { return PtBlock (0x260d).u8 (0).add (PtBlock (0x1029).u8 (1).u32 (level).zeros (8).u32 (l).zeros (24).u32 (r)).add (PtBlock (0x260e).u16 (path)); };
        PtBlock sound (0x261b);
        sound.u8 (0).u16 (from).add (slot (volume, left, right, to));
        if (sendTo >= 0)
            sound.add (slot (sendLevel, 0, 0, sendTo));
        PtBlock s (type);
        s.add (sound).u32 (0).u16 ((int) lists.size());
        for (auto l : lists)
            s.u16 (l).u16 (0);
        return s;
    };
    // a VCA at -6 dB that goes down to -12 dB within a second
    PtBlock vca (0x261f), level (0x260a), button (0x260a);
    level.u8 (1).u8 (0x46).u8 (1).u8 (0).u32 (32).u16 (0).u32 (3).u16 (2).zeros (6);
    button.u8 (1).u8 (0x46).u8 (1).u8 (0).u32 (20).u16 (0).u32 (1).u16 (2).zeros (12);
    for (auto [sample, tenths] : { std::pair<int, int> { 0, -60 }, { 48000, -120 }, { 96000, -120 } })
        level.u32 (sample).u16 (tenths);
    vca.add (PtBlock (0x2610).add (level).add (button));
    put (PtBlock (0x2624).u32 (4).add (strip (0x263b, 0, 0, 0, 0xffff, 0xffff, {})).add (strip (0x261c, -60, -100, 100, 1, 0xffff, { 0 }, 7, -100))
             .add (strip (0x261c, 0, -50, 0, 1, 0xffff, { 1, 2 })).add (strip (0x261e, 20, -100, 100, 1, 7, {})).add (strip (0x2621, 0, 0, 0, 1, 0xffff, {})).add (vca));
    PtBlock heads (0x2519);
    int number = 1;
    for (auto [name, format] : std::initializer_list<std::pair<const char*, int>> { { "All", 0 }, { "Vox", 1 }, { "Bass", 0 }, { "Echo", 1 }, { "Keys", 1 }, { "Band", 0 } })
        heads.add (PtBlock (0x251a).u16 (0).text (name).u8 (format).zeros (9).u64 (0x1122334455660000 + number++).zeros (28).u8 (1).u8 (1).zeros (3).u16 (0xfffe).zeros (4));
    put (heads);
    {
        PtBlock folders (0x210c);
        const auto id = [&] (int n) { folders.zeros (5).u32 (0x2a).u64 (0x1122334455660000 + n); };
        folders.u32 (1);
        id (1);
        folders.u32 (2);
        id (2);
        id (3);
        put (folders);
    }

    put (PtBlock (0x2030).u32 (1).add (PtBlock (0x2077).zeros (3).u8 (1).zeros (2).text ("Chorus").u64 (96000).u64 (0)));
    {
        PtBlock tempo (0x2028);
        tempo.out << "Tempo";
        tempo.u16 (2).u32 (4 + 3 * 61).u32 (3).u32 (0);
        // the last one counts dotted quarters
        for (auto [beat, bpm, unit] : { std::tuple<int, double, int> { 0, 90, 960000 }, { 16, 120, 960000 }, { 24, 60, 1440000 } })
        {
            tempo.out << "Const";
            tempo.u16 (1).u32 (46);
            tempo.out << "TMS";
            tempo.u16 (1).u32 (20).zeros (10).u64 (zero + (juce::int64) beat * 960000).u16 (0);
            tempo.out.writeDouble (bpm);
            tempo.u32 (unit).zeros (9);
        }
        put (tempo);
        PtBlock meter (0x2029);
        meter.out << "Meter";
        meter.u16 (2).u32 (0).u32 (2);
        for (auto [beat, bar, above] : { std::tuple<int, int, int> { 0, 1, 3 }, { 12, 5, 4 } })
            meter.u64 (zero + (juce::int64) beat * 960000).u32 (bar).u32 (above).u32 (4).zeros (16);
        put (meter);
    }

    // groups: all, one for editing, and the VCA of voice and bass. Mix groups know their VCA by its place
    {
        const auto group = [] (const String& name, int kind, int id, bool editOn, bool mixOn, std::vector<int> strips, int vca)
        {
            PtBlock g (0x202a);
            g.text (name).u8 (kind).u32 (id).u8 (editOn ? 1 : 0).u8 (mixOn ? 1 : 0).u32 ((int) strips.size());
            for (auto s : strips)
                g.u16 (s);
            return g.u16 (0xfffe).u32 (1).u32 (0).u16 (vca);
        };
        PtBlock groups (0x202b);
        groups.u32 (4);
        for (auto& g : { group ("<ALL>", 2, -1, false, false, { 0, 1, 2, 3, 4, 5 }, 0xffff), group ("Cut", 0, 1, true, false, { 1, 2 }, 0xffff),
                         group ("vBand", 1, 2, false, true, { 1, 2 }, 5), group ("Rest", 2, 3, false, false, { 2, 3, 4 }, 0xffff) })
            groups.add (g);
        put (groups);
    }

    // notes: a beat has 960000 parts
    {
        const auto part = [] (juce::MemoryOutputStream& o, juce::int64 v) { o.writeInt ((int) (juce::uint32) (v & 0xffffffff)); o.writeByte ((char) (v >> 32)); };
        PtBlock notes (0x2000);
        notes.zeros (3);
        notes.out << "MdNLB";
        notes.zeros (6).u32 (2);
        for (auto [from, pitch, length] : { std::tuple<double, int, double> { 0, 60, 1 }, { 1.5, 64, 0.5 } })
        {
            part (notes.out, zero + (juce::int64) (from * 960000));
            notes.zeros (3).u8 (pitch);
            part (notes.out, (juce::int64) (length * 960000));
            notes.zeros (3).u8 (99).zeros (17);
        }
        put (notes);
        PtBlock head (0x2628);
        head.text ("Keys-01").u8 (0).u8 (0).u8 (0x40).u8 (0).u8 (8).u32 (4 * 960000).zeros (8);
        put (PtBlock (0x2634).u32 (1).add (PtBlock (0x2633).add (head).u32 (0)));
        PtBlock event2 (0x104f);
        event2.u16 (0).u32 (0).u8 (0);
        part (event2.out, zero + 8 * 960000);
        event2.zeros (10);
        put (PtBlock (0x1058).u32 (1).add (PtBlock (0x1057).text ("Keys").u32 (1).add (PtBlock (0x1056).add (event2))));
    }

    // the header, and the veil over everything else
    juce::MemoryBlock data;
    data.setSize (0x14, true);
    data[0] = 3;
    data[0x12] = 5;
    data[0x13] = (char) ((3 * 11) & 0xff);
    data.append (body.getData(), body.getDataSize());
    for (size_t i = 0x14; i < data.getSize(); ++i)
        data[i] = (char) ((juce::uint8) data[i] ^ (juce::uint8) (((i >> 12) & 0xff) * (256 - 3)));
    const auto ptx = t.f.getChildFile ("session.ptx");
    ptx.replaceWithData (data.getData(), data.getSize());

    ImportedProject p;
    CHECK (ImportedProject::read (ptx, p));
    CHECK (isNear (p.bpm, 90) && p.tracks.size() == 5);
    if (p.tracks.size() != 5)
        return;
    CHECK (p.tracks[0].isFolder && p.tracks[1].folder == 0 && p.tracks[2].folder == 0 && p.tracks[3].isBus && p.tracks[4].isMidi);
    CHECK (isNear (p.tracks[1].volumeDb, -12) && isNear (p.tracks[2].volumeDb, -6) && isNear (p.tracks[1].pan, 0) && isNear (p.tracks[2].pan, -0.5));
    CHECK (p.tempo == std::vector<TempoMap::Point> ({ { 0, 90, true }, { 16, 120, true }, { 24, 90, true } }) && p.beatsInBar == 3);
    CHECK (p.groups.size() == 2 && p.groups[0].name == "Band" && p.groups[0].on && p.groups[0].mix && ! p.groups[0].edit && ! p.groups[1].on);
    CHECK (p.tracks[1].group == 0 && p.tracks[2].group == 0 && p.tracks[3].group == 1 && p.tracks[4].group == 1);
    const auto& faded = p.tracks[1].automation["volume"];
    CHECK (isNear (automation::decibelsOf (automation::valueAt (faded, 0, 0)), -12, 0.05) && isNear (automation::decibelsOf (automation::valueAt (faded, 1.5, 0)), -18, 0.05) && p.tracks[3].automation.empty());
    {
        const auto d = documentOf (p);
        const auto groups = std::count_if (d.all().begin(), d.all().end(), [] (auto& x) { return x.second.type == "group"; });
        CHECK (groups == 2 && isNear (d.tempo().secondsAt (17), 16 * 60.0 / 90 + 0.5, 0.001));
        for (auto* x : d.tracks())
            if (x->str ("name") == "Vox")
                CHECK (d.find (x->str ("group")) != nullptr && d.find (x->str ("group"))->str ("name") == "Band");
    }
    CHECK (p.tracks[3].receives.size() == 1 && p.tracks[3].receives[0].from == 1 && isNear (p.tracks[3].receives[0].gainDb, -10));
    CHECK (p.markers.size() == 1 && p.markers[0].name == "Chorus" && isNear (p.markers[0].position, 2));
    CHECK (p.skipped.size() == 1 && p.skipped[0].contains ("time signature"));

    // two mono files become one in stereo
    CHECK (p.tracks[1].items.size() == 1 && p.joined.size() == 1);
    if (p.tracks[1].items.size() == 1)
    {
        const auto& vox = p.tracks[1].items[0];
        CHECK (vox.name == "vox" && isNear (vox.position, 2) && isNear (vox.length, 1) && isNear (vox.offset, 0.1) && isNear (vox.gainDb, -3.5));
        CHECK (! vox.file.existsAsFile() && p.prepare (vox.file) && vox.file.existsAsFile());
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> r (wav.createReaderFor (new juce::FileInputStream (vox.file), true));
        CHECK (r != nullptr && r->numChannels == 2 && r->lengthInSamples == 48000 * 4);
        juce::AudioBuffer<float> b (2, 1);
        r->read (&b, 0, 1, 0, true, true);
        CHECK (isNear (b.getSample (0, 0), 0.25, 0.001) && isNear (b.getSample (1, 0), 0.5, 0.001));
        r = nullptr;
        vox.file.deleteFile();
    }

    std::vector<ImportedProject::Item> bass, other;
    for (auto& i : p.tracks[2].items)
        (i.playlist == 0 ? bass : other).push_back (i);
    CHECK (bass.size() == 5 && other.size() == 1);
    if (bass.size() == 5)
    {
        CHECK (bass[4].muted && isNear (bass[4].position, 10) && std::none_of (bass.begin(), bass.begin() + 4, [] (auto& i) { return i.muted; }));
        CHECK (isNear (bass[0].position, 0) && isNear (bass[0].length, 1.05) && isNear (bass[0].fadeOut, 0.1));
        CHECK (isNear (bass[1].position, 0.95) && isNear (bass[1].length, 1.05) && isNear (bass[1].offset, 1.45) && isNear (bass[1].fadeIn, 0.1) && isNear (bass[1].fadeOut, 0.05));
        CHECK (isNear (bass[2].position, 3) && isNear (bass[2].length, 0.5) && isNear (bass[2].offset, 0.5));
        CHECK (isNear (bass[3].position, 3.5) && isNear (bass[3].length, 0.5) && isNear (bass[3].offset, 1.5));
    }
    CHECK (p.tracks[4].midi.size() == 1);
    if (p.tracks[4].midi.size() == 1)
    {
        const auto& m = p.tracks[4].midi[0];
        CHECK (m.name == "Keys-01" && isNear (m.position, 8) && isNear (m.length, 4) && m.notes.size() == 2 && isNear (m.notes[1].start, 1.5) && m.notes[1].pitch == 64 && m.notes[1].velocity == 99);
    }

    // an older session, and rubbish
    data[0x12] = 1;
    ptx.replaceWithData (data.getData(), data.getSize());
    CHECK (! ImportedProject::read (ptx, p));
    data[0x12] = 5;
    juce::Random random (5);
    for (int n = 0; n < 200; ++n)
    {
        auto broken = data;
        for (int k = 0; k < 20; ++k)
            broken[0x14 + (size_t) random.nextInt ((int) data.getSize() - 0x14)] = (char) random.nextInt (256);
        if (n % 3 == 0)
            broken.setSize ((size_t) random.nextInt ({ 64, (int) data.getSize() }));
        ptx.replaceWithData (broken.getData(), broken.getSize());
        ImportedProject::read (ptx, p);         // whatever comes out, it comes back
    }
    CHECK (true);
}

static void testReaperPlugins()
{
    TempFolder t;
    juce::MemoryBlock component (1000), controller (77);
    juce::Random (1).fillBitsRandomly (component.getData(), component.getSize());
    juce::Random (2).fillBitsRandomly (controller.getData(), controller.getSize());
    const auto state = reaperState (component, controller), empty = reaperState (component, {});
    const auto vst = [] (const String& name, const String& id, const String& body) { return "<VST \"" + name + "\" x.vst3 0 \"\" 77{" + id + "} \"\"\n" + body + ">\n"; };
    const String q3 = "72C4DB717A4D459AB97E51745D84B39D", synth = "ABCDEF019182FAEB4D616E7548683265";

    const auto rpp = t.f.getChildFile ("song.rpp");
    rpp.replaceWithText ("<REAPER_PROJECT 0.1 \"7.0/win64\" 1700000000\n  TEMPO 60 4 4\n  MASTER_FX 1\n  <MASTERFXLIST\n    BYPASS 0 0 0\n" + vst ("VST3: Limiter (Me)", q3, state) + "  >\n"
        "  <TRACK {A}\n    NAME Vox\n    FX 1\n    <FXCHAIN\n      SHOW 0\n"
        "      BYPASS 0 0 0\n" + vst ("VST3: Pro-Q 3 (FabFilter) (2->6ch)", q3, state) + "      WET 0.4 0\n      FLOATPOS 0 0 0 0\n"
        "      <PARMENV 3:120 0 1 0.5 \"Gain / Side / Pro-Q 3\"\n        ACT 1 -1\n        PT 0 0 0\n        PT 2 0.5 0\n      >\n"
        "      <PARMENV 4:-1 -1 1 0 \"Type / Pro-Q 3\"\n        PT 0 0 1\n        PT 3 1 1\n      >\n"
        "      <PARMENV 5:9 0 1 0.5 \"Asleep / Pro-Q 3\"\n        ACT 0 -1\n        PT 0 0 0\n        PT 3 1 0\n      >\n"
        "      <PARMENV 90:wet 0 1 0.5 \"Wet / Pro-Q 3\"\n        PT 0 0 0\n        PT 3 1 0\n      >\n"
        "      BYPASS 1 0 0\n      <JS loser/MGA_JSLimiter \"\"\n        0 -0.1\n      >\n"
        "      BYPASS 0 0 0\n      <VST \"VST: ReaEQ (Cockos)\" reaeq.dll 0 \"\" 1919247729<5653547265657172656165710000>\n        AAAA\n      >\n"
        "      BYPASS 0 0 0\n      <CONTAINER Container \"both\"\n        BYPASS 1 0 0\n" + vst ("VST3: Second (Me)", q3, empty) + "        <PARMENV 1 0 1 0.5 \"Drive / Second\"\n          PT 0 0.5 0\n          PT 1 0.7 0\n        >\n      >\n"
        "      BYPASS 0 0 0\n" + vst ("VST3: Broken (Me)", q3, "AAAA\n") + "    >\n  >\n"
        "  <TRACK {B}\n    NAME Keys\n    <FXCHAIN\n      BYPASS 0 0 0\n" + vst ("VST3: Chorus (Me)", q3, state) + "      BYPASS 0 0 0\n" + vst ("VST3i: Piano (Me)", synth, state) + "    >\n  >\n"
        "  <TRACK {C}\n    NAME Off\n    FX 0\n    <FXCHAIN\n      BYPASS 0 0 0\n" + vst ("VST3: Chorus (Me)", q3, state) + "    >\n  >\n"
        "  <TRACK {D}\n    NAME Bus\n    ISBUS 1 1\n    <FXCHAIN\n      BYPASS 0 0 0\n" + vst ("VST3: Glue (Me (Us)) (4ch)", q3, state) + "    >\n  >\n>\n");

    ImportedProject p;
    CHECK (ImportedProject::read (rpp, p));
    CHECK (p.tracks.size() == 4 && p.masterPlugins.size() == 1);
    CHECK (p.tracks[3].plugins.size() == 1 && p.tracks[3].plugins[0].name == "Glue");
    auto& chain = p.tracks[0].plugins;
    CHECK (chain.size() == 5);
    CHECK (chain[0].name == "Pro-Q 3" && chain[0].format == "VST3" && chain[0].on && ! chain[0].instrument && isNear (chain[0].wet, 0.4));
    CHECK (chain[0].readable && chain[0].component == component && chain[0].controller == controller);
    CHECK (chain[1].format == "JS" && chain[1].name == "loser/MGA_JSLimiter" && ! chain[1].on);
    CHECK (chain[2].format == "VST2" && chain[2].name == "ReaEQ" && chain[2].on);
    CHECK (chain[3].name == "Second" && ! chain[3].on && chain[3].readable && chain[3].controller.isEmpty());
    CHECK (! chain[4].readable && chain[4].on);
    CHECK (p.tracks[1].plugins[1].instrument && ! p.tracks[2].plugins[0].on);
    CHECK (p.skipped.size() == 1 && p.skipped[0].contains ("Wet") && p.skipped[0].contains ("Vox"));
    CHECK (chain[0].moves.size() == 2 && ! chain[0].asksForKnobs() && chain[0].moves[0].id == "120" && chain[0].moves[0].index == 3 && chain[0].moves[0].name == "Gain / Side");
    // 60 bpm: seconds are beats
    CHECK (chain[0].moves[0].line.size() > 2 && isNear (automation::valueAt (chain[0].moves[0].line, 1, 0), 0.25) && isNear (automation::valueAt (chain[0].moves[0].line, 9, 0), 0.5));
    CHECK (isNear (automation::valueAt (chain[0].moves[1].line, 2.9, 0), 0.5) && isNear (automation::valueAt (chain[0].moves[1].line, 3.1, 0), 1) && chain[0].moves[1].id == "4294967295");
    CHECK (chain[3].moves.size() == 1 && chain[3].asksForKnobs());
    // the same number that JUCE gives this plugin
    juce::uint32 uid = 0;
    for (auto part : { 0x72C4DB71u, 0x7A4D459Au, 0xB97E5174u, 0x5D84B39Du })
        uid = uid * 31 + part;
    CHECK (chain[0].uid == (int) uid);

    const auto insertFor = [&] (const ImportedProject::Plugin& x)
    {
        if (x.format != "VST3")
            return ImportedProject::Insert { {}, {}, x.name + ": no" };
        return ImportedProject::Insert { PluginRef { x.uid, x.name, x.instrument }.toString(), x.readable ? String::repeatedString ("b", 64) + ".state" : String(), {} };
    };
    Document d;
    ImportedProject::Places places;
    juce::StringArray notes;
    d.apply (tx (p.tracksFor (d, places, insertFor, &notes)));
    CHECK (d.tracks().size() == 4 && d.insertsOf (Document::masterId).size() == 1);
    const auto vox = d.insertsOf (d.tracks()[0]->id);
    CHECK (vox.size() == 3);
    CHECK (effectName (vox[0]->str ("effect")) == "Pro-Q 3" && vox[0]->str ("state").isNotEmpty() && vox[0]->flag ("on"));
    CHECK (effectName (vox[1]->str ("effect")) == "Second" && ! vox[1]->flag ("on"));
    CHECK (effectName (vox[2]->str ("effect")) == "Broken" && vox[2]->str ("state").isEmpty());
    // only an instrument and no notes: still a MIDI track, with the instrument first
    CHECK (d.tracks()[1]->str ("kind") == "midi" && d.insertsOf (d.tracks()[1]->id).size() == 2);
    CHECK (effectName (d.insertsOf (d.tracks()[1]->id)[0]->str ("effect")) == "Piano");
    CHECK (d.tracks()[3]->str ("kind") == "folder" && d.insertsOf (d.tracks()[3]->id).size() == 1);
    CHECK (notes.size() == 4 && notes.joinIntoString ("|").contains ("40%") && notes.joinIntoString ("|").contains ("ReaEQ: no (Vox)") && notes.joinIntoString ("|").contains ("Second: automation of Drive"));
    const auto gain = automation::lineOf (d, { vox[0]->id, "120" });
    CHECK (gain.size() == 2 && isNear (automation::valueAt (gain, 1, 0), 0.25) && automation::lineOf (d, { vox[0]->id, "4294967295" }).size() == 3);
    {
        // where the project only knows the place and the name of a knob
        ImportedProject::Plugin x;
        x.format = "VST2";
        x.knobs = { { "7", "Drive" }, { "8", "Output Level" }, { "9", "Gain" }, { "10", "Gain" } };
        CHECK (x.knobFor ({ 0, {}, "Drive", {} }) == "7" && x.knobFor ({ 3, {}, "drive", {} }) == "7" && x.knobFor ({ 3, {}, "Gain", {} }) == "10");
        CHECK (x.knobFor ({ 0, {}, "Gain", {} }).isEmpty() && x.knobFor ({ 1, {}, "OutputLe", {} }) == "8" && x.knobFor ({ 1, {}, "Freq", {} }).isEmpty() && x.knobFor ({ 99, {}, "Freq", {} }).isEmpty());
    }

    // into a project that has tracks: its master stays as it is
    notes.clear();
    d.apply (tx (p.tracksFor (d, places, insertFor, &notes)));
    CHECK (d.insertsOf (Document::masterId).size() == 1 && notes.joinIntoString ("|").contains ("Limiter"));

    // both blocks arrive where JUCE looks for them
    const auto xml = juce::AudioProcessor::getXmlFromBinary (vst3State (component, controller).getData(), (int) vst3State (component, controller).getSize());
    juce::MemoryBlock back;
    CHECK (xml != nullptr && xml->hasTagName ("VST3PluginState") && back.fromBase64Encoding (xml->getChildByName ("IComponent")->getAllSubText()) && back == component);
}

static void testFolder()
{
    TempFolder t;
    const auto root = t.f.getChildFile ("My Song");
    const auto text = [&] (const char* name, const String& s) { const auto f = t.f.getChildFile (name); f.replaceWithText (s); return f; };
    String vox, vox2, state;
    {
        ProjectFolder p (root);
        vox = p.import (text ("Vocal.wav", "one"), ProjectFolder::Kind::audio);
        vox2 = p.import (text ("vocal.wav", "two"), ProjectFolder::Kind::audio);        // on Linux another file, but not everywhere
        state = p.import (text ("x.state", "three"), ProjectFolder::Kind::plugins, "Pro/Q: 3.state");
        CHECK (Document::isValidFileName (vox) && vox != vox2);
        CHECK (p.placeOf (vox) == "Audio/Vocal.wav" && p.placeOf (vox2) == "Audio/vocal 2.wav" && p.placeOf (state) == "Plugins/Pro Q 3.state");
        CHECK (p.fileFor (vox).loadFileAsString() == "one" && root.getChildFile ("Audio/Vocal.wav").existsAsFile() && root.getChildFile ("Renders").isDirectory());
        CHECK (p.import (text ("again.wav", "one"), ProjectFolder::Kind::audio) == vox && root.getChildFile ("Audio").getNumberOfChildFiles (File::findFiles) == 2);
        CHECK (! p.isHere (String::repeatedString ("a", 64) + ".wav") && p.placeOf (String::repeatedString ("a", 64) + ".wav").isEmpty());

        // what others want to call a file never leaves the folder
        int n = 0;
        for (auto* place : { "../../evil.wav", "/etc/passwd", "C:\\Windows\\x.wav", "Audio/../../x.wav", "Audio/CON.wav", "Data/files.txt", "Audio/  .wav", "", "Audio/a.exe", "Audio/\x01\t\n" })
        {
            const auto name = String::toHexString (++n).paddedLeft ('0', 64) + ".wav";
            const auto part = p.partFor (name);
            part.replaceWithText (String (n));
            CHECK (p.keep (name, part, place) && ! part.exists());
            const auto f = p.fileFor (name);
            CHECK (f.getParentDirectory() == root.getChildFile ("Audio") && f.getFileExtension() == ".wav" && f.loadFileAsString() == String (n));
            CHECK (f.getFileNameWithoutExtension().isNotEmpty() && ! f.getFileNameWithoutExtension().equalsIgnoreCase ("con") && ! f.getFileName().startsWithChar ('.'));
        }
        const auto part = p.partFor ("x");
        part.replaceWithText ("x");
        CHECK (! p.keep ("nonsense", part, "Audio/x.wav") && ! p.keep ("../x.wav", part, "Audio/x.wav"));
    }

    // the folder goes somewhere else, somebody tidies up in it, and everything is found
    const auto moved = t.f.getChildFile ("Elsewhere");
    CHECK (root.moveFileTo (moved));
    moved.getChildFile ("Audio/Lead").createDirectory();
    CHECK (moved.getChildFile ("Audio/Vocal.wav").moveFileTo (moved.getChildFile ("Audio/Lead/The best one.wav")));
    {
        ProjectFolder p (moved);
        CHECK (p.placeOf (vox) == "Audio/Lead/The best one.wav" && p.fileFor (vox).loadFileAsString() == "one");
        CHECK (p.isHere (vox2) && p.isHere (state));
    }
    moved.getChildFile ("Data").deleteRecursively();
    moved.getChildFile ("Cache").deleteRecursively();
    {
        ProjectFolder p (moved);
        CHECK (p.isHere (vox) && p.isHere (vox2) && p.isHere (state) && p.placeOf (vox) == "Audio/Lead/The best one.wav");
    }
    // a list from somebody else does not lead out of the folder
    moved.getChildFile ("Data/files.txt").replaceWithText (vox + "\t../../../etc/passwd\n" + vox2 + "\t/etc/passwd\n");
    {
        ProjectFolder p (moved);
        CHECK (p.fileFor (vox).isAChildOf (moved) && p.fileFor (vox2).isAChildOf (moved));
        moved.getChildFile ("Data/files.txt").deleteFile();
        p.open (moved);

        Document d;
        String track;
        d.apply (tx (edits::addTrack (d, "audio", "Vox", &track)));
        d.apply (tx ({ Change::add ("c", "audio", { { "parent", d.activePlaylist (track)->id }, { "file", vox } }) }));
        const auto to = t.f.getChildFile ("Copy");
        CHECK (p.saveCopy (d, to).wasOk());
        CHECK (to.getChildFile ("Copy.torch").existsAsFile() && to.getChildFile ("Audio/The best one.wav").loadFileAsString() == "one");
        CHECK (to.getChildFile ("Audio").getNumberOfChildFiles (File::findFiles) == 1 && ProjectFolder (to).isHere (vox));      // only what it uses
        CHECK (p.saveCopy (d, to).failed() && p.saveCopy (d, moved.getChildFile ("inside")).failed());

        // where files came from is remembered, except for what lies in the project itself
        const auto outside = t.f.getChildFile ("From here.wav");
        outside.replaceWithText ("one");
        p.addOrigins ({ { vox, outside }, { vox, p.fileFor (vox) }, { "nonsense", outside } });
        p.addOrigins ({ { vox, outside } });
        CHECK (p.origins().size() == 1 && p.origins().begin()->first == vox && p.origins().begin()->second == outside);
        CHECK (p.isInAProject (p.fileFor (vox)) && p.isInAProject (to.getChildFile ("Audio/The best one.wav")) && ! p.isInAProject (outside));
        const auto sounds = p.all (ProjectFolder::Kind::audio);
        CHECK (std::count (sounds.begin(), sounds.end(), vox) == 1 && std::count (sounds.begin(), sounds.end(), state) == 0);
        CHECK (sounds.size() == (size_t) moved.getChildFile ("Audio").findChildFiles (File::findFiles, true).size());

        // it can be opened, and the backups don't pile up
        Server s ({ to, "secret", 0, "127.0.0.1", "" });
        CHECK (s.start().wasOk() && s.fingerprint() == d.fingerprint() && s.file() == to.getChildFile ("Copy.torch"));
        s.stop();
        CHECK (to.getChildFile ("Backups").getNumberOfChildFiles (File::findFiles, "Copy *.torch") == 1);
        for (int i = 10; i < 40; ++i)
            to.getChildFile ("Backups/Copy 2020-01-01 10.00." + String (i) + ".torch").replaceWithText ("x");
        ProjectFolder::backUp (s.file());
        CHECK (to.getChildFile ("Backups").getNumberOfChildFiles (File::findFiles) == 20 && ! to.getChildFile ("Backups/Copy 2020-01-01 10.00.10.torch").exists());

        // another name for the folder: the project file is still found, and it is the same project
        const auto id = ProjectFolder::idOf (s.file());
        const auto renamed = t.f.getChildFile ("Renamed");
        CHECK (to.moveFileTo (renamed) && ProjectFolder::projectFileIn (renamed).getFileName() == "Copy.torch");
        CHECK (id.isNotEmpty() && ProjectFolder::idOf (ProjectFolder::projectFileIn (renamed)) == id);
    }
    // an older project is left alone
    const auto old = t.f.getChildFile ("Old");
    old.createDirectory();
    old.getChildFile ("project.json").replaceWithText ("{}");
    Server s ({ old, "secret", 0, "127.0.0.1", "" });
    CHECK (s.start().failed() && old.getNumberOfChildFiles (File::findFilesAndDirectories) == 1);

    // backups while people work, and a guest whose folder is chosen when the project is known
    const auto live = t.f.getChildFile ("Live");
    Server host ({ live, "secret", 0, "127.0.0.1", "key", {}, 0.01 });
    CHECK (host.start().wasOk());
    auto guestFolder = std::make_shared<ProjectFolder>();
    Client guest ({ "127.0.0.1", "secret", host.getPort() }, "Boris", guestFolder);
    guest.onProject = [&] { guestFolder->open (t.f.getChildFile ("Of " + guest.projectTitle())); };
    CHECK (pumpUntil ({ &guest }, [&] { return guest.getState() == Client::State::online; }));
    CHECK (guest.projectTitle() == "Live" && guest.projectId() == ProjectFolder::idOf (host.file()));
    const auto song = guest.addAudioFile (text ("Song.wav", "la la la"));
    CHECK (song.isNotEmpty() && t.f.getChildFile ("Of Live/Audio/Song.wav").existsAsFile());
    guest.perform (edits::addTrack (guest.document(), "audio", "Vox"));
    CHECK (pumpUntil ({ &guest }, [&] { return live.getChildFile ("Audio/Song.wav").existsAsFile() && live.getChildFile ("Backups").getNumberOfChildFiles (File::findFiles) >= 1; }));
}

static void testConnecting()
{
    // whoever changes their mind does not wait
    {
        const auto start = monotonicMs();
        CHECK (FrameSocket::connect ("10.255.255.1", 47800, 5000, [&] { return monotonicMs() - start > 200; }) == nullptr);
        CHECK (monotonicMs() - start < 1500);
    }
    // what has to be on time is measured, and forgotten again
    {
        Meter m;
        CHECK (m.room (Meter::up, true).used < 1 && m.room (Meter::up, true).talk);
        const auto start = monotonicMs();
        while (monotonicMs() - start < 1200)
        {
            m.add (Meter::up, 1930);                // 2000 with what is around it
            juce::Thread::sleep (20);
        }
        CHECK (m.room (Meter::up, true).used > 65000 && m.room (Meter::up, true).used < 130000);
        CHECK (m.room (Meter::down, true).used < 1);
        // files first: nobody talks there
        CHECK (! m.room (Meter::up, true, true).talk && m.room (Meter::up, true, true).hurry);
        // the line of this computer has shown that it can do much more: it is not the one that is full
        for (int i = 0; i < 3; ++i, juce::Thread::sleep (260))
            m.addFile (Meter::up, 20000000);
        CHECK (m.room (Meter::up, true).talk);
        const auto until = monotonicMs() + 4500;
        while (monotonicMs() < until)
        {
            m.room (Meter::up, true);
            juce::Thread::sleep (100);
        }
        CHECK (! m.room (Meter::up, true).talk && m.room (Meter::down, true).talk);
        const Room narrow { true, false, 5 }, wide { false, false, 900 }, hurried { false, true, 7 };
        CHECK (juce::approximatelyEqual (narrow.with (wide).used, 5.0) && narrow.with (hurried).hurry && ! narrow.with (hurried).talk);
    }
    // invites
    ServerAddress a { "192.168.0.5", "0123456789abcdef", 47800 }, b;
    a.more = { "100.64.1.2" };
    a.computer = "STUDIO-PC";
    const auto invite = inviteFor (a);
    const auto isA = [&] { return b.host == a.host && b.more == a.more && b.port == a.port && b.password == a.password && b.computer == a.computer; };
    for (auto& t : { invite, "  \"" + invite + "\"\r\n", "Here it is: " + invite + " see you", "<" + invite + ">", invite.substring (0, 30) + "\n" + invite.substring (30) })
    {
        b = {};
        CHECK (readInvite (t, b) == InviteProblem::none && isA());
    }
    int missed = 0;
    for (int n = 9; n < invite.length(); ++n)
        missed += readInvite (invite.substring (0, n), b) != InviteProblem::cutOff;
    CHECK (missed == 0);
    CHECK (readInvite (invite.substring (3), b) == InviteProblem::cutOff && readInvite (invite.substring (22), b) == InviteProblem::cutOff);
    CHECK (readInvite (invite.replace ("abcd", "abdc"), b) == InviteProblem::cutOff);
    CHECK (readInvite (" 100.64.0.5:47801/pass-word\n", b) == InviteProblem::none && b.host == "100.64.0.5" && b.port == 47801 && b.password == "pass-word");
    CHECK (readInvite ("Vlad: 100.64.0.5:47801/word", b) != InviteProblem::none || b.password == "word");
    for (auto* t : { "", "hello", "https://example.com/a", "100.64.0.5", "100.64.0.5:47800", "192.168.0.5/x" })
        CHECK (readInvite (t, b) == InviteProblem::notAnInvite);
    CHECK (readInvite ("100.64.0.5:47800/", b) == InviteProblem::cutOff);

    // the password for one who was let in
    const auto began = monotonicMs();
    const auto keys = Knock::makeKeys();
    std::cout << "keys took " << (int) (monotonicMs() - began) << " ms\n";
    const auto sealed = Knock::seal (a.password, keys.first);
    CHECK (sealed.isNotEmpty() && ! sealed.contains (a.password) && sealed != Knock::seal (a.password, keys.first));
    CHECK (Knock::unseal (sealed, keys.second) == a.password);
    CHECK (Knock::unseal (sealed, Knock::makeKeys().second) != a.password && Knock::unseal ("12ab", keys.second).isEmpty());
    for (auto* k : { "", "3,1", "3,0", "x" })
        CHECK (Knock::seal (a.password, k).isEmpty());

    // several addresses: nobody at the first, somebody else's Torch at the second
    TempFolder t;
    Server right ({ t.f.getChildFile ("Song"), "secret", 0, "127.0.0.1" });
    CHECK (right.start().wasOk());
   #if ! JUCE_MAC                                      // where only 127.0.0.1 is there by itself
    Server wrong ({ t.f.getChildFile ("Other"), "guess", right.getPort(), "127.0.0.2" });
    CHECK (wrong.start().wasOk());
    {
        ServerAddress many { "127.0.0.3", "secret", right.getPort() };
        many.more = { "127.0.0.2", "127.0.0.1" };
        Client c (many, "Boris", t.f.getChildFile ("Boris"));
        CHECK (pumpUntil ({ &c }, [&] { return c.getState() == Client::State::online; }));
        CHECK (many.hosts()[*many.good] == "127.0.0.1" && c.projectTitle() == "Song");
        const auto file = t.f.getChildFile ("a.txt");
        file.replaceWithText ("la la");
        const auto shared = c.addAudioFile (file);
        CHECK (pumpUntil ({ &c }, [&] { return right.folder()->root().getChildFile ("Audio/a.txt").existsAsFile(); }));
        juce::ignoreUnused (shared);
    }
    {
        ServerAddress none { "127.0.0.3", "secret", right.getPort() };
        none.more = { "127.0.0.2" };
        Client c (none, "Boris", t.f.getChildFile ("Boris2"));
        CHECK (pumpUntil ({ &c }, [&] { return c.getState() == Client::State::refused; }) && c.getRefusal() == "password");
    }
   #endif
    {
        Server gone ({ t.f.getChildFile ("Gone"), "secret", 0, "127.0.0.1" });
        CHECK (gone.start().wasOk());
        const auto port = gone.getPort();
        gone.stop();
        Client c ({ "127.0.0.1", "secret", port }, "Boris", t.f.getChildFile ("Boris3"));
        CHECK (pumpUntil ({ &c }, [&] { return c.getAttempts() >= 2; }) && c.getState() == Client::State::connecting);
    }

    // in the same network: seen by name, let in by the host
    Server host ({ t.f.getChildFile ("Tune"), "0123456789abcdef", 0, {}, {}, {}, 5, true });
    CHECK (host.start().wasOk());
    const auto port = 47900 + juce::Random::getSystemRandom().nextInt (500);
    auto answers = std::make_unique<NearbyHost> ("Tune", "Vlad", host.getPort(), port);
    NearbyList list (port);
    const auto until = [] (auto done)
    {
        for (int i = 0; i < 1000 && ! done(); ++i)
            juce::Thread::sleep (10);
        return done();
    };
    CHECK (until ([&] { return list.get().size() == 1; }));
    if (list.get().empty())
        return;
    const auto found = list.get()[0];
    CHECK (found.title == "Tune" && found.person == "Vlad" && found.computer == thisComputer() && found.port == host.getPort());

    const auto knock = [&] (std::optional<bool> answer, Knock::State expected)
    {
        auto k = std::make_unique<Knock> (found, "Boris");
        CHECK (until ([&] { return host.getVisitors().size() == 1; }));
        CHECK (host.getVisitors()[0].name == "Boris" && host.getVisitors()[0].computer == thisComputer() && k->getState() == Knock::State::asking);
        if (answer)
            host.answerVisitor (host.getVisitors()[0].id, *answer);
        else
            k.reset();              // goes away without waiting
        CHECK (until ([&] { return host.getVisitors().empty(); }));
        if (k != nullptr)
            CHECK (until ([&] { return k->getState() == expected; }));
        return k;
    };
    knock (false, Knock::State::declined);
    knock ({}, Knock::State::asking);
    const auto in = knock (true, Knock::State::letIn);
    CHECK (in->getAddress().password == "0123456789abcdef");
    Client guest (in->getAddress(), "Boris", t.f.getChildFile ("Boris4"));
    CHECK (pumpUntil ({ &guest }, [&] { return guest.getState() == Client::State::online; }) && guest.projectTitle() == "Tune");

    // nobody sits at a TorchServer
    auto other = found;
    other.port = right.getPort();
    other.host = "127.0.0.1";
    Knock noDoor (other, "Boris");
    CHECK (until ([&] { return noDoor.getState() == Knock::State::declined; }));
    other.version = 1;
    Knock old (other, "Boris");
    CHECK (until ([&] { return old.getState() == Knock::State::wrongVersion; }));

    answers.reset();
    CHECK (until ([&] { return list.get().empty(); }));
}

/** The way over the internet, with TorchLink on both sides but without the internet. */
static void testInternet()
{
    CHECK (LinkProgram::isId (String::repeatedString ("0a", 32)) && ! LinkProgram::isId ("192.168.0.5") && ! LinkProgram::isId (String::repeatedString ("0g", 32)));
    if (! LinkProgram::isHere())
    {
        std::cout << "no TorchLink beside this program, skipped\n";
        return;
    }
    const auto until = [] (auto done, int ms = 15000)
    {
        for (int i = 0; i < ms / 10 && ! done(); ++i)
            juce::Thread::sleep (10);
        return done();
    };
    TempFolder t;
   #if TORCH_LINK_INSIDE
    {
        // the copy inside Torch is the same program, and it is put right if somebody has damaged it
        const auto carry = [&] { LinkProgram::carry (TorchLinkData::TorchLink_zip, (size_t) TorchLinkData::TorchLink_zipSize, t.f.getChildFile ("settings")); };
        const auto beside = File::getSpecialLocation (File::currentExecutableFile).getSiblingFile (juce::SystemStats::getOperatingSystemType() & juce::SystemStats::Windows ? "TORCHLink.exe" : "TORCHLink");
        carry();
        const auto file = LinkProgram::fromInside();
        CHECK (file.isAChildOf (t.f) && (! beside.existsAsFile() || file.hasIdenticalContentTo (beside)));
        file.replaceWithText ("something else");
        carry();
        CHECK (LinkProgram::fromInside() == file && file.getSize() > 100000);
        file.deleteFile();
        CHECK (LinkProgram::fromInside().existsAsFile());
        juce::ChildProcess p;
        CHECK (p.start (juce::StringArray { file.getFullPathName(), "host", "--port", "1", "--key", t.f.getChildFile ("other").getFullPathName(), "--local" }, juce::ChildProcess::wantStdOut));
        char said[3] {};
        CHECK (p.readProcessOutput (said, 2) == 2 && String (said).containsOnly ("abcdefghijklmnopqrstuvwxyz"));
        p.kill();
        LinkProgram::carry (nullptr, 0, {});
        CHECK (LinkProgram::fromInside() == File());
    }
   #endif
    Server host ({ t.f.getChildFile ("Song"), "secret", 0, "127.0.0.1" });
    CHECK (host.start().wasOk());
    LinkProgram::hostOptions = { "--local" };
    const auto key = t.f.getChildFile ("key");
    auto link = std::make_unique<InternetHost> (host.getPort(), key);
    CHECK (until ([&] { return link->getId().isNotEmpty() && link->getSocket().isNotEmpty(); }));
    const auto id = link->getId();
    CHECK (LinkProgram::isId (id) && key.getSize() == 32 && link->isNetUp());
    const auto at = "127.0.0.1:" + link->getSocket().fromLastOccurrenceOf (":", false, false);
    LinkProgram::joinOptions = { "--local", "--at", at };

    // the id is the last of the addresses in an invite
    ServerAddress a { "127.0.0.1", "secret", host.getPort() }, b;
    a.more = { id };
    CHECK (a.usesInternet() && readInvite (inviteFor (a), b) == InviteProblem::none && b.more == a.more);
    const auto closed = [] { juce::StreamingSocket s; s.createListener (0, "127.0.0.1"); return s.getBoundPort(); }();
    ServerAddress away { "127.0.0.1", "secret", closed };
    away.more = { id };
    {
        Client c (away, "Boris", t.f.getChildFile ("Boris"));
        CHECK (pumpUntil ({ &c }, [&] { return c.getState() == Client::State::online; }, 20000) && c.projectTitle() == "Song");
        const auto tunnel = away.getTunnel();
        CHECK (tunnel != nullptr && tunnel->getWay() == InternetGuest::Way::direct && until ([&] { return link->getDirect() == 1; }));

        // files take the same way
        juce::MemoryBlock noise (3000000);
        juce::Random (5).fillBitsRandomly (noise.getData(), noise.getSize());
        const auto file = t.f.getChildFile ("a.wav");
        file.replaceWithData (noise.getData(), noise.getSize());
        c.addAudioFile (file);
        CHECK (pumpUntil ({ &c }, [&] { return host.folder()->root().getChildFile ("Audio/a.wav").getSize() == 3000000; }, 20000));

        // Torch there is closed and opened again: the same id, and the guest comes back by itself
        link.reset();
        CHECK (pumpUntil ({ &c }, [&] { return c.getState() == Client::State::offline; }, 25000));
        LinkProgram::hostOptions = { "--local" };
        link = std::make_unique<InternetHost> (host.getPort(), key);
        CHECK (until ([&] { return link->getId() == id; }));
    }
    CHECK (! inviteFor (away).contains ("--"));

    // the host is not there
    LinkProgram::joinOptions = { "--local", "--at", "127.0.0.1:9" };
    ServerAddress nobody { String::repeatedString ("1c", 31) + "77", "secret", 1 };
    InternetGuest lost (nobody.host);
    CHECK (! lost.waitUntilThrough (3000, [] { return false; }));
    LinkProgram::hostOptions = LinkProgram::joinOptions = {};
}

/** What several people see of each other, and who may do what. */
static void testTogether()
{
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");
    const std::vector<Client*> both { a.get(), b.get() };
    CHECK (pumpUntil (both, [&] { return a->getOthers().size() == 1 && b->getOthers().size() == 1; }));
    String one, two;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &one));
    a->perform (edits::addTrack (a->document(), "audio", "Bass", &two));
    a->perform ({ Change::add ("fx", "insert", { { "parent", one } }) });
    CHECK (pumpUntil (both, [&] { return b->document().find ("fx") != nullptr; }));

    // the place in the song follows whoever began to move it, until they rest
    const auto place = [] (int n) { return message ("p", { { "first", n } }); };
    const auto firstOf = [] (Client& c) { return (int) c.sharedPlace()["first"]; };
    a->sendPlace (place (10));
    CHECK (pumpUntil (both, [&] { return firstOf (*b) == 10; }));
    b->sendPlace (place (20));
    CHECK (pumpUntil (both, [&] { return firstOf (*b) == 10; }));
    CHECK (firstOf (*a) == 10);
    juce::Thread::sleep (800);
    b->sendPlace (place (30));
    CHECK (pumpUntil (both, [&] { return firstOf (*a) == 30; }));

    a->sendView (message ("v", { { "size", 2 } }));
    a->sendWindow ("fx", true);
    a->sendWindow ("nothing", true);
    CHECK (pumpUntil (both, [&] { return (int) b->sharedView()["size"] == 2 && b->openWindows().count ("fx") != 0; }));

    // of what comes faster than it can be sent, the newest arrives, and the order stays
    int last = 0, steps = 0, from = 0;
    bool ordered = true;
    b->onLive = [&] (int id, const String& key, const var& d) { if (key == "drag") { ordered = ordered && (int) d > last; last = d; from = id; ++steps; } };
    for (int i = 1; i <= 500; ++i)
        a->sendLive ("drag", i);
    CHECK (pumpUntil (both, [&] { return last == 500; }) && ordered && steps < 20 && from == a->myId());

    // whoever arms a track first has it
    String lost, by;
    b->onTrackLost = [&] (const String& t, const String& who) { lost = t; by = who; };
    a->sendArmed ({ one });
    CHECK (pumpUntil (both, [&] { return b->ownerOf (one) != nullptr; }) && b->ownerOf (one)->name == "Anna" && a->ownerOf (one) == nullptr);
    b->sendArmed ({ one, two });
    CHECK (pumpUntil (both, [&] { return lost == one && a->ownerOf (two) != nullptr; }) && by == "Anna" && a->ownerOf (one) == nullptr);
    a->sendPresence (4, one, {}, { one }, 2, true);
    CHECK (pumpUntil (both, [&] { return b->getOthers()[0].recording.contains (one); }) && b->getOthers()[0].since == 2 && b->getOthers()[0].alone);

    {
        // whoever has a transport of their own goes on at their speed in between, but not for long without a word
        auto& p = b->getOthers().front();
        const auto from = b->beatOf (p);
        CHECK (p.beat == 4 && p.speed == 0 && from == 4);
        a->sendPresence (4, one, {}, { one }, 2, true, {}, 1);
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->getOthers().front().speed == 1; }));
        pumpUntil ({}, [] { return false; }, 200);
        const auto& q = b->getOthers().front();
        CHECK (b->beatOf (q) > 4.2 && b->beatOf (q) < 7);
        pumpUntil ({}, [] { return false; }, 1500);
        CHECK (isNear (b->beatOf (q), 4 + b->document().tempo().bpmAt (0) / 60, 0.01));
        a->sendPresence (-1, one, {}, { one }, 2, false);
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->getOthers().front().beat < 0; }) && isNear (b->beatOf (b->getOthers().front()), b->sharedBeat(), 0.01));
        a->sendPresence (4, one, {}, { one }, 2, true);
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->getOthers().front().beat == 4; }));
    }
    // only the host can free it, and not in the middle of a take
    b->sendPresence (0, {}, {}, { two });
    CHECK (pumpUntil (both, [&] { return a->getOthers()[0].recording.contains (two); }));
    a->freeTrack (two);
    juce::Thread::sleep (100);
    CHECK (! pumpUntil (both, [&] { return a->ownerOf (two) == nullptr; }, 200));
    b->sendPresence (0, {}, {}, {});
    CHECK (pumpUntil (both, [&] { return a->getOthers()[0].recording.isEmpty(); }));
    b->freeTrack (one);
    a->freeTrack (two);
    CHECK (pumpUntil (both, [&] { return a->ownerOf (two) == nullptr && lost == two; }) && by.isEmpty() && b->ownerOf (one) != nullptr);

    // somebody who comes later sees all of it at once
    auto c = s.join ("Clara");
    const std::vector<Client*> all { a.get(), b.get(), c.get() };
    CHECK (pumpUntil (all, [&] { return c->ownerOf (one) != nullptr && c->getOthers()[0].recording.contains (one); }));
    CHECK (firstOf (*c) == 30 && (int) c->sharedView()["size"] == 2 && c->openWindows() == std::set<String> { "fx" });

    // what is played into a track goes only to those who want to hear it there
    {
        auto send = VoiceLink::sendInput (s.address(), "Anna", a->myId(), one);
        auto other = VoiceLink::sendInput (s.address(), "Anna", a->myId(), two);
        auto hear = VoiceLink::hearInput (s.address(), "Boris", a->myId(), one, b->myId());
        CHECK (pumpUntil (all, [&] { return send->isConnected() && other->isConnected() && hear->isConnected() && a->personCalled (b->myId())->listens.count (one) != 0; }));
        std::vector<float> loud (960, 0.5f), louder (960, -0.9f), out (960);
        float highest = 0, lowest = 0;
        for (int i = 0; i < 100; ++i)
        {
            for (size_t n = 0; n < 960; ++n)
                loud[n] = 0.3f * (float) std::sin ((i * 480 + (int) n / 2) * 0.05), louder[n] = loud[n] * 3;
            send->write (loud.data(), 480);
            other->write (louder.data(), 480);
            std::fill (out.begin(), out.end(), 0.0f);
            hear->mix (out.data(), 480);
            const auto r = juce::FloatVectorOperations::findMinAndMax (out.data(), 960);
            highest = juce::jmax (highest, r.getEnd());
            lowest = juce::jmin (lowest, r.getStart());
            juce::Thread::sleep (10);
        }
        CHECK (highest > 0.2f && highest < 0.45f && lowest < -0.2f);
        hear.reset();
        CHECK (pumpUntil (all, [&] { return a->personCalled (b->myId())->listens.empty(); }));
    }

    // an observer listens, watches and points
    b->sendArmed ({ two });
    CHECK (pumpUntil (all, [&] { return a->ownerOf (two) != nullptr; }));
    b->setObserver (c->myId(), true);           // not the host
    a->setObserver (b->myId(), true);
    CHECK (pumpUntil (all, [&] { return b->amObserver() && c->personCalled (b->myId())->observer; }) && ! c->amObserver() && a->ownerOf (two) == nullptr);
    const auto before = s.server->fingerprint();
    b->perform ({ Change::set (one, { { "name", "Changed" } }) });
    b->setTransport (true, 8);
    b->sendPlace (place (99));
    b->sendWindow ("fx", false);
    bool pointed = false, dragged = false;
    a->onLive = [&] (int, const String& key, const var&) { (key == "mouse" ? pointed : dragged) = true; };
    b->sendLive ("drag", 1);
    b->sendLive ("mouse", 1);
    CHECK (pumpUntil (all, [&] { return pointed && b->getNumUnsent() == 0; }) && ! dragged);
    CHECK (s.server->fingerprint() == before && b->document().fingerprint() == before && ! a->transport().playing && firstOf (*a) == 30 && a->openWindows().count ("fx") != 0);
    // and stays one after coming back, until the host says otherwise
    b = s.join ("Boris");
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->amObserver() && a->getOthers().size() == 2; }));
    a->setObserver (b->myId(), false);
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return ! b->amObserver(); }));
    b->setTransport (true, 8);
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->transport().playing; }));

    // a message to somebody, and the joke: ten seconds as an observer, after the recording, for the host too
    b->say ("Anna listen", {}, {}, 0, "Anna");
    b->say ("Listen Anna", {}, {}, 0, "Anna");
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->chat().size() > 1 && a->chat().back().text == "Listen Anna"; }));
    CHECK (a->chat()[a->chat().size() - 2].to == "Anna" && a->chat().back().to.isEmpty());
    b->hush (a->myId());                        // a records at the moment
    CHECK (! pumpUntil ({ a.get(), b.get() }, [&] { return a->isHushed(); }, 600));
    a->sendPresence (0, {}, {}, {});
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->isHushed() && a->amObserver() && b->personCalled (a->myId())->observer; }) && ! b->amObserver());
    a->perform ({ Change::set (one, { { "name", "Changed" } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->getNumUnsent() == 0; }) && b->document().find (one)->str ("name") != "Changed");
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return ! a->amObserver() && ! b->personCalled (a->myId())->observer; }, 13000));

    // a track is free again when its owner has gone
    a->sendArmed ({ one, two });
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->ownerOf (two) != nullptr; }));
    a.reset();
    CHECK (pumpUntil ({ b.get() }, [&] { return b->ownerOf (one) == nullptr; }));
}

static void testFiles()
{
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");

    juce::MemoryBlock noise (20 * 1024 * 1024 + 17);
    juce::Random (5).fillBitsRandomly (noise.getData(), noise.getSize());
    const auto source = s.folder.f.getChildFile ("take.wav");
    source.replaceWithData (noise.getData(), noise.getSize());

    const auto file = a->addAudioFile (source);
    CHECK (Document::isValidFileName (file));
    String track, arrived;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &track));
    b->onFile = [&] (const String& n) { arrived = n; };
    a->perform ({ Change::add ("c", "audio", { { "parent", a->document().activePlaylist (track)->id }, { "file", file } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return arrived == file; }, 20000));

    juce::MemoryBlock received;
    b->files().fileFor (file).loadFileAsData (received);
    CHECK (received == noise);
    CHECK (s.server->folder()->folder ("Cache").getNumberOfChildFiles (File::findFiles | File::findFilesAndDirectories, "*.part") == 0);
    // everybody sees the name it had. Boris can be done with it before the server is
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return s.server->folder()->isHere (file); }));
    CHECK (s.server->folder()->placeOf (file) == "Audio/take.wav" && b->folder().placeOf (file) == "Audio/take.wav");

    // somebody who joins later, with half of the file from an interrupted download
    const auto folder = s.folder.f.getChildFile ("Clara");
    ProjectFolder (folder).partFor (file).replaceWithData (noise.getData(), noise.getSize() / 2);
    auto c = s.join ("Clara");
    CHECK (pumpUntil ({ c.get() }, [&] { return c->files().isHere (file); }, 20000));

    // damaged leftovers are noticed and fetched again
    const auto damaged = s.folder.f.getChildFile ("Dan");
    juce::MemoryBlock zeros (noise.getSize() / 2, true);
    ProjectFolder (damaged).partFor (file).replaceWithData (zeros.getData(), zeros.getSize());
    auto d = s.join ("Dan");
    CHECK (pumpUntil ({ d.get() }, [&] { return d->files().isHere (file); }, 30000));

    CHECK (a->addAudioFile (s.folder.f.getChildFile ("missing.wav")).isEmpty());
}

/** Tracks that are ready to record from these inputs. */
static std::map<String, EngineBridge::TrackInput> armed (const std::map<String, String>& inputs)
{
    std::map<String, EngineBridge::TrackInput> all;
    for (auto& [track, id] : inputs)
        all[track] = { id, 0, true, false, false };
    return all;
}

/** A remote track between two sound cards with different rates and block sizes: how it sounds there, and how late,
    in datagrams, with some of them lost, and where none get through. */
static void testSound()
{
    Session s;
    auto anna = s.join ("Anna");
    auto boris = s.join ("Boris");
    struct Case { double rateA, rateB; bool best; int lose; bool blocked; };
    for (auto [rateA, rateB, best, lose, blocked] : { Case { 48000, 48000, false, 0, false }, Case { 44100, 96000, false, 5, false }, Case { 48000, 44100, false, 0, true }, Case { 96000, 44100, true, 0, false } })
    {
        VoiceLink::losePercent = lose;
        AirClient::blocked = blocked;
        InputShare a (s.address(), "Anna"), b (s.address(), "Boris");
        a.send (anna->myId(), { { "mix", { {}, best } } });
        b.hear (boris->myId(), { { "mix", { anna->myId(), best } } });
        CHECK (pumpUntil ({ anna.get(), boris.get() }, [&] { return a.isConnected ("mix") && b.isConnected ("mix"); }));

        // left 440 Hz, right 1000 Hz, for four seconds of real time. Each second it begins with a click, which tells how late it is
        constexpr int blockA = 128, blockB = 200;
        juce::AudioBuffer<float> in (2, blockA), out (2, blockB);
        std::vector<float> left, right;
        std::vector<double> clicksIn, clicksOut;
        juce::int64 played = 0, heard = 0;
        const auto start = monotonicMs();
        constexpr double seconds = 6;
        while (monotonicMs() - start < seconds * 1000)
        {
            const auto t = (monotonicMs() - start) / 1000;
            for (; (double) (played + blockA) / rateA < t;)
            {
                for (int i = 0; i < blockA; ++i, ++played)
                {
                    const auto at = (double) played / rateA;
                    const bool click = at < 3 && std::fmod (at, 0.5) < 0.002;
                    if (click && (clicksIn.empty() || at - clicksIn.back() > 0.1))
                        clicksIn.push_back (at);
                    for (int c = 0; c < 2; ++c)
                        in.setSample (c, i, at < 3 ? (click ? 0.8f : 0.0f) : 0.4f * (float) std::sin (juce::MathConstants<double>::twoPi * (c == 0 ? 440 : 1000) * at));
                }
                a.stream ("mix", in, blockA, rateA, 0);
            }
            for (; (double) (heard + blockB) / rateB < t; heard += blockB)
            {
                out.clear();
                b.fill ("mix", out, 0, blockB, rateB);
                for (int i = 0; i < blockB; ++i)
                {
                    const auto at = (double) (heard + i) / rateB;
                    if (at < 3.4 && std::abs (out.getSample (0, i)) > 0.3f && (clicksOut.empty() || at - clicksOut.back() > 0.3))
                        clicksOut.push_back (at);
                }
                left.insert (left.end(), out.getReadPointer (0), out.getReadPointer (0) + blockB);
                right.insert (right.end(), out.getReadPointer (1), out.getReadPointer (1) + blockB);
            }
            juce::Thread::sleep (1);
        }
        double late = 0;
        int count = 0;
        for (auto o : clicksOut)
            for (auto i : clicksIn)
                if (i >= 1 && o > i && o - i < 0.5)
                {
                    late += (o - i) * 1000;
                    ++count;
                    break;
                }
        late = count > 0 ? late / count : -1;

        // how much of the last second is the wanted tone. Piece by piece, as the speed changes a little to keep the buffer short
        const auto tone = [&] (const std::vector<float>& x, double hz)
        {
            const auto n = (size_t) (rateB / 20);
            double sum = 0, rest = 0;
            constexpr double mostBent = VoiceLink::live.bend + 0.0005;
            for (int part = 0; part < 20; ++part)
            {
                const auto from = x.size() - n * (size_t) (part + 1);
                double all = 0, amplitude = 0;
                for (size_t i = 0; i < n; ++i)
                    all += x[from + i] * x[from + i];
                // the tone at the speed at which it was just played, or the changed pitch would count as noise
                for (int bend = -6; bend <= 6; ++bend)
                {
                    double re = 0, im = 0;
                    for (size_t i = 0; i < n; ++i)
                    {
                        const auto w = juce::MathConstants<double>::twoPi * hz * (1 + mostBent * bend / 6) * (double) i / rateB;
                        re += x[from + i] * std::cos (w);
                        im += x[from + i] * std::sin (w);
                    }
                    amplitude = juce::jmax (amplitude, 2 * std::sqrt (re * re + im * im) / (double) n);
                }
                sum += amplitude / 20;
                rest += juce::jmax (0.0, all / (double) n - amplitude * amplitude / 2) / 20;
            }
            return std::pair (sum, std::sqrt (rest));
        };
        const auto l = tone (left, 440), r = tone (right, 1000);
        std::cout << (best ? "quality" : "live") << (blocked ? ", datagrams blocked" : "") << ", lost " << lose << "%: " << rateA << " to " << rateB << ": " << late << " ms late, says " << b.getDelay ("mix")
                  << ", direct " << b.isDirect ("mix") << ", tones " << l.first << " " << r.first << ", rest " << l.second << " " << r.second << std::endl;
        CHECK (count > 0 && late < (best ? 420 : blocked ? 120 : 45));
        CHECK (std::abs (late - b.getDelay ("mix")) < (best ? 80 : 25));
        CHECK (b.isDirect ("mix") == (! best && ! blocked));
        CHECK (std::abs (l.first - 0.4) < 0.04 && std::abs (r.first - 0.4) < 0.04);
        CHECK (l.second < (lose > 0 ? 0.08 : 0.03) && r.second < (lose > 0 ? 0.08 : 0.03));
        a.stop();
        b.stop();
        CHECK (pumpUntil ({ anna.get(), boris.get() }, [&] { return anna->personCalled (boris->myId()) != nullptr && anna->personCalled (boris->myId())->listens.empty(); }));
    }
    VoiceLink::losePercent = 0;
    AirClient::blocked = false;
}

/** GIFs in the chat: every picture of one, with what the pictures leave behind. */
static void testPictures()
{
    // three pictures of 14 x 10, interlaced and see-through. The second one gives back what was there before, the others vanish
    const char* const file = "R0lGODlhDgAKAIEAAAAAAP8AAAAA/wAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQJCAAAACwAAAAADgAKAAAIMgABCBxIcKCAAAgRFgQgQACAhAoJOhQIMYDBiRQhCsQ4sCLDhQ8TNgQpkeRFkxtRDgwIACH5BA0AAAAALAAAAAAOAAoAgQAAAP8AAAAA"
                             "/wAAAAgxAAEIHEiwoMAACBEWFDAwoUKBAhg2dAggokGHASReRGjR4MGMDz129FhRI0mTJAEEBAAh+QQJDAAAACwDAAEACwAGAIEAAAD/AAAAAP8AAAAIIQABCBQYoODAgwAKBhAoAKFCAQ0dQkSYEIAAgwgbKhwYEAA7";
    const char* const pictures[] {
        ".............b|rrrrr......bb.|rrrrr.....b...|rrrrr...bb....|rrrrr..b......|rrrrr.b.......|rrrrbb........|...b..........|.bb...........|b.............|",
        "..............|...rrrrr.....b|...rrrrr...bb.|...rrrrr.bb...|...rrrrrb.....|...rrrbb......|...rrbrr......|...bb.........|.bb...........|b.............|",
        "..............|........rrr...|........rrr..b|........rrrbb.|........rbb...|......r.brr...|......b.rrr...|..............|..............|..............|" };
    juce::MemoryOutputStream bytes;
    juce::Base64::convertFromBase64 (bytes, file);
    const auto whole = bytes.getMemoryBlock();
    Gif gif { juce::MemoryBlock (whole) };
    CHECK (gif.isValid() && gif.moves());
    CHECK (gif.picture().getWidth() == 14 && gif.picture().getHeight() == 10);
    const int delays[] { 80, 100, 120 };        // the second one wants none, which means the usual one
    for (int round = 0; round < 2; ++round)
        for (int i = 0; i < 3; ++i)
        {
            juce::String seen;
            for (int y = 0; y < 10; ++y)
            {
                for (int x = 0; x < 14; ++x)
                {
                    const auto c = gif.picture().getPixelAt (x, y);
                    seen << (c.getAlpha() == 0 ? "." : c == juce::Colours::red ? "r" : c == juce::Colours::blue ? "b" : "?");
                }
                seen << "|";
            }
            CHECK (seen == pictures[i]);
            CHECK (gif.delay() == delays[i]);
            gif.next();
        }

    // cut off anywhere it may look wrong, but nothing worse
    for (size_t size = 0; size < whole.getSize(); ++size)
    {
        Gif part { juce::MemoryBlock (whole.getData(), size) };
        for (int i = 0; i < 4; ++i)
            part.next();
    }
    for (int seed = 0; seed < 400; ++seed)
    {
        juce::Random random (seed);
        juce::MemoryBlock broken (whole);
        for (int i = 0; i < 4; ++i)
            broken[(size_t) (13 + random.nextInt ((int) whole.getSize() - 13))] = (char) random.nextInt (256);
        Gif part (std::move (broken));
        for (int i = 0; i < 6; ++i)
            part.next();
    }
}

/** The voice for the chat: noise goes, words stay, and it gets louder without clipping. */
static void testCleaner()
{
    juce::Random random (4);
    const auto level = [&] (VoiceCleaner& c, bool noise, double seconds)
    {
        std::vector<float> x (480);
        double sum = 0;
        float top = 0;
        int counted = 0;
        for (int b = 0; b < (int) (seconds * 100); ++b)
        {
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = noise ? 0.1f * (random.nextFloat() * 2 - 1) : 0.4f * (float) std::sin ((b * 480 + (int) i) * 0.03);
            c.process (x.data(), 480);
            if (b > (noise ? 400 : 100))         // it has to get to know the noise first
                for (auto v : x)
                {
                    sum += v * v;
                    top = juce::jmax (top, std::abs (v));
                    ++counted;
                }
        }
        return std::pair ((float) std::sqrt (sum / counted), top);
    };
    VoiceCleaner off, on;
    off.removesNoise = false;
    const auto before = level (off, true, 8).first, after = level (on, true, 8).first;
    std::cout << "noise " << before << " becomes " << after << std::endl;
    CHECK (before > 0.04f && before < 0.07f && after < before * 0.2f);
    off.gain = 4;
    const auto loud = level (off, false, 2);
    std::cout << "4 times 0.4: " << loud.second << std::endl;
    CHECK (loud.second > 0.7f && loud.second <= 1.0f);
    off.gain = 0.5f;
    CHECK (isNear (level (off, false, 2).second, 0.2, 0.01));
}

static void testVoice()
{
    Session s;
    VoiceLink a (s.address(), "Anna"), b (s.address(), "Boris");
    CHECK (pumpUntil ({}, [&] { return a.isConnected() && b.isConnected(); }));

    // Anna sends a 440 Hz tone in real time, Boris listens
    constexpr int block = 480;
    float in[block], out[block];
    double phase = 0, energy = 0, own = 0, inPhase = 0, quadrature = 0;
    int heard = 0;
    const auto start = monotonicMs();

    for (int i = 0; i < 250; ++i)
    {
        for (auto& x : in)
        {
            x = 0.5f * (float) std::sin (phase);
            phase += juce::MathConstants<double>::twoPi * 440 / VoiceLink::sampleRate;
        }
        a.write (in, block);

        juce::zeromem (out, sizeof (out));
        b.mix (out, block);
        if (i > 80)
            for (auto x : out)
            {
                const auto w = juce::MathConstants<double>::twoPi * 440 * heard++ / VoiceLink::sampleRate;
                energy += x * x;
                inPhase += x * std::cos (w);
                quadrature += x * std::sin (w);
            }

        juce::zeromem (out, sizeof (out));
        a.mix (out, block);
        for (auto x : out)
            own += x * x;

        while (monotonicMs() < start + (i + 1) * 10)
            juce::Thread::sleep (1);
    }

    const auto rms = std::sqrt (energy / heard);
    const auto tone = 2 * std::sqrt (inPhase * inPhase + quadrature * quadrature) / heard;
    std::cout << "voice: rms " << rms << ", 440 Hz amplitude " << tone << std::endl;
    CHECK (rms > 0.25 && rms < 0.45);
    CHECK (tone > 0.35);
    CHECK (own == 0);       // nobody hears themselves

    a.setMuted (true);
    juce::Thread::sleep (300);
    for (int i = 0; i < 100; ++i)
        b.mix (out, block);
    juce::zeromem (out, sizeof (out));
    for (int i = 0; i < 20; ++i)
        a.write (in, block);
    juce::Thread::sleep (200);
    b.mix (out, block);
    CHECK (juce::FloatVectorOperations::findMaximum (out, block) == 0.0f);
}

//==============================================================================
static juce::AudioBuffer<float> readWav (const File& f)
{
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> r (wav.createReaderFor (f.createInputStream().release(), true));
    juce::AudioBuffer<float> b;
    if (r != nullptr)
    {
        b.setSize ((int) r->numChannels, (int) r->lengthInSamples);
        r->read (&b, 0, b.getNumSamples(), 0, true, true);
    }
    return b;
}

static void writeTone (const File& f, double rate, double seconds)
{
    juce::AudioBuffer<float> tone (2, (int) (rate * seconds));
    for (int i = 0; i < tone.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c)
            tone.setSample (c, i, 0.4f * (float) std::sin (i * (0.03 + 0.05 * c)));
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), rate, 2, 24, {}, 0));
    w->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
}

/** A line that lets so much through, and what waits in front of it. Gives back how the files did and how long a voice had to wait. */
struct FullLine
{
    enum class Kind
    {
        even,
        stalls,         ///< everything stops for a moment again and again, as in a wireless network with bad reception
        late,           ///< each piece takes a different time
        changing        ///< what it can do goes up and down all the time, as in a mobile network
    };
    double given = 0, longestWait = 0, sumOfWaits = 0;
    int asked = 0;

    /** What everybody else sends all the time is in "room". All in bytes in a second and ms. */
    FullLine (double capacity, double base, const Room& room, double seconds, double after = 8, double laterCapacity = 0, Kind kind = Kind::even)
    {
        Pace pace;
        pace.begin (0);
        juce::int64 end = 0;
        std::deque<std::pair<double, juce::int64>> answers;
        juce::Random random (7);
        const auto usual = capacity;
        double queueFreeAt = 0, lastAnswer = 0, nextStall = 500, nextChange = 0;
        for (double now = 0; now < seconds * 1000; now += 0.5)
        {
            if (laterCapacity > 0 && now >= after * 500)
                capacity = laterCapacity;           // half way until it counts
            if (kind == Kind::changing && now >= nextChange)
            {
                capacity = usual * (0.4 + 1.2 * random.nextDouble());
                nextChange = now + 500 + 2500 * random.nextDouble();
            }
            if (kind == Kind::stalls && now >= nextStall)
            {
                queueFreeAt = juce::jmax (queueFreeAt, now) + 60 + 340 * random.nextDouble() * random.nextDouble();
                nextStall = now + 300 + 1500 * random.nextDouble();
            }
            queueFreeAt = juce::jmax (queueFreeAt, now) + room.used * 0.0005 / capacity * 1000;
            while (pace.maySend (now, room))
            {
                const auto n = (juce::int64) pace.piece();
                end += n;
                pace.sent (now, end);
                queueFreeAt = juce::jmax (queueFreeAt, now) + (double) n / capacity * 1000;
                lastAnswer = juce::jmax (lastAnswer, queueFreeAt + base + (kind == Kind::late ? 120 * random.nextDouble() : 0.0));
                answers.push_back ({ lastAnswer, end });
            }
            for (; ! answers.empty() && answers.front().first <= now; answers.pop_front())
            {
                pace.arrived (now, answers.front().second, room);
                if (now > after * 1000)
                    given = (double) answers.front().second;
                else
                    start = (double) answers.front().second;
            }
            if (now > after * 1000)
            {
                const auto wait = juce::jmax (0.0, queueFreeAt - now);
                longestWait = juce::jmax (longestWait, wait);
                sumOfWaits += wait;
                ++asked;
            }
        }
        given = (given - start) / (seconds - after);
    }
    double wait() const     { return sumOfWaits / juce::jmax (1, asked); }

private:
    double start = 0;
};

/** Passes everything on to a server, and can behave like a bad connection. */
class BadLine : private juce::Thread
{
public:
    explicit BadLine (int serverPort) : juce::Thread ("Bad line"), to (serverPort)     { listener.createListener (0, "127.0.0.1"); startThread(); }
    ~BadLine() override
    {
        signalThreadShouldExit();
        listener.close();
        stopThread (3000);
        cut();
        for (auto& t : threads)
            t.join();
    }
    int port() const        { return listener.getBoundPort(); }
    void cut()
    {
        const std::lock_guard<std::mutex> l (lock);
        for (auto& p : pairs)
            for (auto* s : { p->first.get(), p->second.get() })
                s->close();
    }
    std::atomic<bool> frozen { false };

private:
    using Two = std::pair<std::unique_ptr<juce::StreamingSocket>, std::unique_ptr<juce::StreamingSocket>>;
    const int to;
    juce::StreamingSocket listener;
    std::mutex lock;
    std::vector<std::shared_ptr<Two>> pairs;
    std::vector<std::thread> threads;

    void run() override
    {
        while (! threadShouldExit())
        {
            if (listener.waitUntilReady (true, 100) != 1)
                continue;
            auto p = std::make_shared<Two> (std::unique_ptr<juce::StreamingSocket> (listener.waitForNextConnection()), std::make_unique<juce::StreamingSocket>());
            if (p->first == nullptr || ! p->second->connect ("127.0.0.1", to, 1000))
                continue;
            const std::lock_guard<std::mutex> l (lock);
            pairs.push_back (p);
            for (bool there : { true, false })
                threads.emplace_back ([this, p, there]
                {
                    auto &in = there ? *p->first : *p->second, &out = there ? *p->second : *p->first;
                    char b[8192];
                    while (in.isConnected() && out.isConnected() && ! threadShouldExit())
                    {
                        if (frozen || in.waitUntilReady (true, 50) != 1)
                        {
                            juce::Thread::sleep (5);
                            continue;
                        }
                        const int n = in.read (b, sizeof (b), false);
                        if (n <= 0)
                            break;
                        for (int done = 0; done < n && ! threadShouldExit();)
                        {
                            const auto w = out.write (b + done, n - done);
                            if (w > 0)                      done += w;
                            else if (! out.isConnected())   break;
                            else                            juce::Thread::sleep (2);
                        }
                    }
                    in.close();
                    out.close();
                });
        }
    }
};

/** Files that go from one guest to the next, that give way to voices, and that nobody needs any more. And people with a bad connection. */
static void testPassing()
{
    const Room nobody, voice { true, false, 8000 }, voices { true, false, 100000 }, hurry { false, true, 4000 };
    // ---- the line is used, but nothing has to wait for long
    for (const auto capacity : { 60.0e3, 250.0e3, 1.25e6, 12.5e6 })
        for (const auto base : { 8.0, 40.0, 150.0 })
        {
            const FullLine quiet (capacity, base, nobody, 40), talk (capacity, base, voice, 60);
            CHECK (quiet.given > capacity * 0.7 && quiet.wait() < 240);
            CHECK (talk.wait() < 100 && talk.given > (capacity - voice.used) * 0.7 && talk.given <= capacity - voice.used);
            if (capacity > voices.used * 2)
            {
                const FullLine many (capacity, base, voices, 60);
                CHECK (many.wait() < 100 && many.given > (capacity - voices.used) * 0.6 && many.given <= capacity - voices.used);
            }
            if (capacity > 1.0e6)
            {
                // the line gets worse, or better, and the files go along
                const FullLine worse (capacity, base, voice, 60, 30, capacity / 4), better (capacity / 4, base, voice, 110, 80, capacity);
                CHECK (worse.wait() < 100 && worse.given > capacity / 4 * 0.5 && better.given > capacity * 0.5 && better.wait() < 100);
                std::cout << "    changes: " << worse.given / capacity * 400 << "%, " << better.given / capacity * 100 << "%\n";
            }
            std::cout << "    " << capacity / 1000 << " KB/s, " << base << " ms: " << quiet.given / capacity * 100 << "%, waits " << quiet.wait() << " | talking "
                      << talk.given / capacity * 100 << "%, waits " << talk.wait() << ", at most " << talk.longestWait << "\n";
        }
    // ---- a bad one: files go on, also while people talk, and in a hurry they take nearly all of it
    for (const auto capacity : { 60.0e3, 125.0e3, 750.0e3, 3.75e6 })
        for (const auto kind : { FullLine::Kind::stalls, FullLine::Kind::late, FullLine::Kind::changing })
        {
            const FullLine talk (capacity, 60, voice, 120, 20, 0, kind), first (capacity, 60, hurry, 120, 20, 0, kind);
            CHECK (talk.given > capacity * 0.4 && talk.wait() < 150);
            CHECK (first.given > capacity * (kind == FullLine::Kind::changing || capacity < 100.0e3 ? 0.65 : 0.8) && first.given >= talk.given * 0.95 && first.wait() < 1500);
            std::cout << "    bad line " << (int) kind << ", " << capacity / 1000 << " KB/s: talking " << talk.given / capacity * 100 << "%, waits " << talk.wait() << " | files first " << first.given / capacity * 100 << "%, waits " << first.wait() << "\n";
        }

    Session s;
    const auto noiseOf = [&] (const char* name, int megabytes, int seed)
    {
        juce::MemoryBlock noise ((size_t) megabytes * 1024 * 1024 + 17);
        juce::Random (seed).fillBitsRandomly (noise.getData(), noise.getSize());
        const auto f = s.folder.f.getChildFile (name);
        f.replaceWithData (noise.getData(), noise.getSize());
        return f;
    };
    const juce::ScopeGuard fastAgain { [] { PeerShare::slowness = 0; } };
    auto a = s.join ("Anna"), b = s.join ("Boris"), c = s.join ("Clara"), d = s.join ("Dan");
    std::vector<Client*> all { a.get(), b.get(), c.get(), d.get() };
    const auto shared = [&] { return std::all_of (all.begin() + 1, all.end(), [] (auto* x) { return x->sharing() != nullptr; }); };       // the host needs none
    const auto given = [&] { juce::int64 n = 0; for (auto* x : all) if (x->sharing() != nullptr) n += x->sharing()->getGiven(); return n; };
    const auto pumpFor = [&] (int ms) { const auto until = monotonicMs() + ms; pumpUntil (all, [&] { return monotonicMs() > until; }, ms + 1000); };
    CHECK (pumpUntil (all, shared));
    pumpFor (300);

    String track;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &track));
    const auto lane = a->document().activePlaylist (track)->id;
    const auto put = [&] (const char* id, const String& file) { a->perform ({ Change::add (id, "audio", { { "parent", lane }, { "file", file }, { "length", 1 } }) }); };
    const auto everywhere = [&] (const String& file) { return std::all_of (all.begin(), all.end(), [&] (auto* x) { return x->files().isHere (file); }); };

    // ---- the server gives it to one of three, that one to the next
    const auto one = noiseOf ("one.wav", 20, 1);
    const auto file = a->addAudioFile (one);
    put ("one", file);
    CHECK (pumpUntil (all, [&] { return everywhere (file); }, 30000));
    CHECK (given() >= one.getSize() * 2 - 4096);
    for (auto* x : all)
        CHECK (x->files().fileFor (file).hasIdenticalContentTo (one));

    // ---- somebody in the middle is slow: the rest comes from the server
    {
        PeerShare::slowness = 150000;
        const auto before = given();
        const auto slow = a->addAudioFile (noiseOf ("two.wav", 20, 2));
        put ("two", slow);
        CHECK (pumpUntil (all, [&] { return everywhere (slow); }, 40000));
        CHECK (given() - before < 6000000);
        PeerShare::slowness = 0;
    }

    // ---- what was deleted does not go on, and does after undo
    {
        const auto big = a->addAudioFile (noiseOf ("three.wav", 400, 3));
        put ("three", big);
        CHECK (pumpUntil (all, [&] { return a->files().uploading().count (big) != 0; }));
        // all of them can be asked how it goes, also about what has not begun yet
        using State = FileSync::Transfer::State;
        const auto stateOf = [&] (Client& x) -> FileSync::Transfer { for (auto& t : x.files().getTransfers()) if (t.name == big) return t; return {}; };
        const auto whole = (juce::int64) 400 * 1024 * 1024 + 17;
        CHECK (pumpUntil (all, [&] { const auto t = stateOf (*a); return t.up && t.state == State::active && t.size == whole && t.at > 0; }));
        CHECK (pumpUntil (all, [&] { return stateOf (*c).size == whole && ! stateOf (*c).up; }));
        const auto p = a->files().getProgress();
        CHECK (p.uploads == 1 && p.upAll == whole && p.upLeft < whole);
        a->perform ({ Change::del ("three") });
        CHECK (a->files().uploading().empty());
        CHECK (stateOf (*a).state == State::paused && stateOf (*a).at > 0 && a->files().getProgress().upLeft == 0);
        pumpFor (1500);
        CHECK (! s.server->folder()->isHere (big) && b->files().downloading().empty() && c->files().downloading().empty() && ! b->files().isHere (big));
        a->undo();
        CHECK (pumpUntil (all, [&] { return everywhere (big); }, 90000));
        CHECK (pumpUntil (all, [&] { return stateOf (*c).state == State::done && c->files().getProgress().downloads == 0; }));
    }

    // ---- the same over the internet, where the guests have to find each other
    if (LinkProgram::isHere())
    {
        PeerShare::faraway = true;
        LinkProgram::hostOptions = { "--local" };
        const juce::ScopeGuard back { [] { PeerShare::faraway = false; LinkProgram::hostOptions.clear(); LinkProgram::joinOptions.clear(); } };
        Session away;
        auto host = away.join ("Anna");
        const auto guest = [&] (const char* name)
        {
            auto where = away.address();
            where.more.add (String::repeatedString ("0", 64));      // an invite with an id
            return std::make_unique<Client> (where, name, away.folder.f.getChildFile (name));
        };
        auto f = guest ("Fred"), g = guest ("Gina");
        const std::vector<Client*> three { host.get(), f.get(), g.get() };
        CHECK (pumpUntil (three, [&] { return f->sharing() != nullptr && g->sharing() != nullptr && f->sharing()->getInternetSocket().isNotEmpty() && g->sharing()->getInternetSocket().isNotEmpty(); }));
        // without a meeting point it has to be told where the other one is: let it be Fred who gives
        LinkProgram::joinOptions = { "--local", "--at", "127.0.0.1:" + f->sharing()->getInternetSocket().fromLastOccurrenceOf (":", false, false) };
        String vox;
        host->perform (edits::addTrack (host->document(), "audio", "Vox", &vox));
        // who asks first comes first, so it may take some files until it is Fred
        const auto lane2 = host->document().activePlaylist (vox)->id;
        for (int i = 0; i < 8 && f->sharing()->getGiven() == 0; ++i)
        {
            const auto song = host->addAudioFile (noiseOf (("far" + std::to_string (i) + ".wav").c_str(), 4, 10 + i));
            const auto until = monotonicMs() + 300;
            pumpUntil (three, [&] { return monotonicMs() > until; });
            host->perform ({ Change::add ("far" + String (i), "audio", { { "parent", lane2 }, { "file", song }, { "length", 1 } }) });
            CHECK (pumpUntil (three, [&] { return f->files().isHere (song) && g->files().isHere (song); }, 40000));
        }
        CHECK (f->sharing()->getGiven() > 4000000);
    }

    // ---- somebody whose connection breaks stays one of us
    {
        BadLine line (s.server->getPort());
        ServerAddress way { "127.0.0.1", s.address().password, line.port() };
        auto e = std::make_unique<Client> (way, "Eva", s.folder.f.getChildFile ("Eva"));
        auto together = all;
        together.push_back (e.get());
        const auto eva = [&]() -> const Client::Person* { for (auto& p : a->getOthers()) if (p.name == "Eva") return &p; return nullptr; };
        CHECK (pumpUntil (together, [&] { return eva() != nullptr && e->getState() == Client::State::online; }));
        const auto id = eva() != nullptr ? eva()->id : 0;
        e->sendArmed ({ track });
        CHECK (pumpUntil (together, [&] { return eva()->armed.count (track) != 0; }));

        line.cut();
        CHECK (pumpUntil (together, [&] { return eva() == nullptr || eva()->weak; }));
        CHECK (eva() != nullptr && eva()->id == id && eva()->armed.count (track) != 0);
        e->perform ({ Change::set (track, { { "name", "Meanwhile" } }) });
        CHECK (pumpUntil (together, [&] { return eva() != nullptr && ! eva()->weak && a->document().find (track)->str ("name") == "Meanwhile"; }));
        CHECK (eva() != nullptr && eva()->id == id && e->myId() == id && eva()->armed.count (track) != 0 && ! e->getOthers().empty());

        // nothing comes through for a while, but nothing breaks either
        line.frozen = true;
        CHECK (pumpUntil (together, [&] { return eva() == nullptr || eva()->weak; }, 12000));
        CHECK (eva() != nullptr && eva()->id == id);
        line.frozen = false;
        CHECK (pumpUntil (together, [&] { return eva() != nullptr && ! eva()->weak; }, 12000) && e->getState() == Client::State::online);

        // who leaves is gone at once
        e.reset();
        CHECK (pumpUntil (all, [&] { return eva() == nullptr; }, 3000));
    }
}

/** Every kind of AIFF that somebody may have. */
static void testAiff()
{
    TempFolder t;
    const auto write = [&] (const String& name, const char* kind, int bits, const std::function<void (juce::OutputStream&, double)>& put)
    {
        juce::MemoryOutputStream data, comm, all;
        for (int i = 0; i < 1000; ++i)
            for (int c = 0; c < 2; ++c)
                put (data, c == 0 ? 0.5 * std::sin (i * 0.05) : -0.25);
        comm.writeShortBigEndian (2);
        comm.writeIntBigEndian (1000);
        comm.writeShortBigEndian ((short) bits);
        const unsigned char rate[] { 0x40, 0x0e, 0xac, 0x44, 0, 0, 0, 0, 0, 0 };      // 44100
        comm.write (rate, 10);
        if (kind != nullptr)
        {
            comm.write (kind, 4);
            comm.writeShortBigEndian (0);
        }
        const auto chunk = [] (juce::OutputStream& to, const char* id, const juce::MemoryOutputStream& what) { to.write (id, 4); to.writeIntBigEndian ((int) what.getDataSize()); to << what.getMemoryBlock(); if (what.getDataSize() % 2 != 0) to.writeByte (0); };
        juce::MemoryOutputStream sound;
        sound.writeIntBigEndian (0);
        sound.writeIntBigEndian (0);
        sound << data.getMemoryBlock();
        juce::MemoryOutputStream inner;
        inner.write (kind != nullptr ? "AIFC" : "AIFF", 4);
        chunk (inner, "COMM", comm);
        chunk (inner, "SSND", sound);
        chunk (all, "FORM", inner);
        const auto f = t.f.getChildFile (name);
        CHECK (f.replaceWithData (all.getData(), all.getDataSize()));
        return f;
    };
    const auto big = [] (int bytes) { return [bytes] (juce::OutputStream& o, double v) { const auto x = (juce::int64) std::llround (v * std::pow (2.0, bytes * 8 - 1)); for (int b = bytes; --b >= 0;) o.writeByte ((char) (x >> (8 * b))); }; };
    const auto little = [] (int bytes) { return [bytes] (juce::OutputStream& o, double v) { const auto x = (juce::int64) std::llround (v * std::pow (2.0, bytes * 8 - 1)); for (int b = 0; b < bytes; ++b) o.writeByte ((char) (x >> (8 * b))); }; };
    ProjectFolder project (t.f.getChildFile ("project"));
    int n = 0;
    const auto look = [&] (const File& f, double fine)
    {
        const auto r = aiff::open (f);
        CHECK (r != nullptr && r->sampleRate == 44100 && r->numChannels == 2 && r->lengthInSamples == 1000);
        const auto place = t.f.getChildFile ("made " + String (++n));
        const auto usual = aiff::usual (f, place);
        const auto name = lossless::import (usual, project, t.f.getChildFile ("Unpacked"));
        CHECK (name.isNotEmpty());
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        for (auto& at : { f, usual })
        {
            auto in = aiff::open (at);
            if (in == nullptr)
                continue;
            juce::AudioBuffer<float> b (2, 1010);
            in->read (&b, 0, 1010, 0, true, true);
            double worst = 0;
            for (int i = 0; i < 1000; ++i)
                worst = juce::jmax (worst, std::abs (b.getSample (0, i) - 0.5 * std::sin (i * 0.05)), std::abs (b.getSample (1, i) + 0.25));
            CHECK (worst < fine && b.getMagnitude (1000, 10) == 0);
            if (worst >= fine)
                std::cout << f.getFileName() << ": " << worst << " away" << std::endl;
        }
    };
    look (write ("plain 16.aif", nullptr, 16, big (2)), 0.0001);
    look (write ("plain 24.aiff", nullptr, 24, big (3)), 0.00001);
    look (write ("plain 8.aif", nullptr, 8, big (1)), 0.01);
    look (write ("none 24.aifc", "NONE", 24, big (3)), 0.00001);
    look (write ("sowt.aif", "sowt", 16, little (2)), 0.0001);
    look (write ("sowt 24.aif", "sowt", 24, little (3)), 0.00001);
    look (write ("in24.aif", "in24", 24, big (3)), 0.00001);
    look (write ("in32.aif", "in32", 32, big (4)), 0.00001);
    look (write ("42ni.aif", "42ni", 24, little (3)), 0.00001);
    look (write ("23ni.aif", "23ni", 32, little (4)), 0.00001);
    look (write ("fl32.aif", "fl32", 32, [] (auto& o, double v) { o.writeFloatBigEndian ((float) v); }), 0.00001);
    look (write ("FL32.aif", "FL32", 32, [] (auto& o, double v) { o.writeFloatBigEndian ((float) v); }), 0.00001);
    look (write ("fl64.aif", "fl64", 64, [] (auto& o, double v) { o.writeDoubleBigEndian (v); }), 0.00001);
    look (write ("raw.aif", "raw ", 8, [] (auto& o, double v) { o.writeByte ((char) (int) (128 + std::llround (v * 128))); }), 0.01);
    // the two that halve the bits: known values, by the tables of G.711
    look (write ("ulaw.aif", "ulaw", 16, [] (auto& o, double v)
    {
        const int s = juce::jmin (32635, (int) std::abs (v * 32768)) + 132;
        int e = 7;
        while (e > 0 && (s & (0x80 << e)) == 0) --e;
        o.writeByte ((char) ~((v < 0 ? 0x80 : 0) | (e << 4) | ((s >> (e + 3)) & 15)));
    }), 0.02);
    look (write ("alaw.aif", "alaw", 16, [] (auto& o, double v)
    {
        const int s = juce::jmin (32767, (int) std::abs (v * 32768));
        int e = 7;
        while (e > 0 && (s & (0x80 << e)) == 0) --e;
        o.writeByte ((char) (((v >= 0 ? 0x80 : 0) | (e << 4) | ((s >> (e == 0 ? 4 : e + 3)) & 15)) ^ 0x55));
    }), 0.02);
    // a WAV that somebody called .aif
    {
        const auto wav = t.f.getChildFile ("w.wav"), wrong = t.f.getChildFile ("wrong name.aif");
        juce::WavAudioFormat format;
        juce::AudioBuffer<float> b (2, 1000);
        for (int i = 0; i < 1000; ++i)
        {
            b.setSample (0, i, 0.5f * (float) std::sin (i * 0.05));
            b.setSample (1, i, -0.25f);
        }
        {
            std::unique_ptr<juce::AudioFormatWriter> w (format.createWriterFor (new juce::FileOutputStream (wav), 44100, 2, 24, {}, 0));
            CHECK (w != nullptr && w->writeFromAudioSampleBuffer (b, 0, 1000));
        }
        CHECK (wav.moveFileTo (wrong));
        look (wrong, 0.00001);
    }
    // what nobody can open, and what is no sound at all
    const auto locked = write ("pack.aif", "able", 24, big (3));
    CHECK (aiff::isProtected (locked) && aiff::open (locked) == nullptr && aiff::usual (locked, t.f.getChildFile ("no")) == File());
    CHECK (! aiff::isProtected (t.f.getChildFile ("in24.aif")));
    const auto none = t.f.getChildFile ("text.aif");
    none.replaceWithText ("FORM and nothing more");
    CHECK (aiff::open (none) == nullptr && ! aiff::isProtected (none));
    // cut off in the middle: what is there
    const auto whole = t.f.getChildFile ("in24.aif");
    juce::MemoryBlock bytes;
    whole.loadFileAsData (bytes);
    const auto cut = t.f.getChildFile ("cut.aif");
    cut.replaceWithData (bytes.getData(), bytes.getSize() / 2);
    const auto r = aiff::open (cut);
    CHECK (r != nullptr && r->lengthInSamples > 450 && r->lengthInSamples < 500);
}

static void testLossless()
{
    testAiff();
    TempFolder t;
    const auto shared = t.f.getChildFile ("audio"), unpackedTo = t.f.getChildFile ("Unpacked");
    ProjectFolder project (t.f.getChildFile ("project"));
    juce::Random random (3);

    const auto write = [&] (const File& f, juce::AudioFormat& format, int channels, int bits, double rate, int length)
    {
        juce::AudioBuffer<float> b (channels, length);
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < length; ++i)
                b.setSample (c, i, 0.9f * (float) std::sin (i * 0.01 * (c + 1)) + 0.05f * random.nextFloat());
        std::unique_ptr<juce::AudioFormatWriter> w (format.createWriterFor (new juce::FileOutputStream (f), rate, (unsigned) channels, bits, {}, 0));
        CHECK (w != nullptr && w->writeFromAudioSampleBuffer (b, 0, length));
    };
    const auto samples = [] (const File& f)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (f));
        std::vector<int> all;
        if (r != nullptr)
            for (int c = 0; c < (int) r->numChannels; ++c)
            {
                std::vector<int> one ((size_t) r->lengthInSamples);
                std::vector<int*> to ((size_t) r->numChannels, nullptr);
                to[(size_t) c] = one.data();
                r->read (to.data(), (int) to.size(), 0, (int) one.size(), false);
                all.insert (all.end(), one.begin(), one.end());
            }
        return all;
    };

    juce::WavAudioFormat wav;
    juce::AiffAudioFormat aiff;
    int ready = 0;
    lossless::Unpacked unpacked (unpackedTo, [&] { ++ready; });
    const auto pump = [&] (auto done) { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return done(); }); };

    struct Case { const char* name; bool isWav; int channels, bits; double rate; int length; };
    for (auto c : { Case { "a.wav", true, 1, 24, 48000, 200000 }, Case { "b.wav", true, 2, 16, 44100, 65536 }, Case { "c.aif", false, 2, 24, 96000, 65537 }, Case { "d.wav", true, 1, 24, 192000, 70001 } })
    {
        const auto source = t.f.getChildFile (c.name);
        write (source, c.isWav ? static_cast<juce::AudioFormat&> (wav) : aiff, c.channels, c.bits, c.rate, c.length);
        const auto name = lossless::import (source, project, unpackedTo);
        CHECK (name.endsWith (".flac"));
        const auto flac = project.fileFor (name);
        std::cout << "lossless: " << c.name << " " << source.getSize() << " -> " << flac.getSize() << std::endl;
        CHECK (flac.getSize() < source.getSize());
        CHECK (samples (flac) == samples (source) && samples (source).size() == (size_t) (c.channels * c.length));

        // the original serves as the copy that is played; somebody who receives the file unpacks it
        const auto copy = unpackedTo.getChildFile (name.upToFirstOccurrenceOf (".", false, false) + ".wav");
        CHECK (copy.existsAsFile() == c.isWav);
        copy.deleteFile();
        const auto before = ready;
        CHECK (unpacked.get (name, flac) == copy);
        CHECK (pump ([&] { return ready > before; }));
        CHECK (samples (copy) == samples (source));
        CHECK (unpackedTo.getNumberOfChildFiles (File::findFiles, "*part*") == 0);
    }

    // what FLAC cannot hold stays as it is
    const auto exact = t.f.getChildFile ("float.wav");
    write (exact, wav, 1, 32, 48000, 5000);
    const auto name = lossless::import (exact, project, unpackedTo);
    CHECK (name.endsWith (".wav") && project.fileFor (name).hasIdenticalContentTo (exact));
    CHECK (unpacked.get (name, project.fileFor (name)) == project.fileFor (name));

    // rubbish does no harm and is not tried again and again
    const auto broken = shared.getChildFile (String::repeatedString ("a", 64) + ".flac");
    broken.replaceWithText ("this is no sound");
    CHECK (! unpacked.get (broken.getFileName(), broken).existsAsFile());
    pump ([&, end = monotonicMs() + 200] { return monotonicMs() > end; });
    CHECK (! unpacked.get (broken.getFileName(), broken).existsAsFile());
    const auto text = t.f.getChildFile ("text.wav");
    text.replaceWithText ("nor is this");
    CHECK (! lossless::toFlac (text, t.f.getChildFile ("x.flac")) && ! t.f.getChildFile ("x.flac").exists());

    // ---- files that are missing here and lie in another folder of this computer
    const auto there = t.f.getChildFile ("mine/deeper");
    there.createDirectory();
    ProjectFolder theirs (t.f.getChildFile ("theirs")), mine (t.f.getChildFile ("ours"));
    const auto find = [&] (std::map<String, lossless::Sought> sought) { return lossless::findSame (t.f.getChildFile ("mine"), sought, mine); };
    const auto take = there.getChildFile ("Vocal 1.wav");
    write (take, wav, 1, 24, 48000, 96000);
    const auto vocal = lossless::import (take, theirs, unpackedTo);
    CHECK (vocal.endsWith (".flac"));

    // the colleague's FLAC is what comes out of the WAV here, though its size is another one
    auto s = find ({ { vocal, { { "vocal 1" }, 2.0, theirs.fileFor (vocal).getSize() } } });
    CHECK (s.found == std::set<String> { vocal } && s.different.empty() && s.seen == 1);
    CHECK (mine.isHere (vocal) && mine.fileFor (vocal).hasIdenticalContentTo (theirs.fileFor (vocal)));

    // the same name and length, and another take
    take.deleteFile();
    write (take, wav, 1, 24, 48000, 96000);
    const auto second = lossless::import (take, theirs, unpackedTo);
    take.deleteFile();
    write (take, wav, 1, 24, 48000, 96000);
    s = find ({ { second, { { "vocal 1" }, 2.0, theirs.fileFor (second).getSize() } } });
    CHECK (s.found.empty() && s.different == std::set<String> { second } && ! mine.isHere (second));
    // the same sound under another name is found by its length
    const auto renamed = there.getChildFile ("Bounce of yesterday.wav");
    write (renamed, wav, 1, 24, 48000, 72000);
    const auto other = lossless::import (renamed, theirs, unpackedTo);
    s = find ({ { other, { { "bass" }, 1.5, 0 } } });
    CHECK (s.found == std::set<String> { other } && s.different.empty() && mine.isHere (other));
    renamed.deleteFile();
    // another length is not even looked at
    s = find ({ { second, { { "vocal 1" }, 2.5, 0 } } });
    CHECK (s.found.empty() && s.different.empty());

    // a file that stayed a WAV is found by its size alone, whatever it is called here
    const auto loud = theirs.import (exact, ProjectFolder::Kind::audio);
    exact.copyFileTo (there.getChildFile ("Something else.wav"));
    s = find ({ { loud, { { "float" }, 0, exact.getSize() } } });
    CHECK (s.found == std::set<String> { loud } && mine.isHere (loud));

    // a FLAC that another program made becomes the same shared file as the WAV
    const auto packed = there.getChildFile ("Vocal 1.flac");
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (take));
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::AudioFormatWriter> w (flac.createWriterFor (new juce::FileOutputStream (packed), 48000, 1u, 24, {}, 8));
        CHECK (w != nullptr && w->writeFromAudioReader (*r, 0, -1));
    }
    const auto third = lossless::import (take, theirs, unpackedTo);
    CHECK (juce::SHA256 (packed).toHexString() != third.upToFirstOccurrenceOf (".", false, false));
    CHECK (lossless::import (packed, theirs, unpackedTo) == third);
    take.deleteFile();
    s = find ({ { third, { { "vocal 1" }, 2.0, 0 } } });
    CHECK (s.found == std::set<String> { third } && mine.isHere (third));
    // asked to stop
    CHECK (lossless::findSame (t.f.getChildFile ("mine"), { { second, { { "vocal 1" }, 2.0, 0 } } }, mine, [] { return false; }).seen == 0);
}

static void testNames()
{
    for (auto* n : { "neurosound", "NeuroSound", " NEUROSOUND ", "neuro sound", "Neuro-Sound", "n3urosound" })
        CHECK (nameGuard::isTaken (n) == (String (n) != "n3urosound"));
    CHECK (nameGuard::isTaken (juce::CharPointer_UTF8 ("n\xd0\xb5urosound")));        // with a Cyrillic letter
    for (auto* n : { "", "neuro", "sound", "neurosounds", "Boris" })
        CHECK (! nameGuard::isTaken (n));
    for (auto* p : { "", "neurosound", "password", "0000" })
        CHECK (! nameGuard::isRight (p));

    TempFolder t;
    juce::PropertiesFile settings (t.f.getChildFile ("a.settings"), {});
    int asked = 0;
    nameGuard::check (settings, "Boris", [&] { ++asked; });
    CHECK (asked == 1 && ! nameGuard::isKnownHere (settings));
    settings.setValue ("nameKey", "1");
    CHECK (! nameGuard::isKnownHere (settings));
    nameGuard::remember (settings);
    CHECK (nameGuard::isKnownHere (settings));
    nameGuard::check (settings, "neurosound", [&] { ++asked; });
    CHECK (asked == 2);

    // ---- the list of projects: a colleague's stays theirs when it is opened alone
    const auto song = t.f.getChildFile ("Song/Song.torch"), own = t.f.getChildFile ("Own/Own.torch");
    RecentProject::add (settings, { "Song", song, "invite", 0, 4 });
    RecentProject::add (settings, { "Own", own, {} });
    RecentProject::add (settings, { "Song", song, {} });
    auto all = RecentProject::load (settings);
    CHECK (all.size() == 2 && all[0].file == song && all[0].invite == "invite" && all[0].missing == 4 && all[1].missing == -1);
    RecentProject::setMissing (settings, song, 0);
    all = RecentProject::load (settings);
    CHECK (all[0].missing == 0 && all[1].invite.isEmpty());
    RecentProject::add (settings, { "Song", song, "fresh" });
    CHECK (RecentProject::load (settings)[0].invite == "fresh");
}

//==============================================================================
namespace
{
/** A window that is nowhere to be seen. */
struct NoWindow : juce::ComponentPeer
{
    using juce::ComponentPeer::ComponentPeer;
    void* getNativeHandle() const override                              { return nullptr; }
    void setVisible (bool) override                                     {}
    void setTitle (const String&) override                              {}
    void setBounds (const juce::Rectangle<int>& b, bool) override       { bounds = b; }
    juce::Rectangle<int> getBounds() const override                     { return bounds; }
    juce::Point<float> localToGlobal (juce::Point<float> p) override    { return p + bounds.getPosition().toFloat(); }
    juce::Point<float> globalToLocal (juce::Point<float> p) override    { return p - bounds.getPosition().toFloat(); }
    void setMinimised (bool) override                                   {}
    bool isMinimised() const override                                   { return false; }
    bool isShowing() const override                                     { return true; }
    void setFullScreen (bool) override                                  {}
    bool isFullScreen() const override                                  { return false; }
    void setIcon (const juce::Image&) override                          {}
    bool contains (juce::Point<int> p, bool) const override             { return bounds.withZeroOrigin().contains (p); }
    OptionalBorderSize getFrameSizeIfPresent() const override           { return {}; }
    juce::BorderSize<int> getFrameSize() const override                 { return {}; }
    bool setAlwaysOnTop (bool) override                                 { return true; }
    void toFront (bool) override                                        {}
    void toBehind (juce::ComponentPeer*) override                       {}
    bool isFocused() const override                                     { return true; }
    void grabFocus() override                                           {}
    void repaint (const juce::Rectangle<int>&) override                 {}
    void performAnyPendingRepaintsNow() override                        {}
    void setAlpha (float) override                                      {}
    juce::StringArray getAvailableRenderingEngines() override           { return { "none" }; }
    void textInputRequired (juce::Point<int>, juce::TextInputTarget&) override {}
    juce::Rectangle<int> bounds;
};

struct TouchWindow : juce::Component
{
    struct Pad : juce::Component, touch::Surface
    {
        juce::StringArray said;
        juce::Point<float> way;
        float wide = 1, tall = 1;
        void say (const char* what, const juce::MouseEvent& e)          { said.add (String (what) + (e.mods.isRightButtonDown() ? "R" : "") + (e.getNumberOfClicks() > 1 ? "2" : "") + " " + String (e.x) + "," + String (e.y)); }
        void mouseDown (const juce::MouseEvent& e) override             { say ("down", e); }
        void mouseDrag (const juce::MouseEvent& e) override             { say ("drag", e); }
        void mouseUp (const juce::MouseEvent& e) override               { say ("up", e); }
        touch::One one = touch::One::drag;
        touch::One touchOne (juce::Point<float>, juce::Component&) override { return one; }
        void touchPan (juce::Point<float> by) override                  { way += by; }
        void touchZoom (float f, bool upright, juce::Point<float>) override { (upright ? tall : wide) *= f; }
    } pad;
    juce::Slider left { juce::Slider::LinearVertical, juce::Slider::NoTextBox }, right { juce::Slider::LinearVertical, juce::Slider::NoTextBox };
    juce::Component content, list;
    juce::TextButton small { "S" };
    juce::Viewport view;
    int clicks = 0;

    TouchWindow()
    {
        setBounds (100, 50, 800, 600);
        for (auto* c : std::initializer_list<juce::Component*> { &pad, &left, &right, &view })
            addAndMakeVisible (c);
        pad.setBounds (0, 0, 400, 400);
        for (auto* s : { &left, &right })
        {
            s->setRange (0, 1);
            s->setSliderSnapsToMousePosition (false);
            s->setValue (0.5, juce::dontSendNotification);
        }
        left.setBounds (420, 0, 40, 400);
        right.setBounds (480, 0, 40, 400);
        view.setBounds (540, 0, 260, 400);
        list.setBounds (0, 0, 1000, 1000);
        list.addAndMakeVisible (small);
        small.setBounds (100, 100, 14, 14);
        small.onClick = [this] { ++clicks; };
        view.setViewedComponent (&list, false);
        view.setScrollOnDragMode (juce::Viewport::ScrollOnDragMode::never);
        setVisible (true);
        addToDesktop (0);
    }
    juce::ComponentPeer* createNewPeer (int style, void*) override     { return new NoWindow (*this, style); }
};
}

static void testTouch()
{
    using What = touch::Fingers::What;
    CHECK (! touch::isFinger() && touch::reach (10) == 10);
    touch::Fingers fingers;
    TouchWindow w;
    auto& peer = *w.getPeer();
    juce::int64 now = juce::Time::currentTimeMillis();
    const auto say = [&] (juce::uint32 id, What what, float x, float y, int wait = 10) { now += wait; fingers.handle (peer, id, what, { x, y }, now); };
    auto& said = w.pad.said;

    // JUCE knows no fingers on Linux, and on Windows only where the system does
    say (1, What::down, 300, 300);
    say (1, What::up, 300, 300);
    if (said.isEmpty())
    {
        std::cout << "touch: this system has no fingers" << std::endl;
        return;
    }
    said.clear();
    now += 2000;

    // a tap clicks, two of them double-click
    say (7, What::down, 50, 60);
    CHECK (said.isEmpty());
    say (7, What::move, 53, 61);
    say (7, What::up, 53, 61);
    CHECK (said == juce::StringArray ({ "down 50,60", "up 50,60" }) && ! w.pad.isMouseOver());
    CHECK (touch::isFinger() && touch::reach (10) > 20 && touch::place() == juce::Point<float> (153, 111));
    say (8, What::down, 52, 60, 120);
    say (8, What::up, 52, 60);
    CHECK (said.size() == 4 && said[2] == "down2 52,60");

    // one that moves drags, from where it came down
    said.clear();
    say (9, What::down, 50, 60, 2000);
    say (9, What::move, 80, 60);
    say (9, What::move, 90, 70);
    say (9, What::up, 90, 70);
    CHECK (said == juce::StringArray ({ "down 50,60", "drag 80,60", "drag 90,70", "up 90,70" }));
    CHECK (! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown());

    // one that stays is the right button, and only once
    said.clear();
    say (10, What::down, 200, 60, 2000);
    fingers.lookAtTime (now + 200);
    CHECK (said.isEmpty());
    fingers.lookAtTime (now + 600);
    CHECK (said.size() == 2 && said[0] == "downR 200,60");
    say (10, What::move, 300, 60, 700);
    say (10, What::up, 300, 60);
    CHECK (said.size() == 2);

    // two fingers move and zoom, and click nothing
    said.clear();
    say (1, What::down, 100, 100, 2000);
    say (2, What::down, 200, 100);
    say (1, What::move, 130, 120);
    say (2, What::move, 230, 120);
    CHECK (w.pad.way == juce::Point<float> (30, 20) && w.pad.wide == 1);
    w.pad.way = {};
    say (2, What::move, 280, 120);
    say (2, What::move, 380, 120);
    say (2, What::move, 380, 121);
    CHECK (w.pad.wide > 1.4f && w.pad.wide <= 2.5f && w.pad.tall == 1);
    fingers.lookAtTime (now + 5000);
    say (1, What::up, 130, 120);
    say (2, What::move, 300, 300);
    say (2, What::up, 300, 300);
    CHECK (said.isEmpty() && w.pad.tall == 1);
    // one above the other
    say (1, What::down, 100, 100, 2000);
    say (2, What::down, 110, 200);
    say (2, What::move, 110, 220);
    say (2, What::move, 110, 330);
    say (2, What::move, 110, 331);
    CHECK (w.pad.tall > 1.5f);
    say (1, What::cancel, 100, 100);
    say (2, What::cancel, 110, 330);
    CHECK (said.isEmpty());

    // where one finger moves the surface, it clicks nothing on the way, and a tap still clicks
    w.pad.one = touch::One::panOrFrame;
    w.pad.way = {};
    say (1, What::down, 100, 100, 2000);
    say (1, What::move, 104, 100);
    CHECK (w.pad.way == juce::Point<float>());
    say (1, What::move, 120, 130);
    say (1, What::move, 90, 160, 400);
    fingers.lookAtTime (now + 5000);
    CHECK (said.isEmpty() && w.pad.way.x == -10 && w.pad.way.y == 60);
    say (1, What::up, 90, 160, 400);
    fingers.lookAtTime (now + 16);
    CHECK (said.isEmpty() && w.pad.way.y == 60);
    say (1, What::down, 100, 100, 2000);
    say (1, What::up, 100, 100);
    CHECK (said == juce::StringArray ({ "down 100,100", "up 100,100" }));
    // it goes on a little if the finger leaves while moving, until the next one comes
    said.clear();
    w.pad.way = {};
    say (1, What::down, 100, 100, 2000);
    for (int i = 1; i <= 5; ++i)
        say (1, What::move, 100, 100.0f + (float) i * 20);
    say (1, What::up, 100, 200);
    fingers.lookAtTime (now += 16);
    CHECK (w.pad.way.y > 115 && w.pad.way.y < 160);
    for (int i = 0; i < 200; ++i)
        fingers.lookAtTime (now += 16);
    const auto rests = w.pad.way.y;
    fingers.lookAtTime (now += 16);
    CHECK (rests > 250 && rests < 700 && w.pad.way.y == rests);
    // a second finger turns it into zooming
    w.pad.wide = 1;
    say (1, What::down, 100, 100, 2000);
    say (1, What::move, 130, 100);
    say (2, What::down, 230, 100);
    say (2, What::move, 260, 100);
    say (2, What::move, 330, 100);
    say (2, What::move, 330, 101);
    CHECK (w.pad.wide > 1.3f);
    say (1, What::up, 130, 100);
    say (2, What::up, 330, 100);
    // after a long press it is the mouse. If it stays there it is the right button
    CHECK (said.isEmpty());
    w.pad.way = {};
    say (1, What::down, 100, 100, 2000);
    fingers.lookAtTime (now += 600);
    CHECK (said == juce::StringArray ({ "down 100,100" }));
    say (1, What::move, 105, 100);
    CHECK (said.size() == 1);
    say (1, What::move, 150, 120);
    say (1, What::up, 150, 120);
    CHECK (said == juce::StringArray ({ "down 100,100", "drag 150,120", "up 150,120" }) && w.pad.way == juce::Point<float>());
    said.clear();
    say (1, What::down, 100, 100, 2000);
    fingers.lookAtTime (now += 600);
    say (1, What::up, 102, 100, 100);
    CHECK (said.size() == 4 && said[1] == "up 100,100" && said[2].startsWith ("downR") && said[2].endsWith ("100,100"));
    said.clear();
    w.pad.one = touch::One::panDown;
    say (1, What::down, 100, 100, 2000);
    say (1, What::move, 150, 130);
    say (1, What::cancel, 150, 130);
    CHECK (said.isEmpty() && w.pad.way == juce::Point<float> (0, 30));
    w.pad.one = touch::One::drag;

    // two faders at once, and a third finger on one of them does nothing
    say (1, What::down, 440, 200, 2000);
    say (2, What::down, 500, 200);
    say (3, What::down, 445, 100);
    for (int i = 1; i <= 10; ++i)
    {
        say (1, What::move, 440, 200.0f - (float) i * 10);
        say (2, What::move, 500, 200.0f + (float) i * 10);
        say (3, What::move, 445, 100.0f + (float) i * 20);
    }
    CHECK (w.left.getValue() > 0.7 && w.right.getValue() < 0.3);
    say (1, What::up, 440, 100);
    say (2, What::move, 500, 200);
    CHECK (std::abs (w.right.getValue() - 0.5) < 0.05);
    say (2, What::up, 500, 200);
    say (3, What::up, 445, 300);
    CHECK (w.left.getValue() > 0.7 && ! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown());

    // a small button is hit from right beside it, but not from further away
    say (1, What::down, 540 + 107, 100 - 7, 2000);
    say (1, What::up, 540 + 107, 100 - 7);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (w.clicks == 1);
    say (1, What::down, 540 + 107, 100 - 20, 2000);
    say (1, What::up, 540 + 107, 100 - 20);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (w.clicks == 1);

    // anything longer than its window goes along with two fingers
    say (1, What::down, 700, 300, 2000);
    say (2, What::down, 760, 300);
    say (1, What::move, 660, 240);
    say (2, What::move, 720, 240);
    CHECK (w.view.getViewPosition() == juce::Point<int> (40, 60));
    say (1, What::up, 660, 240);
    say (2, What::up, 720, 240);

    // the window goes while a finger is on it
    {
        auto other = std::make_unique<TouchWindow>();
        fingers.handle (*other->getPeer(), 20, What::down, { 50, 50 }, ++now);
        other.reset();
        fingers.lookAtTime (now + 1000);
    }
    said.clear();
    say (20, What::down, 50, 50, 2000);
    say (20, What::up, 50, 50);
    CHECK (said.size() == 2);
}

/** Boris lacks a plugin, so Anna's program renders the track for him. */
static void testFreeze()
{
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris"), c = s.join ("Carl");
    const auto engineFor = [] (Client& x)
    {
        auto e = std::make_unique<EngineBridge> ([&x] (const String& n) { return x.files().fileFor (n); }, false);
        x.onDocument = [&x, raw = e.get()] (auto&) { raw->sync (x.document()); };
        x.onFile     = [&x, raw = e.get()] (auto&) { raw->sync (x.document()); };
        return e;
    };
    auto eb = engineFor (*b);

    String keys, vox;
    a->perform (edits::addTrack (a->document(), "midi", "Keys", &keys));
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &vox));
    const auto source = s.folder.f.getChildFile ("tone.wav");
    writeTone (source, 44100, 2.0);
    const auto file = a->addAudioFile (source);
    a->perform ({ Change::add ("c", "audio", { { "parent", a->document().activePlaylist (vox)->id }, { "file", file }, { "start", 1 }, { "length", 1.5 }, { "source", 2 } }),
                  Change::add ("eq", "insert", { { "parent", vox }, { "effect", "eq" }, { "order", 0 }, { "p0", 0.9 } }),
                  Change::add ("gone", "insert", { { "parent", vox }, { "effect", "vst3:1234abcd:Nobody Has This" }, { "order", 1 } }),
                  Change::add ("m", "midi", { { "parent", keys }, { "length", 8 } }),
                  Change::add ("n", "note", { { "parent", "m" }, { "length", 3 }, { "pitch", 57 } }) });
    const auto settled = [&] { return a->getNumUnsent() + b->getNumUnsent() == 0 && b->files().isHere (file) && a->document() == b->document(); };
    CHECK (pumpUntil ({ a.get(), b.get(), c.get() }, settled));
    CHECK (eb->missingOn (b->document(), vox) == juce::StringArray { "Nobody Has This" });
    CHECK (eb->missingOn (b->document(), keys).isEmpty());

    // one note to everybody, one to a single person
    std::vector<String> heard;
    b->onNote = [&] (auto& n) { heard.push_back ("Boris " + n.what + " " + n.track + " " + String (n.from == a->myId() ? "Anna" : "?")); };
    c->onNote = [&] (auto& n) { heard.push_back ("Carl " + n.what + " " + n.track); };
    a->onNote = [&] (auto&) { heard.push_back ("Anna"); };
    a->sendNote (b->myId(), "please", "x");
    a->sendNote (0, "canYou", "y");
    CHECK (pumpUntil ({ a.get(), b.get(), c.get() }, [&] { return heard.size() >= 3; }));
    pumpUntil ({ a.get(), b.get(), c.get() }, [] { return false; }, 200);
    std::sort (heard.begin(), heard.end());
    CHECK (heard == (std::vector<String> { "Boris canYou y Anna", "Boris please x Anna", "Carl canYou y" }));

    // the keys: everything that changes the sound before the fader, and nothing else
    {
        auto d = a->document();
        const auto clips = freeze::clipsKey (d, vox), sound = freeze::soundKey (d, vox);
        const auto after = [&] (Changes change) { auto x = d; x.apply ({ "t", "Anna", change }); return std::pair { freeze::clipsKey (x, vox) == clips, freeze::soundKey (x, vox) == sound }; };
        const std::pair same { true, true }, plugins { true, false }, all { false, false };
        CHECK (after ({ Change::set (vox, { { "volume", -10 }, { "pan", 0.5 }, { "mute", true }, { "name", "V" }, { "colour", 3 }, { "order", 9 } }) }) == same);
        CHECK (after ({ Change::set ("c", { { "name", "take" } }) }) == same);
        CHECK (after ({ automation::addPoint ({ vox, "volume" }, 1, 0.5, "p") }) == same);
        CHECK (after ({ Change::set ("n", { { "pitch", 60 } }) }) == same);              // another track
        CHECK (after (edits::newPlaylist (d, keys)) == same);
        CHECK (after ({ Change::set ("eq", { { "p0", 0.1 } }) }) == plugins);
        CHECK (after ({ edits::setParam (d, "gone", "1", 0.3) }) == plugins);
        CHECK (after ({ automation::addPoint ({ "gone", "1" }, 1, 0.5, "p") }) == plugins);
        CHECK (after ({ Change::set ("c", { { "start", 2 } }) }) == all);
        CHECK (after ({ Change::set (Document::projectId, { { "bpm", 90 } }) }) == all);
    }

    // Nobody has that plugin, so what is rendered is the track with its EQ only. Boris has to hear exactly that.
    eb->setSolo ({ vox });
    const auto before = s.folder.f.getChildFile ("before.wav"), afterwards = s.folder.f.getChildFile ("after.wav");
    CHECK (eb->render (before, 4));
    CHECK (! eb->isFrozen (vox));
    double seconds = 0;
    const auto freezeIt = [&]
    {
        const auto part = freeze::only (a->document(), vox);
        bool finished = false;
        File result;
        TrackFreezer freezer (part, 44100, nullptr, [&] (const String& n) { return a->files().fileFor (n); }, [&] (File f) { result = f; finished = true; });
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return finished; }, 30000));
        CHECK (result.existsAsFile());
        const auto wave = readWav (result);
        seconds = wave.getNumSamples() / 44100.0;
        const auto name = a->addAudioFile (result);
        result.deleteFile();
        a->performQuietly ({ freeze::result (part, vox, name, seconds) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        CHECK (! b->files().isHere (name));         // only those who need it fetch it
        b->fetch (name);
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->files().isHere (name); }));
    };
    freezeIt();
    CHECK (seconds > 2.9 && seconds < 4.0);
    CHECK (eb->isFrozen (vox) && ! eb->isFrozen (keys));
    CHECK (eb->render (afterwards, 4));
    const auto compare = [&]
    {
        const auto x = readWav (before), y = readWav (afterwards);
        float difference = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < juce::jmin (x.getNumSamples(), y.getNumSamples()); ++i)
                difference = juce::jmax (difference, std::abs (x.getSample (ch, i) - y.getSample (ch, i)));
        std::cout << "freeze: level " << x.getMagnitude (0, x.getNumSamples()) << ", largest difference " << difference << std::endl;
        return x.getMagnitude (0, x.getNumSamples()) > 0.05f ? difference : 1.0f;
    };
    CHECK (compare() < 1.0e-5f);

    // volume still works, a plugin's knob leaves the old sound, and a moved clip is heard at once
    a->perform ({ Change::set (vox, { { "volume", -60 } }), Change::set ("eq", { { "p0", 0.2 } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    CHECK (eb->isFrozen (vox));
    CHECK (freeze::soundKey (b->document(), vox) != b->document().find (vox)->str ("frozenSound"));
    a->perform ({ Change::set (vox, { { "volume", 0 } }), Change::set ("eq", { { "p0", 0.9 } }), Change::set ("c", { { "start", 2 } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    CHECK (! eb->isFrozen (vox));
    CHECK (eb->render (before, 4));
    freezeIt();
    CHECK (eb->isFrozen (vox));
    CHECK (eb->render (afterwards, 4));
    CHECK (compare() < 1.0e-5f);

    // undo goes back to Anna's own last edit, not to the frozen file
    a->undo();
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    CHECK (a->document().find ("c")->num ("start") == 1);
    CHECK (! eb->isFrozen (vox));

    // A track that somebody froze although nothing is missing: the plugins rest, and it sounds the same
    {
        a->perform ({ Change::del ("gone"), Change::set (vox, { { "volume", 0 } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        CHECK (eb->missingOn (b->document(), vox).isEmpty() && eb->render (before, 4));
        freezeIt();
        CHECK (! eb->isFrozen (vox));                       // the file is there, but nobody said so
        a->performQuietly ({ Change::set (vox, { { "freeze", true } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        CHECK (eb->isFrozen (vox) && eb->render (afterwards, 4) && compare() < 1.0e-5f);

        const auto& d = a->document();
        const auto locked = [&] (Changes c) { return freeze::frozenTrackOf (d, c) == vox; };
        CHECK (locked ({ Change::set ("c", { { "start", 2 } }) }) && locked ({ Change::del ("c") }) && locked ({ Change::set ("eq", { { "p0", 0.1 } }) }) && locked (edits::split (d, "c", 1.5)));
        CHECK (locked ({ Change::add ("new", "insert", { { "parent", vox }, { "effect", "eq" } }) }) && locked ({ automation::addPoint ({ "eq", "p0" }, 1, 0.5, "p") }));
        CHECK (locked (edits::newPlaylist (d, vox)) && locked ({ Change::set (vox, { { "volume", 1 } }), Change::set ("c", { { "gain", 3 } }) }));
        CHECK (! locked ({ Change::set (vox, { { "volume", -10 }, { "mute", true }, { "freeze", false } }) }) && ! locked ({ Change::set ("c", { { "name", "x" } }) }));
        CHECK (! locked ({ automation::addPoint ({ vox, "volume" }, 1, 0.5, "p") }) && ! locked ({ Change::set ("n", { { "pitch", 60 } }) }) && ! locked ({ Change::del (vox) }));
        CHECK (! locked (edits::duplicateTracks (d, { vox })) && ! locked ({ Change::set (Document::projectId, { { "bpm", 90 } }) }));
        for (auto& c : edits::duplicateTracks (d, { vox }))
            CHECK (c.props.count ("freeze") == 0);

        a->performQuietly ({ Change::set (vox, { { "freeze", false } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        CHECK (! eb->isFrozen (vox) && eb->render (afterwards, 4) && compare() < 1.0e-5f);
    }

    // closing in the middle of it
    for (int ms : { 0, 1450, 1600, 1750 })
    {
        TrackFreezer freezer (freeze::only (a->document(), vox), 48000, nullptr, [&] (const String& n) { return a->files().fileFor (n); }, [] (File f) { f.deleteFile(); });
        pumpUntil ({}, [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return false; }, ms);
    }
}


static float peak (const juce::AudioBuffer<float>& b, double from, double to, double rate = 44100)
{
    const auto a = (int) (from * rate), n = (int) ((to - from) * rate);
    return a + n <= b.getNumSamples() ? b.getMagnitude (a, n) : -1.0f;
}

/** A stereo track becomes two mono tracks that sound the same. */
static void testSplitting()
{
    TempFolder t;
    t.f.createDirectory();
    const String letters[] { "a", "b", "c" };
    std::map<String, File> files;
    const auto named = [&] (int i, const File& f) { return files[String::repeatedString (letters[i], 64) + ".wav"] = f, String::repeatedString (letters[i], 64) + ".wav"; };
    const auto both = t.f.getChildFile ("both.wav");
    juce::AudioBuffer<float> sound (2, 44100 * 3);
    for (int i = 0; i < sound.getNumSamples(); ++i)
    {
        sound.setSample (0, i, 0.4f * (float) std::sin (i * 0.05));
        sound.setSample (1, i, 0.2f * (float) std::sin (i * 0.083));
    }
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (both), 44100, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (sound, 0, sound.getNumSamples());
    }
    const auto stereo = named (0, both);
    EngineBridge engine ([&] (const String& f) { return files[f]; }, false);
    const auto out = t.f.getChildFile ("out.wav");
    for (const double pan : { 0.0, 0.4, -1.0 })
    {
        Document d;
        d.apply (tx ({ Change::add ("t", "track", { { "name", "Pads" }, { "kind", "audio" }, { "playlist", "p" }, { "order", 1 }, { "volume", -3 }, { "pan", pan }, { "comment", "wide" } }),
                       Change::add ("next", "track", { { "name", "Next" }, { "kind", "audio" }, { "order", 2 } }),
                       Change::add ("p", "playlist", { { "parent", "t" }, { "name", "Pads.01" } }), Change::add ("p2", "playlist", { { "parent", "t" }, { "name", "Pads.02" } }),
                       Change::add ("c1", "audio", { { "parent", "p" }, { "file", stereo }, { "name", "Pad" }, { "start", 0 }, { "length", 1 }, { "source", 3 }, { "fadeOut", 0.2 } }),
                       Change::add ("c2", "audio", { { "parent", "p" }, { "file", stereo }, { "start", 3 }, { "length", 1 }, { "offset", 1 }, { "source", 3 }, { "gain", 2 } }),
                       Change::add ("c3", "audio", { { "parent", "p2" }, { "file", stereo }, { "start", 0 }, { "length", 1 }, { "source", 3 } }),
                       Change::add ("pt", "point", { { "parent", "t" }, { "key", "volume" }, { "start", 0 }, { "value", automation::faderOf (-3) } }) }));
        CHECK (edits::filesOf (d, "t") == std::set<String> { stereo });
        engine.sync (d);
        CHECK (engine.render (out, 3));
        const auto before = readWav (out);

        const auto change = edits::splitToMono (d, "t", {});
        d.apply (tx (change));
        const auto tracks = d.tracks();
        CHECK (tracks.size() == 4 && tracks[0]->id == "t" && tracks[1]->str ("name") == "Pads.L" && tracks[2]->str ("name") == "Pads.R" && tracks[3]->id == "next");
        CHECK (d.find ("t")->flag ("mute") && isNear (tracks[1]->num ("pan"), -1) && isNear (tracks[2]->num ("pan"), 1) && tracks[1]->str ("comment") == "wide");
        CHECK (d.playlistsOf (tracks[1]->id).size() == 2 && d.childrenOfType (d.activePlaylist (tracks[2]->id)->id, "audio").size() == 2);
        for (auto* c : d.childrenOfType (d.activePlaylist (tracks[2]->id)->id, "audio"))
            CHECK (c->str ("file") == stereo && c->num ("side") == 2);
        engine.sync (d);
        CHECK (engine.render (out, 3));
        const auto after = readWav (out);
        float most = 0, difference = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 4410; i < before.getNumSamples() - 4410; ++i)
            {
                most = juce::jmax (most, std::abs (before.getSample (ch, i)));
                difference = juce::jmax (difference, std::abs (before.getSample (ch, i) - after.getSample (ch, i)));
            }
        std::cout << "pan " << pan << ": loudest " << most << ", difference " << difference << std::endl;
        CHECK (most > 0.1f && difference < 0.003f);
        if (pan != 0)
            continue;

        // one file out of such a clip, and an AAF: only that channel
        const auto lane = d.activePlaylist (tracks[2]->id)->id;
        ProjectFolder folder (t.f.getChildFile ("project"));
        const auto made = consolidate::make (consolidate::recipeFor (d, lane, { 0, 1 }), files, folder, {}, [] { return true; });
        CHECK (made.isNotEmpty());
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (folder.fileFor (made)));
        CHECK (r != nullptr && r->numChannels == 1);
        juce::AudioBuffer<float> one (1, 30000);
        if (r != nullptr)
            r->read (&one, 0, 30000, 0, true, true);
        float wrong = 0;
        for (int i = 0; i < 30000; ++i)
            wrong = juce::jmax (wrong, std::abs (one.getSample (0, i) - sound.getSample (1, i)));
        CHECK (wrong < 1.0e-4f);
        aaf::Input input;
        input.fileFor = [&] (const String& f) { return files[f]; };
        const auto whole = t.f.getChildFile ("whole.aaf"), half = t.f.getChildFile ("half.aaf");
        auto left = d;
        left.apply (tx ({ Change::del (tracks[0]->id), Change::del (tracks[1]->id) }));
        auto both2 = left;
        for (auto* c : left.childrenOfType (lane, "audio"))
            both2.apply (tx ({ Change::set (c->id, { { "side", 0 } }) }));
        CHECK (aaf::write (left, input, half).isEmpty() && aaf::write (both2, input, whole).isEmpty());
        std::cout << "AAF: " << half.getSize() << " instead of " << whole.getSize() << std::endl;
        CHECK (whole.getSize() - half.getSize() > 44100 * 3 * 3 - 50000);
    }
    Document d;
    d.apply (tx ({ Change::add ("m", "track", { { "name", "m" }, { "kind", "midi" } }) }));
    CHECK (edits::splitToMono (d, "m", {}).empty() && edits::splitToMono (d, "nothing", {}).empty());
}

/** Parts of another TORCH project come into this one, and it stays as it is. */
static void testTakingOver()
{
    TempFolder t;
    const auto root = t.f.getChildFile ("Old Song");
    String vox, state;
    {
        ProjectFolder p (root);
        const auto text = [&] (const char* name, const String& s) { const auto f = t.f.getChildFile (name); f.replaceWithText (s); return f; };
        vox = p.import (text ("Vocal.wav", "one"), ProjectFolder::Kind::audio);
        state = p.import (text ("x.state", "three"), ProjectFolder::Kind::plugins, "Neuro.state");
    }
    Document from;
    from.apply (tx ({ Change::set (Document::projectId, { { "bpm", 60 }, { "sigNum", 3 } }), Change::add ("mk", "marker", { { "name", "Chorus" }, { "start", 8 } }),
                      Change::add ("rev", "track", { { "name", "Reverb" }, { "kind", "aux" }, { "order", 3 } }), Change::add ("dly", "track", { { "name", "Delay" }, { "kind", "aux" }, { "order", 4 } }),
                      Change::add ("v", "track", { { "name", "Vox" }, { "kind", "audio" }, { "playlist", "v1" }, { "order", 1 }, { "volume", -5 }, { "pan", 0.3 }, { "colour", 2 } }),
                      Change::add ("v1", "playlist", { { "parent", "v" }, { "name", "Vox.01" } }), Change::add ("v2", "playlist", { { "parent", "v" }, { "name", "Vox.02" } }),
                      Change::add ("c", "audio", { { "parent", "v1" }, { "file", vox }, { "start", 4 }, { "length", 2 }, { "source", 2 } }),
                      Change::add ("i", "insert", { { "parent", "v" }, { "effect", "comp" }, { "p0", 0.3 }, { "state", state }, { "on", true } }),
                      Change::add ("i-7", "param", { { "parent", "i" }, { "key", "7" }, { "value", 0.6 } }),
                      Change::add ("s", "send", { { "parent", "v" }, { "to", "rev" }, { "level", -9 }, { "on", true } }), Change::add ("s2", "send", { { "parent", "v" }, { "to", "dly" }, { "on", true } }),
                      Change::add ("pt", "point", { { "parent", "v" }, { "key", "volume" }, { "start", 4 }, { "value", 0.5 } }),
                      Change::add ("k", "track", { { "name", "Keys" }, { "kind", "midi" }, { "order", 2 }, { "volume", -2 } }), Change::add ("kc", "midi", { { "parent", "k" }, { "start", 4 }, { "length", 4 } }),
                      Change::add ("kn", "note", { { "parent", "kc" }, { "start", 0 }, { "length", 1 }, { "pitch", 64 }, { "velocity", 90 } }) }));

    // as it lies on the disk: the last save, and what was done after it
    const auto file = root.getChildFile ("Old Song.torch");
    Transaction later { "later", "A", { Change::set ("v", { { "comment", "from the journal" } }) } }, known { "known", "A", { Change::set ("v", { { "comment", "too old" } }) } };
    {
        auto* o = new juce::DynamicObject();
        const var v (o);
        o->setProperty ("version", protocolVersion);
        o->setProperty ("entities", from.toVar());
        o->setProperty ("uids", juce::Array<var> { "known" });
        file.replaceWithText (juce::JSON::toString (v));
        root.getChildFile ("Data/Old Song.journal").replaceWithText (juce::JSON::toString (known.toVar(), true) + "\n" + juce::JSON::toString (later.toVar(), true) + "\n{\"half");
    }
    const auto everything = [&]
    {
        std::map<String, String> out;
        for (auto& f : root.findChildFiles (File::findFiles, true))
            out[f.getFullPathName()] = juce::SHA256 (f).toHexString() + String (f.getLastModificationTime().toMilliseconds());
        return out;
    };
    const auto before = everything();
    StoredProject p;
    CHECK (StoredProject::read (file, p).wasOk());
    CHECK (p.doc.find ("v")->str ("comment") == "from the journal" && p.doc.tracks().size() == 4);
    CHECK (p.files.count (vox) == 1 && p.files[vox].loadFileAsString() == "one" && p.files.count (state) == 1);
    CHECK (everything() == before);
    StoredProject none;
    CHECK (! StoredProject::read (t.f.getChildFile ("nothing.torch"), none).wasOk() && ! StoredProject::read (t.f.getChildFile ("Vocal.wav"), none).wasOk());

    // into a project at twice the speed that has a reverb of its own
    Document here;
    here.apply (tx ({ Change::set (Document::projectId, { { "bpm", 120 } }), Change::add ("myrev", "track", { { "name", "Reverb" }, { "kind", "aux" }, { "order", 1 } }),
                      Change::add ("mine", "track", { { "name", "Lead" }, { "kind", "audio" }, { "playlist", "m1" }, { "order", 2 }, { "volume", -1 } }), Change::add ("m1", "playlist", { { "parent", "mine" } }),
                      Change::add ("mc", "audio", { { "parent", "m1" }, { "file", String::repeatedString ("e", 64) + ".wav" }, { "start", 0 }, { "length", 2 }, { "source", 2 } }),
                      Change::add ("mi", "insert", { { "parent", "mine" }, { "effect", "eq" }, { "on", true } }),
                      Change::add ("mk1", "track", { { "name", "Piano" }, { "kind", "midi" }, { "order", 3 } }), Change::add ("mkc", "midi", { { "parent", "mk1" }, { "start", 6 }, { "length", 8 } }) }));
    const auto fresh = String::repeatedString ("d", 64) + ".wav";
    const std::map<String, String> names { { vox, fresh } };
    const auto byName = [] (const Document& d, const String& name) -> const Entity*
    {
        for (auto* x : d.tracks())
            if (x->str ("name") == name)
                return x;
        return nullptr;
    };
    CHECK (edits::filesFor (p.doc, { { "v", {}, {} } }) == std::set<String> ({ vox, state }) && edits::filesFor (p.doc, { { "v", {}, { false, true } } }) == std::set<String> { state });
    {
        auto d = here;
        d.apply (tx (edits::takeOver (d, p.doc, { { { "v", {}, {} }, { "k", {}, {} } }, true, false }, names)));
        auto* v = byName (d, "Vox");
        auto* k = byName (d, "Keys");
        CHECK (v != nullptr && k != nullptr && d.tracks().size() == 5 && isNear (v->num ("volume"), -5) && isNear (v->num ("pan"), 0.3) && isNear (v->num ("colour"), 2));
        if (v == nullptr || k == nullptr)
            return;
        CHECK (d.playlistsOf (v->id).size() == 2 && d.activePlaylist (v->id)->str ("name") == "Vox.01");
        auto clips = d.childrenOfType (d.activePlaylist (v->id)->id, "audio");
        CHECK (clips.size() == 1 && clips[0]->str ("file") == fresh && isNear (clips[0]->num ("start"), 8));       // at the same second
        CHECK (d.childrenOfType (k->id, "midi").size() == 1 && isNear (d.childrenOfType (k->id, "midi")[0]->num ("start"), 4) && d.childrenOf (d.childrenOfType (k->id, "midi")[0]->id).size() == 1);
        const auto inserts = d.insertsOf (v->id);
        CHECK (inserts.size() == 1 && inserts[0]->str ("state") == state && isNear (inserts[0]->num ("p0"), 0.3) && d.childrenOfType (inserts[0]->id, "param").size() == 1);
        const auto sends = d.childrenOfType (v->id, "send");
        CHECK (sends.size() == 1 && sends[0]->str ("to") == "myrev" && isNear (sends[0]->num ("level"), -9));      // Delay is not here
        const auto points = d.childrenOfType (v->id, "point");
        CHECK (points.size() == 1 && isNear (points[0]->num ("start"), 8));
        CHECK (d.find ("mine") != nullptr && isNear (d.project().num ("bpm"), 120));
        int markers = 0;
        for (auto& [id, e] : d.all())
            if (e.type == "marker" && e.str ("name") == "Chorus" && isNear (e.num ("start"), 16))
                ++markers;
        CHECK (markers == 1);
        d.apply (tx (edits::takeOver (d, p.doc, { {}, true, false }, names)));
        CHECK (std::count_if (d.all().begin(), d.all().end(), [] (auto& e) { return e.second.type == "marker"; }) == 1);     // not twice
    }
    {
        // onto tracks that are there, only parts, and with the tempo
        auto d = here;
        d.apply (tx (edits::takeOver (d, p.doc, { { { "v", "mine", { false, true, false, false } }, { "k", "mk1", { true, false, false, false } }, { "rev", "mine", {} } }, false, true }, names)));
        CHECK (d.tracks().size() == 3 && isNear (d.project().num ("bpm"), 60) && isNear (d.project().num ("sigNum"), 3));
        CHECK (isNear (d.find ("mine")->num ("volume"), -1) && d.insertsOf ("mine").size() == 1 && d.insertsOf ("mine")[0]->str ("effect") == "comp" && d.childrenOfType ("m1", "audio").size() == 1);
        CHECK (d.playlistsOf ("mine").size() == 1 && d.childrenOfType ("mine", "send").empty());
        auto clips = d.childrenOfType ("mk1", "midi");
        CHECK (clips.size() == 2 && std::any_of (clips.begin(), clips.end(), [] (auto* c) { return isNear (c->num ("start"), 4) && isNear (c->num ("length"), 4); })
               && std::any_of (clips.begin(), clips.end(), [] (auto* c) { return isNear (c->num ("start"), 8); }));      // what lay there makes room
    }
    {
        // clips onto an audio track become a playlist, the old one stays
        auto d = here;
        d.apply (tx (edits::takeOver (d, p.doc, { { { "v", "mine", { true, false, false, false } } }, false, true }, names)));
        CHECK (d.playlistsOf ("mine").size() == 3 && d.activePlaylist ("mine")->str ("name") == "Vox.01" && d.childrenOfType ("m1", "audio").size() == 1);
        CHECK (isNear (d.childrenOfType (d.activePlaylist ("mine")->id, "audio")[0]->num ("start"), 4) && d.insertsOf ("mine")[0]->str ("effect") == "eq");
    }
    // everything into an empty project
    Document empty;
    empty.apply (tx (edits::takeOver (empty, p.doc, { { { "v", {}, {} }, { "k", {}, {} }, { "rev", {}, {} }, { "dly", {}, {} } }, true, true }, {})));
    CHECK (empty.tracks().size() == 4 && empty.childrenOfType (byName (empty, "Vox")->id, "send").size() == 2 && isNear (empty.project().num ("bpm"), 60));
    CHECK (empty.childrenOfType (byName (empty, "Vox")->id, "send")[0]->str ("to") != "rev");       // to the new one
    CHECK (everything() == before);
}

/** Single tracks and buses, parts of the song, and the finished files. */
static void testRender()
{
    TempFolder t;
    const auto tone = t.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (1, 44100 * 2);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.1f * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (tone), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    const auto file = String::repeatedString ("c", 64) + ".wav";
    EngineBridge engine ([&] (const String&) { return tone; }, false);
    Document d;
    const auto edit = [&] (Changes c) { d.apply (tx (std::move (c))); engine.sync (d); };
    const auto out = t.f.getChildFile ("out.wav");
    const auto part = [&] (EngineBridge::Part p)
    {
        const auto r = engine.beginRendering (out, p);
        if (r == nullptr)
            return false;
        while (! r->next()) {}
        return r->finished();
    };
    const auto only = [&] (const String& id)
    {
        EngineBridge::Part p { 0, 1.5 };
        p.only = id;
        return part (p) ? (double) peak (readWav (out), 0.3, 1.4) : -1.0;
    };
    const auto all = [&] { CHECK (engine.render (out, 1.5)); return (double) peak (readWav (out), 0.3, 1.4); };
    const auto db = [] (double x) { return std::pow (10.0, x / 20); };
    const auto same = [] (double a, double b)
    {
        const bool ok = isNear (a, b, b * 0.02 + 0.0005);
        if (! ok)
            std::cout << "level " << a << ", expected " << b << std::endl;
        return ok;
    };

    Changes c;
    for (auto* id : { "a", "b", "x" })
    {
        const String p = String ("p") + id;
        c.push_back (Change::add (id, "track", { { "name", id }, { "kind", "audio" }, { "playlist", p }, { "order", (double) id[0] } }));
        c.push_back (Change::add (p, "playlist", { { "parent", id } }));
        c.push_back (Change::add (String ("clip") + id, "audio", { { "parent", p }, { "file", file }, { "start", 0 }, { "length", 2 }, { "source", 2 } }));
    }
    c.push_back (Change::add ("aux", "track", { { "name", "aux" }, { "kind", "aux" }, { "order", 200 } }));
    c.push_back (Change::add ("f", "track", { { "name", "f" }, { "kind", "folder" }, { "order", 1 }, { "volume", -6 } }));
    c.push_back (Change::set ("a", { { "folder", "f" } }));
    c.push_back (Change::set ("b", { { "folder", "f" }, { "volume", -12 } }));
    c.push_back (Change::add ("s", "send", { { "parent", "x" }, { "to", "aux" }, { "level", -6 }, { "on", true } }));
    c.push_back (Change::add ("sa", "send", { { "parent", "a" }, { "to", "aux" }, { "level", 0 }, { "on", true } }));
    c.push_back (Change::set (Document::masterId, { { "volume", -6 } }));
    edit (c);

    const auto one = only ("a");
    CHECK (one > 0.03);
    const auto mix = all();
    CHECK (same (mix, db (-6) * one * ((1 + db (-12)) * db (-6) + 1 + db (-6) + 1)));
    CHECK (same (only ("b"), one * db (-12)));
    CHECK (same (only ("f"), one * (1 + db (-12)) * db (-6)));      // a folder with what is in it, but without the master
    CHECK (same (only ("aux"), one * (1 + db (-6))));               // only what is sent there, not the tracks themselves
    CHECK (same (all(), mix));                                      // and everything is as before
    edit ({ Change::set ("a", { { "mute", true } }) });
    CHECK (same (only ("a"), one));                                 // a muted track alone is what somebody wanted
    CHECK (same (only ("f"), one * db (-12) * db (-6)));
    CHECK (same (only ("aux"), one * db (-6)));
    CHECK (same (only ("b"), one * db (-12)));
    edit ({ Change::set ("a", { { "mute", false } }), Change::set ("f", { { "mute", true } }) });
    CHECK (same (only ("f"), one * (1 + db (-12)) * db (-6)));
    CHECK (same (only ("aux"), one * (1 + db (-6))) || same (only ("aux"), one * db (-6)));
    edit ({ Change::set ("f", { { "mute", false } }) });
    CHECK (same (all(), mix));
    CHECK (only ("nothing") < 0);

    // a part of the song, at another sample rate
    EngineBridge::Part p { 0.5, 1.25, 0, 96000, 32 };
    p.master = true;
    CHECK (part (p));
    juce::WavAudioFormat wav;
    const auto reader = [&] (const File& f) { return std::unique_ptr<juce::AudioFormatReader> (wav.createReaderFor (f.createInputStream().release(), true)); };
    CHECK (reader (out)->sampleRate == 96000 && reader (out)->usesFloatingPointData && reader (out)->lengthInSamples >= 72000);
    CHECK (same (peak (readWav (out), 0.1, 0.7, 96000), mix));
    // stops at an edge, and then only what still sounds
    engine.endAt (1.25);
    engine.sync (d);
    p = { 0.5, 1.9, 0, 44100 };
    p.master = true;
    CHECK (part (p) && same (peak (readWav (out), 0.1, 0.7), mix) && peak (readWav (out), 0.8, 1.3) < 0.0001f);
    engine.endAt (0);
    engine.sync (d);
    CHECK (part (p) && same (peak (readWav (out), 0.8, 1.3), mix));

    // the whole way: the mix and two tracks, half a second and what still sounds
    edit ({ Change::add ("echo", "insert", { { "parent", "x" }, { "effect", "delay" }, { "p2", 0.8 }, { "on", true } }) });
    for (const bool tail : { false, true })
    {
        RenderJob::Order o;
        o.items = { { "", "Mix", t.f.getChildFile ("Mix.wav") }, { "x", "X", t.f.getChildFile ("X.wav") }, { "nothing", "N", t.f.getChildFile ("N.wav") } };
        o.from = 0.5;
        o.to = 1.0;
        o.tail = tail;
        o.sampleRate = 48000;
        std::vector<RenderJob::Outcome> got;
        RenderJob job (engine, d, o, [&] (auto& x) { got = x; });
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return ! got.empty(); }, 20000));
        CHECK (got.size() == 3 && got[0].error.isEmpty() && got[1].error.isEmpty() && got[2].error.isNotEmpty() && ! got[2].file.existsAsFile());
        CHECK (isNear (got[0].measured.peak, 20 * std::log10 (readWav (got[0].file).getMagnitude (0, readWav (got[0].file).getNumSamples())), 0.1));
        const auto length = readWav (got[1].file).getNumSamples();
        CHECK (tail ? length > 26000 : length == 24000);
        if (tail)
            CHECK (readWav (got[1].file).getMagnitude (length - 480, 480) < 0.01f);
    }
    // as fine as it gets
    for (const auto format : { finish::Format::wav, finish::Format::flac })
    {
        RenderJob::Order o;
        o.finish.format = format;
        o.finish.bits = 24;
        const auto to = t.f.getChildFile ("fine" + o.finish.extension());
        o.items = { { "a", "A", to } };
        o.from = 0;
        o.to = 1;
        o.sampleRate = 192000;
        std::vector<RenderJob::Outcome> got;
        RenderJob job (engine, d, o, [&] (auto& x) { got = x; });
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return ! got.empty(); }, 20000));
        CHECK (got.size() == 1 && got[0].error.isEmpty());
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (to));
        CHECK (r != nullptr && r->sampleRate == 192000 && r->lengthInSamples == 192000 && r->bitsPerSample == 24);
        if (r != nullptr)
        {
            juce::AudioBuffer<float> b (2, 192000);
            r->read (&b, 0, 192000, 0, true, true);
            CHECK (same (b.getMagnitude (40000, 140000), one));
        }
    }
    {
        // without plugins: volume and pan stay, and the project itself does not change
        const auto before = d.fingerprint();
        const auto render = [&] (bool plugins)
        {
            RenderJob::Order o;
            o.items = { { "x", "X", t.f.getChildFile ("X2.wav") } };
            o.from = 0.5;
            o.to = 1.5;
            o.sampleRate = 48000;
            o.plugins = plugins;
            std::vector<RenderJob::Outcome> got;
            {
                RenderJob job (engine, d, o, [&] (auto& r) { got = r; });
                CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return ! got.empty(); }, 20000));
            }
            const auto sound = readWav (got.at (0).file);
            engine.sync (d);
            return sound;
        };
        const auto with = render (true), without = render (false);
        CHECK (without.getNumSamples() == 48000 && with.getNumSamples() > 48000);        // no echo any more
        CHECK (same (peak (without, 0.2, 0.8, 48000), one));
        CHECK (d.fingerprint() == before && d.find ("echo")->flag ("on"));
    }
    {
        // given up in the middle
        RenderJob::Order o;
        o.items = { { "", "Mix", t.f.getChildFile ("Gone.wav") } };
        o.to = 300;
        bool told = false;
        {
            RenderJob job (engine, d, o, [&] (auto&) { told = true; });
            pumpUntil ({}, [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return false; }, 700);
        }
        CHECK (! told && ! t.f.getChildFile ("Gone.wav").existsAsFile());
        CHECK (engine.render (out, 1.5));
    }

    // the finished file
    const auto raw = t.f.getChildFile ("raw.wav");
    const auto make = [&] (double rate, double seconds, std::function<float (int, double)> f)
    {
        juce::AudioBuffer<float> b (2, juce::roundToInt (rate * seconds));
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (ch, i, f (ch, i / rate));
        raw.deleteFile();
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (raw), rate, 2, 32, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    };
    using namespace finish;
    // the reference of the standard: a 1 kHz sine at -23 dB on both sides is -23 LUFS
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        make (rate, 5, [] (int, double x) { return (float) (std::pow (10.0, -23.0 / 20) * std::sin (x * 1000 * juce::MathConstants<double>::twoPi)); });
        const auto m = measure (*reader (raw), false);
        CHECK (isNear (m.loudness, -23.0, 0.05) && isNear (m.peak, -23.0, 0.05) && isNear (m.truePeak, -23.0, 0.1) && isNear (m.seconds, 5, 0.001));
    }
    // between the samples it is louder: a quarter of the sample rate, half way between
    make (48000, 1, [] (int, double x) { return (float) (0.5 * std::sin (x * 12000 * juce::MathConstants<double>::twoPi + juce::MathConstants<double>::pi / 4)); });
    CHECK (isNear (measure (*reader (raw), false).peak, -9.03, 0.05) && isNear (measure (*reader (raw), false).truePeak, -6.02, 0.3));
    // pauses do not count
    make (48000, 20, [] (int, double x) { return x > 10 ? 0.0f : (float) (0.1 * std::sin (x * 1000 * juce::MathConstants<double>::twoPi)); });
    CHECK (isNear (measure (*reader (raw), false).loudness, -20.0, 0.2));

    make (48000, 3, [] (int ch, double x) { return (float) ((ch == 0 ? 0.25 : 0.125) * std::sin (x * 500 * juce::MathConstants<double>::twoPi)); });
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto open = [&] (const File& f) { return std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (f)); };
    const auto done = t.f.getChildFile ("done.wav");
    for (int bits : { 16, 24, 32 })
        for (auto f : { Format::wav, Format::flac })
        {
            if (f == Format::flac && bits == 32)
                continue;
            Settings s;
            s.format = f;
            s.bits = bits;
            const auto target = done.withFileExtension (s.extension());
            const auto r = write (raw, target, s, 48000 * 2);
            const auto got = open (target);
            CHECK (r.error.isEmpty() && ! r.clipped && got != nullptr && (int) got->bitsPerSample == bits && got->lengthInSamples == 96000 && got->numChannels == 2);
            juce::AudioBuffer<float> a (2, 96000), b (2, 96000);
            got->read (&a, 0, 96000, 0, true, true);
            reader (raw)->read (&b, 0, 96000, 0, true, true);
            float off = 0;
            for (int ch = 0; ch < 2; ++ch)
            {
                a.addFrom (ch, 0, b, ch, 0, 96000, -1.0f);
                off = juce::jmax (off, a.getMagnitude (ch, 0, 96000));
            }
            CHECK (off <= (bits == 16 ? 1.6f / 32768 : bits == 24 ? 0.6f / 8388608 : 0.0f));
            CHECK (bits != 16 || off > 0.6f / 32768);       // there is dither in it
        }
    {
        Settings s;
        s.level = Level::peak;
        s.target = -1;
        auto r = write (raw, done, s);
        CHECK (isNear (r.gain, 11.04, 0.1) && isNear (measure (*open (done), false).truePeak, -1.0, 0.05));
        s.level = Level::loudness;
        s.target = -20;
        r = write (raw, done, s);
        CHECK (! r.heldBack && isNear (measure (*open (done), false).loudness, -20, 0.05) && isNear (r.measured.loudness, -20, 0.01));
        s.target = -2;
        r = write (raw, done, s);
        CHECK (r.heldBack && isNear (measure (*open (done), false).truePeak, -1.0, 0.05));
        s.mono = true;
        s.level = Level::asIs;
        r = write (raw, done, s);
        CHECK (open (done)->numChannels == 1 && isNear (r.measured.peak, -14.54, 0.05));
        // stopped half way, nothing is left
        CHECK (write (raw, done, s, -1, [] (double x) { return x < 0.7; }).error.isNotEmpty() && ! done.existsAsFile());
        make (48000, 1, [] (int, double x) { return (float) (1.5 * std::sin (x * 500 * juce::MathConstants<double>::twoPi)); });
        CHECK (write (raw, done, {}).clipped);
        s = {};
        s.bits = 32;
        CHECK (! write (raw, done, s).clipped && isNear (open (done)->lengthInSamples, 48000, 0));
        make (48000, 1, [] (int, double) { return 0.0f; });
        s.level = Level::loudness;
        CHECK (write (raw, done, s).error.isEmpty() && write (raw, done, s).gain == 0);
    }
    // an MP3 as long as the song, and in the same place
    for (double rate : { 44100.0, 48000.0 })
    {
        make (rate, 3, [] (int ch, double x) { return x > 1 && x < 2 ? (float) ((ch == 0 ? 0.25 : 0.125) * std::sin (x * 500 * juce::MathConstants<double>::twoPi)) : 0.0f; });
        Settings s;
        s.format = Format::mp3;
        const auto target = t.f.getChildFile ("song" + String (rate) + s.extension());
        CHECK (write (raw, target, s).error.isEmpty() && isNear ((double) target.getSize(), 3 * 320000 / 8, 4000));
        const auto got = open (target);
        CHECK (got != nullptr && got->sampleRate == rate && got->numChannels == 2);
        if (const auto keep = juce::SystemStats::getEnvironmentVariable ("TORCH_MP3", {}); keep.isNotEmpty())
            target.copyFileTo (File (keep).getChildFile (target.getFileName()));
    }
}

/** Buses, sends, folders and the master, measured in what comes out. */
static void testMixing()
{
    TempFolder t;
    const auto tone = t.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (1, 44100 * 2);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.1f * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (tone), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    const auto file = String::repeatedString ("c", 64) + ".wav";
    EngineBridge engine ([&] (const String&) { return tone; }, false);
    Document d;
    const auto edit = [&] (Changes c) { d.apply (tx (std::move (c))); engine.sync (d); };
    const auto out = t.f.getChildFile ("out.wav");
    const auto level = [&] { CHECK (engine.render (out, 1.5)); return (double) peak (readWav (out), 0.3, 1.4); };
    const auto db = [] (double x) { return std::pow (10.0, x / 20); };
    const auto measure = [&] (double expected)
    {
        const auto got = level();
        const bool ok = isNear (got, expected, expected * 0.02 + 0.0005);
        if (! ok)
            std::cout << "level " << got << ", expected " << expected << std::endl;
        return ok;
    };

    // three tracks with the same tone; "one" is what a track alone gives
    for (auto* id : { "a", "b", "c" })
    {
        const String p = String ("p") + id;
        edit ({ Change::add (id, "track", { { "name", id }, { "kind", "audio" }, { "playlist", p }, { "order", (double) (id[0] - 'a') } }),
                Change::add (p, "playlist", { { "parent", id } }),
                Change::add (String ("clip") + id, "audio", { { "parent", p }, { "file", file }, { "start", 0 }, { "length", 2 }, { "source", 2 } }) });
    }
    engine.setSolo ({ "a" });
    const auto one = level();
    CHECK (one > 0.03);
    engine.setSolo ({});
    CHECK (measure (3 * one));

    // a folder: its fader, mute and inserts work on what is inside
    String folder;
    edit (edits::putInFolder (d, { "a", "b" }, "F", &folder));
    CHECK (measure (3 * one));
    edit ({ Change::set (folder, { { "volume", -6.0 } }) });
    CHECK (measure (one + 2 * one * db (-6)));
    edit ({ Change::set (folder, { { "mute", 1 } }) });
    CHECK (measure (one));
    edit ({ Change::set (folder, { { "mute", 0 }, { "volume", 0 } }), Change::set ("a", { { "mute", 1 } }) });
    CHECK (measure (2 * one));
    edit ({ Change::set ("a", { { "mute", 0 } }) });

    // a send, after and before the fader
    edit ({ Change::add ("aux", "track", { { "name", "Aux" }, { "kind", "aux" }, { "order", 10 } }) });
    String send;
    edit (edits::addSend (d, "c", "aux", &send));
    CHECK (measure (4 * one));
    edit ({ Change::set (send, { { "level", -12 } }) });
    CHECK (measure (3 * one + one * db (-12)));
    edit ({ Change::set ("c", { { "volume", -60 } }) });
    CHECK (measure (2 * one));
    edit ({ Change::set (send, { { "pre", 1 }, { "level", 0 } }) });
    CHECK (measure (3 * one));
    edit ({ Change::set ("c", { { "volume", 0 } }), Change::set (send, { { "pre", 0 } }) });
    CHECK (measure (4 * one));
    edit ({ Change::set (send, { { "on", 0 } }) });
    CHECK (measure (3 * one));
    edit ({ Change::set (send, { { "on", 1 } }) });

    // solo follows the way of the sound
    engine.setSolo ({ "c" });               CHECK (measure (2 * one));
    engine.setSolo ({ "aux" });             CHECK (measure (2 * one));
    engine.setSolo ({ "a" });               CHECK (measure (one));
    engine.setSolo ({ folder });            CHECK (measure (2 * one));
    engine.setSolo ({});
    edit ({ Change::set ("c", { { "mute", 1 } }) });
    CHECK (measure (2 * one));                 // a muted track is silent in its sends too
    edit ({ Change::set ("c", { { "mute", 0 } }) });

    // the automation of a send
    edit (automation::addPoint ({ send, "level" }, 0, automation::faderOf (-6), "q"));
    CHECK (measure (3 * one + one * db (-6)));
    edit ({ Change::del ("q") });
    CHECK (measure (4 * one));

    // an output past the folder, a bus behind a bus, and tracks that come and go before them in the engine's list
    edit ({ Change::set (folder, { { "volume", -60 } }) });
    CHECK (measure (2 * one));
    edit (edits::setOutput (d, "a", Document::masterId));
    CHECK (measure (3 * one));
    edit (edits::setOutput (d, "a", "aux"));
    edit ({ Change::set ("aux", { { "volume", -6 } }) });
    CHECK (measure (one + 2 * one * db (-6)));
    edit (edits::setOutput (d, "aux", folder));
    CHECK (measure (one));
    edit ({ Change::set (folder, { { "volume", 0 } }) });
    edit (edits::duplicateTracks (d, { "c" }));
    CHECK (measure (3 * one + 3 * one * db (-6)));     // b, c, copy; a and both sends through the aux
    edit (edits::deleteTracks (d, { "b", "c" }));
    CHECK (measure (one + 2 * one * db (-6)));

    // the master
    edit ({ Change::set (Document::masterId, { { "volume", -6 } }) });
    CHECK (measure ((one + 2 * one * db (-6)) * db (-6)));
    edit ({ Change::add ("mi", "insert", { { "parent", Document::masterId }, { "effect", "eq" }, { "p2", -20 }, { "p3", 440 } }) });
    CHECK (level() < (one + 2 * one * db (-6)) * db (-6) * 0.9);
    edit ({ Change::del ("mi") });

    // many effects in a row are all heard, the last one as well, on the master and on a track
    for (const String place : { String (Document::masterId), String ("a") })
    {
        const auto before = level();
        std::vector<String> many ((size_t) edits::maxInserts);
        for (auto& id : many)
            edit (edits::addInsert (d, place, "eq", &id));
        CHECK (edits::addInsert (d, place, "eq").empty());
        const auto flat = level();
        CHECK (isNear (flat, before, before * 0.05));
        edit ({ Change::set (many.back(), { { "p2", 0 }, { "p3", Effect::find ("eq")->knobs[3].toProportion (440) } }) });
        CHECK (level() < flat * 0.95);
        Changes gone;
        for (auto& id : many)
            gone.push_back (Change::del (id));
        edit (gone);
    }

    // one track alone: neither bus nor master
    CHECK (engine.render (out, 1.5, "a"));
    CHECK (isNear (peak (readWav (out), 0.3, 1.4), one, 0.002));
    CHECK (measure ((one + 2 * one * db (-6)) * db (-6)));
    edit (edits::deleteTracks (d, { folder, "aux" }));
    CHECK (measure (2 * one * db (-6)));

    // the same while playing, with meters
    juce::AudioBuffer<float> block (2, 512);
    juce::MidiBuffer midi;
    const auto run = [&] (int blocks)
    {
        float most = 0;
        for (int i = 0; i < blocks; ++i)
        {
            block.clear();
            engine.process (block, midi, 44100);
            if (i > blocks / 2)
                most = juce::jmax (most, block.getMagnitude (0, 512));
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        return (double) most;
    };
    run (4);
    edit ({ Change::add ("bus", "track", { { "name", "Bus" }, { "kind", "aux" }, { "volume", -6 } }), Change::set ("a", { { "output", "bus" } }) });
    engine.play (0);
    run (30);
    engine.getTrackLevel (Document::masterId);      // it has seen everything above, and the faders moving to their places
    CHECK (isNear (run (100), (one + one * db (-6)) * db (-6), 0.01));
    CHECK (isNear (engine.getTrackLevel ("bus"), juce::Decibels::gainToDecibels (one * db (-6)), 0.7));
    const auto atMaster = engine.getTrackLevel (Document::masterId);
    // a sine is 3 dB lower as RMS, on a track and on the master with its fader
    for (auto* id : { "bus", Document::masterId })
    {
        const auto expected = (std::string (id) == "bus" ? juce::Decibels::gainToDecibels (one * db (-6)) : (double) atMaster) - 3.01;
        CHECK (isNear (engine.getTrackRms (id), expected, 0.6));
    }
    CHECK (isNear (atMaster, juce::Decibels::gainToDecibels ((one + one * db (-6)) * db (-6)), 0.7));
    engine.stop();

    // a sound card with four outputs: a track that goes straight to the second pair passes the master
    {
        EngineBridge card ([&] (const String&) { return tone; }, false);
        Document e;
        for (auto* id : { "a", "b" })
        {
            const String p = String ("p") + id;
            e.apply (tx ({ Change::add (id, "track", { { "name", id }, { "kind", "audio" }, { "playlist", p } }),
                           Change::add (p, "playlist", { { "parent", id } }),
                           Change::add (String ("clip") + id, "audio", { { "parent", p }, { "file", file }, { "start", 0 }, { "length", 2 }, { "source", 2 } }) }));
        }
        juce::MidiBuffer none;
        juce::AudioBuffer<float> block (4, 441);
        const auto run = [&]
        {
            card.sync (e);
            card.stop();
            card.play (0);
            std::pair<float, float> loudest;
            for (int i = 0; i < 60; ++i)
            {
                block.clear();
                card.process (block, none, 44100);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (3);
                if (i > 30)
                {
                    loudest.first = juce::jmax (loudest.first, block.getMagnitude (0, 0, 441));
                    loudest.second = juce::jmax (loudest.second, block.getMagnitude (2, 0, 441));
                }
            }
            return loudest;
        };
        run();                  // the sound card only starts here
        const auto [both, nothing] = run();
        const auto outputs = card.getOutputs();
        CHECK (outputs.size() == 2 && outputs[0].name == "OUT 1+2" && outputs[1].name == "OUT 3+4");
        CHECK (both > 0.06f && nothing < 0.0001f);
        card.setOutputs ({ { "b", outputs.back().id } });
        const auto [left, right] = run();
        CHECK (isNear (left, both / 2, 0.003) && isNear (right, both / 2, 0.003));
        e.apply (tx ({ Change::set (Document::masterId, { { "volume", -60.0 } }) }));
        const auto [quiet, still] = run();
        CHECK (quiet < 0.001f && isNear (still, both / 2, 0.003));
        // the finished song does not depend on anybody's sound card
        e.apply (tx ({ Change::set (Document::masterId, { { "volume", 0.0 } }) }));
        card.sync (e);
        card.stop();
        CHECK (card.render (out, 1.5) && isNear (peak (readWav (out), 0.3, 1.4), both, 0.004));
        card.setOutputs ({ { "b", "gone" } });
        CHECK (isNear (run().first, both, 0.003));
        // the master on the other pair, and one track straight to the first one
        card.setOutputs ({ { Document::masterId, outputs.back().id } });
        const auto [none12, all34] = run();
        CHECK (none12 < 0.0001f && isNear (all34, both, 0.003) && card.getMasterOutput().id == outputs.back().id);
        card.sync (e);
        card.stop();
        CHECK (card.render (out, 1.5) && isNear (peak (readWav (out), 0.3, 1.4), both, 0.004));
        card.setOutputs ({ { Document::masterId, outputs.back().id }, { "b", outputs.front().id } });
        const auto [one, other] = run();
        CHECK (isNear (one, both / 2, 0.003) && isNear (other, both / 2, 0.003));
        card.setOutputs ({ { Document::masterId, "gone" } });
        CHECK (isNear (run().first, both, 0.003) && card.getMasterOutput().id == outputs.front().id);
    }
}

/** The click falls exactly on the beats, whatever the size of the pieces. */
static void testClick()
{
    const auto hits = [] (const juce::AudioBuffer<float>& b, float over)
    {
        std::vector<std::pair<int, float>> found;       // start, loudness
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > over && (found.empty() || i - found.back().first > 3000))
                found.push_back ({ i, b.getMagnitude (0, i, juce::jmin (600, b.getNumSamples() - i)) });
        return found;
    };
    const auto play = [&] (const ClickSettings& s, double bar, double from, double beats, int block)
    {
        Metronome m;
        m.prepare (48000);
        m.set (s, bar, 4, true);
        const auto perSample = 2.0 / 48000;     // 120 bpm
        juce::AudioBuffer<float> all (2, (int) (beats / perSample));
        all.clear();
        for (int at = 0; at < all.getNumSamples(); at += block)
            m.process (all, at, juce::jmin (block, all.getNumSamples() - at), from + at * perSample, perSample, true);
        return all;
    };

    ClickSettings s;
    s.beat = -12;
    s.between = -24;
    for (int block : { 64, 511, 4096 })
    {
        const auto h = hits (play (s, 4, 0, 8, block), 0.01f);
        CHECK (h.size() == 8);
        for (size_t i = 0; i < h.size(); ++i)
        {
            CHECK (std::abs (h[i].first - (int) i * 24000) < 20);
            CHECK ((h[i].second > 0.4f) == (i % 4 == 0));
        }
    }
    // starting between two beats, before the song, another bar than the project's, and divisions
    CHECK (std::abs (hits (play (s, 4, 0.5, 2, 512), 0.01f)[0].first - 12000) < 20);
    CHECK (hits (play (s, 4, -4, 4, 512), 0.01f)[0].second > 0.4f);
    s.beats = 3;
    {
        const auto h = hits (play (s, 4, 0, 6, 512), 0.01f);
        CHECK (h.size() == 6 && h[0].second > 0.4f && h[3].second > 0.4f && h[4].second < 0.4f);
    }
    s.division = 3;
    CHECK (hits (play (s, 4, 0, 4, 512), 0.005f).size() == 12);
    s.between = -60;
    CHECK (hits (play (s, 4, 0, 4, 512), 0.005f).size() == 4);
    // 7/8 as 2+2+3, with one beat left out
    s.beats = 7;
    s.division = 1;
    s.pattern = "2021201";
    {
        const auto h = hits (play (s, 4, 0, 7, 512), 0.01f);
        CHECK (h.size() == 5 && h[1].first > 47000 && h[1].second > 0.4f && h[2].second < 0.4f);
    }
    // the same as real eighths
    s.unit = 8;
    {
        const auto h = hits (play (s, 4, 0, 7, 512), 0.01f);
        CHECK (h.size() == 10 && std::abs (h[1].first - 24000) < 20 && std::abs (h[5].first - 84000) < 20);
    }
    s.volume = -60;
    CHECK (hits (play (s, 4, 0, 7, 512), 0.0001f).empty());

    // every sound is there, short, and different; own files work, missing ones fall back
    for (auto& n : ClickSounds::names())
        for (bool high : { false, true })
        {
            const auto b = ClickSounds::make (n, high, 44100);
            CHECK (b.getNumSamples() > 100 && b.getNumSamples() < 44100 / 2);
            CHECK (isNear (b.getMagnitude (0, b.getNumSamples()), 0.7, 0.01));
        }
    TempFolder t;
    const auto own = t.f.getChildFile ("own.wav");
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (own), 22050, 2, 16, {}, 0));
        juce::AudioBuffer<float> b (2, 2205);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 2205; ++i)
                b.setSample (c, i, 0.5f);
        w->writeFromAudioSampleBuffer (b, 0, 2205);
    }
    CHECK (std::abs (ClickSounds::make (own.getFullPathName(), false, 44100).getNumSamples() - 4410) < 3);
    ClickSettings gone;
    gone.sound = "/nowhere/x.wav";
    CHECK (hits (play (gone, 4, 0, 4, 512), 0.01f).size() == 4);
    CHECK (ClickSettings::fromVar (juce::JSON::parse (juce::JSON::toString (s.toVar()))) == s);
    CHECK (ClickSettings::fromVar ({}) == ClickSettings());

    // in the engine: heard while playing, even in an empty project, and never in an export
    EngineBridge engine ([] (const String&) { return juce::File(); }, false);
    Document d;
    engine.sync (d);
    juce::AudioBuffer<float> block (2, 512), all (2, 512 * 200);
    juce::MidiBuffer midi;
    const auto run = [&]
    {
        for (int i = 0; i < 200; ++i)
        {
            block.clear();
            engine.process (block, midi, 44100);
            for (int c = 0; c < 2; ++c)
                all.copyFrom (c, i * 512, block, c, 0, 512);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        return hits (all, 0.01f);
    };
    run();
    engine.setClick (true);
    engine.play (0);
    const auto h = run();
    CHECK (h.size() >= 4);
    for (size_t i = 1; i < h.size(); ++i)
        CHECK (std::abs (h[i].first - h[i - 1].first - 22050) < 30);
    engine.stop();
    const auto out = t.f.getChildFile ("out.wav");
    d.apply (tx (edits::addTrack (d, "midi", "M")));
    engine.sync (d);
    CHECK (! engine.render (out, 2) || peak (readWav (out), 0, 2) < 0.0001f);
}

static void testEngine()
{
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");

    // a two-second tone at half scale
    const auto source = s.folder.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> tone (1, 88200);
        for (int i = 0; i < tone.getNumSamples(); ++i)
            tone.setSample (0, i, 0.5f * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (source), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples());
    }

    auto engineFor = [] (Client& c) { return std::make_unique<EngineBridge> ([&c] (const String& n) { return c.files().fileFor (n); }, false); };
    auto ea = engineFor (*a), eb = engineFor (*b);
    a->onDocument = [&] (auto&) { ea->sync (a->document()); };
    b->onDocument = [&] (auto&) { eb->sync (b->document()); };
    b->onFile     = [&] (auto&) { eb->sync (b->document()); };

    String vox, keys;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &vox));
    b->perform (edits::addTrack (b->document(), "midi", "Keys", &keys));
    CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return a->document().tracks().size() == 2 && b->document().tracks().size() == 2; }));

    const auto file = a->addAudioFile (source);
    const auto first = a->document().activePlaylist (vox)->id;
    // clip on beat 2 = 1 s, length 2 s
    a->perform ({ Change::add ("c", "audio", { { "parent", first }, { "file", file }, { "start", 2 }, { "length", 2 }, { "source", 2 } }) });
    b->perform ({ Change::add ("m", "midi", { { "parent", keys }, { "start", 8 }, { "length", 4 } }),
                  Change::add ("n", "note", { { "parent", "m" }, { "start", 0 }, { "length", 1 }, { "pitch", 57 } }) });
    const auto settled = [&] { return a->getNumUnsent() + b->getNumUnsent() == 0 && b->files().isHere (file)
                                   && a->document() == b->document(); };
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));

    const auto wa = s.folder.f.getChildFile ("a.wav"), wb = s.folder.f.getChildFile ("b.wav");
    const auto compare = [&]
    {
        CHECK (ea->render (wa, 7));
        CHECK (eb->render (wb, 7));
        auto x = readWav (wa), y = readWav (wb);
        CHECK (x.getNumSamples() > 0 && x.getNumSamples() == y.getNumSamples());
        float difference = 0;
        for (int c = 0; c < juce::jmin (x.getNumChannels(), y.getNumChannels()); ++c)
            for (int i = 0; i < juce::jmin (x.getNumSamples(), y.getNumSamples()); ++i)
                difference = juce::jmax (difference, std::abs (x.getSample (c, i) - y.getSample (c, i)));
        std::cout << "render: " << x.getNumSamples() << " samples, largest difference between the two people " << difference << std::endl;
        CHECK (difference < 1.0e-4f);
        return x;
    };

    // The synth starts every note at a random phase, so its samples differ from render to render
    // even for one person. Compare the audio track by samples and the synth by level.
    CHECK (ea->render (wa, 7) && eb->render (wb, 7));
    CHECK (isNear (peak (readWav (wa), 4.05, 4.4), peak (readWav (wb), 4.05, 4.4), 0.05));
    CHECK (peak (readWav (wa), 4.05, 4.4) > 0.01f);
    ea->setSolo ({ vox });
    eb->setSolo ({ vox });

    auto mix = compare();
    CHECK (peak (mix, 0.0, 0.98) < 0.001f);         // silence before the clip
    CHECK (peak (mix, 1.1, 2.9) > 0.2f);            // the tone
    CHECK (peak (mix, 3.1, 3.95) < 0.001f);         // silence after it
    CHECK (peak (mix, 4.05, 4.4) < 0.001f);         // solo keeps the synth out
    ea->setSolo ({});
    eb->setSolo ({});

    // comp from another playlist, a fader, and a tempo change that moves everything
    a->perform (edits::newPlaylist (a->document(), vox));
    a->perform (edits::copyRangeToActive (a->document(), first, { 2, 3 }));
    b->perform ({ Change::set (keys, { { "mute", true } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    mix = compare();
    CHECK (peak (mix, 1.1, 1.95) < 0.001f);
    CHECK (peak (mix, 2.05, 2.95) > 0.2f);
    CHECK (peak (mix, 4.05, 4.4) < 0.001f);

    const auto loud = peak (mix, 2.1, 2.9);
    b->perform ({ Change::set (vox, { { "volume", -6 } }) });
    a->perform ({ Change::set (Document::projectId, { { "bpm", 60 } }) });
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    mix = compare();
    CHECK (peak (mix, 2.0, 3.9) < 0.001f);
    CHECK (isNear (peak (mix, 4.1, 4.9) / loud, 0.501, 0.02));

    // inserts sound the same on both sides
    for (auto& effect : Effect::all())
    {
        if (effect.instrument)
            continue;
        const auto dry = compare();
        String insert;
        a->perform (edits::addInsert (a->document(), vox, effect.id, &insert));
        if (String (effect.id) == "eq")
            a->perform ({ Change::set (insert, { { "p0", 1.0 }, { "p1", 1.0 } }) });    // +20 dB below 1 kHz
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        const auto wet = compare();
        float change = 0;
        for (int i = 0; i < juce::jmin (wet.getNumSamples(), dry.getNumSamples()); ++i)
            change = juce::jmax (change, std::abs (wet.getSample (0, i) - dry.getSample (0, i)));
        std::cout << effect.name << " changes the sound by up to " << change << std::endl;
        CHECK (change > 0.005f);

        b->perform ({ Change::set (insert, { { "on", false } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        const auto off = compare();
        CHECK (isNear (peak (off, 4.1, 4.9), peak (dry, 4.1, 4.9), 0.001));
        b->perform ({ Change::del (insert) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
    }
}

/** Every plugin of the pack that is on this computer, used by two people. */
/** Needs any plugin that speaks ARA and plays a file as it is. With JUCE's ARAPluginDemo it also checks edits. */
static void testAra()
{
    TempFolder lists;
    PluginLibrary library (lists.f.getChildFile ("plugins.xml"));
    library.scan();
    while (library.isScanning())
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    std::optional<PluginRef> demo;
    for (auto& i : library.all())
        if (i.ref.name == "ARA Demo")
            demo = i.ref;
    if (! demo)
    {
        std::cout << "  no ARA Demo here, nothing checked" << std::endl;
        return;
    }

    // On Linux, JUCE stumbles when the last VST3 goes away while a message for it is under way. So one stays.
    juce::AudioPluginFormatManager format;
    format.addFormat (new juce::VST3PluginFormat());
    String error;
    const auto stays = format.createPluginInstance (*library.find (*demo), 44100, 512, error);
    CHECK (stays != nullptr);

    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");
    const auto tone = s.folder.f.getChildFile ("tone.wav");
    {
        // louder in the second second
        juce::AudioBuffer<float> x (2, 88200);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 88200; ++i)
                x.setSample (c, i, (i < 44100 ? 0.1f : 0.4f) * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (tone), 44100, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (x, 0, 88200);
    }
    auto engineFor = [&library] (Client& c) { return std::make_unique<EngineBridge> ([&c] (const String& n) { return c.files().fileFor (n); }, false, &library); };
    auto ea = engineFor (*a), eb = engineFor (*b);
    a->onDocument = [&] (auto&) { ea->sync (a->document()); };
    b->onDocument = [&] (auto&) { eb->sync (b->document()); };
    a->onFile     = [&] (auto&) { ea->sync (a->document()); };
    b->onFile     = [&] (auto&) { eb->sync (b->document()); };

    String vox;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &vox));
    const auto file = a->addAudioFile (tone);
    const auto list = a->document().activePlaylist (vox)->id;
    // one file, two clips; at 120 bpm four beats are two seconds
    a->perform ({ Change::add ("c1", "audio", { { "parent", list }, { "file", file }, { "start", 0 }, { "length", 1 }, { "source", 2 } }),
                  Change::add ("c2", "audio", { { "parent", list }, { "file", file }, { "start", 4 }, { "length", 1 }, { "offset", 1 }, { "source", 2 } }) });
    const auto settled = [&]
    {
        if (a->getNumUnsent() + b->getNumUnsent() != 0 || ! b->files().isHere (file) || ! (a->document() == b->document()))
            return false;
        for (auto* i : a->document().insertsOf (vox))
            if (const auto f = i->str ("state"); f.isNotEmpty() && ! (a->files().isHere (f) && b->files().isHere (f)))
                return false;
        return true;
    };
    const auto settle = [&]
    {
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        ea->sync (a->document());
        eb->sync (b->document());
    };
    settle();

    const auto out = s.folder.f.getChildFile ("out.wav");
    // half-second windows, so that clip edges are not in them
    const auto levels = [&] (EngineBridge& e)
    {
        std::vector<double> l;
        CHECK (e.render (out, 5));
        const auto w = readWav (out);
        for (double t : { 0.5, 1.5, 2.5, 3.5, 4.5 })
            l.push_back (peak (w, t - 0.25, t + 0.25));
        return l;
    };
    const auto near = [] (const std::vector<double>& x, const std::vector<double>& y)
    {
        bool ok = true;
        for (size_t i = 0; i < x.size(); ++i)
            ok = ok && isNear (x[i], y[i], 0.012);
        if (! ok)
            for (size_t i = 0; i < x.size(); ++i)
                std::cout << "  level " << x[i] << ", expected " << y[i] << std::endl;
        return ok;
    };
    const auto plain = levels (*ea);
    CHECK (near (plain, { 0.1, 0, 0.4, 0, 0 }));

    // the plugin plays the clips itself, at their places
    String insert;
    a->perform (edits::addInsert (a->document(), vox, demo->toString(), &insert));
    settle();
    CHECK (ea->isAra (insert) && eb->isAra (insert));
    CHECK (near (levels (*ea), plain) && near (levels (*eb), plain));

    // clips are moved, trimmed, turned down; a new one comes
    a->perform ({ Change::set ("c1", { { "start", 6 } }), Change::set ("c2", { { "gain", -6.0206 } }) });
    a->perform ({ Change::add ("c3", "audio", { { "parent", list }, { "file", file }, { "start", 0 }, { "length", 1 }, { "source", 2 } }) });
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.2, 0.1, 0 }) && near (levels (*eb), { 0.1, 0, 0.2, 0.1, 0 }));

    // the equaliser of a clip works here as well: the tone has 440 Hz
    a->perform ({ Change::set ("c2", { { "eq", "1;0 80 0 0.7;1 120 0 0.7;1 440 12.04 1;1 2500 0 1;1 8000 0 0.7;0 14000 0 0.7" } }) });
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.8, 0.1, 0 }) && near (levels (*eb), { 0.1, 0, 0.8, 0.1, 0 }));
    a->perform ({ Change::set ("c2", { { "eq", "" } }) });
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.2, 0.1, 0 }));

    // an edit in the plugin counts for the whole file and arrives on the other side
    const auto edit = [&] (Client& c, EngineBridge& e)
    {
        File ("/tmp/torch-ara-dim").create();
        const auto state = e.takeChangedState (insert);
        CHECK (! state.isEmpty() && ! File ("/tmp/torch-ara-dim").exists());
        const auto name = c.addState (state);
        e.stateShared (insert, name);
        c.perform ({ Change::set (insert, { { "state", name } }) });
    };
    pumpUntil ({ a.get(), b.get() }, [] { return false; }, 1700);       // so long everything counts as getting ready
    ea->takeChangedState (insert);
    eb->takeChangedState (insert);
    edit (*a, *ea);
    settle();
    const std::vector<double> dimmed { 0.025, 0, 0.05, 0.025, 0 };
    CHECK (near (levels (*ea), dimmed) && near (levels (*eb), dimmed));
    CHECK (eb->takeChangedState (insert).isEmpty());        // nothing goes back

    // it stays when clips are cut, and also in a song that is opened anew
    a->perform (edits::split (a->document(), "c1", 6.5));
    a->perform ({ Change::add ("c4", "audio", { { "parent", list }, { "file", file }, { "start", 8 }, { "length", 1 }, { "source", 2 } }) });
    settle();
    const std::vector<double> five { 0.025, 0, 0.05, 0.025, 0.025 };
    CHECK (near (levels (*ea), five));
    {
        auto fresh = engineFor (*b);
        fresh->sync (b->document());
        CHECK (near (levels (*fresh), five));
    }

    // undo of the edit
    a->undo();
    a->undo();
    a->undo();
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.2, 0.1, 0 }) && near (levels (*eb), { 0.1, 0, 0.2, 0.1, 0 }));

    // an effect behind it, although it is in the first slot of the song; and switched off, the track plays as usual
    String gain;
    a->perform (edits::addInsert (a->document(), vox, "eq", &gain));
    a->perform ({ Change::set (gain, { { "order", -1.0 } }) });
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.2, 0.1, 0 }));
    a->perform ({ Change::set (insert, { { "on", false } }) });
    settle();
    CHECK (near (levels (*ea), { 0.1, 0, 0.2, 0.1, 0 }));

    // clips that cross into each other are not heard twice
    a->perform ({ Change::set (insert, { { "on", true } }), Change::set ("c2", { { "gain", 0 }, { "start", 0 }, { "offset", 0 } }) });
    settle();
    CHECK (levels (*ea)[0] < 0.11);

    // and away with it
    a->perform ({ Change::del (insert) });
    settle();
    CHECK (! ea->isAra (insert));
    levels (*ea);
    b->perform (edits::deleteTracks (b->document(), { vox }));
    settle();
}

/** Settings of a VST2 in the VST3 on this computer. TORCH_VST2 is a REAPER project with VST2 plugins, and the values their knobs should have. */
static void testCarryOver()
{
    // the envelope is what Steinberg's own code writes: here as Tunefish has it
    juce::MemoryBlock block ("settings", 8);
    const auto e = CarryOver::envelope (block, 0x54667334, {});
    CHECK (e.getSize() == 16 + 8 + 152 + 8 && std::memcmp (e.getData(), "VstW\0\0\0\x08\0\0\0\x01\0\0\0\0CcnK\0\0\0\xa0" "FBCh\0\0\0\x02Tfs4", 36) == 0);
    CHECK (CarryOver::envelope (block, 1, e) == e);
    {
        const juce::MemoryBlock preset (juce::addBytesToPointer (e.getData(), 16), e.getSize() - 16);
        const auto old = ImportedProject::Vst2State::fromPreset (preset);
        CHECK (old.block == block && old.id == 0x54667334 && old.knobs.empty());
        auto broken = preset;
        broken.setSize (100);
        CHECK (ImportedProject::Vst2State::fromPreset (broken).isEmpty() && ImportedProject::Vst2State::fromPreset ({}).isEmpty());
    }

    TempFolder t;
    PluginLibrary library (t.f.getChildFile ("plugins.xml"));
    library.scan();
    while (library.isScanning())
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

    // Most VST2 and VST3 plugins write the same block. So the block of a VST3 with turned knobs stands for an old one here.
    juce::VST3PluginFormat format;
    std::vector<CarryOver::Order> orders;
    std::vector<juce::MemoryBlock> wanted;
    juce::Random random (4);
    for (auto& item : library.all())
    {
        const auto description = library.find (item.ref);
        String error;
        const auto one = format.createInstanceFromDescription (*description, 48000, 512, error);
        if (one == nullptr)
            continue;
        one->prepareToPlay (48000, 512);
        juce::AudioBuffer<float> b (juce::jmax (2, one->getTotalNumInputChannels(), one->getTotalNumOutputChannels()), 512);
        juce::MidiBuffer midi;
        const auto settle = [&] { for (int i = 0; i < 4; ++i) { b.clear(); one->processBlock (b, midi); juce::MessageManager::getInstance()->runDispatchLoopUntil (5); } };
        const auto component = [&]
        {
            juce::MemoryBlock all, c;
            one->getStateInformation (all);
            if (const auto xml = juce::AudioProcessor::getXmlFromBinary (all.getData(), (int) all.getSize()))
                if (auto* x = xml->getChildByName ("IComponent"))
                    c.fromBase64Encoding (x->getAllSubText());
            return c;
        };
        settle();
        const auto before = component();
        int turned = 0;
        for (auto* p : one->getParameters())
            if (EngineBridge::isKnob (*p) && p != one->getBypassParameter() && ! p->isDiscrete() && ! p->isBoolean() && turned < 6)
            {
                p->setValue (random.nextFloat());
                ++turned;
            }
        settle();
        if (component() == before)
            continue;
        orders.push_back ({ *description, { 1, component(), {} }, {}, {} });
        wanted.push_back (component());
    }
    const auto carry = [] (std::vector<CarryOver::Order> o)
    {
        const auto all = o.size();
        std::vector<CarryOver::Order> out;
        bool ready = o.empty();
        int told = 0;
        CarryOver c (std::move (o), [&] (int, int) { ++told; }, [&] (auto& r) { out = std::move (r); ready = true; });
        const auto start = monotonicMs();
        while (! ready && monotonicMs() - start < 120000)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (ready && out.size() == all && told == (int) all);
        return out;
    };
    if (! orders.empty())
    {
        const auto out = carry (orders);
        for (size_t i = 0; i < out.size(); ++i)
        {
            std::cout << out[i].plugin.name << (out[i].state.isEmpty() ? ": did not take its settings" : ": ok") << std::endl;
            CHECK (! out[i].state.isEmpty() && ! out[i].knobs.empty() && out[i].knobs[0].id.isNotEmpty());
        }
    }

    // only the names of the knobs
    if (! library.all().empty())
    {
        const auto one = library.find (library.all().front().ref);
        const auto asked = carry ({ { *one, {}, {}, {} } });
        CHECK (asked.size() == 1 && asked[0].state.isEmpty() && ! asked[0].knobs.empty());
    }

    const File song (juce::SystemStats::getEnvironmentVariable ("TORCH_VST2", {}));
    if (! song.existsAsFile())
        return;
    ImportedProject p;
    CHECK (ImportedProject::read (song, p));
    orders.clear();
    for (auto& track : p.tracks)
        for (auto& x : track.plugins)
            for (auto& item : library.all())
                if (ImportedProject::Plugin::isSameName (item.ref.name, x.name))
                    orders.push_back ({ *library.find (item.ref), x.old, {}, {} });
    CHECK (! orders.empty());
    for (auto& o : carry (orders))
    {
        String error;
        const auto one = format.createInstanceFromDescription (o.plugin, 48000, 512, error);
        one->prepareToPlay (48000, 512);
        one->setStateInformation (o.state.getData(), (int) o.state.getSize());
        std::cout << "VST3 " << o.plugin.name << "|" << (o.state.isEmpty() ? "nothing" : "") << "|";
        for (auto* k : one->getParameters())
            std::cout << k->getName (64) << "=" << String (k->getValue(), 3) << ";";
        std::cout << std::endl;
        CHECK (! o.state.isEmpty());
    }
}

/** The plugins on this computer, as if REAPER had saved them: turned knobs have to arrive in another copy of the plugin. */
static void testReaperReal()
{
    TempFolder t;
    PluginLibrary library (t.f.getChildFile ("plugins.xml"));
    library.scan();
    while (library.isScanning())
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

    juce::VST3PluginFormat format;
    for (auto& item : library.all())
    {
        const auto description = library.find (item.ref);
        String error;
        const auto one = format.createInstanceFromDescription (*description, 48000, 512, error), other = format.createInstanceFromDescription (*description, 48000, 512, error);
        CHECK (one != nullptr && other != nullptr);
        if (one == nullptr || other == nullptr)
            continue;
        for (auto& p : { one.get(), other.get() })
            p->prepareToPlay (48000, 512);
        const auto run = [] (juce::AudioPluginInstance& p)
        {
            juce::AudioBuffer<float> b (juce::jmax (2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), 512);
            juce::MidiBuffer midi;
            for (int i = 0; i < 4; ++i)
            {
                b.clear();
                p.processBlock (b, midi);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }
        };
        int turned = 0;
        juce::Random random (9);
        std::vector<int> knobs;
        for (auto* p : one->getParameters())
            if (EngineBridge::isKnob (*p) && ! p->isDiscrete() && ! p->isBoolean() && turned < 6)
            {
                p->setValue (random.nextFloat());
                knobs.push_back (p->getParameterIndex());
                ++turned;
            }
        run (*one);

        juce::MemoryBlock saved, component, controller;
        one->getStateInformation (saved);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
        CHECK (xml != nullptr);
        if (xml == nullptr)
            continue;
        if (auto* x = xml->getChildByName ("IComponent"))       component.fromBase64Encoding (x->getAllSubText());
        if (auto* x = xml->getChildByName ("IEditController"))  controller.fromBase64Encoding (x->getAllSubText());

        const auto rpp = t.f.getChildFile ("song.rpp");
        rpp.replaceWithText ("<REAPER_PROJECT 0.1\n<TRACK\n<FXCHAIN\nBYPASS 0 0 0\n<VST \"VST3: " + item.ref.name + " (" + item.maker + ")\" x.vst3 0 \"\" 1{00000000000000000000000000000000} \"\"\n"
                             + reaperState (component, controller) + ">\n>\n>\n>\n");
        ImportedProject p;
        CHECK (ImportedProject::read (rpp, p) && p.tracks.size() == 1 && p.tracks[0].plugins.size() == 1 && p.tracks[0].plugins[0].readable);
        const auto& x = p.tracks[0].plugins[0];
        CHECK (x.name == item.ref.name && x.component == component && x.controller == controller);
        const auto state = vst3State (x.component, x.controller);
        other->setStateInformation (state.getData(), (int) state.getSize());
        run (*other);
        float worst = 0;
        for (auto k : knobs)
            worst = juce::jmax (worst, std::abs (one->getParameters()[k]->getValue() - other->getParameters()[k]->getValue()));
        std::cout << item.ref.name << ": " << turned << " knobs, " << component.getSize() << " bytes, off by " << worst << std::endl;
        CHECK (worst < 0.02f);

        if (item.ref.instrument)
            continue;                   // it would need a MIDI track
        // and the same through the whole program: import, document, engine
        const auto file = t.f.getChildFile ("plugin.state");
        file.replaceWithData (state.getData(), state.getSize());
        const auto shared = juce::String::repeatedString ("ab", 32) + ".state";
        Document d;
        ImportedProject::Places places;
        d.apply (tx (p.tracksFor (d, places, [&] (auto&) { return ImportedProject::Insert { item.ref.toString(), shared, {} }; })));
        EngineBridge bridge ([&] (const String& n) { return n == shared ? file : File(); }, false, &library);
        bridge.sync (d);
        const auto insert = d.insertsOf (d.tracks()[0]->id)[0]->id;
        auto* live = bridge.pluginFor (insert);
        CHECK (live != nullptr);
        if (live == nullptr)
            continue;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        bridge.sync (d);
        worst = 0;
        for (auto k : knobs)
            worst = juce::jmax (worst, std::abs (one->getParameters()[k]->getValue() - live->getParameters()[k]->getValue()));
        std::cout << "  in the engine off by " << worst << std::endl;
        CHECK (worst < 0.02f);
        if (knobs.size() < 2)
            continue;

        // One knob is turned, and somebody who opens the song later has a newer state: the others stay as they came.
        const auto valueOf = [&] (EngineBridge& e, int k) { return e.pluginFor (insert)->getParameters()[k]->getValue(); };
        const auto wantedOf = [&] (int k) { return one->getParameters()[k]->getValue(); };
        const auto key = [&] (int k) { return dynamic_cast<juce::HostedAudioProcessorParameter*> (live->getParameters()[k])->getParameterID(); };
        const auto to = wantedOf (knobs[0]) > 0.5f ? 0.2f : 0.8f;
        const auto turn = edits::setParam (d, insert, key (knobs[0]), to);
        d.apply (tx ({ turn }));
        bridge.sync (d);
        juce::MemoryBlock later;
        live->getStateInformation (later);
        const auto newer = juce::String::repeatedString ("cd", 32) + ".state";
        const auto newerFile = t.f.getChildFile ("newer.state");
        newerFile.replaceWithData (later.getData(), later.getSize());
        d.apply (tx ({ Change::set (insert, { { "state", newer } }) }));
        bool arrived = false;
        EngineBridge second ([&] (const String& n) { return n == newer ? newerFile : n == shared && arrived ? file : File(); }, false, &library);
        second.sync (d);
        arrived = true;             // on a colleague's computer one file comes after the other
        second.sync (d);
        CHECK (std::abs (valueOf (second, knobs[0]) - to) < 0.02f && std::abs (valueOf (second, knobs[1]) - wantedOf (knobs[1])) < 0.02f);
        // and without the turned knob it is where it came
        d.apply (tx ({ Change::del (turn.id) }));
        second.sync (d);
        CHECK (std::abs (valueOf (second, knobs[0]) - wantedOf (knobs[0])) < 0.02f && std::abs (valueOf (second, knobs[1]) - wantedOf (knobs[1])) < 0.02f);
    }
}

static void testPlugins()
{
    // the search runs this program again for each file, see main()
    const auto listFile = juce::SystemStats::getEnvironmentVariable ("TORCH_PLUGIN_LIST", {});
    TempFolder lists;
    PluginLibrary library (listFile.isNotEmpty() ? File (listFile) : lists.f.getChildFile ("plugins.xml"));
    library.scan();
    while (library.isScanning())
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    {
        // what was found is remembered, and nothing is opened a second time
        PluginLibrary again (listFile.isNotEmpty() ? File (listFile) : lists.f.getChildFile ("plugins.xml"));
        CHECK (again.all().size() == library.all().size());
        const auto start = monotonicMs();
        again.scan();
        while (again.isScanning())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        CHECK (monotonicMs() - start < 1000);
    }

    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");
    const auto source = s.folder.f.getChildFile ("noise.wav");
    {
        juce::Random random (1);
        juce::AudioBuffer<float> noise (2, 88200);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < noise.getNumSamples(); ++i)
                noise.setSample (c, i, (i % 11025 < 4000 ? 0.4f : 0.02f) * (random.nextFloat() * 2 - 1));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (source), 44100, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (noise, 0, noise.getNumSamples());
    }

    auto engineFor = [&library] (Client& c) { return std::make_unique<EngineBridge> ([&c] (const String& n) { return c.files().fileFor (n); }, false, &library); };
    auto ea = engineFor (*a), eb = engineFor (*b);
    a->onDocument = [&] (auto&) { ea->sync (a->document()); };
    b->onDocument = [&] (auto&) { eb->sync (b->document()); };
    a->onFile     = [&] (auto&) { ea->sync (a->document()); };
    b->onFile     = [&] (auto&) { eb->sync (b->document()); };

    String vox, keys;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &vox));
    a->perform (edits::addTrack (a->document(), "midi", "Keys", &keys));
    const auto file = a->addAudioFile (source);
    a->perform ({ Change::add ("c", "audio", { { "parent", a->document().activePlaylist (vox)->id }, { "file", file }, { "length", 2 }, { "source", 2 } }),
                  Change::add ("m", "midi", { { "parent", keys }, { "length", 8 } }),
                  Change::add ("n", "note", { { "parent", "m" }, { "length", 3 }, { "pitch", 57 } }) });
    const auto settled = [&] { return a->getNumUnsent() + b->getNumUnsent() == 0 && b->files().isHere (file) && a->document() == b->document(); };
    CHECK (pumpUntil ({ a.get(), b.get() }, settled));

    const auto valuesOf = [] (juce::AudioPluginInstance& p)
    {
        std::vector<float> v;
        for (auto* x : p.getParameters())
            v.push_back (EngineBridge::isKnob (*x) ? x->getValue() : 0.0f);        // the others are meters and the like
        return v;
    };
    const auto distance = [] (const std::vector<float>& x, const std::vector<float>& y)
    {
        float d = x.size() == y.size() ? 0.0f : 1.0f;
        for (size_t i = 0; i < juce::jmin (x.size(), y.size()); ++i)
        {
            d = juce::jmax (d, std::abs (x[i] - y[i]));
        }
        return d;
    };
    const auto wait = [&] (int ms)
    {
        const auto end = monotonicMs() + ms;
        pumpUntil ({ a.get(), b.get() }, [&]
        {
            // many plugins take a new setting over only while sound runs through them
            for (auto* e : { ea.get(), eb.get() })
            {
                juce::AudioBuffer<float> io (2, 512);
                juce::MidiBuffer midi;
                io.clear();
                e->process (io, midi, 44100);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            return monotonicMs() > end;
        });
    };

    /** What the plugin's window does ten times a second. */
    const auto share = [&] (Client& c, EngineBridge& e, const String& id, const String& gesture)
    {
        Changes changes;
        for (auto& [key, value] : e.takeTurnedKnobs (id))
            changes.push_back (edits::setParam (c.document(), id, key, value));
        if (! changes.empty())
            c.perform (changes, gesture);
        const auto state = e.takeChangedState (id);
        if (state.isEmpty())
            return false;
        const auto name = c.addState (state);
        e.stateShared (id, name);
        c.perform ({ Change::set (id, { { "state", name } }) }, gesture);
        return true;
    };

    const auto only = juce::SystemStats::getEnvironmentVariable ("TORCH_ONLY", {});
    const bool display = juce::SystemStats::getEnvironmentVariable ("DISPLAY", {}).isNotEmpty() || juce::SystemStats::getOperatingSystemType() != juce::SystemStats::Linux;
    int tried = 0;
    for (auto& [plugin, maker, kind] : library.all())
    {
        if (only.isNotEmpty() && only != plugin.name)
            continue;
        ++tried;
        const int before = failures;
        const auto track = plugin.instrument ? keys : vox;
        String id;
        a->perform (edits::addInsert (a->document(), track, plugin.toString(), &id));
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        auto* pa = ea->pluginFor (id);
        auto* pb = eb->pluginFor (id);
        CHECK (pa != nullptr && pb != nullptr);
        if (pa == nullptr || pb == nullptr)
            continue;
        wait (100);

        wait (300);
        ea->takeChangedState (id);          // as when its window opens
        eb->takeChangedState (id);
        wait (1500);
        // left alone, it has nothing to share
        CHECK (ea->takeTurnedKnobs (id).empty());
        CHECK (ea->takeChangedState (id).isEmpty());
        CHECK (distance (valuesOf (*pa), valuesOf (*pb)) < 1.0e-5f);
        const auto initial = valuesOf (*pa);
        CHECK (ea->delayOf (id) == pa->getLatencySamples() && ea->delayOf ("nothing") == 0);
        if (ea->delayOf (id) > 0)
            std::cout << plugin.name << ": delays " << ea->delayOf (id) << " samples" << std::endl;

        // Anna turns some knobs, Boris then another one
        juce::Array<juce::AudioProcessorParameter*> knobs;
        for (auto* p : pa->getParameters())
            if (p->isAutomatable() && EngineBridge::isKnob (*p) && ! p->getName (64).containsIgnoreCase ("bypass")
                && p->getName (64) != "Source")     // NeuroGrain would listen to an empty input and be silent
                knobs.add (p);
        if (knobs.size() < 2)
        {
            std::cout << plugin.name << ": no knobs" << std::endl;
            a->perform ({ Change::del (id) });
            continue;
        }
        const auto turn = [] (juce::AudioProcessorParameter& p) { p.setValueNotifyingHost (p.getValue() < 0.5f ? 0.8f : 0.2f); };
        for (int i = 0; i < juce::jmin (6, knobs.size() - 1); ++i)
            turn (*knobs[i]);
        wait (100);
        bool stateAfterKnobs = share (*a, *ea, id, "g" + id);
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        wait (100);
        stateAfterKnobs = share (*a, *ea, id, "g" + id) || stateAfterKnobs;
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        wait (100);
        const auto together = distance (valuesOf (*pa), valuesOf (*pb));
        CHECK (together < 0.002f);
        CHECK (distance (valuesOf (*pa), initial) > 0.05f);
        CHECK (eb->takeTurnedKnobs (id).empty());       // what came from Anna is not sent back

        const auto last = knobs.getLast()->getParameterIndex();
        turn (*pb->getParameters()[last]);
        wait (100);
        share (*b, *eb, id, "b" + id);
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        wait (100);
        CHECK (distance (valuesOf (*pa), valuesOf (*pb)) < 0.002f);

        wait (700);         // Boris's knob has settled in Anna's plugin
        ea->takeChangedState (id);

        // something that is not a knob: the name of the preset
        juce::MemoryBlock chunk;
        pa->getStateInformation (chunk);
        const auto withPreset = [&] (const juce::MemoryBlock& from, const String& name)
        {
            auto outer = juce::AudioProcessor::getXmlFromBinary (from.getData(), (int) from.getSize());
            auto* component = outer->getChildByName ("IComponent");
            juce::MemoryBlock inside, changed;
            inside.fromBase64Encoding (component->getAllSubText());
            auto state = juce::AudioProcessor::getXmlFromBinary (inside.getData(), (int) inside.getSize());
            state->setAttribute (state->hasAttribute ("presetName") ? "presetName" : "preset", name);
            if (state->hasAttribute ("filePath"))       // NeuroGrain is silent until it has a file
                state->setAttribute ("filePath", source.getFullPathName());
            juce::AudioProcessor::copyXmlToBinary (*state, changed);
            component->deleteAllTextElements();
            component->addTextElement (changed.toBase64Encoding());
            juce::MemoryBlock out;
            juce::AudioProcessor::copyXmlToBinary (*outer, out);
            return out;
        };
        bool readable = false;
        stateWithoutKnobs (chunk, &readable);
        if (readable)
        {
            const auto preset = withPreset (chunk, "Test Preset");
            pa->setStateInformation (preset.getData(), (int) preset.getSize());
            wait (100);
            CHECK (share (*a, *ea, id, "p" + id));
        }
        else
        {
            // another kind of state: all that can be seen from outside is that it differs
            for (int i = 0; i < juce::jmin (6, knobs.size() - 1); ++i)
                turn (*knobs[i]);
            for (int i = 0; i < 3; ++i)     // one knob can move others a little later
            {
                wait (100);
                share (*a, *ea, id, "p" + id);
            }
        }
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return settled() && b->files().isHere (b->document().find (id)->str ("state")); }));
        wait (100);
        juce::MemoryBlock theirs;
        pb->getStateInformation (theirs);
        pa->getStateInformation (chunk);
        CHECK (! readable || stateWithoutKnobs (theirs) == stateWithoutKnobs (chunk));
        CHECK (distance (valuesOf (*pa), valuesOf (*pb)) < 0.002f);
        CHECK (eb->takeChangedState (id).isEmpty());

        // somebody who joins now hears the same settings
        {
            auto c = s.join ("Clara");
            auto ec = engineFor (*c);
            
            CHECK (pumpUntil ({ c.get() }, [&] { return c->files().isHere (c->document().find (id)->str ("state")); }));
            ec->sync (c->document());
            juce::MemoryBlock hers;
            if (auto* p = ec->pluginFor (id))
                p->getStateInformation (hers);
            CHECK (! readable || stateWithoutKnobs (hers) == stateWithoutKnobs (chunk));
            CHECK (ec->pluginFor (id) != nullptr && distance (valuesOf (*ec->pluginFor (id)), valuesOf (*pa)) < 0.002f);
        }

        // it does something to the sound, and both hear about the same
        ea->setSolo ({ track });
        eb->setSolo ({ track });
        const auto wa = s.folder.f.getChildFile ("a.wav"), wb = s.folder.f.getChildFile ("b.wav");
        CHECK (ea->render (wa, 2) && eb->render (wb, 2));
        const auto x = readWav (wa), y = readWav (wb);
        const auto level = [] (const juce::AudioBuffer<float>& w) { return w.getNumSamples() > 0 ? w.getRMSLevel (0, 0, w.getNumSamples()) : 0.0f; };
        float difference = 0;
        for (int i = 0; i < juce::jmin (x.getNumSamples(), y.getNumSamples()); ++i)
            difference = juce::jmax (difference, std::abs (x.getSample (0, i) - y.getSample (0, i)));

        CHECK ((level (x) > 1.0e-5f || ! readable) && std::abs (level (x) - level (y)) <= 0.2f * level (x));

        // the finished sound for somebody who has no plugins at all
        if (level (x) > 1.0e-4f)
        {
            const auto track = a->document().find (id)->parent();
            const auto part = freeze::only (a->document(), track);
            bool finished = false;
            File result;
            TrackFreezer freezer (part, 44100, &library, [&] (const String& n) { return a->files().fileFor (n); }, [&] (File f) { result = f; finished = true; });
            CHECK (pumpUntil ({ a.get(), b.get() }, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return finished; }, 60000));
            auto alone = a->document();
            const auto shared = a->addAudioFile (result);
            alone.apply ({ "freeze", "Anna", { freeze::result (part, track, shared, readWav (result).getNumSamples() / 44100.0) } });
            result.deleteFile();
            EngineBridge without ([&] (const String& n) { return a->files().fileFor (n); }, false);
            without.setSolo ({ track });
            without.sync (alone);
            CHECK (without.isFrozen (track));
            const auto wc = s.folder.f.getChildFile ("c.wav");
            CHECK (without.render (wc, 2));
            const auto finishedLevel = level (readWav (wc));
            std::cout << "  frozen: level " << finishedLevel << " for " << level (x) << std::endl;
            CHECK (std::abs (finishedLevel - level (x)) <= 0.2f * level (x));
        }

        // a line for one knob: both plugins follow it, and it is nobody's edit
        const automation::Target line { id, eb->knobsOf (id).front().first };
        const auto lineKnob = [&] (juce::AudioPluginInstance& p) { for (auto* x : p.getParameters()) if (auto* h = dynamic_cast<juce::HostedAudioProcessorParameter*> (x); h != nullptr && h->getParameterID() == line.key) return x->getValue(); return -1.0f; };
        const auto resting = lineKnob (*pa);
        // some plugins note what they hear in their state (NeuroTrig keeps the hits it found)
        ea->takeChangedState (id);
        ea->play (0);
        wait (400);
        ea->stop();
        const bool takesNotes = ! ea->takeChangedState (id).isEmpty();
        a->perform (automation::addPoint (line, 0, 0.1, id + "1"), "line" + id);
        a->perform (automation::addPoint (line, 1, 0.1, id + "2"), "line" + id);
        a->perform (automation::addPoint (line, 1.01, 0.9, id + "3"), "line" + id);
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        for (auto* e : { ea.get(), eb.get() })
            e->play (0);
        wait (200);
        const auto low = std::pair { lineKnob (*pa), lineKnob (*pb) };
        for (auto* e : { ea.get(), eb.get() })
            e->play (4);
        wait (200);
        const auto high = std::pair { lineKnob (*pa), lineKnob (*pb) };
        CHECK (low.first == low.second && high.first == high.second && low.first <= 0.3f && high.first >= 0.7f);
        CHECK (ea->takeTurnedKnobs (id).empty() || ! readable);
        CHECK (ea->takeChangedState (id).isEmpty() || takesNotes);
        ea->stop();
        eb->stop();
        a->undo();
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        wait (100);
        CHECK (std::abs (lineKnob (*pa) - resting) < 0.002f);

        // Anna takes back her preset, her knobs, and finally the plugin
        a->undo();
        CHECK (a->document().find (id)->str ("state").isEmpty() || stateAfterKnobs);
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        a->undo();
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        wait (100);
        CHECK (distance (valuesOf (*pa), valuesOf (*pb)) < 0.002f);
        auto undone = valuesOf (*pa);
        undone[(size_t) last] = initial[(size_t) last];         // Boris's knob stays where he put it
        for (size_t i = 0; i < undone.size(); ++i)
            if (std::abs (undone[i] - initial[i]) >= 0.002f)
                std::cout << "not undone: " << pa->getParameters()[(int) i]->getName (40) << " " << undone[i] << " instead of " << initial[i] << std::endl;
        CHECK (distance (undone, initial) < 0.002f);

        bool window = true;
        if (display)
        {
            std::unique_ptr<juce::AudioProcessorEditor> editor (pa->createEditorIfNeeded());
            window = (editor != nullptr && editor->getWidth() > 100) || ! readable;     // without one, Torch shows plain sliders
            CHECK (window);
        }

        a->perform ({ Change::del (id) });
        CHECK (pumpUntil ({ a.get(), b.get() }, settled));
        CHECK (ea->pluginFor (id) == nullptr && eb->pluginFor (id) == nullptr);
        std::cout << plugin.name << ": " << initial.size() << " parameters, level " << level (x) << " and " << level (y) << ", largest difference " << difference
                  << (stateAfterKnobs ? ", knobs change its state" : "") << (failures > before ? "  <-- PROBLEM" : "") << std::endl;
    }
    std::cout << tried << " plugins tried" << (tried == 0 ? ", none installed" : "") << std::endl;
}

//==============================================================================
static void testAutomation()
{
    using namespace automation;
    CHECK (isNear (decibelsOf (faderOf (-12)), -12) && isNear (decibelsOf (faderOf (6)), 6) && isNear (decibelsOf (0), -60) && faderOf (-60) == 0);

    const Line ramp { { 0, 0 }, { 4, 1 } };
    CHECK (isNear (valueAt (ramp, 1, 0), 0.25) && isNear (valueAt (ramp, 9, 0), 1) && isNear (valueAt ({}, 9, 0.3), 0.3));
    Line many;
    for (int i = 0; i <= 100; ++i)
        many.push_back ({ i * 0.1, i < 50 ? i * 0.01 : 0.5 });
    CHECK (simplified (many, 0.003).size() == 3);

    {
        Fixture f;
        auto& d = f.d;
        const Target volume { f.track, "volume" };
        d.apply (tx (addPoint (volume, 0, 0.2, "p1")));
        d.apply (tx (addPoint (volume, 8, 0.6, "p2")));
        CHECK (lineOf (d, volume).size() == 2 && isNear (valueAt (lineOf (d, volume), 4, 0), 0.4));
        CHECK (targetsOf (d, f.track) == std::vector<Target> { volume });
        CHECK (d.playlistsOf (f.track).size() == 1);        // points are not mistaken for anything else

        Document copy;
        CHECK (Document::fromVar (d.toVar(), copy) && copy == d);

        // written while playing from beat 2 to 4: outside it stays the same
        const auto before = lineOf (d, volume);
        d.apply (tx (write (d, volume, { { 2, 0.9 }, { 3, 0.8 }, { 4, 0.9 } }, 0)));
        const auto after = lineOf (d, volume);
        for (auto beat : { 0.0, 1.0, 1.98, 4.02, 6.0, 9.0 })
            CHECK (std::abs (valueAt (before, beat, 0) - valueAt (after, beat, 0)) < 0.002);
        CHECK (isNear (valueAt (after, 3, 0), 0.8) && isNear (valueAt (after, 2.5, 0), 0.85));

        d.apply (tx (shift (d, volume, 0.5)));
        CHECK (isNear (valueAt (lineOf (d, volume), 0, 0), 0.7) && isNear (valueAt (lineOf (d, volume), 3, 0), 1));
        d.apply (tx (clear (d, volume)));
        CHECK (lineOf (d, volume).empty());

        // on an empty line it goes back to where the fader stands
        d.apply (tx (write (d, volume, { { 2, 0.9 }, { 4, 0.9 } }, 0.5)));
        CHECK (isNear (valueAt (lineOf (d, volume), 1, 0), 0.5) && isNear (valueAt (lineOf (d, volume), 5, 0), 0.5));
    }
    {
        // the host and a guest draw on the same line at once: the host's line counts
        Fixture f;
        const auto x = Footprint::of (f.d, tx (addPoint ({ f.track, "volume" }, 1, 1, "a"))), y = Footprint::of (f.d, tx (addPoint ({ f.track, "volume" }, 5, 0, "b"))),
                   z = Footprint::of (f.d, tx (addPoint ({ f.track, "pan" }, 1, 1, "c")));
        CHECK (x.collidesWith (y) && ! x.collidesWith (z));
    }

    // what it does to the sound: a steady tone of four seconds
    TempFolder t;
    const auto tone = t.f.getChildFile (String::repeatedString ("a", 64) + ".wav");
    {
        juce::AudioBuffer<float> b (1, 176400);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.5f * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (tone), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    Document d;
    String track;
    d.apply (tx (edits::addTrack (d, "audio", "T", &track)));
    d.apply (tx ({ Change::add ("c", "audio", { { "parent", d.activePlaylist (track)->id }, { "file", tone.getFileName() }, { "length", 4 }, { "source", 4 } }) }));
    EngineBridge e ([&] (const String& n) { return t.f.getChildFile (n); }, false);
    e.sync (d);
    const auto wave = t.f.getChildFile ("out.wav");
    const auto levelAt = [&] (int channel, double second)
    {
        const auto w = readWav (wave);
        return juce::Decibels::gainToDecibels (w.getMagnitude (channel, (int) (second * 44100), 2205));
    };
    CHECK (e.render (wave, 4));
    const auto plain = levelAt (0, 1);

    const Target volume { track, "volume" }, pan { track, "pan" };
    d.apply (tx (addPoint (volume, 2, faderOf (0), "v1")));             // 1 s
    d.apply (tx (addPoint (volume, 6, faderOf (-24), "v2")));           // 3 s
    e.sync (d);
    CHECK (e.render (wave, 4));
    CHECK (std::abs (levelAt (0, 0.5) - plain) < 0.2f && std::abs (levelAt (0, 3.5) - plain + 24) < 0.3f);
    CHECK (std::abs (levelAt (0, 2) - plain - (float) decibelsOf ((faderOf (0) + faderOf (-24)) / 2)) < 0.7f);       // the engine smooths over 50 ms

    // the points sit on beats, so they move with the tempo
    d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 240 } }) }));
    e.sync (d);
    CHECK (e.render (wave, 4));
    CHECK (std::abs (levelAt (0, 1.6) - plain + 24) < 0.3f);
    d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 120 } }) }));

    // held by a hand the line is silent; let go, it is back; without points the fader counts again
    e.sync (d);
    e.hold (volume, faderOf (-6));
    e.sync (d);
    CHECK (e.render (wave, 4));
    CHECK (std::abs (levelAt (0, 0.5) - plain + 6) < 0.2f && std::abs (levelAt (0, 3.5) - plain + 6) < 0.2f);
    e.release (d, volume);
    CHECK (e.render (wave, 4));
    CHECK (std::abs (levelAt (0, 0.5) - plain) < 0.2f && std::abs (levelAt (0, 3.5) - plain + 24) < 0.3f);
    d.apply (tx ({ Change::set (track, { { "volume", -12 } }) }));
    d.apply (tx (clear (d, volume)));
    d.apply (tx (addPoint (pan, 0, 0, "l")));
    d.apply (tx (addPoint (pan, 4, 0, "l2")));
    d.apply (tx (addPoint (pan, 4.01, 1, "r")));
    e.sync (d);
    CHECK (e.render (wave, 4));
    CHECK (levelAt (1, 1) < -60 && levelAt (0, 3) < -60 && levelAt (0, 1) > -30 && levelAt (1, 3) > -30);
    d.apply (tx (clear (d, pan)));
    e.sync (d);
    CHECK (e.render (wave, 4));
    CHECK (std::abs (levelAt (0, 3) - plain + 12) < 0.2f && std::abs (levelAt (1, 1) - plain + 12) < 0.2f);
}

//==============================================================================
static void testAaf()
{
    TempFolder t;
    const auto wavFile = [&] (char letter, int channels, int rate, double seconds)
    {
        const auto f = t.f.getChildFile (String::repeatedString (String::charToString (letter), 64) + ".wav");
        juce::AudioBuffer<float> b (channels, (int) (rate * seconds));
        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (c, i, (c == 0 ? 0.5f : 0.25f) * (float) std::sin (i * 2 * 3.14159265358979 * 440 / rate));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), rate, (unsigned int) channels, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return f.getFileName();
    };
    const auto mono = wavFile ('a', 1, 48000, 4), stereo = wavFile ('b', 2, 48000, 3), other = wavFile ('c', 1, 44100, 2);

    Document d;
    String vox, keys, wide;
    d.apply (tx ({ Change::set (Document::projectId, { { "name", "Song" } }) }));
    d.apply (tx (edits::addTrack (d, "audio", String::fromUTF8 ("Гитара"), &vox)));
    d.apply (tx (edits::addTrack (d, "audio", "Wide", &wide)));
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    const auto v = d.activePlaylist (vox)->id, w = d.activePlaylist (wide)->id;
    d.apply (tx ({
        // at 120 bpm a beat is half a second. 1 s to 3 s, fades of 0.25 s and 0.5 s
        Change::add ("a1", "audio", { { "parent", v }, { "name", "one" }, { "file", mono }, { "start", 2 }, { "length", 2 }, { "offset", 0.5 }, { "source", 4 }, { "fadeIn", 0.25 }, { "fadeOut", 0.5 } }),
        // from 4 s, half as loud, then a crossfade of 0.5 s into a file of another rate
        Change::add ("a2", "audio", { { "parent", v }, { "name", "two" }, { "file", mono }, { "start", 8 }, { "length", 2 }, { "source", 4 }, { "gain", -6 }, { "fadeOut", 0.5 } }),
        Change::add ("a3", "audio", { { "parent", v }, { "name", "three" }, { "file", other }, { "start", 11 }, { "length", 2 }, { "source", 2 }, { "fadeIn", 0.5 } }),
        Change::add ("b1", "audio", { { "parent", w }, { "name", "pad" }, { "file", stereo }, { "start", 0 }, { "length", 3 }, { "source", 3 } }) }));
    d.apply (tx (automation::addPoint ({ wide, "volume" }, 2, automation::faderOf (0), "p1")));
    d.apply (tx (automation::addPoint ({ wide, "volume" }, 4, automation::faderOf (-20), "p2")));

    aaf::Input input;
    input.fileFor = [&] (const String& n) { return t.f.getChildFile (n); };
    input.rendered[keys] = t.f.getChildFile (stereo);
    const auto keep = juce::SystemStats::getEnvironmentVariable ("TORCH_AAF", {});      // for a look from outside
    const auto target = keep.isNotEmpty() ? File (keep) : t.f.getChildFile ("Song.aaf");
    CHECK (aaf::write (d, input, target).isEmpty());
    // the sound of 4 + 2 x 3 + 2 seconds and of the rendered track, which is the same file
    CHECK (target.getSize() > 12 * 48000 * 3 && target.getSize() < 12 * 48000 * 3 + 1000000);

    juce::MemoryBlock whole;
    target.loadFileAsData (whole);
    CHECK (whole.getSize() % 4096 == 0 && (juce::uint8) whole[0] == 0xd0 && (juce::uint8) whole[1] == 0xcf);

    d.apply (tx ({ Change::set ("a3", { { "file", String::repeatedString ("e", 64) + ".wav" } }) }));
    CHECK (aaf::write (d, input, t.f.getChildFile ("no.aaf")).isNotEmpty() && ! t.f.getChildFile ("no.aaf").exists());
}

//==============================================================================
/** Loops, quick punches, and editing several clips or tracks at once. */
static void testLoops()
{
    // time in a loop
    {
        const Loop l { 4, 8, true };
        CHECK (l.contain (2) == 4 && l.contain (5) == 5 && l.contain (8) == 4);
        CHECK (isNear (l.wrap (5), 5) && isNear (l.wrap (8), 4) && isNear (l.wrap (17.5), 5.5));
        CHECK (isNear (l.distance (4.1, 7.9), 0.2) && isNear (l.distance (7.9, 4.1), -0.2) && isNear (l.distance (5, 6), -1));
        CHECK ((Loop { 4, 8, false }.wrap (17.5) == 17.5 && ! Loop { 4, 4, true }.isActive()));

        // begun a second before the end of the second time round
        const auto t = takesOf (11, 7.5, l, false, {});
        CHECK (t.size() == 3);
        CHECK (isNear (t[0].start, 7) && isNear (t[0].length, 1) && t[0].whole);
        CHECK (isNear (t[1].start, 4) && isNear (t[1].length, 4) && isNear (t[1].offset, 1) && t[1].whole);
        CHECK (isNear (t[2].start, 4) && isNear (t[2].length, 2.5) && isNear (t[2].offset, 5) && ! t[2].whole);
        const auto p = takesOf (2, 10, {}, true, { { 3, 4 }, { 6, 1.0e12 } });
        CHECK (p.size() == 2 && isNear (p[0].offset, 1) && isNear (p[0].start, 3) && isNear (p[1].start, 6) && isNear (p[1].length, 6));
        const auto s1 = shifted ({ { 0, 4, 3 }, { 5, 9, 2 } }, 0.02, 7), s2 = shifted ({ { 0, 4, 3 }, { 5, 9, 2 } }, -0.02, 7);
        CHECK (s1.size() == 2 && isNear (s1[0].offset, 0.02) && isNear (s1[0].start, 4) && isNear (s1[0].length, 3) && isNear (s1[1].length, 1.98));
        CHECK (isNear (s2[0].offset, 0) && isNear (s2[0].start, 4.02) && isNear (s2[0].length, 2.98) && isNear (s2[1].offset, 4.98) && isNear (s2[1].start, 9));
        CHECK (takesOf (2, 10, {}, true, {}).empty() && takesOf (2, 10, {}, false, {}).size() == 1);
    }

    // takes in the document
    {
        const auto file = String::repeatedString ("c", 64) + ".wav";
        Fixture f;
        auto d = f.d;
        d.apply (tx (edits::addTakes (d, f.track, file, 10, { { 0, 20, 4, true }, { 4, 20, 4, true }, { 8, 20, 2, false } })));
        CHECK (d.playlistsOf (f.track).size() == 3);
        const auto lists = d.playlistsOf (f.track);
        CHECK (d.activePlaylist (f.track) == lists[1]);              // the last whole one is heard
        for (size_t i = 0; i < 3; ++i)
        {
            bool found = false;
            for (auto* c : d.childrenOf (lists[i]->id))
                found = found || (isNear (c->num ("offset"), (double) i * 4) && isNear (edits::spanOf (d, *c).start, 20) && c->num ("source") == 10);
            CHECK (found);
        }

        // two punches over a clip (2 s to 12 s): one new playlist for both
        d = f.d;
        d.apply (tx (edits::addTakes (d, f.track, file, 12, { { 3, 5, 1, true }, { 5, 7, 1, true } })));
        CHECK (d.playlistsOf (f.track).size() == 2 && d.activePlaylist (f.track)->id != f.playlist);
        CHECK (d.childrenOf (d.activePlaylist (f.track)->id).size() == d.childrenOf (f.playlist).size() + 4);
    }

    // a stretch of time on several tracks
    {
        Document d;
        d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 60 } }) }));
        String a, b, k;
        d.apply (tx (edits::addTrack (d, "audio", "A", &a)));
        d.apply (tx (edits::addTrack (d, "audio", "B", &b)));
        d.apply (tx (edits::addTrack (d, "midi", "K", &k)));
        const auto file = String::repeatedString ("d", 64) + ".wav";
        const auto la = d.activePlaylist (a)->id, lb = d.activePlaylist (b)->id;
        d.apply (tx ({ Change::add ("ca", "audio", { { "parent", la }, { "file", file }, { "start", 0 }, { "length", 10 }, { "source", 10 } }),
                       Change::add ("cb", "audio", { { "parent", lb }, { "file", file }, { "start", 5 }, { "length", 10 }, { "source", 10 } }),
                       Change::add ("ck", "midi", { { "parent", k }, { "start", 2 }, { "length", 8 } }),
                       Change::add ("n1", "note", { { "parent", "ck" }, { "pitch", 60 }, { "start", 1 }, { "length", 1 } }),
                       Change::add ("n2", "note", { { "parent", "ck" }, { "pitch", 62 }, { "start", 3 }, { "length", 3 } }) }));
        const edits::TrackOrder order { a, b, k };

        auto cleared = d;
        for (auto& lane : { la, lb, k })
            cleared.apply (tx (edits::clearLane (cleared, lane, { 4, 7 })));
        CHECK (cleared.childrenOf (la).size() == 2 && isNear (cleared.find ("ca")->num ("length"), 4));
        CHECK (cleared.childrenOf (lb).size() == 1 && isNear (cleared.find ("cb")->num ("start"), 7) && isNear (cleared.find ("cb")->num ("offset"), 2));
        CHECK (cleared.childrenOfType (k, "midi").size() == 2 && isNear (cleared.find ("ck")->num ("length"), 2) && cleared.find ("n1") != nullptr);
        CHECK (d.childrenOf (la).size() == 1);

        const auto block = edits::copyRange (d, { la, lb, k }, { 4, 7 }, order);
        CHECK (block.parts.size() == 3 && isNear (block.length, 3));
        std::set<String> added;
        auto pasted = d;
        pasted.apply (tx (edits::paste (pasted, block, a, 20, order, &added)));
        CHECK (added.size() == 3);
        const auto whole = edits::extentOf (pasted, added);
        CHECK (isNear (whole.start, 20) && isNear (whole.end, 23));
        for (auto& id : added)
        {
            auto* c = pasted.find (id);
            if (c->parent() == la)      CHECK (isNear (c->num ("offset"), 4) && isNear (c->num ("length"), 3) && isNear (c->num ("start"), 20));
            else if (c->parent() == lb) CHECK (isNear (c->num ("offset"), 0) && isNear (c->num ("length"), 2) && isNear (c->num ("start"), 21));
            else                        CHECK (c->parent() == k && pasted.childrenOf (id).size() == 1 && isNear (pasted.childrenOf (id)[0]->num ("start"), 1) && isNear (pasted.childrenOf (id)[0]->num ("length"), 2));
        }
        // in the place of what is there; the track below the last one does not exist
        auto over = d;
        over.apply (tx (edits::paste (over, block, a, 1, order)));
        CHECK (over.childrenOf (la).size() == 3 && isNear (over.find ("ca")->num ("length"), 1));
        CHECK (edits::paste (d, block, k, 20, order).empty());
        CHECK (edits::copyClips (d, { "ca", "ck" }, order).parts.size() == 2 && isNear (edits::copyClips (d, { "cb", "ck" }, order).length, 13));
    }

    // a loop that everybody plays, and that changes while it plays
    {
        Session s;
        auto a = s.join ("Anna"), b = s.join ("Boris");
        const auto bpm = a->document().project().num ("bpm");
        a->setTransport (true, 4, { 4, 5, true });
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->transport().playing && a->transport().playing; }));
        for (int i = 0; i < 12; ++i)
        {
            pumpUntil ({ a.get(), b.get() }, [] { return false; }, 100);
            const auto x = a->sharedBeat(), y = b->sharedBeat();
            CHECK ((x >= 4 && x < 5 && y >= 4 && y < 5 && std::abs (Loop { 4, 5, true }.distance (x, y)) < 0.1));
        }
        // a jump right after a new loop does not bring the old one back
        a->setLoop (6, { 6, 7, true });
        a->setTransport (true, 6.5, a->transport().loop);
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->transport().beat == 6.5; }) && b->transport().loop.from == 6 && b->transport().loop.to == 7);
        a->setTransport (true, 4, { 4, 5, true });
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->transport().loop.from == 4 && a->transport().loop.from == 4 && a->sharedBeat() > 4.2; }));
        const auto before = a->sharedBeat();
        a->setLoop (before, { 4, 5, false });
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return ! b->transport().loop.on && ! a->transport().loop.on; }));
        CHECK (b->transport().playing && b->sharedBeat() - before > 0 && b->sharedBeat() - before < 0.5 * bpm / 60);
        pumpUntil ({ a.get(), b.get() }, [] { return false; }, 700);
        CHECK (b->sharedBeat() > 5 && isNear (a->sharedBeat(), b->sharedBeat(), 0.1));
    }

    // the engine: its own sound comes back into the input
    constexpr double rate = 44100;
    constexpr int block = 256;
    TempFolder folder;
    const auto click = folder.f.getChildFile ("click.wav");
    {
        juce::AudioBuffer<float> b (1, 44100 * 6);
        b.clear();
        for (int second = 0; second < 6; ++second)
            for (int i = 0; i < 200; ++i)
                b.setSample (0, second * 44100 + 22050 + i, (0.2f + 0.1f * (float) second) * (1.0f - (float) i / 200));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (click), rate, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    Document d;
    String from, to, keys;
    d.apply (tx (edits::addTrack (d, "audio", "From", &from)));
    d.apply (tx (edits::addTrack (d, "audio", "To", &to)));
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    d.apply (tx ({ Change::set (keys, { { "volume", -60 } }) }));
    d.apply (tx ({ Change::add ("c", "audio", { { "parent", d.activePlaylist (from)->id }, { "file", String::repeatedString ("a", 64) + ".wav" }, { "length", 6 }, { "source", 6 } }) }));

    EngineBridge e ([&] (const String&) { return click; }, false);
    e.setRecordingFolder (folder.f.getChildFile ("rec"));
    std::vector<EngineBridge::Recording> got;
    e.onRecorded = [&] (auto r) { got.insert (got.end(), r.begin(), r.end()); };
    juce::AudioBuffer<float> io (2, block);
    juce::MidiBuffer midi;
    io.clear();
    float loudest = 0;
    const auto run = [&] (double seconds)
    {
        const auto start = monotonicMs();
        for (int i = 0; i < (int) (seconds * rate / block); ++i)
        {
            while (monotonicMs() < start + i * block * 1000.0 / rate)
                juce::Thread::sleep (1);
            e.process (io, midi, rate);
            midi.clear();
            loudest = juce::jmax (loudest, io.getMagnitude (0, block));
            if (i % 8 == 0)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    };
    /** Where the clicks are in the song, for a part of the file. */
    const auto clicksIn = [&] (const EngineBridge::Recording& r, const Take& t)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (r.file));
        std::vector<double> found;
        CHECK (reader != nullptr);
        if (reader == nullptr)
            return found;
        CHECK (isNear ((double) reader->lengthInSamples / rate, r.source, 0.01) && t.offset + t.length < r.source + 0.01);
        juce::AudioBuffer<float> b (1, (int) (t.length * rate));
        reader->read (&b, 0, b.getNumSamples(), (juce::int64) (t.offset * rate), true, false);
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > 0.05f && (found.empty() || t.start + i / rate - found.back() > 0.1))
                found.push_back (t.start + (i - block) / rate);
        return found;
    };
    const auto print = [] (const EngineBridge::Recording& r)
    {
        std::cout << (r.file == juce::File() ? "midi " : "audio ") << r.start << " + " << r.length << " notes " << r.notes.size();
        for (auto& t : r.takes)
            std::cout << "  [" << t.offset << " -> " << t.start << " + " << t.length << (t.whole ? "" : ", not whole") << "]";
        std::cout << std::endl;
    };

    run (0.1);
    e.sync (d);
    run (0.2);

    // plays round and round; from outside it starts at the beginning (120 bpm: 2 s to 3 s)
    e.setLoop ({ 4, 6, true });
    e.play (0);
    int rounds = 0;
    double last = e.getBeat();
    for (int i = 0; i < 30; ++i)
    {
        run (0.1);
        const auto now = e.getBeat();
        CHECK (now >= 4 && now <= 6.001);
        rounds += now < last ? 1 : 0;
        last = now;
    }
    CHECK (rounds == 2 || rounds == 3);
    // longer, while it plays; and then off
    e.setLoop ({ 4, 8, true });
    run (1.6);
    e.setLoop ({ 4, 8, false });
    const auto left = e.getBeat();
    run (1.0);
    CHECK (isNear (e.getBeat(), left + 2, 0.3));
    run (1.3);
    CHECK (e.getBeat() > 8);
    e.stop();
    run (0.1);

    const auto inputs = e.getInputs();
    const auto idOf = [&] (const String& name) { for (auto& i : inputs) if (i.name == name) return i.id; return String(); };
    e.setInputs (armed ({ { to, idOf ("IN 1") }, { keys, idOf ("MIDI Input") } }));
    run (0.2);

    // recording in a loop from 1 s to 3.2 s, two times and a half
    e.setLoop ({ 2, 6.4, true });
    CHECK (e.record (0));
    run (1.0);
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    run (0.2);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    run (2.0);              // 1 s into the second round
    midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
    const auto second = e.getBeat();
    run (0.2);
    midi.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
    run (2.1);
    CHECK (e.isPlaying() && e.isRecording());
    e.stopRecording();
    CHECK (e.isPlaying());
    run (0.3);
    CHECK (e.getBeat() >= 2 && e.getBeat() < 6.4);          // and it goes on in the loop
    e.stop();
    run (0.1);
    CHECK (got.size() == 2);
    for (auto& r : got)
    {
        print (r);
        if (r.track == keys)
        {
            CHECK (r.notes.size() == 2 && isNear (r.start, 1) && isNear (r.length, 2.2));
            if (r.notes.size() == 2)
                CHECK (isNear (r.notes[0].start, 4, 0.15) && isNear (r.notes[1].start, second, 0.15) && isNear (r.notes[1].length, 0.4, 0.15));
            continue;
        }
        CHECK (r.takes.size() == 3);
        if (r.takes.size() != 3)
            continue;
        CHECK (r.takes[0].whole && r.takes[1].whole && ! r.takes[2].whole);
        for (auto& t : r.takes)
        {
            const auto clicks = clicksIn (r, t);
            CHECK (isNear (t.start, 1) && clicks.size() == (t.whole ? 2u : 1u));
            for (size_t i = 0; i < clicks.size(); ++i)
            {
                std::cout << "  click at " << clicks[i] << std::endl;
                CHECK (isNear (clicks[i], 1.5 + (double) i, 0.0005));
            }
        }
    }
    got.clear();
    e.setLoop ({ 2, 4, true });
    CHECK (! e.record (0));             // too short
    e.stop();
    e.setLoop ({});

    // QuickPunch: nothing is kept unless somebody punches in
    CHECK (e.record (0, true) && e.isQuickPunching());
    run (0.5);
    e.stop();
    run (0.1);
    CHECK (got.empty() && folder.f.getChildFile ("rec").getNumberOfChildFiles (juce::File::findFiles) == 1);

    e.setBeat (0);          // the engine learns it with the next block, and here nobody else plays blocks
    run (0.1);
    e.record (0, true);
    run (1.2);
    e.punch (true);
    const auto in = e.getBeat() / 2;
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    run (0.6);
    e.punch (false);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    run (0.4);
    midi.addEvent (juce::MidiMessage::noteOn (1, 72, (juce::uint8) 100), 0);        // between the punches
    run (0.4);
    midi.addEvent (juce::MidiMessage::noteOff (1, 72), 0);
    e.punch (true);
    run (0.8);
    e.stop();
    run (0.1);
    CHECK (got.size() == 2);
    for (auto& r : got)
    {
        print (r);
        if (r.track == keys)
        {
            CHECK (r.notes.size() == 1 && r.notes[0].pitch == 60);
            continue;
        }
        CHECK (r.takes.size() == 2);
        if (r.takes.size() != 2)
            continue;
        CHECK (isNear (r.takes[0].start, in, 0.05) && isNear (r.takes[0].length, 0.6, 0.08) && isNear (r.takes[0].offset, r.takes[0].start, 0.01));
        CHECK (r.source > 3.2);                 // there is more on both sides
        const auto one = clicksIn (r, r.takes[0]), two = clicksIn (r, r.takes[1]);
        for (auto x : one) std::cout << "  first " << x << std::endl;
        for (auto x : two) std::cout << "  second " << x << std::endl;
        CHECK (one.size() == 1 && isNear (one[0], 1.5, 0.0005) && two.empty() == (r.takes[1].start > 2.5));
    }

    // while punched in, the old take on that track is silent
    d.apply (tx ({ Change::set ("c", { { "parent", d.activePlaylist (to)->id } }) }));
    e.sync (d);
    e.setBeat (0);
    run (0.2);
    e.record (0, true);
    loudest = 0;
    float heard[3] {};
    for (int i = 0; i < 3; ++i)
    {
        e.punch (i == 1);
        for (int k = 0; k < 10; ++k)
        {
            run (0.1);
            heard[i] = juce::jmax (heard[i], loudest);
            loudest = 0;
        }
    }
    e.stop();
    std::cout << "heard before " << heard[0] << ", punched in " << heard[1] << ", after " << heard[2] << std::endl;
    CHECK (heard[0] > 0.05f && heard[1] < 0.005f && heard[2] > 0.05f);
}

/** The tempo curve: what it does to time, clips, warped sound, notes and the click, and the phase of a track. */
static void testTempo()
{
    const auto close = [] (double a, double b) { return isNear (a, b, 1.0e-9); };
    {
        TempoMap t (90);
        CHECK (t.isConstant() && close (t.secondsAt (3), 2) && close (t.beatAt (2), 3) && close (t.secondsAt (-3), -2) && t.steps().size() == 1);
        // from 120 to 60 within 8 beats, there up to beat 12, then a jump to 150
        t.set (90, { { 0, 120 }, { 8, 60, true }, { 12, 150 } });
        const auto glide = 60 / 7.5 * std::log (2.0);
        CHECK (! t.isConstant() && close (t.secondsAt (8), glide) && close (t.secondsAt (12), glide + 4) && close (t.secondsAt (17), glide + 6));
        CHECK (close (t.bpmAt (4), 90) && close (t.bpmAt (11.9), 60) && close (t.bpmAt (12), 150) && close (t.bpmAt (-5), 120));
        for (double b = -4; b < 20; b += 0.37)
            CHECK (close (t.beatAt (t.secondsAt (b)), b));
        // the glide, added up in small pieces
        double sum = 0;
        for (int i = 0; i < 80000; ++i)
            sum += 0.0001 * 60 / t.bpmAt ((i + 0.5) * 0.0001);
        CHECK (isNear (sum, glide, 1.0e-6));
        CHECK (t.isSteady (8, 12) && t.isSteady (12, 1000) && ! t.isSteady (7, 9) && ! t.isSteady (9, 13) && t.isSteady (-3, 0));
        // the steps for the engine never leave the curve by more than half a millisecond
        double at = 0;
        for (size_t i = 0; i < t.steps().size(); ++i)
        {
            auto& s = t.steps()[i];
            CHECK (isNear (s.seconds, at, 1.0e-6) && isNear (s.seconds, t.secondsAt (s.beat), 1.0e-6));
            const auto length = i + 1 < t.steps().size() ? t.steps()[i + 1].beat - s.beat : 1.0;
            CHECK (isNear (s.seconds + length / 2 * 60 / s.bpm, t.secondsAt (s.beat + length / 2), 0.0006));
            at += length * 60 / s.bpm;
        }
        // the same tempo everywhere is no curve, two points on one beat are a jump
        t.set (90, { { 4, 100 }, { 9, 100 } });
        CHECK (t.isConstant() && close (t.bpmAt (0), 100));
        t.set (90, { { 0, 100 }, { 4, 100 }, { 4, 200 } });
        CHECK (close (t.secondsAt (4), 2.4) && close (t.secondsAt (14), 5.4));
    }

    const auto curve = [] (Document& d)
    {
        d.apply (tx (edits::addTempo (d, 0, 120, "t0")));
        d.apply (tx (edits::addTempo (d, 8, 60, "t1")));
        d.apply (tx (edits::addTempo (d, 12, 150, "t2")));
        d.apply (tx ({ Change::set ("t1", { { "hold", true } }) }));
    };
    const auto glide = 60 / 7.5 * std::log (2.0);

    // in the document
    {
        Fixture f;
        auto& d = f.d;
        d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 90 } }) }));
        const auto plain = d;
        curve (d);
        CHECK (isNear (d.tempo().secondsAt (12), glide + 4));
        Document copy;
        CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (d.toVar())), copy) && copy == d && copy.tempo() == d.tempo());
        const auto gone = tx (edits::clearTempo (d));
        const auto back = d.inverseOf (gone);
        copy.apply (gone);
        CHECK (copy.tempo().isConstant() && isNear (copy.tempo().bpmAt (0), 120));
        copy.apply (tx (back));
        CHECK (copy == d && copy.tempo() == d.tempo());
        // the last point leaves its tempo to the song
        auto one = plain;
        one.apply (tx (edits::addTempo (one, 5, 77, "x")));
        one.apply (tx (edits::deleteTempo (one, "x")));
        CHECK (one.tempoPoints().empty() && isNear (one.tempo().bpmAt (0), 77));
        // two people at the curve at once: that is a conflict
        CHECK (Footprint::of (d, tx ({ Change::set ("t0", { { "bpm", 99 } }) })).collidesWith (Footprint::of (d, tx (edits::addTempo (d, 6, 80, "y")))));

        // a clip lasts as long as before, from its beat on
        const auto span = edits::spanOf (d, *d.find (f.clip));
        CHECK (isNear (span.start, d.tempo().secondsAt (4)) && isNear (span.length(), 10));
        const auto was = *d.find (f.clip);
        auto cut = d;
        cut.apply (tx (edits::split (cut, f.clip, 10)));
        CHECK (cut.childrenOf (f.playlist).size() == 2);
        for (auto* c : cut.childrenOf (f.playlist))
            if (c->id != f.clip)
                CHECK (isNear (c->num ("start"), 10) && isNear (c->num ("offset"), d.tempo().secondsAt (10) - span.start, 1.0e-4) && isNear (edits::spanOf (cut, *c).end, span.end, 1.0e-4));
        auto trimmed = d;
        trimmed.apply (tx (edits::trim (trimmed, f.clip, 6, 9)));
        trimmed.apply (tx (edits::trim (trimmed, f.clip, 4, 1000)));
        CHECK (isNear (trimmed.find (f.clip)->num ("offset"), 0, 1.0e-4) && isNear (trimmed.find (f.clip)->num ("length"), was.num ("length"), 1.0e-4));

        // a warped one keeps its beats: 10 s at 120 are 20
        d.apply (tx (warp::setTempo (d, f.clip, 120)));
        const auto& c = *d.find (f.clip);
        CHECK (isNear (edits::spanOf (d, c).end, d.tempo().secondsAt (24)) && isNear (warp::beatOf (d, c, 3), 10) && isNear (warp::timeOfBeat (d, c, 10), 3));
        CHECK (warp::needsRecipe (d, c));
        const auto r = warp::recipeOf (d, c);
        CHECK (r.scale == 1 && isNear (r.to - r.from, edits::spanOf (d, c).length(), 1.0e-3) && isNear (warp::sourceAt (r.pins, d.tempo().secondsAt (10) - d.tempo().secondsAt (4)), 3, 1.0e-3));
        // cut in two, both halves play the same sound
        const auto whole = warp::soundOf (d, c);
        d.apply (tx (edits::split (d, f.clip, 9.37)));
        for (auto* half : d.childrenOf (f.playlist))
            CHECK (warp::soundOf (d, *half).file == whole.file
                   && isNear (warp::soundOf (d, *half).offset, d.tempo().secondsAt (half->num ("start")) - d.tempo().secondsAt (4), 1.0e-3));
        // where the tempo is even, all is as it was
        d.apply (tx ({ Change::set (f.clip, { { "start", 12 }, { "length", 10 }, { "offset", 0 } }) }));
        CHECK (isNear (warp::recipeOf (d, *d.find (f.clip)).scale, 0.8) && warp::recipeOf (d, *d.find (f.clip)).pins.empty());
    }

    // everybody is at the same place on the curve
    {
        Session s;
        auto a = s.join ("Anna"), b = s.join ("Boris");
        a->perform ({ Change::add ("p0", "tempo", { { "start", 0 }, { "bpm", 60 } }), Change::add ("p1", "tempo", { { "start", 2 }, { "bpm", 240 } }) });
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->document().tempoPoints().size() == 2; }));
        a->setTransport (true, 0, {});
        CHECK (pumpUntil ({ a.get(), b.get() }, [&] { return b->sharedBeat() > 0 && a->sharedBeat() > 0; }));
        const auto from = a->document().tempo().secondsAt (a->sharedBeat());
        const auto t = juce::Time::getMillisecondCounterHiRes();
        pumpUntil ({ a.get(), b.get() }, [] { return false; }, 1500);
        const auto passed = (juce::Time::getMillisecondCounterHiRes() - t) / 1000;
        CHECK (isNear (a->document().tempo().secondsAt (a->sharedBeat()) - from, passed, 0.03) && isNear (a->sharedBeat(), b->sharedBeat(), 0.1) && a->sharedBeat() > 2);
    }

    // the engine. A hit every half second of the file, which is every beat for a clip made at 120
    TempFolder folder;
    constexpr double rate = 44100;
    const auto hitsFile = folder.f.getChildFile ("hits.wav"), out = folder.f.getChildFile ("out.wav");
    {
        juce::AudioBuffer<float> b (1, (int) rate * 8);
        b.clear();
        for (int n = 0; n < 16; ++n)
            for (int i = 0; i < 2000; ++i)
                b.setSample (0, (int) (n * rate / 2) + i, 0.5f * std::exp (-(float) i / 300) * (float) std::sin (i * 0.15));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (hitsFile), rate, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    const auto onsets = [&] (const juce::AudioBuffer<float>& b, float over)
    {
        std::vector<double> found;
        double lastLoud = -1;
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > over)
            {
                if (i / rate - lastLoud > 0.1)
                    found.push_back (i / rate);
                lastLoud = i / rate;
            }
        return found;
    };
    const auto onTheBeats = [&] (const std::vector<double>& found, const TempoMap& t, int count, double tolerance, const char* what)
    {
        double worst = 0;
        CHECK ((int) found.size() >= count);
        for (int beat = 0; beat < count; ++beat)
        {
            double nearest = 1;
            for (auto h : found)
                if (std::abs (h - t.secondsAt (beat)) < std::abs (nearest))
                    nearest = h - t.secondsAt (beat);
            worst = juce::jmax (worst, std::abs (nearest));
        }
        std::cout << what << ": at most " << worst * 1000 << " ms from the beat" << std::endl;
        CHECK (worst < tolerance);
    };

    Fixture f;
    auto& d = f.d;
    curve (d);
    d.apply (tx ({ Change::set (f.clip, { { "start", 0 }, { "length", 8 }, { "source", 8 } }) }));
    d.apply (tx (warp::setTempo (d, f.clip, 120)));
    bool ready = false;
    warp::Warper warper (folder.f.getChildFile ("Warped"), [&] (const String&) { return hitsFile; }, [&] { ready = true; });
    warper.follow (d);
    for (int i = 0; i < 300 && ! ready; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    CHECK (ready && warper.waiting() == 0);
    EngineBridge e ([&] (const String& n) { return warp::isMade (n) ? warper.get (n) : hitsFile; }, false);
    e.sync (d);
    CHECK (e.render (out, 12));
    onTheBeats (onsets (readWav (out), 0.05f), d.tempo(), 16, 0.02, "warped loop");

    // no worse than with one slow tempo for the whole song
    {
        auto slow = d;
        slow.apply (tx (edits::clearTempo (slow)));
        slow.apply (tx ({ Change::set (Document::projectId, { { "bpm", 66 } }) }));
        ready = false;
        warper.follow (slow);
        for (int i = 0; i < 300 && ! ready; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
        e.sync (slow);
        CHECK (e.render (out, 15));
        onTheBeats (onsets (readWav (out), 0.05f), slow.tempo(), 16, 0.03, "warped loop, one tempo");
    }

    // notes, on their own
    String keys;
    d.apply (tx ({ Change::del (f.clip) }));
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    Changes notes { Change::add ("m", "midi", { { "parent", keys }, { "start", 0 }, { "length", 16 } }) };
    for (int n = 0; n < 16; ++n)
        notes.push_back (Change::add (newId(), "note", { { "parent", "m" }, { "start", n }, { "length", 0.25 }, { "pitch", 72 } }));
    d.apply (tx (notes));
    e.sync (d);
    CHECK (e.render (out, 12));
    onTheBeats (onsets (readWav (out), 0.01f), d.tempo(), 16, 0.012, "notes");

    // the click and the place while playing, and a change of the curve on the way
    {
        d.apply (tx ({ Change::del ("m") }));
        e.sync (d);
        e.setClick (true);
        constexpr int block = 256;
        juce::AudioBuffer<float> piece (2, block), all (2, (int) (rate * 11));
        juce::MidiBuffer none;
        all.clear();
        const auto run = [&] (int blocks, int into)
        {
            for (int i = 0; i < blocks; ++i)
            {
                piece.clear();
                e.process (piece, none, rate);
                if (into >= 0 && into + (i + 1) * block <= all.getNumSamples())
                    all.copyFrom (0, into + i * block, piece, 0, 0, block);
                if (i % 8 == 0)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
            }
            juce::MessageManager::getInstance()->runDispatchLoopUntil (60);     // then it knows where it is
        };
        run (20, -1);
        e.play (0);
        const auto blocks = all.getNumSamples() / block;
        run (blocks, 0);
        auto found = onsets (all, 0.01f);
        CHECK (! found.empty());
        const auto late = found.empty() ? 0.0 : found.front();          // until playing really begins
        for (auto& h : found)
            h -= late;
        onTheBeats (found, d.tempo(), 16, 0.004, "click");
        CHECK (isNear (e.getBeat(), d.tempo().beatAt (blocks * block / rate - late), 0.1));
        d.apply (tx (edits::clearTempo (d)));
        e.sync (d);
        e.setBeat (4);
        run (4, -1);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (500);        // for a moment after a jump it reports where it was sent
        run (170, -1);
        CHECK (isNear (e.getBeat(), 4 + 174 * block / rate * 2, 0.1));
        e.stop();
        e.setClick (false);
        run (4, -1);
    }

    // ---- phase: a track and the same one turned over are silent together
    {
        Fixture g;
        g.d.apply (tx ({ Change::set (g.clip, { { "start", 0 }, { "length", 8 }, { "source", 8 } }) }));
        g.d.apply (tx (edits::duplicateTracks (g.d, { g.track })));
        CHECK (g.d.tracks().size() == 2);
        EngineBridge p ([&] (const String&) { return hitsFile; }, false);
        const auto level = [&] { p.sync (g.d); CHECK (p.render (out, 3)); return peak (readWav (out), 0, 3); };
        const auto both = level();
        g.d.apply (tx ({ Change::set (g.track, { { "phase", true } }) }));
        CHECK (both > 0.3f && level() < 0.0001f);
        // also behind an effect and in a send
        String aux;
        g.d.apply (tx (edits::addTrack (g.d, "aux", "Aux", &aux)));
        for (auto* t : g.d.tracks())
            if (t->id != aux)
                g.d.apply (tx ({ Change::add (newId(), "insert", { { "parent", t->id }, { "effect", "eq" }, { "p1", 0.9 } }) }));
        g.d.apply (tx (edits::addSend (g.d, g.track, aux)));
        const auto withSend = level();
        g.d.apply (tx ({ Change::set (g.track, { { "phase", false } }) }));
        const auto straight = level();
        std::cout << "phase: together " << both << ", one more through a send " << withSend << ", straight " << straight << std::endl;
        CHECK (withSend > 0.05f && straight > withSend * 2.5f);
    }
}

//==============================================================================
/** A sound card that keeps what it is given. */
struct PaperCard : juce::AudioIODevice, juce::Thread
{
    PaperCard() : AudioIODevice ("Paper", "Paper"), Thread ("Paper card") {}
    ~PaperCard() override                                       { stop(); }
    juce::StringArray getOutputChannelNames() override          { return { "1", "2" }; }
    juce::StringArray getInputChannelNames() override           { return {}; }
    juce::Array<double> getAvailableSampleRates() override      { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override         { return { block }; }
    int getDefaultBufferSize() override                         { return block; }
    String open (const juce::BigInteger&, const juce::BigInteger& o, double, int) override
    {
        outs = o;
        outs.setRange (2, juce::jmax (0, o.getHighestBit() - 1), false);        // the manager asks for hundreds, and there are two
        opened = true;
        return {};
    }
    void close() override                                       { stop(); opened = false; }
    bool isOpen() override                                      { return opened; }
    void start (juce::AudioIODeviceCallback* c) override        { stop(); callback = c; if (c != nullptr) { c->audioDeviceAboutToStart (this); startThread (Priority::highest); } }
    void stop() override                                        { stopThread (3000); if (auto* c = std::exchange (callback, nullptr)) c->audioDeviceStopped(); }
    bool isPlaying() override                                   { return callback != nullptr; }
    String getLastError() override                              { return {}; }
    int getCurrentBufferSizeSamples() override                  { return block; }
    double getCurrentSampleRate() override                      { return rate; }
    int getCurrentBitDepth() override                           { return 24; }
    juce::BigInteger getActiveOutputChannels() const override   { return outs; }
    juce::BigInteger getActiveInputChannels() const override    { return {}; }
    int getOutputLatencyInSamples() override                    { return 0; }
    int getInputLatencyInSamples() override                     { return 0; }

    void run() override
    {
        juce::AudioBuffer<float> b (2, block);
        for (double next = monotonicMs(); ! threadShouldExit(); next += 1000.0 * block / rate)
        {
            callback->audioDeviceIOCallbackWithContext (nullptr, 0, b.getArrayOfWritePointers(), outs.countNumberOfSetBits(), block, {});
            {
                const juce::ScopedLock l (lock);
                heard.insert (heard.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            while (monotonicMs() < next && ! threadShouldExit())
                sleep (1);
        }
    }
    std::vector<float> take()               { const juce::ScopedLock l (lock); return std::exchange (heard, {}); }

    static constexpr int block = 256;
    static constexpr double rate = 48000;
    juce::AudioIODeviceCallback* callback = nullptr;
    juce::BigInteger outs;
    bool opened = false;
    juce::CriticalSection lock;
    std::vector<float> heard;
};

struct PaperType : juce::AudioIODeviceType
{
    PaperType() : AudioIODeviceType ("Paper") {}
    void scanForDevices() override                                          {}
    juce::StringArray getDeviceNames (bool inputs) const override           { return inputs ? juce::StringArray() : juce::StringArray ("Paper"); }
    int getDefaultDeviceIndex (bool) const override                         { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool) const override      { return d != nullptr ? 0 : -1; }
    bool hasSeparateInputsAndOutputs() const override                       { return false; }
    juce::AudioIODevice* createDevice (const String&, const String&) override   { return card = new PaperCard; }
    PaperCard* card = nullptr;
};

static void testAhead()
{
    // an engine that counts, and is too slow now and then
    struct Counting : juce::AudioIODeviceCallback
    {
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int outs, int n, const juce::AudioIODeviceCallbackContext&) override
        {
            if (const auto to = jumpTo.exchange (-1); to >= 0)
                at = to;
            if (slow && ++blocks % 12 == 0)
                juce::Thread::sleep (12);           // a block lasts 5.3 ms
            ahead->setPlace ({ at / PaperCard::rate, playing });
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < outs; ++c)
                    out[c][i] = playing ? (float) (at + i + 1) / 1.0e6f : 0.0f;
            if (playing)
                at += n;
        }
        void audioDeviceAboutToStart (juce::AudioIODevice*) override    {}
        void audioDeviceStopped() override                              {}
        Ahead* ahead = nullptr;
        std::atomic<bool> slow { false }, playing { true };
        std::atomic<int> jumpTo { -1 };
        int blocks = 0, at = 0;
    };
    // how often the counting is interrupted
    const auto breaks = [] (const std::vector<float>& v, size_t from)
    {
        int n = 0;
        for (size_t i = juce::jmax<size_t> (1, from); i < v.size(); ++i)
            n += std::abs (v[i] - v[i - 1] - 1.0e-6f) > 0.6e-6f ? 1 : 0;
        return n;
    };
    {
        Ahead ahead;
        Counting engine;
        engine.ahead = &ahead;
        auto kind = std::make_unique<PaperType>();
        auto* paper = kind.get();
        const auto type = ahead.wrap (std::move (kind));
        CHECK (type->getTypeName() == "Paper" && type->getDeviceNames() == juce::StringArray ("Paper"));
        const std::unique_ptr<juce::AudioIODevice> device (type->createDevice ("Paper", {}));
        CHECK (type->getIndexOfDevice (device.get(), false) == 0);
        juce::BigInteger both;
        both.setRange (0, 2, true);
        device->open ({}, both, 48000, 256);
        ahead.setStock (0.15);
        device->start (&engine);
        juce::Thread::sleep (300);
        paper->card->take();
        const int before = ahead.getDropouts();
        engine.slow = true;
        juce::Thread::sleep (1500);
        auto got = paper->card->take();
        std::cout << "  ahead: " << got.size() << " samples, " << breaks (got, 0) << " breaks, " << ahead.getDropouts() - before << " dropouts\n";
        CHECK (got.size() > 50000 && breaks (got, 0) == 0 && ahead.getDropouts() == before);

        // what is heard is known, not what is being made
        Ahead::Place p;
        CHECK (ahead.heard (p) && p.playing && std::abs (p.time - got.back() * 1.0e6 / 48000) < 0.05 && engine.at / 48000.0 - p.time > 0.08);

        // a jump is heard at once, and from its first sample on
        engine.slow = false;
        juce::Thread::sleep (200);
        paper->card->take();
        ahead.willJump();
        engine.jumpTo = 500000;
        juce::Thread::sleep (100);
        got = paper->card->take();
        size_t jump = 0;
        while (jump < got.size() && got[jump] < 0.45f)
            ++jump;
        std::cout << "  a jump is heard after " << jump / 48.0 << " ms\n";
        CHECK (jump < 48 * 40 && jump + 1000 < got.size() && std::abs (got[jump + 200] - (500000 + 201) / 1.0e6f) < 2.0e-6f && breaks (got, jump + 129) == 0);

        // a loop is no such jump: everything before it is played
        engine.jumpTo = 100;
        juce::Thread::sleep (300);
        got = paper->card->take();
        CHECK (breaks (got, 0) == 1);

        // somebody sings: nothing in between, and nothing is lost on the way there and back
        ahead.setStock (0);
        juce::Thread::sleep (300);
        got = paper->card->take();
        CHECK (breaks (got, 0) == 0 && ! ahead.heard (p));
        engine.slow = true;
        const auto late = ahead.getDropouts();
        juce::Thread::sleep (300);
        CHECK (ahead.getDropouts() > late);
        engine.slow = false;
        juce::Thread::sleep (100);
        paper->card->take();
        ahead.setStock (0.15);
        juce::Thread::sleep (300);
        got = paper->card->take();
        CHECK (breaks (got, 0) == 0 && ahead.heard (p));

        // half speed: twice as many samples, evenly spaced, and the place goes half as fast
        ahead.willJump();
        ahead.setHalf (true);
        engine.jumpTo = 100000;
        juce::Thread::sleep (300);
        paper->card->take();
        CHECK (ahead.heard (p));
        const auto placeBefore = p.time;
        const auto clock = juce::Time::getMillisecondCounterHiRes();
        juce::Thread::sleep (600);
        got = paper->card->take();
        ahead.heard (p);
        const auto passed = (juce::Time::getMillisecondCounterHiRes() - clock) / 1000;
        int uneven = 0;
        for (size_t i = 1; i < got.size(); ++i)
            uneven += std::abs (got[i] - got[i - 1] - 0.5e-6f) > 0.3e-6f ? 1 : 0;
        CHECK (got.size() > 20000 && uneven == 0);
        CHECK (std::abs ((p.time - placeBefore) - passed / 2) < 0.04 && std::abs (p.time - got.back() * 1.0e6 / 48000) < 0.05);
        ahead.willJump();
        ahead.setHalf (false);
        engine.jumpTo = 200000;
        juce::Thread::sleep (300);
        got = paper->card->take();
        CHECK (std::abs (got.back() - got[got.size() - 1001] - 1.0e-3f) < 2.0e-5f);

        // and stopping is heard at once
        ahead.willJump();
        engine.playing = false;
        juce::Thread::sleep (60);
        got = paper->card->take();
        CHECK (got.back() == 0 && got[got.size() - 48 * 15] == 0);
        device->close();
    }

    // the same with the real engine
    TempFolder t;
    Fixture f;
    const auto sound = t.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (1, 48000 * 12);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.25f + 0.5f * (float) i / (float) b.getNumSamples());
        std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (new juce::FileOutputStream (sound), 48000, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    EngineBridge bridge ([&] (const String&) { return sound; }, true);
    auto kind = std::make_unique<PaperType>();
    auto* paper = kind.get();
    bridge.devices().addAudioDeviceType (bridge.wrapped (std::move (kind)));
    bridge.devices().setCurrentAudioDeviceType ("Paper", true);
    CHECK (bridge.devices().initialise (0, 2, nullptr, true).isEmpty() && paper->card != nullptr);
    bridge.sync (f.d);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    CHECK (bridge.getStock() > 0.1);
    const auto took = monotonicMs();
    bridge.play (6);                // in the middle of a clip
    std::cout << "  play took " << monotonicMs() - took << " ms\n";
    juce::MessageManager::getInstance()->runDispatchLoopUntil (1000);
    const auto beat = bridge.getBeat();
    std::cout << "  beat " << beat << ", dropouts " << bridge.getDropouts() << "\n";
    CHECK (bridge.isPlaying() && beat > 7.2 && beat < 8.3);
    {
        const auto played = paper->card->take();
        size_t first = 0, falls = 0;
        while (first < played.size() && played[first] < 0.01f)
            ++first;
        for (size_t i = first + 300; i < played.size(); ++i)
            falls += played[i] < played[i - 1] - 1.0e-5f ? 1 : 0;
        std::cout << "  " << played.size() - first << " samples of a rising sound, falls " << falls << "\n";
        CHECK (first + 30000 < played.size() && falls == 0);
    }
    bridge.stop();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
    auto got = paper->card->take();
    CHECK (! got.empty() && got.back() == 0);
    bridge.setInputs (armed ({ { f.track, "nothing" } }));
    CHECK (bridge.getStock() == 0);
    bridge.setInputs ({});
    CHECK (bridge.getStock() > 0.1);

    // a project is closed while the sound card goes on asking: with and without a stock
    for (int i = 0; i < 40; ++i)
    {
        auto one = std::make_unique<EngineBridge> ([&] (const String&) { return sound; }, true);
        one->devices().addAudioDeviceType (one->wrapped (std::make_unique<PaperType>()));
        one->devices().setCurrentAudioDeviceType ("Paper", true);
        one->devices().initialise (0, 2, nullptr, true);
        one->sync (f.d);
        if (i % 2 == 1)
            one->setInputs (armed ({ { f.track, "nothing" } }));
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20 + i % 7);
    }
}

/** Anna plays into her sound card, and Boris hears it in the same track, through its fader, while his own take goes on. */
static void testListening()
{
    Session s;
    auto a = s.join ("Anna"), b = s.join ("Boris");
    const std::vector<Client*> both { a.get(), b.get() };
    CHECK (pumpUntil (both, [&] { return a->getOthers().size() == 1 && b->getOthers().size() == 1; }));
    Document d;
    String vox, bass;
    d.apply (tx (edits::addTrack (d, "audio", "Vox", &vox)));
    d.apply (tx (edits::addTrack (d, "audio", "Bass", &bass)));

    constexpr int block = 256;
    struct Person
    {
        Person (Client& c, ServerAddress at, String name, const juce::File& f, double r)
            : client (c), rate (r), engine ([] (const String&) { return juce::File(); }, false), share (at, name)
        {
            engine.setRecordingFolder (f);
            engine.onRecorded = [this] (auto r) { got.insert (got.end(), r.begin(), r.end()); };
            engine.setInputListener ([this] (auto in, int n, int samples, double r_) { share.take (in, n, samples, r_); });
        }
        ~Person()       { engine.setInputListener ({}); share.stop(); }
        void block_ (float level)
        {
            for (int i = 0; i < block; ++i, ++time)
                for (int c = 0; c < 2; ++c)
                    io.setSample (c, i, c == 0 ? level * (float) std::sin (time * 440 * juce::MathConstants<double>::twoPi / rate) : 0.0f);
            engine.process (io, midi, rate);
            out = juce::jmax (out, io.getMagnitude (0, 0, block));
        }
        String input (const String& name)       { for (auto& i : engine.getInputs()) if (i.name == name) return i.id; return {}; }
        Client& client;
        const double rate;
        EngineBridge engine;
        InputShare share;
        std::vector<EngineBridge::Recording> got;
        juce::AudioBuffer<float> io { 2, block };
        juce::MidiBuffer midi;
        double time = 0;
        float out = 0;
    };
    Person anna (*a, s.address(), "Anna", s.folder.f.getChildFile ("ra"), 44100), boris (*b, s.address(), "Boris", s.folder.f.getChildFile ("rb"), 48000);
    const auto run = [&] (double seconds, float played)
    {
        anna.out = boris.out = 0;
        const auto start = monotonicMs();
        int na = 0, nb = 0;
        for (int i = 0; monotonicMs() < start + seconds * 1000; ++i)
        {
            for (; na * block / anna.rate * 1000 < monotonicMs() - start; ++na)      anna.block_ (played);
            for (; nb * block / boris.rate * 1000 < monotonicMs() - start; ++nb)     boris.block_ (0);
            if (i % 8 == 0)
                pumpUntil (both, [] { return true; }, 1);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
    };
    run (0.1, 0);
    anna.engine.sync (d);
    boris.engine.sync (d);
    run (0.2, 0);

    const auto one = anna.input ("IN 1"), pair = anna.input ("IN 1+2");
    CHECK (anna.engine.channelsOf (one) == std::vector<int> { 0 } && anna.engine.channelsOf (pair) == (std::vector<int> { 0, 1 }) && anna.engine.channelsOf ("none").empty());
    anna.engine.setInputs (armed ({ { vox, one } }));
    boris.engine.setInputs (armed ({ { bass, boris.input ("IN 1") } }));
    run (0.2, 0.4f);
    CHECK (boris.out < 0.001f);                 // nobody asked for it yet

    boris.share.hear (b->myId(), { { vox, { a->myId() } } });
    boris.engine.setFilled ({ vox }, boris.share);
    anna.share.send (a->myId(), { { vox, { anna.engine.channelsOf (one) } } });
    run (1.0, 0.4f);
    run (0.5, 0.4f);
    const auto full = boris.out;
    std::cout << "heard " << full << " of 0.4" << std::endl;
    CHECK (full > 0.15f && full < 0.5f);
    CHECK (boris.share.takeLevel (vox) > 0.15f && boris.share.isConnected (vox));

    // the fader of that track, here as for everything in it
    d.apply (tx ({ Change::set (vox, { { "volume", -12 } }) }));
    boris.engine.sync (d);
    run (0.3, 0.4f);
    run (0.4, 0.4f);
    std::cout << "12 dB lower " << boris.out << std::endl;
    CHECK (isNear (boris.out / full, 0.25, 0.05));

    // heard while playing and recording too; his take has only his own input in it
    CHECK (boris.engine.record (0));
    run (1.0, 0.4f);
    CHECK (boris.out > full * 0.2f);
    boris.engine.stopRecording();
    run (0.2, 0.4f);
    boris.engine.stop();
    run (0.1, 0.4f);
    CHECK (boris.got.size() == 1 && boris.got[0].track == bass);
    if (! boris.got.empty())
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (boris.got[0].file));
        CHECK (r != nullptr && r->lengthInSamples > 20000);
        if (r != nullptr)
        {
            juce::AudioBuffer<float> take (1, (int) r->lengthInSamples);
            r->read (&take, 0, take.getNumSamples(), 0, true, false);
            CHECK (take.getMagnitude (0, take.getNumSamples()) < 0.001f);
        }
    }

    boris.engine.setFilled ({}, boris.share);
    boris.share.stop();
    run (0.4, 0.4f);
    run (0.3, 0.4f);
    CHECK (boris.out < 0.001f);
}

/** Playing live: input monitoring, what goes to the others, and notes for synthesizers outside. */
static void testLive()
{
    constexpr double rate = 48000;
    constexpr int block = 256;
    TempFolder folder;
    const auto file = folder.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (1, (int) rate * 20);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.1f * (float) std::sin (i * 0.02));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (file), rate, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    Document d;
    String clips, live, aux, remote, keys;
    d.apply (tx (edits::addTrack (d, "audio", "Clips", &clips)));
    d.apply (tx (edits::addTrack (d, "audio", "Live", &live)));
    d.apply (tx (edits::addTrack (d, "aux", "Aux", &aux)));
    d.apply (tx (edits::addTrack (d, "remote", "Remote", &remote)));
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    CHECK (d.find (remote)->str ("kind") == "remote" && routing::isRemote (*d.find (remote)) && ! routing::isBus (*d.find (remote)));
    for (auto& t : { clips, live })
        d.apply (tx ({ Change::add ("c" + t, "audio", { { "parent", d.activePlaylist (t)->id }, { "file", String::repeatedString ("a", 64) + ".wav" }, { "length", 20 }, { "source", 20 } }) }));
    d.apply (tx ({ Change::add ("part", "midi", { { "parent", keys }, { "start", 0 }, { "length", 64 } }), Change::add ("n", "note", { { "parent", "part" }, { "start", 2 }, { "length", 1 }, { "pitch", 72 }, { "velocity", 90 } }) }));

    struct Sink : StreamSink
    {
        std::map<String, float> top;
        void stream (const String& t, const juce::AudioBuffer<float>& b, int n, double, double) override    { top[t] = juce::jmax (top[t], b.getMagnitude (0, n)); }
    } sink;
    struct Others : TrackFiller
    {
        void fill (const String&, juce::AudioBuffer<float>& b, int start, int n, double) override
        {
            for (int c = 0; c < b.getNumChannels(); ++c)
                for (int i = 0; i < n; ++i)
                    b.addSample (c, start + i, 0.7f);
        }
    } others;

    EngineBridge e ([&] (const String&) { return file; }, false);
    e.setRecordingFolder (folder.f.getChildFile ("rec"));
    struct Sent { juce::MidiMessage m; double at; String device; };
    std::vector<Sent> sent;
    std::mutex guard;
    e.midiOuts().onSend = [&] (const String& device, const juce::MidiMessage& m, double at) { const std::scoped_lock l (guard); sent.push_back ({ m, at, device }); };
    const auto notes = [&] (bool on) { const std::scoped_lock l (guard); std::vector<Sent> all; for (auto& x : sent) if (on ? x.m.isNoteOn() : x.m.isNoteOff()) all.push_back (x); return all; };

    juce::AudioBuffer<float> io (2, block);
    juce::MidiBuffer midi;
    float out = 0;
    std::vector<EngineBridge::LivePeak> peaks;
    double heardAt = 0;
    const auto run = [&] (double seconds, float played = 0.5f)
    {
        out = 0;
        sink.top.clear();
        const auto start = monotonicMs();
        for (int i = 0; i < (int) (seconds * rate / block); ++i)
        {
            while (monotonicMs() < start + i * block * 1000.0 / rate)
                juce::Thread::sleep (1);
            for (int n = 0; n < block; ++n)
                for (int c = 0; c < 2; ++c)
                    io.setSample (c, n, c == 0 ? played * (float) std::sin ((i * block + n) * 0.05) : 0.0f);
            e.process (io, midi, rate);
            midi.clear();
            if (heardAt == 0 && io.getMagnitude (0, 0, block) > 0.02f)
                heardAt = start + i * block * 1000.0 / rate;
            out = juce::jmax (out, io.getMagnitude (0, 0, block));
            if (i % 8 == 0)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
                for (auto& p : e.takeLivePeaks (live))
                    peaks.push_back (p);
            }
        }
    };
    run (0.1);
    e.sync (d);
    run (0.3);
    String one, allMidi;
    for (auto& i : e.getInputs())
    {
        if (i.name == "IN 1")       one = i.id;
        if (i.name == "ALL MIDI")   allMidi = i.id;
    }
    CHECK (one.isNotEmpty() && allMidi.isNotEmpty());

    // notes that somebody else plays: they sound while nothing plays, and STOP ends them, on whatever channel, with and without an input
    for (int way = 0; way < 3; ++way)
    {
        if (way == 0)   { e.play (100); run (0.2); e.stop(); }
        if (way == 1)   e.setFilled ({ keys }, others);
        if (way == 2)   e.setInputs ({ { keys, { allMidi, 0, false, true } } });
        run (0.3);
        e.playNote (keys, juce::MidiMessage::noteOn (3, 60, (juce::uint8) 110));
        run (0.6);
        run (0.2);
        const auto sounds = out;
        if (way == 2)
            e.setInputs ({});               // what was held is not forgotten when the input goes
        else
            e.stop();
        run (1.0);
        run (0.3);
        std::cout << "a note from somebody else: " << sounds << ", ended: " << out << std::endl;
        CHECK (sounds > 0.01f && out < 0.001f);
        e.setFilled ({}, others);
        run (0.2);
    }

    // monitoring: heard through the track with its fader, armed or not. Its clips are silent meanwhile
    CHECK (out < 0.001f);
    e.setInputs ({ { live, { one, 0, false, true, false } } });
    run (0.3);
    run (0.3);
    const auto full = out;
    std::cout << "monitored " << full << std::endl;
    CHECK (full > 0.3f && full < 0.52f);
    CHECK (e.takeInputLevel (live) > 0.45f);
    // it neither falls silent nor crackles while TORCH runs a little faster or slower to stay with another machine
    e.play (100);
    run (0.5);
    for (const double speed : { 0.4, -0.4, 1.0, -1.0, 0.0 })
    {
        e.setSpeed (speed);
        run (0.1);
        float last = 0, before = 0, rough = 0, least = 9;
        for (int i = 0; i < (int) (0.6 * rate / block); ++i)
        {
            for (int n = 0; n < block; ++n)
            {
                io.setSample (0, n, 0.5f * (float) std::sin ((i * block + n) * 0.05));
                io.setSample (1, n, 0);
            }
            e.process (io, midi, rate);
            for (int n = 0; i > 3 && n < block; ++n)
            {
                const auto x = io.getSample (0, n);
                if (n > 1 || i > 4)
                    rough = juce::jmax (rough, std::abs (x - 2 * last + before));
                before = std::exchange (last, x);
            }
            if (i > 3)
                least = juce::jmin (least, io.getMagnitude (0, 0, block));
        }
        std::cout << "monitored at " << speed << " %: at least " << least << ", steps " << rough << std::endl;
        CHECK (least > 0.3f && rough < 0.01f);
    }
    e.stop();
    run (0.3);
    d.apply (tx ({ Change::set (live, { { "volume", -12 } }) }));
    e.sync (d);
    run (0.3);
    run (0.3);
    CHECK (isNear (out / full, 0.25, 0.03));
    d.apply (tx ({ Change::set (live, { { "volume", 0 } }), Change::set (clips, { { "mute", true } }) }));
    e.sync (d);
    e.setInputs ({ { live, { one, 0, false, true, false } } });
    e.play (0);
    run (0.4, 0);
    run (0.3, 0);
    std::cout << "its clips, while it is monitored: " << out << std::endl;
    CHECK (out < 0.001f);
    e.setInputs ({});
    run (0.4, 0);
    run (0.3, 0);
    CHECK (out > 0.05f);

    // what goes to the others: a track that is played live, but only as others hear it while the player does not monitor
    d.apply (tx ({ Change::set (clips, { { "mute", false } }) }));
    e.sync (d);
    e.stop();
    e.setInputs ({ { live, { one, 0, true, false, true } } });
    e.setStreams ({ { remote, { { live }, false, true } } }, sink);
    run (0.3);
    run (0.3);
    std::cout << "armed, not monitored: here " << out << ", there " << sink.top[remote] << std::endl;
    CHECK (out < 0.001f && sink.top[remote] > 0.3f);
    e.setInputs ({ { live, { one, 0, false, true, false } } });
    e.play (0);
    run (0.3);
    run (0.3);
    std::cout << "with clips playing: here " << out << ", there " << sink.top[remote] << std::endl;
    CHECK (out > full && sink.top[remote] < 0.52f);         // the clips of the other track are not in it
    e.setStreams ({ { remote, { {}, true, true } } }, sink);
    run (0.3);
    run (0.3);
    CHECK (isNear (sink.top[remote], out, 0.03));           // all that is heard
    e.setStreams ({}, sink);
    run (0.2);
    run (0.2);
    CHECK (sink.top.empty());

    // the other side: a remote track that carries somebody's master is heard alone
    e.setInputs ({});
    e.setFilled ({ remote }, others);
    run (0.3);
    run (0.3);
    const auto both = out;
    e.setPastMaster ({ remote });
    e.setOnly ({ remote });
    run (0.3);
    run (0.3);
    std::cout << "remote track beside the song " << both << ", alone " << out << std::endl;
    CHECK (both > out + 0.03f && out > 0.45f);
    // it does not go back to where it comes from
    e.setStreams ({ { "back", { {}, true, true } } }, sink);
    run (0.3);
    run (0.3);
    CHECK (sink.top["back"] < 0.001f);
    e.setStreams ({}, sink);
    e.setOnly ({});
    e.setPastMaster ({});
    e.setFilled ({}, others);
    e.stop();
    run (0.2, 0);

    // the wave of a recording as it comes in
    e.setInputs (armed ({ { live, one } }));
    run (0.2);
    peaks.clear();
    CHECK (e.record (0));
    run (0.6);
    float low = 0, high = 0;
    double first = 1.0e9, last = 0;
    for (auto& p : peaks)
    {
        if (p.time > 2)         // still from where it was before
            continue;
        low = juce::jmin (low, p.low[0]);
        high = juce::jmax (high, p.high[0]);
        first = juce::jmin (first, (double) p.time);
        last = juce::jmax (last, (double) p.time);
    }
    std::cout << peaks.size() << " pieces of the wave, " << low << " to " << high << ", " << first << " to " << last << " s" << std::endl;
    CHECK (peaks.size() > 60 && low < -0.45f && high > 0.45f && last > 0.35 && last < 0.9);
    e.stopRecording();
    e.stop();
    run (0.2, 0);

    // a synthesizer outside: at the right time, on its channel, and the built-in one is silent
    e.setInputs ({});
    d.apply (tx ({ Change::set (clips, { { "mute", true } }), Change::set (live, { { "mute", true } }) }));
    e.sync (d);
    e.play (0);
    run (1.6, 0);
    CHECK (out > 0.01f && notes (true).empty());
    e.stop();
    e.setMidiTargets ({ { keys, { { "synth", 5 } } } });
    e.sync (d);
    run (0.2, 0);
    e.play (2);
    run (0.3, 0);
    CHECK (out < 0.001f);
    e.stop();
    d.apply (tx ({ Change::set (clips, { { "mute", false } }), Change::set ("c" + clips, { { "start", 2 } }) }));
    e.sync (d);
    run (0.2, 0);
    { const std::scoped_lock l (guard); sent.clear(); }
    heardAt = 0;
    e.play (0);
    run (1.9, 0);
    const auto on = notes (true), offs = notes (false);
    CHECK (on.size() == 1 && ! offs.empty());
    if (! on.empty() && ! offs.empty())
    {
        std::cout << "note " << on[0].at - heardAt << " ms after the sound in the same place, lasts " << offs[0].at - on[0].at << std::endl;
        CHECK (on[0].m.getChannel() == 5 && on[0].m.getNoteNumber() == 72 && on[0].device == "synth");
        CHECK (heardAt > 0 && std::abs (on[0].at - heardAt) < 12 && std::abs (offs[0].at - on[0].at - 500) < 15);
    }
    d.apply (tx ({ Change::set (clips, { { "mute", true } }) }));
    e.sync (d);
    // what is held when the song stops is let go
    { const std::scoped_lock l (guard); sent.clear(); }
    e.play (1.8);
    run (0.3, 0);
    e.stop();
    run (0.3, 0);
    CHECK (notes (true).size() == 1 && ! notes (false).empty());

    // notes from the keyboard go through while it is monitored, from the chosen channel only
    const auto press = [&] (int channel)
    {
        { const std::scoped_lock l (guard); sent.clear(); }
        midi.addEvent (juce::MidiMessage::noteOn (channel, 50, (juce::uint8) 100), 0);
        run (0.15, 0);
        midi.addEvent (juce::MidiMessage::noteOff (channel, 50), 0);
        run (0.15, 0);
        return (int) notes (true).size();
    };
    CHECK (press (1) == 0);
    e.setInputs ({ { keys, { allMidi, 0, false, true, false } } });
    run (0.2, 0);
    CHECK (press (1) == 1 && press (3) == 1);
    CHECK (! sent.empty() && sent[0].m.getChannel() == 5);
    e.setInputs ({ { keys, { allMidi, 3, false, true, false } } });
    run (0.2, 0);
    CHECK (press (1) == 0 && press (3) == 1);
}

static void testRecording()
{
    // what the takes do to the document
    {
        Fixture f;
        const auto file = String::repeatedString ("c", 64) + ".wav";
        auto d = f.d;
        d.apply (tx (edits::addTake (d, f.track, file, 20, 3)));        // the clip there ends after 12 seconds
        CHECK (d.playlistsOf (f.track).size() == 1 && d.childrenOf (f.playlist).size() == 2);

        d.apply (tx (edits::addTake (d, f.track, file, 5, 2)));         // over the first clip: 2 s to 12 s
        CHECK (d.playlistsOf (f.track).size() == 2);
        CHECK (d.childrenOf (f.playlist).size() == 2);                  // the old playlist is as it was
        auto* active = d.activePlaylist (f.track);
        CHECK (active->id != f.playlist && d.childrenOf (active->id).size() == 4);
        double covered = 0;
        for (auto* c : d.childrenOf (active->id))
            covered += c->num ("length");
        CHECK (isNear (covered, 13));

        String keys;
        d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
        d.apply (tx (edits::addPlayed (d, keys, 3.4, 9.2, { { 60, 90, 4.1, 0.5 }, { 64, 80, 6.0, 0.5 } })));
        auto clips = d.childrenOfType (keys, "midi");
        CHECK (clips.size() == 1 && isNear (clips[0]->num ("start"), 3) && isNear (clips[0]->num ("length"), 7) && d.childrenOf (clips[0]->id).size() == 2);
        d.apply (tx (edits::addPlayed (d, keys, 5, 14, { { 70, 90, 5.5, 0.5 }, { 72, 80, 12.0, 1.5 } })));   // overdub: into the same clip
        clips = d.childrenOfType (keys, "midi");
        CHECK (clips.size() == 1 && isNear (clips[0]->num ("length"), 11) && d.childrenOf (clips[0]->id).size() == 4);
        CHECK (edits::addPlayed (d, f.track, 0, 4, { { 60, 90, 1, 1 } }).empty());
    }

    // the engine: a track is played, its sound comes back into the inputs, and is recorded
    constexpr double rate = 44100;
    constexpr int block = 256;
    TempFolder folder;
    const auto click = folder.f.getChildFile ("click.wav");
    {
        juce::AudioBuffer<float> b (1, 44100 * 3);
        b.clear();
        for (int at : { 22050, 66150, 110250 })
            for (int i = 0; i < 200; ++i)
                b.setSample (0, at + i, 0.5f * (1.0f - (float) i / 200));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (click), rate, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }

    Document d;
    String from, to, second, keys;
    d.apply (tx (edits::addTrack (d, "audio", "From", &from)));
    d.apply (tx (edits::addTrack (d, "audio", "To", &to)));
    d.apply (tx (edits::addTrack (d, "audio", "Second", &second)));
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    d.apply (tx ({ Change::set (keys, { { "volume", -60 } }) }));       // its synth would come back into the inputs
    d.apply (tx ({ Change::add ("c", "audio", { { "parent", d.activePlaylist (from)->id }, { "file", String::repeatedString ("a", 64) + ".wav" }, { "length", 3 }, { "source", 3 } }) }));

    EngineBridge e ([&] (const String&) { return click; }, false);
    e.setRecordingFolder (folder.f.getChildFile ("rec"));
    std::vector<EngineBridge::Recording> got;
    e.onRecorded = [&] (auto r) { got.insert (got.end(), r.begin(), r.end()); };

    juce::AudioBuffer<float> io (2, block);
    juce::MidiBuffer midi;
    io.clear();
    float outL = 0, outR = 0;
    const auto run = [&] (double seconds)
    {
        const auto start = monotonicMs();       // at real speed, because MIDI goes by the clock
        for (int i = 0; i < (int) (seconds * rate / block); ++i)
        {
            while (monotonicMs() < start + i * block * 1000.0 / rate)
                juce::Thread::sleep (1);
            e.process (io, midi, rate);
            midi.clear();
            outL = juce::jmax (outL, io.getMagnitude (0, 0, block)); outR = juce::jmax (outR, io.getMagnitude (1, 0, block));
            io.applyGain (1, 0, block, 0.5f);       // the right input is quieter
            if (i % 8 == 0)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    };
    run (0.1);
    e.sync (d);
    run (0.2);

    const auto inputs = e.getInputs();
    const auto idOf = [&] (const String& name) { for (auto& i : inputs) if (i.name == name) return i.id; return String(); };
    CHECK (idOf ("IN 1").isNotEmpty() && idOf ("IN 2").isNotEmpty() && idOf ("IN 1+2").isNotEmpty() && idOf ("ALL MIDI").isNotEmpty());

    CHECK (! e.record (0));                          // nothing is armed
    e.stop();
    run (0.1);
    // notes come back also where a clip lies already, and from one channel only; the clip itself stays as it is
    for (int full = 0; full < 3; ++full)
        for (int channel : { 0, 2 })
        {
            auto now = d;
            const auto clip = newId();
            if (full > 0)
                now.apply (tx ({ Change::add (clip, "midi", { { "parent", keys }, { "name", "c" }, { "start", 0 }, { "length", 16 } }) }));
            if (full > 1)
                now.apply (tx ({ edits::addNote (clip, { 40, 90, 1.0, 1.0 }) }));
            e.sync (now);
            e.setInputs ({ { keys, { idOf ("MIDI Input"), channel, true } } });
            e.setBeat (0);
            run (0.2);
            got.clear();
            CHECK (e.record (0));
            run (0.5);
            const auto at = e.getBeat();
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 80), 0);
            midi.addEvent (juce::MidiMessage::noteOn (2, 64, (juce::uint8) 101), 0);
            run (0.25);
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), 10);
            midi.addEvent (juce::MidiMessage::noteOff (2, 64), 10);
            run (0.25);
            midi.addEvent (juce::MidiMessage::noteOn (2, 67, (juce::uint8) 70), 0);      // still down at the end
            run (0.25);
            e.stop();
            run (0.2);
            midi.addEvent (juce::MidiMessage::noteOff (2, 67), 0);
            CHECK (got.size() == 1);
            for (auto& r : got)
            {
                CHECK (r.track == keys && r.notes.size() == (channel == 0 ? 3u : 2u));
                for (auto& n : r.notes)
                    CHECK (n.pitch == 67 ? isNear (n.start, at + 1, 0.12) && isNear (n.length, 0.5, 0.12) : isNear (n.start, at, 0.06) && isNear (n.length, 0.5, 0.12));
            }
            got.clear();
            e.setInputs ({});
            e.sync (d);
            e.setBeat (0);
            run (0.1);
        }
    e.setInputs (armed ({ { to, idOf ("IN 1+2") }, { second, idOf ("IN 2") }, { keys, idOf ("MIDI Input") } }));
    run (0.2);
    io.clear();
    CHECK (e.record (0));
    CHECK (e.isPlaying() && e.isRecording());
    run (0.7);

    // somebody else edits meanwhile; the recording must go on without a gap
    d.apply (tx ({ Change::set (from, { { "name", "Renamed" }, { "volume", -1 } }) }));
    d.apply (tx (edits::addTrack (d, "audio", "New")));
    e.sync (d);
    const auto firstNote = e.getBeat();
    midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 101), 0);
    run (0.25);
    midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);     // pedal down
    midi.addEvent (juce::MidiMessage::noteOff (1, 64), 10);
    run (0.5);
    midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
    run (1.2);
    e.stopRecording();
    CHECK (e.isPlaying() && ! e.isRecording());
    run (0.2);
    e.stop();
    run (0.1);

    std::cout << "out " << outL << " " << outR << std::endl;
    CHECK (got.size() == 3);
    for (auto& r : got)
    {
        std::cout << (r.track == to ? "stereo" : r.track == second ? "mono" : "midi") << ": start " << r.start << " length " << r.length << std::endl;
        if (r.track == keys)
        {
            CHECK (r.notes.size() == 1);
            if (r.notes.empty())
                continue;
            CHECK (r.notes[0].pitch == 64 && r.notes[0].velocity == 101);
            std::cout << "  note at " << r.notes[0].start << " for " << r.notes[0].length << ", played at " << firstNote << std::endl;
            CHECK (isNear (r.notes[0].start, firstNote, 0.06));
            CHECK (isNear (r.notes[0].length, 0.5, 0.12));          // as long as the key was held: 0.25 s at 120 bpm
            CHECK (r.controls.size() == 2 && r.controls[0].key == "64" && isNear (r.controls[0].value, 1) && isNear (r.controls[1].value, 0) && isNear (r.controls[1].start - r.notes[0].start, 1.5, 0.12));
            continue;
        }
        CHECK (isNear (r.length, 2.65, 0.05) && r.file.existsAsFile());
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (r.file));
        CHECK (reader != nullptr && (int) reader->numChannels == (r.track == to ? 2 : 1));
        if (reader == nullptr)
            continue;
        juce::AudioBuffer<float> b ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&b, 0, b.getNumSamples(), 0, true, true);
        for (int c = 0; c < b.getNumChannels(); ++c) std::cout << "  peak " << b.getMagnitude (c, 0, b.getNumSamples()) << std::endl;
        std::vector<double> found;
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > 0.05f && (found.empty() || r.start + i / rate - found.back() > 0.1))
                found.push_back (r.start + i / rate);
        if (found.size() != 3) std::cout << "  found " << found.size() << " peak " << b.getMagnitude (0, b.getNumSamples()) << std::endl;
        CHECK (found.size() == 3);
        for (size_t i = 0; i < juce::jmin (found.size(), (size_t) 3); ++i)
        {
            // the loop here takes one block, which no real sound card would leave unreported
            const auto late = (found[i] - (0.5 + (double) i)) * rate - block;
            std::cout << "  click " << i << " is off by " << late << " samples" << std::endl;
            CHECK (std::abs (late) < 5);
        }
    }
    e.sync (d);

    // counted in from before the song: what is recorded begins where it was asked for, and four beats click before it
    got.clear();
    e.setInputs (armed ({ { to, idOf ("IN 1+2") } }));
    e.setClick (false);
    run (0.2);
    io.clear();
    // the engine waits for the sound card to come to the new place, so that has to run meanwhile
    const auto recordWhileRunning = [&] (double beat, double countIn)
    {
        std::atomic<bool> done { false };
        std::thread card ([&]
        {
            juce::AudioBuffer<float> b (2, block);
            juce::MidiBuffer none;
            while (! done)
            {
                b.clear();
                e.process (b, none, rate);
                juce::Thread::sleep (5);
            }
        });
        const bool ok = e.record (beat, false, countIn);
        done = true;
        card.join();
        return ok;
    };
    CHECK (recordWhileRunning (0, 4));
    CHECK (e.isRecording() && e.getBeat() < -3.5);
    int ticks = 0;
    double quiet = 1, before = 0, last = 0;
    while (e.getBeat() < 5 && before < 12)
    {
        const auto beat = e.getBeat();
        outL = 0;
        run (0.02);
        if (beat < -0.02 && outL > 0.05f && quiet > 0.1)
            ++ticks;
        quiet = outL > 0.05f ? 0 : quiet + 0.02;
        before += 0.02;
        last = beat;
    }
    std::cout << "counted " << ticks << ", came to " << last << std::endl;
    CHECK (ticks == 4);
    e.stop();
    run (0.3);
    CHECK (got.size() == 1 && isNear (got[0].start, 0, 0.01) && got[0].length > 2.3);
    if (got.size() == 1)
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (got[0].file));
        CHECK (reader != nullptr);
        if (reader != nullptr)
        {
            juce::AudioBuffer<float> b (1, (int) reader->lengthInSamples);
            reader->read (&b, 0, b.getNumSamples(), 0, true, false);
            int first = 0;
            while (first < b.getNumSamples() && std::abs (b.getSample (0, first)) < 0.05f)
                ++first;
            const auto late = (got[0].start + first / rate - 0.5) * rate - block;
            std::cout << "  length " << got[0].length << " file " << b.getNumSamples() / rate << " peak " << b.getMagnitude (0, b.getNumSamples()) << " first " << first / rate << std::endl;
            std::cout << "  first click is off by " << late << " samples" << std::endl;
            CHECK (std::abs (late) < 5);
        }
    }

    // stopped while it still counts: nothing was recorded
    got.clear();
    run (0.1);
    io.clear();
    CHECK (recordWhileRunning (8, 3.5));
    CHECK (isNear (e.getBeat(), 3.5, 0.2));
    run (0.8);
    e.stop();
    run (0.3);
    CHECK (got.empty());
    CHECK (recordWhileRunning (0, 0) && isNear (e.getBeat(), 0, 0.2));       // and none without it
    e.stop();
    run (0.2);
}

/** What the pencil draws: samples, automation and tempo. */
void testPencil()
{
    std::vector<float> values;
    for (int i = 0; i < 1000; ++i)
        values.push_back ((float) std::sin (i * 0.1) * 0.9f);
    const auto text = draw::toText (values);
    const auto back = draw::parse (text);
    CHECK (back.size() == values.size() && draw::toText (back) == text && isNear (back[17], values[17], 1.0e-6) && back[40] < 0);
    CHECK (draw::parse ("?? no ??").size() == 0);
    for (const auto turns : { 0.0, 0.25, 0.5, 0.75, 1.0, 1.25, -0.25 })
        CHECK (isNear (draw::waveAt (turns), draw::triangleAt (turns), 1.0e-9));       // both begin upwards from the middle
    CHECK (isNear (draw::triangleAt (0.125), 0.5) && isNear (draw::triangleAt (0.375), 0.5) && isNear (draw::triangleAt (0.875), -0.5));

    TempFolder folder;
    folder.f.createDirectory();
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    for (int bits : { 16, 24, 32 })
    {
        // a sound with a click in it
        const auto original = folder.f.getChildFile ("sound" + String (bits) + ".wav");
        constexpr int length = 100000, click = 70000;
        juce::AudioBuffer<float> sound (2, length);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < length; ++i)
                sound.setSample (c, i, 0.25f * (float) std::sin (i * 0.05 + c));
        sound.setSample (1, click, 0.95f);
        {
            juce::WavAudioFormat wav;
            auto* stream = new juce::FileOutputStream (original);
            std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (stream, 48000, 2, bits, {}, 0));
            CHECK (w != nullptr && w->writeFromAudioSampleBuffer (sound, 0, length));
        }

        const String file = String (bits) + String::repeatedString ("a", 62) + ".wav";
        Document d;
        const auto edit = [&] (const Changes& c) { d.apply ({ newId(), "a", c }); };
        edit ({ Change::add ("t", "track", { { "kind", "audio" }, { "playlist", "p" } }), Change::add ("p", "playlist", { { "parent", "t" } }),
                Change::add ("c", "audio", { { "parent", "p" }, { "file", file }, { "length", (double) length / 48000 }, { "source", (double) length / 48000 } }) });
        CHECK (warp::soundOf (d, *d.find ("c")).file == file && draw::add (d, file, {}).empty());
        const auto keyBefore = freeze::clipsKey (d, "t");

        // drawn over the click, and somewhere else across the place where the copy goes to its next block
        const auto smooth = [] (int i) { return 0.25f * (float) std::sin (i * 0.05 + 1); };
        draw::Stroke s { click - 2, 1, {} }, other { 65500, 0, std::vector<float> (100, 0.5f) };
        for (int i = 0; i < 5; ++i)
            s.values.push_back (smooth (click - 2 + i));
        const Transaction first { newId(), "a", draw::add (d, file, s) };
        const auto undo = d.inverseOf (first);
        d.apply (first);
        const auto name = warp::soundOf (d, *d.find ("c")).file;
        CHECK (warp::isMade (name) && draw::isDrawn (name) && freeze::clipsKey (d, "t") != keyBefore);
        CHECK (warp::soundOf (freeze::only (d, "t"), *d.find ("c")).file == name);
        edit (draw::add (d, file, other));
        CHECK (warp::soundOf (d, *d.find ("c")).file != name && draw::strokesOf (d, file).size() == 2);

        // the same after it was saved and opened
        Document opened;
        CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (d.toVar())), opened) && opened == d
               && warp::soundOf (opened, *opened.find ("c")).file == warp::soundOf (d, *d.find ("c")).file);

        bool ready = false;
        warp::Warper warper (folder.f.getChildFile ("Warped" + String (bits)), [&] (const String& n) { return warp::isMade (n) ? File() : original; }, [&] { ready = true; });
        const auto wait = [&]
        {
            ready = false;
            warper.follow (d);
            for (int i = 0; i < 300 && ! ready; ++i)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            return ready && warper.waiting() == 0;
        };
        CHECK (wait());
        const auto copy = warper.get (warp::soundOf (d, *d.find ("c")).file);
        std::unique_ptr<juce::AudioFormatReader> a (formats.createReaderFor (original)), b (formats.createReaderFor (copy));
        CHECK (b != nullptr && b->lengthInSamples == length && b->bitsPerSample == (unsigned) bits && b->sampleRate == 48000);
        if (b == nullptr)
            continue;
        juce::AudioBuffer<float> x (2, length), y (2, length);
        a->read (&x, 0, length, 0, true, true);
        b->read (&y, 0, length, 0, true, true);
        int changed = 0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < length; ++i)
            {
                const bool drawn = c == 1 ? i >= click - 2 && i < click + 3 : i >= 65500 && i < 65600;
                if (drawn)  changed += isNear (y.getSample (c, i), c == 1 ? smooth (i) : 0.5f, 1.0e-4) ? 0 : 1;
                else        changed += x.getSample (c, i) == y.getSample (c, i) ? 0 : 1;        // not a bit of anything else
            }
        CHECK (changed == 0);
        a.reset();
        b.reset();

        // a warped clip is made from the copy with the drawing
        auto warped = d;
        warped.apply ({ newId(), "a", { Change::set ("c", { { "warp", true }, { "tempo", 100 } }) } });
        CHECK (warp::recipeOf (warped, *warped.find ("c")).file == warp::soundOf (d, *d.find ("c")).file);

        // the engine plays it: the click is gone
        EngineBridge e ([&] (const String& n) { return warp::isMade (n) ? warper.get (n) : original; }, false);
        const auto wavOut = folder.f.getChildFile ("out.wav");
        const auto loudest = [&] { e.sync (d); CHECK (e.render (wavOut, 2.0)); return peak (readWav (wavOut), 1.4, 1.5); };
        CHECK (loudest() < 0.3);
        // what lies completely below a new stroke goes, and all of it can be taken away
        edit (draw::add (d, file, { 65000, 0, std::vector<float> (2000, 0.1f) }));
        CHECK (draw::strokesOf (d, file).size() == 2);
        edit (draw::restore (d, file));
        CHECK (warp::soundOf (d, *d.find ("c")).file == file && loudest() > 0.7);
        CHECK (undo.size() == 1 && undo[0].kind == Change::Kind::del);
        warper.stop();
    }

    // two people in the same part of a sound collide, in different parts they do not
    {
        Document d;
        const String file = String::repeatedString ("a", 64) + ".wav";
        const auto foot = [&] (juce::int64 at, int channel) { return Footprint::of (d, { newId(), "a", draw::add (d, file, { at, channel, std::vector<float> (50, 0.1f) }) }); };
        CHECK (foot (1000, 0).collidesWith (foot (1020, 0)) && ! foot (1000, 0).collidesWith (foot (90000, 0)) && ! foot (1000, 0).collidesWith (foot (1000, 1)));
    }

    // a wave: one round for each beat
    const auto w = draw::wave (4, 8, 0.5, 0.3, 1);
    automation::Line line;
    for (auto& p : w)
        line.push_back ({ p.beat, p.value });
    CHECK (isNear (w.front().beat, 4) && isNear (w.back().beat, 8) && isNear (automation::valueAt (line, 4.25, 0), 0.8, 0.001) && isNear (automation::valueAt (line, 6.75, 0), 0.2, 0.001)
           && isNear (automation::valueAt (line, 7.5, 0), 0.5, 0.001));
    CHECK (draw::wave (0, 4000, 0.5, 0.3, 0.0625).size() <= 5002);
    Document d;
    const auto edit = [&] (const Changes& c) { d.apply ({ newId(), "a", c }); };
    edit ({ Change::add ("t", "track", { { "kind", "audio" } }) });
    const automation::Target volume { "t", "volume" };
    edit (automation::addPoint (volume, 0, 0.9, "p1"));
    edit (automation::write (d, volume, line, 0.9));
    const auto written = automation::lineOf (d, volume);
    CHECK (isNear (automation::valueAt (written, 4.25, 0), 0.8, 0.012) && isNear (automation::valueAt (written, 6.75, 0), 0.2, 0.012));
    CHECK (isNear (automation::valueAt (written, 3, 0), 0.9) && isNear (automation::valueAt (written, 9, 0), 0.9));

    // the tempo curve is drawn over, and stays as it was on both sides
    edit (edits::addTempo (d, 0, 100, "q1"));
    edit (edits::addTempo (d, 16, 132, "q2"));
    edit (edits::writeTempo (d, { { 4, 150 }, { 6, 150 }, { 8, 90 } }));
    const auto bpm = [&] (double beat) { return d.tempo().bpmAt (beat); };
    CHECK (isNear (bpm (2), 104, 0.02) && isNear (bpm (12), 124, 0.02) && isNear (bpm (20), 132) && isNear (bpm (5), 150, 0.02) && isNear (bpm (7), 120, 0.3));
    edit ({ Change::del ("q2"), Change::set ("q1", { { "hold", true } }) });
    edit (edits::writeTempo (d, { { 0, 80 }, { 2, 90 } }));
    CHECK (isNear (bpm (0), 80) && isNear (bpm (1), 85, 0.3) && isNear (bpm (3), 100, 0.1));
}

//==============================================================================
namespace
{
/** A program without windows and sound. */
struct DeskOnPaper : ai::Desk
{
    Document d;
    Now n;
    History history;
    String step = "s";
    juce::StringArray chosen;

    void begin() override                               { step = newId(); }
    const Document& doc() const override                { return d; }
    String perform (Changes c) override
    {
        if (auto* f = d.find (freeze::frozenTrackOf (d, c)))
            return f->str ("name") + " is frozen";
        if (c.empty())
            return {};
        const auto t = tx (std::move (c));
        history.record (d, t, step);
        d.apply (t);
        return {};
    }
    void undo() override                                { if (auto c = history.undo (d, "A"); ! c.empty()) d.apply (tx (c)); }
    Now now() const override                            { return n; }
    void play() override                                { n.playing = true; }
    void stop() override                                { n.playing = n.recording = false; }
    void record() override                              { n.recording = n.playing = ! n.armed.empty(); }
    void locate (double b) override                     { n.beat = b; }
    void setLoop (const Loop& l) override               { n.loop = l; }
    void setClick (bool on) override                    { n.click = on; }
    void setSolo (const String& t, bool on) override    { if (on) n.solo.insert (t); else n.solo.erase (t); }
    void setArmed (const String& t, bool on) override   { if (on) n.armed.insert (t); else n.armed.erase (t); }
    bool canChangeTempo() override                      { return ! n.recording; }
    std::vector<Plugin> plugins() const override
    {
        std::vector<Plugin> out;
        for (auto& e : Effect::all())
            out.push_back ({ e.id, e.name });
        out.push_back ({ comp1, "Comp: One" });
        out.push_back ({ synth1, "Synth", "Acme", "Instrument|Synth" });
        out.push_back ({ PluginRef { 77, "NeuroComp", false }.toString(), "NeuroComp" });
        return out;
    }
    std::vector<Knob> knobs (const String& insert) const override
    {
        std::vector<Knob> out;
        if (auto* e = Effect::find (d.find (insert)->str ("effect")))
            for (size_t i = 0; i < e->knobs.size(); ++i)
                out.push_back ({ "p" + String (i), e->knobs[i].label, e->knobs[i].text (d.find (insert)->num (("p" + String (i)).toRawUTF8())) });
        return out;
    }
    String textOf (const String& insert, const String& key, double v) const override
    {
        return Effect::find (d.find (insert)->str ("effect"))->knobs[(size_t) key.substring (1).getIntValue()].text (v);
    }
    std::optional<double> placeOf (const String& insert, const String& key, const String& text) const override
    {
        return ai::placeFor (text, [&] (double v) { return textOf (insert, key, v); });
    }
    juce::StringArray menu() const override             { return { "Zoom in", "Zoom to fit", "Mixer" }; }
    bool choose (const String& m) override              { chosen.add (m); return true; }
    bool asksFirst (const String& m) const override     { return m == "Mixer"; }
    juce::StringArray menuPlaces() const override       { return { "VIEW > Zoom to fit (Alt+A)", "VIEW > Mixer (Ctrl+=)" }; }
    juce::StringArray did;                              ///< what only the program itself can do
    void select (const std::vector<String>& t, const std::set<String>& c, juce::Range<double> r) override
    {
        did.add ("select " + String (t.size()) + " " + String (c.size()) + " " + String (r.getStart()) + "-" + String (r.getEnd()));
        n.clips = c;
    }
    bool openPlugin (const String&) override            { did.add ("open"); return true; }
    String freeze (const std::vector<String>& t, bool on) override              { did.add ((on ? "freeze " : "unfreeze ") + String (t.size())); return {}; }
    void hide (const std::vector<String>& t, bool on) override                  { did.add ((on ? "hide " : "show ") + String (t.size())); }
    String splitToMono (const std::vector<String>& t) override                  { did.add ("split " + String (t.size())); return {}; }
    String quantise (const std::set<String>& c, double grid) override
    {
        for (auto& id : c)
            for (auto* e = d.find (id); e != nullptr; e = d.find (e->parent()))
                if (e->flag ("freeze"))
                    return "it is frozen";
        did.add ("quantise " + String (c.size()) + " " + String (grid));
        return {};
    }
    String measure (const Render& r, bool spectrum) override   { did.add ("measure " + String (r.beats.getStart()) + "-" + String (r.beats.getEnd()) + " " + String (r.tracks.size()) + (spectrum ? " spectrum" : "")); return {}; }
    String render (const Render& r) override            { did.add ("render " + r.format + (r.plugins ? " with " : " without ") + String (r.beats.getStart()) + "-" + String (r.beats.getEnd()) + (r.tracks.empty() ? String() : " " + String (r.tracks.size()) + " tracks")); return {}; }
    void chat (const String& s) override                { did.add ("chat " + s); }
    bool loading = false;
    After after;
    bool isBusy() const override                       { return loading; }
    After takeAfter() override                         { return std::exchange (after, After()); }
    juce::StringArray templates() const override       { return { "Bass/Jam Bass", "Rhodes" }; }
    String addTemplate (const String& t, const String& name) override                   { did.add ("template " + t + " " + name); return {}; }
    String saveTemplate (const String&, const String& name) override                    { did.add ("keep " + name); return name == "Rhodes" ? "there is already one" : ""; }
    String addAudio (const juce::File& f, const String& t, double beat, double bpm) override
    {
        did.add ("audio " + f.getFileName() + (t.isEmpty() ? " new " : " on it ") + String (beat) + " " + String (bpm));
        return {};
    }
    String loadPads (const String&, const std::vector<PadFile>& all) override
    {
        for (auto& x : all)
            did.add ("pad " + String (x.note) + " " + x.file.getFullPathName() + (x.chokes ? " chokes" : ""));
        return {};
    }

    String run (const String& tool, const String& arguments)    { return ai::run (*this, tool, juce::JSON::parse (arguments)); }
    const Entity* track (const String& name) const
    {
        for (auto* t : d.tracks())
            if (t->str ("name") == name)
                return t;
        return nullptr;
    }
};

/** Answers like LM Studio, with what it is told to. */
struct FakeServer : juce::Thread
{
    juce::StreamingSocket listener;
    int port = 0;
    juce::CriticalSection lock;
    std::vector<std::pair<String, String>> asked;                       ///< path, body
    String authorisation;
    std::function<std::pair<int, String> (const String& path, const String& body)> reply;
    juce::MemoryBlock file;

    FakeServer() : Thread ("fake server")
    {
        listener.createListener (0, "127.0.0.1");
        port = listener.getBoundPort();
        startThread();
    }
    ~FakeServer() override      { signalThreadShouldExit(); listener.close(); stopThread (5000); }
    String address() const      { return "http://127.0.0.1:" + String (port); }
    std::vector<String> bodies (const String& path)
    {
        const juce::ScopedLock l (lock);
        std::vector<String> out;
        for (auto& [p, b] : asked)
            if (p == path)
                out.push_back (b);
        return out;
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            std::unique_ptr<juce::StreamingSocket> s (listener.waitForNextConnection());
            if (s == nullptr)
                return;
            std::string text;
            size_t end = std::string::npos;
            int length = 0;
            char block[4096];
            while (s->waitUntilReady (true, 3000) == 1)
            {
                const auto n = s->read (block, sizeof (block), false);
                if (n <= 0)
                    break;
                text.append (block, (size_t) n);
                if (end == std::string::npos && (end = text.find ("\r\n\r\n")) != std::string::npos)
                    length = String (text.substr (0, end)).fromFirstOccurrenceOf ("Content-Length:", false, true).getIntValue();
                if (end != std::string::npos && text.size() >= end + 4 + (size_t) length)
                    break;
            }
            if (end == std::string::npos)
                continue;
            const String head (text.substr (0, end)), path (head.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false));
            const auto body = String::fromUTF8 (text.data() + end + 4, length);
            std::pair<int, String> r;
            {
                const juce::ScopedLock l (lock);
                asked.push_back ({ path, body });
                authorisation = head.fromFirstOccurrenceOf ("Authorization:", false, true).upToFirstOccurrenceOf ("\r\n", false, false).trim();
                r = path == "/file.bin" ? std::pair<int, String> { 200, {} } : reply (path, body);
            }
            const auto* data = path == "/file.bin" ? (const char*) file.getData() : r.second.toRawUTF8();
            const auto size = path == "/file.bin" ? file.getSize() : r.second.getNumBytesAsUTF8();
            const auto answer = "HTTP/1.1 " + String (r.first) + " X\r\nContent-Length: " + String ((int) size) + "\r\nConnection: close\r\n\r\n";
            s->write (answer.toRawUTF8(), (int) answer.getNumBytesAsUTF8());
            for (size_t at = 0; at < size;)
            {
                if (s->waitUntilReady (false, 3000) != 1)       // Windows does not wait by itself
                    break;
                const auto n = s->write (data + at, (int) juce::jmin ((size_t) 60000, size - at));
                if (n <= 0)
                    break;
                at += (size_t) n;
            }
        }
    }

    static String says (const String& text)
    {
        // in pieces, as it is written
        String out;
        for (int i = 0; i < text.length(); i += 5)
            out << "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":" << juce::JSON::toString (text.substring (i, i + 5)) << "},\"finish_reason\":null}]}\n\n";
        return out + "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n";
    }
    static String calls (std::vector<std::pair<String, String>> all)
    {
        String out;
        int i = 0;
        for (auto& [name, arguments] : all)
        {
            out << "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":" << i << ",\"id\":\"c" << i << "\",\"type\":\"function\",\"function\":{\"name\":\"" << name << "\",\"arguments\":\"\"}}]}}]}\n\n";
            for (int k = 0; k < arguments.length(); k += 7)
                out << "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":" << i << ",\"function\":{\"arguments\":" << juce::JSON::toString (arguments.substring (k, k + 7)) << "}}]}}]}\n\n";
            ++i;
        }
        return out + "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\ndata: [DONE]\n\n";
    }
};
}

/** A click of somebody else in the window of a plugin, which is a window inside of ours. */
void testClicks()
{
    if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
    {
        std::cout << "no screen" << std::endl;
        return;
    }
    struct Page : juce::Component
    {
        std::vector<juce::Point<float>> pressed;
        int released = 0;
        void mouseDown (const juce::MouseEvent& e) override     { pressed.push_back (e.position); }
        void mouseUp (const juce::MouseEvent&) override         { ++released; }
    };
    const auto wait = [] (int ms, std::function<bool()> until) { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (5); return until(); }, ms); };
    // it must be seen: Windows gives a window made with JUCE no click where it is covered
    struct Plate : juce::Component
    {
        Plate (juce::Rectangle<int> r)
        {
            setBounds (r);
            setOpaque (true);
            setAlwaysOnTop (true);
            addToDesktop (juce::ComponentPeer::windowIgnoresKeyPresses);
            setVisible (true);
        }
        void paint (juce::Graphics& g) override     { g.fillAll (juce::Colours::black); }
    };
    const auto corner = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea.getPosition();
    Plate window (juce::Rectangle<int> (400, 300) + corner);
    CHECK (! clickInside (window, window.localPointToGlobal (juce::Point<float> (100, 100))));      // nothing lies in it yet
    Page page;
    page.setBounds (40, 30, 300, 200);
    page.setOpaque (true);
   #if JUCE_LINUX
    page.setAlwaysOnTop (true);     // there JUCE goes by the order of its own windows, not by which one lies in which
   #endif
    page.addToDesktop (juce::ComponentPeer::windowIgnoresKeyPresses, window.getWindowHandle());
    page.setVisible (true);
    wait (400, [] { return false; });

    int heard = 0;
    ButtonWatch watch (window, [&] (juce::Point<float>, bool) { ++heard; });
    const auto mouse = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();
    CHECK (clickInside (window, window.localPointToGlobal (juce::Point<float> (140, 90))));
    CHECK (wait (3000, [&] { return page.pressed.size() == 1 && page.released == 1; }));
    CHECK (page.pressed.size() == 1 && page.pressed[0].getDistanceFrom ({ 100, 60 }) < 2.5f);
    wait (200, [] { return false; });
    std::cout << "heard " << heard << std::endl;
   #if JUCE_WINDOWS
    CHECK (heard == 0);         // or it would go back to whoever sent it
   #endif
   #if JUCE_WINDOWS
    // for an observer the plugin is asleep, but the clicks of the others still arrive
    const auto place = window.localPointToGlobal (juce::Point<float> (60, 50));
    setInputInside (window, false);
    CHECK (! isCovered (window, place) && clickInside (window, place));
    CHECK (wait (3000, [&] { return page.pressed.size() == 2 && page.released == 2; }));
    CHECK (page.pressed.back().getDistanceFrom ({ 20, 20 }) < 2.5f);
    wait (200, [] { return false; });
    setInputInside (window, true);
    {
        Plate above (juce::Rectangle<int> (100, 100) + corner);
        above.toFront (false);
        wait (200, [] { return false; });
        CHECK (isCovered (window, place));
        CHECK (! isCovered (window, window.localPointToGlobal (juce::Point<float> (300, 200))));
    }
    wait (200, [] { return false; });
    CHECK (! isCovered (window, place));
   #endif
    CHECK (juce::Desktop::getInstance().getMainMouseSource().getScreenPosition().getDistanceFrom (mouse) < 2);
    CHECK (countStrangeWindows() == 0);
}

/** Programs outside that use the tools themselves. */
void testClaudeCode()
{
    using Kind = ai::ClaudeCode::Event::Kind;
    const auto folder = File::createTempFile ("");
    folder.createDirectory();

    {
        // the key is not among the arguments, and a conversation from a project can't bring an option or a file along
        ai::ClaudeCode::Order o;
        o.address = "http://127.0.0.1:1/mcp";
        o.key = "secret";
        o.conversation = "d7e3baff-57c6-4dbc-b717-adbebfbe47fa";
        const auto a = ai::ClaudeCode::arguments (o, folder.getChildFile ("i.txt"));
        CHECK (! a.joinIntoString (" ").contains ("secret") && a[a.indexOf ("--tools") + 1].isEmpty() && a.contains ("--strict-mcp-config") && a[a.indexOf ("--resume") + 1] == o.conversation);
        CHECK (! a.contains ("--model") && juce::JSON::parse (a[a.indexOf ("--mcp-config") + 1])["mcpServers"]["torch"]["url"].toString() == o.address);
        for (auto* bad : { "", "--dangerously-skip-permissions-please", "/home/somebody/else/conversation.jsonl", "-7e3baff-57c6-4dbc-b717-adbebfbe47fa" })
        {
            o.conversation = bad;
            CHECK (! ai::ClaudeCode::arguments (o, {}).contains ("--resume"));
        }
    }
    {
        const auto one = [] (const char* line) { const auto all = ai::ClaudeCode::read (line); return all.size() == 1 ? all.front() : ai::ClaudeCode::Event { Kind::failed, "?" }; };
        const auto begun = one (R"({"type":"system","subtype":"init","session_id":"abc","tools":["mcp__torch__set_tempo"],"model":"m","apiKeySource":"none"})");
        CHECK (begun.kind == Kind::begun && begun.text == "abc" && begun.model == "m" && ! begun.paidByUse);
        CHECK (one (R"({"type":"system","subtype":"init","session_id":"abc","tools":["mcp__torch__set_tempo"],"apiKeySource":"ANTHROPIC_API_KEY"})").paidByUse);
        // anything that is not ours ends it
        for (auto* tools : { R"(["mcp__torch__set_tempo","Bash"])", R"(["mcp__other__set_tempo"])", "[]", "null" })
            CHECK (one ((R"({"type":"system","subtype":"init","session_id":"abc","tools":)" + String (tools) + "}").toRawUTF8()).kind == Kind::failed);
        CHECK (one (R"({"type":"stream_event","event":{"type":"content_block_start","content_block":{"type":"text","text":""}}})").kind == Kind::newText);
        const auto text = one (R"({"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"text_delta","text":"Done"}}})");
        CHECK (text.kind == Kind::text && text.text == "Done");
        CHECK (one (R"({"type":"stream_event","event":{"type":"content_block_start","content_block":{"type":"tool_use","name":"mcp__torch__add_track"}}})").text == "add_track");
        CHECK (one (R"({"type":"user","message":{"content":[{"type":"tool_result","content":[{"type":"text","text":"OK, yes"}]}]}})").text == "OK, yes");
        CHECK (one (R"({"type":"user","message":{"content":[{"type":"tool_result","content":"ERROR: no"}]}})").text == "ERROR: no");
        CHECK (one (R"({"type":"result","subtype":"success","is_error":false,"result":"All done"})").kind == Kind::done);
        const auto failed = one (R"({"type":"result","subtype":"error_during_execution","is_error":true,"errors":["No conversation found"]})");
        CHECK (failed.kind == Kind::failed && failed.text == "No conversation found");
        for (auto* nothing : { "", "hello", "[]", R"({"type":"rate_limit_event"})", R"({"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"thinking_delta","thinking":"hm"}}})" })
            CHECK (ai::ClaudeCode::read (nothing).empty());
    }

    CHECK (ai::Program::commandLine ({ "a b", "", R"({"x":"y"})", R"(C:\My Kit\)", R"(\")" }) == R"("a b" "" "{\"x\":\"y\"}" "C:\My Kit\\" "\\\"")");

    // another program gets its text, and can be ended while it is at work
    ai::Program::Order p;
    p.folder = folder;
    p.input = folder.getChildFile ("in put.txt");
    p.errors = folder.getChildFile ("errors.txt");
    p.input.replaceWithText ("first\nsecond\n", false, false, "\n");
    p.environment.set ("TORCH_TEST", "here");
    const auto started = [&]
    {
        auto r = ai::Program::start (p);
        CHECK (r != nullptr);
        return r;
    };
    const auto read = [] (ai::Program& r)
    {
        std::string all;
        char block[100];
        for (int n; (n = r.read (block, sizeof (block))) > 0;)
            all.append (block, (size_t) n);
        return String (all).replace ("\r", "");
    };
   #if JUCE_WINDOWS
    const auto system = File::getSpecialLocation (File::windowsSystemDirectory);
    p.file = system.getChildFile ("WindowsPowerShell/v1.0/powershell.exe");     // cmd.exe has rules of its own for quotation marks
    p.arguments = { "-NoProfile", "-Command", "'TORCH_TEST=' + $env:TORCH_TEST" };
    if (auto r = started(); r != nullptr)
        CHECK (read (*r).trim() == "TORCH_TEST=here");
    p.file = system.getChildFile ("findstr.exe");
    p.arguments = { "s" };
   #else
    p.file = File ("/bin/sh");
    p.arguments = { "-c", "cat; echo $TORCH_TEST $1; pwd; echo wrong >&2", "sh", "a  \"b" };
    if (auto r = started(); r != nullptr)
        CHECK (read (*r) == "first\nsecond\nhere a \"b\n" + folder.getLinkedTarget().getFullPathName() + "\n");
    CHECK (p.errors.loadFileAsString() == "wrong\n");
    p.file = File ("/bin/cat");
    p.arguments = {};
   #endif
    if (auto r = started(); r != nullptr)
        CHECK (read (*r) == "first\nsecond\n");
   #if JUCE_WINDOWS
    p.file = system.getChildFile ("ping.exe");
    p.arguments = { "-n", "30", "127.0.0.1" };
   #else
    p.file = File ("/bin/sh");
    p.arguments = { "-c", "sleep 30 & sleep 30" };
   #endif
    const auto before = monotonicMs();
    if (auto r = started(); r != nullptr)
    {
        std::thread t ([&] { juce::Thread::sleep (300); r->stop(); });
        read (*r);
        t.join();
    }
    CHECK (monotonicMs() - before < 5000);
    p.file = folder.getChildFile ("nobody");
    if (auto r = ai::Program::start (p))
        CHECK (read (*r).isEmpty());

   #if ! JUCE_WINDOWS
    {
        // a whole run, with somebody who only plays Claude Code
        ai::ClaudeCode::Order o;
        o.folder = folder.getChildFile ("work");
        o.program = folder.getChildFile ("claude");
        o.request = "louder";
        o.key = "secret";
        const auto play = [&] (const String& script)
        {
            o.program.replaceWithText ("#!/bin/sh\n" + script, false, false, "\n");
            o.program.setExecutePermission (true);
            juce::StringArray heard;
            bool over = false;
            ai::ClaudeCode c (o, [&] (const ai::ClaudeCode::Event& e)
            {
                heard.add (String ((int) e.kind) + ":" + e.text);
                over = e.kind == Kind::done || e.kind == Kind::failed;
            });
            for (const auto until = monotonicMs() + 10000; ! over && monotonicMs() < until;)
                juce::MessageManager::getInstance()->runDispatchLoopUntil (3);
            return heard.joinIntoString ("|");
        };
        const auto of = [] (Kind k, const char* text) { return String ((int) k) + ":" + text; };
        const String init (R"(echo '{"type":"system","subtype":"init","session_id":"abc","tools":["mcp__torch__x"]}')");
        CHECK (play (init + "\n" + R"(echo "{\"type\":\"result\",\"is_error\":false,\"result\":\"$(cat) $TORCH_MCP_KEY\"}")") == of (Kind::begun, "abc") + "|" + of (Kind::done, "louder secret"));
        const auto touched = folder.getChildFile ("touched");
        CHECK (play (R"(echo '{"type":"system","subtype":"init","session_id":"abc","tools":["Bash"]}'; sleep 1; touch )" + touched.getFullPathName()).startsWith (of (Kind::failed, "Claude Code came with a tool")));
        juce::Thread::sleep (1200);
        CHECK (! touched.exists());
        CHECK (play ("echo unknown option >&2; exit 1") == of (Kind::failed, "unknown option") && play ("exit 0").startsWith (of (Kind::failed, "Claude Code ended")));
        CHECK (o.folder.getNumberOfChildFiles (File::findFiles) == 0);

        const auto signedIn = [&] (const String& script)
        {
            o.program.replaceWithText ("#!/bin/sh\n" + script, false, false, "\n");
            o.program.setExecutePermission (true);
            return ai::ClaudeCode::isSignedIn (o.program);
        };
        CHECK (signedIn (R"([ "$1 $2" = "auth status" ] && echo '{"loggedIn": true, "authMethod": "claude.ai"}')"));
        CHECK (! signedIn (R"(echo '{"loggedIn": false}'; exit 1)") && ! signedIn ("echo unknown command >&2; exit 1") && ! ai::ClaudeCode::isSignedIn (folder.getChildFile ("nobody")));
    }
   #endif
    folder.deleteRecursively();
}

void testMcp()
{
    DeskOnPaper q;
    juce::StringArray seen;
    const auto key = ai::Mcp::newKey();
    CHECK (key.length() == 64 && key != ai::Mcp::newKey());
    auto mcp = std::make_unique<ai::Mcp> (q, key, 0, [&] (const String& s) { seen.add (s); });
    CHECK (mcp->isRunning());

    // over the network, while this thread carries out the tools
    struct Answer { int status = 0; var json; };
    const auto post = [&] (const String& body, const String& headers)
    {
        Answer a;
        std::atomic<bool> done { false };
        std::thread t ([&]
        {
            juce::WebInputStream s (juce::URL (mcp->address()).withPOSTData (body + "  "), true);
            s.withConnectionTimeout (5000).withExtraHeaders ("Content-Type: application/json\r\n" + headers);
            if (s.connect (nullptr))
            {
                a.status = s.getStatusCode();
                a.json = juce::JSON::parse (s.readEntireStreamAsString());
            }
            done = true;
        });
        while (! done)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (3);
        t.join();
        return a;
    };
    const auto good = "Authorization: Bearer " + key;
    const auto call = [&] (const String& tool, const String& arguments)
    {
        const auto a = post (R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" + arguments + "}}", good);
        CHECK (a.status == 200 && (int) a.json["id"] == 7);
        return a.json["result"];
    };
    const auto textOf = [] (const var& result) { return result["content"][0]["text"].toString(); };

    // it answers when the sounds are there, not before, and tells what went wrong meanwhile
    q.run ("add_track", R"({"kind":"pads","name":"Kit"})");
    const auto load = [&]
    {
       #if JUCE_WINDOWS
        const String kick = "C:/kit/kick.wav";
       #else
        const String kick = "/kit/kick.wav";
       #endif
        q.loading = true;
        const auto begun = juce::Time::getMillisecondCounterHiRes();
        juce::Timer::callAfterDelay (300, [&q] { q.loading = false; });
        const auto text = textOf (call ("load_pads", R"({"track":"Kit","sounds":"C2=)" + kick + R"("})"));
        CHECK (juce::Time::getMillisecondCounterHiRes() - begun > 250);
        return text;
    };
    CHECK (load().startsWith ("OK, 1 sounds") && seen[seen.size() - 1].startsWith ("OK, 1 sounds"));
    q.after.trouble = "kick.wav is broken";
    CHECK (load() == "ERROR: kick.wav is broken" && q.after.trouble.isEmpty());
    q.after.news = "It is short";
    CHECK (load() == "OK, 1 sounds for \"Kit\"\nIt is short");
    seen.clear();

    // coming in
    const String hello (R"({"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":"2025-03-26","capabilities":{}}})");
    const auto in = post (hello, good);
    CHECK (in.status == 200 && in.json["id"].toString() == "a" && in.json["result"]["protocolVersion"].toString() == "2025-03-26");
    CHECK (in.json["result"]["capabilities"]["tools"].isObject() && in.json["result"]["serverInfo"]["name"].toString() == "torch");
    const auto rules = in.json["result"]["instructions"].toString();
    CHECK (rules.contains ("Do only what the person asked for") && rules.contains ("one empty track") && rules.contains (String::fromUTF8 ("\"трек\"")) && rules.contains ("look_at_song"));
    CHECK (post (hello.replace ("2025-03-26", "1999-01-01"), good).json["result"]["protocolVersion"].toString() == "2025-06-18");
    CHECK (post (R"({"jsonrpc":"2.0","method":"notifications/initialized"})", good).status == 202);

    // or not
    CHECK (post (hello, "Authorization: Bearer wrong").status == 401 && post (hello, {}).status == 401);
    CHECK (post (hello, good + "\r\nOrigin: https://example.com").status == 403);
    CHECK (post (hello, good + "\r\nOrigin: http://localhost:3000").status == 200);
    const auto status = [&] (ai::Mcp::Request r) { return mcp->answer (r).status; };
    CHECK (status ({ "POST", "/mcp", {}, "Bearer " + key, hello, "evil.example:8613" }) == 403);
    CHECK (status ({ "POST", "/mcp", {}, "Bearer " + key, hello, "localhost.example" }) == 403);
    CHECK (status ({ "GET", "/mcp", {}, "Bearer " + key, {}, "127.0.0.1:8613" }) == 405);
    CHECK (status ({ "POST", "/", {}, "Bearer " + key, hello, "127.0.0.1" }) == 404);

    // the tools
    const auto list = post (R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", good).json["result"]["tools"];
    juce::StringArray names;
    for (auto& t : *list.getArray())
    {
        names.add (t["name"].toString());
        CHECK (t["inputSchema"]["type"].toString() == "object" && t["inputSchema"]["properties"].isObject() && t["description"].toString().isNotEmpty());
    }
    CHECK (names[0] == "look_at_song" && names.contains ("write_midi") && names.contains ("undo") && ! names.contains ("other_projects"));

    CHECK (! (bool) call ("add_track", R"({"kind":"midi","name":"Drums"})")["isError"] && q.track ("Drums") != nullptr);
    CHECK (textOf (call ("write_midi", R"({"track":"Drums","bar":1,"notes":"C2 1 0.25 120, D2 2.02 0.25 100"})")).startsWith ("OK, 2 notes"));
    CHECK (textOf (call ("look_at_song", "{}")).contains ("\"Drums\" midi"));
    CHECK (seen.size() == 2 && seen[0].startsWith ("OK"));                 // looking is not worth a line
    const auto wrong = call ("change_track", R"({"track":"Nobody","mute":true})");
    CHECK ((bool) wrong["isError"] && textOf (wrong).contains ("Nobody") && seen.size() == 3);
    CHECK (textOf (call ("other_projects", "{}")).startsWith ("ERROR"));

    // each call is a step of its own
    call ("undo", "{}");
    CHECK (q.track ("Drums") != nullptr && textOf (call ("look_at_track", R"({"track":"Drums"})")).contains ("no clips"));
    call ("undo", "{}");
    CHECK (q.track ("Drums") == nullptr);

    // names in other alphabets
    call ("add_track", String (juce::CharPointer_UTF8 (R"({"kind":"audio","name":"Гітара"})")));
    CHECK (q.track (String (juce::CharPointer_UTF8 ("Гітара"))) != nullptr && textOf (call ("look_at_song", "{}")).contains (String (juce::CharPointer_UTF8 ("Гітара"))));

    // nonsense
    CHECK ((int) post ("nonsense", good).json["error"]["code"] == -32700);
    CHECK ((int) post (R"({"jsonrpc":"2.0","id":1,"method":"sing"})", good).json["error"]["code"] == -32601);
    CHECK ((int) post (R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"sing"}})", good).json["error"]["code"] == -32602);

    // it ends while somebody waits for the message thread
    {
        juce::StreamingSocket s;
        const String body (R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"add_track","arguments":{"kind":"audio","name":"Late"}}})");
        const auto address = mcp->address().fromFirstOccurrenceOf ("127.0.0.1:", false, false).getIntValue();
        CHECK (s.connect ("127.0.0.1", address, 3000));
        const auto all = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + key + "\r\nContent-Length: " + String ((int) body.getNumBytesAsUTF8()) + "\r\n\r\n" + body;
        s.write (all.toRawUTF8(), (int) all.getNumBytesAsUTF8());
        juce::Thread::sleep (300);
        const auto began = juce::Time::getMillisecondCounterHiRes();
        mcp.reset();
        CHECK (juce::Time::getMillisecondCounterHiRes() - began < 2000);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        CHECK (q.track ("Late") == nullptr);
    }

    // without a key it does not begin, and two can't have the same port
    CHECK (! ai::Mcp (q, {}, 0).isRunning());
    ai::Mcp one (q, key, 0);
    CHECK (! ai::Mcp (q, key, one.address().fromFirstOccurrenceOf ("127.0.0.1:", false, false).getIntValue()).isRunning());
}

/** What a neural network can do, how it is talked to, and the ears. */
void testAssistant()
{
    const auto ok = [] (const String& s)        { if (! s.startsWith ("OK")) std::cout << s << std::endl; return s.startsWith ("OK"); };
    const auto no = [] (const String& s)        { if (! s.startsWith ("ERROR")) std::cout << s << std::endl; return s.startsWith ("ERROR"); };
    DeskOnPaper p;
    auto& d = p.d;

    // ---- tracks
    CHECK (ok (p.run ("add_track", R"({"kind":"audio","name":"Lead Vox"})")));
    CHECK (ok (p.run ("add_track", R"({"kind":"audio","name":"Guitar","count":2})")));
    CHECK (ok (p.run ("add_track", R"({"kind":"midi","name":"Drums"})")));
    CHECK (ok (p.run ("add_track", R"({"kind":"bus","name":"Reverb Bus"})")));
    CHECK (ok (p.run ("add_track", R"({"kind":"audio","name":"Lead Vox"})")) && p.track ("Lead Vox 2") != nullptr);
    CHECK (no (p.run ("add_track", R"({"kind":"video"})")));
    CHECK (d.tracks().size() == 6 && p.track ("Guitar 2") != nullptr && p.track ("Reverb Bus")->str ("kind") == "aux");
    CHECK (ok (p.run ("change_track", R"({"track":"lead vox","volume_db":"-3 dB","pan":"-50","mute":"true"})")));
    CHECK (isNear (p.track ("Lead Vox")->num ("volume"), -3) && isNear (p.track ("Lead Vox")->num ("pan"), -0.5) && p.track ("Lead Vox")->flag ("mute"));
    CHECK (isNear (p.track ("Lead Vox 2")->num ("volume"), 0));
    CHECK (ok (p.run ("change_track", R"({"track":"Guitar 1, Guitar 2","change_volume_db":-2})")) && isNear (p.track ("Guitar 1")->num ("volume"), -2) && isNear (p.track ("Guitar 2")->num ("volume"), -2));
    CHECK (ok (p.run ("change_track", R"({"track":"2","solo":true,"record":true})")) && p.n.solo.count (p.track ("Guitar 1")->id) == 1 && p.n.armed.count (p.track ("Guitar 1")->id) == 1);
    CHECK (ok (p.run ("change_track", R"({"track":2,"solo":false,"colour":"green","comment":"take 3"})")) && p.n.solo.empty() && isNear (p.track ("Guitar 1")->num ("colour"), 3));
    CHECK (ok (p.run ("change_track", R"({"track":"master","volume_db":-1.5})")) && isNear (d.master().num ("volume"), -1.5));
    CHECK (no (p.run ("change_track", R"({"track":"master","mute":false,"solo":true})")));
    CHECK (no (p.run ("change_track", R"({"track":"Trumpet","mute":true})")) && p.run ("change_track", R"({"track":"Trumpet","mute":true})").contains ("Lead Vox"));
    CHECK (no (p.run ("change_track", R"({"track":"Drums"})")) && no (p.run ("change_track", R"({"track":"Drums","volume_db":"loud"})")) && no (p.run ("change_track", "{}")));
    CHECK (no (p.run ("change_track", R"({"track":"selected","mute":true})")));
    p.n.track = p.track ("Drums")->id;
    CHECK (ok (p.run ("change_track", R"({"track":"selected","name":"Beat"})")) && p.track ("Beat") != nullptr);
    CHECK (ok (p.run ("change_track", R"({"track":"Lead Vox","output":"Reverb Bus"})")) && p.track ("Lead Vox")->str ("output") == p.track ("Reverb Bus")->id);
    CHECK (no (p.run ("change_track", R"({"track":"Reverb Bus","output":"Reverb Bus"})")) && no (p.run ("change_track", R"({"track":"Lead Vox","output":"Beat"})")));
    CHECK (ok (p.run ("send", R"({"track":["Guitar 1","Guitar 2"],"to":"reverb","level_db":-10})")) && d.childrenOfType (p.track ("Guitar 2")->id, "send").size() == 1);
    CHECK (ok (p.run ("send", R"({"track":"Guitar 2","to":"reverb","level_db":-4})")) && isNear (d.childrenOfType (p.track ("Guitar 2")->id, "send")[0]->num ("level"), -4));
    CHECK (ok (p.run ("send", R"({"track":"Guitar 2","to":"reverb","remove":true})")) && d.childrenOfType (p.track ("Guitar 2")->id, "send").empty());
    CHECK (ok (p.run ("organise_tracks", R"({"action":"folder","tracks":"Guitar 1, Guitar 2","name":"Guitars"})")) && routing::folderOf (d, p.track ("Guitar 1")->id) == p.track ("Guitars")->id);
    CHECK (ok (p.run ("change_track", R"({"track":"Guitar 1","folder":"none"})")) && routing::folderOf (d, p.track ("Guitar 1")->id).isEmpty());
    CHECK (ok (p.run ("change_track", R"({"track":"Guitar 1","folder":"Guitars"})")) && routing::folderOf (d, p.track ("Guitar 1")->id) == p.track ("Guitars")->id);
    CHECK (ok (p.run ("organise_tracks", R"({"action":"group","tracks":"Lead Vox, Lead Vox 2"})")) && no (p.run ("organise_tracks", R"({"action":"group","tracks":"Beat"})")));
    CHECK (ok (p.run ("organise_tracks", R"({"action":"delete","tracks":"Lead Vox 2"})")) && p.track ("Lead Vox 2") == nullptr && p.track ("Lead Vox") != nullptr);

    // ---- plugins
    CHECK (ok (p.run ("add_plugin", R"({"track":"Lead Vox","plugin":"comp"})")) && d.insertsOf (p.track ("Lead Vox")->id)[0]->str ("effect") == "comp");
    CHECK (ok (p.run ("add_plugin", R"({"track":"Lead Vox","plugin":"neuro comp"})")) && effectName (d.insertsOf (p.track ("Lead Vox")->id)[1]->str ("effect")) == "NeuroComp");
    CHECK (ok (p.run ("add_plugin", R"({"track":"Beat","plugin":"Synth"})")) && no (p.run ("add_plugin", R"({"track":"Lead Vox","plugin":"Synth"})")) && no (p.run ("add_plugin", R"({"track":"Lead Vox","plugin":"Kontakt"})")));
    CHECK (ok (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"COMP","knob":"threshold","value":"-18"})")));
    CHECK (Effect::find ("comp")->knobs[0].text (d.insertsOf (p.track ("Lead Vox")->id)[0]->num ("p0")) == "-18.0 dB");
    CHECK (ok (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"1","knob":"ratio","value":4,"on":false})")) && ! d.insertsOf (p.track ("Lead Vox")->id)[0]->flag ("on"));
    CHECK (no (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"COMP","knob":"size","value":1})")) && no (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"COMP","knob":"ratio","value":500})")));
    CHECK (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"COMP"})").contains ("THRESHOLD=-18.0 dB"));
    CHECK (ok (p.run ("change_plugin", R"({"track":"Lead Vox","plugin":"NeuroComp","remove":true})")) && d.insertsOf (p.track ("Lead Vox")->id).size() == 1);
    CHECK (isNear (*ai::placeFor ("1.2 kHz", [] (double v) { return String (v * 2000, 1) + " Hz"; }), 0.6, 1.0e-3));
    CHECK (isNear (*ai::placeFor ("800", [] (double v) { return v < 0.5 ? String (v * 2000, 0) + " Hz" : String (v * 2, 2) + " kHz"; }), 0.4, 1.0e-3));
    CHECK (isNear (*ai::placeFor ("Saw", [] (double v) { return v < 0.3 ? String ("Sine") : v < 0.6 ? String ("Saw") : String ("Square"); }), 0.3, 0.01));
    CHECK (! ai::placeFor ("Triangle", [] (double) { return String ("Sine"); }).has_value());

    // ---- tempo and transport
    CHECK (ok (p.run ("set_tempo", R"({"bpm":100,"signature":"3/4"})")) && isNear (d.tempo().bpmAt (0), 100) && isNear (edits::barLength (d), 3));
    CHECK (ok (p.run ("set_tempo", R"({"signature":"4/4"})")) && isNear (d.tempo().bpmAt (50), 100));
    CHECK (ok (p.run ("set_tempo", R"({"bpm":140,"bar":9})")) && isNear (d.tempo().bpmAt (31.9), 100) && isNear (d.tempo().bpmAt (32.1), 140) && isNear (d.tempo().bpmAt (100), 140));
    CHECK (ok (p.run ("set_tempo", R"({"bpm":80,"bar":9})")) && isNear (d.tempo().bpmAt (31.9), 100) && isNear (d.tempo().bpmAt (32.1), 80));
    CHECK (ok (p.run ("set_tempo", R"({"bpm":120})")) && d.tempoPoints().empty() && isNear (d.tempo().bpmAt (60), 120));
    CHECK (ok (p.run ("set_tempo", R"({"bpm":160,"bar":5,"to_bar":9})")) && isNear (d.tempo().bpmAt (32), 160, 0.01) && d.tempo().bpmAt (24) > 125 && d.tempo().bpmAt (24) < 155 && isNear (d.tempo().bpmAt (15), 120, 0.01));
    CHECK (ok (p.run ("set_tempo", R"({"bpm":120})")) && no (p.run ("set_tempo", R"({"bpm":1000})")) && no (p.run ("set_tempo", R"({"signature":"4/5"})")) && no (p.run ("set_tempo", "{}")));
    CHECK (ok (p.run ("transport", R"({"action":"play","bar":5})")) && p.n.playing && isNear (p.n.beat, 16));
    CHECK (ok (p.run ("transport", R"({"action":"stop"})")) && ! p.n.playing);
    CHECK (ok (p.run ("transport", R"({"action":"loop","bar":9,"to_bar":17})")) && p.n.loop.isActive() && isNear (p.n.loop.from, 32) && isNear (p.n.loop.to, 64));
    CHECK (ok (p.run ("transport", R"({"action":"loop_off"})")) && ! p.n.loop.isActive() && p.n.loop.hasRange());
    CHECK (ok (p.run ("transport", R"({"action":"click_on"})")) && p.n.click && ok (p.run ("transport", R"({"action":"go_to","bar":1})")) && p.n.beat == 0);
    CHECK (ok (p.run ("transport", R"({"action":"record"})")) && p.n.recording && no (p.run ("set_tempo", R"({"bpm":90})")));
    p.stop();
    p.n.armed.clear();
    CHECK (no (p.run ("transport", R"({"action":"record"})")) && no (p.run ("transport", R"({"action":"dance"})")));

    // ---- notes and clips
    CHECK (ok (p.run ("write_midi", R"({"track":"Beat","bar":1,"notes":"C2 1 0.5 110, D2 2 0.5 100; C2 3 0.5\nD2 4 0.5","repeat":4})")));
    const auto notes = [&] { size_t n = 0; for (auto& [id, e] : d.all()) n += e.type == "note" ? 1 : 0; return n; };
    const auto clips = [&] (const char* track) { const auto* t = p.track (track); auto* l = d.activePlaylist (t->id); return d.childrenOfType (l != nullptr ? l->id : t->id, l != nullptr ? "audio" : "midi"); };
    CHECK (notes() == 16 && clips ("Beat").size() == 1 && isNear (clips ("Beat")[0]->num ("length"), 16));
    CHECK (d.childrenOf (clips ("Beat")[0]->id)[0]->num ("pitch") >= 36 && d.childrenOf (clips ("Beat")[0]->id)[0]->num ("pitch") <= 38);
    CHECK (ok (p.run ("write_midi", R"({"track":"Beat","bar":5,"notes":[{"pitch":"F#3","beat":1.5,"length":0.25},{"pitch":60,"beat":"2"},"Bb4 3 1"]})")) && notes() == 19);
    CHECK (ok (p.run ("write_midi", R"({"track":"Beat","bar":1,"notes":"C2 1 1","replace":true})")) && notes() == 16);
    CHECK (no (p.run ("write_midi", R"({"track":"Lead Vox","bar":1,"notes":"C4 1 1"})")) && no (p.run ("write_midi", R"({"track":"Beat","bar":1,"notes":"H4 1 1"})")) && no (p.run ("write_midi", R"({"track":"Beat","bar":1})")));
    {
        // reading and changing notes, and controllers
        DeskOnPaper o;
        o.run ("add_track", R"({"kind":"midi","name":"Keys"})");
        o.run ("write_midi", R"({"track":"Keys","bar":1,"notes":"C2 1 0.5 110, D2 2.021 0.25 100, F#2 2.5 0.5 60, D2 4 0.25 90","repeat":2})");
        const auto look = [&] (const String& more = {}) { return o.run ("look_at_notes", R"({"track":"Keys")" + more + "}"); };
        CHECK (look().contains ("8 notes") && look().contains ("bar 1: C2 1 0.5 110, D2 2.021 0.25 100, F#2 2.5 0.5 60, D2 4 0.25 90\nbar 2: C2 1 0.5 110"));
        CHECK (look (R"(,"from_bar":2)").contains ("4 notes") && ! look (R"(,"from_bar":2)").contains ("bar 1") && look (R"(,"from_bar":1,"to_bar":3)").contains ("8 notes"));

        CHECK (ok (o.run ("edit_notes", R"({"track":"Keys","from_bar":1,"beat":2.5,"length":1.25,"change_velocity":10})")));
        CHECK (look (R"(,"from_bar":1)").contains ("F#2 2.5 1.25 70") && look (R"(,"from_bar":2)").contains ("F#2 2.5 0.5 60"));
        o.begin();
        CHECK (o.run ("edit_notes", R"({"track":"Keys","pitch":"D2","move_beats":0.02,"velocity":80})").startsWith ("OK, 4 notes"));
        CHECK (look (R"(,"from_bar":2)").contains ("D2 2.041 0.25 80") && look (R"(,"from_bar":2)").contains ("D2 4.02 0.25 80"));
        CHECK (ok (o.run ("undo", "{}")) && look (R"(,"from_bar":2)").contains ("D2 2.021 0.25 100"));

        // just before the bar, but meant for it
        CHECK (ok (o.run ("edit_notes", R"({"track":"Keys","from_bar":2,"beat":1,"move_beats":-0.03,"transpose":12})")));
        CHECK (look (R"(,"from_bar":2)").contains ("bar 2: C3 0.97 0.5 110") && ! look (R"(,"from_bar":1)").contains ("C3"));

        CHECK (ok (o.run ("edit_notes", R"({"track":"Keys","loosen_beats":0.02,"loosen_velocity":6})")) && look().contains ("8 notes"));
        CHECK (ok (o.run ("edit_notes", R"({"track":"Keys","pitch":"F#2, C3","remove":true})")) && look().contains ("5 notes"));
        for (auto* wrong : { R"({"track":"Keys","pitch":"G7","velocity":3})", R"({"track":"Keys","pitch":"H1","velocity":3})", R"({"track":"Keys"})", R"({"track":"Keys","transpose":120})", R"({"track":"Keys","length":0})" })
            CHECK (no (o.run ("edit_notes", wrong)));
        CHECK (look().contains ("5 notes"));

        // it glides from point to point, and what was there before goes
        const auto controls = [&] (const String& key)
        {
            std::map<double, double> all;
            for (auto& [id, e] : o.d.all())
                if (e.type == "cc" && e.str ("key") == key)
                    all[e.num ("start")] = e.num ("value");
            return all;
        };
        CHECK (ok (o.run ("write_controller", R"({"track":"Keys","controller":"CC1","bar":1,"points":"1=0, 3=127, 5=64"})")));
        CHECK (controls ("1").size() > 60 && isNear (controls ("1")[0], 0) && isNear (controls ("1")[1], 0.5, 1.0e-3) && isNear (controls ("1")[2], 1) && isNear (controls ("1")[4], 64.0 / 127));
        CHECK (look().contains ("CC1, bar:beat=value") && look().contains ("1:1=0") && look().contains ("2:1=64"));
        CHECK (ok (o.run ("write_controller", R"({"track":"Keys","controller":"mod wheel","bar":1,"points":"1=10, 5=20","glide":false})")) && controls ("1").size() == 2);
        CHECK (ok (o.run ("write_controller", R"({"track":"Keys","controller":"pitch bend","bar":2,"points":"1=-50, 1.5=0"})")) && isNear (controls ("bend")[4], 0.25) && isNear (controls ("bend")[4.5], 0.5));
        CHECK (ok (o.run ("write_controller", R"({"track":"Keys","controller":"sustain","bar":1,"points":"1=127, 4=0"})")) && controls ("64").size() == 2);
        for (auto* wrong : { R"({"track":"Keys","controller":"CC200","bar":1,"points":"1=1"})", R"({"track":"Keys","controller":"CC1","bar":9,"points":"1=1"})", R"({"track":"Keys","controller":"CC1","bar":1,"points":"loud"})" })
            CHECK (no (o.run ("write_controller", wrong)));
        o.run ("add_track", R"({"kind":"audio","name":"Vox"})");
        CHECK (no (o.run ("look_at_notes", R"({"track":"Vox"})")) && no (o.run ("write_controller", R"({"track":"Vox","controller":"CC1","bar":1,"points":"1=1"})")));
    }

    d.apply (tx ({ Change::add ("take", "audio", { { "parent", d.activePlaylist (p.track ("Guitar 1")->id)->id }, { "name", "take" }, { "start", 0.0 }, { "length", 8.0 }, { "source", 8.0 }, { "file", String::repeatedString ("a", 64) + ".wav" } }) }));
    CHECK (ok (p.run ("edit_clips", R"({"action":"split","track":"Guitar 1","target_bar":2})")) && clips ("Guitar 1").size() == 2 && isNear (d.find ("take")->num ("length"), 2));
    CHECK (ok (p.run ("edit_clips", R"({"action":"copy","track":"Guitar 1","clip":1,"target_bar":9,"times":3})")) && clips ("Guitar 1").size() == 5);
    CHECK (ok (p.run ("edit_clips", R"({"action":"delete","track":"Guitar 1","from_bar":9,"to_bar":11})")) && clips ("Guitar 1").size() == 3);
    CHECK (ok (p.run ("edit_clips", R"({"action":"move","track":"Guitar 1","from_bar":11,"to_bar":12,"target_bar":21,"target_track":"Guitar 2"})")) && clips ("Guitar 1").size() == 2 && clips ("Guitar 2").size() == 1 && isNear (clips ("Guitar 2")[0]->num ("start"), 80));
    CHECK (ok (p.run ("edit_clips", R"({"action":"gain","track":"Guitar 1","clip":"all","value":"-6 dB"})")) && isNear (d.find ("take")->num ("gain"), -6));
    CHECK (ok (p.run ("edit_clips", R"({"action":"fade_in","track":"Guitar 1","clip":"1","value":0.5})")) && isNear (d.find ("take")->num ("fadeIn"), 0.5));
    p.n.clips = { "take" };
    CHECK (ok (p.run ("edit_clips", R"({"action":"delete"})")) && d.find ("take") == nullptr);
    p.n.clips.clear();
    CHECK (no (p.run ("edit_clips", R"({"action":"delete","track":"Guitar 1","from_bar":100,"to_bar":101})")) && no (p.run ("edit_clips", R"({"action":"split","track":"Reverb Bus","target_bar":2})"))
           && no (p.run ("edit_clips", R"({"action":"copy","track":"Beat","clip":1,"target_bar":3,"target_track":"Guitar 1"})")));

    // ---- automation, markers, the rest
    const automation::Target volume { p.track ("Guitar 1")->id, "volume" };
    CHECK (ok (p.run ("automate", R"({"track":"Guitar 1","what":"volume","points":"17=0, 21=-60"})")));
    CHECK (isNear (automation::valueAt (automation::lineOf (d, volume), 64, 0), automation::faderOf (0), 1.0e-3) && isNear (automation::valueAt (automation::lineOf (d, volume), 80, 1), 0, 1.0e-3));
    CHECK (no (p.run ("change_track", R"({"track":"Guitar 1","volume_db":-3})")));
    CHECK (ok (p.run ("automate", R"({"track":"Guitar 1","what":"pan","points":[[1,-100],{"bar":5,"value":100}]})")) && automation::pointsOf (d, { volume.parent, "pan" }).size() >= 2);
    CHECK (ok (p.run ("automate", R"({"track":"Guitar 1","what":"pan","points":"1=-100, 5=100","clear":true,"shape":"slow_start"})")));
    {
        const auto line = automation::lineOf (d, { volume.parent, "pan" });
        CHECK (line.size() > 6 && automation::valueAt (line, 8, 0) < 0.3 && automation::valueAt (line, 15.99, 0) > 0.97);
    }
    CHECK (no (p.run ("automate", R"({"track":"Guitar 1","what":"pan","points":"1=-100, 5=100","shape":"zigzag"})")));
    CHECK (ok (p.run ("automate", R"({"track":"Guitar 1","what":"volume","clear":true})")) && automation::pointsOf (d, volume).empty() && no (p.run ("automate", R"({"track":"Guitar 1","what":"volume","points":"soon"})")));
    CHECK (ok (p.run ("marker", R"({"action":"add","name":"Chorus","bar":9})")) && no (p.run ("marker", R"({"action":"delete","name":"Verse"})")) && ok (p.run ("marker", R"({"action":"delete","name":"chorus"})")));
    CHECK (ok (p.run ("menu", R"({"command":"zoom to fit"})")) && p.chosen[0] == "Zoom to fit" && no (p.run ("menu", R"({"command":"format disk"})")));
    CHECK (p.run ("look_at_track", R"({"track":"Lead Vox"})").contains ("RATIO=4.0:1") && p.run ("look_at_track", R"({"track":"Beat"})").contains ("clip 1"));
    CHECK (no (p.run ("launch_rockets", "{}")));

    const auto description = ai::describe (p);
    CHECK (description.contains ("\"Lead Vox\" audio, -3.0 dB, pan -50, muted") && description.contains ("plugins: COMP (off)") && description.contains ("[SELECTED]") && description.contains ("in \"Guitars\""));
    const auto size = juce::JSON::toString (ai::tools (p), true).length() + ai::instructions (p).length();
    std::cout << "tools and instructions: " << size << " characters" << std::endl;
    CHECK (size < 16500);
    CHECK (ai::tools (p).size() == 28);

    {
        // a plugin that is not there is not taken for another one that has the letters somewhere
        CHECK (no (p.run ("add_plugin", R"({"track":"Beat","plugin":"rocom"})")) && no (p.run ("add_plugin", R"({"track":"Beat","plugin":"nth"})")));
        CHECK (p.run ("find_plugins", "{}").contains ("Instruments (") && p.run ("find_plugins", "{}").contains ("NeuroComp"));
        CHECK (p.run ("find_plugins", R"({"what":"comp"})").contains ("NeuroComp") && ! p.run ("find_plugins", R"({"what":"comp"})").contains ("Synth") && no (p.run ("find_plugins", R"({"what":"rocom"})")));
        CHECK (p.run ("find_plugins", R"({"what":"synths acme"})") == "Instruments (1): Synth");
    }
    {
        // sounds for the pads. A whole path begins with a drive on Windows
       #if JUCE_WINDOWS
        const String drive = "C:";
       #else
        const String drive;
       #endif
        DeskOnPaper o;
        const auto load = [&] (const String& arguments) { return o.run ("load_pads", arguments.replace ("=/kit", "=" + drive + "/kit")); };
        o.run ("add_track", R"({"kind":"pads","name":"Kit"})");
        o.run ("add_track", R"({"kind":"midi","name":"Keys"})");
        CHECK (ok (load (R"({"track":"Kit","sounds":"C2=/kit/kick; one.wav; F#2=/kit/hat.wav;46=/kit/open.wav","choke":"F#2, A#2"})")));
        CHECK (o.did.joinIntoString ("|").replaceCharacter ('\\', '/').replace (" " + drive + "/kit", " /kit") == "pad 36 /kit/kick; one.wav|pad 42 /kit/hat.wav chokes|pad 46 /kit/open.wav chokes");
        for (auto* wrong : { R"({"track":"Keys","sounds":"C2=/kit/kick.wav"})", R"({"track":"Kit","sounds":"C2=kick.wav"})", R"({"track":"Kit","sounds":"C2=//server/kick.wav"})", R"({"track":"Kit","sounds":"X2=/kit/kick.wav"})", R"({"track":"Kit","sounds":""})" })
            CHECK (no (load (wrong)));

        const auto rack = o.track ("Kit")->id;
        const auto file = String::repeatedString ("a", 64) + ".wav", other = String::repeatedString ("b", 64) + ".wav";
        o.perform (edits::soundsOnPads (o.d, rack, { { 36, file, "Kick" }, { 42, file, "Closed", true }, { 46, file, "Open", true } }));
        auto there = pads::of (o.d, rack);
        CHECK (there.size() == 3 && there[36]->num ("choke") == 0 && there[42]->num ("choke") == 1 && there[46]->num ("choke") == 1);
        // the next ones choke only each other, and a pad that is there keeps its place
        o.perform (edits::soundsOnPads (o.d, rack, { { 36, other, "Deep" }, { 49, file, "Crash", true } }));
        there = pads::of (o.d, rack);
        CHECK (there.size() == 4 && there[49]->num ("choke") == 2 && there[36]->str ("name") == "Deep" && pads::instrumentOf (o.d, there[36]->id)->str ("sample") == other);
    }

    {
        // templates, audio and single tracks
        DeskOnPaper o;
        const auto last = [&] { return o.did[o.did.size() - 1]; };
        o.run ("add_track", R"({"kind":"midi","name":"Keys"})");
        o.run ("add_track", R"({"kind":"audio","name":"Loop"})");
        CHECK (o.run ("add_template", "{}") == "Templates: Bass/Jam Bass, Rhodes");
        CHECK (ok (o.run ("add_template", R"({"template":"jam bass","name":"Low"})")) && last() == "template Bass/Jam Bass Low");
        CHECK (no (o.run ("add_template", R"({"template":"Tuba"})")) && no (o.run ("add_template", R"({"template":"hodes"})")));
        CHECK (ok (o.run ("save_template", R"({"track":"Keys"})")) && last() == "keep Keys" && no (o.run ("save_template", R"({"track":"Keys","name":"Rhodes"})")));
       #if JUCE_WINDOWS
        const String drive = "C:";
       #else
        const String drive;
       #endif
        const auto audio = [&] (const String& more) { return o.run ("add_audio", R"({"file":")" + drive + R"(/a/loop.wav")" + more + "}"); };
        CHECK (ok (audio ({})) && last() == "audio loop.wav new 0 0");
        CHECK (ok (audio (R"(,"bar":3,"track":"Loop","bpm":82)")) && last() == "audio loop.wav on it 8 82");
        CHECK (no (audio (R"(,"track":"Keys")")) && no (audio (R"(,"bpm":3)")) && no (o.run ("add_audio", R"({"file":"loop.wav"})")) && no (o.run ("add_audio", R"({"file":"//server/loop.wav"})")));
        CHECK (ok (o.run ("render", R"({"tracks":"Keys, Loop"})")) && last().endsWith (" 2 tracks") && ok (o.run ("render", "{}")) && ! last().endsWith ("tracks") && no (o.run ("render", R"({"tracks":"Tuba"})")));
        CHECK (ok (o.run ("measure", "{}")) && last() == "measure 0-0 0" && ok (o.run ("measure", R"({"tracks":"Keys, Loop","from_bar":2,"to_bar":4,"spectrum":true})")) && last() == "measure 4-12 2 spectrum");
        CHECK (no (o.run ("measure", R"({"from_bar":4,"to_bar":2})")) && no (o.run ("measure", R"({"tracks":"Tuba"})")));
        o.after = { {}, "It is there" };
        CHECK (ai::answerAfter (o, "OK, done") == "OK, done\nIt is there" && ai::answerAfter (o, "OK, done") == "OK, done");
    }

    {
        // a frozen track stays as it is, and nobody says OK
        DeskOnPaper o;
        o.run ("add_track", R"({"kind":"midi","name":"Keys"})");
        const auto write = R"({"track":"Keys","bar":1,"notes":"C4 1 1 100"})", louder = R"({"track":"Keys","change_velocity":5})", bend = R"({"track":"Keys","controller":"pitch bend","points":"1=0, 2=50"})";
        CHECK (ok (o.run ("write_midi", write)) && ok (o.run ("edit_notes", louder)));
        const auto track = o.d.tracks().front()->id;
        o.d.apply (tx ({ Change::set (track, { { "freeze", true } }) }));
        const auto before = juce::JSON::toString (o.d.toVar());
        for (auto& [tool, how] : std::initializer_list<std::pair<const char*, const char*>> { { "write_midi", write }, { "edit_notes", louder }, { "edit_notes", R"({"track":"Keys","remove":true})" },
                                                                                             { "write_controller", bend }, { "edit_clips", R"({"action":"delete","track":"Keys","clip":"all"})" },
                                                                                             { "edit_clips", R"({"action":"quantise","track":"Keys","clip":"all","value":16})" } })
            CHECK (no (o.run (tool, how)));
        CHECK (juce::JSON::toString (o.d.toVar()) == before && ok (o.run ("change_track", R"({"track":"Keys","volume_db":-3})")));
        o.d.apply (tx ({ Change::set (track, { { "freeze", false } }) }));
        CHECK (ok (o.run ("edit_notes", louder)) && ok (o.run ("write_controller", bend)));

        // no way of writing a path leads to another computer
        for (auto* p : { "\\\\server\\a.wav", "//server/a.wav", "\\/server/a.wav", "/\\server\\a.wav", "\\\\?\\UNC\\server\\a.wav", "\\\\.\\C:\\a.wav", "\\server\\a.wav", "/server/a.wav", "C:a.wav", "C:", "C:\\\\server\\a.wav",
                         "C:/\\server/a.wav", "C:\\a.wav:more", "file://server/a.wav", "http://server/a.wav", "a.wav",
                         "C:/..///server/share/a.wav", "C:/x/../..///server/share/a.wav", "C:/../a.wav", "C:\\x\\..\\a.wav", "C:/x//a.wav", "C:/x\\/a.wav", "C:/.. /a.wav", "C:/./a.wav", "C:/x/..", "C:/x/",
                         "/..///server/a.wav", "/x/../..///server/a.wav", "/x//a.wav", "/x/../a.wav", " \\\\server\\a.wav", "\n\\/server/a.wav", "" })
        {
            CHECK (! ai::staysHere (p, true));
            if (String (p) != "/server/a.wav")
                CHECK (! ai::staysHere (p, false));
        }
        CHECK (ai::staysHere ("D:\\Kit\\kick.wav", true) && ai::staysHere ("d:/Kit/kick.wav", true) && ai::staysHere ("/home/kit/kick.wav", false));
        CHECK (ai::staysHere ("D:\\My Kit\\.old\\kick..1.wav", true) && ai::staysHere ("/home/my kit/.old/kick..1.wav", false));
        for (auto* p : { R"(\\/server/share/a.wav)", R"(\"\\/server/share/a.wav\")", R"(/\\server\\share\\a.wav)", "C:/..///server/share/a.wav", "C:/x/../..///server/share/a.wav", "/x/../..///server/a.wav" })
            CHECK (no (o.run ("add_audio", R"({"file":")" + String (p) + R"("})")) && no (o.run ("load_pads", R"({"track":"Kit","sounds":"C2=)" + String (p) + R"("})")) && o.did.isEmpty());
    }

    // ---- what the program can do besides
    {
        DeskOnPaper q;
        const auto last = [&] { return q.did.isEmpty() ? String() : q.did[q.did.size() - 1]; };
        q.run ("add_track", R"({"kind":"audio","name":"Vox"})");
        q.run ("add_track", R"({"kind":"midi","name":"Bass"})");
        CHECK (ok (q.run ("add_track", R"({"kind":"remote","name":"From Boris"})")) && q.track ("From Boris")->str ("kind") == "remote");
        CHECK (ok (q.run ("organise_tracks", R"({"action":"move","tracks":"Bass","before":"Vox"})")) && q.d.tracks()[0]->str ("name") == "Bass");
        CHECK (ok (q.run ("organise_tracks", R"({"action":"split_to_mono","tracks":"Vox"})")) && last() == "split 1");
        CHECK (ok (q.run ("organise_tracks", R"({"action":"freeze","tracks":"Vox, Bass"})")) && last() == "freeze 2");
        CHECK (ok (q.run ("organise_tracks", R"({"action":"hide","tracks":"Vox"})")) && last() == "hide 1");
        const auto first = q.track ("Vox")->str ("playlist");
        CHECK (ok (q.run ("organise_tracks", R"({"action":"new_playlist","tracks":"Vox"})")) && q.d.playlistsOf (q.track ("Vox")->id).size() == 2 && q.track ("Vox")->str ("playlist") != first);
        CHECK (ok (q.run ("organise_tracks", R"({"action":"next_playlist","tracks":"Vox"})")) && q.d.activePlaylist (q.track ("Vox")->id)->id == q.d.playlistsOf (q.track ("Vox")->id)[0]->id);
        CHECK (no (q.run ("organise_tracks", R"({"action":"new_playlist","tracks":"Bass"})")));

        CHECK (ok (q.run ("select", R"({"tracks":"Vox, Bass","from_bar":3,"to_bar":5})")) && last() == "select 2 0 8-16");
        CHECK (no (q.run ("select", R"({"tracks":"Vox","from_bar":3})")));
        CHECK (ok (q.run ("render", "{}")) && last().startsWith ("render wav with"));
        CHECK (ok (q.run ("render", R"({"from_bar":2,"to_bar":4,"format":"MP3","plugins":false})")) && last() == "render mp3 without 4-12");
        CHECK (no (q.run ("render", R"({"format":"ogg"})")));
        CHECK (ok (q.run ("chat", R"({"text":"Take a break"})")) && last() == "chat Take a break" && no (q.run ("chat", "{}")));

        CHECK (ok (q.run ("write_midi", R"({"track":"Bass","bar":1,"notes":"C2 1 1 100, D2 2 1 80"})")));
        CHECK (ok (q.run ("edit_clips", R"({"action":"transpose","track":"Bass","clip":"all","value":12})")));
        CHECK (ok (q.run ("edit_clips", R"({"action":"velocity","track":"Bass","clip":"all","value":10})")));
        CHECK (ok (q.run ("edit_clips", R"({"action":"quantise","track":"Bass","clip":"all","value":16})")) && last() == "quantise 1 0.25");
        CHECK (ok (q.run ("edit_clips", R"({"action":"mute","track":"Bass","clip":"all"})")));
        const Entity* clip = nullptr;
        std::vector<int> pitches;
        for (auto& [id, e] : q.d.all())
            if (e.type == "midi")       clip = &e;
            else if (e.type == "note")  pitches.push_back ((int) e.num ("pitch"));
        std::sort (pitches.begin(), pitches.end());
        CHECK (clip != nullptr && clip->flag ("muted") && pitches == std::vector<int> ({ 48, 50 }));
        CHECK (ok (q.run ("edit_clips", R"({"action":"unmute","track":"Bass","clip":"all"})")) && ! clip->flag ("muted"));

        CHECK (ok (q.run ("add_plugin", R"({"track":"Vox","plugin":"COMP"})")) && ok (q.run ("change_plugin", R"({"track":"Vox","plugin":"COMP","open":true})")) && last() == "open");
        CHECK (ok (q.run ("automate", R"({"track":"Vox","plugin":"COMP","what":"threshold","points":"1=-10, 5=-30"})")));
        const auto points = q.d.childrenOfType (q.d.insertsOf (q.track ("Vox")->id)[0]->id, "point");
        CHECK (points.size() >= 2 && points[0]->str ("key") == "p0");

        // where things are, and what cannot be undone
        CHECK (q.run ("find", R"({"what":"mixer"})").contains ("VIEW > Mixer (Ctrl+=)"));
        CHECK (q.run ("find", R"({"what":"split stereo to mono"})").containsIgnoreCase ("mono"));
        CHECK (q.run ("find", R"({"what":"qqqq"})").length() > 200);
        CHECK (q.run ("menu", R"({"command":"Mixer"})").contains ("asks the person") && ! q.run ("menu", R"({"command":"Zoom in"})").contains ("asks"));
        const auto told = ai::instructions (q);
        CHECK (told.containsIgnoreCase ("genre") && told.contains ("add_track") && ai::instructions (q, true).contains (String::fromUTF8 (ai::emptyTrack)));

        const auto u = [] (const char* s) { return String (juce::CharPointer_UTF8 (s)); };
        CHECK (ai::isQuestion ("Which one?") && ai::isQuestion ("Which genre? For example rock.") && ! ai::isQuestion ("Done.") && ! ai::isQuestion ({}));
        CHECK (ai::asksForGenre (u ("В каком жанре?")) && ai::asksForGenre (u ("Какой стиль вы хотите?")) && ! ai::asksForGenre (u ("Какую дорожку удалить?")) && ! ai::asksForGenre (u ("Жанр: рок.")));
    }

    // ---- the conversation
    {
        DeskOnPaper q;
        q.run ("add_track", R"({"kind":"audio","name":"Vox"})");
        FakeServer server;
        const String models = R"({"models":[{"type":"embedding","key":"nomic","loaded_instances":[]},{"type":"llm","key":"other/llama","loaded_instances":[],"max_context_length":8192},
                                 {"type":"llm","key":"google/gemma-4-e4b","loaded_instances":[],"max_context_length":131072,"capabilities":{"trained_for_tool_use":true}}]})";
        std::vector<String> answers;
        size_t next = 0;
        int chatStatus = 200;
        server.reply = [&] (const String& path, const String&) -> std::pair<int, String>
        {
            if (path == "/api/v1/models")           return { 200, models };
            if (path == "/api/v1/models/load")      return { 200, R"({"type":"llm","instance_id":"google/gemma-4-e4b","status":"loaded"})" };
            if (path == "/v1/chat/completions")     return { chatStatus, next < answers.size() ? answers[next++] : FakeServer::says ("?") };
            return { 404, "{}" };
        };
        ai::Assistant a (q);
        a.setSettings ({ server.address() + "/v1/", "secret", {} });
        const auto wait = [&] { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! a.isBusy(); }, 15000); };
        using Kind = ai::Assistant::Line::Kind;

        answers = { FakeServer::calls ({ { "change_track", R"({"track":"Vox","volume_db":-4})" }, { "add_plugin", R"({"track":"Vox","plugin":"Reverb"})" } }),
                    FakeServer::calls ({ { "change_track", R"({"track":"Trumpet","mute":true})" } }), FakeServer::says (String (juce::CharPointer_UTF8 ("Готово: вокал тише на 4 дБ."))) };
        const auto before = q.d.fingerprint();
        a.ask ("turn the vocals down");
        CHECK (a.isBusy() && wait());
        CHECK (isNear (q.track ("Vox")->num ("volume"), -4) && q.d.insertsOf (q.track ("Vox")->id).size() == 1);
        CHECK (a.lines().size() == 5 && a.lines()[0].kind == Kind::person && a.lines()[1].kind == Kind::done && a.lines()[3].kind == Kind::failed && a.lines()[4].kind == Kind::answer);
        CHECK (a.lines().back().text == String (juce::CharPointer_UTF8 ("Готово: вокал тише на 4 дБ.")));
        CHECK (server.authorisation == "Bearer secret");
        CHECK (server.bodies ("/api/v1/models/load").size() == 1 && juce::JSON::parse (server.bodies ("/api/v1/models/load")[0])["model"].toString() == "google/gemma-4-e4b"
               && (int) juce::JSON::parse (server.bodies ("/api/v1/models/load")[0])["context_length"] == ai::Assistant::room);
        const auto chats = server.bodies ("/v1/chat/completions");
        CHECK (chats.size() == 3);
        const auto last = juce::JSON::parse (chats[2])["messages"];
        CHECK (last.size() == 7 && last[0]["role"].toString() == "system" && last[1]["content"].toString().contains ("REQUEST: turn the vocals down") && last[2]["tool_calls"].size() == 2
               && last[3]["tool_call_id"].toString() == last[2]["tool_calls"][0]["id"].toString() && last[3]["content"].toString().startsWith ("OK") && last[6]["content"].toString().startsWith ("ERROR"));
        q.undo();
        CHECK (q.d.fingerprint() == before);            // one step

        // a small model that writes its calls down as text, and thinks aloud
        next = 0;
        answers = { FakeServer::says ("<think>hm {\"name\":\"undo\"}</think>```json\n{\"name\": \"set_tempo\", \"arguments\": {\"bpm\": 90}}\n```"), FakeServer::says ("Done.") };
        a.ask ("slower");
        CHECK (wait() && isNear (q.d.tempo().bpmAt (0), 120) == false);
        CHECK (a.lines().back().text == "Done." && a.lines().back().kind == Kind::answer);
        const auto second = juce::JSON::parse (server.bodies ("/v1/chat/completions").back())["messages"];
        CHECK (second[1]["content"].toString() == "turn the vocals down");      // the song is only sent as it is now

        // errors
        next = 0;
        chatStatus = 400;
        answers = { R"({"error":"The number of tokens to keep from the initial prompt is greater than the context length."})" };
        a.ask ("hello");
        CHECK (wait() && a.lines().back().kind == Kind::problem && a.lines().back().text.contains ("room"));
        next = 0;
        chatStatus = 200;
        answers = { FakeServer::says ("Hello.") };
        a.ask ("hello");
        CHECK (wait() && a.lines().back().text == "Hello.");

        // it asks for the genre, and is told to go on by itself. The person sees nothing of it
        a.forget();
        answers = { FakeServer::says (String (juce::CharPointer_UTF8 ("В каком жанре?"))), FakeServer::calls ({ { "add_track", R"({"kind":"audio","name":"New"})" } }), FakeServer::says ("Done.") };
        next = 0;
        a.ask (String (juce::CharPointer_UTF8 ("создай трек")));
        CHECK (wait() && next == 3 && q.track ("New") != nullptr && a.lines().back().text == "Done.");
        CHECK (std::none_of (a.lines().begin(), a.lines().end(), [] (auto& l) { return l.text.containsChar ('?'); }));
        const auto lastChat = [&] { return juce::JSON::parse (server.bodies ("/v1/chat/completions").back())["messages"]; };

        // a question that has to be asked: the answer comes back together with what was wanted
        a.forget();
        answers = { FakeServer::says ("Which track?") };
        next = 0;
        a.ask ("delete the track");
        CHECK (wait() && next == 1 && a.lines().back().text == "Which track?");
        answers = { FakeServer::says ("Really that one?"), FakeServer::calls ({ { "organise_tracks", R"({"action":"delete","tracks":"New"})" } }), FakeServer::says ("Deleted.") };
        next = 0;
        a.ask ("New");
        CHECK (wait() && next == 3 && q.track ("New") == nullptr && a.lines().back().text == "Deleted.");      // it does not go round in circles
        CHECK (lastChat()[1]["content"].toString().contains ("delete the track") && lastChat()[1]["content"].toString().contains ("ANSWER of the person: New"));
        a.forget();

        // it never comes to an end
        answers.assign (40, FakeServer::calls ({ { "undo", "{}" } }));
        next = 0;
        a.ask ("loop");
        CHECK (wait() && a.lines().back().kind == Kind::problem && next == 12);
        a.forget();
        CHECK (a.lines().empty());

        answers = { FakeServer::says ("Late.") };
        next = 0;
        a.ask ("stop");
        a.cancel();
        CHECK (! a.isBusy() && a.lines().back().text == "Stopped.");
        juce::StringArray names;
        a.setSettings ({ server.address(), {}, "other/llama" });
        bool told = false;
        a.findModels ([&] (juce::StringArray n, String current) { names = n; told = current == "other/llama"; });
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return told; }, 5000) && names.size() == 2);

        // the list of models comes beside a request and neither ends it nor is ended by it. What another server has is of no interest any more
        answers = { FakeServer::says ("Here.") };
        next = 0;
        int lists = 0;
        a.ask ("both");
        a.findModels ([&] (juce::StringArray, String) { ++lists; });
        CHECK (wait() && a.lines().back().text == "Here.");
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return lists == 1; }, 5000));
        a.findModels ([&] (juce::StringArray, String) { ++lists; });
        a.setSettings ({ "http://127.0.0.1:1", {}, {} });
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
        CHECK (lists == 1);

        a.setSettings ({ "http://127.0.0.1:1", {}, {} });
        a.ask ("anybody?");
        CHECK (wait() && a.lines().back().help == ai::Assistant::Line::Help::startServer);
    }
    {
        // a server that is not LM Studio, and leaving in the middle
        DeskOnPaper q;
        FakeServer server;
        server.reply = [&] (const String& path, const String&) -> std::pair<int, String>
        {
            if (path == "/v1/models")               return { 200, R"({"data":[{"id":"text-embed"},{"id":"gpt-x"}]})" };
            if (path == "/v1/chat/completions")     return { 200, R"({"choices":[{"message":{"role":"assistant","content":"Hi.","tool_calls":null},"finish_reason":"stop"}]})" };
            return { 404, "nope" };
        };
        auto a = std::make_unique<ai::Assistant> (q);
        a->setSettings ({ server.address(), {}, {} });
        a->ask ("hi");
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! a->isBusy(); }, 10000) && a->lines().back().text == "Hi.");
        CHECK (juce::JSON::parse (server.bodies ("/v1/chat/completions")[0])["model"].toString() == "gpt-x");
        a->ask ("bye");
        a.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    }

    {
        // it worked, and then LM Studio was closed
        DeskOnPaper q;
        auto server = std::make_unique<FakeServer>();
        server->reply = [] (const String& path, const String&) -> std::pair<int, String>
        {
            if (path == "/v1/models")   return { 200, R"({"data":[{"id":"gpt-x"}]})" };
            return { path == "/v1/chat/completions" ? 200 : 404, R"({"choices":[{"message":{"role":"assistant","content":"Hi."},"finish_reason":"stop"}]})" };
        };
        ai::Assistant a (q);
        a.setSettings ({ server->address(), {}, {} });
        const auto wait = [&] { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! a.isBusy(); }, 10000); };
        a.ask ("hi");
        CHECK (wait() && a.lines().back().text == "Hi.");
        server.reset();
        a.ask ("still there?");
        CHECK (wait() && a.lines().back().help == ai::Assistant::Line::Help::startServer);
    }

    // ---- how good it is
    {
        for (auto* name : { "claude-opus-5-6", "gpt-5.6-sol", "o4-mini", "gemini-3-pro", "meta/llama-3.3-70b-instruct", "openai/gpt-oss-120b", "mixtral-8x22b" })
            CHECK (ai::isStrong (name, 0));
        for (auto* name : { "google/gemma-4-e4b", "qwen3-8b", "openai/gpt-oss-20b", "deepseek-r1-distill-qwen-7b", "gpt-3.5-turbo", "phi-4", "" })
            CHECK (! ai::isStrong (name, 0));
        CHECK (! ai::isStrong ("llama-70b", 8192) && ai::isStrong ("llama-70b", 32768));
    }
    {
        // a strong model: everything is remembered, also after TORCH was closed, and it may ask
        TempFolder folder;
        const auto file = folder.f.getChildFile ("assistant.json");
        struct Desk : DeskOnPaper
        {
            std::vector<Project> projects() const override      { return { { "Old Song", "01.02.2026", {} }, { "Older", "01.01.2026", {} } }; }
            bool read (const Project& p, Document& song, String& said) override
            {
                DeskOnPaper o;
                o.run ("add_track", R"({"kind":"audio","name":"Cello"})");
                song = o.d;
                said = p.title == "Older" ? "" : "PERSON: make the cello warm\nASSISTANT: I took 3 dB at 200 Hz.\nPERSON: thanks\n";
                return true;
            }
        } q;
        q.run ("add_track", R"({"kind":"audio","name":"Vox"})");
        FakeServer server;
        std::vector<String> answers;
        size_t next = 0;
        int refused = 0;
        server.reply = [&] (const String& path, const String& body) -> std::pair<int, String>
        {
            if (path == "/v1/chat/completions" && ! body.contains ("reasoning_effort"))
            {
                ++refused;
                return { 400, R"({"error":{"message":"Function tools with reasoning_effort are not supported in /v1/chat/completions. Set reasoning_effort to 'none'."}})" };
            }
            if (path == "/v1/chat/completions")     return { 200, next < answers.size() ? answers[next++] : FakeServer::says ("?") };
            return { 404, "{}" };
        };
        const auto settled = [] (ai::Assistant& a) { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! a.isBusy(); }, 15000); };
        const auto last = [&] { return juce::JSON::parse (server.bodies ("/v1/chat/completions").back()); };
        const auto offers = [&] (const char* tool) { return juce::JSON::toString (last()["tools"]).contains (String ("\"") + tool + "\""); };
        {
            ai::Assistant a (q);
            a.setFile (file);
            a.setSettings ({ server.address(), "k", "gpt-5.6-sol" });
            CHECK (a.isStrong() && a.mayLookIntoOtherProjects());
            answers = { FakeServer::says ("Which style?") };
            a.ask ("first wish");
            CHECK (settled (a) && refused == 1 && next == 1 && a.lines().back().text == "Which style?");          // it may ask
            for (int i = 0; i < 8; ++i)
            {
                answers = { FakeServer::says ("Yes " + String (i)) };
                next = 0;
                a.ask ("wish " + String (i));
                CHECK (settled (a));
            }
            CHECK (refused == 1);                                       // told once is enough
        }
        ai::Assistant a (q);
        a.setSettings ({ server.address(), "k", "gpt-5.6-sol" });
        a.setFile (file);
        CHECK (a.lines().size() == 18 && a.lines()[0].text == "first wish");
        answers = { FakeServer::calls ({ { "other_projects", "{}" }, { "other_projects", R"({"project":"old song"})" }, { "other_projects", R"({"project":"old","what":"chat"})" },
                                         { "other_projects", R"({"project":"old song","what":"chat","search":"warm"})" }, { "other_projects", R"({"project":"old song","what":"track","track":"cello"})" } }),
                    FakeServer::says ("Seen.") };
        next = 0;
        a.ask ("as in the old song");
        CHECK (settled (a) && a.lines().back().text == "Seen.");
        const auto m = last()["messages"];
        const auto n = m.size();
        CHECK (m[1]["content"].toString() == "first wish" && m[n - 7]["content"].toString().contains ("REQUEST: as in the old song"));
        CHECK (m[n - 5]["content"].toString().contains ("Older") && m[n - 4]["content"].toString().contains ("Cello") && m[n - 3]["content"].toString().startsWith ("ERROR"));
        CHECK (m[n - 2]["content"].toString().contains ("3 dB at 200 Hz") && ! m[n - 2]["content"].toString().contains ("thanks") && m[n - 1]["content"].toString().contains ("Cello"));
        CHECK (offers ("other_projects") && ai::Assistant::read (file).contains ("PERSON: first wish\nASSISTANT: Which style?"));

        // the person says it is a simple one
        a.setSettings ({ server.address(), "k", "gpt-5.6-sol", ai::Assistant::Settings::Level::weak });
        answers = { FakeServer::says ("Fine.") };
        next = 0;
        a.ask ("small");
        CHECK (settled (a) && ! offers ("other_projects") && last()["messages"].size() < 25 && last()["messages"][1]["content"].toString() != "first wish");
        a.forget();
        CHECK (! file.exists());

        a.setSettings ({ "https://api.openai.com", {}, "gpt-5.6-sol" });
        CHECK (a.isStrong() && ! a.mayLookIntoOtherProjects());
        a.setSettings ({ "https://api.openai.com", {}, "gpt-5.6-sol", {}, true });
        CHECK (a.mayLookIntoOtherProjects());
    }
    {
        // Claude in its own language
        DeskOnPaper q;
        q.run ("add_track", R"({"kind":"audio","name":"Vox"})");
        FakeServer server;
        std::vector<String> answers;
        size_t next = 0;
        server.reply = [&] (const String& path, const String&) -> std::pair<int, String>
        {
            if (path == "/anthropic/v1/models?limit=100")   return { 200, R"({"data":[{"id":"claude-fable-5-2"},{"id":"claude-opus-5-6"},{"id":"claude-opus-5-5"}]})" };
            if (path == "/anthropic/v1/messages")           return { 200, answers[next++] };
            return { 404, "{}" };
        };
        const auto events = [] (std::initializer_list<const char*> all) { String s; for (auto* e : all) s << "event: x\ndata: " << e << "\n\n"; return s; };
        ai::Assistant a (q);
        a.setSettings ({ server.address() + "/anthropic", "secret", {} });
        const auto settled = [&] { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! a.isBusy(); }, 15000); };
        const auto call = events ({ R"({"type":"message_start","message":{"id":"m"}})", R"({"type":"content_block_start","index":0,"content_block":{"type":"thinking","thinking":"","signature":""}})",
                                    R"({"type":"content_block_delta","index":0,"delta":{"type":"signature_delta","signature":"sig"}})", R"({"type":"content_block_stop","index":0})",
                                    R"({"type":"content_block_start","index":1,"content_block":{"type":"tool_use","id":"t1","name":"change_track","input":{}}})",
                                    R"({"type":"content_block_delta","index":1,"delta":{"type":"input_json_delta","partial_json":"{\"track\":\"Vox\","}})",
                                    R"({"type":"content_block_delta","index":1,"delta":{"type":"input_json_delta","partial_json":"\"volume_db\":-4}"}})",
                                    R"({"type":"content_block_start","index":2,"content_block":{"type":"tool_use","id":"t2","name":"undo_all","input":{}}})",
                                    R"({"type":"message_delta","delta":{"stop_reason":"tool_use"}})", R"({"type":"message_stop"})" });
        const auto done = events ({ R"({"type":"content_block_start","index":0,"content_block":{"type":"text","text":""}})", R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"Do"}})",
                                    R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"ne."}})", R"({"type":"message_delta","delta":{"stop_reason":"end_turn"}})" });
        answers = { call, done, done };
        a.ask ("quieter");
        CHECK (settled() && next == 2 && a.lines().back().text == "Done." && isNear (q.track ("Vox")->num ("volume"), -4) && a.currentModel() == "claude-opus-5-6" && a.isStrong());
        const auto body = juce::JSON::parse (server.bodies ("/anthropic/v1/messages")[1]);
        const auto m = body["messages"];
        CHECK (m.size() == 3 && m[1]["content"].size() == 3 && m[1]["content"][0]["signature"].toString() == "sig" && isNear ((double) m[1]["content"][1]["input"]["volume_db"], -4));
        CHECK (m[2]["role"].toString() == "user" && m[2]["content"].size() == 2 && m[2]["content"][0]["tool_use_id"].toString() == "t1" && ! (bool) m[2]["content"][0]["is_error"] && (bool) m[2]["content"][1]["is_error"]);
        CHECK (body["system"][0]["text"].toString().contains ("TORCH") && body["tools"][0]["input_schema"].isObject() && body["temperature"].isVoid() && (int) body["max_tokens"] > 0);
        a.ask ("again");
        CHECK (settled());
        const auto second = juce::JSON::parse (server.bodies ("/anthropic/v1/messages")[2])["messages"];
        CHECK (second.size() == 5 && second[1]["content"][0]["type"].toString() == "tool_use" && second[0]["content"][0]["text"].toString() == "quieter");       // old thoughts are not sent again
        CHECK (second[3]["content"][0]["cache_control"].isObject());
        answers.push_back (events ({ R"({"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}})" }));
        a.ask ("once more");
        CHECK (settled() && a.lines().back().text.contains ("Overloaded"));
    }

    // ---- the ears
    {
        ai::Pause q;
        using State = ai::Pause::State;
        for (int i = 0; i < 5; ++i)     q.add (0.002f, 0.1);
        CHECK (q.state() == State::waiting);
        for (int i = 0; i < 12; ++i)    q.add (i % 4 == 3 ? 0.002f : 0.08f, 0.1);
        CHECK (q.state() == State::speaking);
        for (int i = 0; i < 10; ++i)    q.add (0.003f, 0.1);
        CHECK (q.state() == State::speaking);
        for (int i = 0; i < 6; ++i)     q.add (0.003f, 0.1);
        CHECK (q.state() == State::finished);
        ai::Pause r;
        for (int i = 0; i < 90; ++i)    r.add (0.001f, 0.1);
        CHECK (r.state() == State::nothing);

        // 1 kHz stays, 12 kHz goes away
        const auto level = [] (double hz)
        {
            std::vector<float> in (48000);
            for (size_t i = 0; i < in.size(); ++i)
                in[i] = (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / 48000);
            const auto out = ai::Speech::to16k (in);
            CHECK (out.size() == 16000);
            float peak = 0;
            for (size_t i = 1000; i < 15000; ++i)
                peak = juce::jmax (peak, std::abs (out[i]));
            return peak;
        };
        CHECK (level (1000) > 0.98f && level (12000) < 0.003f);
        CHECK (ai::Speech::cleaned (String (juce::CharPointer_UTF8 (" [Музыка] Сделай тише. (кашель) *звук* "))) == String (juce::CharPointer_UTF8 ("Сделай тише.")));

        TempFolder folder;
        const auto file = folder.f.getChildFile ("x");
        file.replaceWithText ("abc");
        CHECK (ai::Speech::sha1Of (file) == "a9993e364706816aba3e25717850c26c9cd0d89d");
        file.replaceWithText (String::repeatedString ("a", 1000000));
        CHECK (ai::Speech::sha1Of (file) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
        file.replaceWithText (String::repeatedString ("a", 60));
        CHECK (ai::Speech::sha1Of (file).length() == 40);

        FakeServer server;
        server.reply = [] (const String&, const String&) { return std::pair<int, String> { 404, "" }; };
        server.file.setSize (3 << 20);
        juce::Random random (1);
        random.fillBitsRandomly (server.file.getData(), server.file.getSize());
        file.replaceWithData (server.file.getData(), server.file.getSize());
        const auto idle = [] (ai::Speech& s) { return pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! s.isDownloading(); }, 15000); };
        ai::Speech wrong (folder.f.getChildFile ("Speech"), server.address() + "/file.bin", "00");
        wrong.download();
        CHECK (wrong.isDownloading() && idle (wrong) && wrong.error().contains ("damaged") && ! wrong.isHere());
        ai::Speech s (folder.f.getChildFile ("Speech"), server.address() + "/file.bin", ai::Speech::sha1Of (file));
        s.download();
        CHECK (idle (s) && s.error().isEmpty() && s.isHere());
        CHECK (folder.f.getChildFile ("Speech").getNumberOfChildFiles (File::findFiles) == 1);

        // no speech model at all, and one without any knowledge if TORCH_WHISPER names it
        String error;
        s.recognise (std::vector<float> (16000), "ru", {}, 2, [&] (String, String e) { error = e; });
        CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! s.isRecognising(); }, 15000) && error.isNotEmpty());
        if (const auto name = juce::SystemStats::getEnvironmentVariable ("TORCH_WHISPER", {}); name.isNotEmpty())
        {
            ai::Speech real (File (name).getParentDirectory(), "http://127.0.0.1/" + File (name).getFileName(), "");
            std::vector<float> sound (48000);
            if (std::unique_ptr<juce::AudioFormatReader> r { juce::WavAudioFormat().createReaderFor (new juce::FileInputStream (File (juce::SystemStats::getEnvironmentVariable ("TORCH_SPEECH", {}))), true) })
            {
                juce::AudioBuffer<float> b (1, (int) r->lengthInSamples);
                r->read (&b, 0, b.getNumSamples(), 0, true, false);
                sound.assign (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
            }
            error = "?";
            String text;
            const auto start = monotonicMs();
            real.recognise (sound, "en", "Track, plugin.", 4, [&] (String t, String e) { text = t; error = e; });
            CHECK (pumpUntil ({}, [&] { juce::MessageManager::getInstance()->runDispatchLoopUntil (3); return ! real.isRecognising(); }, 120000));
            CHECK (error.isEmpty());
            std::cout << "heard: " << text << " (" << juce::roundToInt (monotonicMs() - start) << " ms) " << error << std::endl;
        }
    }
}

static void testKeys()
{
    using juce::KeyPress;
    using juce::ModifierKeys;
    // names there and back
    for (auto* name : { "Space", "Num 0", "Num Enter", "Ctrl+Shift+L", "Ctrl+Alt+]", ",", ";", "'", "Ctrl+=", "Alt+Shift+7", "F10", "Num .", "Tab", "Ctrl+Alt+-", "Shift+Enter", "Num +" })
    {
        const auto k = keys::read (name);
        CHECK (k.isValid());
        CHECK (keys::nameOf (k).replace ("Cmd", "Ctrl").replace ("Option", "Alt") == name);
    }
    CHECK (keys::readAll ("Ctrl+Z | Z").size() == 2 && keys::readAll (", | Num -").size() == 2 && keys::readAll ("").empty());

    // the same place on another layout is the same key
    const auto ctrl = ModifierKeys (ModifierKeys::commandModifier);
    const auto letter = [] (const char* utf8) { return (int) String (juce::CharPointer_UTF8 (utf8))[0]; };
    CHECK (keys::same (keys::onAmerican (KeyPress (letter ("\xd1\x8f"), ctrl, 0)), keys::read ("Ctrl+Z")));       // я
    CHECK (keys::same (keys::onAmerican (KeyPress (letter ("\xd0\x98"), 0, 0)), keys::read ("B")));               // И
    CHECK (keys::same (keys::onAmerican (KeyPress (letter ("\xd1\x96"), 0, 0)), keys::read ("S")));               // і
    CHECK (keys::same (keys::onAmerican (KeyPress (letter ("\xd0\xb1"), 0, 0)), keys::read (",")));               // б
    CHECK (keys::same (keys::onAmerican (KeyPress ('.'), 0x35, false), keys::read ("/")));
    CHECK (keys::same (keys::onAmerican (KeyPress (','), 0x53, false), keys::read ("Num .")));
    CHECK (keys::same (keys::onAmerican (KeyPress (KeyPress::returnKey), 0x1c, true), keys::read ("Num Enter")));
    CHECK (keys::same (keys::onAmerican (KeyPress (KeyPress::returnKey), 0x1c, false), keys::read ("Enter")));

    // no two names mean the same key
    juce::StringArray names { "Enter", "Num Enter", "Num .", "Del", "Ins", "Home", "End", "Page Up", "Page Down", "Left", "Right", "Up", "Down", "Tab", "Space", "Backspace", "Esc" };
    for (int i = 0; i < 26; ++i)    names.add (String::charToString ((juce::juce_wchar) ('A' + i)));
    for (int i = 0; i < 10; ++i)    { names.add (String (i)); names.add ("Num " + String (i)); }
    for (int i = 1; i <= 12; ++i)   names.add ("F" + String (i));
    for (int i = 0; i < names.size(); ++i)
        for (int j = 0; j < i; ++j)
            if (keys::same (keys::read (names[i]), keys::read (names[j])))
            {
                std::cout << "  " << names[i] << " is " << names[j] << std::endl;
                CHECK (false);
            }

    Keymap m;
    int told = 0;
    const auto fill = [] (Keymap& map)
    {
        map.add ("Undo", keys::readAll ("Ctrl+Z | Z"));
        map.add ("Split", keys::readAll ("B"));
        map.add ("Loop", keys::readAll ("L"));
        map.add ("Nothing", {});
    };
    fill (m);
    m.onChange = [&] { ++told; };
    CHECK (m.find (keys::read ("Z")) == "Undo" && m.find (keys::read ("Q")).isEmpty() && ! m.anyChanged());
    CHECK (m.assign ("Split", keys::read ("Z"), keys::read ("B")) == "Undo" && told > 0);
    CHECK (m.find (keys::read ("Z")) == "Split" && m.find (keys::read ("B")).isEmpty() && m.find (keys::read ("Ctrl+Z")) == "Undo");
    CHECK (m.assign ("Nothing", keys::read ("B")).isEmpty() && m.find (keys::read ("B")) == "Nothing");
    m.remove ("Loop", keys::read ("L"));
    CHECK (m.of ("Loop").empty() && m.isChanged ("Loop"));

    Keymap other;
    fill (other);
    other.fromText (m.toText());
    for (auto* c : { "Undo", "Split", "Loop", "Nothing" })
        CHECK (other.of (c).size() == m.of (c).size() && other.isChanged (c) == m.isChanged (c));
    CHECK (other.find (keys::read ("Z")) == "Split");
    other.fromText ("nonsense");
    CHECK (! other.anyChanged() && other.find (keys::read ("L")) == "Loop");

    // a new version has given a key to a new command that somebody uses already
    Keymap newer;
    newer.add ("New", keys::readAll ("Z | Q"));
    fill (newer);
    newer.fromText (m.toText());
    CHECK (newer.find (keys::read ("Z")) == "Split" && newer.find (keys::read ("Q")) == "New");

    m.reset ("Undo");
    CHECK (m.find (keys::read ("Z")) == "Undo" && ! m.isChanged ("Undo") && m.of ("Split").empty());
    m.reset ("Split");
    CHECK (m.find (keys::read ("B")) == "Split" && m.of ("Nothing").empty());
    m.resetAll();
    CHECK (! m.anyChanged() && m.find (keys::read ("L")) == "Loop");

    // ---- the sets of other programs: every key can be read and stands for one command only
    for (auto& set : keys::otherSets())
    {
        std::set<String> taken;
        for (auto& [command, names] : set.keys)
        {
            const auto all = keys::readAll (names);
            CHECK (all.size() == (size_t) juce::StringArray::fromTokens (names, "|", {}).size() || String (names).contains ("|"));
            CHECK (! all.empty());
            for (auto& k : all)
                if (! taken.insert (keys::nameOf (k)).second)
                {
                    std::cout << set.name << ": " << keys::nameOf (k) << " is there twice, also for " << command << std::endl;
                    CHECK (false);
                }
        }
    }
    {
        Keymap k;
        for (auto* c : { "Undo", "Split at the playhead or selection", "Mixer" })
            k.add (c, keys::readAll (String (c) == "Undo" ? "Ctrl+Z" : String (c) == "Mixer" ? "Ctrl+=" : "B"));
        keys::addOtherSets (k);
        CHECK (k.sets().size() == 5 && k.currentSet() == "protools");
        k.assign ("Mixer", keys::read ("F7"));
        k.useSet ("reaper");
        CHECK (k.currentSet() == "reaper" && ! k.anyChanged() && k.find (keys::read ("S")) == "Split at the playhead or selection" && k.find (keys::read ("F7")).isEmpty());
        k.assign ("Undo", keys::read ("F8"));
        Keymap again;
        for (auto* c : { "Undo", "Split at the playhead or selection", "Mixer" })
            again.add (c, keys::readAll (String (c) == "Undo" ? "Ctrl+Z" : String (c) == "Mixer" ? "Ctrl+=" : "B"));
        keys::addOtherSets (again);
        again.fromText (k.toText());
        CHECK (again.currentSet() == "reaper" && again.find (keys::read ("F8")) == "Undo");
        again.useSet ("protools");
        CHECK (again.find (keys::read ("F7")) == "Mixer" && again.find (keys::read ("F8")).isEmpty());
    }
    {
        // the notes have a list of their own: Backspace deletes them everywhere, and the keys that somebody gave to a command before there were two lists stay
        Keymap edit, notes;
        for (auto* c : { "Delete", "Copy", "Nudge back" })
            edit.add (c, keys::readAll (String (c) == "Delete" ? "Del" : String (c) == "Copy" ? "Ctrl+C" : ","));
        for (auto* c : { "Delete", "Copy", "Nudge back", "Transpose up", "Transpose down", "An octave up", "An octave down", "Nudge forwards" })
            notes.add (c, keys::readAll (String (c) == "Delete" ? "Del | Backspace" : String (c) == "Copy" ? "Ctrl+C" : ""));
        keys::addOtherSets (edit);
        keys::addSetsForNotes (notes);
        edit.assign ("Copy", keys::read ("F7"));
        notes.fromText (edit.toText());
        CHECK (notes.find (keys::read ("F7")) == "Copy");
        for (auto& set : notes.sets())
        {
            notes.useSet (set.id);
            CHECK (notes.find (keys::read ("Backspace")) == "Delete" && notes.find (keys::read ("Del")) == "Delete");
            std::set<String> taken;
            for (auto* c : { "Delete", "Copy", "Nudge back", "Transpose up", "Transpose down", "An octave up", "An octave down", "Nudge forwards" })
                for (auto& k : notes.of (c))
                    CHECK (taken.insert (keys::nameOf (k)).second);
        }
        notes.assign ("Delete", keys::read ("F9"));
        CHECK (edit.find (keys::read ("F9")).isEmpty());
    }
}

static void testCopying()
{
    Fixture f;
    auto& d = f.d;
    const auto apply = [&] (const Changes& c) { d.apply (tx (c)); };

    // healing what a cut has made: one clip as before
    const auto whole = *d.find (f.clip);
    apply (edits::split (d, f.clip, 10));
    CHECK (d.childrenOfType (f.playlist, "audio").size() == 2);
    std::set<String> both;
    for (auto* c : d.childrenOfType (f.playlist, "audio"))
        both.insert (c->id);
    CHECK (edits::nextEdge (d, { f.playlist }, 5, 1) == 10.0 && edits::nextEdge (d, { f.playlist }, 5, -1) == 4.0 && ! edits::nextEdge (d, { f.playlist }, 24, 1));
    apply (edits::heal (d, both));
    CHECK (d.childrenOfType (f.playlist, "audio").size() == 1);
    CHECK (isNear (d.find (f.clip)->num ("start"), whole.num ("start")) && isNear (d.find (f.clip)->num ("length"), whole.num ("length")));
    CHECK (edits::heal (d, { f.clip }).empty());

    // a range over a cut becomes a crossfade
    apply (edits::split (d, f.clip, 10));
    apply (edits::fadeRange (d, f.playlist, { 4.5, 5.5 }));
    {
        const auto c = d.childrenOfType (f.playlist, "audio");
        CHECK (c.size() == 2);
        auto* first = c[0]->num ("start") < c[1]->num ("start") ? c[0] : c[1];
        auto* second = first == c[0] ? c[1] : c[0];
        CHECK (isNear (edits::spanOf (d, *first).end, 5.5) && isNear (edits::spanOf (d, *second).start, 4.5));
        CHECK (isNear (first->num ("fadeOut"), 1) && isNear (second->num ("fadeIn"), 1));
        // pieces that overlap and fit together can be healed as well, and moved ones can't
        auto e = d;
        e.apply (tx ({ Change::set (second->id, { { "start", 40.0 } }) }));
        CHECK (edits::heal (e, { first->id, second->id }).empty());
    }

    // the same by pulling at the joint itself: longer, shorter, and only as far as there is sound
    {
        Fixture g;
        g.d.apply (tx (edits::split (g.d, g.clip, 10)));
        const auto sides = [&]
        {
            const auto c = g.d.childrenOfType (g.playlist, "audio");
            return c[0]->num ("start") < c[1]->num ("start") ? std::pair (c[0], c[1]) : std::pair (c[1], c[0]);
        };
        CHECK (! edits::jointOf (g.d, *sides().first, false) && ! edits::jointOf (g.d, *sides().second, true));
        const auto joint = edits::jointOf (g.d, *sides().first, true);
        CHECK (joint && isNear (joint->start, 5) && isNear (joint->end, 5));
        g.d.apply (tx (edits::stretchJoint (g.d, *sides().second, false, 0.4)));
        CHECK (isNear (edits::spanOf (g.d, *sides().first).end, 5.4) && isNear (edits::spanOf (g.d, *sides().second).start, 4.6));
        CHECK (isNear (sides().first->num ("fadeOut"), 0.8) && isNear (sides().second->num ("fadeIn"), 0.8));
        g.d.apply (tx (edits::stretchJoint (g.d, *sides().first, true, -0.3)));
        CHECK (isNear (edits::spanOf (g.d, *sides().first).end, 5.1) && isNear (sides().second->num ("fadeIn"), 0.2));
        g.d.apply (tx (edits::stretchJoint (g.d, *sides().first, true, -3)));
        CHECK (isNear (sides().first->num ("fadeOut"), edits::microFade) && edits::jointOf (g.d, *sides().first, true));
        g.d.apply (tx (edits::stretchJoint (g.d, *sides().first, true, 1000)));
        CHECK (edits::spanOf (g.d, *sides().first).end < edits::spanOf (g.d, *sides().second).end && edits::spanOf (g.d, *sides().first).start < edits::spanOf (g.d, *sides().second).start);
        // apart they have no joint
        g.d.apply (tx ({ Change::set (sides().second->id, { { "start", 60.0 } }) }));
        CHECK (! edits::jointOf (g.d, *sides().first, true) && edits::stretchJoint (g.d, *sides().first, true, 1).empty());
    }

    // copies where a drag would have moved them
    std::set<String> added;
    const auto count = d.childrenOfType (f.playlist, "audio").size();
    apply (edits::copyTo (d, { { f.clip, { { "start", 60.0 } } } }, &added));
    CHECK (added.size() == 1 && d.childrenOfType (f.playlist, "audio").size() == count + 1);
    CHECK (isNear (d.find (*added.begin())->num ("start"), 60) && isNear (d.find (f.clip)->num ("start"), 4) && d.find (*added.begin())->str ("file") == d.find (f.clip)->str ("file"));

    String midi, part;
    apply (edits::addTrack (d, "midi", "Keys", &midi));
    apply ({ Change::add ("part", "midi", { { "parent", midi }, { "start", 0 }, { "length", 4 } }), Change::add ("n", "note", { { "parent", "part" }, { "pitch", 60 }, { "start", 1 }, { "length", 1 } }) });
    added.clear();
    apply (edits::copyTo (d, { { "part", { { "start", 8 } } } }, &added));
    CHECK (added.size() == 1 && d.childrenOfType (*added.begin(), "note").size() == 1 && d.childrenOfType ("part", "note").size() == 1);

    // plugins
    String second, a, b, c, bus;
    apply (edits::addTrack (d, "audio", "Second", &second));
    apply (edits::addInsert (d, f.track, "eq", &a));
    apply (edits::addInsert (d, f.track, "comp", &b));
    apply (edits::addInsert (d, f.track, "delay", &c));
    apply ({ edits::setParam (d, b, "ratio", 0.75) });
    apply ({ Change::add ("pt", "point", { { "parent", b }, { "key", "ratio" }, { "start", 2 }, { "value", 0.5 } }) });
    const auto order = [&] (const String& t) { String s; for (auto* i : d.insertsOf (t)) s << i->str ("effect") << " "; return s; };
    CHECK (order (f.track) == "eq comp delay ");
    CHECK (edits::placeInsert (d, b, f.track, 1, false).empty() && edits::placeInsert (d, b, f.track, 2, false).empty());
    apply (edits::placeInsert (d, c, f.track, 0, false));
    CHECK (order (f.track) == "delay eq comp " && d.find (c) != nullptr);
    apply (edits::placeInsert (d, c, f.track, 3, false));
    CHECK (order (f.track) == "eq comp delay ");
    apply (edits::placeInsert (d, b, f.track, 0, true));
    CHECK (order (f.track) == "comp eq comp delay ");
    apply (edits::placeInsert (d, b, second, 0, true));
    CHECK (order (second) == "comp " && d.find (b) != nullptr);
    {
        const auto copy = d.insertsOf (second).front()->id;
        CHECK (copy != b);
        const auto params = d.childrenOf (copy), old = d.childrenOf (b);
        CHECK (params.size() == 2 && params.size() == old.size());
        auto* p = d.find (edits::paramId (copy, "ratio"));
        CHECK (p != nullptr && isNear (p->num ("value"), 0.75));
        CHECK (d.find (copy)->num ("p0") == d.find (b)->num ("p0"));
    }
    apply (edits::placeInsert (d, a, second, 1, false));
    CHECK (order (second) == "comp eq " && order (f.track) == "comp comp delay " && d.find (a) == nullptr);
    // an instrument needs a MIDI track, and is the first there
    apply (edits::addInsert (d, midi, synth1, &a));
    apply (edits::addInsert (d, midi, "eq"));
    CHECK (edits::placeInsert (d, a, second, 0, true).empty());
    const auto eq = d.insertsOf (midi).back()->id;
    CHECK (edits::placeInsert (d, eq, midi, 0, false).empty() || (apply (edits::placeInsert (d, eq, midi, 0, false)), d.insertsOf (midi).front()->id == a));
    String midi2;
    apply (edits::addTrack (d, "midi", "Keys 2", &midi2));
    apply (edits::placeInsert (d, eq, midi2, 0, true));
    apply (edits::placeInsert (d, a, midi2, 1, true));
    CHECK (d.insertsOf (midi2).size() == 2 && d.insertsOf (midi2).front()->str ("effect") == synth1);

    // sends
    apply (edits::addTrack (d, "aux", "Hall", &bus));
    String send;
    apply (edits::addSend (d, f.track, bus, &send));
    CHECK (d.find (send) != nullptr);
    apply ({ Change::set (send, { { "level", -9.0 } }) });
    const auto level = d.find (send)->num ("level");
    apply (edits::placeSend (d, send, second, 0, true));
    CHECK (d.childrenOfType (second, "send").size() == 1 && d.childrenOfType (f.track, "send").size() == 1);
    CHECK (isNear (d.childrenOfType (second, "send").front()->num ("level"), level));
    CHECK (edits::placeSend (d, send, second, 0, true).empty());            // it sends there already
    CHECK (edits::placeSend (d, send, bus, 0, false).empty());              // a circle
    apply (edits::placeSend (d, send, midi, 0, false));
    CHECK (d.childrenOfType (midi, "send").size() == 1 && d.childrenOfType (f.track, "send").empty());
}

static void testClipEq()
{
    ClipEq e;
    CHECK (e.toText().isEmpty() && e.doesNothing() && isNear (e.decibelsAt (440), 0));
    e.bands[ClipEq::bell1] = { true, 440, -12, 1 };
    e.bands[ClipEq::lowCut] = { true, 100, 0, 0.7 };
    CHECK (ClipEq::read (e.toText()) == e && ! e.doesNothing());
    CHECK (isNear (e.decibelsAt (440), -12, 0.2) && e.decibelsAt (25) < -20 && isNear (e.decibelsAt (10000), 0, 0.3));
    e.on = false;
    CHECK (e.doesNothing() && ClipEq::read (e.toText()) == e);
    CHECK (ClipEq::read ("rubbish") == ClipEq());
    for (auto& b : ClipEq::read ("1;1 nan -999 0;1 -5 99 1e9;1 1e300 99 x;1 1 1 1;1 1 1 1;1 1 1 1").bands)
        CHECK (b.freq >= 20 && b.freq <= 20000 && std::abs (b.gain) <= 18 && b.q >= 0.2 && b.q <= 12);

    TempFolder folder;
    const auto tone = folder.f.getChildFile ("tone.wav"), out = folder.f.getChildFile ("out.wav");
    {
        juce::AudioBuffer<float> x (2, 44100);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < 44100; ++i)
                x.setSample (c, i, 0.2f * std::sin ((float) i * 0.0627f));       // 440 Hz
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (tone), 44100, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (x, 0, 44100);
    }
    Fixture f;
    auto& d = f.d;
    const auto name = String::repeatedString ("a", 64) + ".wav";
    d.apply (tx ({ Change::set (f.clip, { { "start", 0 }, { "length", 1 }, { "source", 1 } }),
                   Change::add ("c2", "audio", { { "parent", f.playlist }, { "file", name }, { "start", 4 }, { "length", 1 }, { "source", 1 } }) }));
    EngineBridge engine ([&] (const String&) { return tone; }, false);
    const auto levels = [&]
    {
        engine.sync (d);
        CHECK (engine.render (out, 3));
        const auto w = readWav (out);
        return std::pair { peak (w, 0.3, 0.7), peak (w, 2.3, 2.7) };
    };
    auto l = levels();
    CHECK (isNear (l.first, 0.2, 0.005) && isNear (l.second, 0.2, 0.005));
    // only this clip, also when it is changed again, switched off, and cut
    e = {};
    e.bands[ClipEq::bell1] = { true, 440, 6.0206, 1 };
    d.apply (tx ({ Change::set ("c2", { { "eq", e.toText() } }) }));
    l = levels();
    CHECK (isNear (l.first, 0.2, 0.005) && isNear (l.second, 0.4, 0.01));
    e.bands[ClipEq::bell1].gain = -6.0206;
    d.apply (tx ({ Change::set ("c2", { { "eq", e.toText() } }) }));
    CHECK (isNear (levels().second, 0.1, 0.005));
    d.apply (tx (edits::split (d, "c2", 4.4)));
    CHECK (isNear (levels().second, 0.1, 0.005));
    e.on = false;
    d.apply (tx ({ Change::set ("c2", { { "eq", e.toText() } }) }));
    CHECK (isNear (levels().first, 0.2, 0.005));

    // a muted clip is silent, also in a rendered file, and is not joined with one that is heard
    const auto pieces = std::set<String> { "c2", [&] { for (auto& [id, x] : d.all()) if (x.type == "audio" && id != "c2" && id != f.clip) return id; return String(); }() };
    CHECK (pieces.size() == 2 && edits::heal (d, pieces).empty());       // the EQ differs
    for (auto& id : pieces)
        d.apply (tx ({ Change::set (id, { { "eq", "" } }) }));
    CHECK (! edits::heal (d, pieces).empty());
    d.apply (tx ({ Change::set ("c2", { { "muted", true } }) }));
    CHECK (edits::heal (d, pieces).empty());
    CHECK (levels().first > 0.19 && peak (readWav (out), 2.02, 2.18) < 0.001 && levels().second > 0.19);
    d.apply (tx ({ Change::set (f.clip, { { "muted", true } }), Change::set ("c2", { { "muted", false } }) }));
    CHECK (levels().first < 0.001 && peak (readWav (out), 2.02, 2.18) > 0.19);
    d.apply (tx ({ Change::set (f.clip, { { "muted", false } }) }));

    // a playlist that comes with the first clip in it, while the other one is heard
    const auto active = d.activePlaylist (f.track)->id;
    d.apply (tx ({ edits::addPlaylist (d, f.track, "lane"), Change::set (f.clip, { { "start", 8 }, { "parent", "lane" } }) }));
    CHECK (d.find (f.clip)->parent() == "lane" && d.activePlaylist (f.track)->id == active && d.playlistsOf (f.track).size() == 2);
    CHECK (d.find ("lane")->str ("name") == "Vox.02" && levels().first < 0.001);
}

static void testExternal()
{
    using Kind = ExternalClock::State::Kind;
    using Midi = juce::MidiMessage;
    juce::Random random (7);
    // ticks as they come over a cable: up to 2 ms late. Gives the time after the last one
    const auto ticks = [&random] (ExternalClock& c, double& at, double bpm, int number, int device = 1)
    {
        for (int i = 0; i < number; ++i, at += 2500 / bpm)
            c.feed (device, Midi::midiClock(), at + random.nextDouble() * 2);
    };
    {
        ExternalClock c;
        double at = 1000;
        CHECK (c.at (at).kind == Kind::none);
        ticks (c, at, 120, 96);
        CHECK (c.at (at).kind == Kind::clock && ! c.at (at).running && isNear (ExternalClock::tidy (c.at (at).bpm), 120, 1.0e-6));

        // start: the first tick after it is the first beat
        const auto starts = c.at (at).starts;
        c.feed (1, Midi::midiStart(), at - 5);
        CHECK (c.at (at).starts == starts + 1);
        const auto begin = at;
        ticks (c, at, 120, 24 * 8);
        CHECK (c.at (at).running && isNear (c.at (at).at, (at + 0 - begin - 1) / 500, 0.005));
        // the place between two ticks, and another input that talks as well
        CHECK (isNear (c.at (at + 10).at - c.at (at).at, 0.02, 0.002));
        c.feed (2, Midi::midiStop(), at);
        CHECK (c.at (at).running);

        // another tempo is understood soon
        const auto beat = c.at (at).at;
        const auto change = at;
        ticks (c, at, 93.5, 96);
        CHECK (isNear (ExternalClock::tidy (c.at (at).bpm), 93.5, 0.11));
        CHECK (isNear (c.at (at).at - beat, (at - change) * 93.5 / 60000, 0.03));

        // stop, a place, continue
        c.feed (1, Midi::midiStop(), at);
        CHECK (! c.at (at).running && isNear (c.at (at).at, 12, 1.0e-6));
        c.feed (1, Midi::songPositionPointer (64), at);
        CHECK (isNear (c.at (at).at, 16, 1.0e-6));
        c.feed (1, Midi::midiContinue(), at);
        ticks (c, at, 93.5, 24);
        CHECK (c.at (at).running && isNear (c.at (at).at, 17, 0.01));

        // the cable is pulled out, and the other one leads from then on
        CHECK (! c.at (at + 700).running);
        at += 3000;
        c.feed (2, Midi::midiStart(), at);
        ticks (c, at, 140, 48, 2);
        CHECK (c.at (at).running && isNear (c.at (at).at, 2, 0.01) && isNear (c.at (at).bpm, 140, 0.5));
        c.reset();
        CHECK (c.at (at).kind == Kind::none);
    }
    // MIDI Timecode in its four kinds, from 01:00:59 on, so that it passes a minute
    const std::pair<double, int> kinds[] { { 24, 0 }, { 25, 1 }, { 30000.0 / 1001, 2 }, { 30, 3 } };
    for (auto [rate, type] : kinds)
    {
        ExternalClock c;
        const int whole = juce::roundToInt (rate);
        const auto feed = [&] (int frames, double begin, int first)
        {
            for (int f = first; f < first + frames; f += 2)
            {
                auto shown = f;
                if (type == 2 && shown >= 60 * whole)
                    shown += 2;                                 // 00:59;29 is followed by 01:00;02
                const int parts[] { shown % whole, shown / whole % 60, shown / whole / 60, 1 };
                for (int q = 0; q < 8; ++q)
                {
                    auto v = (parts[q / 2] >> (q % 2 * 4)) & 15;
                    if (q == 7)
                        v |= type << 1;
                    c.feed (1, Midi::quarterFrame (q, v), begin + (f - first + q / 4.0) * 1000 / rate + random.nextDouble());
                }
            }
            return begin + frames * 1000 / rate;
        };
        auto at = feed (whole * 2 / 2 * 2, 5000, 59 * whole);
        CHECK (c.at (at).kind == Kind::timecode && c.at (at).running && isNear (c.at (at).at, 61 * whole / rate, 0.004));
        const auto starts = c.at (at).starts;
        CHECK (starts == 1);
        at = feed (whole / 2 * 2, at, 10 * whole);              // it was wound back
        CHECK (c.at (at).starts == starts + 1 && isNear (c.at (at).at, (10 * whole + whole / 2 * 2) / rate, 0.004));
        CHECK (c.at (at + 300).kind == Kind::none);
        c.feed (1, Midi::fullFrame (1, 0, 20, 0, (Midi::SmpteTimecodeType) type), at + 1000);
        CHECK (! c.at (at + 1000).running && isNear (c.at (at + 5000).at, 20 * whole / rate, 0.002));
    }
    // a machine that says only start and stop
    {
        ExternalClock c;
        c.feed (1, juce::MidiMessage::midiStart(), 1000);
        CHECK (c.at (1010).running && c.at (900000).running);
        c.feed (1, juce::MidiMessage::midiStop(), 901000);
        CHECK (! c.at (901001).running);
    }
    CHECK (ExternalClock::tidy (119.98) == 120 && ExternalClock::tidy (92.51) == 92.5 && isNear (ExternalClock::tidy (100.13), 100.13, 1.0e-9));
}

//==============================================================================
/** Curves and centres of fades, in the document and as they are heard. */
static void testFades()
{
    for (int curve = 0; curve < 4; ++curve)
        for (auto centre : { 0.05, 0.5, 0.8 })
        {
            bool rises = true;
            for (int i = 0; i < 100; ++i)
                rises = rises && fades::gainAt ((i + 1) / 100.0, curve, centre) > fades::gainAt (i / 100.0, curve, centre);
            CHECK (rises && isNear (fades::gainAt (0, curve, centre), 0) && isNear (fades::gainAt (1, curve, centre), 1));
            CHECK (isNear (fades::gainAt (centre, curve, centre), fades::gainAt (0.5, curve, 0.5)));
        }

    TempFolder folder;
    const auto steady = folder.f.getChildFile ("steady.wav"), out = folder.f.getChildFile ("out.wav");
    {
        juce::AudioBuffer<float> x (2, 44100 * 4);
        for (int c = 0; c < 2; ++c)
            juce::FloatVectorOperations::fill (x.getWritePointer (c), 0.4f, x.getNumSamples());
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (steady), 44100, 2, 24, {}, 0));
        w->writeFromAudioSampleBuffer (x, 0, x.getNumSamples());
    }
    // 120 bpm: the first from 0 to 2 s, the second from 1 to 3 s
    Fixture f;
    auto& d = f.d;
    d.apply (tx ({ Change::set (f.clip, { { "start", 0 }, { "length", 2 }, { "source", 4 } }),
                   Change::add ("c2", "audio", { { "parent", f.playlist }, { "file", d.find (f.clip)->str ("file") }, { "start", 2 }, { "length", 2 }, { "offset", 1 }, { "source", 4 } }) }));
    d.apply (tx (edits::withCrossfades (d, { Change::set ("c2", { { "gain", 0 } }) }, "c2")));
    CHECK (isNear (d.find (f.clip)->num ("fadeOut"), 1) && isNear (d.find ("c2")->num ("fadeIn"), 1));
    const auto spot = fades::at (d, f.playlist, 1.5);
    CHECK (spot.isCross() && spot.out == f.clip && spot.in == "c2" && isNear (spot.span.start, 1) && isNear (spot.span.end, 2) && isNear (spot.centre, 1.5) && spot.curve == 0);
    CHECK (! fades::at (d, f.playlist, 0.5).exists() && ! fades::at (d, f.playlist, 2.5).exists());

    EngineBridge engine ([&] (const String&) { return steady; }, false);
    const auto heard = [&] (std::vector<double> places)
    {
        engine.sync (d);
        CHECK (engine.render (out, 3));
        const auto w = readWav (out);
        std::vector<double> v;
        for (auto t : places)
            v.push_back (w.getSample (0, (int) (t * 44100)) / 0.4);
        return v;
    };
    // the engine's own even crossfade, and then one of ours: the sum is always the same
    for (auto v : heard ({ 0.5, 1.1, 1.3, 1.5, 1.9, 2.5 }))
        CHECK (isNear (v, 1, 0.01));
    d.apply (tx (fades::moveCentre (d, spot, 1.2)));
    CHECK (isNear (d.find ("c2")->num ("centreIn"), 0.2) && isNear (d.find (f.clip)->num ("centreOut"), 0.8) && isNear (fades::at (d, f.playlist, 1.9).centre, 1.2));
    for (auto v : heard ({ 0.5, 1.1, 1.3, 1.5, 1.9, 2.5 }))
        CHECK (isNear (v, 1, 0.01));
    {
        // one file instead of the clips sounds the same, and whoever has the recipe makes the same file
        ClipEq eq;
        eq.bands[ClipEq::bell1] = { true, 800, 6, 1 };
        auto whole = d;
        whole.apply (tx ({ Change::set ("c2", { { "gain", -6 }, { "eq", eq.toText() } }), Change::set (f.clip, { { "fadeIn", 0.3 }, { "curveIn", 2 } }) }));
        const edits::Span part { 0.25, 2.75 };
        const auto recipe = consolidate::recipeFor (whole, f.playlist, part);
        CHECK (recipe.pieces.size() == 2 && consolidate::Recipe::read (recipe.toText()).toText() == recipe.toText());
        ProjectFolder ours (folder.f.getChildFile ("ours")), theirs (folder.f.getChildFile ("theirs"));
        const std::map<String, juce::File> files { { recipe.pieces[0].sound, steady } };
        const auto go = [] { return true; };
        const auto made = consolidate::make (recipe, files, ours, {}, go);
        CHECK (made.isNotEmpty() && consolidate::make (recipe, files, theirs, made, go) == made && theirs.isHere (made));
        CHECK (consolidate::make (recipe, files, theirs, String::repeatedString ("0", 64) + ".flac", go).isEmpty() && consolidate::make (recipe, {}, theirs, {}, go).isEmpty());
        auto after = whole;
        const auto step = tx (consolidate::replace (whole, f.playlist, part, made, "One", "one"));
        after.apply (step);
        CHECK (after.childrenOfType (f.playlist, "audio").size() == 3 && isNear (after.find ("one")->num ("length"), 2.5));
        {
            History h;
            h.record (whole, step, {});
            auto back = after;
            back.apply (tx (h.undo (back, step.author)));
            CHECK (back.childrenOfType (f.playlist, "audio").size() == 2 && back == whole);
            back.apply (tx (h.redo (back, step.author)));
            CHECK (back == after);
        }
        EngineBridge both ([&] (const String& name) { return name == made ? ours.fileFor (made) : steady; }, false);
        const auto play = [&] (const Document& what)
        {
            both.sync (what);
            CHECK (both.render (out, 3));
            return readWav (out);
        };
        const auto a = play (whole), b = play (after);
        float most = 0;
        for (int i = 11025 + 60; i < 121275 - 60; ++i)      // the engine smooths cuts a little
            most = juce::jmax (most, std::abs (a.getSample (0, i) - b.getSample (0, i)));
        std::cout << "    consolidated: at most " << most << " apart\n";
        CHECK (most < 0.01f);

        // a packed file sounds from its first sample, also where the clip begins within a block
        const auto falling = folder.f.getChildFile ("falling.flac");
        {
            juce::AudioBuffer<float> x (1, 44100);
            for (int i = 0; i < x.getNumSamples(); ++i)
                x.setSample (0, i, 0.5f - (float) i / 88200.0f);
            juce::FlacAudioFormat flac;
            std::unique_ptr<juce::AudioFormatWriter> w (flac.createWriterFor (new juce::FileOutputStream (falling), 44100, 1, 24, {}, 5));
            w->writeFromAudioSampleBuffer (x, 0, x.getNumSamples());
        }
        EngineBridge packed ([&] (const String&) { return falling; }, false);
        Fixture g;
        g.d.apply (tx ({ Change::set (g.clip, { { "start", 0.5 }, { "length", 0.9 }, { "source", 1 } }) }));
        packed.sync (g.d);
        CHECK (packed.render (out, 1));
        const auto heardOne = readWav (out);
        for (int i : { 10, 100, 230, 300, 600 })
            CHECK (isNear (heardOne.getSample (0, 11025 + i), 0.5 - i / 88200.0, 0.0005));
        CHECK (heardOne.getSample (0, 11000) == 0.0f);
    }

    // one side alone shows where the centre is
    d.apply (tx ({ Change::set ("c2", { { "gain", -60 } }) }));
    auto v = heard ({ 0.5, 1.2, 1.5 });
    CHECK (isNear (v[0], 1, 0.01) && isNear (v[1], 0.5, 0.01) && isNear (v[2], 0.2, 0.01));
    d.apply (tx ({ Change::set ("c2", { { "gain", 0 } }) }));

    d.apply (tx (fades::setCurve (spot, fades::equalPower)));
    v = heard ({ 0.5, 1.2, 1.99, 2.5 });
    CHECK (isNear (v[0], 1, 0.01) && isNear (v[1], std::sqrt (2.0), 0.01) && isNear (v[3], 1, 0.01));
    d.apply (tx (fades::setCurve (spot, fades::slow)));
    CHECK (isNear (heard ({ 1.2 })[0], 2 - std::sqrt (2.0), 0.01));

    // a cut takes the fade away with its shape
    d.apply (tx (edits::split (d, "c2", 5)));
    double curves = 0;
    for (auto* c : d.childrenOf (f.playlist))
        if (c->num ("fadeIn") == 0)
            curves += c->num ("curveIn") + std::abs (c->num ("centreIn") - 0.5);
    CHECK (d.childrenOf (f.playlist).size() == 3 && curves == 0);
}

/** Which plugins are opened when Torch starts. These hold nothing that runs, only the files that are compared. */
static void testLibrary()
{
    TempFolder t;
    const auto folder = t.f.getChildFile ("VST3"), listFile = t.f.getChildFile ("plugins.xml");
    const auto before = juce::SystemStats::getEnvironmentVariable ("TORCH_PLUGINS", {});
    const auto setFolders = [] (const String& to)
    {
       #if JUCE_WINDOWS
        _putenv_s ("TORCH_PLUGINS", to.toRawUTF8());
       #else
        to.isEmpty() ? unsetenv ("TORCH_PLUGINS") : setenv ("TORCH_PLUGINS", to.toRawUTF8(), 1);
       #endif
    };
    setFolders (folder.getFullPathName());
    const auto part = [&] (const String& name, const String& path) { return folder.getChildFile (name + ".vst3/Contents").getChildFile (path); };
    for (auto* name : { "One", "Two", "Three", "Four", "Five" })
    {
        const auto program = part (name, String ("other-machine/") + name + ".vst3");
        program.create();
        program.replaceWithText ("nothing that runs");
        part (name, "Resources/Presets/A.txt").create();
    }
    // the list is only written when something was opened, so what is written shows it
    const auto opened = [&] (bool everything = false)
    {
        const auto old = listFile.loadFileAsString();
        std::map<String, String> was, now;
        const auto read = [&]
        {
            std::map<String, String> all;
            if (const auto xml = juce::parseXML (listFile))
                if (auto* files = xml->getChildByName ("FILES"))
                    for (auto* e : files->getChildIterator())
                        all[File (e->getStringAttribute ("path")).getFileNameWithoutExtension()] = e->getStringAttribute ("stamp");
            return all;
        };
        was = read();
        listFile.setLastModificationTime (juce::Time (2020, 1, 1, 0, 0));
        const auto time = listFile.getLastModificationTime();
        PluginLibrary library (listFile);
        library.scan (everything);
        while (library.isScanning())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        now = read();
        juce::StringArray changed;
        for (auto& [name, stamp] : now)
            if (auto i = was.find (name); i == was.end() || i->second != stamp)
                changed.add (name);
        if (changed.isEmpty() && listFile.getLastModificationTime() != time)
            changed.add ("again");
        return changed.joinIntoString (" ");
    };
    CHECK (opened() == "Five Four One Three Two");
    CHECK (opened().isEmpty());

    part ("Two", "Resources/Presets/B.txt").create();           // a preset is not a new version
    CHECK (opened().isEmpty());
    part ("Two", "other-machine/Two.vst3").replaceWithText ("a new version");
    CHECK (opened() == "Two");
    part ("Six", "other-machine/Six.vst3").create();
    CHECK (opened() == "Six");
    CHECK (opened (true) == "again");

    // a plugin that goes and comes back
    const auto three = folder.getChildFile ("Three.vst3"), away = t.f.getChildFile ("Three.vst3");
    CHECK (three.moveFileTo (away) && opened().isEmpty());
    part ("Seven", "other-machine/Seven.vst3").create();
    CHECK (opened() == "Seven" && ! listFile.loadFileAsString().contains ("Three"));
    CHECK (away.moveFileTo (three) && opened() == "Three");

    // another folder that somebody added, what could not be opened, and what is hidden
    {
        const auto more = t.f.getChildFile ("More");
        const auto extra = more.getChildFile ("Extra.vst3/Contents/other-machine/Extra.vst3");
        extra.create();
        extra.replaceWithText ("nothing that runs");
        const auto done = [] (PluginLibrary& l) { while (l.isScanning()) juce::MessageManager::getInstance()->runDispatchLoopUntil (10); };
        const PluginRef some { 77, "Some", true };
        {
            PluginLibrary l (listFile);
            CHECK (! l.failed().joinIntoString (" ").contains ("Extra") && l.failed().joinIntoString (" ").contains ("Two"));
            l.setOwnFolders ({ more.getFullPathName() });
            l.scan();
            done (l);
            CHECK (l.failed().joinIntoString (" ").contains ("Extra"));
            l.setHidden (some, true);
        }
        {
            PluginLibrary l (listFile);
            CHECK (l.ownFolders() == juce::StringArray (more.getFullPathName()) && l.isHidden (some) && l.failed().joinIntoString (" ").contains ("Extra"));
            l.retry (l.failed());
            done (l);
            CHECK (l.failed().joinIntoString (" ").contains ("Extra"));
            l.setHidden (some, false);
            l.setOwnFolders ({});
            l.scan();
            done (l);
            CHECK (! l.isHidden (some) && ! l.failed().joinIntoString (" ").contains ("Extra") && l.failed().joinIntoString (" ").contains ("Two"));
        }
        opened();
    }

    // the list of an older version: what was broken there is known already, the others are new
    {
        juce::XmlElement old ("PLUGINS");
        old.addChildElement (juce::KnownPluginList().createXml().release());
        old.setAttribute ("broken", folder.getChildFile ("One.vst3").getFullPathName() + "|12345\n" + three.getFullPathName() + "|1\n");
        old.writeTo (listFile);
    }
    CHECK (opened() == "Five Four One Seven Six Three Two");    // all are in the new list,
    CHECK (opened().isEmpty());                                 // and that was it
    setFolders (before);
}

/** The overviews that waves are drawn from. */
//==============================================================================
static void testMidi()
{
    using namespace midi;
    Document d;
    String keys;
    d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
    d.apply (tx ({ Change::add ("part", "midi", { { "parent", keys }, { "start", 2 }, { "length", 8 } }),
                   Change::add ("a", "note", { { "parent", "part" }, { "pitch", 60 }, { "start", 0.05 }, { "length", 0.4 } }),
                   Change::add ("b", "note", { { "parent", "part" }, { "pitch", 64 }, { "start", 0.45 }, { "length", 0.6 }, { "velocity", 80 } }) }));
    const auto note = [&] (const char* id) -> const Entity& { return *d.find (id); };
    const auto does = [&] (Changes c) { d.apply (tx (std::move (c))); };
    const std::vector<String> both { "a", "b" };

    // ---- quantising starts from what was played, so it can be tried again and again
    Quantise q;
    q.step = 0.5;
    does (quantise (d, both, q));
    CHECK (isNear (note ("a").num ("start"), 0) && isNear (note ("b").num ("start"), 0.5) && isNear (note ("a").num ("length"), 0.4));
    q.strength = 0.5;
    does (quantise (d, both, q));
    CHECK (isNear (note ("a").num ("start"), 0.025) && isNear (note ("b").num ("start"), 0.475));
    q.strength = 1;
    q.ends = true;
    does (quantise (d, both, q));
    CHECK (isNear (note ("a").num ("length"), 0.5) && isNear (note ("b").num ("length"), 0.5));
    does (restoreTiming (d, both));
    CHECK (isNear (note ("a").num ("start"), 0.05) && isNear (note ("b").num ("length"), 0.6) && note ("a").num ("was") < 0);
    CHECK (restoreTiming (d, both).empty());
    q = {};
    q.step = 0.5;
    q.swing = 1;
    CHECK (isNear (nearest (0.6, q), 2.0 / 3) && isNear (nearest (1.1, q), 1));
    std::vector<edits::PlayedNote> played { { 60, 100, 0.3, 0.2 } };
    q = {};
    quantise (played, q);
    CHECK (isNear (played[0].start, 0.25) && isNear (played[0].was, 0.3));

    // ---- the rest
    does (transpose (d, both, 12));
    CHECK (isNear (note ("a").num ("pitch"), 72) && isNear (note ("b").num ("pitch"), 76));
    CHECK (transpose (d, both, 60).empty());        // all or none
    does (legato (d, both));
    CHECK (isNear (note ("a").num ("length"), 0.4) && isNear (note ("b").num ("length"), 0.6));
    juce::Random random (5);
    const auto before = note ("a").num ("start");
    does (humanise (d, both, 0.02, 10, random));
    CHECK (std::abs (note ("a").num ("start") - before) <= 0.02 && isNear (note ("a").num ("was"), before));
    CHECK (notesIn (d, { "part" }).size() == 2);
    CHECK (isInScale (62, 0, 1) && ! isInScale (61, 0, 1) && isInScale (61, 0, 0) && isInScale (63, 0, 2));

    // ---- controllers: what is drawn over goes, and what comes after stays what it was
    CHECK (isNear (messageOf ("bend", 0.5, 1).getPitchWheelValue(), 8192, 1) && messageOf ("64", 1, 3).isSustainPedalOn() && controlOf (juce::MidiMessage::controllerEvent (1, 11, 127), 2)->key == "11");
    does (writeControl (d, "part", "1", { { 0, 0.2 }, { 1, 0.4 }, { 2, 0.6 } }));
    const auto valueAt = [&] (double beat)
    {
        double at = -1, v = 0;
        for (auto* e : d.childrenOfType ("part", "cc"))
            if (e->str ("key") == "1" && e->num ("start") <= beat && e->num ("start") > at)
            {
                at = e->num ("start");
                v = e->num ("value");
            }
        return v;
    };
    CHECK (isNear (valueAt (0.5), 0.2, 0.01) && isNear (valueAt (1.5), 0.4, 0.01));
    does (writeControl (d, "part", "1", { { 0.8, 1.0 }, { 1.2, 1.0 } }));
    CHECK (isNear (valueAt (1), 1, 0.01) && isNear (valueAt (1.5), 0.4, 0.01) && isNear (valueAt (0.5), 0.2, 0.01));

    // cutting a clip keeps the controllers on both sides
    does (edits::split (d, "part", 3.5));
    size_t controls = 0;
    for (auto* c : d.childrenOfType (keys, "midi"))
        controls += d.childrenOfType (c->id, "cc").empty() ? 0 : 1;
    CHECK (d.childrenOfType (keys, "midi").size() == 2 && controls == 2);

    // ---- a MIDI file there and back
    TempFolder t;
    const auto file = t.f.getChildFile ("song.mid");
    {
        juce::MidiFile m;
        m.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence s;
        s.addEvent (juce::MidiMessage::textMetaEvent (3, "Bass"));
        s.addEvent (juce::MidiMessage::noteOn (1, 40, (juce::uint8) 90), 480);
        s.addEvent (juce::MidiMessage::noteOff (1, 40), 960);
        s.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 480);
        m.addTrack (s);
        juce::FileOutputStream out (file);
        m.writeTo (out);
    }
    const auto parts = readMidiFile (file, 120);
    CHECK (isMidiFile (file) && parts.size() == 1);
    if (parts.size() == 1)
    {
        CHECK (parts[0].name == "Bass" && parts[0].notes.size() == 1 && isNear (parts[0].notes[0].start, 1) && isNear (parts[0].notes[0].length, 1) && parts[0].controls.size() == 1);
        std::set<String> added;
        const auto tracks = d.tracks().size();
        does (edits::addMidiParts (d, parts, {}, 8, &added));
        CHECK (d.tracks().size() == tracks + 1 && added.size() == 1 && isNear (d.find (*added.begin())->num ("start"), 8));
    }
    file.replaceWithText ("MThd nonsense");
    CHECK (readMidiFile (file, 120).empty());
}

/** Strip silence, recording over something, crossfades that go, and going back to an earlier state. */
static void testEditing()
{
    // ---- silence
    {
        Fixture f;                      // ten seconds from beat 4 = second 2
        std::vector<float> peaks (1000, 0.001f);
        for (int i = 200; i < 300; ++i)     peaks[(size_t) i] = 0.5f;
        for (int i = 700; i < 800; ++i)     peaks[(size_t) i] = 0.4f;
        const auto threshold = silence::suggestedThreshold (peaks);
        CHECK (threshold > -60 && threshold < -8);
        silence::Settings s;
        s.threshold = -40;
        s.before = s.after = 0.1;
        const auto loud = silence::loudParts (peaks, 0, 0.01, s);
        CHECK (loud.size() == 2);
        if (loud.size() == 2)
        {
            CHECK (isNear (loud[0].start, 1.9, 0.011) && isNear (loud[0].end, 3.1, 0.011) && isNear (loud[1].start, 6.9, 0.011));
            std::set<String> pieces;
            const auto before = f.d;
            f.d.apply (tx (silence::strip (f.d, f.clip, loud, &pieces)));
            CHECK (pieces.size() == 2 && pieces.count (f.clip) == 1 && f.d.childrenOf (f.playlist).size() == 2);
            for (auto& id : pieces)
            {
                auto& c = *f.d.find (id);
                const auto span = edits::spanOf (f.d, c);
                CHECK (isNear (span.start - 2, c.num ("offset"), 1.0e-4) && c.num ("fadeIn") > 0 && c.num ("fadeOut") > 0);        // the same place in the song
            }
            // and back to how it was
            const auto back = f.d.changesTo (before);
            CHECK (! back.empty());
            f.d.apply (tx (back));
            CHECK (f.d == before && f.d.changesTo (before).empty());
        }
        s.shortest = 20;
        CHECK (silence::loudParts (peaks, 0, 0.01, s).size() <= 1);
        CHECK (silence::loudParts (std::vector<float> (100, 0.0f), 0, 0.01, {}).empty());
    }

    // ---- recording: over the old clip, or the covered part of the old one goes to a playlist
    {
        Fixture f;
        const auto file = String::repeatedString ("b", 64) + ".wav";
        std::vector<Take> takes { { 0, 4, 2 } };
        const auto clips = [&] (const Document& d, const String& lane) { return d.childrenOfType (lane, "audio"); };
        auto merged = f.d;
        merged.apply (tx (edits::mergeTakes (merged, f.track, file, 2, takes)));
        const auto lanes = merged.playlistsOf (f.track);
        CHECK (lanes.size() == 2 && merged.activePlaylist (f.track)->id == f.playlist);
        CHECK (clips (merged, f.playlist).size() == 3);             // before, the new one, after
        for (auto* lane : lanes)
            if (lane->id != f.playlist)
            {
                const auto covered = clips (merged, lane->id);
                CHECK (covered.size() == 1);
                if (covered.size() == 1)
                {
                    const auto span = edits::spanOf (merged, *covered[0]);
                    CHECK (isNear (span.start, 4, 1.0e-4) && isNear (span.end, 6, 1.0e-4) && covered[0]->str ("file") != file);
                }
            }
    }

    // ---- a crossfade goes, the clips stay
    {
        Fixture f;
        auto& d = f.d;
        d.apply (tx ({ Change::set (f.clip, { { "start", 0 }, { "length", 4 } }),
                       Change::add ("next", "audio", { { "parent", f.playlist }, { "file", d.find (f.clip)->str ("file") }, { "start", 7 }, { "length", 4 }, { "offset", 2 }, { "source", 10 } }) }));
        d.apply (tx (edits::withCrossfades (d, { Change::set ("next", { { "gain", 0 } }) }, "next")));
        const auto cross = edits::crossOf (d, f.clip, "next");
        CHECK (cross && isNear (cross->start, 3.5) && isNear (cross->end, 4) && edits::crossAt (d, f.playlist, 3.75));

        // it can be moved: it stays as long, and what sounds stays at its time
        const auto moved = [&] (double by)
        {
            auto after = d;
            const auto changes = edits::moveCross (d, f.clip, "next", by);
            std::set<String> once;
            for (auto& c : changes)
                CHECK (once.insert (c.id).second);
            after.apply (tx (changes));
            return after;
        };
        const auto soundAt = [] (const Document& doc, const String& id) { auto& c = *doc.find (id); return edits::spanOf (doc, c).start - c.num ("offset"); };
        for (double by : { -1.0, -0.2, 0.3, 1.0, -50.0, 50.0 })
        {
            const auto after = moved (by);
            const auto now = edits::crossOf (after, f.clip, "next");
            CHECK (now && isNear (now->end - now->start, 0.5, 1.0e-4));
            CHECK (isNear (soundAt (after, f.clip), soundAt (d, f.clip), 1.0e-4) && isNear (soundAt (after, "next"), soundAt (d, "next"), 1.0e-4));
            CHECK (isNear (edits::spanOf (after, *after.find ("next")).end, edits::spanOf (d, *d.find ("next")).end, 1.0e-4) && after.find (f.clip)->num ("start") == 0);
            CHECK (isNear (after.find (f.clip)->num ("fadeOut"), 0.5, 1.0e-3) && isNear (after.find ("next")->num ("fadeIn"), 0.5, 1.0e-3));
            CHECK (after.find ("next")->num ("offset") >= -1.0e-6 && warp::endOf (*after.find (f.clip)) >= after.find (f.clip)->num ("offset") + after.find (f.clip)->num ("length") - 1.0e-6);
            if (now && std::abs (by) <= 0.3)
                CHECK (isNear (now->start, 3.5 + by, 1.0e-4));
        }
        CHECK (edits::moveCross (d, f.clip, "next", 0).empty() && edits::moveCross (d, "next", f.clip, 1).empty());
        const auto gone = edits::removeCross (d, f.clip, "next");
        std::set<String> ids;
        for (auto& c : gone)
            CHECK (ids.insert (c.id).second);
        d.apply (tx (gone));
        CHECK (! edits::crossOf (d, f.clip, "next") && isNear (edits::spanOf (d, *d.find (f.clip)).end, 3.75) && isNear (edits::spanOf (d, *d.find ("next")).start, 3.75));
        CHECK (d.find (f.clip)->num ("fadeOut") == 0 && d.find ("next")->num ("fadeIn") == 0);
    }

    // ---- undo goes on after the project was closed
    {
        Fixture f;
        History h;
        const auto start = f.d.fingerprint();
        for (auto& c : std::vector<Changes> { { Change::set (f.clip, { { "gain", -1.0 / 3 } }) }, edits::split (f.d, f.clip, 8), { Change::del (f.track) } })
        {
            const auto t = tx (c);
            h.record (f.d, t);
            f.d.apply (t);
        }
        auto again = History::fromVar (juce::JSON::parse (juce::JSON::toString (h.toVar(), true)));
        Document d;
        CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (f.d.toVar(), true)), d));
        for (int i = 0; i < 3; ++i)
            d.apply (tx (again.undo (d, "A")));
        CHECK (d.fingerprint() == start && ! again.canUndo() && again.canRedo());
        auto third = History::fromVar (juce::JSON::parse (juce::JSON::toString (again.toVar(), true)));
        for (int i = 0; i < 3; ++i)
            d.apply (tx (third.redo (d, "A")));
        CHECK (d.fingerprint() == f.d.fingerprint());
        CHECK (! History::fromVar (juce::JSON::parse ("{\"done\":[{\"inverse\":[{\"k\":\"?\"}],\"uids\":[\"x\"]}, 5]}")).canUndo());
    }
}

//==============================================================================
/** Sound cards that can be pulled out. */
struct Plug
{
    juce::StringArray ins { "Mic", "Built-in mic" }, outs { "Headphones", "Speakers" };
    juce::StringArray opened;
    bool busy = false;
};

struct PlugDevice : juce::AudioIODevice
{
    PlugDevice (Plug& p, const String& o, const String& i) : AudioIODevice (o.isNotEmpty() ? o : i, "Plugs"), plug (p), out (o), in (i) {}
    juce::StringArray getOutputChannelNames() override      { return out.isNotEmpty() ? juce::StringArray { "1", "2" } : juce::StringArray(); }
    juce::StringArray getInputChannelNames() override       { return in.isNotEmpty() ? juce::StringArray { "1" } : juce::StringArray(); }
    juce::Array<double> getAvailableSampleRates() override  { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override     { return { 480 }; }
    int getDefaultBufferSize() override                     { return 480; }
    String open (const juce::BigInteger& i, const juce::BigInteger& o, double, int) override
    {
        if (plug.busy)
            return "Busy";
        activeIn = i;
        activeOut = o;
        isIt = true;
        plug.opened.add (out + "/" + in);
        return {};
    }
    void close() override                                   { stop(); isIt = false; }
    bool isOpen() override                                  { return isIt; }
    void start (juce::AudioIODeviceCallback* c) override    { callback = c; if (c != nullptr) c->audioDeviceAboutToStart (this); }
    void stop() override                                    { if (auto* c = std::exchange (callback, nullptr)) c->audioDeviceStopped(); }
    bool isPlaying() override                               { return callback != nullptr; }
    String getLastError() override                          { return {}; }
    int getCurrentBufferSizeSamples() override              { return 480; }
    double getCurrentSampleRate() override                  { return 48000; }
    int getCurrentBitDepth() override                       { return 24; }
    juce::BigInteger getActiveOutputChannels() const override   { return activeOut; }
    juce::BigInteger getActiveInputChannels() const override    { return activeIn; }
    int getOutputLatencyInSamples() override                { return 0; }
    int getInputLatencyInSamples() override                 { return 0; }

    Plug& plug;
    const String out, in;
    juce::BigInteger activeIn, activeOut;
    juce::AudioIODeviceCallback* callback = nullptr;
    bool isIt = false;
};

struct Plugs : juce::AudioIODeviceType
{
    explicit Plugs (Plug& p) : AudioIODeviceType ("Plugs"), plug (p) {}
    void scanForDevices() override                                          {}
    juce::StringArray getDeviceNames (bool input) const override            { return input ? plug.ins : plug.outs; }
    int getDefaultDeviceIndex (bool) const override                         { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool input) const override
    {
        auto* x = dynamic_cast<PlugDevice*> (d);
        return x != nullptr ? getDeviceNames (input).indexOf (input ? x->in : x->out) : -1;
    }
    bool hasSeparateInputsAndOutputs() const override                       { return true; }
    juce::AudioIODevice* createDevice (const String& o, const String& i) override   { return new PlugDevice (plug, o, i); }
    void changed()                                                          { callDeviceChangeListeners(); }
    Plug& plug;
};

static void testDevices()
{
    Plug plug;
    juce::AudioDeviceManager m;
    auto* type = new Plugs (plug);
    m.addAudioDeviceType (std::unique_ptr<juce::AudioIODeviceType> (type));
    SteadyDevice steady (m, 1, 2);
    const auto now = [&] { const auto s = m.getAudioDeviceSetup(); return m.getCurrentAudioDevice() != nullptr ? s.outputDeviceName + "/" + s.inputDeviceName : String ("-"); };

    // somebody who chose the speakers and the built-in microphone
    CHECK (steady.open (nullptr).isEmpty() && now() == "Headphones/Mic" && steady.isRight() && steady.chosen() == nullptr);
    auto setup = m.getAudioDeviceSetup();
    setup.outputDeviceName = "Speakers";
    setup.inputDeviceName = "Built-in mic";
    CHECK (m.setAudioDeviceSetup (setup, true).isEmpty());
    steady.check (false);
    CHECK (steady.isRight() && steady.chosen() != nullptr && steady.chosen()->getStringAttribute ("audioOutputDeviceName") == "Speakers");

    // the loudspeakers go: JUCE takes the headphones, and that is put right at once. The microphone goes on
    plug.outs = { "Headphones" };
    steady.doubt();
    type->changed();
    steady.check (false);
    CHECK (now() == "/Built-in mic" && steady.isRight() && steady.missing() == juce::StringArray ({ "Speakers" }));
    CHECK (steady.chosen()->getStringAttribute ("audioOutputDeviceName") == "Speakers");
    steady.check (true);
    CHECK (now() == "/Built-in mic");

    // both are gone, then one after the other comes back
    plug.ins = { "Mic" };
    type->changed();
    steady.check (false);
    CHECK (now() == "-" && ! steady.isRight() && steady.missing().size() == 2);
    plug.outs = { "Headphones", "Speakers" };
    type->changed();
    steady.check (true);
    CHECK (now() == "Speakers/" && steady.isRight() && steady.missing().size() == 1);
    plug.ins = { "Mic", "Built-in mic" };
    steady.check (true);
    CHECK (now() == "Speakers/Built-in mic" && steady.isRight() && steady.missing().isEmpty());

    // choosing other loudspeakers while the microphone is away does not give up the microphone
    plug.ins = { "Mic" };
    type->changed();
    steady.check (false);
    setup = m.getAudioDeviceSetup();
    setup.outputDeviceName = "Headphones";
    m.setAudioDeviceSetup (setup, true);
    steady.check (false);
    CHECK (now() == "Headphones/" && steady.missing() == juce::StringArray ({ "Built-in mic" }));
    plug.ins = { "Mic", "Built-in mic" };
    steady.check (true);
    CHECK (now() == "Headphones/Built-in mic" && steady.missing().isEmpty());

    // opened with saved settings while the device is away: it waits, too
    const auto saved = steady.chosen();
    steady.close();
    plug.outs = { "Speakers" };
    type->changed();
    steady.open (saved.get());
    CHECK (now() == "/Built-in mic" && steady.missing() == juce::StringArray ({ "Headphones" }) && steady.chosen()->getStringAttribute ("audioOutputDeviceName") == "Headphones");
    plug.outs = { "Speakers", "Headphones" };
    plug.busy = true;
    steady.check (true);
    CHECK (! steady.isRight() && steady.missing().size() == 2);         // it is there, but somebody else has it
    plug.busy = false;
    steady.check (true);
    CHECK (now() == "Headphones/Built-in mic" && steady.isRight());
    steady.close();
    CHECK (! plug.opened.contains ("Headphones/Mic", false) || plug.opened.indexOf ("Headphones/Mic") == 0);
}

static void testWaves()
{
    TempFolder t;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto source = t.f.getChildFile ("a.wav");
    const int length = 1000003;
    juce::AudioBuffer<float> sound (2, length);
    juce::Random random (4);
    for (int i = 0; i < length; ++i)
    {
        sound.setSample (0, i, (float) (0.5 * std::sin (i * 0.01) * (i < 500000 ? 1 : 0.1)));
        sound.setSample (1, i, random.nextFloat() * 0.2f);      // only above the middle
    }
    sound.setSample (0, 700001, -0.9f);
    {
        std::unique_ptr<juce::OutputStream> out (source.createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (out.get(), 48000, 2, 24, {}, 0));
        out.release();
        w->writeFromAudioSampleBuffer (sound, 0, length);
    }
    const auto check = [&] (const Wave& w)
    {
        CHECK (w.isReady() && w.getNumChannels() == 2 && w.getSampleRate() == 48000);
        bool holds = true, tight = true, loud = true;
        for (int n = 0; n < 400; ++n)
        {
            const auto wide = std::pow (10.0, 2 + random.nextDouble() * 3.9);
            const auto from = random.nextDouble() * (length - wide), to = from + wide;
            for (int c = 0; c < 2; ++c)
            {
                const auto span = w.look (c, from, to);
                const auto exact = sound.findMinMax (c, (int) from, (int) wide);
                // blocks reach over both ends, by no more than half of what was asked for or two of the smallest
                const auto more = std::max (256.0, wide);
                const auto begin = std::max (0, (int) (from - more)), end = std::min (length, (int) (to + more));
                const auto around = sound.findMinMax (c, begin, end - begin);
                holds = holds && span.low <= exact.getStart() + 0.0001 && span.high >= exact.getEnd() - 0.0001;
                tight = tight && span.low >= around.getStart() - 0.0001 && span.high <= around.getEnd() + 0.0001;
                loud = loud && span.rms > 0 && span.rms <= std::max (-span.low, span.high) + 0.0001f;
            }
        }
        CHECK (holds);
        CHECK (tight);
        CHECK (loud);
        CHECK (isNear (w.look (0, 0, 400000).rms, 0.5 / std::sqrt (2.0), 0.005));
        CHECK (isNear (w.look (0, 600000, 1000003).low, -0.9, 0.001));
        CHECK (w.look (0, length + 10, length + 500).high == 0 && w.look (0, -500, -10).high == 0 && w.look (2, 0, 100).high == 0);
        CHECK (w.look (1, length - 3, length + 1000).high > 0);
    };
    const auto wait = [] (WaveMaps& m)
    {
        while (m.isBusy())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    };
    const auto folder = t.f.getChildFile ("Waves");
    {
        WaveMaps m (formats);
        m.setFolder (folder);
        auto* w = m.get ("a", source);
        wait (m);
        check (*w);
        CHECK (m.get ("a", source) == w && m.get ("b", t.f.getChildFile ("none.wav")) == nullptr && ! m.has ("b"));
        CHECK (folder.getNumberOfChildFiles (File::findFiles) == 1);
    }
    const auto kept = folder.findChildFiles (File::findFiles, false)[0];
    {
        // from the folder: the sound itself is not read again
        WaveMaps m (formats);
        m.setFolder (folder);
        const auto other = t.f.getChildFile ("other.wav");
        other.replaceWithText ("no sound");
        auto* w = m.get ("a", other);
        wait (m);
        check (*w);
    }
    {
        // a file that was cut off is made anew
        juce::MemoryBlock data;
        kept.loadFileAsData (data);
        kept.replaceWithData (data.getData(), data.getSize() / 2);
        WaveMaps m (formats);
        m.setFolder (folder);
        auto* w = m.get ("a", source);
        wait (m);
        check (*w);
        CHECK (kept.getSize() == (juce::int64) data.getSize());
    }
}

/** What MIDI devices may do, the clock that goes out, the computer keyboard, notes while they are recorded, and files that are written. */
static void testMidiSetup()
{
    using Midi = juce::MidiMessage;
    // ---- what gets through
    {
        const auto all = (int) MidiRules::everything;
        CHECK (MidiRules::lets (all, Midi::noteOn (1, 60, 0.5f)) && ! MidiRules::lets (all & ~MidiRules::notes, Midi::noteOn (1, 60, 0.5f)) && ! MidiRules::lets (all & ~MidiRules::notes, Midi::noteOff (1, 60)));
        CHECK (! MidiRules::lets (all & ~MidiRules::controls, Midi::controllerEvent (1, 64, 1)) && MidiRules::lets (0, Midi::allNotesOff (1)));
        CHECK (! MidiRules::lets (all & ~MidiRules::aftertouch, Midi::aftertouchChange (1, 60, 5)) && ! MidiRules::lets (all & ~MidiRules::aftertouch, Midi::channelPressureChange (1, 5)));
        CHECK (! MidiRules::lets (all & ~MidiRules::bend, Midi::pitchWheel (1, 5)) && ! MidiRules::lets (all & ~MidiRules::programs, Midi::programChange (1, 5)) && MidiRules::lets (0, Midi::midiClock()));
        const juce::uint8 ex[] { 1, 2 };
        CHECK (! MidiRules::lets (all, Midi::createSysExMessage (ex, 2)));
        MidiRules r { true, false, -12.5, MidiRules::notes };
        CHECK (MidiRules::fromVar (juce::JSON::parse (juce::JSON::toString (r.toVar()))) == r && MidiRules::fromVar ({}).isUsual());
    }
    // ---- what a device gets, and what is let go when a tick goes
    {
        MidiOuts outs;
        std::mutex guard;
        std::vector<Midi> sent;
        outs.onSend = [&] (auto&, auto& m, double) { const std::scoped_lock l (guard); sent.push_back (m); };
        const auto count = [&] { const std::scoped_lock l (guard); return sent.size(); };
        const auto settle = [&] { juce::Thread::sleep (60); };
        const int d = outs.open ("synth");
        outs.push (d, Midi::noteOn (1, 60, 0.5f), 0);
        outs.push (d, Midi::controllerEvent (1, 64, 127), 0);
        settle();
        CHECK (count() == 2);
        outs.setPasses ({ { "synth", MidiRules::everything & ~MidiRules::notes } });
        CHECK (count() == 3 && sent.back().isNoteOff() && sent.back().getNoteNumber() == 60);
        outs.push (d, Midi::noteOn (1, 62, 0.5f), 0);
        outs.push (d, Midi::pitchWheel (1, 100), 0);
        settle();
        CHECK (count() == 4 && sent.back().isPitchWheel());
        outs.silence();
        settle();
        CHECK (count() == 6);           // pedal and wheel
        outs.push (d, Midi::midiStop(), monotonicMs() + 40);
        outs.silence();
        juce::Thread::sleep (150);
        CHECK (count() == 7 && sent.back().isMidiStop());
        outs.push (d, Midi::midiClock(), monotonicMs() + 60);
        outs.silence();
        juce::Thread::sleep (150);
        CHECK (count() == 8 && sent.back().isMidiClock());      // the machine keeps its tempo
    }
    // ---- the clock
    {
        TempoMap tempo;                 // 120
        ClockOut c;
        std::vector<std::pair<Midi, double>> sent;
        const auto play = [&] (double from, double to, double offset, double due)
        {
            for (double t = from; t < to - 1.0e-9; t += 0.01)
                c.block (tempo, t, juce::jmin (0.01, to - t), true, due + (t - from) * 1000, offset, [&] (auto& m, double when) { sent.push_back ({ m, when }); });
        };
        play (0, 1, 0, 5000);
        CHECK (sent.size() == 49 && sent[0].first.isMidiStart() && isNear (sent[0].second, 4998) && sent[1].first.isMidiClock() && isNear (sent[1].second, 5000) && isNear (sent[25].second, 5500, 0.01));
        const auto stand = [&] (double seconds, double due)
        {
            for (double t = 0; t < seconds - 1.0e-9; t += 0.01)
                c.block (tempo, 1, 0.01, false, due + t * 1000, 0, [&] (auto& m, double when) { sent.push_back ({ m, when }); });
        };
        const auto ticks = [&] { std::vector<double> t; for (auto& [m, when] : sent) if (m.isMidiClock()) t.push_back (when); return t; };
        const auto isEven = [&] (double least, double most) { const auto t = ticks(); for (size_t n = 1; n < t.size(); ++n) if (t[n] - t[n - 1] < least || t[n] - t[n - 1] > most) return false; return t.size() > 3; };
        const auto step = 2500.0 / 120;
        stand (1, 6000);
        CHECK (sent.size() == 98 && sent[49].first.isMidiStop() && isEven (step - 0.01, step + 0.01));       // it goes on while the song stands
        // from the middle of a bar: the next bar line, told in time, and the ticks go on until then
        sent.clear();
        play (1.05, 2.5, 0, 7000);          // beat 2.1: bar 2 lies at 2 s
        {
            const auto go = std::find_if (sent.begin(), sent.end(), [] (auto& m) { return m.first.isMidiContinue(); });
            CHECK (sent[0].first.isSongPositionPointer() && sent[0].first.getSongPositionPointerMidiBeat() == 16 && isNear (sent[0].second, 7000, 0.01));
            CHECK (go != sent.end() && go[-1].first.isSongPositionPointer() && go[-1].first.getSongPositionPointerMidiBeat() == 16 && go[1].first.isMidiClock() && isNear (go[1].second, 7950, 0.01) && go[0].second < go[1].second);
            CHECK (isEven (step - 0.01, step + 0.01));
        }
        // a small step, as when TORCH itself follows somebody: nothing but even ticks
        sent.clear();
        play (2.5, 3, 0, 8450);
        play (3.02, 3.5, 0, 8950);          // 20 ms further
        play (3.47, 4, 0, 9430);            // 30 ms back
        CHECK (ticks().size() == sent.size() && isEven (step / 2 - 0.01, step * 2.5));
        // a jump, as at the end of a loop
        sent.clear();
        play (2, 2.1, 20, 10000);
        CHECK (sent[0].first.isMidiStop() && sent[1].first.isSongPositionPointer() && sent[1].first.getSongPositionPointerMidiBeat() == 16 && sent[2].first.isMidiContinue() && isNear (sent[3].second, 10020, 0.01));
        // only one of the two
        c.stop (0, [] (auto&, double) {});
        c.sendsStart = false;
        sent.clear();
        play (0, 0.5, 0, 20000);
        CHECK (sent.size() == 24 && ticks().size() == 24);
        c.sendsStart = true;
        c.sendsClock = false;
        play (0, 0.5, 0, 30000);
        CHECK (sent.size() == 26 && sent[24].first.isMidiStop() && sent[25].first.isMidiStart());
        c.sendsClock = true;
        // Wherever it begins, a machine that knows no places, and one that does, play the same bar as TORCH. Every offset, and some ms late
        double at = 40000;
        for (const double offset : { 0.0, 15.0, -5.8, -100.0 })
            for (const double room : { 0.0, 30.0, 1000.0 })
                for (const double from : { 0.0, 0.00005, 0.001, 0.02, 0.05, 2.0, 2.00005, 2.001, 2.02, 6.03, 0.3, 1.99, 3.0 })
                {
                    c.stop (0, [] (auto&, double) {});
                    c.room = room;
                    sent.clear();
                    play (from, from + 2.5, offset, at += 10000);
                    int place = -1, started = 0;
                    size_t first = 0;
                    for (size_t i = 0; i < sent.size(); ++i)
                    {
                        if (sent[i].first.isSongPositionPointer())  place = sent[i].first.getSongPositionPointerMidiBeat();
                        if (sent[i].first.isMidiStart() || sent[i].first.isMidiContinue())
                        {
                            ++started;
                            first = i + 1;
                            if (sent[i].first.isMidiStart())    place = 0;
                        }
                    }
                    const double bar = from < 0.06 ? 0 : from < 2.06 ? 2 : from < 4 ? 4 : 6;
                    const auto ideal = at + offset + (bar - from) * 1000;
                    CHECK (started == 1 && place == juce::roundToInt (bar * 8) && first < sent.size() && sent[first].first.isMidiClock());
                    CHECK (sent[first].second >= at - room - 0.01 && isNear (sent[first].second, juce::jmax (ideal, at - room), 2.6));
                    CHECK (sent[first - 1].first.isMidiStart() == (bar < 0.001));
                    // all in order, none lost or added; those that were late have caught up
                    for (size_t i = 1; i < sent.size(); ++i)
                        CHECK (sent[i].second >= sent[i - 1].second - 0.001);
                    const auto later = first + 23;
                    CHECK (later < sent.size() && (offset < -50 && room < 50 ? sent[later].second < ideal + 600 + 100 : isNear (sent[later].second, ideal + 23 * step, 0.1)));
                }
        c.room = 0;
        // a loop: its end is not overstepped by what is told ahead, and each time round it begins again with its first bar
        c.stop (0, [] (auto&, double) {});
        c.room = 1000;
        c.until = 4;
        sent.clear();
        at += 10000;
        for (int round = 0; round < 3; ++round)
            play (round == 0 ? 2 : 2.004, 4, -30, at + round * 2000 + (round == 0 ? 0 : 4));
        CHECK (ticks().size() == 3 * 96 && isEven (step / 2 - 0.01, step * 1.5));
        CHECK (std::count_if (sent.begin(), sent.end(), [] (auto& m) { return m.first.isMidiContinue(); }) == 3);
        CHECK (std::all_of (sent.begin(), sent.end(), [] (auto& m) { return ! m.first.isSongPositionPointer() || m.first.getSongPositionPointerMidiBeat() == 16; }));
        c.until = 1.0e12;
        c.room = 0;
        // three quarters
        c.stop (0, [] (auto&, double) {});
        c.bar = 3;
        sent.clear();
        play (1, 2, 0, at += 10000);
        CHECK (sent[0].first.getSongPositionPointerMidiBeat() == 12 && std::any_of (sent.begin(), sent.end(), [&] (auto& m) { return m.first.isMidiContinue() && isNear (m.second, at + 498, 0.01); }));
        c.bar = 4;
        // the ticks of 0.34 meant both
        auto old = MidiRules::fromVar (juce::JSON::parse (R"({"passes":31,"offset":2,"sync":true})"));
        CHECK (old.sync && old.start);
        old.start = false;
        CHECK (! MidiRules::fromVar (old.toVar()).start && MidiRules::fromVar (old.toVar()).sync);
    }
    // ---- the computer keyboard
    {
        std::vector<Midi> got;
        KeyPiano p ([&] (auto& m) { got.push_back (m); }, [] (auto&) {});
        std::array<bool, KeyPiano::numKeys> keys {};
        const auto press = [&] (size_t i, bool on, bool allowed = true) { keys[i] = on; p.look (keys, allowed); };
        press (0, true);
        CHECK (got.size() == 1 && got[0].isNoteOn() && got[0].getNoteNumber() == 60 && got[0].getVelocity() == 100);
        press (KeyPiano::numNotes + 1, true);       // X: up, while the key is held
        press (KeyPiano::numNotes + 1, false);
        press (KeyPiano::numNotes + 2, true);       // C: softer
        press (0, false);
        CHECK (got.size() == 2 && got[1].isNoteOff() && got[1].getNoteNumber() == 60 && p.getOctave() == 5 && p.getVelocity() == 80);
        press (12, true);
        CHECK (got.size() == 3 && got[2].getNoteNumber() == 84 && got[2].getVelocity() == 80);
        press (12, false, false);                   // the window went away meanwhile: it ends all the same
        press (3, true, false);
        CHECK (got.size() == 4 && got[3].isNoteOff());
        for (int i = 0; i < 20; ++i) { press (KeyPiano::numNotes + 1, true); press (KeyPiano::numNotes + 1, false); }
        press (12, true);
        CHECK (p.getOctave() == 9 && got.size() == 4 && ! p.takes (juce::KeyPress ('a')));      // too high, and it is not on
    }
    // ---- it is recorded like any other, and seen while it is
    {
        constexpr double rate = 48000;
        constexpr int block = 256;
        TempFolder folder;
        Document d;
        String keys, other;
        d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
        d.apply (tx (edits::addTrack (d, "midi", "Other", &other)));
        EngineBridge e ([] (const String&) { return File(); }, false);
        std::vector<EngineBridge::Recording> got;
        std::vector<String> played;
        e.onRecorded = [&] (auto r) { got.insert (got.end(), r.begin(), r.end()); };
        e.onPlayed = [&] (auto& all) { for (auto& [t, m] : all) played.push_back (t); };
        e.setRecordingFolder (folder.f);
        juce::AudioBuffer<float> io (2, block);
        juce::MidiBuffer midi;
        const auto run = [&] (double seconds)
        {
            const auto start = monotonicMs();
            for (int i = 0; i < (int) (seconds * rate / block); ++i)
            {
                io.clear();
                e.process (io, midi, rate);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
                while (monotonicMs() - start < i * block / rate * 1000)
                    juce::Thread::sleep (1);
            }
        };
        run (0.1);
        e.sync (d);
        String all;
        for (auto& i : e.getInputs())
            if (i.name == "ALL MIDI")
                all = i.id;
        std::map<String, EngineBridge::TrackInput> in;
        in[keys] = { EngineBridge::computerKeys, 0, true, false, false };
        in[other] = { all, 0, true, false, false };
        e.setInputs (in);
        run (0.2);
        CHECK (e.record (0));
        run (0.3);
        e.playKeys (Midi::noteOn (1, 64, (juce::uint8) 90));
        run (0.2);
        auto live = e.getLiveNotes (keys);
        CHECK (live.size() == 1 && live[0].pitch == 64 && live[0].held && live[0].length > 0.2 && live[0].length < 0.8 && e.getLiveNotes (other).empty());
        const auto was = live.empty() ? 0.0 : live[0].length;
        run (0.2);
        live = e.getLiveNotes (keys);
        CHECK (live.size() == 1 && live[0].length > was + 0.2);
        e.playKeys (Midi::noteOff (1, 64));
        run (0.2);
        live = e.getLiveNotes (keys);
        CHECK (live.size() == 1 && ! live[0].held);
        e.stop();
        run (0.2);
        CHECK (got.size() == 1 && got[0].track == keys && got[0].notes.size() == 1 && ! live.empty() && isNear (got[0].notes[0].start, live[0].start, 0.05) && isNear (got[0].notes[0].length, live[0].length, 0.05));
        CHECK (played.size() == 2 && played[0] == keys && e.getLiveNotes (keys).empty());
    }
    // ---- where a note is written that is played to what is heard, and how soon a synthesizer outside gets it
    for (const int latency : { 0, 2048 })
    {
        constexpr double rate = 48000;
        constexpr int block = 512;
        TempFolder folder;
        Document d;
        String keys;
        d.apply (tx (edits::addTrack (d, "midi", "Keys", &keys)));
        String song;
        d.apply (tx (edits::addTrack (d, "midi", "Song", &song)));
        d.apply (tx ({ Change::add ("c", "midi", { { "parent", song }, { "start", 0 }, { "length", 16 } }), Change::add ("n", "note", { { "parent", "c" }, { "start", 2 }, { "length", 1 }, { "pitch", 100 }, { "velocity", 90 } }) }));
        EngineBridge e ([] (const String&) { return File(); }, false);
        std::vector<EngineBridge::Recording> got;
        e.onRecorded = [&] (auto r) { got.insert (got.end(), r.begin(), r.end()); };
        e.setRecordingFolder (folder.f);
        std::vector<double> sent, pressed;
        double second = 0;          // when the note of the song at one second is heard
        juce::CriticalSection lock;
        e.midiOuts().onSend = [&] (const String&, const Midi& m, double at) { if (m.isNoteOn()) { const juce::ScopedLock l (lock); if (m.getNoteNumber() == 100) second = at; else sent.push_back (at); } };
        juce::AudioBuffer<float> io (2, block);
        juce::MidiBuffer midi;
        const auto run = [&] (double seconds, bool press)
        {
            const auto start = monotonicMs();
            auto next = start + 200;
            for (int i = 0; i < (int) (seconds * rate / block); ++i)
            {
                while (monotonicMs() - start < i * block / rate * 1000)
                    juce::Thread::sleep (0);
                io.clear();
                e.process (io, midi, rate, latency);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
                if (press && monotonicMs() > next && pressed.size() < 20)
                {
                    juce::Thread::sleep ((int) pressed.size() % 8);
                    const auto now = monotonicMs();
                    pressed.push_back (now);
                    e.playKeys (Midi::noteOn (1, 40 + (int) pressed.size(), (juce::uint8) 90));
                    e.playKeys (Midi::noteOff (1, 40 + (int) pressed.size()));
                    next = now + 97;
                }
            }
        };
        run (0.1, false);
        e.setMidiTargets ({ { keys, { { "synth", 5 } } }, { song, { { "synth", 6 } } } });
        e.sync (d);
        e.setInputs ({ { keys, { EngineBridge::computerKeys, 0, true, true, false } } });
        run (0.3, false);
        CHECK (e.record (0));
        run (3, true);
        e.stop();
        run (0.3, false);
        const juce::ScopedLock l (lock);
        CHECK (got.size() == 1 && got[0].notes.size() == pressed.size() && pressed.size() == 20 && sent.size() == pressed.size() && second > 0);
        if (got.size() != 1 || got[0].notes.size() != pressed.size() || sent.size() != pressed.size())
            continue;
        double furthest = 0, longest = 0;
        for (size_t i = 0; i < pressed.size(); ++i)
        {
            const auto away = got[0].notes[i].start / 2 - (1 + (pressed[i] - second) / 1000);
            furthest = std::abs (away) > std::abs (furthest) ? away : furthest;
            longest = juce::jmax (longest, sent[i] - pressed[i]);
        }
        std::cout << "with a delay of " << latency << " samples: written " << furthest * 1000 << " ms from where it was heard, sent on within " << longest << " ms" << std::endl;
        CHECK (std::abs (furthest) < 0.004 && longest < 4);
    }
    // ---- a machine that TORCH leads: its first step is heard with the bar line, wherever and however late TORCH begins
    {
        constexpr int block = 512;
        constexpr double rate = 48000;
        Document d;
        String song;
        d.apply (tx (edits::addTrack (d, "midi", "Song", &song)));
        Changes notes { Change::add ("c", "midi", { { "parent", song }, { "start", 0 }, { "length", 16 } }) };
        for (int bar = 0; bar < 4; ++bar)
            notes.push_back (Change::add ("n" + String (bar), "note", { { "parent", "c" }, { "start", bar * 4 + 1 }, { "length", 0.5 }, { "pitch", 100 }, { "velocity", 90 } }));
        d.apply (tx (notes));
        EngineBridge e ([] (const String&) { return File(); }, false);
        struct Sent { Midi m; double at; bool machine; };
        std::vector<Sent> sent;
        std::mutex guard;
        e.midiOuts().onSend = [&] (const String& device, const Midi& m, double at) { const std::scoped_lock l (guard); sent.push_back ({ m, at, device == "machine" }); };
        juce::AudioBuffer<float> io (2, block);
        juce::MidiBuffer midi;
        const auto run = [&] (double seconds)
        {
            const auto start = monotonicMs();
            for (int i = 0; i < (int) (seconds * rate / block); ++i)
            {
                while (monotonicMs() - start < i * block / rate * 1000)
                    juce::Thread::sleep (0);
                io.clear();
                e.process (io, midi, rate, 512);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
            }
        };
        run (0.1);
        e.setMidiTargets ({ { song, { { "synth", 1 } } } });
        e.sync (d);
        for (const double offset : { 0.0, -280 / 48.0 })
        {
            MidiRules rules;
            rules.sync = rules.start = true;
            rules.offset = offset;
            e.setMidiRules ({}, { { "machine", rules } });
            run (0.3);
            for (const double from : { 0.0, 0.0001, 0.015, 0.08, 4.0, 4.0001, 4.08, 2.5 })
            {
                { const std::scoped_lock l (guard); sent.clear(); }
                e.play (from);
                run (from == 2.5 ? 1.7 : 1.0);
                e.stop();
                run (0.2);
                const std::scoped_lock l (guard);
                const auto go = std::find_if (sent.begin(), sent.end(), [] (auto& s) { return s.machine && (s.m.isMidiStart() || s.m.isMidiContinue()); });
                const auto place = std::find_if (sent.begin(), sent.end(), [] (auto& s) { return s.m.isSongPositionPointer(); });
                CHECK (go != sent.end() && go->m.isMidiStart() == (from < 1) && (place == sent.end()) == (from < 1));
                CHECK (place == sent.end() || place->m.getSongPositionPointerMidiBeat() == 16);
                double beat = 0, note = 0;      // a quarter after the bar line: there the machine's fifth step
                int ticks = 0;
                for (auto s = go; s != sent.end(); ++s)
                {
                    if (s->machine && s->m.isMidiClock() && ticks++ == 24)      beat = s->at;
                    if (! s->machine && s->m.isNoteOn() && note == 0)           note = s->at;
                }
                CHECK (beat > 0 && note > 0 && std::abs (beat - note - offset) < 2.5);
                if (std::abs (beat - note - offset) >= 2.5)
                    std::cout << "from " << from << ", offset " << offset << ": the machine is " << beat - note << " ms away" << std::endl;
            }
        }
    }
    // ---- a file that is written can be read again
    {
        TempFolder t;
        Document d;
        String one, two;
        d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 93 } }) }));
        d.apply (tx (edits::addTrack (d, "midi", "Bass", &one)));
        d.apply (tx (edits::addTrack (d, "midi", "Lead", &two)));
        d.apply (tx ({ Change::add ("a", "midi", { { "parent", one }, { "start", 4 }, { "length", 4 } }), Change::add ("b", "midi", { { "parent", two }, { "start", 8 }, { "length", 4 } }),
                       Change::add ("n1", "note", { { "parent", "a" }, { "start", 1 }, { "length", 2 }, { "pitch", 40 }, { "velocity", 77 } }),
                       Change::add ("n2", "note", { { "parent", "a" }, { "start", 5 }, { "length", 1 }, { "pitch", 41 }, { "velocity", 77 } }),       // past the end
                       Change::add ("n3", "note", { { "parent", "b" }, { "start", 0.5 }, { "length", 0.25 }, { "pitch", 72 }, { "velocity", 100 } }) }));
        const auto f = t.f.getChildFile ("x.mid");
        CHECK (writeMidiFile (d, { "a", "b" }, false, f));
        auto parts = readMidiFile (f, 120);
        CHECK (parts.size() == 2 && parts[0].notes.size() == 1 && parts[1].notes.size() == 1);
        if (parts.size() == 2 && ! parts[0].notes.empty() && ! parts[1].notes.empty())
            CHECK (parts[0].name == "Bass" && parts[0].notes[0].pitch == 40 && parts[0].notes[0].velocity == 77 && isNear (parts[0].notes[0].start, 1, 0.01) && isNear (parts[0].notes[0].length, 2, 0.01) && isNear (parts[1].notes[0].start, 4.5, 0.01));
        CHECK (writeMidiFile (d, { "b" }, true, f));
        parts = readMidiFile (f, 120);
        CHECK (parts.size() == 1 && ! parts[0].notes.empty() && isNear (parts[0].notes[0].start, 8.5, 0.01));
        CHECK (! writeMidiFile (d, {}, true, f) || readMidiFile (f, 120).empty());

        // the steps of a scale: C major is number 1
        d.apply (tx ({ Change::add ("e", "note", { { "parent", "a" }, { "start", 0 }, { "length", 1 }, { "pitch", 64 }, { "velocity", 77 } }) }));
        d.apply (tx (midi::stepInScale (d, { "e" }, 1, 0, 1)));
        CHECK (d.find ("e")->num ("pitch") == 65);
        for (int i = 0; i < 2; ++i)
            d.apply (tx (midi::stepInScale (d, { "e" }, -1, 0, 1)));
        CHECK (d.find ("e")->num ("pitch") == 62);
    }
    // ---- a rack is a MIDI track that says so
    {
        Document d;
        String rack;
        d.apply (tx (edits::addTrack (d, "pads", "Drums", &rack)));
        CHECK (d.find (rack)->str ("kind") == "midi" && d.find (rack)->flag ("rack") && routing::isRack (*d.find (rack)));
    }
}

/** What the tracks are connected to on one computer. */
static void testSetup()
{
    Setup s;
    s.inputs = { { "a", "card in 1" }, { "b", Setup::called ("UCX II Midi Port 1") } };
    s.outputs["a"] = "card out 3";
    s.channels["b"] = 4;
    s.midi["b"] = { "midi 7", 16 };
    s.routes["r"] = { "a", "b" };
    s.monitored = { "a" };
    s.solo = { "b", "gone" };
    s.names = { { "card in 1", "IN 1" }, { "card out 3", "OUT 3+4" }, { "midi 7", "Synth" }, { "never used", "x" } };
    auto back = Setup::fromVar (juce::JSON::parse (juce::JSON::toString (s.toVar())));
    CHECK (back.inputs == s.inputs && back.outputs == s.outputs && back.channels == s.channels && back.midi == s.midi && back.routes == s.routes && back.monitored == s.monitored && back.solo == s.solo);
    CHECK (back.nameOf ("midi 7") == "Synth" && back.nameOf ("never used").isEmpty() && back.nameOf (s.inputs["b"]) == "UCX II Midi Port 1");
    back.keepOnly ([] (const String& t) { return t != "gone"; });
    CHECK (back.solo == std::set<String> { "b" } && back.midi.size() == 1);
    // the same device with another number, and one that is not here
    struct Port { String id, name; };
    std::vector<Port> ports { { "x1", "Something" }, { "x2", "Synth" }, { "x3", "2- UCX II Midi Port 1" } };
    CHECK (back.find ("midi 7", ports) == 1 && back.find (s.inputs["b"], ports) == 2 && back.find ("card in 1", ports) < 0 && back.find ("x1", ports) == 0);
    CHECK (Setup::isSame ("UCX II (Port 1)", "UCX II Port 1") && ! Setup::isSame ("Port 1", "Port 2") && ! Setup::isSame ("", "") && ! Setup::isSame (String::fromUTF8 ("Вход 1"), String::fromUTF8 ("Выход 1")));
    CHECK (Setup::fromVar ({}) == Setup());
    // several devices at once, and none at all
    Setup p;
    p.inputs["a"] = Setup::noInput;
    p.parallelIn["b"] = { { "midi 7", 0 }, { "midi 8", 0b1001 } };
    p.parallelOut["b"] = { { "midi 9", 0b10 } };
    p.parallelIn["gone"] = { { "midi 7", 1 } };
    p.names = { { "midi 8", "Keys" } };
    auto again = Setup::fromVar (juce::JSON::parse (juce::JSON::toString (p.toVar())));
    CHECK (again == p);
    again.keepOnly ([] (const String& t) { return t != "gone"; });
    CHECK (again.parallelIn.size() == 1 && again.parallelOut.size() == 1 && again.inputs["a"] == "none");
}

/** What was in a copy before the session of somebody else took its place. */
static void testOwnVersion()
{
    TempFolder folder;
    const auto file = folder.f.getChildFile ("Song").getChildFile ("Song.torch");
    const auto kept = ownVersion::fileFor (file);
    const auto with = [&] (const char* name)
    {
        Document d;
        d.apply (tx (edits::addTrack (d, "midi", name)));
        CHECK (ProjectFolder::write (file, d, "number 1", message ("project", { { "version", protocolVersion } })));
        return d;
    };
    const auto name = [&] { StoredProject p; return StoredProject::read (kept, p).wasOk() && p.doc.tracks().size() == 1 ? p.doc.tracks()[0]->str ("name") : String(); };
    ownVersion::keep (file, true);
    CHECK (! kept.existsAsFile());              // there is nothing yet
    const auto mine = with ("Mine");
    ownVersion::keep (file, true);
    CHECK (name() == "Mine" && ProjectFolder::idOf (kept) == "number 1");
    with ("Of the session");
    ownVersion::keep (file, false);             // joined again: the copy of the session is no version of my own
    CHECK (name() == "Mine");
    with ("Mine again");
    ownVersion::keep (file, true);
    CHECK (name() == "Mine again");
    for (int i = 0; i < 3; ++i)
        ProjectFolder::backUp (file);
    CHECK (kept.existsAsFile());
    // out of it and into the project it comes from: the same names and numbers there, and all of it a second time
    StoredProject p;
    CHECK (StoredProject::read (kept, p).wasOk());
    auto here = p.doc;
    here.apply (tx (edits::takeOver (here, p.doc, { { { p.doc.tracks()[0]->id, {}, {} } }, false, false }, {})));
    CHECK (here.tracks().size() == 2);
}

/** One file from several people at once. */
static void testPieces()
{
    // ---- who gives which part, with made-up givers
    {
        constexpr juce::int64 size = (juce::int64) 60 << 20;
        std::vector<juce::uint8> source ((size_t) size), out;
        juce::Random random (4);
        random.fillBitsRandomly (source.data(), source.size());
        out.reserve (source.size());
        Pieces p (1000, size, [&] (const void* d, size_t n) { const auto* b = static_cast<const juce::uint8*> (d); out.insert (out.end(), b, b + n); return true; });
        struct Giver { double speed, known = 0; std::optional<Pieces::Job> job; double done = 0; juce::int64 gave = 0; bool stands = false; };
        std::vector<Giver> all { { 8.0e6 }, { 2.0e6 }, { 0.5e6 } };
        double now = 0;
        for (; ! p.isOver() && now < 60000; now += 10)
        {
            double sum = 0;
            for (auto& g : all) sum += g.known;
            for (auto& g : all)
            {
                if (now > 3000 && &g == &all[1])
                    g.stands = true;                    // this one goes away in the middle, without a word
                if (g.stands)
                    continue;
                if (! g.job && (g.job = p.take (g.known, sum, now)))
                    g.done = 0;
                if (! g.job)
                    continue;
                const auto n = juce::jmin ((juce::int64) (g.speed / 100), g.job->to - g.job->from);
                if (! p.arrived (g.job->id, source.data() + g.job->from, (size_t) n, now))
                {
                    g.job.reset();
                    continue;
                }
                g.job->from += n;
                g.gave += n;
                g.known = g.speed;
                if (g.job->from == g.job->to)
                    g.job.reset();
            }
        }
        std::cout << "    three givers: " << now / 1000 << " s, " << all[0].gave / 1000000 << " / " << all[1].gave / 1000000 << " / " << all[2].gave / 1000000 << " MB" << std::endl;
        CHECK (p.isDone() && out.size() == source.size() - 1000 && std::equal (out.begin(), out.end(), source.begin() + 1000) && p.has() == size);
        CHECK (all[0].gave > all[1].gave * 2 && all[1].gave > 3000000 && all[2].gave > 1000000 && now < 18000);
        // the disk is full
        Pieces bad (0, 1000, [] (const void*, size_t) { return false; });
        const auto job = bad.take (0, 0, 0);
        CHECK (job && ! bad.arrived (job->id, source.data(), 1000, 1) && bad.isOver() && ! bad.isDone());
    }

    // ---- over the network: two have it, and a third one comes
    Session s;
    const auto noise = [&] (const char* name, int megabytes, int seed)
    {
        juce::MemoryBlock b ((size_t) megabytes * 1024 * 1024 + 17);
        juce::Random (seed).fillBitsRandomly (b.getData(), b.getSize());
        const auto f = s.folder.f.getChildFile (name);
        f.replaceWithData (b.getData(), b.getSize());
        return f;
    };
    auto a = s.join ("Anna"), b = s.join ("Boris"), c = s.join ("Clara");
    std::vector<Client*> all { a.get(), b.get(), c.get() };
    CHECK (pumpUntil (all, [&] { return b->sharing() != nullptr && c->sharing() != nullptr; }));
    String track;
    a->perform (edits::addTrack (a->document(), "audio", "Vox", &track));
    const auto lane = a->document().activePlaylist (track)->id;
    const auto one = noise ("one.wav", 60, 1);
    const auto file = a->addAudioFile (one);
    a->perform ({ Change::add ("one", "audio", { { "parent", lane }, { "file", file }, { "length", 1 } }) });
    CHECK (pumpUntil (all, [&] { return b->files().isHere (file) && c->files().isHere (file); }, 40000));
    PeerShare::slowness = 12000000;             // or it would be over before anybody has seen it
    Server::slowness = 12000000;
    const juce::ScopeGuard fastAgain { [] { PeerShare::slowness = Server::slowness = 0; } };
    const auto beforeB = b->sharing()->getGiven(), beforeC = c->sharing()->getGiven();
    auto d = s.join ("Dan");
    all.push_back (d.get());
    size_t most = 0;
    CHECK (pumpUntil (all, [&]
    {
        for (auto& t : d->files().getTransfers())
            if (t.name == file && t.state == FileSync::Transfer::State::active)
                most = juce::jmax (most, t.from.size());
        return d->files().isHere (file);
    }, 40000));
    CHECK (d->files().fileFor (file).hasIdenticalContentTo (one));
    std::cout << "    from " << most << " at once: Boris " << (b->sharing()->getGiven() - beforeB) / 1000000 << " MB, Clara " << (c->sharing()->getGiven() - beforeC) / 1000000 << " MB of " << one.getSize() / 1000000 << std::endl;
    CHECK (most == 3 && b->sharing()->getGiven() - beforeB > 1000000 && c->sharing()->getGiven() - beforeC > 1000000);

    // ---- one of them leaves in the middle
    PeerShare::slowness = Server::slowness = 8000000;
    auto e = s.join ("Eva");
    all.push_back (e.get());
    CHECK (pumpUntil (all, [&] { for (auto& t : e->files().getTransfers()) if (t.name == file && t.at > 4000000) return true; return e->files().isHere (file); }, 20000));
    all.erase (all.begin() + 1);
    b.reset();
    CHECK (pumpUntil (all, [&] { return e->files().isHere (file); }, 40000) && e->files().fileFor (file).hasIdenticalContentTo (one));
}

/** One track controls the compressor on another. */
/** What other programs get: TouchDesigner through shared memory, and OSC. */
static void testShow()
{
    TempFolder t;
    t.f.createDirectory();
    const auto file = t.f.getChildFile ("tone.wav");
    {
        juce::AudioBuffer<float> b (1, 44100 * 4);
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, 0.5f * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (file), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    Document d;
    const String suffix = "-test-" + newId().substring (0, 8);
    ShowFeed feed (suffix);
    EngineBridge engine ([&] (const String&) { return file; }, false);
    d.apply (tx ({ Change::add ("a", "track", { { "name", "Lead Vox" }, { "kind", "audio" }, { "playlist", "pa" }, { "order", 1 }, { "volume", -6 } }),
                   Change::add ("pa", "playlist", { { "parent", "a" } }),
                   Change::add ("ca", "audio", { { "parent", "pa" }, { "file", String::repeatedString ("a", 64) + ".wav" }, { "start", 0 }, { "length", 4 }, { "source", 4 } }),
                   Change::add ("m", "track", { { "name", "Keys" }, { "kind", "midi" }, { "order", 2 } }),
                   Change::add ("cm", "midi", { { "parent", "m" }, { "start", 0 }, { "length", 8 } }),
                   Change::add ("n1", "note", { { "parent", "cm" }, { "pitch", 64 }, { "start", 0.5 }, { "length", 0.5 }, { "velocity", 100 } }) }));
    engine.sync (d);

    CHECK (d.find ("n1") != nullptr && d.find ("ca") != nullptr);
    std::vector<ShowFeed::Entry> tracks (3);
    tracks[0] = { "a", "Lead Vox", torchshare::audio, -6, 0.25, false, true, false, true, false };
    tracks[1] = { "m", "Keys", torchshare::midi, 0, 0, false, false, true, true, true };
    tracks[2] = { Document::masterId, "Master", torchshare::master, 0, 0, false, false, false, true, false };
    ShowFeed::Clock clock;
    clock.beat = 9;
    clock.bpm = 90;
    clock.numerator = 3;
    torchshare::Reader reader (suffix.toStdString());
    CHECK (! reader.isThere());
    feed.setShared (true);
    CHECK (feed.isShared() && ! feed.isTaken());
    feed.setNotesWanted (true);
    feed.update (tracks, true, &clock);
    {
        ShowFeed second (suffix);
        second.setShared (true);
        CHECK (second.isTaken() && ! second.isShared());           // only one can
    }
    juce::Thread::sleep (510);
    feed.update (tracks, true, &clock);
    CHECK (reader.isThere());
    const auto seen = reader.tracks();
    CHECK (seen.size() == 3 && String (seen[0].track.name) == "Lead Vox" && seen[0].track.solo == 1 && isNear (seen[0].track.volume, -6) && seen[1].track.hasNotes == 1 && seen[1].track.armed == 1
           && seen[2].track.kind == torchshare::master);
    torchshare::Clock c;
    CHECK (reader.clock (c) && isNear (c.beat, 9) && isNear (c.bar, 4) && isNear (c.barBeat, 9) && c.numerator == 3 && c.playing == 0);

    // it plays in real time, and somebody reads 60 times a second
    engine.setShow ({ "a", "m", Document::masterId }, { "m" }, &feed);
    engine.setLive (true);
    juce::AudioBuffer<float> block (2, 480);
    juce::MidiBuffer midi;
    engine.process (block, midi, 48000);
    engine.play (0);
    std::vector<float> got, master;
    bool wasHeld = false, wasFree = false;
    int early = 0;
    const auto began = torchshare::now();
    double readTo = began, onAt = 0;
    for (int i = 0; i < 150; ++i)
    {
        block.clear();
        engine.process (block, midi, 48000);
        feed.update (tracks, true, &clock);
        while (torchshare::now() < began + (i + 1) * 10)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        if (i % 2 == 1)
        {
            const int n = juce::roundToInt ((torchshare::now() - readTo) * 48);
            readTo += n / 48.0;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            CHECK (reader.isThere());
            reader.sound (seen[0].slot, l.data(), r.data(), n, 25);
            got.insert (got.end(), l.begin(), l.end());
            reader.sound (seen[2].slot, l.data(), r.data(), n, 25);
            master.insert (master.end(), l.begin(), l.end());
            reader.follow (25);
            const auto& k = reader.keys (seen[1].slot);
            if (k.held == 1 && k.velocity[64] == 100)
            {
                if (! wasHeld)
                    onAt = torchshare::now() - began;
                wasHeld = true;
            }
            else if (wasHeld && k.held == 0)
                wasFree = true;
            early += k.held < 0 ? 1 : 0;
        }
    }
    engine.stop();
    CHECK (wasHeld && wasFree && early == 0);
    std::cout << "    the note at 250 ms was seen at " << onAt << " ms" << std::endl;
    CHECK (onAt > 230 && onAt < 500);
    // one tone without gaps: neighbouring samples never jump
    float loud = 0, jump = 0;
    for (size_t i = got.size() / 3; i + 1 < got.size() * 9 / 10; ++i)
    {
        loud = juce::jmax (loud, std::abs (got[i]));
        jump = juce::jmax (jump, std::abs (got[i + 1] - got[i]));
    }
    std::cout << "    loudest " << loud << ", largest step " << jump << std::endl;
    CHECK (isNear (loud, 0.25, 0.02) && jump < 0.03);
    CHECK (*std::max_element (master.begin(), master.end()) > 0.2f);
    std::cout << "    keys " << feed.takePeak ("m") << std::endl;
    CHECK (isNear (engine.takeHardestNote ("m"), 100 / 127.0, 0.01) && engine.takeHardestNote ("m") == 0.0f && engine.takeHardestNote ("a") == 0.0f);
    CHECK (isNear (feed.takePeak ("a"), 0.25, 0.02) && feed.takePeak ("a") == 0.0f);
    const auto notes = feed.takeNotes (1.0e15);
    CHECK (std::count_if (notes.begin(), notes.end(), [] (auto& n) { return n.message.isNoteOn() && n.track == "m" && n.message.getNoteNumber() == 64; }) == 1);

    // off again: nothing is asked of the engine any more, and the reader notices
    engine.setShow ({}, {}, nullptr);
    engine.process (block, midi, 48000);
    feed.setShared (false);
    CHECK (! reader.isThere());

    // ---- over the network: a sound card that runs 0.2 % too fast, and somebody who reads 60 times a second
    {
        const String other = "-net-" + newId().substring (0, 8);
        const auto shown = torchshare::Mapping::open (true, other.toStdString());
        CHECK (shown != nullptr);
        auto& m = **shown;
        m.writer = 77;
        m.alive = torchshare::now();
        torchshare::Track tr {};
        tr.used = tr.hasSound = tr.hasNotes = 1;
        std::strcpy (tr.name, "Far");
        m.slot[3].track.write (tr);
        const int port = 21000 + juce::Random::getSystemRandom().nextInt (20000);
        ShowNet net (other, port);
        net.set (true, false);
        const auto link = torchnet::Link::readerFor ("127.0.0.1:" + std::to_string (port));
        CHECK (torchnet::Link::readerFor (link->address) == link);
        torchshare::Reader far1;
        far1.use (link->shown());
        std::atomic<bool> done { false };
        std::thread card ([&]
        {
            const auto start = torchshare::now();
            uint64_t at = 0;
            while (! done)
            {
                const auto due = start + (double) at / 48.096;
                while (torchshare::now() < due - 12)
                    std::this_thread::sleep_for (std::chrono::milliseconds (1));
                for (int i = 0; i < 512; ++i)
                    m.slot[3].ring[0][(at + (uint64_t) i) & (torchshare::ringSize - 1)] = m.slot[3].ring[1][(at + (uint64_t) i) & (torchshare::ringSize - 1)] = 0.5f * (float) std::sin ((double) (at + (uint64_t) i) * 0.0627);
                m.slot[3].written.store (at + 512, std::memory_order_release);
                m.slot[3].heard.write ({ at, due, 48000 });
                at += 512;
                const auto now = torchshare::now();
                m.alive = now;
                m.clock.write ({ now, now / 500, now / 1000, 120, 1, 0, 1, 0, 4, 4 });
                m.hasClock = 1;
            }
        });
        const auto began2 = torchshare::now();
        while (! far1.isThere() && torchshare::now() - began2 < 5000)
            juce::Thread::sleep (5);
        CHECK (far1.isThere() && link->state() == torchnet::Link::State::connected && net.getReaders() == 1);
        juce::Thread::sleep (400);
        const auto tracks2 = far1.tracks();
        CHECK (tracks2.size() == 1 && String (tracks2[0].track.name) == "Far" && tracks2[0].slot == 3);
        torchshare::Clock c2 {};
        CHECK (far1.clock (c2) && isNear (c2.beat, torchshare::now() / 500, 0.01));
        CHECK (far1.sampleRate() == 0);                 // nobody has asked for the sound
        link->setWanted (&net, { 3 });
        for (int i = 0; i < 200 && far1.sampleRate() == 0; ++i)
            juce::Thread::sleep (5);
        juce::Thread::sleep (100);
        auto& e = m.event[0];
        e.due = torchshare::now();
        e.slot = 3;
        e.bytes[0] = 0x90; e.bytes[1] = 60; e.bytes[2] = 90;
        e.number = 1;
        m.events = 1;
        std::vector<float> heard2;
        double read = torchshare::now(), most = 0;
        juce::Random r (5);
        for (int i = 0; i < 420; ++i)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (12 + r.nextInt (9)));
            const int n = juce::roundToInt ((torchshare::now() - read) * 48);
            read += n / 48.0;
            std::vector<float> l ((size_t) n), rr ((size_t) n);
            CHECK (far1.isThere());
            far1.sound (3, l.data(), rr.data(), n, 40);
            heard2.insert (heard2.end(), l.begin(), l.end());
            far1.follow (40);
        }
        done = true;
        card.join();
        CHECK (far1.keys (3).held == 1 && far1.keys (3).last == 60);
        int breaks = 0;
        for (size_t i = 1; i < heard2.size(); ++i)
        {
            const auto step = std::abs (heard2[i] - heard2[i - 1]);
            most = juce::jmax (most, (double) step);
            breaks += step > 0.04f ? 1 : 0;
        }
        std::cout << "    over the network: " << heard2.size() / 48 << " ms, largest step " << most << ", breaks " << breaks << std::endl;
        CHECK (breaks == 0 && most > 0.025);

        // a picture for the video chat
        const auto video = net.picture();
        juce::Image got2;
        CHECK (! video->grab (got2));
        torchnet::Link camera ("127.0.0.1:" + std::to_string (port), torchnet::camera);
        juce::Image im (juce::Image::RGB, 320, 180, true, juce::SoftwareImageType());
        im.clear (im.getBounds(), juce::Colours::orange);
        juce::MemoryOutputStream o;
        juce::JPEGImageFormat().writeImageToStream (im, o);
        bool came = false;
        for (int i = 0; i < 300 && ! came; ++i)
        {
            camera.show ({ (const uint8_t*) o.getData(), (const uint8_t*) o.getData() + o.getDataSize() });
            juce::Thread::sleep (10);
            came = video->grab (got2);
        }
        CHECK (came && got2.getWidth() == 320 && got2.getPixelAt (100, 90).getRed() > 220 && got2.getPixelAt (100, 90).getBlue() < 40);
        CHECK (net.getCameras() == 1);
        camera.show ({ 1, 2, 3 });                      // no picture at all
        juce::Thread::sleep (100);
        CHECK (! video->grab (got2));

        // TORCH goes and comes back
        net.set (false, false);
        CHECK (net.getReaders() == 0 && ! net.isOn());
        juce::Thread::sleep (300);
        CHECK (link->state() == torchnet::Link::State::waiting && ! far1.isThere());
        net.set (true, false);
        m.alive = 1.0e15;
        for (int i = 0; i < 600 && link->state() != torchnet::Link::State::connected; ++i)
            juce::Thread::sleep (5);
        CHECK (link->state() == torchnet::Link::State::connected);

        // rubbish at the door
        juce::StreamingSocket bad;
        CHECK (bad.connect ("127.0.0.1", port, 2000));
        juce::MemoryBlock junk (4000);
        for (auto& b : junk)
            b = (char) r.nextInt (256);
        bad.write (junk.getData(), (int) junk.getSize());
        juce::Thread::sleep (200);
        CHECK (net.isOn() && link->state() == torchnet::Link::State::connected);
    }

    // ---- OSC: the bytes, also from other programs
    {
        const auto b = OscLink::pack ("/a/b", { 0.5, 7, "text" });
        const auto m = OscLink::unpack (b.getData(), b.getSize());
        CHECK (m.size() == 1 && m[0].address == "/a/b" && m[0].values.size() == 3 && isNear ((double) m[0].values[0], 0.5) && (int) m[0].values[1] == 7 && m[0].values[2].toString() == "text");
        juce::MemoryOutputStream o;
        o.write ("#bundle\0\0\0\0\0\0\0\0\1", 16);
        for (int i = 0; i < 2; ++i) { o.writeIntBigEndian ((int) b.getSize()); o.write (b.getData(), b.getSize()); }
        CHECK (OscLink::unpack (o.getData(), o.getDataSize()).size() == 2);
        for (size_t n = 0; n < o.getDataSize(); ++n)        // cut off anywhere, it must not read further
        {
            juce::HeapBlock<char> exact (n + 1);
            std::memcpy (exact, o.getData(), n);
            OscLink::unpack (exact, n);
        }
        juce::Random random (7);
        for (int i = 0; i < 3000; ++i)
        {
            juce::MemoryBlock x (b);
            x[random.nextInt ((int) x.getSize())] = (char) random.nextInt (256);
            OscLink::unpack (x.getData(), x.getSize());
        }
        CHECK (OscLink::part (String::fromUTF8 (" Бас 1! ")) == "Bas_1" && OscLink::part ("Kick (in)") == "Kick_in" && OscLink::part ("???").isEmpty());
        OscRow r { "x", true, OscRow::control, { "t", "volume" }, "/torch/Bass/volume", "10.0.0.2", 9005, true, "y" };
        CHECK (OscRow::fromVar (juce::JSON::parse (juce::JSON::toString (r.toVar()))) == r);
    }

    // ---- from one to the other
    std::vector<int> free;
    {
        juce::DatagramSocket s[4];
        for (auto& x : s)
        {
            x.bindToPort (0, "127.0.0.1");
            free.push_back (x.getBoundPort());
        }
    }
    const int port = free[0], second = free[1], third = free[2];
    const String here = "127.0.0.1";
    OscLink one, two;
    std::vector<OscLink::Wish> wishes;
    std::vector<std::pair<String, double>> moved;
    two.onWish = [&] (const OscLink::Wish& w) { wishes.push_back (w); };
    two.onControl = [&] (const OscRow& r, const OscLink::Wish& w) { moved.push_back ({ r.id, w.value }); };
    const OscRow all { "all", true, OscRow::everything, {}, {}, {}, port };
    two.setRows (true, { all });
    one.setRows (true, { { "out", false, OscRow::everything, {}, {}, here, port } });
    CHECK (two.problem (all).isEmpty());
    {
        OscLink busy;
        busy.setRows (true, { all });
        CHECK (busy.problem (all).isNotEmpty());
    }
    std::map<automation::Target, double> controls;
    const auto stands = [&] (const automation::Target& t) { const auto i = controls.find (t); return i != controls.end() ? i->second : -1.0; };
    clock.playing = true;
    one.send (tracks, clock, feed, stands);
    const auto wait = [&] (std::function<bool()> until) { return pumpUntil ({}, [&] { juce::Thread::sleep (5); one.pump(); two.pump(); return until(); }, 3000); };
    const auto wish = [&] (const String& track, const String& what) -> std::optional<double> { for (auto& w : wishes) if (w.track == track && w.what == what) return w.value; return {}; };
    CHECK (wait ([&] { return wish ("master", "level").has_value(); }));
    CHECK (wish ("", "play") == 1.0 && isNear (*wish ("", "bpm"), 90) && isNear (*wish ("", "bar"), 4) && isNear (*wish ("1", "volume"), -6) && wish ("1", "solo") == 1.0 && wish ("2", "rec") == 1.0);
    wishes.clear();
    one.send (tracks, clock, feed, stands);
    tracks[1].volume = -12;
    one.send (tracks, clock, feed, stands);
    CHECK (wait ([&] { return wish ("2", "volume").has_value(); }));
    CHECK (isNear (*wish ("2", "volume"), -12) && ! wish ("1", "volume"));                      // only what has changed

    // one control each way, who may send it, and nothing back to where it came from
    const automation::Target fader { "t", "volume" };
    controls[fader] = 0.25;
    one.setRows (true, { { "f", false, OscRow::control, fader, "/torch/Bass/volume", here, port }, { "back", true, OscRow::control, fader, "/torch/Bass/volume", {}, second } });
    two.setRows (true, { { "g", true, OscRow::control, fader, "/torch/Bass/volume", here, port }, { "not", true, OscRow::control, fader, "/torch/Bass/volume", "10.9.8.7", port }, { "other", true, OscRow::control, fader, "/torch/Other/volume", {}, port } });
    one.send (tracks, clock, feed, stands);
    CHECK (wait ([&] { return ! moved.empty(); }));
    CHECK (moved.size() == 1 && moved[0].first == "g" && isNear (moved[0].second, 0.25));
    int came = 0;
    one.onControl = [&] (const OscRow&, const OscLink::Wish& w) { controls[fader] = w.value; ++came; };
    juce::DatagramSocket hand;
    const auto by = OscLink::pack ("/torch/Bass/volume", { 0.75 });
    hand.write (here, second, by.getData(), (int) by.getSize());
    CHECK (wait ([&] { return came == 1; }));
    moved.clear();
    for (int i = 0; i < 12; ++i) { one.send (tracks, clock, feed, stands); juce::Thread::sleep (50); two.pump(); }
    CHECK (moved.empty());
    controls[fader] = 0.1;              // now by hand here: that is told
    one.send (tracks, clock, feed, stands);
    CHECK (wait ([&] { return ! moved.empty(); }) && isNear (moved[0].second, 0.1, 1.0e-6));

    // THRU: on to a third one, but not back to the same computer
    {
        OscLink last;
        int got = 0;
        last.onControl = [&] (const OscRow&, const OscLink::Wish& w) { got += isNear (w.value, 0.75) ? 1 : 0; };
        last.setRows (true, { { "z", true, OscRow::control, fader, "/torch/Bass/volume", {}, third } });
        for (auto [to, wanted] : { std::pair (String ("127.0.0.2"), 1), std::pair (here, 1) })      // the whole of 127 is this computer, but another address
        {
            one.setRows (true, { { "in", true, OscRow::control, fader, "/torch/Bass/volume", {}, second, true }, { "on", false, OscRow::control, fader, "/torch/Bass/volume", to, third, false, "in" } });
            hand.write (here, second, by.getData(), (int) by.getSize());
            wait ([&] { last.pump(); return got > wanted; });
           #if JUCE_LINUX || JUCE_WINDOWS
            CHECK (got == wanted);
           #endif
        }
    }

    // CLOCK: the other one leads
    one.setRows (true, { { "c", false, OscRow::clock, {}, {}, here, port } });
    two.setRows (true, { { "d", true, OscRow::clock, {}, {}, {}, port } });
    bool hasPlace = false;
    CHECK (two.leader (monotonicMs(), hasPlace).kind == ExternalClock::State::Kind::none);
    clock.bpm = 120;
    const auto start = monotonicMs();
    double furthest = 0;
    while (monotonicMs() < start + 1500)
    {
        const auto t = monotonicMs();
        clock.beat = 8 + (t - start) / 500;
        one.send (tracks, clock, feed, stands);
        two.pump();
        if (t > start + 300)
            furthest = juce::jmax (furthest, std::abs (two.leader (monotonicMs(), hasPlace).at - (8 + (monotonicMs() - start) / 500)));
        juce::Thread::sleep (8);
    }
    const auto lead = two.leader (monotonicMs(), hasPlace);
    std::cout << "OSC clock away by at most " << furthest * 500 << " ms" << std::endl;
    CHECK (hasPlace && lead.running && isNear (lead.bpm, 120) && furthest < 0.03);
    clock.playing = false;
    one.send (tracks, clock, feed, stands);
    CHECK (wait ([&] { return ! two.leader (monotonicMs(), hasPlace).running; }));
}

static void testSidechain()
{
    TempFolder t;
    t.f.createDirectory();
    const auto tone = [&] (const char* name, float loud, double seconds)
    {
        const auto f = t.f.getChildFile (name);
        juce::AudioBuffer<float> b (1, (int) (44100 * seconds));
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, loud * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return f;
    };
    const auto steady = tone ("steady.wav", 0.05f, 3), hit = tone ("hit.wav", 0.9f, 1);
    const auto steadyName = String::repeatedString ("a", 64) + ".wav", hitName = String::repeatedString ("b", 64) + ".wav";
    Document d;
    EngineBridge engine ([&] (const String& name) { return name == steadyName ? steady : hit; }, false);
    const auto edit = [&] (Changes c) { CHECK (! c.empty()); d.apply (tx (std::move (c))); engine.sync (d); };
    Changes c;
    for (auto& [id, file, start, length] : { std::tuple ("bass", steadyName, 0.0, 3.0), std::tuple ("kick", hitName, 2.0, 1.0) })
    {
        const String p = String ("p") + id;
        c.push_back (Change::add (id, "track", { { "name", id }, { "kind", "audio" }, { "playlist", p }, { "order", (double) id[0] } }));
        c.push_back (Change::add (p, "playlist", { { "parent", id } }));
        c.push_back (Change::add (String ("clip") + id, "audio", { { "parent", p }, { "file", file }, { "start", start }, { "length", length }, { "source", length } }));
    }
    c.push_back (Change::add ("f", "track", { { "name", "f" }, { "kind", "folder" }, { "order", 1 } }));
    c.push_back (Change::set ("kick", { { "folder", "f" }, { "mute", true } }));
    edit (c);
    String comp;
    edit (edits::addInsert (d, "bass", "comp", &comp));
    const auto& knobs = Effect::find ("comp")->knobs;
    edit ({ Change::set (comp, { { "p0", knobs[0].toProportion (-30) }, { "p1", knobs[1].toProportion (20) }, { "p2", knobs[2].toProportion (1) }, { "p3", knobs[3].toProportion (50) } }) });
    CHECK (engine.hasSidechain (comp));
    const auto out = t.f.getChildFile ("out.wav");
    const auto levels = [&]
    {
        CHECK (engine.render (out, 3));
        const auto b = readWav (out);
        return std::array<double, 3> { peak (b, 0.5, 0.9), peak (b, 1.4, 1.9), peak (b, 2.5, 2.9) };
    };
    const auto before = levels();
    CHECK (before[0] > 0.01 && isNear (before[0], before[1], before[0] * 0.03));
    edit (edits::setSidechain (d, comp, "kick"));
    const auto after = levels();
    std::cout << "    bass before, during and after the kick: " << after[0] << " " << after[1] << " " << after[2] << std::endl;
    // the kick is muted, and does it all the same. It is not heard itself
    CHECK (isNear (after[0], 0.05, 0.003) && after[1] < after[0] * 0.3 && isNear (after[2], after[0], 0.003));
    edit ({ Change::set ("kick", { { "volume", -60 } }) });
    CHECK (isNear (levels()[1], 0.05, 0.003));                  // its fader counts
    edit ({ Change::set ("kick", { { "volume", 0 } }) });

    // nothing goes round in a circle
    String other;
    edit (edits::addInsert (d, "f", "comp", &other));
    CHECK (edits::setSidechain (d, other, "kick").empty() == false);
    CHECK (edits::setSidechain (d, comp, "bass").empty());
    CHECK (edits::isKeyed (d, "bass") && ! edits::isKeyed (d, "kick"));             // it can not be frozen on its own
    CHECK (edits::setOutput (d, "bass", "f").empty() == false);
    d.apply (tx (edits::setSidechain (d, other, "bass")));
    CHECK (edits::setOutput (d, "f", "bass").empty());
    String third;
    d.apply (tx (edits::addInsert (d, "kick", "comp", &third)));
    CHECK (edits::setSidechain (d, third, "bass").empty() && edits::setSidechain (d, third, "f").empty());
    // two people at once: only one of the two connections holds
    d.apply (tx ({ Change::set (third, { { "keyFrom", "bass" } }) }));
    CHECK (routing::resolve (d).keyed.size() == 2);
    engine.sync (d);
    CHECK (engine.render (out, 3));

    edit (edits::setSidechain (d, comp, {}));
    edit ({ Change::del (other), Change::del (third) });
    const auto last = levels();
    CHECK (isNear (last[1], before[1], 0.003));
}

/** Projects in the open format DAWproject, the way Cubase and Bitwig write them. */
static void testDawProject()
{
    TempFolder t;
    writeTone (t.f.getChildFile ("in/loop.wav"), 0.1f);
    writeTone (t.f.getChildFile ("beside/other.wav"), 0.2f);
    juce::MemoryOutputStream preset;
    {
        const juce::MemoryBlock state ("abcd", 4);
        preset.write ("VST3", 4);
        preset.writeInt (1);
        preset.write ("00000001000000020000000300000004", 32);
        preset.writeInt64 (52);
        preset << state;
        preset.write ("List", 4);
        preset.writeInt (1);
        preset.write ("Comp", 4);
        preset.writeInt64 (48);
        preset.writeInt64 (4);
    }
    const String xml = R"(<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Project version="1.0"><Application name="Cubase" version="14.0"/>
<Transport><Tempo max="666" min="20" unit="bpm" value="120" id="id0" name="Tempo"/><TimeSignature denominator="8" numerator="6" id="id1"/></Transport>
<Structure>
 <Track contentType="tracks" loaded="true" id="g" name="Band" color="#ff8040"><Channel audioChannels="2" destination="m" role="master" id="gc"><Volume max="2" min="0" unit="linear" value="0.5" id="gv"/></Channel>
  <Track contentType="notes" loaded="true" id="t1" name="Bass"><Channel audioChannels="2" destination="gc" role="regular" id="c1">
   <Devices><Vst3Plugin deviceID="00000001000000020000000300000004" deviceName="Synth" deviceRole="instrument" loaded="true"><Parameters><RealParameter id="cut" name="Cutoff" parameterID="77" unit="linear" min="0" max="2" value="1"/></Parameters><Enabled value="false"/><State path="plugins/a.vstpreset"/></Vst3Plugin>
   <Equalizer deviceName="EQ" deviceRole="audioFX"/></Devices>
   <Mute value="true" id="mu"/><Pan max="1" min="0" unit="normalized" value="0.25" id="pa"/><Sends><Send destination="fc" type="pre"><Volume unit="linear" value="0.5"/></Send></Sends><Volume max="2" min="0" unit="linear" value="1" id="vo"/></Channel></Track>
 </Track>
 <Track contentType="audio" loaded="true" id="t2" name="Loop"><Channel destination="m" role="regular" id="c2"><Volume unit="linear" value="1" id="v2"/></Channel></Track>
 <Track contentType="audio" id="f" name="Hall"><Channel destination="m" role="effect" id="fc"/></Track>
 <Track contentType="audio notes" id="ma" name="Master"><Channel role="master" id="m"><Volume unit="linear" value="0.5" id="mv"/></Channel></Track>
</Structure>
<Arrangement id="a"><Lanes timeUnit="beats" id="l">
 <Lanes track="t1"><Clips><Clip time="4" duration="8" playStart="1" loopStart="0" loopEnd="4" name="line"><Notes><Note time="0" duration="0.5" channel="0" key="36" vel="0.5" rel="0.5"/><Note time="3" duration="2" channel="0" key="38" vel="1" rel="0"/></Notes></Clip></Clips>
  <Points unit="linear"><Target parameter="vo"/><RealPoint time="0" value="1" interpolation="hold"/><RealPoint time="4" value="0.5" interpolation="linear"/></Points>
  <Points unit="linear"><Target parameter="cut"/><RealPoint time="0" value="0" interpolation="linear"/><RealPoint time="8" value="2" interpolation="linear"/></Points></Lanes>
 <Lanes track="t2"><Clips>
  <Clip time="0" duration="4" contentTimeUnit="beats" fadeTimeUnit="beats" fadeInTime="1" name="warped"><Clips><Clip time="0" duration="4" contentTimeUnit="beats" playStart="0"><Warps contentTimeUnit="seconds" timeUnit="beats"><Audio channels="1" duration="4" sampleRate="48000"><File path="audio/loop.wav"/></Audio><Warp time="0" contentTime="0"/><Warp time="10" contentTime="4"/></Warps></Clip></Clips></Clip>
  <Clip time="8" duration="2" contentTimeUnit="seconds" playStart="0.5" fadeTimeUnit="seconds" fadeOutTime="0.25" name="plain" enable="false"><Audio channels="1" duration="4" sampleRate="48000"><File path="beside/other.wav" external="true"/></Audio></Clip>
  <Clip time="12" duration="4" contentTimeUnit="beats" name="cut"><Clips><Clip time="-1" duration="2" contentTimeUnit="seconds" playStart="0"><Audio channels="1" duration="4" sampleRate="48000"><File path="audio/loop.wav"/></Audio></Clip><Clip time="2" duration="9" contentTimeUnit="seconds" playStart="1"><Audio channels="1" duration="4" sampleRate="48000"><File path="audio/loop.wav"/></Audio></Clip></Clips></Clip>
  <Clip time="20" duration="1" name="gone"><Audio channels="1" duration="4" sampleRate="48000"><File path="audio/missing.wav"/></Audio></Clip>
 </Clips></Lanes></Lanes>
 <Markers><Marker time="16" name="Drop"/></Markers>
 <TempoAutomation unit="bpm"><Target parameter="id0"/><RealPoint time="0" value="120" interpolation="hold"/><RealPoint time="32" value="60" interpolation="hold"/></TempoAutomation>
</Arrangement><Scenes/></Project>)";
    const auto file = t.f.getChildFile ("song.dawproject");
    {
        juce::ZipFile::Builder zip;
        zip.addEntry (new juce::MemoryInputStream (xml.toRawUTF8(), xml.getNumBytesAsUTF8(), true), 6, "project.xml", {});
        zip.addEntry (new juce::MemoryInputStream (preset.getMemoryBlock(), true), 6, "plugins/a.vstpreset", {});
        zip.addFile (t.f.getChildFile ("in/loop.wav"), 0, "audio/loop.wav");
        juce::FileOutputStream out (file);
        CHECK (zip.writeToStream (out, nullptr));
    }
    ImportedProject p;
    CHECK (ImportedProject::isProject (file) && ImportedProject::read (file, p));
    CHECK (p.program == "Cubase" && isNear (p.bpm, 120) && p.tempo.size() == 2 && p.beatsInBar == 6 && p.beatUnit == 8 && isNear (p.masterDb, -6.02, 0.01));
    CHECK (p.tracks.size() == 4 && p.tracks[0].isFolder && isNear (p.tracks[0].volumeDb, -6.02, 0.01) && p.tracks[0].colour == 0xff8040);
    auto& bass = p.tracks[1];
    CHECK (bass.name == "Bass" && bass.folder == 0 && bass.output == ImportedProject::asUsual && bass.mute && isNear (bass.pan, -0.5) && bass.isMidi);
    CHECK (p.tracks[0].output == ImportedProject::asUsual && p.tracks[2].output == ImportedProject::asUsual);
    CHECK (bass.plugins.size() == 2 && bass.plugins[0].instrument && ! bass.plugins[0].on && bass.plugins[0].readable && bass.plugins[0].component.toString() == "abcd" && bass.plugins[0].uid == ImportedProject::Plugin::uidOf (1, 2, 3, 4) && bass.plugins[1].native);
    CHECK (bass.plugins[0].moves.size() == 1 && bass.plugins[0].moves[0].id == "77" && isNear (bass.plugins[0].moves[0].line.back().value, 1));
    CHECK (bass.automation["volume"].size() == 3 && isNear (bass.automation["volume"][1].beat, 4) && isNear (bass.automation["volume"][1].value, bass.automation["volume"][0].value));
    CHECK (p.tracks[3].isBus && p.tracks[3].receives.size() == 1 && p.tracks[3].receives[0].from == 1 && p.tracks[3].receives[0].pre && isNear (p.tracks[3].receives[0].gainDb, -6.02, 0.01));
    // eight beats of a loop of four that begins at its second: 38 at 2 (cut at the end of the loop), 36 at 3, 38 at 6, 36 at 7
    CHECK (bass.midi.size() == 1 && isNear (bass.midi[0].position, 4) && isNear (bass.midi[0].length, 8));
    auto notes = bass.midi[0].notes;
    std::sort (notes.begin(), notes.end(), [] (auto& a, auto& b) { return a.start < b.start; });
    CHECK (notes.size() == 4 && notes[0].pitch == 38 && isNear (notes[0].start, 2) && isNear (notes[0].length, 1) && notes[0].velocity == 127 && notes[1].pitch == 36 && isNear (notes[1].start, 3) && notes[1].velocity == 64 && isNear (notes[3].start, 7));

    auto& loop = p.tracks[2].items;
    CHECK (loop.size() == 4 && p.numItems() == 5);
    if (loop.size() == 4)
    {
        CHECK (loop[0].name == "warped" && isNear (loop[0].tempo, 150) && loop[0].pins.empty() && isNear (loop[0].length, 1.6) && isNear (loop[0].fadeIn, 0.4) && loop[0].file.existsAsFile());
        CHECK (loop[1].name == "plain" && loop[1].muted && isNear (loop[1].beat, 8) && isNear (loop[1].offset, 0.5) && isNear (loop[1].length, 1) && isNear (loop[1].fadeOut, 0.25) && loop[1].file.getFileName() == "other.wav");
        // what the clip around it hides is not heard
        CHECK (isNear (loop[2].beat, 12) && isNear (loop[2].offset, 0.5) && isNear (loop[2].length, 0.5));
        CHECK (isNear (loop[3].beat, 14) && isNear (loop[3].offset, 1) && isNear (loop[3].length, 1));
    }
    CHECK (p.skipped.joinIntoString ("\n").contains ("missing.wav"));
    CHECK (p.markers.size() == 1 && isNear (p.markers[0].beat, 16));
    const auto d = documentOf (p);
    CHECK (d.tracks().size() == 4);
    file.replaceWithText ("nothing");
    CHECK (! ImportedProject::read (file, p));
}

/** Racks of drums: the pads in the project, their sound, and the drum racks of Ableton Live. */
/** NeuroRack: cutting a sound into pieces, presets with their sounds, and racks of Ableton Live. */
static void testNeuroRack()
{
    TempFolder t;
    t.f.createDirectory();
    const auto write = [&] (const char* name, double seconds, const std::function<float (int)>& f)
    {
        const auto file = t.f.getChildFile (name);
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (file), 44100, 1, 16, {}, 0));
        juce::AudioBuffer<float> b (1, 44100);
        const int all = (int) (44100 * seconds);
        for (int at = 0; at < all; at += 44100)
        {
            const int n = juce::jmin (44100, all - at);
            for (int i = 0; i < n; ++i)
                b.setSample (0, i, f (at + i));
            w->writeFromAudioSampleBuffer (b, 0, n);
        }
        return file;
    };
    // hits at known places, every second one much quieter, over a little noise
    const int hits[] { 11025, 22050, 31000, 44100, 60000, 70001 };
    juce::Random random (7);
    const auto beat = write ("beat.wav", 2, [&] (int i)
    {
        float x = (random.nextFloat() - 0.5f) * 0.001f;
        for (int n = 0; n < 6; ++n)
            if (i >= hits[n])
                x += (n % 2 == 0 ? 0.7f : 0.08f) * std::exp (-(float) (i - hits[n]) / 1200) * std::sin ((float) (i - hits[n]) * 0.2f + 0.3f);
        return x;
    });
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    {
        const std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (beat));
        const auto found = slices::attacks (*r, 0, r->lengthInSamples, 0.7);
        CHECK (found.size() == 6);
        for (size_t i = 0; i < juce::jmin ((size_t) 6, found.size()); ++i)
            if (std::abs (found[i] - hits[i]) > 45)
                { std::cout << "attack " << i << " at " << found[i] << " instead of " << hits[i] << std::endl; CHECK (false); }
        CHECK (slices::attacks (*r, 0, r->lengthInSamples, 0.0).size() == 3);
        CHECK (slices::attacks (*r, 19000, 50000, 0.7).size() == 3);
        CHECK (slices::equal (100, 1100, 4) == (std::vector<juce::int64> { 350, 600, 850 }));
        CHECK (slices::every (0, 1000, 400) == (std::vector<juce::int64> { 400, 800 }));
    }

    // from pad to pads
    Document d;
    const auto edit = [&] (Changes c) { CHECK (! c.empty()); d.apply (tx (std::move (c))); };
    String rack;
    edit (edits::addTrack (d, "pads", "NeuroRack 1", &rack));
    const auto beatName = String::repeatedString ("c", 64) + ".wav", longName = String::repeatedString ("d", 64) + ".wav";
    edit (edits::samplesToPads (d, rack, 40, { { beatName, "Loop" }, { beatName, "Other" } }));
    const auto start = [&] (int note) { auto* i = pads::instrumentOf (d, pads::of (d, rack).at (note)->id); return Effect::find (pads::sampler)->knobs[SamplerKnob::start].toValue (i->num ("p3")); };
    int made = 0;
    edit (edits::slicePad (d, pads::of (d, rack)[40]->id, { { 0, 0.25 }, { 0.25, 0.5 }, { 0.5, 1 } }, &made));
    CHECK (made == 3 && pads::of (d, rack).size() == 4 && pads::nameAt (d, rack, 40) == "Loop 1" && pads::nameAt (d, rack, 41) == "Other" && pads::nameAt (d, rack, 42) == "Loop 2" && pads::nameAt (d, rack, 43) == "Loop 3");
    CHECK (std::abs (start (42) - 25) < 1.0e-9 && std::abs (start (43) - 50) < 1.0e-9 && start (41) == 0);

    // a piece far behind in a very long file, to the sample
    const auto place = (juce::int64) 44100 * 700 + 123;
    const auto lengthy = write ("long.wav", 720, [&] (int i) { return i == place ? 0.9f : i > place && i < place + 100 ? 0.25f : 0.0f; });
    {
        const auto all = (double) 44100 * 720;
        const auto s = Sampler::Sound::read (lengthy, (double) place / all, (double) (place + 100) / all);
        CHECK (s != nullptr && s->audio.getNumSamples() < 44100 * 60 && s->holds ((double) place / all, (double) (place + 100) / all) && ! s->holds (0, 0.1));
        Sampler player;
        player.prepare (44100);
        player.setSound (s);
        Sampler::Settings x;
        x.start = (double) place / all;
        x.end = (double) (place + 100) / all;
        x.velocity = 0;
        player.set (x);
        juce::AudioBuffer<float> out (1, 256);
        out.clear();
        player.render (out, 0, 16);
        player.handle (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
        player.render (out, 0, 256);
        CHECK (std::abs (out.getSample (0, 0) - 0.9f) < 0.01f && std::abs (out.getSample (0, 5) - 0.25f) < 0.01f && out.getMagnitude (101, 150) == 0.0f);
    }

    // a preset: everything in one file, and back into another rack
    String aux;
    edit (edits::addTrack (d, "aux", "Echo", &aux));
    edit ({ Change::set (pads::of (d, rack)[41]->id, { { "choke", 3 }, { "pan", 0.5 }, { "volume", -4 } }), Change::set (rack, { { "volume", -9 } }) });
    const auto preset = t.f.getChildFile ("Kit.neurorack");
    int missing = 0;
    CHECK (rackFile::write (preset, d, rack, [&] (const String& n) { return n == beatName ? beat : File(); }, &missing).wasOk() && missing == 0 && preset.existsAsFile());
    StoredProject back;
    CHECK (rackFile::read (preset, t.f.getChildFile ("unpacked"), back).wasOk());
    CHECK (back.files.size() == 1 && back.files.count (beatName) == 1 && back.files[beatName].getSize() == beat.getSize() && rackFile::rackIn (back.doc).isNotEmpty() && back.doc.tracks().size() == 5);
    CHECK (rackFile::read (beat, t.f.getChildFile ("unpacked"), back).failed());
    {
        // the same as a template, which does not have to be a rack
        const auto file = t.f.getChildFile ("Kit.torchtrack");
        const auto fileFor = [&] (const String& n) { return n == beatName ? beat : File(); };
        StoredProject kept;
        CHECK (trackFile::write (file, d, rack, fileFor).wasOk() && trackFile::read (file, t.f.getChildFile ("kept"), kept).wasOk() && kept.doc.tracks().size() == 5);
        CHECK (rackFile::read (file, t.f.getChildFile ("kept"), kept).failed() && trackFile::read (preset, t.f.getChildFile ("kept"), kept).failed());
        Document keys;
        String track;
        keys.apply (tx (edits::addTrack (keys, "midi", "Keys", &track)));
        keys.apply (tx ({ Change::add ("clip", "midi", { { "parent", track }, { "start", 0 }, { "length", 4 } }), Change::set (track, { { "volume", -5 } }) }));
        const auto plain = t.f.getChildFile ("Keys.torchtrack");
        CHECK (trackFile::write (plain, keys, track, fileFor).wasOk() && trackFile::read (plain, t.f.getChildFile ("kept"), kept).wasOk());
        CHECK (kept.doc.tracks().size() == 1 && kept.doc.find (trackFile::trackIn (kept.doc))->num ("volume") == -5);
        for (auto& [id, e] : kept.doc.all())
            CHECK (e.type != "midi");
        CHECK (trackFile::write (plain, keys, Document::masterId, fileFor).failed() && trackFile::write (plain, d, pads::of (d, rack).begin()->second->id, fileFor).failed());
    }
    CHECK (rackFile::read (preset, t.f.getChildFile ("unpacked"), back).wasOk());
    {
        Document other;
        String here;
        other.apply (tx (edits::addTrack (other, "pads", "NeuroRack 2", &here)));
        other.apply (tx (edits::samplesToPads (other, here, 36, { { longName, "Old" } })));
        other.apply (tx ({ Change::add ("clip", "midi", { { "parent", here }, { "start", 0 }, { "length", 4 } }), Change::set (here, { { "volume", -2 } }) }));
        edits::Wishes w;
        for (auto* x : back.doc.tracks())
            w.tracks.push_back ({ x->id, {}, {} });
        const auto newName = String::repeatedString ("e", 64) + ".wav";
        const auto added = edits::takeOver (other, back.doc, w, { { beatName, newName } });
        other.apply (tx (edits::intoRack (other, added, here)));
        const auto now = pads::of (other, here);
        CHECK (now.size() == 4 && now.count (36) == 0 && other.tracks().size() == 5 && other.find ("clip") != nullptr);
        CHECK (other.find (here)->str ("name") == "NeuroRack 1" || other.find (here)->str ("name") == "Kit");
        CHECK (other.find (here)->num ("volume") == -2 && now.at (41)->num ("choke") == 3 && now.at (41)->num ("volume") == -4);
        CHECK (pads::instrumentOf (other, now.at (43)->id)->str ("sample") == newName && std::abs (pads::instrumentOf (other, now.at (43)->id)->num ("p3") - 0.5) < 1.0e-9);
    }

    // .adg: the chains of a preset stand beside the device
    const auto simpler = [] (const String& file, double from, double to)
    {
        return "<AbletonDevicePreset Id=\"0\"><Device><OriginalSimpler Id=\"0\"><On><Manual Value=\"true\"/></On><Player><MultiSampleMap><SampleParts><MultiSamplePart Id=\"0\"><RootKey Value=\"60\"/>"
               "<SampleStart Value=\"" + String (from) + "\"/><SampleEnd Value=\"" + String (to) + "\"/><SampleRef><FileRef><RelativePath Value=\"" + file + "\"/><Path Value=\"\"/></FileRef>"
               "<DefaultDuration Value=\"88200\"/></SampleRef></MultiSamplePart></SampleParts></MultiSampleMap></Player><Globals><PlaybackMode Value=\"1\"/></Globals></OriginalSimpler></Device></AbletonDevicePreset>";
    };
    const auto chain = [&] (const char* tag, const String& name, const String& zone, const String& devices)
    {
        return "<" + String (tag) + " Id=\"0\"><Name Value=\"" + name + "\"/><DevicePresets>" + devices + "</DevicePresets><MixerPreset><AbletonDevicePreset Id=\"0\"><Device><AudioBranchMixerDevice Id=\"0\"><Speaker><Manual Value=\"true\"/></Speaker>"
               "<Volume><Manual Value=\"0.5\"/></Volume><Panorama><Manual Value=\"-0.5\"/></Panorama></AudioBranchMixerDevice></Device></AbletonDevicePreset></MixerPreset><DocumentColorIndex Value=\"3\"/><ZoneSettings>" + zone + "</ZoneSettings></" + tag + ">";
    };
    const auto pack = [&] (const File& to, const String& xml)
    {
        to.getParentDirectory().createDirectory();
        to.deleteFile();
        juce::FileOutputStream o (to);
        juce::GZIPCompressorOutputStream z (o, 6, juce::GZIPCompressorOutputStream::windowBitsGZIP);
        z << "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Ableton>" << xml << "</Ableton>";
    };
    beat.copyFileTo (t.f.getChildFile ("Library/Samples/Imported/beat.wav").getParentDirectory().createDirectory().wasOk() ? t.f.getChildFile ("Library/Samples/Imported/beat.wav") : File());
    const auto adg = t.f.getChildFile ("Library/Presets/Instruments/Drum Rack/My Kit.adg");
    const auto drum = [] (int note) { return "<ReceivingNote Value=\"" + String (128 - note) + "\"/><SendingNote Value=\"60\"/><ChokeGroup Value=\"2\"/>"; };
    const auto nested = "<GroupDevicePreset Id=\"1\"><Device><InstrumentGroupDevice Id=\"0\"><On><Manual Value=\"true\"/></On><Branches/></InstrumentGroupDevice></Device><BranchPresets>"
                        + chain ("InstrumentBranchPreset", "in", "<KeyRange><Min Value=\"0\"/><Max Value=\"127\"/></KeyRange>", simpler ("Samples/Imported/beat.wav", 0, 44100)) + "</BranchPresets></GroupDevicePreset>";
    pack (adg, "<GroupDevicePreset><Device><DrumGroupDevice Id=\"0\"><On><Manual Value=\"true\"/></On><Branches/></DrumGroupDevice></Device><BranchPresets>"
               + chain ("DrumBranchPreset", "Kick", drum (36), simpler ("Samples/Imported/beat.wav", 22050, 66150)) + chain ("DrumBranchPreset", "Hat", drum (42), nested) + "</BranchPresets></GroupDevicePreset>");
    ImportedProject p;
    CHECK (importing::readAbletonRack (adg, p) && p.tracks.size() == 1 && p.tracks[0].pads.size() == 2);
    if (p.tracks.size() == 1 && p.tracks[0].pads.size() == 2)
    {
        auto& kick = p.tracks[0].pads[0];
        CHECK (kick.name == "Kick" && kick.note == 36 && kick.choke == 2 && std::abs (kick.volumeDb + 6.02) < 0.01 && kick.pan == -0.5 && kick.colour >= 0);
        CHECK (kick.plugins.size() == 1 && kick.plugins[0].sound.getFileName() == "beat.wav" && std::abs (kick.plugins[0].sampler[SamplerKnob::start] - 25) < 1.0e-6 && std::abs (kick.plugins[0].sampler[SamplerKnob::end] - 75) < 1.0e-6);
        CHECK (p.tracks[0].pads[1].note == 42 && p.tracks[0].pads[1].plugins.size() == 1 && p.tracks[0].pads[1].plugins[0].sound.existsAsFile());
        ImportedProject::Places places;
        const auto c = edits::intoRack (d, p.tracksFor (d, places), rack);
        d.apply (tx (c));
        CHECK (pads::of (d, rack).size() == 2 && pads::nameAt (d, rack, 42) == "Hat" && places.samplers.size() == 2 && d.find (rack)->str ("name") == "My Kit");
        d.apply (tx (p.clipsOf (kick.plugins[0].sound, { beatName, 2 }, places)));
        CHECK (pads::instrumentOf (d, pads::of (d, rack)[42]->id)->str ("sample") == beatName);
    }
    // an instrument rack with a key for every chain
    pack (adg, "<GroupDevicePreset><Device><InstrumentGroupDevice Id=\"0\"><On><Manual Value=\"true\"/></On><Branches/></InstrumentGroupDevice></Device><BranchPresets>"
               + chain ("InstrumentBranchPreset", "A", "<KeyRange><Min Value=\"63\"/><Max Value=\"63\"/></KeyRange>", simpler ("Samples/Imported/beat.wav", 0, 88200))
               + chain ("InstrumentBranchPreset", "B", "<KeyRange><Min Value=\"61\"/><Max Value=\"61\"/></KeyRange>", simpler ("Samples/Imported/beat.wav", 0, 88200)) + "</BranchPresets></GroupDevicePreset>");
    CHECK (importing::readAbletonRack (adg, p) && p.tracks[0].pads.size() == 2 && p.tracks[0].pads[0].note == 61 && p.tracks[0].pads[0].key == 61 && p.tracks[0].pads[1].name == "A");
    CHECK (! importing::readAbletonRack (beat, p));
    if (const auto real = juce::SystemStats::getEnvironmentVariable ("TORCH_ADG", {}); real.isNotEmpty())
    {
        CHECK (importing::readAbletonRack (File (real), p));
        for (auto& pad : p.tracks[0].pads)
            std::cout << pad.note << " " << pad.name << " " << pad.plugins.size() << " " << pad.volumeDb << std::endl;
        std::cout << p.skipped.joinIntoString ("\n") << std::endl;
    }
}

static void testPads()
{
    TempFolder t;
    t.f.createDirectory();
    const auto tone = [&] (const char* name, float loud, double seconds)
    {
        const auto f = t.f.getChildFile (name);
        juce::AudioBuffer<float> b (1, (int) (44100 * seconds));
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (0, i, loud * std::sin ((float) i * 0.0627f));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (f), 44100, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
        return f;
    };
    const auto quiet = tone ("quiet.wav", 0.1f, 1.5), loud = tone ("loud.wav", 0.4f, 0.3);
    const auto quietName = String::repeatedString ("a", 64) + ".wav", loudName = String::repeatedString ("b", 64) + ".wav";

    // the project
    Document d;
    const auto edit = [&] (Changes c) { CHECK (! c.empty()); d.apply (tx (std::move (c))); };
    String rack, before, behind;
    edit (edits::addTrack (d, "midi", "Before", &before));
    edit (edits::addTrack (d, "pads", "Drums", &rack));
    edit (edits::addTrack (d, "midi", "Behind", &behind));
    CHECK (routing::isRack (*d.find (rack)) && routing::holds (*d.find (rack)) && ! pads::isPad (d, rack));
    edit (edits::samplesToPads (d, rack, 36, { { quietName, "Kick" }, { loudName, "Snare" }, { loudName, "Hat" } }));
    auto there = pads::of (d, rack);
    CHECK (there.size() == 3 && pads::nameAt (d, rack, 37) == "Snare" && pads::isPad (d, there[36]->id) && pads::rackOf (d, there[36]->id)->id == rack);
    CHECK (pads::instrumentOf (d, there[36]->id) != nullptr && pads::instrumentOf (d, there[36]->id)->str ("sample") == quietName);
    CHECK (edits::addPad (d, rack, 36, "again").empty() && edits::addPad (d, before, 40, "not a rack").empty());
    const auto order = [&] { juce::StringArray names; for (auto& p : routing::tree (d)) names.add (p.track->str ("name")); return names.joinIntoString (" "); };
    CHECK (order() == "Before Drums Kick Snare Hat Behind");
    edit (edits::movePad (d, there[36]->id, 38));
    CHECK (pads::nameAt (d, rack, 38) == "Kick" && pads::nameAt (d, rack, 36) == "Hat" && order() == "Before Drums Hat Snare Kick Behind");
    edit (edits::copyPad (d, pads::of (d, rack)[38]->id, 40));
    there = pads::of (d, rack);
    CHECK (there.size() == 4 && there[40]->str ("name") == "Kick" && pads::instrumentOf (d, there[40]->id)->str ("sample") == quietName);
    CHECK (pads::freeNote (d, rack, 36) == 39);
    // another track does not get in, and a pad that is taken out is an ordinary track
    CHECK (edits::moveTracks (d, { behind }, {}, rack).empty());
    {
        auto copy = d;
        copy.apply (tx (edits::duplicateTracks (copy, { rack })));
        int racks = 0, all = 0;
        for (auto* x : copy.tracks())
            if (routing::isRack (*x))
            {
                ++racks;
                all += (int) pads::all (copy, x->id).size();
            }
        CHECK (racks == 2 && all == 8);
        copy.apply (tx (edits::deleteTracks (copy, { rack })));
        CHECK (copy.tracks().size() == 7);
    }

    // the sound
    EngineBridge engine ([&] (const String& name) { return name == quietName ? quiet : loud; }, false);
    const auto out = t.f.getChildFile ("out.wav");
    const auto kick = there[38]->id, snare = there[37]->id;
    Changes notes { Change::add ("clip", "midi", { { "parent", rack }, { "start", 0 }, { "length", 8 } }) };
    for (auto [beat, pitch] : { std::pair (0.0, 38), std::pair (2.0, 37), std::pair (4.0, 50) })
        notes.push_back (Change::add (newId(), "note", { { "parent", "clip" }, { "pitch", pitch }, { "velocity", 127 }, { "start", beat }, { "length", 0.25 } }));
    edit (notes);
    const auto listen = [&] (double from, double to)
    {
        engine.sync (d);
        CHECK (engine.render (out, 3));
        return (double) peak (readWav (out), from, to);
    };
    const auto level = [&] (double is, double wanted)
    {
        if (! isNear (is, wanted, wanted * 0.05 + 0.002))
            std::cout << "    level " << is << ", expected " << wanted << std::endl;
        return isNear (is, wanted, wanted * 0.05 + 0.002);
    };
    // what a sound on a track without anything else comes out as
    CHECK (level (listen (0.2, 0.9), 0.1));                     // it goes on after the note: no gate
    CHECK (level (listen (1.05, 1.25), 0.5));                   // the kick is still there
    CHECK (level (listen (2.1, 2.9), 0));                       // a note without a pad
    edit ({ Change::set (kick, { { "choke", 1 } }), Change::set (snare, { { "choke", 1 } }) });
    CHECK (level (listen (1.05, 1.25), 0.4) && level (listen (1.35, 1.45), 0));
    edit ({ Change::set (snare, { { "mute", true } }) });
    CHECK (level (listen (0.2, 0.9), 0.1) && level (listen (1.05, 1.25), 0));
    edit ({ Change::set (snare, { { "mute", false }, { "volume", -6 } }), Change::set (rack, { { "volume", -6 } }) });
    CHECK (level (listen (0.2, 0.9), 0.05) && level (listen (1.05, 1.25), 0.1));
    const auto knob = [&] (const String& pad, int k, double value) { edit ({ Change::set (pads::instrumentOf (d, pad)->id, { { "p" + String (k), Effect::find (pads::sampler)->knobs[(size_t) k].toProportion (value) } }) }); };
    knob (kick, SamplerKnob::gain, 6);
    knob (kick, SamplerKnob::gate, 1);
    knob (kick, SamplerKnob::release, 10);
    CHECK (level (listen (0.02, 0.1), 0.1) && level (listen (0.4, 0.9), 0));
    knob (snare, SamplerKnob::end, 50);
    CHECK (level (listen (1.02, 1.13), 0.1) && level (listen (1.17, 1.3), 0));

    // nobody has it yet: silence, no error
    edit ({ Change::set (pads::instrumentOf (d, snare)->id, { { "sample", "" } }) });
    CHECK (level (listen (1.02, 1.13), 0));

    // from Ableton Live
    const auto simpler = [] (const String& file, const String& mode, const String& more)
    {
        return "<OriginalSimpler><On><Manual Value=\"true\"/></On><Player><MultiSampleMap><SampleParts><MultiSamplePart Id=\"0\"><RootKey Value=\"60\"/><Detune Value=\"0\"/><Volume Value=\"1\"/><SampleStart Value=\"0\"/><SampleEnd Value=\"6615\"/>"
               "<SampleRef><FileRef><Path Value=\"/nowhere/" + file + "\"/><RelativePath Value=\"" + file + "\"/></FileRef><DefaultDuration Value=\"13230\"/><DefaultSampleRate Value=\"44100\"/></SampleRef></MultiSamplePart></SampleParts></MultiSampleMap></Player>"
               "<Pitch><TransposeKey><Manual Value=\"3\"/></TransposeKey></Pitch><VolumeAndPan><Volume><Manual Value=\"-12\"/></Volume><Panorama><Manual Value=\"0.25\"/></Panorama>" + more + "</VolumeAndPan><Globals><PlaybackMode Value=\"" + mode + "\"/></Globals></OriginalSimpler>";
    };
    const auto cell = [] (const String& file)
    {
        return "<DrumCell><On><Manual Value=\"true\"/></On><UserSample><Value><SampleRef><FileRef><RelativePath Value=\"" + file + "\"/></FileRef></SampleRef></Value></UserSample><Voice_Gain><Manual Value=\"0.5\"/></Voice_Gain>"
               "<Volume><Manual Value=\"0\"/></Volume><Voice_Transpose><Manual Value=\"-5\"/></Voice_Transpose><Voice_Detune><Manual Value=\"0.25\"/></Voice_Detune><Voice_PlaybackStart><Manual Value=\"0.25\"/></Voice_PlaybackStart><Voice_PlaybackLength><Manual Value=\"0.5\"/></Voice_PlaybackLength>"
               "<Voice_Envelope_Mode><Manual Value=\"1\"/></Voice_Envelope_Mode><Voice_Envelope_Decay><Manual Value=\"0.2\"/></Voice_Envelope_Decay></DrumCell>";
    };
    const String synth = "<PluginDevice><On><Manual Value=\"true\"/></On><PluginDesc><Vst3PluginInfo><Name Value=\"Synth\"/><DeviceType Value=\"1\"/><Preset><Vst3Preset><Uid><Fields.0 Value=\"1\"/><Fields.1 Value=\"2\"/><Fields.2 Value=\"3\"/><Fields.3 Value=\"4\"/></Uid><ProcessorState>0A</ProcessorState></Vst3Preset></Preset></Vst3PluginInfo></PluginDesc></PluginDevice>";
    const auto branch = [] (int note, const String& name, int choke, const String& devices)
    {
        return "<DrumBranch><Name><EffectiveName Value=\"" + name + "\"/></Name><DeviceChain><MidiToAudioDeviceChain><Devices>" + devices + "</Devices></MidiToAudioDeviceChain></DeviceChain>"
               "<MixerDevice><Speaker><Manual Value=\"true\"/></Speaker><Volume><Manual Value=\"0.5\"/></Volume><Panorama><Manual Value=\"-0.5\"/></Panorama></MixerDevice>"
               "<BranchInfo><ReceivingNote Value=\"" + String (128 - note) + "\"/><SendingNote Value=\"62\"/><ChokeGroup Value=\"" + String (choke) + "\"/></BranchInfo></DrumBranch>";
    };
    const auto als = t.f.getChildFile ("song.als");
    als.replaceWithText ("<Ableton MajorVersion=\"5\"><LiveSet><Tracks><MidiTrack Id=\"1\"><Name><EffectiveName Value=\"Kit\"/></Name><DeviceChain><Mixer/><DeviceChain><Devices><DrumGroupDevice><On><Manual Value=\"true\"/></On><Branches>"
                         + branch (42, "Hat", 1, cell ("loud.wav")) + branch (36, "Kick", 0, simpler ("quiet.wav", "1", "<OneShotEnvelope><FadeOutTime><Manual Value=\"30\"/></FadeOutTime><SustainMode><Manual Value=\"0\"/></SustainMode></OneShotEnvelope>") + "<Eq8/>")
                         + branch (46, "Bell", 1, synth) + "</Branches></DrumGroupDevice></Devices></DeviceChain></DeviceChain></MidiTrack>"
                         "<MidiTrack Id=\"2\"><Name><EffectiveName Value=\"Keys\"/></Name><DeviceChain><Mixer/><DeviceChain><Devices>" + simpler ("loud.wav", "0", "<Envelope><SustainLevel><Manual Value=\"0.5\"/></SustainLevel></Envelope>") + "</Devices></DeviceChain></DeviceChain></MidiTrack>"
                         "</Tracks></LiveSet></Ableton>");
    ImportedProject p;
    CHECK (ImportedProject::read (als, p));
    CHECK (p.tracks.size() == 2 && p.tracks[0].pads.size() == 3 && p.tracks[1].pads.empty() && p.files().size() == 2);
    ImportedProject::Places places;
    Document live;
    live.apply (tx (p.tracksFor (live, places, [] (auto& x)
    {
        return x.format == "VST3" ? ImportedProject::Insert { PluginRef { x.uid, x.name, x.instrument }.toString(), {}, {} } : ImportedProject::Insert { {}, {}, x.name + ": not here" };
    }, &p.skipped)));
    for (auto& f : p.files())
        live.apply (tx (p.clipsOf (f, { f.getFileName() == "quiet.wav" ? quietName : loudName, 1 }, places)));
    String kit, keys;
    for (auto* x : live.tracks())
    {
        if (x->str ("name") == "Kit")   kit = x->id;
        if (x->str ("name") == "Keys")  keys = x->id;
    }
    auto live2 = pads::of (live, kit);
    CHECK (live2.size() == 3 && live2.count (36) != 0 && live2.count (42) != 0 && live2.count (46) != 0);
    if (live2.size() == 3)
    {
        const auto value = [&] (const String& pad, int k) { return Effect::find (pads::sampler)->knobs[(size_t) k].toValue (pads::instrumentOf (live, pad)->num (("p" + String (k)).toRawUTF8())); };
        CHECK (live2[36]->str ("name") == "Kick" && isNear (live2[36]->num ("volume"), -6.02, 0.01) && isNear (live2[36]->num ("pan"), -0.25) && live2[36]->num ("padKey") == 62);
        CHECK (live2[42]->num ("choke") == 1 && live2[46]->num ("choke") == 1);
        const auto first = live2[36]->id, hat = live2[42]->id;
        CHECK (pads::instrumentOf (live, first)->str ("sample") == quietName && isNear (value (first, SamplerKnob::gain), -12, 0.01) && isNear (value (first, SamplerKnob::pitch), 3, 0.01));
        CHECK (isNear (value (first, SamplerKnob::end), 50, 0.1) && isNear (value (first, SamplerKnob::release), 30, 0.5) && value (first, SamplerKnob::gate) < 0.5);
        CHECK (pads::instrumentOf (live, hat)->str ("sample") == loudName && isNear (value (hat, SamplerKnob::gain), -6.02, 0.01) && isNear (value (hat, SamplerKnob::pitch), -5, 0.01) && isNear (value (hat, SamplerKnob::fine), 25, 0.01));
        CHECK (isNear (value (hat, SamplerKnob::start), 25, 0.1) && isNear (value (hat, SamplerKnob::end), 75, 0.1) && value (hat, SamplerKnob::gate) > 0.5 && isNear (value (hat, SamplerKnob::release), 200, 1));
        CHECK (pads::instrumentOf (live, live2[46]->id)->str ("effect").startsWith ("vsti:"));
        CHECK (pads::instrumentOf (live, keys) != nullptr && isNear (value (keys, SamplerKnob::sustain), 50, 0.1) && value (keys, SamplerKnob::gate) > 0.5);
    }
    CHECK (p.skipped.joinIntoString ("\n").contains ("EQ Eight"));
}

/** The sounds of a pad played by the sampler itself: layers, mono, reverse, the filter, WARP, many hits at once. */
static void testSampler()
{
    TempFolder t;
    t.f.createDirectory();
    const auto sound = [] (double seconds, const std::function<float (int)>& f)
    {
        auto s = std::make_shared<Sampler::Sound>();
        s->audio.setSize (1, (int) (44100 * seconds));
        for (int i = 0; i < s->audio.getNumSamples(); ++i)
            s->audio.setSample (0, i, f (i));
        s->length = s->audio.getNumSamples();
        return std::shared_ptr<const Sampler::Sound> (s);
    };
    const auto level = [&] (double l, double seconds = 1.0) { return sound (seconds, [l] (int) { return (float) l; }); };
    const auto on = [] (int velocity) { return juce::MidiMessage::noteOn (1, 60, (juce::uint8) velocity); };
    struct Player
    {
        Sampler s;
        Player()    { s.prepare (44100); s.setTempo (120, true); }
        juce::AudioBuffer<float> run (double seconds)
        {
            juce::AudioBuffer<float> b (2, (int) (44100 * seconds));
            b.clear();
            for (int at = 0; at < b.getNumSamples(); at += 256)
                s.render (b, at, juce::jmin (256, b.getNumSamples() - at));
            return b;
        }
    };
    const auto step = [] (const juce::AudioBuffer<float>& b)
    {
        float most = 0;
        for (int i = 1; i < b.getNumSamples(); ++i)
            most = juce::jmax (most, std::abs (b.getSample (0, i) - b.getSample (0, i - 1)));
        return most;
    };
    const auto at = [] (const juce::AudioBuffer<float>& b, double seconds) { return b.getSample (0, (int) (44100 * seconds)); };
    {   // together, by strength, in turn
        Player p;
        p.s.setSound (level (0.1), 0);
        p.s.setSound (level (0.2), 1);
        p.s.setSound (level (0.4), 2);
        Sampler::Settings s;
        s.velocity = 0;
        s.layers = 3;
        const auto hit = [&] (int velocity) { p.s.cut(); p.run (0.05); p.s.handle (on (velocity)); return (double) at (p.run (0.1), 0.05); };
        p.s.set (s);
        CHECK (isNear (hit (100), 0.7, 0.01));
        s.more[0].on = false;
        p.s.set (s);
        CHECK (isNear (hit (100), 0.5, 0.01));
        s.more[0].on = true;
        s.play = Sampler::byStrength;
        p.s.set (s);
        CHECK (isNear (hit (20), 0.1, 0.01) && isNear (hit (64), 0.2, 0.01) && isNear (hit (127), 0.4, 0.01));
        s.play = Sampler::inTurn;
        p.s.set (s);
        const auto a = hit (100), b = hit (100), c = hit (100), again = hit (100);
        CHECK (isNear (a + b + c, 0.7, 0.02) && ! isNear (a, b, 0.05) && ! isNear (b, c, 0.05) && isNear (a, again, 0.01));
    }
    {   // backwards, and one side
        Player p;
        p.s.setSound (sound (1, [] (int i) { return (float) i / 44100; }));
        Sampler::Settings s;
        s.velocity = 0;
        s.reverse = true;
        p.s.set (s);
        p.s.handle (on (127));
        const auto b = p.run (0.9);
        CHECK (isNear (at (b, 0.1), 0.9, 0.02) && isNear (at (b, 0.8), 0.2, 0.02));
        p.s.cut();
        p.run (0.05);
        s.pan = -1;
        p.s.set (s);
        p.s.handle (on (127));
        const auto l = p.run (0.1);
        CHECK (l.getMagnitude (0, 0, 4410) > 0.5f && l.getMagnitude (1, 2000, 2000) < 0.01f);
    }
    {   // one hit at a time, and more hits than there is room for: nothing jumps
        Player p;
        const auto slow = sound (2, [] (int i) { return 0.05f * std::sin ((float) i * 0.01f); });
        p.s.setSound (slow);
        Sampler::Settings s;
        s.velocity = 0;
        s.attack = 0.002;
        s.mono = true;
        p.s.set (s);
        for (int i = 0; i < 10; ++i)
        {
            p.s.handle (on (127));
            p.run (0.03);
        }
        CHECK (p.s.getNumVoices() == 1);
        s.mono = false;
        p.s.set (s);
        float most = 0;
        for (int i = 0; i < 40; ++i)
        {
            p.s.handle (on (127));
            most = juce::jmax (most, step (p.run (0.02)));
        }
        std::cout << "40 hits on one pad: largest step " << most << ", voices " << p.s.getNumVoices() << std::endl;
        CHECK (p.s.getNumVoices() <= 32 && most < 0.03f);
    }
    {   // the filter takes the highs, or the lows
        const auto mix = sound (1, [] (int i) { return 0.3f * std::sin ((float) i * 0.01f) + 0.3f * std::sin ((float) i * 1.5f); });
        const auto energy = [&] (double filter)
        {
            Player p;
            p.s.setSound (mix);
            Sampler::Settings s;
            s.velocity = 0;
            s.filter = filter;
            p.s.set (s);
            p.s.handle (on (127));
            const auto b = p.run (0.5);
            double low = 0, high = 0;
            for (int i = 8000; i < 20000; ++i)
            {
                high += std::abs (b.getSample (0, i) - b.getSample (0, i - 2)) / 2;
                low += std::abs (b.getSample (0, i) + b.getSample (0, i - 1) + b.getSample (0, i - 2) + b.getSample (0, i - 3)) / 4;
            }
            return std::pair (low / 12000, high / 12000);
        };
        const auto flat = energy (0), dark = energy (-0.6), thin = energy (0.6);
        CHECK (dark.second < flat.second * 0.3 && dark.first > flat.first * 0.7);
        CHECK (thin.first < flat.first * 0.5 && thin.second > flat.second * 0.7);
    }
    {   // a loop of 100 BPM in a song of 125: four fifths as long, as high as before
        Player p;
        p.s.setSound (sound (2.4, [] (int i) { return 0.5f * std::sin ((float) i * 440 * juce::MathConstants<float>::twoPi / 44100); }));
        Sampler::Settings s;
        s.velocity = 0;
        s.warp = true;
        s.tempo = 100;
        p.s.set (s);
        p.s.setTempo (125, true);
        p.s.handle (on (127));
        const auto b = p.run (2.4);
        int crossings = 0;
        for (int i = 22050; i < 66150; ++i)
            crossings += b.getSample (0, i - 1) < 0 && b.getSample (0, i) >= 0;
        int last = 0;
        for (int i = 0; i < b.getNumSamples(); ++i)
            if (std::abs (b.getSample (0, i)) > 0.1f)
                last = i;
        std::cout << "WARP: " << crossings << " Hz instead of 440, " << last / 44100.0 << " s instead of 1.92" << std::endl;
        CHECK (std::abs (crossings - 440) < 4 && isNear (last / 44100.0, 1.92, 0.03));
    }
    {   // it gets faster and slower by itself: with marks where it does, each beat lies on one of the song, forwards and backwards
        const double beatsAt[] { 0, 0.6, 1.2, 1.7, 2.2, 3.0, 3.8 };         // two at 100, two at 120, two at 75
        const auto clicks = [&] (bool marked, bool reverse, double song)
        {
            Player p;
            p.s.setSound (sound (3.8, [&] (int i)
            {
                for (auto b : beatsAt)
                    if (const auto t = (reverse ? b - i / 44100.0 : i / 44100.0 - b); t >= 0 && t < 0.03)
                        return (float) (0.8 * (1 - t / 0.03) * std::sin (t * 2000 * juce::MathConstants<double>::twoPi));
                return 0.0f;
            }));
            Sampler::Settings s;
            s.velocity = 0;
            s.warp = true;
            s.tempo = 100;
            s.reverse = reverse;
            if (marked)
            {
                s.marks[0] = { 1.2 / 3.8, 120 };
                s.marks[1] = { 2.2 / 3.8, 75 };
                s.numMarks = 2;
            }
            p.s.set (s);
            p.s.setTempo (song, true);
            p.s.handle (on (127));
            const auto b = p.run (6 * 60 / song + 0.3);
            std::vector<double> found;
            int quiet = 100000;
            for (int i = 0; i < b.getNumSamples(); ++i)
                if (std::abs (b.getSample (0, i)) < 0.15f)
                    ++quiet;
                else
                {
                    if (quiet > 44100 * 0.15)
                        found.push_back (i / 44100.0);
                    quiet = 0;
                }
            return found;
        };
        for (const bool back : { false, true })
            for (const double song : { 100.0, 90.0, 140.0 })
            {
                const auto f = clicks (true, back, song);
                CHECK (f.size() >= 5);
                auto most = 0.0;
                for (size_t i = 1; i < f.size(); ++i)
                    most = juce::jmax (most, std::abs (f[i] - f[0] - (double) i * 60 / song));
                std::cout << "WARP with marks" << (back ? ", backwards" : "") << ", song " << song << ": " << f.size() << " beats, at most " << most * 1000 << " ms beside" << std::endl;
                CHECK (most < 0.02);
            }
        const auto f = clicks (false, false, 90);
        CHECK (f.size() >= 5 && std::abs (f[4] - f[0] - 4 * 60 / 90.0) > 0.1);          // without them they do not
    }
    {
        const auto marks = pads::tempoMarksOf ("0.5:90;0.25:120.5;2:100;0.6:1000;what;0.7");
        CHECK (marks.size() == 2 && marks[0].at == 0.25 && marks[0].bpm == 120.5 && marks[1].bpm == 90 && pads::tempoMarksOf (pads::textOf (marks)).size() == 2 && pads::textOf ({}).isEmpty());
    }
}

/** What belongs to the pads in the project: layers, linked pads, playlists, a clip that becomes a sound. */
static void testRack()
{
    Document d;
    const auto edit = [&] (Changes c) { CHECK (! c.empty()); d.apply (tx (std::move (c))); };
    const auto file = [] (const char* c) { return String::repeatedString (c, 64) + ".wav"; };
    String rack;
    edit (edits::addTrack (d, "pads", "Rack 1", &rack));
    edit (edits::samplesToPads (d, rack, 36, { { file ("a"), "Kick" }, { file ("b"), "Snare" }, { file ("c"), "Hat" } }));
    const auto pad = [&] (int note) { const auto all = pads::of (d, rack); return all.count (note) != 0 ? all.at (note)->id : String(); };
    const auto kick = pad (36), snare = pad (37), hat = pad (38);
    const auto titles = [&] (const Document& x, const String& p) { juce::StringArray s; for (auto* l : pads::layersOf (x, p)) s.add (l->str ("title")); return s.joinIntoString (" "); };

    // layers
    edit (edits::addLayer (d, kick, file ("d"), "Click"));
    edit (edits::addLayer (d, kick, file ("e"), "Sub"));
    CHECK (titles (d, kick) == "Kick Click Sub" && d.find (kick)->str ("name") == "Kick");
    {
        auto copy = d;
        copy.apply (tx (edits::copyPad (copy, kick, 50)));
        CHECK (titles (copy, pads::of (copy, rack).at (50)->id) == "Kick Click Sub");
        copy.apply (tx (edits::duplicateTracks (copy, { rack })));
        int threes = 0;
        for (auto* x : copy.tracks())
            threes += pads::isPad (copy, x->id) && pads::layersOf (copy, x->id).size() == 3;
        CHECK (threes == 4);
        // what is taken back is there again, with its layers
        const auto away = tx (edits::deleteTracks (copy, { kick }));
        const auto back = copy.inverseOf (away);
        copy.apply (away);
        CHECK (copy.find (kick) == nullptr);
        copy.apply (tx (back));
        CHECK (titles (copy, kick) == "Kick Click Sub");
    }
    edit (edits::deleteLayer (d, pads::layersOf (d, kick)[0]->id));
    CHECK (titles (d, kick) == "Click Sub" && pads::instrumentOf (d, kick)->str ("sample") == file ("d"));
    for (int i = 0; i < 6; ++i)
        edit (edits::addLayer (d, kick, file ("f"), "More"));
    CHECK (pads::layersOf (d, kick).size() == 8 && edits::addLayer (d, kick, file ("f"), "Too many").empty());
    edit ({ Change::set (pads::layersOf (d, kick)[0]->id, { { "tempoMarks", "0.5:90" } }) });
    CHECK (pads::tempoMarksOf (pads::layersOf (d, kick)[0]->str ("tempoMarks")).size() == 1);
    edit (edits::setSample (d, kick, file ("a"), "Kick"));
    CHECK (titles (d, kick) == "Kick" && pads::layersOf (d, kick)[0]->str ("tempoMarks").isEmpty());

    // one instrument for several
    String synth;
    edit ({ Change::del (pads::instrumentOf (d, kick)->id) });
    edit (edits::addInsert (d, kick, PluginRef { 1, "Synth", true }.toString(), &synth));
    edit (edits::linkPads (d, { snare, hat }, kick));
    CHECK (pads::hostOf (d, snare)->id == kick && pads::linkedTo (d, kick).size() == 2 && pads::instrumentOf (d, snare) == nullptr);
    CHECK (d.find (snare)->num ("padKey") == 61 && d.find (hat)->num ("padKey") == 62);
    edit ({ Change::set (snare, { { "padKey", 69 } }) });
    {
        const auto m = pads::forPad (std::map<int, int> { { 36, 60 }, { 37, 69 } }, false, juce::MidiMessage::noteOn (1, 37, (juce::uint8) 90));
        CHECK (m.size() == 1 && m[0].getNoteNumber() == 69 && pads::forPad (std::map<int, int> { { 36, 60 } }, false, juce::MidiMessage::noteOn (1, 40, (juce::uint8) 90)).empty());
    }
    edit (edits::linkPads (d, { hat }, {}));
    CHECK (pads::hostOf (d, hat) == nullptr && pads::linkedTo (d, kick).size() == 1 && d.find (hat)->num ("padKey") == 60);
    {
        auto copy = d;
        copy.apply (tx (edits::duplicateTracks (copy, { rack })));
        for (auto* x : copy.tracks())
            if (pads::isPad (copy, x->id) && x->str ("from").isNotEmpty())
                CHECK (pads::hostOf (copy, x->id) != nullptr && pads::rackOf (copy, pads::hostOf (copy, x->id)->id) == pads::rackOf (copy, x->id));
        copy.apply (tx (edits::deleteTracks (copy, { kick })));
        CHECK (pads::hostOf (copy, snare) == nullptr);
    }

    // its own sound as audio: each take on a playlist, and the live one stays as it is
    edit (edits::addTakes (d, hat, file ("9"), 2, { { 1, 0, 2 } }));
    CHECK (d.playlistsOf (hat).size() == 2 && ! d.activePlaylist (hat)->flag ("live") && d.activePlaylist (hat)->str ("name") == "Hat.01");
    CHECK (d.childrenOfType (d.activePlaylist (hat)->id, "audio").size() == 1);
    String live;
    for (auto* p : d.playlistsOf (hat))
        if (p->flag ("live"))
            live = p->id;
    CHECK (edits::deletePlaylist (d, live).empty());
    const auto take = d.childrenOfType (d.activePlaylist (hat)->id, "audio")[0]->id;
    edit (edits::activatePlaylist (d, live));
    CHECK (d.activePlaylist (hat)->id == live && d.find (take) != nullptr);

    // a clip becomes the sound of a pad, exactly what it plays
    edit ({ Change::set (take, { { "offset", 0.5 }, { "length", 1 } }) });
    edit (edits::clipOnPad (d, rack, 48, take, 2));
    const auto fresh = pads::instrumentOf (d, pad (48));
    const auto value = [&] (int k) { return Effect::find (pads::sampler)->knobs[(size_t) k].toValue (fresh->num (("p" + String (k)).toRawUTF8())); };
    CHECK (fresh->str ("sample") == file ("9") && isNear (value (SamplerKnob::start), 25, 0.01) && isNear (value (SamplerKnob::end), 75, 0.01));

    // a loop in pieces, as a clip
    edit (edits::clipOfHits (d, rack, 4, { { 36, 0, 0.25, 100 }, { 37, 0.5, 0.25, 80 } }, "Loop", 1));
    auto* clip = d.childrenOfType (rack, "midi").back();
    auto notes = d.childrenOfType (clip->id, "note");
    std::sort (notes.begin(), notes.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    CHECK (isNear (clip->num ("length"), 2) && notes.size() == 2 && isNear (notes[1]->num ("start"), 1) && notes[1]->num ("pitch") == 37);

    // the whole thing in a file of its own, and back
    Document again;
    CHECK (Document::fromVar (juce::JSON::parse (juce::JSON::toString (d.toVar())), again) && juce::JSON::toString (again.toVar()) == juce::JSON::toString (d.toVar()));
}

/** Markers with a tempo of their own. */
static void testTempoMarkers()
{
    Document d;
    d.apply (tx ({ Change::set (Document::projectId, { { "bpm", 120 } }), Change::add ("a", "marker", { { "start", 0 }, { "name", "A" } }), Change::add ("b", "marker", { { "start", 8 }, { "name", "B" }, { "bpm", 60 } }),
                   Change::add ("c", "marker", { { "start", 12 }, { "name", "C" } }), Change::add ("e", "marker", { { "start", 16 }, { "name", "E" }, { "bpm", 240 } }) }));
    CHECK (isNear (edits::beatsToSeconds (d, 8), 4) && isNear (edits::beatsToSeconds (d, 16), 12) && isNear (edits::beatsToSeconds (d, 20), 13));
    CHECK (isNear (edits::secondsToBeats (d, 13), 20) && isNear (d.tempo().bpmAt (7.99), 120) && isNear (d.tempo().bpmAt (8), 60) && isNear (d.tempo().bpmAt (14), 60));
    d.apply (tx ({ Change::set ("b", { { "start", 4 } }) }));
    CHECK (isNear (edits::beatsToSeconds (d, 8), 6));
    d.apply (tx ({ Change::set ("b", { { "bpm", 0 } }) }));
    CHECK (isNear (edits::beatsToSeconds (d, 16), 8) && d.tempoMarkers().size() == 1);
    d.apply (tx ({ Change::del ("e") }));
    CHECK (isNear (edits::beatsToSeconds (d, 20), 10));
    // over a curve that is there already
    d.apply (tx ({ Change::add ("p", "tempo", { { "start", 0 }, { "bpm", 120 }, { "hold", true } }), Change::add ("q", "tempo", { { "start", 16 }, { "bpm", 90 }, { "hold", true } }), Change::set ("b", { { "bpm", 60 } }) }));
    CHECK (isNear (d.tempo().bpmAt (2), 120) && isNear (d.tempo().bpmAt (5), 60) && isNear (d.tempo().bpmAt (17), 90));
}

/** Through the engine: the sound of a pad as audio lies where it was played, and a held pad repeats in time. */
static void testCatch()
{
    TempFolder t;
    t.f.createDirectory();
    const auto click = t.f.getChildFile ("click.wav");
    {
        juce::AudioBuffer<float> b (1, 4800);
        for (int i = 0; i < 4800; ++i)
            b.setSample (0, i, 0.8f * std::exp (-(float) i / 400));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (click), 48000, 1, 24, {}, 0));
        w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    }
    Document d;
    String rack;
    d.apply (tx (edits::addTrack (d, "pads", "Rack 1", &rack)));
    d.apply (tx (edits::samplesToPads (d, rack, 36, { { String::repeatedString ("a", 64) + ".wav", "Click" } })));
    const auto pad = pads::of (d, rack).at (36)->id;
    Changes notes { Change::add ("clip", "midi", { { "parent", rack }, { "start", 0 }, { "length", 8 } }) };
    for (double beat : { 1.0, 2.5, 4.0 })
        notes.push_back (Change::add (newId(), "note", { { "parent", "clip" }, { "pitch", 36 }, { "velocity", 127 }, { "start", beat }, { "length", 0.25 } }));
    d.apply (tx (notes));

    EngineBridge e ([&] (const String&) { return click; }, false);
    e.setRecordingFolder (t.f);
    std::vector<EngineBridge::Recording> got;
    e.onRecorded = [&] (auto r) { got.insert (got.end(), r.begin(), r.end()); };
    juce::AudioBuffer<float> io (2, 480);
    juce::MidiBuffer midi;
    std::vector<float> heard;
    const auto run = [&] (double seconds)
    {
        const auto start = monotonicMs();
        for (int i = 0; i < (int) (seconds * 100); ++i)
        {
            while (monotonicMs() - start < i * 10)
                juce::Thread::sleep (1);
            io.clear();
            e.process (io, midi, 48000, 0);
            heard.insert (heard.end(), io.getReadPointer (0), io.getReadPointer (0) + 480);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
        }
    };
    const auto hits = [] (const float* x, size_t n)
    {
        std::vector<double> out;
        for (size_t i = 1; i < n; ++i)
            if (std::abs (x[i]) > 0.1f && (out.empty() || (double) i - out.back() > 2000))
                out.push_back ((double) i);
        return out;
    };
    run (0.1);
    e.sync (d);
    run (0.5);
    e.setInputs ({ { rack, { EngineBridge::computerKeys, 0, true, false, false } } });
    e.setCaught ({ pad });
    run (0.3);
    CHECK (e.record (0));
    run (3);
    e.stop();
    run (0.3);
    const EngineBridge::Recording* mine = nullptr;
    for (auto& r : got)
        if (r.track == pad)
            mine = &r;
    CHECK (mine != nullptr && ! mine->takes.empty());
    if (mine != nullptr && ! mine->takes.empty())
    {
        const auto wav = readWav (mine->file);
        const auto there = hits (wav.getReadPointer (0), (size_t) wav.getNumSamples());
        CHECK (there.size() == 3);
        auto& take = mine->takes[0];
        for (size_t i = 0; i < juce::jmin ((size_t) 3, there.size()); ++i)
        {
            const double at = take.start + there[i] / 48000 - take.offset, wanted = std::array { 0.5, 1.25, 2.0 }[i];
            if (std::abs (at - wanted) > 0.002)
                { std::cout << "caught at " << at << " s instead of " << wanted << std::endl; CHECK (false); }
        }
    }

    // held: again and again, as long as it is held. 120 BPM, sixteenths: every 6000 samples
    // Each pad with its own step, and one without
    d.apply (tx (edits::samplesToPads (d, rack, 37, { { String::repeatedString ("b", 64) + ".wav", "Two" }, { String::repeatedString ("c", 64) + ".wav", "Three" } })));
    const auto there = pads::of (d, rack);
    d.apply (tx ({ Change::set (pad, { { "repeat", true } }), Change::set (there.at (37)->id, { { "repeat", true }, { "repeatStep", 0.5 } }) }));
    e.sync (d);
    run (0.3);
    const auto press = [&] (int note, bool keys, int distance)
    {
        heard.clear();
        const auto send = [&] (const juce::MidiMessage& m)
        {
            if (keys)   e.playKeys (m);
            else        e.playHeld (rack, m);
        };
        send (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100));
        run (1.0);
        send (juce::MidiMessage::noteOff (1, note));
        const auto until = heard.size();
        run (0.5);
        const auto all = hits (heard.data(), heard.size());
        if (distance == 0)
        {
            CHECK (all.size() == 1);
            return;
        }
        const int wanted = 48000 / distance;
        CHECK ((int) all.size() >= wanted - 1 && (int) all.size() <= wanted + 1 && all.back() < (double) until + 2000);
        for (size_t i = 1; i < all.size(); ++i)
            if (std::abs (all[i] - all[i - 1] - distance) > (i == 1 ? 240 : 30))       // the first one came when somebody pressed
                { std::cout << "repeated after " << all[i] - all[i - 1] << " samples instead of " << distance << std::endl; CHECK (false); }
    };
    // by mouse, and from a keyboard with input monitoring, which has to be heard as well
    e.setInputs ({ { rack, { EngineBridge::computerKeys, 0, false, true, false } } });
    run (0.2);
    for (const bool keys : { false, true })
    {
        press (36, keys, 6000);
        press (37, keys, 12000);
        press (38, keys, 0);
    }
}

/** A kind of devices with one that works, one that never comes back and one that crashes. */
struct BadCards : juce::AudioIODeviceType
{
    BadCards() : AudioIODeviceType ("Bad cards") {}
    void scanForDevices() override                                  {}
    juce::StringArray getDeviceNames (bool) const override          { return { "Good", "Hangs", "Crashes" }; }
    int getDefaultDeviceIndex (bool) const override                 { return 0; }
    int getIndexOfDevice (juce::AudioIODevice*, bool) const override    { return 0; }
    bool hasSeparateInputsAndOutputs() const override               { return true; }
    struct Card : PaperCard
    {
        String open (const juce::BigInteger& i, const juce::BigInteger& o, double r, int b) override
        {
            if (kind == "Hangs")        juce::Thread::sleep (60000);
            if (kind == "Crashes")      std::abort();
            return PaperCard::open (i, o, r, b);
        }
        String kind;
    };
    juce::AudioIODevice* createDevice (const String& out, const String& in) override
    {
        auto* c = new Card();
        c->kind = out == "Good" || out.isEmpty() ? in : out;
        ++made;
        return c;
    }
    static int made;
};
int BadCards::made = 0;

static void testDeviceGuard()
{
    TempFolder t;
    auto& guard = DeviceGuard::get();
    const auto file = t.f.getChildFile ("devices.json");
    CHECK (guard.remember (file).empty());
    const juce::ScopedValueSetter<int> hurry (DeviceGuard::patience, 1500);
    const auto type = DeviceGuard::wrap (std::make_unique<BadCards>(), true);
    type->scanForDevices();
    CHECK (type->getDeviceNames (false).size() == 3);
    const auto opens = [&] (const char* out, const char* in)
    {
        const std::unique_ptr<juce::AudioIODevice> d (type->createDevice (out, in));
        juce::BigInteger two;
        two.setRange (0, 2, true);
        return d != nullptr && d->open ({}, two, 48000, 256).isEmpty() && d->isOpen();
    };
    CHECK (opens ("Good", "Good"));
    CHECK (guard.leftOut().empty());
    const auto before = BadCards::made;
    CHECK (! opens ("Good", "Hangs"));
    CHECK (guard.leftOut().size() == 1 && guard.isLeftOut ({ "Bad cards", {}, "Hangs" }) && ! guard.isLeftOut ({ "Bad cards", "Good", {} }));
    CHECK (! opens ("Crashes", "Good"));
    CHECK (guard.leftOut().size() == 2 && BadCards::made == before);        // never touched here
    const auto since = monotonicMs();
    CHECK (! opens ("Crashes", ""));
    CHECK (monotonicMs() - since < 200);        // known by now
    CHECK (opens ("Good", ""));

    // the next start knows it, and after "retry" they are tried again
    CHECK (guard.remember (file).empty() && guard.leftOut().size() == 2);
    guard.retry();
    CHECK (guard.leftOut().empty() && guard.remember (file).empty() && guard.leftOut().empty());

    // the program did not come back from opening one, or from listing them
    file.replaceWithText (R"({"leftOut":[],"opening":{"type":"ASIO","out":"Card","in":"Card"}})");
    auto fresh = guard.remember (file);
    CHECK (fresh.size() == 1 && fresh[0].name == "Card" && guard.isLeftOut ({ "ASIO", "Card", "Card" }));
    CHECK (guard.remember (file).empty() && guard.leftOut().size() == 1);
    file.replaceWithText (R"({"opening":{"type":"Bad cards","out":"","in":""}})");
    fresh = guard.remember (file);
    CHECK (fresh.size() == 1 && fresh[0].name.isEmpty());
    type->scanForDevices();
    CHECK (type->getDeviceNames (false).isEmpty() && ! opens ("Good", ""));
    guard.retry();
    guard.remember ({});
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juce;
    if (juce::StringArray args (argv + 1, argc - 1); PluginLibrary::runScanner (args) || (DeviceGuard::more = [] (auto& all) { all.add (new BadCards()); }, CarryOver::runHelper (args)) || DeviceGuard::runHelper (args))
        std::_Exit (0);
    const String only = argc > 1 ? argv[1] : "";
    const std::pair<const char*, void (*)()> suites[] { { "document", testDocument }, { "midi", testMidi }, { "editing", testEditing }, { "devices", testDevices }, { "pictures", testPictures }, { "keys", testKeys }, { "copying", testCopying }, { "clipeq", testClipEq }, { "warp", testWarp }, { "controls", testControls }, { "livekeys", testLiveKeys }, { "midisetup", testMidiSetup }, { "setup", testSetup }, { "deviceguard", testDeviceGuard }, { "pieces", testPieces }, { "ownversion", testOwnVersion }, { "pads", testPads }, { "sidechain", testSidechain }, { "show", testShow }, { "dawproject", testDawProject }, { "routing", testRouting }, { "groups", testGroups }, { "mixing", testMixing }, { "render", testRender }, { "splitting", testSplitting }, { "takingover", testTakingOver }, { "click", testClick }, { "history", testHistory }, { "regions", testRegions }, { "oldprojects", testOldProjects }, { "colours", testTrackColours }, { "actions", testActions }, { "conflicts", testConflicts }, { "reaper", testReaper }, { "reaperplugins", testReaperPlugins }, { "ableton", testAbleton }, { "studioone", testStudioOne }, { "protools", testProTools }, { "flstudio", testFlStudio }, { "folder", testFolder }, { "playlists", testPlaylists },
                                                         { "network", testNetwork }, { "connecting", testConnecting }, { "internet", testInternet }, { "together", testTogether }, { "files", testFiles }, { "passing", testPassing }, { "lossless", testLossless }, { "names", testNames }, { "touch", testTouch }, { "voice", testVoice }, { "video", testVideo }, { "sound", testSound }, { "cleaner", testCleaner }, { "live", testLive }, { "engine", testEngine }, { "automation", testAutomation }, { "freeze", testFreeze }, { "aaf", testAaf }, { "ahead", testAhead }, { "external", testExternal }, { "fades", testFades }, { "library", testLibrary }, { "neurorack", testNeuroRack }, { "sampler", testSampler }, { "rack", testRack }, { "tempomarkers", testTempoMarkers }, { "catch", testCatch }, { "waves", testWaves }, { "recording", testRecording }, { "listening", testListening }, { "loops", testLoops }, { "tempo", testTempo }, { "pencil", testPencil }, { "assistant", testAssistant }, { "mcp", testMcp }, { "claudecode", testClaudeCode }, { "clicks", testClicks }, { "ara", testAra }, { "reaperreal", testReaperReal }, { "carryover", testCarryOver }, { "plugins", testPlugins } };
    for (auto& [name, run] : suites)
        if (only.isEmpty() || only == name)
        {
            const auto before = failures;
            const auto start = monotonicMs();
            run();
            std::cout << name << (failures == before ? ": ok" : ": FAILED") << " (" << juce::roundToInt (monotonicMs() - start) << " ms)" << std::endl;
        }
    std::cout << checks << " checks, " << failures << " failed" << std::endl;
    return failures == 0 ? 0 : 1;
}
