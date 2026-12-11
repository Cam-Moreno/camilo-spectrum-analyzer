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

// A TextEditor that lets the plugin-wide shortcuts through. Without this, a
// shortcut such as Ctrl+Alt+Space is swallowed as a typed space while a text box
// has focus. The editor installs the function that recognises the current shortcuts.
class ShortcutAwareTextEditor : public juce::TextEditor
{
public:
    std::function<bool(const juce::KeyPress&)> isShortcut
        { [](const juce::KeyPress& key) { return shortcuts::find(key, shortcuts::defaultProfile) != nullptr; } };

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (isShortcut && isShortcut(key))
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

// A tab: with the keyboard focus on it, the arrow keys move to the neighbouring tab.
class TabButton final : public juce::TextButton
{
public:
    std::function<bool(const juce::KeyPress&)> onKey;

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (onKey && onKey(key))
            return true;
        return juce::TextButton::keyPressed(key);
    }
};

// The plugin window: a header with a status line, four tabs (live reading, capture,
// settings, help) and a results area that is always visible below them.
class CamiloSpectrumAnalyzerAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                                          private juce::KeyListener,
                                                          private juce::Timer
{
public:
    enum class Tab { live = 0, capture = 1, settings = 2, help = 3 };
    // How much of the timeline one reading covers.
    enum class TimelineLevel { point, beat, bar };

    explicit CamiloSpectrumAnalyzerAudioProcessorEditor(
        CamiloSpectrumAnalyzerAudioProcessor&,
        std::unique_ptr<SpeechBackend> speechBackend = createPlatformSpeechBackend());
    ~CamiloSpectrumAnalyzerAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    using juce::Component::keyPressed;
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;

    // Looks for things worth writing to the diagnostic log (invalid input, audio
    // stopping or resuming) and refreshes the status line. Called by a timer.
    void checkHealth();
    // Brings the status line, capture state and timeline position up to date.
    void refreshStatus();

    void showTab(Tab tab, bool announceIt = true);
    Tab getCurrentTab() const noexcept { return currentTab; }
    TimelineLevel getTimelineLevel() const noexcept { return timelineLevel; }
    // Runs the action of a keyboard shortcut. Returns true if it was handled.
    bool perform(shortcuts::Action action);

    // Where "copy" and "open file" go. Tests replace them (a headless machine has no
    // clipboard or text editor).
    void setClipboardWriter(std::function<void(const juce::String&)> writer) { clipboardWriter = std::move(writer); }
    void setFileOpener(std::function<void(const juce::File&)> opener) { fileOpener = std::move(opener); }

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
    // Colours (normal or high contrast) and text size.
    void applyAppearance();
    // Texts that mention a shortcut follow the modifier profile chosen in Settings.
    void refreshShortcutTexts();
    juce::String withShortcut(const juce::String& description, shortcuts::Action action) const;
    int shortcutProfile() const { return audioProcessor.getShortcutProfile(); }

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
    juce::String makeConciseAnalysisText() const;
    juce::String makeDiagnosticsText() const;
    juce::String makeStatusText() const;
    juce::String makeCaptureStateText() const;
    juce::String makeTimelinePositionText() const;
    void setLabelText(juce::Label& label, const juce::String& text);
    bool concise() const { return audioProcessor.isConciseReadings(); }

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
    void readTimeline();                 // reads the position at the current level
    void readTimelinePoint();            // the finest detail: one reading
    void readTimelineSummary(TimelineLevel level);
    void moveTimeline(TimelineLevel level, int direction);
    void selectTimelinePosition(int index); // clamps, then reads it
    void goToBar();

    // ---- speech, settings, help and tools
    void stopSpeech();
    void toggleConcise();
    void readDiagnostics();
    void testSpeech();
    void showLogFile();
    void copyDiagnostics();
    void copyResult();
    void saveReport();
    void repeatLastReading();
    void openHelp();
    void refreshHelpText();

    CamiloSpectrumAnalyzerAudioProcessor& audioProcessor;
    juce::LookAndFeel_V4 lookAndFeel; // this window's own, so other instances are not affected

    // header
    juce::Label heading;
    juce::Label statusBar;

    // tabs; pages[i] lists the components shown on tab i
    std::array<TabButton, 4> tabButtons;
    std::array<std::vector<juce::Component*>, 4> pages;
    Tab currentTab = Tab::live;
    bool initialFocusDone = false;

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
    juce::TextButton previousBarButton { "Compás anterior"_u };
    juce::TextButton nextBarButton { "Compás siguiente"_u };
    juce::TextButton previousBeatButton { "Pulso anterior"_u };
    juce::TextButton nextBeatButton { "Pulso siguiente"_u };
    juce::TextButton readPointButton { "Leer posición actual"_u };
    juce::Label goToBarLabel { {}, "Ir al compás:"_u };
    ShortcutAwareTextEditor goToBarInput;
    juce::TextButton goToBarButton { "Ir"_u };

    // settings page
    juce::GroupComponent timelineSettingsGroup { "timelineSettingsGroup", "Cronología"_u };
    juce::GroupComponent readingGroup { "readingGroup", "Lecturas y notas"_u };
    juce::GroupComponent appearanceGroup { "appearanceGroup", "Apariencia"_u };
    juce::GroupComponent shortcutsGroup { "shortcutsGroup", "Atajos de teclado"_u };
    juce::GroupComponent speechGroup { "speechGroup", "Voz (NVDA)"_u };
    juce::GroupComponent toolsGroup { "toolsGroup", "Diagnóstico"_u };
    juce::Label timelineResolutionLabel { {}, "Resolución:"_u };
    juce::ComboBox timelineResolution;
    juce::Label timelineWindowLabel { {}, "Ventana de análisis:"_u };
    juce::ComboBox timelineWindowSelector;
    juce::Label conciseLabel { {}, "Detalle de las lecturas:"_u };
    juce::ComboBox conciseSelector;
    juce::Label octaveLabel { {}, "Numeración de octavas:"_u };
    juce::ComboBox octaveSelector;
    juce::Label textSizeLabel { {}, "Tamaño del texto:"_u };
    juce::ComboBox textSizeSelector;
    juce::Label contrastLabel { {}, "Contraste:"_u };
    juce::ComboBox contrastSelector;
    juce::Label shortcutProfileLabel { {}, "Modificadores de los atajos:"_u };
    juce::ComboBox shortcutProfileSelector;
    juce::Label shortcutHintLabel;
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
    juce::TextButton stopSpeechButton { "Callar voz"_u };
    juce::TextButton copyResultButton { "Copiar resultado"_u };
    juce::TextButton saveReportButton { "Guardar informe"_u };

    std::vector<std::function<void()>> shortcutTextUpdaters;
    int selectedTimelineIndex = -1;
    TimelineLevel timelineLevel = TimelineLevel::beat;
    juce::String pendingTimelineNote; // shown once before the next timeline reading
    juce::String lastSpoken;
    int speechGeneration = 0;         // bumps when the voice is silenced, so late readings are dropped
    std::function<void(const juce::String&)> clipboardWriter
        { [](const juce::String& text) { juce::SystemClipboard::copyTextToClipboard(text); } };
    std::function<void(const juce::File&)> fileOpener
        { [](const juce::File& file) { file.startAsProcess(); } };
    std::uint64_t loggedSanitisedSamples = 0;
    std::uint64_t loggedInvalidHostBlocks = 0;
    bool audioStateKnown = false;
    bool wasReceivingAudio = false;
    bool speechResultKnown = false;
    SpeechBackend::Result lastSpeechResult = SpeechBackend::Result::ok;
    std::unique_ptr<SpeechService> speech; // declared last: stopped first on destruction

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessorEditor)
};
