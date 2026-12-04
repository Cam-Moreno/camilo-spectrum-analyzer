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
    void startHistoryCapture();
    void stopHistoryCapture();
    void readHistoryReport();
    void readHistoryPeaks();
    void readTimelinePoint();
    void moveTimelineSelection(int offset);
    void clearHistory();
    juce::String makeAnalysisText() const;

    CamiloSpectrumAnalyzerAudioProcessor& audioProcessor;
    juce::Label heading;
    juce::GroupComponent liveGroup { "liveGroup", "Análisis en vivo" };
    juce::GroupComponent tuningGroup { "tuningGroup", "Frecuencia y afinación" };
    juce::GroupComponent historyGroup { "historyGroup", "Captura e historial" };
    juce::GroupComponent outputGroup { "outputGroup", "Resultados" };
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
    juce::TextButton startHistoryButton { "Iniciar captura nueva (F8)" };
    juce::TextButton stopHistoryButton { "Detener captura (F9)" };
    juce::TextButton historyReportButton { "Informe del historial (F10)" };
    juce::TextButton historyPeaksButton { "Picos del historial (F11)" };
    juce::TextButton clearHistoryButton { "Borrar historial (F12)" };
    juce::Label timelineResolutionLabel { {}, "Resolución temporal:" };
    juce::ComboBox timelineResolution;
    juce::TextButton timelineReadButton { "Leer posición seleccionada" };
    int selectedTimelineIndex = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
