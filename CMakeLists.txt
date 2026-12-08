cmake_minimum_required(VERSION 3.15)

project(DrumBuddy VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if (APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Oldest macOS")
    set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "Intel and Apple silicon")
endif()

add_subdirectory(deps/juce)

# Steinberg's ASIO SDK (Windows, for low latency with audio interfaces): -DASIO_SDK_DIR=<folder with common/iasiodrv.h>
set(ASIO_SDK_DIR "" CACHE PATH "Steinberg ASIO SDK folder")

juce_add_gui_app(DrumBuddy
    PRODUCT_NAME "1 Man Band"
    COMPANY_NAME "BlindRyan"
    BUNDLE_ID "io.github.blindryan.drumbuddy"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "1 Man Band listens to your instrument to find your tempo and chords.")

target_sources(DrumBuddy PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/DrumEngine.cpp
    Source/DrumKit.cpp
    Source/Grooves.cpp
    Source/TempoListener.cpp
    Source/JamController.cpp
    Source/Instrument.cpp
    Source/Harmony.cpp
    Source/Band.cpp
    Source/ChordListener.cpp
    Source/LiveListener.cpp
    Source/ScreenReaderAnnouncer.cpp
    Source/ScreenReaderWindows.cpp)

juce_generate_juce_header(DrumBuddy)

target_compile_definitions(DrumBuddy PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_FLAC=1
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:DrumBuddy,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:DrumBuddy,JUCE_VERSION>")

if (WIN32 AND ASIO_SDK_DIR)
    target_compile_definitions(DrumBuddy PRIVATE JUCE_ASIO=1)
    target_include_directories(DrumBuddy PRIVATE "${ASIO_SDK_DIR}/common")
endif()

target_link_libraries(DrumBuddy PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_audio_devices
    juce::juce_audio_formats
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

# ─── The VST3 plugin: the same drummer, following the host's tempo and transport ───
juce_add_plugin(DrumBuddyPlugin
    PRODUCT_NAME "1 Man Band"
    COMPANY_NAME "BlindRyan"
    BUNDLE_ID "io.github.blindryan.drumbuddy.plugin"
    PLUGIN_MANUFACTURER_CODE Blry
    PLUGIN_CODE Drmb
    FORMATS VST3
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Drum)

target_sources(DrumBuddyPlugin PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/DrumEngine.cpp
    Source/DrumKit.cpp
    Source/Grooves.cpp
    Source/Instrument.cpp
    Source/Harmony.cpp
    Source/Band.cpp
    Source/ChordListener.cpp
    Source/LiveListener.cpp
    Source/ScreenReaderAnnouncer.cpp
    Source/ScreenReaderWindows.cpp)

juce_generate_juce_header(DrumBuddyPlugin)

target_compile_definitions(DrumBuddyPlugin PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_FLAC=1
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(DrumBuddyPlugin PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)
