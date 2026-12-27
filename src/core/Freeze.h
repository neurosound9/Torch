#pragma once
#include "Document.h"

/** The finished sound of a track, for people who do not have one of its plugins.

    Somebody who has them renders the track, and the track then names that file ("frozen").
    It is made before volume, pan and mute, so those still work. Two keys say what the file
    was made from: when the clips have changed since, it is of no use any more; when only the
    plugins have, it is out of date but still closer than the track without them.
*/
namespace nd::freeze
{
/** A project that holds nothing but this track, as it sounds before its volume and pan. */
Document only (const Document&, const String& trackId);

/** The clips, notes and tempo. */
String clipsKey (const Document&, const String& trackId);
/** Those, and the plugins with their settings and automation. */
String soundKey (const Document&, const String& trackId);

/** The first track with "freeze" on that these changes would alter the sound of, before its volume and pan. */
String frozenTrackOf (const Document&, const Changes&);

/** What to write on the track when the file is ready. */
Change result (const Document& madeFrom, const String& trackId, const String& file, double seconds);
} // namespace nd::freeze
