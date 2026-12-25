cmake_minimum_required(VERSION 3.22)
project(Rev2Link VERSION 0.6.53)   # keep in step with Source/Version.h

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Use a local JUCE checkout if given, otherwise download it.
if(DEFINED JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
    add_subdirectory("${JUCE_DIR}" juce)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

if(NOT DEFINED REV2_FORMATS)
    if(APPLE)
        set(REV2_FORMATS AU VST3)
    else()
        set(REV2_FORMATS VST3)
    endif()
endif()

juce_add_plugin(Rev2Link
    COMPANY_NAME "Norcoast Audio"
    BUNDLE_ID "com.norcoast.rev2link"
    PLUGIN_MANUFACTURER_CODE NCAU
    PLUGIN_CODE Rv2L
    FORMATS ${REV2_FORMATS}
    PRODUCT_NAME "Rev2 Link"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice)

target_sources(Rev2Link PRIVATE
    Source/BuildStamp.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/Rev2AudioIn.cpp
    Source/Rev2Calibrator.cpp
    Source/Rev2Engine.cpp Source/Rev2Effects.cpp
    Source/Rev2Link.cpp
    Source/Rev2Params.cpp
    Source/Rev2Patch.cpp
    Source/Rev2SlotJob.cpp
    Source/Rev2Variations.cpp)

target_compile_definitions(Rev2Link PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_FLAC=1
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(Rev2Link
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_audio_devices
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Developer tool: renders the panel to a PNG without a plugin host.
option(REV2_BUILD_SHOT "Build the panel screenshot tool" OFF)
if(REV2_BUILD_SHOT)
    juce_add_console_app(Rev2Shot PRODUCT_NAME "Rev2Shot")
    target_sources(Rev2Shot PRIVATE Tools/Shot.cpp Tools/FxTest.cpp Tools/BugTest.cpp Source/BuildStamp.cpp
        Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/Rev2Link.cpp Source/Rev2AudioIn.cpp Source/Rev2Calibrator.cpp Source/Rev2Engine.cpp Source/Rev2Effects.cpp
        Source/Rev2Patch.cpp Source/Rev2Params.cpp Source/Rev2Variations.cpp Source/Rev2SlotJob.cpp)
    target_compile_definitions(Rev2Shot PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_FLAC=1)
    target_link_libraries(Rev2Shot PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_audio_devices
        juce::juce_recommended_config_flags)
endif()

# Plugin Doctor style bench: Tools/bench.py drives BenchRun (see Tools/BENCH-CRITERIA.md).
option(REV2_BUILD_BENCH "Build the BenchRun tool for Tools/bench.py" OFF)
if(REV2_BUILD_BENCH)
    juce_add_console_app(BenchRun PRODUCT_NAME "BenchRun")
    target_sources(BenchRun PRIVATE Tools/BenchRun.cpp Source/BuildStamp.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/Rev2Link.cpp Source/Rev2AudioIn.cpp Source/Rev2Calibrator.cpp Source/Rev2Engine.cpp Source/Rev2Effects.cpp
        Source/Rev2Patch.cpp Source/Rev2Params.cpp Source/Rev2Variations.cpp Source/Rev2SlotJob.cpp)
    target_compile_definitions(BenchRun PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_FLAC=1)
    target_link_libraries(BenchRun PRIVATE juce::juce_audio_utils juce::juce_dsp juce::juce_audio_devices juce::juce_recommended_config_flags)
endif()

# Recompile the build stamp every time, so the panel's version line shows when this copy was built.
add_custom_target(Rev2BuildStamp ALL COMMAND ${CMAKE_COMMAND} -E touch ${CMAKE_CURRENT_SOURCE_DIR}/Source/BuildStamp.cpp)
add_dependencies(Rev2Link Rev2BuildStamp)
