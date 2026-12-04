#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class CamiloSpectrumAnalyzerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                          private juce::KeyListener
{
public:
    explicit CamiloSpectrumAnalyzerAudioProcessorEditor(CamiloSpectrumAnalyzerAudioProcessor&);
    ~CamiloSpectrumAnalyzerAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

private:
    void refreshAnalysis();
    void readBass();
    void readMids();
    void readHighs();
    void readFullReport();
    void readTopPeak(int index);
    void readTopPeaksList();
    void readCustomFrequency();
    void readFundamentalNote();
    juce::String makeAnalysisText() const;

    CamiloSpectrumAnalyzerAudioProcessor& audioProcessor;
    juce::Label heading;
    juce::TextEditor result;
    juce::TextButton bassButton { "Leer graves (F1)" };
    juce::TextButton midsButton { "Leer medios (F2)" };
    juce::TextButton highsButton { "Leer agudos (F3)" };
    juce::TextButton fullButton { "Informe completo (F4)" };
    juce::TextButton peaksButton { "Leer lista de 10 picos (F5)" };
    juce::Label frequencyLabel { {}, "Frecuencia en Hz:" };
    juce::TextEditor frequencyInput;
    juce::TextButton frequencyButton { "Consultar frecuencia (F6)" };
    juce::TextButton fundamentalButton { "Detectar nota fundamental (F7)" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
