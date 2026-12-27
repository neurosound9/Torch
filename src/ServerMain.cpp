#include "net/Server.h"
#include <csignal>
#include <iostream>

static std::atomic<bool> quit { false };

int main (int argc, char** argv)
{
    juce::ArgumentList args (argc, argv);
    const auto folder = args.getValueForOption ("--folder");
    auto password = args.getValueForOption ("--password");
    const auto port = args.getValueForOption ("--port");

    if (password.isEmpty())     // keeps it out of the process list
        password = juce::SystemStats::getEnvironmentVariable ("TORCH_PASSWORD", {});

    if (folder.isEmpty() || password.isEmpty())
    {
        std::cout << "TORCHServer --folder=<project folder> [--port=" << nd::defaultPort << "] [--password=<password>]\n"
                     "The password can also come from the environment variable TORCH_PASSWORD.\n";
        return 1;
    }

    nd::Server server ({ juce::File::getCurrentWorkingDirectory().getChildFile (folder), password,
                         port.isEmpty() ? nd::defaultPort : port.getIntValue(), {} });

    if (const auto r = server.start(); r.failed())
    {
        std::cerr << r.getErrorMessage() << std::endl;
        return 1;
    }

    std::signal (SIGINT,  [] (int) { quit = true; });
    std::signal (SIGTERM, [] (int) { quit = true; });
    std::cout << "Listening on port " << server.getPort() << std::endl;

    while (! quit)
        juce::Thread::sleep (100);
    return 0;
}
