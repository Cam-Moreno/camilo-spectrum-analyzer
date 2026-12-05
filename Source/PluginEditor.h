#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"

class RejectResultEditing final : public juce::TextEditor::InputFilter
{
public:
    juce::String filterNewText(juce::TextEditor&, const juce::String&) override
    {
        return {};
    }
};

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
    void displayResult(const juce::String& text);
    void readSelectedBand();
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
    RejectResultEditing rejectResultEditing;\n    juce::TextEditor result;
    juce::Label bandLabel { {}, "Banda de frecuencia:" };
    juce::ComboBox bandSelector;
    juce::TextButton readBandButton { "Consultar banda seleccionada" };
    juce::TextButton fullButton { "Informe completo" };
    juce::TextButton peaksButton { "Leer lista de 10 picos" };
    juce::Label frequencyLabel { {}, "Frecuencia en Hz:" };
    juce::TextEditor frequencyInput;
    juce::TextButton frequencyButton { "Consultar frecuencia" };
    juce::TextButton fundamentalButton { "Detectar nota fundamental" };
    juce::TextButton startHistoryButton { "Iniciar captura nueva" };
    juce::TextButton stopHistoryButton { "Detener captura" };
    juce::TextButton historyReportButton { "Informe del historial" };
    juce::TextButton historyPeaksButton { "Picos del historial" };
    juce::TextButton clearHistoryButton { "Borrar historial" };
    juce::Label timelineResolutionLabel { {}, "Resolución temporal:" };
    juce::ComboBox timelineResolution;
    juce::TextButton timelineReadButton { "Leer posición seleccionada" };
    int selectedTimelineIndex = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
