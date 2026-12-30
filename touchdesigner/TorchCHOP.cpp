// MIT License, see LICENSE.txt
#include "TorchCHOP.h"
#include <algorithm>
#include <cctype>

using namespace TD;
using namespace torchshare;

extern "C"
{
DLLEXPORT void FillCHOPPluginInfo (CHOP_PluginInfo* info)
{
    info->apiVersion = CHOPCPlusPlusAPIVersion;
    auto& c = info->customOPInfo;
    c.opType->setString ("Torch");
    c.opLabel->setString ("TORCH");
    c.opIcon->setString ("TOR");
    c.authorName->setString ("neurosound");
    c.authorEmail->setString ("");
    c.majorVersion = 1;
    c.minorVersion = 1;
    c.minInputs = 0;
    c.maxInputs = 0;
}
DLLEXPORT CHOP_CPlusPlusBase* CreateCHOPInstance (const OP_NodeInfo* info)      { return new TorchCHOP (info); }
DLLEXPORT void DestroyCHOPInstance (CHOP_CPlusPlusBase* c)                      { delete static_cast<TorchCHOP*> (c); }
}

namespace
{
constexpr const char* clockNames[] { "playing", "recording", "bpm", "beat", "bar", "bar_beat", "beat_phase", "bar_phase", "clock", "seconds", "numerator", "denominator" };
constexpr const char* mixerNames[] { "volume", "pan", "mute", "solo", "rec" };
/** Of a track with notes. After them come the chosen controllers at 200 and, if wanted, every note at 1000. */
constexpr const char* noteNames[] { "note", "velocity", "gate", "bend", "pressure" };
constexpr int firstControl = 200, firstNote = 1000;
}

void TorchCHOP::setupParameters (OP_ParameterManager* m, void*)
{
    {
        OP_StringParameter p ("Show");
        p.label = "Show";
        p.page = "TORCH";
        p.defaultValue = "Sound";
        const char* names[] { "Sound", "Notes", "Clock", "Mixer" };
        const char* labels[] { "Sound of the Tracks", "Notes and Controllers", "Clock and Position", "Mixer" };
        m->appendMenu (p, 4, names, labels);
    }
    {
        OP_StringParameter p ("Tracks");
        p.label = "Tracks (empty: all)";
        p.page = "TORCH";
        p.defaultValue = "";
        m->appendString (p);
    }
    {
        OP_StringParameter p ("Controllers");
        p.label = "Controllers (CC)";
        p.page = "TORCH";
        p.defaultValue = "1 64";
        m->appendString (p);
    }
    {
        OP_NumericParameter p ("Everynote");
        p.label = "A Channel for every Note";
        p.page = "TORCH";
        m->appendToggle (p);
    }
    {
        OP_NumericParameter p ("Delay");
        p.label = "Delay (ms)";
        p.page = "TORCH";
        p.defaultValues[0] = 20;
        p.minSliders[0] = -100;
        p.maxSliders[0] = 200;
        p.minValues[0] = -500;
        p.maxValues[0] = 1000;
        p.clampMins[0] = p.clampMaxes[0] = true;
        m->appendFloat (p);
    }
    {
        OP_StringParameter p ("Address");
        p.label = "Address (empty: here)";
        p.page = "TORCH";
        p.defaultValue = "";
        m->appendString (p);
    }
}

void TorchCHOP::getGeneralInfo (CHOP_GeneralInfo* g, const OP_Inputs*, void*)
{
    g->cookEveryFrameIfAsked = true;
    g->timeslice = true;
}

std::string TorchCHOP::channelName (const std::string& name)
{
    std::string out;
    for (const char c : name)
        if (std::isalnum ((unsigned char) c) != 0 && (unsigned char) c < 128)
            out += c;
        else if (! out.empty() && out.back() != '_' && (unsigned char) c < 128)
            out += '_';
    while (! out.empty() && out.back() == '_')
        out.pop_back();
    if (! out.empty() && std::isdigit ((unsigned char) out[0]) != 0)
        out.insert (out.begin(), 't');
    return out;
}

bool TorchCHOP::isMeant (const std::string& wanted, const std::string& name)
{
    const auto lower = [] (std::string s) { for (auto& c : s) c = (char) std::tolower ((unsigned char) c); return s; };
    const auto n = lower (name);
    bool any = false;
    for (size_t i = 0; i < wanted.size();)
    {
        auto end = wanted.find_first_of (" ,", i);
        if (end == std::string::npos)
            end = wanted.size();
        if (auto w = lower (wanted.substr (i, end - i)); ! w.empty())
        {
            any = true;
            if (w.back() == '*' ? n.compare (0, w.size() - 1, w, 0, w.size() - 1) == 0 : n == w)
                return true;
        }
        i = end + 1;
    }
    return ! any;
}

/** Before every cook: which channels there are. */
void TorchCHOP::choose (const OP_Inputs* in)
{
    channels.clear();
    warning.clear();
    show = (Show) std::clamp (in->getParInt ("Show"), 0, 3);
    delay = in->getParDouble ("Delay");
    in->enablePar ("Tracks", show != Show::clock);
    in->enablePar ("Controllers", show == Show::notes);
    in->enablePar ("Everynote", show == Show::notes);
    const char* at = in->getParString ("Address");
    if (const auto address = torchnet::plainAddress (at != nullptr ? at : ""); address != (link != nullptr ? link->address : std::string()))
    {
        leave();
        link = address.empty() ? nullptr : torchnet::Link::readerFor (address);
        torch.use (link != nullptr ? link->shown() : nullptr);
    }
    if (link != nullptr && show != Show::sound)
        leave();
    if (link != nullptr && link->state() == torchnet::Link::State::refused)
    {
        warning = "TORCH there is of another version. Install the plugin again.";
        return;
    }
    if (link != nullptr && link->state() != torchnet::Link::State::connected)
    {
        warning = torchnet::notFound (link->address, "SEND TO TOUCHDESIGNER");
        return;
    }
    if (! torch.isThere())
    {
        warning = "TORCH does not send anything. Switch it on there: SETTINGS > TouchDesigner.";
        return;
    }
    if (show == Show::clock)
    {
        Clock c;
        if (! torch.clock (c))
            warning = "CLOCK is off in TORCH: SETTINGS > TouchDesigner.";
        else
            for (int i = 0; i < (int) std::size (clockNames); ++i)
                channels.push_back ({ clockNames[i], -1, i });
        return;
    }

    std::vector<int> controls;
    if (const char* list = in->getParString ("Controllers"))
        for (const char* p = list; *p != 0;)
        {
            char* end = nullptr;
            const auto v = std::strtol (p, &end, 10);
            if (end == p)
                ++p;
            else
            {
                if (v >= 0 && v < 128 && std::find (controls.begin(), controls.end(), (int) v) == controls.end())
                    controls.push_back ((int) v);
                p = end;
            }
        }
    const char* text = in->getParString ("Tracks");
    const std::string wanted (text != nullptr ? text : "");
    const bool every = in->getParInt ("Everynote") != 0;
    std::vector<std::string> taken;
    bool any = false;
    for (auto& t : torch.tracks())
    {
        // the number stays the same whatever is chosen
        auto name = channelName (t.track.name);
        if (name.empty())
            name = "track" + std::to_string (t.track.order + 1);
        const auto plain = name;
        for (int n = 2; std::find (taken.begin(), taken.end(), name) != taken.end(); ++n)
            name = plain + "_" + std::to_string (n);
        taken.push_back (name);
        const bool has = show == Show::sound ? t.track.hasSound != 0 : show == Show::notes ? t.track.hasNotes != 0 : t.track.hasMixer != 0;
        any = any || has;
        if (! has || ! isMeant (wanted, name))
            continue;
        const auto add = [&] (const std::string& what, int number) { channels.push_back ({ name + "_" + what, t.slot, number }); };
        if (show == Show::sound)
        {
            add ("l", 0);
            add ("r", 1);
        }
        else if (show == Show::mixer)
            for (int i = 0; i < (int) std::size (mixerNames); ++i)
                add (mixerNames[i], i);
        else
        {
            for (int i = 0; i < (int) std::size (noteNames); ++i)
                add (noteNames[i], i);
            for (const int c : controls)
                add ("cc" + std::to_string (c), firstControl + c);
            if (every)
                for (int n = 0; n < 128; ++n)
                    add ("n" + std::to_string (n), firstNote + n);
        }
    }
    if (link != nullptr && show == Show::sound)
    {
        std::vector<int> slots;
        for (auto& c : channels)
            if (c.what == 0)
                slots.push_back (c.slot);
        link->setWanted (this, slots);
    }
    if (channels.empty())
        warning = any ? "No track in TORCH has such a name." : "TORCH does not send this. Switch it on there: SETTINGS > TouchDesigner.";
}

bool TorchCHOP::getOutputInfo (CHOP_OutputInfo* info, const OP_Inputs* in, void*)
{
    choose (in);
    info->numChannels = (int32_t) channels.size();
    if (show == Show::sound && ! channels.empty())
        if (const auto rate = torch.sampleRate(); rate > 0)
            info->sampleRate = (float) rate;
    return true;
}

void TorchCHOP::getChannelName (int32_t i, OP_String* name, const OP_Inputs*, void*)
{
    name->setString (i >= 0 && (size_t) i < channels.size() ? channels[(size_t) i].name.c_str() : "none");
}

float TorchCHOP::valueOf (const Channel& c, const Clock& clock, const std::vector<Reader::Entry>& tracks) const
{
    if (show == Show::clock)
    {
        const auto inBar = clock.beat - clock.barBeat;
        const auto unit = 4.0 / std::max (1, clock.denominator), length = unit * std::max (1, clock.numerator);
        switch (c.what)
        {
            case 0:     return clock.playing != 0 ? 1.0f : 0.0f;
            case 1:     return clock.recording != 0 ? 1.0f : 0.0f;
            case 2:     return (float) clock.bpm;
            case 3:     return (float) clock.beat;
            case 4:     return (float) (clock.bar + std::floor (inBar / length));
            case 5:     return (float) (1 + std::floor (inBar / unit - std::floor (inBar / length) * clock.numerator));
            case 6:     return (float) (clock.beat - std::floor (clock.beat));
            case 7:     return (float) (inBar / length - std::floor (inBar / length));
            case 8:     return (float) std::floor (clock.beat * 24);
            case 9:     return (float) clock.seconds;
            case 10:    return (float) clock.numerator;
            default:    return (float) clock.denominator;
        }
    }
    if (show == Show::mixer)
    {
        for (auto& t : tracks)
            if (t.slot == c.slot)
                return c.what == 0 ? t.track.volume : c.what == 1 ? t.track.pan : (float) (c.what == 2 ? t.track.mute : c.what == 3 ? t.track.solo : t.track.armed);
        return 0;
    }
    const auto& k = torch.keys (c.slot);
    if (c.what >= firstNote)        return (float) k.velocity[c.what - firstNote] / 127.0f;
    if (c.what >= firstControl)     return (float) k.controls[c.what - firstControl] / 127.0f;
    switch (c.what)
    {
        case 0:     return (float) k.last;
        case 1:     return (float) k.lastVelocity / 127.0f;
        case 2:     return (float) k.held;
        case 3:     return (float) (k.bend - 8192) / 8192.0f;
        default:    return (float) k.pressure / 127.0f;
    }
}

void TorchCHOP::execute (CHOP_Output* out, const OP_Inputs*, void*)
{
    const int n = out->numSamples;
    for (int c = 0; c < out->numChannels; ++c)
        std::fill (out->channels[c], out->channels[c] + n, 0.0f);
    if (channels.empty() || out->numChannels != (int) channels.size() || ! torch.isThere())
        return;
    if (show == Show::sound)
    {
        left.resize ((size_t) std::max (n, 1));
        right.resize (left.size());
        for (int c = 0; c + 1 < out->numChannels; c += 2)
        {
            torch.sound (channels[(size_t) c].slot, left.data(), right.data(), n, delay);
            std::copy_n (left.data(), n, out->channels[c]);
            std::copy_n (right.data(), n, out->channels[c + 1]);
        }
        return;
    }
    Clock clock {};
    if (show == Show::clock)
        torch.clock (clock);
    const auto tracks = show == Show::mixer ? torch.tracks() : std::vector<Reader::Entry>();
    if (show == Show::notes)
        torch.follow (delay);
    for (int c = 0; c < out->numChannels; ++c)
        std::fill (out->channels[c], out->channels[c] + n, valueOf (channels[(size_t) c], clock, tracks));
}

void TorchCHOP::getWarningString (OP_String* s, void*)
{
    if (! warning.empty())
        s->setString (warning.c_str());
}
