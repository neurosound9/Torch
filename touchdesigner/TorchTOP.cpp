// MIT License, see LICENSE.txt
#include "TorchTOP.h"
#include <algorithm>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#if defined (_MSC_VER)
 #pragma warning (push, 0)
#elif defined (__GNUC__)
 #pragma GCC diagnostic push
 #pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "stb/stb_image_write.h"
#if defined (_MSC_VER)
 #pragma warning (pop)
#elif defined (__GNUC__)
 #pragma GCC diagnostic pop
#endif

using namespace TD;

extern "C"
{
DLLEXPORT void FillTOPPluginInfo (TOP_PluginInfo* info)
{
    info->apiVersion = TOPCPlusPlusAPIVersion;
    info->executeMode = TOP_ExecuteMode::CPUMem;
    auto& c = info->customOPInfo;
    c.opType->setString ("Torchvideo");
    c.opLabel->setString ("TORCH Video");
    c.opIcon->setString ("TOR");
    c.authorName->setString ("neurosound");
    c.authorEmail->setString ("");
    c.majorVersion = 1;
    c.minorVersion = 0;
    c.minInputs = 1;
    c.maxInputs = 1;
    c.cookOnStart = true;
}
DLLEXPORT TOP_CPlusPlusBase* CreateTOPInstance (const OP_NodeInfo* info, TOP_Context* context)      { return new TorchTOP (info, context); }
DLLEXPORT void DestroyTOPInstance (TOP_CPlusPlusBase* t, TOP_Context*)                              { delete static_cast<TorchTOP*> (t); }
}

namespace
{
constexpr int mostWidth = 1280, mostHeight = 720;
constexpr double apart = 1000.0 / 31;       ///< ms between two pictures
}

TorchTOP::TorchTOP (const OP_NodeInfo*, TOP_Context* c) : context (c)
{
    worker = std::thread ([this] { run(); });
}

TorchTOP::~TorchTOP()
{
    {
        const std::lock_guard<std::mutex> l (lock);
        leaving = true;
    }
    wake.notify_all();
    worker.join();
}

void TorchTOP::setupParameters (OP_ParameterManager* m, void*)
{
    {
        OP_NumericParameter p ("Active");
        p.label = "Active";
        p.page = "TORCH";
        p.defaultValues[0] = 1;
        m->appendToggle (p);
    }
    {
        OP_StringParameter p ("Address");
        p.label = "Address (empty: here)";
        p.page = "TORCH";
        p.defaultValue = "";
        m->appendString (p);
    }
}

void TorchTOP::getGeneralInfo (TOP_GeneralInfo* g, const OP_Inputs*, void*)
{
    g->cookEveryFrame = true;               // it goes on also when nobody looks at it here
}

std::vector<uint8_t> TorchTOP::small (const uint8_t* bgra, int width, int height, int& w, int& h, bool flip)
{
    const auto factor = std::min ({ 1.0, (double) mostWidth / width, (double) mostHeight / height });
    w = std::max (2, (int) (width * factor)) & ~1;
    h = std::max (2, (int) (height * factor)) & ~1;
    if (width < 2 || height < 2)
    {
        w = h = 0;
        return {};
    }
    std::vector<uint8_t> out ((size_t) w * (size_t) h * 3);
    for (int y = 0; y < h; ++y)
    {
        // the mean of all that falls into one
        const int top = (int) ((int64_t) y * height / h), bottom = std::max (top + 1, (int) ((int64_t) (y + 1) * height / h));
        auto* to = out.data() + (size_t) y * (size_t) w * 3;
        for (int x = 0; x < w; ++x)
        {
            const int left = (int) ((int64_t) x * width / w), right = std::max (left + 1, (int) ((int64_t) (x + 1) * width / w));
            unsigned r = 0, g = 0, b = 0;
            for (int j = top; j < bottom; ++j)
            {
                const auto* from = bgra + ((size_t) (flip ? height - 1 - j : j) * (size_t) width + (size_t) left) * 4;
                for (int i = left; i < right; ++i, from += 4)
                {
                    b += from[0];
                    g += from[1];
                    r += from[2];
                }
            }
            const auto n = (unsigned) ((bottom - top) * (right - left));
            *to++ = (uint8_t) (r / n);
            *to++ = (uint8_t) (g / n);
            *to++ = (uint8_t) (b / n);
        }
    }
    return out;
}

std::vector<uint8_t> TorchTOP::jpegOf (const std::vector<uint8_t>& rgb, int w, int h)
{
    std::vector<uint8_t> out;
    out.reserve (200000);
    stbi_write_jpg_to_func ([] (void* to, void* data, int n)
    {
        auto* p = static_cast<uint8_t*> (data);
        static_cast<std::vector<uint8_t>*> (to)->insert (static_cast<std::vector<uint8_t>*> (to)->end(), p, p + n);
    }, &out, w, h, 3, rgb.data(), 85);
    return out;
}

void TorchTOP::run()
{
    for (;;)
    {
        OP_SmartRef<OP_TOPDownloadResult> picture;
        {
            std::unique_lock<std::mutex> l (lock);
            wake.wait (l, [this] { return leaving || waiting; });
            if (leaving)
            {
                waiting.release();
                return;
            }
            picture = std::move (waiting);
            busy = true;
        }
        int w = 0, h = 0;
        std::vector<uint8_t> rgb;
        const auto width = (int) picture->textureDesc.width, height = (int) picture->textureDesc.height;
        if (const auto* data = static_cast<const uint8_t*> (picture->getData()); data != nullptr && picture->size >= (uint64_t) width * (uint64_t) height * 4)
            rgb = small (data, width, height, w, h, true);
        picture.release();
        if (! rgb.empty())
        {
            auto jpeg = jpegOf (rgb, w, h);
            const std::lock_guard<std::mutex> l (lock);
            if (link != nullptr)
                link->show (std::move (jpeg));
            shown = std::move (rgb);
            shownWidth = w;
            shownHeight = h;
        }
        const std::lock_guard<std::mutex> l (lock);
        busy = false;
    }
}

void TorchTOP::execute (TOP_Output* out, const OP_Inputs* in, void*)
{
    warning.clear();
    const bool on = in->getParInt ("Active") != 0;
    const char* text = in->getParString ("Address");
    const auto address = torchnet::plainAddress (text != nullptr ? text : "");
    if (! on || (link != nullptr && link->address != address))
    {
        std::unique_ptr<torchnet::Link> old;
        const std::lock_guard<std::mutex> l (lock);
        old = std::move (link);
    }
    if (on && link == nullptr)
    {
        auto fresh = std::make_unique<torchnet::Link> (address, torchnet::camera);
        const std::lock_guard<std::mutex> l (lock);
        link = std::move (fresh);
    }
    const auto* top = in->getNumInputs() > 0 ? in->getInputTOP (0) : nullptr;
    if (on && link->state() != torchnet::Link::State::connected)
        warning = link->state() == torchnet::Link::State::refused ? "TORCH there is of another version. Install the plugin again." : torchnet::notFound (address, "SEE TOUCH in the chat");
    if (top == nullptr)
        return;

    const auto t = torchshare::now();
    if (on && link->state() == torchnet::Link::State::connected && t - lastSent > apart * 0.9)
    {
        std::unique_lock<std::mutex> l (lock);
        const bool free = ! busy && ! waiting;
        l.unlock();
        if (free)
        {
            OP_TOPInputDownloadOptions o;
            o.pixelFormat = OP_PixelFormat::BGRA8Fixed;
            if (auto d = top->downloadTexture (o, nullptr))
            {
                lastSent = t;
                l.lock();
                waiting = std::move (d);
                l.unlock();
                wake.notify_all();
            }
        }
    }

    // what TORCH gets
    const std::lock_guard<std::mutex> l (lock);
    if (shown.empty())
        return;
    TOP_UploadInfo info;
    info.textureDesc.width = (uint32_t) shownWidth;
    info.textureDesc.height = (uint32_t) shownHeight;
    info.textureDesc.texDim = OP_TexDim::e2D;
    info.textureDesc.pixelFormat = OP_PixelFormat::BGRA8Fixed;
    info.firstPixel = TOP_FirstPixel::TopLeft;
    const auto size = (uint64_t) shownWidth * (uint64_t) shownHeight * 4;
    auto buffer = context->createOutputBuffer (size, TOP_BufferFlags::None, nullptr);
    if (! buffer)
        return;
    auto* to = static_cast<uint8_t*> (buffer->data);
    for (size_t i = 0; i < shown.size(); i += 3)
    {
        *to++ = shown[i + 2];
        *to++ = shown[i + 1];
        *to++ = shown[i];
        *to++ = 255;
    }
    out->uploadBuffer (&buffer, info, nullptr);
}

void TorchTOP::getWarningString (OP_String* s, void*)
{
    if (! warning.empty())
        s->setString (warning.c_str());
}
