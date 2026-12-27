#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

/** What comes from other programs in ways that JUCE does not know. */

/** What was copied elsewhere and is no text. */
struct Pasted
{
    juce::Array<juce::File> files;
    juce::Image picture;
};
Pasted pasted();

/** A picture of any kind that this computer can read, such as WebP and HEIC, which JUCE cannot. */
juce::Image loadPicture (const juce::File&);

/** Files dropped on a window come in even where Windows usually keeps them out: when Torch runs as administrator, Explorer
    may not talk to it in the usual way, and the usual way can also be closed by a plugin or a driver. Then there is no
    preview while dragging, but the drop works. Does nothing on other systems, and nothing where the usual way is open. */
class FileDrops : private juce::ComponentMovementWatcher
{
public:
    explicit FileDrops (juce::Component& window);
    ~FileDrops() override;

private:
    juce::Component& window;
    void* handle = nullptr;
    void look();
    void componentMovedOrResized (bool, bool) override      {}
    void componentPeerChanged() override                    { look(); }
    void componentVisibilityChanged() override              { look(); }
};
