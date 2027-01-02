#pragma once
#include "../core/Document.h"
#include "../core/Loop.h"
#include <functional>
#include <optional>

/** What a neural network can do in the program: a short list of tools with plain arguments.

    A small model on somebody's own computer has to get along with them. So tracks and plugins are given by
    name or number, places by bar, and whatever comes as a text instead of a number is understood as well.
    Every answer says in words what happened, or why nothing did.
*/
namespace nd::ai
{
/** The program, as far as the tools need more than the document. */
struct Desk
{
    virtual ~Desk() = default;

    /** A new request begins. */
    virtual void begin() {}
    virtual const Document& doc() const = 0;
    /** Everything during one request is one step for undo. */
    /** Says why it could not, or nothing. A frozen track, for instance, stays as it is. */
    virtual String perform (Changes) = 0;
    virtual void undo() = 0;

    struct Now
    {
        double beat = 0;
        bool playing = false, recording = false, click = false;
        Loop loop;
        String track;                       ///< the selected one
        std::set<String> clips;             ///< the selected ones
        std::set<String> solo, armed;
    };
    virtual Now now() const = 0;

    virtual void play() = 0;
    virtual void stop() = 0;
    virtual void record() = 0;              ///< begins or ends it
    virtual void locate (double beat) = 0;
    virtual void setLoop (const Loop&) = 0;
    virtual void setClick (bool) = 0;
    virtual void setSolo (const String& track, bool) = 0;
    virtual void setArmed (const String& track, bool) = 0;
    /** Not while somebody records. */
    virtual bool canChangeTempo() = 0;

    /** Everything that can be put into a slot: the "effect" of an insert and its name. */
    struct Plugin { String effect, name, maker, kind; };
    virtual std::vector<Plugin> plugins() const = 0;
    struct Knob { String key, name, text; };
    virtual std::vector<Knob> knobs (const String& insert) const = 0;
    /** The place of the knob, 0..1, that shows this text. */
    virtual std::optional<double> placeOf (const String& insert, const String& key, const String& text) const = 0;
    virtual String textOf (const String& insert, const String& key, double place) const = 0;

    /** What the menus offer. */
    virtual juce::StringArray menu() const = 0;
    virtual bool choose (const String& menuItem) = 0;
    /** What cannot be taken back. The person is asked first, by the program. */
    virtual bool asksFirst (const String&) const            { return false; }
    /** The same with the menu they are in and their keys. */
    virtual juce::StringArray menuPlaces() const            { return menu(); }

    /** Tracks, clips, or a stretch of tracks in beats. Whatever is empty is left as it is. */
    virtual void select (const std::vector<String>& /*tracks*/, const std::set<String>& /*clips*/, juce::Range<double> /*beats*/) {}
    virtual bool openPlugin (const String& /*insert*/)      { return false; }
    virtual String freeze (const std::vector<String>&, bool)    { return "it can't be frozen here"; }
    virtual void hide (const std::vector<String>&, bool)    {}
    virtual String splitToMono (const std::vector<String>&) { return "it can't be split here"; }
    /** The notes of clips, onto a grid of this many beats. */
    virtual String quantise (const std::set<String>& /*clips*/, double /*grid*/)  { return "it can't be quantised here"; }
    struct Render { juce::Range<double> beats; String format; bool plugins = true; std::vector<String> tracks; };
    /** Into the folder for renders: the mix, or a file for each of the tracks. It goes on after this. Says what went wrong, or nothing. */
    virtual String render (const Render&)                   { return "it can't be rendered here"; }
    /** How loud these are, and with "spectrum" where their energy lies. It takes as long as a render and leaves no file behind. Says what went wrong, or nothing. */
    virtual String measure (const Render&, bool /*spectrum*/)   { return "it can't be measured here"; }
    virtual void chat (const String&)                       {}
    /** Something that a tool has begun still goes on, such as loading sounds. */
    virtual bool isBusy() const                             { return false; }
    /** What came of it after the tool had answered. Asking takes it away. */
    struct After { String trouble, news; };
    virtual After takeAfter()                               { return {}; }
    /** Files of this computer onto the pads of a Rack. It goes on for a while after this, see isBusy(). Says what went wrong, or nothing. */
    struct PadFile { int note = 0; juce::File file; bool chokes = false; };
    virtual String loadPads (const String& /*rack*/, const std::vector<PadFile>&)  { return "sounds can't be loaded here"; }

    /** Tracks with an instrument, effects and settings that somebody has kept. Each of these goes on after it, and says what went wrong, or nothing. */
    virtual juce::StringArray templates() const             { return {}; }
    virtual String addTemplate (const String& /*one of them*/, const String& /*name of the track, or nothing*/)    { return "there are no templates here"; }
    virtual String saveTemplate (const String& /*track*/, const String& /*name*/)       { return "templates can't be kept here"; }
    /** Onto an audio track, or a new one without it. "bpm": the tempo it was made for, if it is to follow the song. */
    virtual String addAudio (const juce::File&, const String& /*track*/, double /*beat*/, double /*bpm*/)  { return "audio can't be added here"; }

    /** The other projects on this computer, the last one first. */
    struct Project { String title, when; juce::File file; };
    virtual std::vector<Project> projects() const           { return {}; }
    /** One of them, and what was said to the assistant in it. */
    virtual bool read (const Project&, Document&, String& /*said*/)     { return false; }
};

/** As the "tools" of a chat request. */
var tools (const Desk&, bool otherProjects = false);
bool isTool (const String& name);
/** Does it. The answer is for the model; it begins with "ERROR" if nothing was done. */
String run (Desk&, const String& tool, const var& arguments);
/** What "create a track" means: in many languages the word for it also means a whole song. */
extern const char* const emptyTrack;
/** Whether a path leads to a file on this computer. One that leads to another computer is not even to be looked at: Windows would
    introduce itself there with the name and the scrambled password of the person. Only what surely stays here is let through. */
bool staysHere (const String& path, bool onWindows);
/** The answer once the desk is not busy any more. */
String answerAfter (Desk&, const String& answer);

/** Where a knob shows this, from 0 to 1: "-18", "1.2 kHz" or "Saw". Nothing if it never does, or not nearly. */
std::optional<double> placeFor (const String& wanted, const std::function<String (double)>& textAt);

/** What the model is told before anything else. */
String instructions (const Desk&, bool strong = false, bool othersAreSwitchedOff = false);
/** Whether an answer asks for something, instead of saying that it is done. */
bool isQuestion (const String& answer);
/** Whether it asks which kind of music this is to be. TORCH's assistant has no need to know. */
bool asksForGenre (const String& answer);
/** The song as it is now, short enough for a small model. Tracks after the first "most" are only named. */
String describe (const Document&, const Desk::Now&, int most = 48);
inline String describe (const Desk& d)      { return describe (d.doc(), d.now()); }
} // namespace nd::ai
