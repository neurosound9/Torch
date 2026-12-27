#pragma once
#include <juce_graphics/juce_graphics.h>
#include <memory>
#include <vector>

namespace nd
{
/** A camera or a screen. */
class VideoSource
{
public:
    struct Choice
    {
        juce::String id, name;
        bool isScreen = false;
    };
    /** Only asks what there is, and opens nothing. On the message thread. */
    static std::vector<Choice> available();
    /** nullptr with a reason for people. On the message thread, and there it has to be deleted too. */
    static std::unique_ptr<VideoSource> open (const juce::String& id, juce::String& problem);
    /** Something that moves, for the tests. */
    static std::unique_ptr<VideoSource> testPicture (int width, int height, bool isScreen);

    virtual ~VideoSource() = default;
    /** The newest picture, on any one thread. False if there is none since the last one. */
    virtual bool grab (juce::Image&) = 0;

    Choice choice;
};
} // namespace nd
