# SPDX-License-Identifier: GPL-3.0-only
#
# MD-One Bridge -- a VST3 and a standalone that talk to an M-VAVE FM-1 running
# this repository's firmware.
#
# LICENCE. JUCE under its free terms is GPL-3.0, so everything under plugin/ is
# GPL-3.0-only -- the same licence as firmware/. JUCE is NEVER vendored into
# this repository: it is fetched at configure time into the build tree, which
# .gitignore keeps out of git. dsp/ is MIT and nothing here flows into it; the
# dependency only ever points this way.
#
# BUILDING on the machine this was written on (cmake is not on PATH):
#
#   set CM="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\
#           Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
#   %CM% -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64
#   %CM% --build plugin/build --config Release
#
# JUCE is cloned by FetchContent. To reuse a clone you already have, pass
#   -DFETCHCONTENT_SOURCE_DIR_JUCE=C:/path/to/JUCE
# or set FM1_JUCE_PATH.

cmake_minimum_required(VERSION 3.22)

project(MDOneBridge VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    # The runtime has to match JUCE's, and the static CRT is what makes a VST3
    # loadable on a machine with no Visual Studio on it.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# --- JUCE ---------------------------------------------------------------------

set(FM1_JUCE_PATH "" CACHE PATH "An existing JUCE checkout to use instead of cloning one")
set(FM1_JUCE_TAG  "8.0.15" CACHE STRING "The JUCE tag to fetch when none is supplied")

include(FetchContent)

if(FM1_JUCE_PATH AND EXISTS "${FM1_JUCE_PATH}/CMakeLists.txt")
    message(STATUS "MD-One: using the JUCE at ${FM1_JUCE_PATH}")
    add_subdirectory("${FM1_JUCE_PATH}" "${CMAKE_BINARY_DIR}/juce-build" EXCLUDE_FROM_ALL)
else()
    message(STATUS "MD-One: fetching JUCE ${FM1_JUCE_TAG} (this is a large download)")
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        ${FM1_JUCE_TAG}
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# --- the protocol, with no JUCE in it -----------------------------------------
#
# Separate so it can be tested without a plugin host, and so that the one part
# of this that has to match the firmware byte for byte has no GUI framework
# anywhere near it.

add_library(mdone_protocol STATIC
    src/Fm1Protocol.cpp
    src/Fm1Telemetry.cpp
    src/Fm1ParameterDirectory.cpp
    src/Fm1Value.cpp
    src/Fm1Layout.cpp)
target_include_directories(mdone_protocol PUBLIC src)
set_target_properties(mdone_protocol PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(mdone_protocol_selftest tests/protocol_selftest.cpp src/Fm1Bank.cpp)
target_link_libraries(mdone_protocol_selftest PRIVATE mdone_protocol)

enable_testing()
add_test(NAME protocol_selftest COMMAND mdone_protocol_selftest)

# --- the plugin ---------------------------------------------------------------

juce_add_plugin(MDOneBridge
    PRODUCT_NAME                "MD-One Bridge"
    COMPANY_NAME                "fm1-laboratory"
    BUNDLE_ID                   "org.fm1laboratory.mdonebridge"
    PLUGIN_MANUFACTURER_CODE    Fm1L
    PLUGIN_CODE                 Md1b
    FORMATS                     VST3 Standalone
    VST3_CATEGORIES             Fx Analyzer
    # The instrument is class-compliant USB audio and the DAW already has its
    # output as an ordinary input, so this is an insert that passes audio
    # through untouched. The DEVICE is still reached over its own SysEx port
    # rather than the host's MIDI graph, and that does not change.
    IS_SYNTH                    FALSE
    #
    # TRUE SINCE 2026-12-12, and the old reasoning was wrong.
    #
    # This said FALSE because "it never asks the host for MIDI". But a
    # program change means "load a bank slot", and the bank is in THIS
    # PLUGIN -- the instrument holds one patch in flash. So the program
    # change was being played at the hardware's port purely so the firmware
    # could turn round and tell the plugin about it (49 PC). The round trip
    # bought nothing and cost the device's port having to be routed and
    # enabled in the DAW.
    #
    # The objection recorded against this was that changing the plugin's I/O
    # configuration would move delay compensation and desynchronise the
    # externally clocked gear. That was a conflation: PDC follows
    # getLatencySamples(), which is zero here and unaffected by an event
    # input bus. Nothing about the audio configuration moves.
    NEEDS_MIDI_INPUT            TRUE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    # TRUE SINCE 2026-12-07, AND IT COST FIVE WEEKS TO LEARN WHY.
    #
    # This was FALSE, so every build landed in plugin/build/ and nowhere else.
    # The VST3 the DAW actually loaded stayed at the 2026-10-31 build for the
    # next eight plugin commits -- including both device-selection fixes --
    # and the owner spent an evening unable to send a patch or move a control
    # from a plugin whose source had been fixed twice. A binary that is not
    # where the host looks for it is not built; it is only compiled.
    #
    # If a DAW holds the .vst3 the copy fails and the build fails with it.
    # That is the intended behaviour: a loud failure that says "close Live"
    # beats a silent success that ships nothing.
    COPY_PLUGIN_AFTER_BUILD     TRUE)

juce_generate_juce_header(MDOneBridge)

target_sources(MDOneBridge PRIVATE
    src/PluginProcessor.cpp
    src/PluginEditor.cpp
    src/Fm1Bridge.cpp
    src/Fm1UnitPick.cpp
    src/Fm1SendOnConnect.cpp
    src/Fm1Remote.cpp
    src/Fm1Librarian.cpp
    src/Fm1Bank.cpp
    src/Fm1BankPage.cpp
    src/Fm1DeviceProfile.cpp
    src/Fm1LookAndFeel.cpp
    src/Fm1ModPage.cpp
    src/Fm1SynthPages.cpp)

target_compile_definitions(MDOneBridge PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    # OFF, AND THE DAY MIDI INPUT WAS TURNED ON IT HAD TO BE.
    #
    # JUCE's VST3 wrapper defaults this to 1, which publishes every MIDI
    # controller as an automatable parameter: 16 channels x 130 of them,
    # 2080 extra lanes that appeared the moment NEEDS_MIDI_INPUT became
    # TRUE. The published count went from 521 to 2601 and 2080 of them were
    # continuous, which is how the host load test noticed.
    #
    # They are not wanted. This plugin reads MIDI to pick a bank slot; it
    # does not want the host automating controllers at it, and burying the
    # 520 controls that ARE real under four times as many that are not would
    # undo the whole point of publishing them.
    JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1)

# --- a host, loading the result -----------------------------------------------
#
# "It built" is not "a host loaded it". This console app is a real VST3 host:
# it scans the bundle, instantiates through the factory, runs audio, opens the
# editor and round-trips the project state.

juce_add_console_app(mdone_vst3_load_test PRODUCT_NAME "mdone_vst3_load_test")
target_sources(mdone_vst3_load_test PRIVATE tests/vst3_load_test.cpp)
target_compile_definitions(mdone_vst3_load_test PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_VST=0
    JUCE_PLUGINHOST_AU=0)
target_link_libraries(mdone_vst3_load_test PRIVATE
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags)
add_dependencies(mdone_vst3_load_test MDOneBridge_VST3)

# --- automation, against the real instrument ----------------------------------
#
# Drives the real Fm1BridgeProcessor -- the same class the VST3 wraps -- and
# checks that a host move reaches the instrument (confirmed by an independent
# DUMP), what it costs the instrument's own MIDI gap, and that a
# device-originated CHANGE reaches the host without provoking a write back.
# Backs the patch up first and restores it.

juce_add_console_app(mdone_automation_test PRODUCT_NAME "mdone_automation_test")
target_sources(mdone_automation_test PRIVATE
    tests/automation_test.cpp
    src/PluginProcessor.cpp
    src/PluginEditor.cpp
    src/Fm1Bridge.cpp
    src/Fm1UnitPick.cpp
    src/Fm1SendOnConnect.cpp
    src/Fm1Remote.cpp
    src/Fm1Librarian.cpp
    src/Fm1Bank.cpp
    src/Fm1BankPage.cpp
    src/Fm1DeviceProfile.cpp
    src/Fm1LookAndFeel.cpp
    src/Fm1ModPage.cpp
    src/Fm1SynthPages.cpp)
target_compile_definitions(mdone_automation_test PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(mdone_automation_test PRIVATE
    mdone_protocol
    juce::juce_audio_devices
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags)

# --- the transport, against the real instrument -------------------------------
#
# The same Fm1Bridge the plugin runs, with no plugin around it, so a transport
# fault and a plugin fault can be told apart. Reads only.

juce_add_console_app(mdone_device_probe PRODUCT_NAME "mdone_device_probe")
target_sources(mdone_device_probe PRIVATE tests/device_probe.cpp src/Fm1Bridge.cpp
                                      src/Fm1Librarian.cpp
    src/Fm1Bank.cpp src/Fm1DeviceProfile.cpp src/Fm1UnitPick.cpp)
target_compile_definitions(mdone_device_probe PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0)
target_link_libraries(mdone_device_probe PRIVATE
    mdone_protocol
    juce::juce_audio_devices
    PUBLIC
    juce::juce_recommended_config_flags)

target_link_libraries(MDOneBridge PRIVATE
    mdone_protocol
    juce::juce_audio_devices
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
