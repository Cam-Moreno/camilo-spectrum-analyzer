#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class CamiloSpectrumAnalyzerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                          private juce::Timer,
                                                          private juce::KeyListener
{
public:
    explicit CamiloSpectrumAnalyzerAudioProcessorEditor(CamiloSpectrumAnalyzerAudioProcessor&);
    ~CamiloSpectrumAnalyzerAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

private:
    void timerCallback() override;
    void refreshAnalysis(bool focusResults = false);
    juce::String makeAnalysisText() const;

    CamiloSpectrumAnalyzerAudioProcessor& audioProcessor;
    juce::Label heading;
    juce::TextEditor result;
    juce::TextButton readButton { "Leer análisis (R)" };
    juce::ToggleButton automaticRead { "Actualizar lectura automáticamente" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
