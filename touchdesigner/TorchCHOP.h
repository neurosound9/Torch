// MIT License, see LICENSE.txt
#pragma once
#include "TorchNet.h"
#include "derivative/CHOP_CPlusPlusBase.h"

/** Everything that TORCH shows, as channels: the sound of its tracks, their notes, the place in the song or the mixer. */
class TorchCHOP : public TD::CHOP_CPlusPlusBase
{
public:
    explicit TorchCHOP (const TD::OP_NodeInfo*, const std::string& suffix = {}) : torch (suffix) {}
    ~TorchCHOP() override       { leave(); }

    void setupParameters (TD::OP_ParameterManager*, void*) override;
    void getGeneralInfo (TD::CHOP_GeneralInfo*, const TD::OP_Inputs*, void*) override;
    bool getOutputInfo (TD::CHOP_OutputInfo*, const TD::OP_Inputs*, void*) override;
    void getChannelName (int32_t index, TD::OP_String*, const TD::OP_Inputs*, void*) override;
    void execute (TD::CHOP_Output*, const TD::OP_Inputs*, void*) override;
    void getWarningString (TD::OP_String*, void*) override;

    enum class Show { sound, notes, clock, mixer };
    /** "Lead Vox", "lead*": whether a track is meant by a list of names with spaces or commas between them. Empty means all. */
    static bool isMeant (const std::string& wanted, const std::string& channelName);
    /** Only letters, digits and _, as channels need it. */
    static std::string channelName (const std::string& trackName);

private:
    torchshare::Reader torch;
    std::shared_ptr<torchnet::Link> link;           ///< to another computer
    void leave()                { if (link != nullptr) link->setWanted (this, {}); }
    /** What one channel gets: a slot and what of it. */
    struct Channel { std::string name; int slot = 0; int what = 0; };
    std::vector<Channel> channels;
    Show show = Show::sound;
    double delay = 0;
    std::string warning;
    std::vector<float> left, right;

    void choose (const TD::OP_Inputs*);
    float valueOf (const Channel&, const torchshare::Clock&, const std::vector<torchshare::Reader::Entry>&) const;
};
