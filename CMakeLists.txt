cmake_minimum_required(VERSION 3.22)
project(Driftloops VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(Driftloops
  PRODUCT_NAME "Driftloops"
  COMPANY_NAME "Driftloops"
  PLUGIN_MANUFACTURER_CODE Drft
  PLUGIN_CODE Dlp1
  FORMATS VST3 Standalone
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  VST3_CATEGORIES Instrument Synth)
target_sources(Driftloops PRIVATE Source/Plugin.cpp)
target_compile_definitions(Driftloops PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(Driftloops PRIVATE juce::juce_audio_utils juce::juce_dsp
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

juce_add_plugin(DriftloopsFX
  PRODUCT_NAME "Driftloops FX"
  COMPANY_NAME "Driftloops"
  PLUGIN_MANUFACTURER_CODE Drft
  PLUGIN_CODE Dlp2
  FORMATS VST3 Standalone
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT TRUE
  MICROPHONE_PERMISSION_ENABLED TRUE
  VST3_CATEGORIES Fx Delay)
target_sources(DriftloopsFX PRIVATE Source/Looper.cpp)
target_compile_definitions(DriftloopsFX PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(DriftloopsFX PRIVATE juce::juce_audio_utils juce::juce_dsp
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
