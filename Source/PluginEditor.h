#pragma once
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "Utf8.h"

class RejectResultEditing final : public juce::TextEditor::InputFilter
{
public:
    juce::String filterNewText(juce::TextEditor&, const juce::String&) override
    {
        return {};
    }
};

// A TextEditor that lets the plugin-wide Ctrl+Alt shortcuts through. Without
// this, Ctrl+Alt+Space is swallowed as a typed space while a text box has focus.
class ShortcutAwareTextEditor : public juce::TextEditor
{
public:
    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto modifiers = key.getModifiers();
        if (modifiers.isCtrlDown() && modifiers.isAltDown())
            return false;
        return juce::TextEditor::keyPressed(key);
    }
};

// Results box: keeps the native caret for screen-reader navigation, allows
// selecting and copying, and blocks every way of modifying the text.
class ResultTextEditor final : public ShortcutAwareTextEditor
{
public:
    bool keyPressed(const juce::KeyPress& key) override;
    void addPopupMenuItems(juce::PopupMenu& menu, const juce::MouseEvent*) override;
    void performPopupMenuAction(int menuItemID) override;
};

class CamiloSpectrumAnalyzerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                          private juce::KeyListener
{
public:
    explicit CamiloSpectrumAnalyzerAudioProcessorEditor(CamiloSpectrumAnalyzerAudioProcessor&);
    ~CamiloSpectrumAnalyzerAudioProcessorEditor() override = default;

    void paint(juce::Graphics&) override;
    void resized() override;
    using juce::Component::keyPressed;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

private:
    void refreshAnalysis();
    void displayResult(const juce::String& text);
    void speak(const juce::String& message);
    // Shows the text, then speaks it through NVDA a moment later so the focus
    // announcement caused by showing it does not cut the message off.
    void announce(const juce::String& message);
    void readSelectedBand();
    void readFullReport();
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
    juce::GroupComponent liveGroup { "liveGroup", "Análisis en vivo"_u };
    juce::GroupComponent tuningGroup { "tuningGroup", "Frecuencia y afinación"_u };
    juce::GroupComponent historyGroup { "historyGroup", "Captura e historial"_u };
    juce::GroupComponent outputGroup { "outputGroup", "Resultados"_u };
    RejectResultEditing rejectResultEditing;
    ResultTextEditor result;
    juce::Label bandLabel { {}, "Banda de frecuencia:"_u };
    juce::ComboBox bandSelector;
    juce::TextButton readBandButton { "Consultar banda seleccionada"_u };
    juce::TextButton fullButton { "Informe completo"_u };
    juce::TextButton peaksButton { "Leer lista de 10 picos"_u };
    juce::Label frequencyLabel { {}, "Frecuencia en Hz:"_u };
    ShortcutAwareTextEditor frequencyInput;
    juce::TextButton frequencyButton { "Consultar frecuencia"_u };
    juce::TextButton fundamentalButton { "Detectar nota fundamental"_u };
    juce::Label octaveLabel { {}, "Numeración de octavas:"_u };
    juce::ComboBox octaveSelector;
    juce::TextButton startHistoryButton { "Iniciar captura nueva"_u };
    juce::TextButton stopHistoryButton { "Detener captura"_u };
    juce::TextButton historyReportButton { "Informe del historial"_u };
    juce::TextButton historyPeaksButton { "Picos del historial"_u };
    juce::TextButton clearHistoryButton { "Borrar historial"_u };
    juce::Label timelineResolutionLabel { {}, "Resolución temporal:"_u };
    juce::ComboBox timelineResolution;
    juce::TextButton timelineReadButton { "Leer posición seleccionada"_u };
    int selectedTimelineIndex = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
