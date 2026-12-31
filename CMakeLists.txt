cmake_minimum_required(VERSION 3.22)

project(AJERRY_Channel_Strip VERSION 0.1.0 LANGUAGES C CXX)

include(CTest)

# AAX is opt-in because the proprietary SDK is not present in ordinary VST3 builds.
option(AJERRY_BUILD_AAX "Build the AAX plug-in format (requires the Avid AAX SDK)" OFF)
set(AJERRY_PLUGIN_FORMATS VST3 Standalone)
if(AJERRY_BUILD_AAX)
    if(NOT JUCE_AAX_SDK_PATH)
        message(FATAL_ERROR "AJERRY_BUILD_AAX=ON requires JUCE_AAX_SDK_PATH to point to the Avid AAX SDK.")
    endif()
    list(APPEND AJERRY_PLUGIN_FORMATS AAX)
endif()

# JUCE is expected as a sibling directory at the repository root.
# Patch only the pinned JUCE AAX wrapper; VST3/Standalone builds remain untouched.
if(AJERRY_BUILD_AAX)
    include(cmake/AjerryJuceAaxCompatibility.cmake)
endif()

add_subdirectory(JUCE)

juce_add_plugin(AJERRY
    COMPANY_NAME "AJERRY"
    BUNDLE_ID "com.ajerry.channelstrip"
    PLUGIN_MANUFACTURER_CODE Ajry
    PLUGIN_CODE Ajcs
    FORMATS ${AJERRY_PLUGIN_FORMATS}
    PRODUCT_NAME "AJERRY Channel Strip"
    DESCRIPTION "AJERRY eight-stage vocal channel strip"
    AAX_CATEGORY EQ Dynamics PitchShift Reverb Delay
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
)

target_sources(AJERRY
    PRIVATE
        Source/PluginProcessor.cpp
        Source/PluginEditor.cpp
)

target_compile_features(AJERRY PRIVATE cxx_std_20)

target_compile_definitions(AJERRY
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
)

if(BUILD_TESTING)
    add_executable(AJERRY_DSP_Tests Tests/DSPFoundationTests.cpp)
    target_compile_features(AJERRY_DSP_Tests PRIVATE cxx_std_20)
    add_test(NAME AJERRY_DSP_Foundation COMMAND AJERRY_DSP_Tests)
    target_link_libraries(AJERRY_DSP_Tests PRIVATE AJERRY juce::juce_audio_basics juce::juce_audio_processors)
    if(WIN32)
        target_link_libraries(AJERRY_DSP_Tests PRIVATE dbghelp)
    endif()
endif()

target_link_libraries(AJERRY
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)
