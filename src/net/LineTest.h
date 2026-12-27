#pragma once
#include "Invite.h"

/** What the line between a guest and the host can do when nothing holds it back, and what files get of it. */
namespace nd::lineTest
{
struct Result
{
    bool ok = false;
    double ms = 0;                          ///< the way there and back, at best
    double down = 0, up = 0;                ///< bytes in a second, to this computer and from it
    double filesDown = 0, filesUp = 0;      ///< the same for a file, sent in the way files are sent

    juce::var toVar() const;
    static Result fromVar (const juce::var&);
};

/** From the guest's side. Takes about 15 seconds. */
Result run (const ServerAddress&, const std::function<bool()>& goOn);

/** The host's side. Nothing if the message is not one of these, otherwise whether the connection can still be used. */
std::optional<bool> answer (FrameSocket&, const juce::var& message, const std::function<bool()>& goOn);
} // namespace nd::lineTest
