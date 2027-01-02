#pragma once
#include "../net/FileSync.h"
#include "../net/InFlight.h"
#include "VideoCodec.h"
#include "VideoSource.h"

/** Video for everybody in the session. It takes what the voices and the edits leave: every picture is answered, and as soon as the
    answers come late there are fewer and smaller pictures. Nothing of it is kept.

    A frame on the wire: [u8 1 = can be understood alone][u32 number][H.264]. The server passes it on to those who watch. */
namespace nd
{
constexpr int videosEach = 2;
constexpr size_t videoHead = 5;

/** What the sender chose, 0: as the line and the computer allow. Whoever watches sees the same. Less is sent all the same if there is no room for it. */
struct VideoQuality
{
    int height = 0, fps = 0;
    bool operator== (const VideoQuality&) const = default;
};
/** What is sent at a rate. "cost": ms of work for a million pixels, 0: not known yet. "now": what is sent so far, so that it does not go to and fro. */
struct VideoStep
{
    int width = 0, height = 0;
    double fps = 0;
    bool operator== (const VideoStep&) const = default;
    /** Bits in a second that it takes to look well. */
    double needs() const            { return 0.06 * width * height * fps; }
};
VideoStep videoStepFor (bool isScreen, const VideoQuality&, int rate, double cost, const VideoStep& now);

/** What I show. It is taken even while nobody watches, so that I see myself. */
class VideoSender
{
public:
    /** "slot": 1 or 2. */
    VideoSender (ServerAddress, juce::String userName, int me, int slot, std::unique_ptr<VideoSource>);
    ~VideoSender();

    const VideoSource::Choice& choice() const       { return source->choice; }
    const int slot;

    bool isConnected() const        { return online; }
    /** My number can be another one after the connection broke. */
    void setPerson (int);
    int getWatching() const         { return watching; }
    int getRate() const             { return rate; }            ///< bits in a second it aims for
    int getSent() const             { return sent; }            ///< pictures
    /** What I look like, not larger than this. As long as it is asked for, it is as smooth as for the others. */
    juce::Image getPreview (int width = 640, int height = 360) const;
    void setQuality (const VideoQuality&);
    VideoQuality getQuality() const;
    /** What is sent now. */
    VideoStep getStep() const;

private:
    const ServerAddress address;
    const juce::String name;
    std::atomic<int> person;
    const std::unique_ptr<VideoSource> source;

    mutable std::mutex lock;        // guards everything down to "flight"
    std::shared_ptr<FrameSocket> socket;
    juce::Image preview;
    VideoQuality quality;
    VideoStep step;
    mutable juce::Point<int> previewSize { 640, 360 };
    mutable double previewAsked = -1.0e9;
    InFlight flight;

    std::atomic<bool> online { false }, stop { false }, wantsKey { false }, slowThere { false };
    std::atomic<int> watching { 0 }, rate { 0 }, sent { 0 };
    juce::WaitableEvent wake;
    std::thread network, pictures;

    void talk();
    void session();
    void show();
};

/** What somebody else shows. */
class VideoWatcher
{
public:
    VideoWatcher (ServerAddress, juce::String userName, int me, int person, int slot);
    ~VideoWatcher();

    /** How large it is on the screen, in real pixels: it is not made larger than that. */
    void setWanted (int width, int height)          { wantedWidth = width; wantedHeight = height; }
    juce::Image getImage() const;
    /** Goes up with every picture. */
    int getCount() const            { return count; }
    /** ms since the last sign of life of the one who sends. */
    bool isConnected() const        { return online; }

    /** For the tests: takes this long to look at each picture. */
    static std::atomic<int> slowness;

private:
    const ServerAddress address;
    const juce::String name;
    const int me, person, slot;
    mutable std::mutex lock;
    std::shared_ptr<FrameSocket> socket;
    juce::Image newest;
    std::atomic<int> count { 0 }, wantedWidth { 640 }, wantedHeight { 360 };
    std::atomic<bool> online { false }, stop { false };
    juce::WaitableEvent wake;
    std::thread network;

    void session();
};
} // namespace nd
