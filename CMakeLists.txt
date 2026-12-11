cmake_minimum_required(VERSION 3.22)
project(CamiloSpectrumAnalyzer VERSION 0.3.0 LANGUAGES C CXX)

if (MSVC)
    # Link the Visual C++ runtime statically, so the plugin loads on a machine that
    # does not have the Visual C++ Redistributable installed.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # Keep debugging symbols (a .pdb) for Release builds so a crash report can be analysed.
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} /Zi")
    foreach(kind SHARED MODULE EXE)
        set(CMAKE_${kind}_LINKER_FLAGS_RELEASE "${CMAKE_${kind}_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")
    endforeach()
endif()

# Sanitizers for the unit tests (GCC/Clang only), for example:
#   -DCAMILO_SANITIZE=address,undefined,float-cast-overflow   or   -DCAMILO_SANITIZE=thread
# Only the project's own sources are instrumented: JUCE's very large translation
# units need far more memory than a typical CI runner has when instrumented.
set(CAMILO_SANITIZE "" CACHE STRING "Comma-separated -fsanitize= list for the tests")
if (CAMILO_SANITIZE AND NOT MSVC)
    set(CAMILO_SANITIZE_COMPILE_FLAGS "-fsanitize=${CAMILO_SANITIZE};-fno-omit-frame-pointer;-fno-sanitize-recover=all")
    set_source_files_properties(
        Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/SpectrumAnalysis.cpp
        Source/SpeechService.cpp Source/SpectrumAnalyser.cpp Source/DiagnosticLog.cpp Source/Shortcuts.cpp Source/Reports.cpp Tests/AnalyzerTests.cpp
        PROPERTIES COMPILE_OPTIONS "${CAMILO_SANITIZE_COMPILE_FLAGS}")
    add_link_options(-fsanitize=${CAMILO_SANITIZE})
endif()

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6 # commit 51a8a6d7aeae7326956d747737ccf1575e61e209 (checked by the CI)
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(CamiloSpectrumAnalyzer
    COMPANY_NAME "Camilo"
    BUNDLE_ID "com.camilo.spectrumanalyzer"
    PLUGIN_MANUFACTURER_CODE Cami
    PLUGIN_CODE CsAn
    FORMATS VST3
    VST3_CATEGORIES Fx Analyzer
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
    Source/SpectrumAnalysis.cpp
    Source/SpeechService.cpp
    Source/SpectrumAnalyser.cpp
    Source/DiagnosticLog.cpp
    Source/Shortcuts.cpp
    Source/Reports.cpp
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

# Optional unit tests for the analysis code (no host or audio device needed):
#   cmake -S . -B build -DCAMILO_BUILD_TESTS=ON
#   cmake --build build --target CamiloAnalyzerTests
option(CAMILO_BUILD_TESTS "Build the analysis unit tests" OFF)
if (CAMILO_BUILD_TESTS)
    # Plain executable that reuses the plugin's compiled code and JuceHeader.h.
    add_executable(CamiloAnalyzerTests Tests/AnalyzerTests.cpp)
    target_compile_features(CamiloAnalyzerTests PUBLIC cxx_std_17)
    target_compile_definitions(CamiloAnalyzerTests PRIVATE
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
    )
    if (MSVC)
        target_compile_options(CamiloAnalyzerTests PRIVATE /utf-8)
    endif()
    # The tests pump the message loop for a fixed time (MessageManager::runDispatchLoopUntil).
    target_compile_definitions(CamiloSpectrumAnalyzer PUBLIC JUCE_MODAL_LOOPS_PERMITTED=1)
    target_include_directories(CamiloAnalyzerTests PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/CamiloSpectrumAnalyzer_artefacts/JuceLibraryCode")
    target_link_libraries(CamiloAnalyzerTests PRIVATE
        CamiloSpectrumAnalyzer
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_recommended_config_flags
    )
endif()
