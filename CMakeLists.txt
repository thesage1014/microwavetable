cmake_minimum_required(VERSION 3.22)
# Windows: link the C++ runtime into the plugin so it runs without the Visual C++ redistributable installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(MicroWavetable VERSION 0.2.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# JUCE: use -DJUCE_DIR=/path/to/JUCE to build against a local copy, otherwise it is fetched.
if(JUCE_DIR)
  add_subdirectory(${JUCE_DIR} JUCE)
else()
  include(FetchContent)
  FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 9.0.7 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(juce)
endif()

# The web page that is the plugin's face, compiled into the binary.
juce_add_binary_data(MicroWavetableUI SOURCES ui/index.html ui/three.min.js ui/bunny.raw)
set_target_properties(MicroWavetableUI PROPERTIES POSITION_INDEPENDENT_CODE ON)

juce_add_plugin(MicroWavetable
  COMPANY_NAME "Eric Pugh"
  BUNDLE_ID com.ericpugh.microwavetable
  PLUGIN_MANUFACTURER_CODE Epgh
  PLUGIN_CODE Mwt1
  PRODUCT_NAME "Micro-wavetable"
  FORMATS VST3 Standalone
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  NEEDS_WEB_BROWSER TRUE
  NEEDS_WEBVIEW2 TRUE
  VST3_CATEGORIES Instrument Synth
  COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(MicroWavetable PRIVATE
  Source/PluginProcessor.cpp
  Source/PluginEditor.cpp)

target_compile_definitions(MicroWavetable PUBLIC
  JUCE_WEB_BROWSER=1
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)

target_link_libraries(MicroWavetable PRIVATE
  MicroWavetableUI
  juce::juce_audio_utils
  juce::juce_gui_extra
  PUBLIC
  juce::juce_recommended_config_flags
  juce::juce_recommended_warning_flags)

# Headless engine test, no JUCE needed:  cmake --build . --target engine_test
add_executable(engine_test EXCLUDE_FROM_ALL tests/engine_test.cpp)

# Headless plugin test (needs JUCE, no window): drives the processor with MIDI and checks the audio.
juce_add_console_app(processor_test PRODUCT_NAME "processor_test" NEEDS_WEB_BROWSER TRUE)
set_target_properties(processor_test PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(processor_test PRIVATE tests/processor_test.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(processor_test PRIVATE Source)
target_compile_definitions(processor_test PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(processor_test PRIVATE MicroWavetableUI juce::juce_audio_utils juce::juce_gui_extra juce::juce_recommended_config_flags)

# Window test (needs a display, e.g. xvfb): opens the real editor with the real web view, plays a note, takes a screenshot.
juce_add_gui_app(editor_test PRODUCT_NAME "editor_test" NEEDS_WEB_BROWSER TRUE)
set_target_properties(editor_test PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(editor_test PRIVATE tests/editor_test.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(editor_test PRIVATE Source)
target_compile_definitions(editor_test PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(editor_test PRIVATE MicroWavetableUI juce::juce_audio_utils juce::juce_gui_extra juce::juce_recommended_config_flags)

# Saved-state round trip with large objects (what a host stores in the project file).
juce_add_console_app(state_big PRODUCT_NAME "state_big" NEEDS_WEB_BROWSER TRUE)
set_target_properties(state_big PROPERTIES EXCLUDE_FROM_ALL TRUE)
target_sources(state_big PRIVATE tests/state_big.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(state_big PRIVATE Source)
target_compile_definitions(state_big PRIVATE JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1 JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(state_big PRIVATE MicroWavetableUI juce::juce_audio_utils juce::juce_gui_extra juce::juce_recommended_config_flags)
