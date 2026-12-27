#include "Outside.h"

using namespace juce;

#if JUCE_WINDOWS
 #define WIN32_LEAN_AND_MEAN
 #define NOMINMAX
 #include <windows.h>
 #include <shellapi.h>
 #include <commctrl.h>
 #include <ole2.h>
 #include <wincodec.h>
 #ifdef _MSC_VER
  #pragma comment(lib, "comctl32.lib")
  #pragma comment(lib, "windowscodecs.lib")
  #pragma comment(lib, "ole32.lib")
 #endif

namespace
{
StringArray namesIn (HDROP drop)
{
    StringArray names;
    const auto count = DragQueryFileW (drop, 0xffffffff, nullptr, 0);
    for (UINT i = 0; i < count; ++i)
    {
        std::vector<wchar_t> name (DragQueryFileW (drop, i, nullptr, 0) + 1);
        DragQueryFileW (drop, i, name.data(), (UINT) name.size());
        names.add (String (name.data()));
    }
    return names;
}

Image fromBitmap (HBITMAP bitmap)
{
    BITMAP about {};
    if (GetObject (bitmap, sizeof (about), &about) == 0 || about.bmWidth <= 0 || about.bmHeight <= 0 || (int64) about.bmWidth * about.bmHeight > (100 << 20))
        return {};
    BITMAPINFO info {};
    info.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
    info.bmiHeader.biWidth = about.bmWidth;
    info.bmiHeader.biHeight = -about.bmHeight;          // from top to bottom
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<uint32> pixels ((size_t) about.bmWidth * (size_t) about.bmHeight);
    auto screen = GetDC (nullptr);
    const auto lines = GetDIBits (screen, bitmap, 0, (UINT) about.bmHeight, pixels.data(), &info, DIB_RGB_COLORS);
    ReleaseDC (nullptr, screen);
    if (lines == 0)
        return {};
    Image image (Image::RGB, about.bmWidth, about.bmHeight, false, SoftwareImageType());
    Image::BitmapData out (image, Image::BitmapData::writeOnly);
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            out.setPixelColour (x, y, Colour (0xff000000u | pixels[(size_t) y * (size_t) image.getWidth() + (size_t) x]));
    return image;
}

/** True if other programs of the user may not talk to this one. */
bool isElevated()
{
    HANDLE token = nullptr;
    if (! OpenProcessToken (GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation {};
    DWORD size = 0;
    const bool known = GetTokenInformation (token, TokenElevation, &elevation, sizeof (elevation), &size) != 0;
    CloseHandle (token);
    return known && elevation.TokenIsElevated != 0;
}

LRESULT CALLBACK dropCame (HWND hwnd, UINT kind, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR component)
{
    if (kind == WM_DROPFILES)
    {
        const auto drop = reinterpret_cast<HDROP> (w);
        ComponentPeer::DragInfo info;
        info.files = namesIn (drop);
        POINT p {};
        DragQueryPoint (drop, &p);
        DragFinish (drop);
        if (auto* peer = reinterpret_cast<Component*> (component)->getPeer(); peer != nullptr && peer->getNativeHandle() == hwnd)
        {
            info.position = (Point<int> ((int) p.x, (int) p.y).toDouble() / peer->getPlatformScaleFactor()).roundToInt();
            peer->handleDragMove (info);
            peer->handleDragDrop (info);
        }
        return 0;
    }
    if (kind == WM_NCDESTROY)
        RemoveWindowSubclass (hwnd, dropCame, id);
    return DefSubclassProc (hwnd, kind, w, l);
}

template <class T>
struct Held
{
    T* object = nullptr;
    ~Held()                 { if (object != nullptr) object->Release(); }
    T* operator->() const   { return object; }
};
}

Pasted pasted()
{
    Pasted p;
    if (! OpenClipboard (nullptr))
        return p;
    if (auto drop = static_cast<HDROP> (GetClipboardData (CF_HDROP)); drop != nullptr)
    {
        for (auto& name : namesIn (drop))
            if (const File f (name); f.existsAsFile())
                p.files.add (f);
    }
    else if (IsClipboardFormatAvailable (CF_UNICODETEXT) == 0)          // text from an office program comes with a picture of itself
    {
        // keeps what is see-through, unlike the bitmap
        if (auto png = GetClipboardData (RegisterClipboardFormatW (L"PNG")); png != nullptr)
        {
            if (auto* bytes = GlobalLock (png))
            {
                p.picture = ImageFileFormat::loadFrom (bytes, GlobalSize (png));
                GlobalUnlock (png);
            }
        }
        if (! p.picture.isValid())
            if (auto bitmap = static_cast<HBITMAP> (GetClipboardData (CF_BITMAP)); bitmap != nullptr)
                p.picture = fromBitmap (bitmap);
    }
    CloseClipboard();
    return p;
}

Image loadPicture (const File& file)
{
    if (auto image = ImageFileFormat::loadFrom (file); image.isValid())
        return image;

    struct Com
    {
        const HRESULT result = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
        ~Com()      { if (SUCCEEDED (result)) CoUninitialize(); }
    } com;
    Held<IWICImagingFactory> factory;
    Held<IWICBitmapDecoder> decoder;
    Held<IWICBitmapFrameDecode> frame;
    Held<IWICFormatConverter> pixels;
    UINT width = 0, height = 0;
    if (FAILED (CoCreateInstance (CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, reinterpret_cast<void**> (&factory.object)))
        || FAILED (factory->CreateDecoderFromFilename (file.getFullPathName().toWideCharPointer(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder.object))
        || FAILED (decoder->GetFrame (0, &frame.object))
        || FAILED (factory->CreateFormatConverter (&pixels.object))
        || FAILED (pixels->Initialize (frame.object, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))
        || FAILED (pixels->GetSize (&width, &height)) || width == 0 || height == 0 || (int64) width * height > (100 << 20))
        return {};
    Image image (Image::ARGB, (int) width, (int) height, true, SoftwareImageType());
    Image::BitmapData out (image, Image::BitmapData::writeOnly);
    if (FAILED (pixels->CopyPixels (nullptr, (UINT) out.lineStride, (UINT) out.lineStride * height, out.data)))
        return {};
    return image;
}

FileDrops::FileDrops (Component& w) : ComponentMovementWatcher (&w), window (w)      { look(); }

FileDrops::~FileDrops()
{
    if (handle != nullptr)
        RemoveWindowSubclass (static_cast<HWND> (handle), dropCame, 1);
}

void FileDrops::look()
{
    auto* peer = window.getPeer();
    const auto hwnd = peer != nullptr ? static_cast<HWND> (peer->getNativeHandle()) : nullptr;
    if (hwnd == handle)
        return;
    handle = hwnd;
    if (hwnd == nullptr)
        return;
    const bool usual = GetPropW (hwnd, L"OleDropTargetInterface") != nullptr;
    if (usual && ! isElevated())
        return;
    RevokeDragDrop (hwnd);
    for (UINT kind : { (UINT) WM_DROPFILES, (UINT) WM_COPYDATA, 0x49u })     // the last one carries the names and has no name itself
        ChangeWindowMessageFilterEx (hwnd, kind, MSGFLT_ALLOW, nullptr);
    DragAcceptFiles (hwnd, TRUE);
    SetWindowSubclass (hwnd, dropCame, 1, reinterpret_cast<DWORD_PTR> (&window));
}

#else

 #if ! JUCE_MAC          // see Outside.mm
Pasted pasted()
{
    Pasted p;
    for (auto& line : StringArray::fromLines (SystemClipboard::getTextFromClipboard().trim()))
    {
        const auto name = line.startsWith ("file://") ? URL (line).getLocalFile().getFullPathName() : line.trim();
        if (! File::isAbsolutePath (name) || ! File (name).existsAsFile())
            return {};
        p.files.add (File (name));
    }
    return p;
}

Image loadPicture (const File& file)        { return ImageFileFormat::loadFrom (file); }
 #endif

FileDrops::FileDrops (Component& w) : ComponentMovementWatcher (&w), window (w)      {}
FileDrops::~FileDrops()     {}
void FileDrops::look()      {}
#endif
