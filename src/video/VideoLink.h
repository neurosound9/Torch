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
    /** What I look like, small. */
    juce::Image getPreview() const;

private:
    const ServerAddress address;
    const juce::String name;
    std::atomic<int> person;
    const std::unique_ptr<VideoSource> source;

    mutable std::mutex lock;        // guards everything down to "flight"
    std::shared_ptr<FrameSocket> socket;
    juce::Image preview;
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
