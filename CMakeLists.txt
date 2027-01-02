cmake_minimum_required(VERSION 3.22)

# has to be known before project()
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

project(Torch VERSION 0.36.6 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8 /bigobj)
endif()

# Tracktion Engine 3.2.0 and exactly the JUCE commit it was released against.
include(FetchContent)
FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        19edd538429c93d277bf95b55aaa7e3eb545f951)
FetchContent_Declare(tracktion
    GIT_REPOSITORY https://github.com/Tracktion/tracktion_engine.git
    GIT_TAG        v3.2.0
    GIT_SHALLOW    TRUE
    GIT_SUBMODULES ""
    SOURCE_SUBDIR  modules)
FetchContent_MakeAvailable(juce tracktion)

# Tracktion Engine 3.2.0 puts the first samples of a compressed file (FLAC) into the wrong place where a clip does not
# begin exactly with a block: BufferedAudioReader forgets startOffsetInDestBuffer. Its own sources stay as they are;
# a corrected copy of this one file is made in the build folder and compiled instead.
set(ND_ENGINE_DIR "${tracktion_SOURCE_DIR}/modules/tracktion_engine")
set(ND_FIXED_DIR "${CMAKE_BINARY_DIR}/fixed")
function(nd_fixed_copy from to old new)
    file(READ "${from}" text)
    string(REPLACE "${old}" "${new}" fixed "${text}")
    if(fixed STREQUAL text)
        message(FATAL_ERROR "${from} is not the version this correction was written for")
    endif()
    file(CONFIGURE OUTPUT "${to}" CONTENT "${fixed}" @ONLY)
endfunction()
nd_fixed_copy("${ND_ENGINE_DIR}/audio_files/tracktion_BufferedAudioReader.cpp" "${ND_FIXED_DIR}/nd_BufferedAudioReader.cpp"
    "destSize.getFrameRange().size())"
    "static_cast<FrameCount> (startOffsetInDestBuffer) + destSize.getFrameRange().size())\n                              .getFrameRange ({ static_cast<FrameCount> (startOffsetInDestBuffer), static_cast<FrameCount> (startOffsetInDestBuffer + numSamples) })")
nd_fixed_copy("${ND_ENGINE_DIR}/tracktion_engine_audio_files.cpp" "${ND_FIXED_DIR}/nd_engine_audio_files.cpp"
    "audio_files/tracktion_BufferedAudioReader.cpp" "${ND_FIXED_DIR}/nd_BufferedAudioReader.cpp")
get_target_property(nd_sources tracktion_engine INTERFACE_SOURCES)
string(REGEX REPLACE "[^;<>:]*:?[^;<>:]*/tracktion_engine_audio_files\\.(cpp|mm)" "${ND_FIXED_DIR}/nd_engine_audio_files.cpp" nd_fixed_sources "${nd_sources}")
if(nd_fixed_sources STREQUAL nd_sources)
    message(FATAL_ERROR "The engine's own list of sources has changed")
endif()
set_target_properties(tracktion_engine PROPERTIES INTERFACE_SOURCES "${nd_fixed_sources}")

# Opus codec for the voice chat
set(OPUS_BUILD_SHARED_LIBRARY OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
FetchContent_Declare(opus
    GIT_REPOSITORY https://github.com/xiph/opus.git
    GIT_TAG        v1.6.1
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(opus)

# Ableton Link (GPLv2 or later)
FetchContent_Declare(abletonlink
    GIT_REPOSITORY https://github.com/Ableton/link.git
    GIT_TAG        Link-3.1.5
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(abletonlink)

# Rubber Band stretches audio (GPLv2 or later)
FetchContent_Declare(rubberband
    GIT_REPOSITORY https://github.com/breakfastquay/rubberband.git
    GIT_TAG        v4.0.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(rubberband)
add_library(rubberband_single STATIC ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp)
target_include_directories(rubberband_single PUBLIC ${rubberband_SOURCE_DIR})
if(MSVC)
    target_compile_definitions(rubberband_single PRIVATE NOMINMAX _USE_MATH_DEFINES)
    target_compile_options(rubberband_single PRIVATE /O2 /fp:fast)
else()
    target_compile_options(rubberband_single PRIVATE -O3 -ffast-math)
endif()

# LAME writes MP3 (LGPL). Only its encoder, and it lies in this folder.
file(GLOB LAME_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lame/libmp3lame/*.c)
add_library(lame_encoder STATIC ${LAME_SOURCES})
target_include_directories(lame_encoder PUBLIC third_party/lame/include PRIVATE third_party/lame third_party/lame/libmp3lame)
target_compile_definitions(lame_encoder PRIVATE HAVE_CONFIG_H=1)
if(MSVC)
    target_compile_options(lame_encoder PRIVATE /w /O2)
else()
    target_compile_options(lame_encoder PRIVATE -w -O3)
endif()

# RNNoise takes noise out of the voice chat (BSD). The code of v0.1.1 with its small network.
file(GLOB RNNOISE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rnnoise/*.c)
add_library(rnnoise STATIC ${RNNOISE_SOURCES})
target_include_directories(rnnoise PUBLIC third_party/rnnoise)
if(MSVC)
    target_compile_definitions(rnnoise PRIVATE _USE_MATH_DEFINES)
    target_compile_options(rnnoise PRIVATE /w /O2 /fp:fast)
else()
    target_compile_options(rnnoise PRIVATE -w -O3)
endif()

# ARA 2.2, for plugins such as Melodyne (Apache 2.0). Both parts have to lie next to each other under these names.
foreach(part ARA_API ARA_Library)
    string(TOLOWER ${part} name)
    set(tag_ARA_API     d8a3d608e5243255aea40b1d40654d3b2c66af71)
    set(tag_ARA_Library ac1beaa7a3b58c8b970628c40c8fe823f8bec573)
    FetchContent_Declare(${name}
        GIT_REPOSITORY https://github.com/Celemony/${part}.git
        GIT_TAG        ${tag_${part}}
        SOURCE_DIR     ${CMAKE_BINARY_DIR}/_deps/ara/${part}
        SOURCE_SUBDIR  none)
    FetchContent_MakeAvailable(${name})
endforeach()
get_filename_component(ARA_DIR ${ara_api_SOURCE_DIR} DIRECTORY)

# Whisper turns speech into text for the assistant (MIT). Only the processor, so that one program runs everywhere.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)
set(GGML_METAL OFF CACHE BOOL "" FORCE)
set(GGML_BLAS OFF CACHE BOOL "" FORCE)
set(GGML_CCACHE OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
FetchContent_Declare(whisper
    GIT_REPOSITORY https://github.com/ggml-org/whisper.cpp.git
    GIT_TAG        v1.9.6
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(whisper)

# ASIO drivers on Windows. Steinberg offers this SDK under GPLv3, which fits this project.
if(WIN32)
    FetchContent_Declare(asiosdk
        GIT_REPOSITORY https://github.com/audiosdk/asio.git
        GIT_TAG        496a0765b8bb9c26f764f22f9a9712a937177db2)
    FetchContent_MakeAvailable(asiosdk)
endif()

# OpenH264 is the video of the session (BSD). Plain C++ without assembler, so nothing else is needed to build it. Its parts have headers with
# the same names, so each is built for itself.
FetchContent_Declare(openh264
    GIT_REPOSITORY https://github.com/cisco/openh264.git
    GIT_TAG        v2.6.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(openh264)
set(H264_DIR ${openh264_SOURCE_DIR}/codec)
add_library(h264 STATIC)
foreach(part common processing encoder decoder)
    file(GLOB_RECURSE H264_SOURCES ${H264_DIR}/${part}/*.cpp)
    list(FILTER H264_SOURCES EXCLUDE REGEX "DllEntry|/x86/|/arm|/mips/|/loongarch/")
    add_library(h264_${part} OBJECT ${H264_SOURCES})
    target_include_directories(h264_${part} PRIVATE ${H264_DIR}/api/wels ${H264_DIR}/common/inc ${H264_DIR}/${part}/core/inc ${H264_DIR}/${part}/plus/inc
        ${H264_DIR}/processing/interface ${H264_DIR}/processing/src/common ${H264_DIR}/processing/src/vaacalc)
    if(MSVC)
        target_compile_definitions(h264_${part} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
        target_compile_options(h264_${part} PRIVATE /w /O2)
    else()
        target_compile_options(h264_${part} PRIVATE -w -O3)
    endif()
    target_sources(h264 PRIVATE $<TARGET_OBJECTS:h264_${part}>)
endforeach()
target_include_directories(h264 PUBLIC ${H264_DIR}/api/wels)

set(ND_JUCE_DEFS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_MODAL_LOOPS_PERMITTED=1)     # the tests wait for plugins with a message loop

set(ND_CORE_SOURCES
    src/core/Document.cpp src/core/Draw.cpp src/core/Fade.cpp src/core/Tempo.cpp src/core/ExternalClock.cpp
    src/core/History.cpp src/core/Actions.cpp
    src/core/Automation.cpp
    src/core/Edits.cpp src/core/Silence.cpp src/core/Midi.cpp src/core/MidiImport.cpp
    src/core/Conflict.cpp
    src/core/Effects.cpp src/core/Pads.cpp src/core/Slices.cpp src/core/Setup.cpp
    src/core/Freeze.cpp
    src/core/ProjectImport.cpp src/core/ReaperImport.cpp src/core/AbletonImport.cpp src/core/StudioOneImport.cpp src/core/ProToolsImport.cpp src/core/FlStudioImport.cpp src/core/DawProjectImport.cpp
    src/core/Routing.cpp src/core/Warp.cpp src/core/ControlMap.cpp src/core/LiveKeys.cpp
    src/net/Wire.cpp src/net/Air.cpp src/net/Invite.cpp src/net/Internet.cpp src/net/Nearby.cpp
    src/net/Server.cpp src/net/ChatLog.cpp
    src/net/Client.cpp
    src/net/FileSync.cpp src/net/ProjectFolder.cpp src/net/StoredProject.cpp src/net/RackFile.cpp src/net/Transfer.cpp src/net/Pieces.cpp src/net/LineTest.cpp src/net/PeerShare.cpp)

# ---- everything the app and the tests share (JUCE and the engine compile once)
add_library(nd_shared STATIC ${ND_CORE_SOURCES}
    src/app/Keymap.cpp src/app/KeyPiano.cpp src/app/KeySets.cpp
    src/app/WaveMaps.cpp src/app/Gif.cpp
    src/engine/EngineBridge.cpp src/engine/Metronome.cpp src/engine/MidiOuts.cpp src/engine/ClockOut.cpp src/engine/Sampler.cpp src/engine/ShowFeed.cpp src/net/OscLink.cpp src/net/ShowNet.cpp
    src/engine/PluginLibrary.cpp
    src/engine/TrackFreezer.cpp
    src/engine/Ara.cpp src/engine/ClipEq.cpp src/engine/Aiff.cpp src/engine/Lossless.cpp src/engine/Consolidate.cpp src/engine/Warper.cpp src/engine/Finish.cpp src/engine/Spectrum.cpp src/engine/RenderJob.cpp src/engine/CarryOver.cpp src/engine/AheadDevice.cpp
    src/engine/PluginState.cpp
    src/aaf/AafExport.cpp
    src/aaf/CompoundFile.cpp
    src/aaf/Template.cpp
    src/voice/VoiceLink.cpp src/voice/InputShare.cpp
    src/voice/Cleaner.cpp
    src/video/VideoCodec.cpp src/video/VideoSource.cpp src/video/VideoLink.cpp
    src/ai/Tools.cpp src/ai/Guide.cpp src/ai/Assistant.cpp src/ai/Claude.cpp src/ai/ClaudeCode.cpp src/ai/Program.cpp src/ai/Mcp.cpp src/ai/Speech.cpp
    src/voice/DeviceGuard.cpp src/voice/SteadyDevice.cpp src/voice/VoiceChat.cpp)
if(WIN32)
    target_compile_definitions(nd_shared PUBLIC JUCE_ASIO=1)
    target_include_directories(nd_shared PRIVATE ${asiosdk_SOURCE_DIR}/common)
endif()
target_include_directories(nd_shared PUBLIC src ${ARA_DIR})
target_include_directories(nd_shared PRIVATE ${ND_ENGINE_DIR})     # for the corrected copy above
target_include_directories(nd_shared PRIVATE ${juce_SOURCE_DIR}/modules/juce_audio_processors/format_types/VST3_SDK)
target_include_directories(nd_shared PRIVATE
    ${abletonlink_SOURCE_DIR}/include
    ${abletonlink_SOURCE_DIR}/modules/asio-standalone/asio/include)
target_compile_definitions(nd_shared
    PUBLIC  ${ND_JUCE_DEFS}
            JUCE_STANDALONE_APPLICATION=1
            JUCE_PLUGINHOST_VST3=1
            JUCE_PLUGINHOST_ARA=1
            $<$<PLATFORM_ID:Darwin>:JUCE_PLUGINHOST_AU=1>
            TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=1
            TRACKTION_ENABLE_ABLETON_LINK=1
    INTERFACE $<TARGET_PROPERTY:nd_shared,COMPILE_DEFINITIONS>)
target_include_directories(nd_shared INTERFACE $<TARGET_PROPERTY:nd_shared,INCLUDE_DIRECTORIES>)
target_link_libraries(nd_shared
    PRIVATE tracktion::tracktion_core tracktion::tracktion_graph tracktion::tracktion_engine
            juce::juce_audio_devices juce::juce_audio_processors juce::juce_audio_utils
            juce::juce_audio_formats juce::juce_cryptography juce::juce_gui_extra juce::juce_dsp juce::juce_osc opus rubberband_single lame_encoder rnnoise whisper h264
    PUBLIC  juce::juce_recommended_config_flags)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(nd_shared PUBLIC atomic)
else()
    target_link_libraries(nd_shared PRIVATE juce::juce_video)       # cameras
    target_compile_definitions(nd_shared PUBLIC JUCE_USE_CAMERA=1)
endif()
# only for recording from a camera, which Torch does not do, and some Windows have no such library: it must start there too
if(MSVC)
    target_link_libraries(nd_shared PUBLIC delayimp)
    target_link_options(nd_shared PUBLIC /DELAYLOAD:WMVCore.dll)
endif()

# ---- the application
juce_add_gui_app(Torch
    PRODUCT_NAME "TORCH"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon-small.png"
    BUNDLE_ID "io.github.neurosound9.torch"
    COMPANY_NAME "neurosound9"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "TORCH uses the audio input for recording"
    CAMERA_PERMISSION_ENABLED TRUE
    CAMERA_PERMISSION_TEXT "TORCH uses the camera when you share it with the others")
target_sources(Torch PRIVATE
    src/app/Main.cpp
    src/app/Session.cpp src/app/SessionTogether.cpp src/app/SessionLive.cpp src/app/SessionSetup.cpp src/app/OscPage.cpp src/app/Remote.cpp src/app/People.cpp src/app/FloatWindow.cpp src/app/PencilShapes.cpp src/app/SessionAi.cpp src/app/AiPanel.cpp
    src/app/StartScreen.cpp
    src/app/Look.cpp
    src/app/Workspace.cpp src/app/NameGuard.cpp src/app/Touch.cpp src/app/KeysPage.cpp src/app/MidiPage.cpp src/app/ShowPage.cpp src/app/SessionShow.cpp src/app/PadRack.cpp src/app/PadEditor.cpp src/app/PadBrowser.cpp src/app/CheckPage.cpp src/app/ClipEqPanel.cpp src/app/SilencePanel.cpp src/app/RenderPanel.cpp src/app/TakeOverPanel.cpp
    src/app/Timeline.cpp
    src/app/MidiEditor.cpp
    src/app/Mixer.cpp src/app/Matrix.cpp src/app/MediaPanel.cpp src/app/TransferList.cpp src/app/ActionList.cpp src/app/SessionActions.cpp src/app/SessionMedia.cpp src/app/SessionPads.cpp src/app/TrackTools.cpp src/app/ClickPanel.cpp src/app/ClipMenu.cpp src/app/MapOverlay.cpp src/app/ChatPanel.cpp src/app/Videos.cpp
    src/app/PluginWindow.cpp src/app/PluginPage.cpp src/app/WindowInput.cpp src/app/Outside.cpp $<$<PLATFORM_ID:Darwin>:src/app/Outside.mm> $<$<PLATFORM_ID:Darwin>:src/app/WindowInput.mm>)
target_compile_definitions(Torch PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Torch,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Torch,JUCE_VERSION>")
target_link_libraries(Torch PRIVATE nd_shared $<$<PLATFORM_ID:Windows>:comctl32>)

# the letters of the interface, each file as its makers publish it
juce_add_binary_data(TorchFonts HEADER_NAME TorchFonts.h NAMESPACE TorchFonts SOURCES
    resources/fonts/SpaceGrotesk-Medium.ttf resources/fonts/GeistMono-Regular.ttf resources/fonts/GeistMono-Light.ttf resources/fonts/IBMPlexMono-Regular.ttf)
target_link_libraries(Torch PRIVATE TorchFonts)

# TorchLink is the way over the internet. For Windows it comes ready made with the source; elsewhere cargo makes it, if it is there.
if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/link/windows/TORCHLink.exe)
    set(TORCH_LINK ${CMAKE_CURRENT_SOURCE_DIR}/third_party/link/windows/TORCHLink.exe)
else()
    find_program(CARGO cargo HINTS $ENV{HOME}/.cargo/bin)
    if(CARGO)
        set(TORCH_LINK ${CMAKE_BINARY_DIR}/link/release/TORCHLink${CMAKE_EXECUTABLE_SUFFIX})
        add_custom_command(OUTPUT ${TORCH_LINK}
            COMMAND ${CARGO} build --release --locked --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/tools/link/Cargo.toml --target-dir ${CMAKE_BINARY_DIR}/link
            DEPENDS tools/link/src/main.rs tools/link/Cargo.toml tools/link/Cargo.lock VERBATIM)
    else()
        message(WARNING "Without Rust (cargo) there is no TORCHLink: TORCH works in the local network only, not over the internet")
    endif()
endif()
if(TORCH_LINK)
    add_custom_target(TorchLink DEPENDS ${TORCH_LINK})
    add_dependencies(Torch TorchLink)
    add_custom_command(TARGET Torch POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TORCH_LINK} $<TARGET_FILE_DIR:Torch>)

    # Torch also carries it inside, for the case that it gets lost there
    get_filename_component(TORCH_LINK_DIR ${TORCH_LINK} DIRECTORY)
    get_filename_component(TORCH_LINK_NAME ${TORCH_LINK} NAME)
    set(TORCH_LINK_ZIP ${CMAKE_BINARY_DIR}/link/TorchLink.zip)
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/link)
    add_custom_command(OUTPUT ${TORCH_LINK_ZIP}
        COMMAND ${CMAKE_COMMAND} -E tar cf ${TORCH_LINK_ZIP} --format=zip ${TORCH_LINK_NAME}
        WORKING_DIRECTORY ${TORCH_LINK_DIR} DEPENDS ${TORCH_LINK} VERBATIM)
    juce_add_binary_data(TorchLinkData HEADER_NAME TorchLinkData.h NAMESPACE TorchLinkData SOURCES ${TORCH_LINK_ZIP})
    add_dependencies(TorchLinkData TorchLink)
    target_link_libraries(Torch PRIVATE TorchLinkData)
    target_compile_definitions(Torch PRIVATE TORCH_LINK_INSIDE=1)
endif()

# ---- the plugin for TouchDesigner: a program of its own, without any code of TORCH or JUCE, see touchdesigner/LICENSE.txt
if(WIN32 OR APPLE)
    # one for the sound and all that is a number, one for the pictures
    foreach(part CHOP TOP)
        set(plugin TorchTouchDesigner${part})
        set(plugin_name "TORCH-TouchDesigner$<$<STREQUAL:${part},TOP>:-Video>")
        add_library(${plugin} MODULE touchdesigner/Torch${part}.cpp)
        target_compile_features(${plugin} PRIVATE cxx_std_20)
        set_target_properties(${plugin} PROPERTIES PREFIX "" OUTPUT_NAME "${plugin_name}" MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        if(APPLE)
            set_target_properties(${plugin} PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION "plugin")
            set_source_files_properties(touchdesigner/Torch${part}.cpp PROPERTIES LANGUAGE OBJCXX)
            add_custom_command(TARGET ${plugin} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_BUNDLE_DIR:${plugin}> $<TARGET_FILE_DIR:Torch>/${plugin_name}.plugin)
        else()
            target_link_libraries(${plugin} PRIVATE ws2_32)
            add_custom_command(TARGET ${plugin} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:${plugin}> $<TARGET_FILE_DIR:Torch>)
        endif()
    endforeach()
endif()

# ---- stand-alone server without GUI or audio
juce_add_console_app(TorchServer PRODUCT_NAME "TORCHServer")
set_target_properties(TorchServer PROPERTIES OUTPUT_NAME "TORCHServer")
target_sources(TorchServer PRIVATE src/ServerMain.cpp src/core/Document.cpp src/core/Draw.cpp src/core/Fade.cpp src/core/Tempo.cpp src/core/Edits.cpp src/core/Automation.cpp src/core/Warp.cpp src/core/History.cpp src/core/Conflict.cpp src/net/Wire.cpp src/net/Air.cpp src/net/Invite.cpp src/net/Internet.cpp src/net/Nearby.cpp src/net/Server.cpp src/net/ChatLog.cpp src/net/ProjectFolder.cpp src/net/Transfer.cpp src/net/Pieces.cpp src/net/LineTest.cpp)
target_include_directories(TorchServer PRIVATE src)
target_compile_definitions(TorchServer PRIVATE ${ND_JUCE_DEFS})
target_link_libraries(TorchServer PRIVATE juce::juce_core juce::juce_cryptography juce::juce_recommended_config_flags)

# ---- tests
enable_testing()
juce_add_console_app(TorchTests PRODUCT_NAME "TorchTests")
target_sources(TorchTests PRIVATE tests/Tests.cpp src/app/Touch.cpp src/app/WindowInput.cpp $<$<PLATFORM_ID:Darwin>:src/app/WindowInput.mm> src/app/NameGuard.cpp)
target_compile_definitions(TorchTests PRIVATE TORCH_TESTS_FOLDER="${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_link_libraries(TorchTests PRIVATE nd_shared $<$<PLATFORM_ID:Windows>:comctl32>)
if(TORCH_LINK)
    add_dependencies(TorchTests TorchLink)
    target_link_libraries(TorchTests PRIVATE TorchLinkData)
    target_compile_definitions(TorchTests PRIVATE TORCH_LINK_INSIDE=1)
    add_custom_command(TARGET TorchTests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TORCH_LINK} $<TARGET_FILE_DIR:TorchTests>)
endif()
foreach(suite sampler rack tempomarkers catch document midi editing devices pictures keys copying clipeq warp controls routing groups mixing render click splitting takingover clicks touch names history regions oldprojects actions conflicts reaper reaperplugins ableton studioone protools flstudio folder playlists network connecting internet together listening files passing lossless voice video sound cleaner live engine automation freeze aaf ahead external fades library waves recording livekeys midisetup setup deviceguard pieces ownversion pads neurorack sidechain show dawproject loops tempo pencil assistant mcp claudecode ara reaperreal carryover plugins)
    add_test(NAME ${suite} COMMAND TorchTests ${suite})
endforeach()
