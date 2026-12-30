// MIT License, see LICENSE.txt
#pragma once
#include "TorchNet.h"
#include "derivative/TOP_CPlusPlusBase.h"

/** Sends its input to TORCH, where SEE TOUCH shows it to everybody in the session. */
class TorchTOP : public TD::TOP_CPlusPlusBase
{
public:
    TorchTOP (const TD::OP_NodeInfo*, TD::TOP_Context*);
    ~TorchTOP() override;

    void setupParameters (TD::OP_ParameterManager*, void*) override;
    void getGeneralInfo (TD::TOP_GeneralInfo*, const TD::OP_Inputs*, void*) override;
    void execute (TD::TOP_Output*, const TD::OP_Inputs*, void*) override;
    void getWarningString (TD::OP_String*, void*) override;

    /** Smaller by whole steps until it fits, from BGRA to RGB. "flip": the first line is the lowest one. */
    static std::vector<uint8_t> small (const uint8_t* bgra, int width, int height, int& smallWidth, int& smallHeight, bool flip);
    static std::vector<uint8_t> jpegOf (const std::vector<uint8_t>& rgb, int width, int height);

private:
    TD::TOP_Context* const context;
    std::unique_ptr<torchnet::Link> link;
    std::string warning;
    double lastSent = 0;

    // the picture is made small and packed on a thread of its own, so TouchDesigner never waits
    std::thread worker;
    std::mutex lock;
    std::condition_variable wake;
    bool leaving = false, busy = false;
    TD::OP_SmartRef<TD::OP_TOPDownloadResult> waiting;
    std::vector<uint8_t> shown;             ///< RGB, the first line on top
    int shownWidth = 0, shownHeight = 0;

    void run();
};
