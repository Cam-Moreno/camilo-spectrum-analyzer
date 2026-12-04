cmake_minimum_required(VERSION 3.22)
project(CamiloSpectrumAnalyzer VERSION 0.1.0 LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(CamiloSpectrumAnalyzer
    COMPANY_NAME "Camilo"
    BUNDLE_ID "com.camilo.spectrumanalyzer"
    PLUGIN_MANUFACTURER_CODE Cami
    PLUGIN_CODE CsAn
    FORMATS VST3
    PRODUCT_NAME "Camilo Spectrum Analyzer"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
)

juce_generate_juce_header(CamiloSpectrumAnalyzer)

target_sources(CamiloSpectrumAnalyzer PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
)

target_compile_features(CamiloSpectrumAnalyzer PUBLIC cxx_std_17)

# Keep Spanish accents and other Unicode text intact in MSVC string literals.
if (MSVC)
    target_compile_options(CamiloSpectrumAnalyzer PRIVATE /utf-8)
endif()
target_compile_definitions(CamiloSpectrumAnalyzer PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(CamiloSpectrumAnalyzer PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)
