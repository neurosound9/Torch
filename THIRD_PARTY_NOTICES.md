# Third-party components

TORCH as a whole is distributed under the GNU GPL, version 3 or later. It is built with the components below, each under its own licence. The exact versions are pinned in [CMakeLists.txt](CMakeLists.txt) and [tools/link/Cargo.lock](tools/link/Cargo.lock).

| Component | Used for | Licence |
| --- | --- | --- |
| [JUCE](https://github.com/juce-framework/JUCE) | Application framework | AGPLv3 |
| [Tracktion Engine 3.2.0](https://github.com/Tracktion/tracktion_engine) | Audio engine | GPLv3 |
| [Ableton Link 3.1.5](https://github.com/Ableton/link) | Tempo sync | GPLv2 or later |
| [Rubber Band 4.0.0](https://github.com/breakfastquay/rubberband) | Time stretching | GPLv2 or later |
| [ASIO SDK](https://github.com/audiosdk/asio) | Audio drivers on Windows | GPLv3 |
| [LAME 3.100](https://lame.sourceforge.io) | MP3 encoding | LGPL |
| [ARA SDK 2.2](https://github.com/Celemony/ARA_SDK) | ARA plugins | Apache 2.0 |
| [Opus 1.6.1](https://github.com/xiph/opus) | Voice and live audio | BSD |
| [OpenH264 2.6.0](https://github.com/cisco/openh264) | Camera and screen sharing | BSD |
| [RNNoise](https://github.com/xiph/rnnoise) | Voice noise removal | BSD |
| [whisper.cpp 1.9.6](https://github.com/ggml-org/whisper.cpp) | Speech recognition | MIT |
| [Space Grotesk, Geist Mono, IBM Plex Mono](resources/fonts) | Interface fonts | SIL Open Font License 1.1 |
| [iroh](https://github.com/n0-computer/iroh) and further Rust crates | Internet connection in TORCHLink | See each crate |

The TouchDesigner plugins (`touchdesigner/`) are separate programs, not part of TORCH: MIT licence, built with header files of Derivative Inc. under their Shared Use License (`touchdesigner/derivative`) and `stb_image_write.h` by Sean Barrett (public domain or MIT). See [touchdesigner/LICENSE.txt](touchdesigner/LICENSE.txt).

JUCE and Tracktion Engine contain further libraries, which are listed in their own repositories.
