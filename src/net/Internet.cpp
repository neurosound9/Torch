#include "Internet.h"
#include <juce_cryptography/juce_cryptography.h>
#include <chrono>
#include <thread>

namespace nd
{
using juce::String;
using juce::StringArray;

StringArray LinkProgram::hostOptions, LinkProgram::joinOptions;

namespace
{
/** The TorchLink that this program carries. */
struct Carried
{
    std::mutex lock;
    const void* zip = nullptr;
    size_t size = 0;
    juce::File folder, ready;

    juce::File get()
    {
        const std::lock_guard<std::mutex> l (lock);
        if (zip == nullptr || ready.existsAsFile())
            return ready;
        // another version of Torch has another one, and both may be running
        const auto name = "TORCHLink-" + juce::SHA256 (zip, size).toHexString().substring (0, 12);
        juce::MemoryInputStream packed (zip, size, false);
        juce::ZipFile archive (packed);
        juce::MemoryBlock content;
        if (const std::unique_ptr<juce::InputStream> in (archive.createStreamForEntry (0)); in == nullptr || in->readIntoMemoryBlock (content) == 0)
            return {};
       #if JUCE_WINDOWS
        const auto file = folder.getChildFile (name + ".exe");
       #else
        const auto file = folder.getChildFile (name);
       #endif
        juce::MemoryBlock there;
        if (! (file.getSize() == (juce::int64) content.getSize() && file.loadFileAsData (there) && there == content))
        {
            folder.createDirectory();
            if (! file.replaceWithData (content.getData(), content.getSize()))
                return {};
        }
        file.setExecutePermission (true);
        return ready = file;
    }
};

Carried& carried()
{
    static Carried c;
    return c;
}
} // namespace

void LinkProgram::carry (const void* zip, size_t size, const juce::File& folder)
{
    auto& c = carried();
    const std::lock_guard<std::mutex> l (c.lock);
    c.zip = zip;
    c.size = size;
    c.folder = folder;
    c.ready = juce::File();
}

juce::File LinkProgram::fromInside()        { return carried().get(); }

static juce::File program()
{
   #if JUCE_WINDOWS
    const String name ("TORCHLink.exe");
   #else
    const String name ("TORCHLink");
   #endif
    if (const auto elsewhere = juce::SystemStats::getEnvironmentVariable ("TORCH_LINK", {}); elsewhere.isNotEmpty())
        return juce::File (elsewhere);
    if (const auto beside = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile (name); beside.existsAsFile())
        return beside;
    return LinkProgram::fromInside();
}

static StringArray optionsFor (const StringArray& given, const char* variable)
{
    auto all = StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable (variable, {}), false);
    all.addArray (given);
    return all;
}

/** A program that is started while another one is just being started would get its pipe as well, and keep it open. */
static bool startAlone (juce::ChildProcess& p, const StringArray& arguments)
{
    static std::mutex oneAtATime;
    const std::lock_guard<std::mutex> l (oneAtATime);
    return p.start (arguments, juce::ChildProcess::wantStdOut);
}

bool LinkProgram::isHere()                      { return program().existsAsFile(); }
bool LinkProgram::isId (const String& s)        { return s.length() == 64 && s.containsOnly ("0123456789abcdef"); }

LinkProgram::~LinkProgram()                     { jassert (! isThreadRunning()); }

String LinkProgram::getError() const
{
    const std::lock_guard<std::mutex> l (lock);
    return error;
}

void LinkProgram::begin (StringArray a)
{
    arguments = std::move (a);
    arguments.insert (0, program().getFullPathName());
    startThread();
}

void LinkProgram::finish()
{
    signalThreadShouldExit();
    notify();
    process.kill();
    stopThread (5000);
}

void LinkProgram::run()
{
    for (int pause = 1000; ! threadShouldExit(); pause = juce::jmin (pause * 2, 30000))
    {
        if (! isHere() || ! startAlone (process, arguments))
        {
            const std::lock_guard<std::mutex> l (lock);
            error = "TORCHLink cannot be started";
        }
        else
        {
            if (threadShouldExit())
                process.kill();             // finish() came just before it was there
            const auto since = juce::Time::getMillisecondCounter();
            String text;
            char c = 0;
            // it says something every two seconds, so this never waits for long
            while (! threadShouldExit() && process.readProcessOutput (&c, 1) == 1)
            {
                if (c != '\n')
                {
                    if (text.length() < 500)
                        text << String::charToString ((juce::juce_wchar) (juce::uint8) c);
                    continue;
                }
                auto words = StringArray::fromTokens (std::exchange (text, {}).trim(), " ", {});
                if (words.isEmpty() || words[0].isEmpty())
                    continue;
                if (words[0] == "net")
                    net = words[1] == "up" ? 1 : 0;
                const std::lock_guard<std::mutex> l (lock);
                if (words[0] == "error")
                {
                    words.remove (0);
                    error = words.joinIntoString (" ");
                }
                else
                {
                    error.clear();
                    line (words);
                }
            }
            process.kill();
            if (juce::Time::getMillisecondCounter() - since > 60000)
                pause = 1000;
        }
        ended();
        wait (pause);
    }
}

//==============================================================================
InternetHost::InternetHost (int port, const juce::File& key)
{
    StringArray a { "host", "--port", String (port), "--key", key.getFullPathName() };
    a.addArray (optionsFor (hostOptions, "TORCH_LINK_HOST"));
    begin (a);
}

String InternetHost::getId() const
{
    const std::lock_guard<std::mutex> l (lock);
    return id;
}

String InternetHost::getSocket() const
{
    const std::lock_guard<std::mutex> l (lock);
    return socket;
}

void InternetHost::line (const StringArray& w)
{
    if (w[0] == "id" && isId (w[1]))            id = w[1];
    else if (w[0] == "socket" && ! w[1].startsWithChar ('['))    socket = w[1];
    else if (w[0] == "guests")
    {
        direct = w[1].getIntValue();
        relayed = w[2].getIntValue();
    }
}

//==============================================================================
InternetGuest::InternetGuest (const String& id)
{
    StringArray a { "join", "--id", id };
    a.addArray (optionsFor (joinOptions, "TORCH_LINK_JOIN"));
    begin (a);
}

void InternetGuest::line (const StringArray& w)
{
    if (w[0] == "port")
        port = w[1].getIntValue();
    else if (w[0] == "link")
    {
        if (w[1] == "failed")
        {
            ++failures;
            way = Way::failed;
        }
        else if (w[1] == "connecting")
        {
            if (way != Way::failed)
                way = Way::looking;
        }
        else
        {
            failures = 0;
            ms = w[2].getIntValue();
            way = w[1] == "relay" ? Way::relay : Way::direct;
        }
    }
}

bool InternetGuest::waitUntilThrough (int timeout, const std::function<bool()>& cancelled) const
{
    const auto end = monotonicMs() + timeout;
    const int before = failures;
    while (! isThrough())
    {
        if (cancelled() || monotonicMs() > end || failures > before + 1 || getError().isNotEmpty())
            return false;
        std::this_thread::sleep_for (std::chrono::milliseconds (20));
    }
    return true;
}
} // namespace nd
