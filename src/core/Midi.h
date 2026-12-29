#pragma once
#include "Edits.h"
#include <juce_audio_basics/juce_audio_basics.h>

/** What can be done with notes and controllers, apart from drawing them. */
namespace nd::midi
{
// ---- controllers. The key says which: "64" is the sustain pedal, then there are "bend" and "pressure"
std::optional<edits::PlayedControl> controlOf (const juce::MidiMessage&, double beat);
juce::MidiMessage messageOf (const String& key, double value, int channel);
/** What it is before the first value: the middle for the bend, full volume and expression, otherwise nothing. */
double restOf (const String& key);
String controlName (const String& key);
/** The ones that are offered first. */
const juce::StringArray& usualControls();

// ---- quantising
struct Quantise
{
    double step = 0.25;                     ///< beats
    double strength = 1, swing = 0;         ///< 0 to 1. A full swing plays every second step as a triplet does
    bool starts = true, ends = false;
    bool operator== (const Quantise&) const = default;
};
struct Grid { const char* name; double step; };
/** 1/4 to 1/64, each also as triplets and dotted. */
const std::vector<Grid>& grids();
/** The nearest line of the grid, which begins with the song. */
double nearest (double beat, const Quantise&);
/** Always from the timing that was played, so doing it twice with other settings does not add up. */
Changes quantise (const Document&, const std::vector<String>& notes, const Quantise&);
/** Before it reaches the document. The played timing is kept there too. */
void quantise (std::vector<edits::PlayedNote>&, const Quantise&);
Changes restoreTiming (const Document&, const std::vector<String>& notes);

// ---- repeats. Each note knows how far apart its own are, and a repeat knows which note it belongs to
/** 1/4 to 1/64 and their triplets. */
const std::vector<Grid>& retrigSizes();
/** The note itself, or the one that a repeat belongs to. */
const Entity* retrigSource (const Document&, const String& note);
/** 0: off. Repeats that are there already move to the new distance, or stay as ordinary notes. */
Changes setRetrig (const Document&, const std::vector<String>& notes, double step);
/** One repeat more behind a note (by > 0), or the last one goes. A note that is longer than the step is shortened to it, and is as long
    as before once its last repeat has gone. Nothing if the note has no retrig, or at the end of its clip. */
Changes roll (const Document&, const String& note, int by);

// ---- other things
Changes transpose (const Document&, const std::vector<String>& notes, int semitones);
/** To the next note of the scale up (1) or down (-1), all of them or none. */
Changes stepInScale (const Document&, const std::vector<String>& notes, int by, int root, int scale);
/** Each note lasts up to the next one. */
Changes legato (const Document&, const std::vector<String>& notes);
/** Small random differences: up to "time" beats and "velocity" steps to each side. */
Changes humanise (const Document&, const std::vector<String>& notes, double time, double velocity, juce::Random&);
/** All notes of these clips. */
std::vector<String> notesIn (const Document&, const std::set<String>& clips);

/** One value over a stretch of a clip, drawn by hand: what was there goes. The value after it stays what it was. */
Changes writeControl (const Document&, const String& clip, const String& key, const std::vector<draw::Dot>& drawn);

// ---- names
const juce::StringArray& scaleNames();      ///< the first one is no scale at all
bool isInScale (int pitch, int root, int scale);
} // namespace nd::midi
