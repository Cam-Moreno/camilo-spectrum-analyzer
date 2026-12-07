#pragma once
#include <JuceHeader.h>
#include <array>
#include <functional>
#include <vector>
#include "PluginProcessor.h"
#include "Shortcuts.h"
#include "SpeechService.h"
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

// The plugin window: a header with a status line, four tabs (live reading, capture,
// settings, help) and a results area that is always visible below them.
class CamiloSpectrumAnalyzerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                          private juce::KeyListener,
                                                          private juce::Timer
{
public:
    enum class Tab { live = 0, capture = 1, settings = 2, help = 3 };

    explicit CamiloSpectrumAnalyzerAudioProcessorEditor(
        CamiloSpectrumAnalyzerAudioProcessor&,
        std::unique_ptr<SpeechBackend> speechBackend = createPlatformSpeechBackend());
    ~CamiloSpectrumAnalyzerAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    using juce::Component::keyPressed;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

    // Looks for things worth writing to the diagnostic log (invalid input, audio
    // stopping or resuming) and refreshes the status line. Called by a timer.
    void checkHealth();
    // Brings the status line, capture state and timeline position up to date.
    void refreshStatus();

    void showTab(Tab tab, bool announceIt = true);
    Tab getCurrentTab() const noexcept { return currentTab; }
    // Runs the action of a keyboard shortcut. Returns true if it was handled.
    bool perform(shortcuts::Action action);

    // Where "copy" buttons put text. Tests replace it (a headless machine has no clipboard).
    void setClipboardWriter(std::function<void(const juce::String&)> writer) { clipboardWriter = std::move(writer); }

private:
    void timerCallback() override { checkHealth(); }

    // ---- building the window
    void buildHeader();
    void buildTabs();
    void buildLivePage();
    void buildCapturePage();
    void buildSettingsPage();
    void buildHelpPage();
    void buildResultArea();
    void fillTimelineWindowChoices();
    void layoutLivePage(juce::Rectangle<int> area);
    void layoutCapturePage(juce::Rectangle<int> area);
    void layoutSettingsPage(juce::Rectangle<int> area);

    // ---- output
    void displayResult(const juce::String& text);
    // Shows the text, then speaks it through NVDA a moment later so the focus
    // announcement caused by showing it does not cut the message off.
    void announce(const juce::String& message);
    // Speaks without touching the results box (confirmations, tab names).
    void speakOnly(const juce::String& message);
    void onSpeechResult(SpeechBackend::Result result);
    // Warning shown before live readings when no audio is arriving.
    juce::String liveReadingNotice() const;
    juce::String makeAnalysisText() const;
    juce::String makeDiagnosticsText() const;
    juce::String makeStatusText() const;
    juce::String makeCaptureStateText() const;
    juce::String makeTimelinePositionText() const;
    void setLabelText(juce::Label& label, const juce::String& text);

    // ---- live reading
    void refreshAnalysis();
    void readSelectedBand();
    void readFullReport();
    void readTopPeaksList();
    void readCustomFrequency();
    void readFundamentalNote();

    // ---- capture and timeline
    void toggleCapture();
    void startHistoryCapture();
    void stopHistoryCapture();
    void readHistoryReport();
    void readHistoryPeaks();
    void clearHistory();
    void readTimelinePoint();
    void moveTimelineSelection(int offset);
    void selectTimelinePoint(int index); // clamps, then reads it
    void goToBar();

    // ---- settings, help and tools
    void readDiagnostics();
    void testSpeech();
    void showLogFile();
    void copyDiagnostics();
    void copyResult();
    void repeatLastReading();
    void openHelp();

    CamiloSpectrumAnalyzerAudioProcessor& audioProcessor;

    // header
    juce::Label heading;
    juce::Label statusBar;

    // tabs; pages[i] lists the components shown on tab i
    std::array<juce::TextButton, 4> tabButtons;
    std::array<std::vector<juce::Component*>, 4> pages;
    Tab currentTab = Tab::live;

    // live page
    juce::GroupComponent liveReportsGroup { "liveReportsGroup", "Informes en vivo"_u };
    juce::GroupComponent liveQueriesGroup { "liveQueriesGroup", "Consultas puntuales"_u };
    juce::TextButton fullButton { "Resumen completo"_u };
    juce::TextButton peaksButton { "Diez picos"_u };
    juce::TextButton fundamentalButton { "Nota fundamental"_u };
    juce::Label bandLabel { {}, "Banda de frecuencia:"_u };
    juce::ComboBox bandSelector;
    juce::TextButton readBandButton { "Consultar banda"_u };
    juce::Label frequencyLabel { {}, "Frecuencia en Hz:"_u };
    ShortcutAwareTextEditor frequencyInput;
    juce::TextButton frequencyButton { "Consultar frecuencia"_u };

    // capture page
    juce::GroupComponent captureGroup { "captureGroup", "Captura"_u };
    juce::GroupComponent captureResultsGroup { "captureResultsGroup", "Resultados de la captura"_u };
    juce::GroupComponent timelineGroup { "timelineGroup", "Cronología musical"_u };
    juce::Label captureStateLabel;
    juce::TextButton captureToggleButton { "Iniciar captura"_u };
    juce::TextButton clearHistoryButton { "Borrar captura"_u };
    juce::TextButton historyReportButton { "Informe de la captura"_u };
    juce::TextButton historyPeaksButton { "Picos de la captura"_u };
    juce::Label timelinePositionLabel;
    juce::TextButton previousPointButton { "Anterior"_u };
    juce::TextButton readPointButton { "Leer posición"_u };
    juce::TextButton nextPointButton { "Siguiente"_u };
    juce::TextButton firstPointButton { "Primera"_u };
    juce::TextButton lastPointButton { "Última"_u };
    juce::Label goToBarLabel { {}, "Ir al compás:"_u };
    ShortcutAwareTextEditor goToBarInput;
    juce::TextButton goToBarButton { "Ir"_u };

    // settings page
    juce::GroupComponent timelineSettingsGroup { "timelineSettingsGroup", "Cronología"_u };
    juce::GroupComponent notationGroup { "notationGroup", "Notas y lectura por voz"_u };
    juce::GroupComponent toolsGroup { "toolsGroup", "Diagnóstico"_u };
    juce::Label timelineResolutionLabel { {}, "Resolución:"_u };
    juce::ComboBox timelineResolution;
    juce::Label timelineWindowLabel { {}, "Ventana de análisis:"_u };
    juce::ComboBox timelineWindowSelector;
    juce::Label octaveLabel { {}, "Numeración de octavas:"_u };
    juce::ComboBox octaveSelector;
    juce::Label nvdaStatusLabel;
    juce::TextButton testSpeechButton { "Probar lectura por voz"_u };
    juce::TextButton diagnosticsButton { "Leer diagnóstico"_u };
    juce::TextButton copyDiagnosticsButton { "Copiar diagnóstico"_u };
    juce::TextButton showLogButton { "Mostrar archivo de registro"_u };

    // help page
    ResultTextEditor helpText;

    // results (always visible)
    juce::GroupComponent outputGroup { "outputGroup", "Resultado"_u };
    RejectResultEditing rejectResultEditing;
    ResultTextEditor result;
    juce::TextButton repeatButton { "Repetir lectura"_u };
    juce::TextButton copyResultButton { "Copiar resultado"_u };

    int selectedTimelineIndex = -1;
    juce::String pendingTimelineNote; // shown once before the next timeline reading
    juce::String lastSpoken;
    std::function<void(const juce::String&)> clipboardWriter
        { [](const juce::String& text) { juce::SystemClipboard::copyTextToClipboard(text); } };
    std::uint64_t loggedSanitisedSamples = 0;
    std::uint64_t loggedInvalidHostBlocks = 0;
    bool audioStateKnown = false;
    bool wasReceivingAudio = false;
    bool speechResultKnown = false;
    SpeechBackend::Result lastSpeechResult = SpeechBackend::Result::ok;
    std::unique_ptr<SpeechService> speech; // declared last: stopped first on destruction

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
