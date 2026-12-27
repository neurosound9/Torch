#include "VideoSource.h"
#include <juce_gui_basics/juce_gui_basics.h>
#if JUCE_WINDOWS || JUCE_MAC
 #include <juce_video/juce_video.h>
#endif
#if JUCE_WINDOWS
 #include <windows.h>
#elif JUCE_MAC
 #include <CoreGraphics/CoreGraphics.h>
 #include <dlfcn.h>
#else
 #include <dlfcn.h>
 #include <X11/Xlib.h>
 #include <X11/Xutil.h>
#endif

namespace nd
{
using juce::Image;
using juce::String;

namespace
{
/** A few circles that wander about, and lines like text. */
struct TestPicture : VideoSource
{
    TestPicture (int w, int h, bool isScreen) : image (Image::RGB, w, h, true, juce::SoftwareImageType()) { choice = { "test", "Test picture", isScreen }; }
    bool grab (Image& out) override
    {
        juce::Graphics g (image);
        const auto w = (float) image.getWidth(), h = (float) image.getHeight();
        g.fillAll (juce::Colour (0xff203040));
        g.setColour (juce::Colours::white);
        for (float y = 10; y < h * 0.6f; y += 12)
            for (float x = 10; x < w * 0.5f; x += 9)
                g.fillRect (x, y, 1.0f + (float) ((int) (x * 7 + y * 3) % 6), 7.0f);
        const auto t = (float) ++count / 12;
        for (int i = 0; i < 3; ++i)
        {
            g.setColour (juce::Colour::fromHSV ((float) i / 3, 0.8f, 0.9f, 1));
            g.fillEllipse (w * (0.6f + 0.25f * std::sin (t + (float) i * 2)), h * (0.5f + 0.3f * std::cos (t * 1.3f + (float) i)), h * 0.18f, h * 0.18f);
        }
        out = image.createCopy();
        return true;
    }
    Image image;
    int count = 0;
};

#if JUCE_WINDOWS || JUCE_MAC
struct Camera : VideoSource, juce::CameraDevice::Listener
{
    explicit Camera (std::unique_ptr<juce::CameraDevice> d) : device (std::move (d))    { device->addListener (this); }
    ~Camera() override                          { device->removeListener (this); }
    void imageReceived (const Image& i) override
    {
        const std::lock_guard<std::mutex> l (lock);
        newest = i;
    }
    bool grab (Image& out) override
    {
        const std::lock_guard<std::mutex> l (lock);
        if (! newest.isValid())
            return false;
        out = std::exchange (newest, {});
        return true;
    }
    std::unique_ptr<juce::CameraDevice> device;
    std::mutex lock;
    Image newest;
};
#endif

#if JUCE_WINDOWS
struct Monitors
{
    std::vector<std::pair<RECT, bool>> all;     // and whether it is the main one
    Monitors()
    {
        EnumDisplayMonitors (nullptr, nullptr, [] (HMONITOR m, HDC, LPRECT, LPARAM me) -> BOOL
        {
            MONITORINFO info {};
            info.cbSize = sizeof (info);
            if (GetMonitorInfoW (m, &info))
                reinterpret_cast<Monitors*> (me)->all.push_back ({ info.rcMonitor, (info.dwFlags & MONITORINFOF_PRIMARY) != 0 });
            return TRUE;
        }, reinterpret_cast<LPARAM> (this));
    }
};

struct WholeScreen : VideoSource
{
    explicit WholeScreen (int n) : number (n) {}
    ~WholeScreen() override                     { free(); }

    bool grab (Image& out) override
    {
        // the thread may see other coordinates than the window does, if they are not of the same kind
        const Monitors monitors;
        if (number >= (int) monitors.all.size())
            return false;
        const auto r = monitors.all[(size_t) number].first;
        const int w = r.right - r.left, h = r.bottom - r.top;
        auto screen = GetDC (nullptr);
        if (screen == nullptr)
            return false;
        if (w != width || h != height)
        {
            free();
            BITMAPINFO info {};
            info.bmiHeader.biSize = sizeof (info.bmiHeader);
            info.bmiHeader.biWidth = w;
            info.bmiHeader.biHeight = -h;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            memory = CreateCompatibleDC (screen);
            bitmap = CreateDIBSection (screen, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            if (memory == nullptr || bitmap == nullptr)
            {
                free();
                ReleaseDC (nullptr, screen);
                return false;
            }
            before = SelectObject (memory, bitmap);
            width = w;
            height = h;
        }
        const bool copied = BitBlt (memory, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT) != 0;
        ReleaseDC (nullptr, screen);
        if (! copied)
            return false;                       // the screen is locked, or Windows asks for a password

        CURSORINFO cursor {};
        cursor.cbSize = sizeof (cursor);
        if (GetCursorInfo (&cursor) && (cursor.flags & CURSOR_SHOWING) != 0)
        {
            ICONINFO icon {};
            if (GetIconInfo (cursor.hCursor, &icon))
            {
                DrawIconEx (memory, cursor.ptScreenPos.x - r.left - (int) icon.xHotspot, cursor.ptScreenPos.y - r.top - (int) icon.yHotspot, cursor.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
                DeleteObject (icon.hbmMask);
                if (icon.hbmColor != nullptr)
                    DeleteObject (icon.hbmColor);
            }
        }
        GdiFlush();
        out = Image (Image::ARGB, w, h, false, juce::SoftwareImageType());
        Image::BitmapData data (out, Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
            std::memcpy (data.getLinePointer (y), static_cast<const char*> (pixels) + (size_t) y * (size_t) w * 4, (size_t) w * 4);
        return true;
    }

    void free()
    {
        if (memory != nullptr && before != nullptr)
            SelectObject (memory, before);
        if (bitmap != nullptr)
            DeleteObject (bitmap);
        if (memory != nullptr)
            DeleteDC (memory);
        memory = nullptr;
        bitmap = nullptr;
        before = nullptr;
        width = height = 0;
    }

    const int number;
    HDC memory = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ before = nullptr;
    void* pixels = nullptr;
    int width = 0, height = 0;
};
#elif JUCE_MAC
struct WholeScreen : VideoSource
{
    explicit WholeScreen (CGDirectDisplayID d) : display (d) {}
    bool grab (Image& out) override
    {
        // newer SDKs do not name this function any more, but the system still has it
        using Make = CGImageRef (*) (CGDirectDisplayID);
        static const auto make = reinterpret_cast<Make> (dlsym (RTLD_DEFAULT, "CGDisplayCreateImage"));
        const auto picture = make != nullptr ? make (display) : nullptr;
        if (picture == nullptr)
            return false;
        const auto w = (int) CGImageGetWidth (picture), h = (int) CGImageGetHeight (picture);
        out = Image (Image::ARGB, w, h, false, juce::SoftwareImageType());
        {
            Image::BitmapData data (out, Image::BitmapData::writeOnly);
            const auto colours = CGColorSpaceCreateDeviceRGB();
            const auto context = CGBitmapContextCreate (data.data, (size_t) w, (size_t) h, 8, (size_t) data.lineStride, colours,
                                                        (CGBitmapInfo) kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
            CGContextDrawImage (context, CGRectMake (0, 0, w, h), picture);
            CGContextRelease (context);
            CGColorSpaceRelease (colours);
        }
        CGImageRelease (picture);
        return true;
    }
    const CGDirectDisplayID display;
};
#else
/** Only for trying it out on Linux. */
struct WholeScreen : VideoSource
{
    explicit WholeScreen (int)                  { if (x11 != nullptr) display = open (nullptr); }
    ~WholeScreen() override                     { if (display != nullptr) close (display); }
    bool grab (Image& out) override
    {
        if (display == nullptr)
            return false;
        const auto root = DefaultRootWindow (display);
        const int w = DisplayWidth (display, DefaultScreen (display)), h = DisplayHeight (display, DefaultScreen (display));
        auto* i = get (display, root, 0, 0, (unsigned) w, (unsigned) h, AllPlanes, ZPixmap);
        if (i == nullptr)
            return false;
        const bool right = i->bits_per_pixel == 32;
        if (right)
        {
            out = Image (Image::ARGB, w, h, false, juce::SoftwareImageType());
            Image::BitmapData data (out, Image::BitmapData::writeOnly);
            for (int y = 0; y < h; ++y)
                std::memcpy (data.getLinePointer (y), i->data + (size_t) y * (size_t) i->bytes_per_line, (size_t) w * 4);
        }
        XDestroyImage (i);
        return right;
    }
    void* x11 = dlopen ("libX11.so.6", RTLD_LAZY);
    decltype (&XOpenDisplay) open = reinterpret_cast<decltype (&XOpenDisplay)> (dlsym (x11, "XOpenDisplay"));
    decltype (&XCloseDisplay) close = reinterpret_cast<decltype (&XCloseDisplay)> (dlsym (x11, "XCloseDisplay"));
    decltype (&XGetImage) get = reinterpret_cast<decltype (&XGetImage)> (dlsym (x11, "XGetImage"));
    Display* display = nullptr;
};
#endif
}

std::unique_ptr<VideoSource> VideoSource::testPicture (int w, int h, bool isScreen)     { return std::make_unique<TestPicture> (w, h, isScreen); }

std::vector<VideoSource::Choice> VideoSource::available()
{
    std::vector<Choice> out;
   #if JUCE_WINDOWS || JUCE_MAC
    const auto cameras = juce::CameraDevice::getAvailableDevices();
    for (int i = 0; i < cameras.size(); ++i)
        out.push_back ({ "camera " + String (i) + " " + cameras[i], cameras[i].isNotEmpty() ? cameras[i] : "Camera " + String (i + 1), false });
   #endif
    if (juce::SystemStats::getEnvironmentVariable ("TORCH_TEST_PICTURE", {}).isNotEmpty())
        out.push_back ({ "test", "Test picture", false });

    const auto screen = [&out] (int number, int all, bool isMain, int w, int h)
    {
        out.push_back ({ "screen " + String (number), (all < 2 ? String ("Screen") : "Screen " + String (number + 1)) + (isMain && all > 1 ? " (main)" : "")
                                                      + ", " + String (w) + " x " + String (h), true });
    };
   #if JUCE_WINDOWS
    const Monitors monitors;
    for (int i = 0; i < (int) monitors.all.size(); ++i)
    {
        const auto& [r, isMain] = monitors.all[(size_t) i];
        screen (i, (int) monitors.all.size(), isMain, (int) (r.right - r.left), (int) (r.bottom - r.top));
    }
   #elif JUCE_MAC
    CGDirectDisplayID displays[16] {};
    uint32_t n = 0;
    CGGetActiveDisplayList (16, displays, &n);
    for (int i = 0; i < (int) n; ++i)
        screen (i, (int) n, CGDisplayIsMain (displays[i]) != 0, (int) CGDisplayPixelsWide (displays[i]), (int) CGDisplayPixelsHigh (displays[i]));
   #else
    const auto& displays = juce::Desktop::getInstance().getDisplays().displays;
    for (int i = 0; i < displays.size(); ++i)
        screen (i, displays.size(), displays[i].isMain, displays[i].totalArea.getWidth(), displays[i].totalArea.getHeight());
   #endif
    return out;
}

std::unique_ptr<VideoSource> VideoSource::open (const String& id, String& problem)
{
    std::unique_ptr<VideoSource> source;
    if (id == "test")
        return testPicture (1280, 720, false);
    if (id.startsWith ("screen "))
    {
        const auto number = id.fromFirstOccurrenceOf (" ", false, false).getIntValue();
       #if JUCE_MAC
        CGDirectDisplayID displays[16] {};
        uint32_t n = 0;
        CGGetActiveDisplayList (16, displays, &n);
        if (number < (int) n)
            source = std::make_unique<WholeScreen> (displays[number]);
       #else
        source = std::make_unique<WholeScreen> (number);
       #endif
        if (juce::Image test; source == nullptr || ! source->grab (test))
        {
            problem = "This screen cannot be read";
           #if JUCE_MAC
            problem << ". Allow TORCH under System Settings > Privacy & Security > Screen Recording";
           #endif
            return {};
        }
    }
   #if JUCE_WINDOWS || JUCE_MAC
    if (id.startsWith ("camera "))
    {
        const auto rest = id.fromFirstOccurrenceOf (" ", false, false), name = rest.fromFirstOccurrenceOf (" ", false, false);
        const auto cameras = juce::CameraDevice::getAvailableDevices();
        auto index = rest.getIntValue();
        if (cameras[index] != name)
            index = cameras.indexOf (name);
        std::unique_ptr<juce::CameraDevice> device (index >= 0 ? juce::CameraDevice::openDevice (index, 320, 240, 1280, 720, false) : nullptr);
        if (device == nullptr)
        {
            problem = "This camera does not open. Perhaps another program is using it, or the system does not allow it";
            return {};
        }
        source = std::make_unique<Camera> (std::move (device));
    }
   #endif
    if (source == nullptr)
        problem = "It is not there any more";
    else
        for (auto& c : available())
            if (c.id == id)
                source->choice = c;
    return source;
}
} // namespace nd
