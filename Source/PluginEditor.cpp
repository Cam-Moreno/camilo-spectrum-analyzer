#include "PluginEditor.h"
#include "DiagnosticLog.h"
#include "Reports.h"
#include <cmath>
#include <algorithm>
#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <vector>

namespace
{
using analysis::SpectralPeak;
using Processor = CamiloSpectrumAnalyzerAudioProcessor;

double estimateHistoryDurationSeconds(std::uint64_t frames, double sampleRate, int fftSize, int hopSize)
{
    if (frames == 0 || sampleRate <= 0.0)
        return 0.0;

    const auto coveredSamples = static_cast<double>(fftSize) + static_cast<double>(frames - 1) * hopSize;
    return coveredSamples / sampleRate;
}

// A copy of one spectrum, taken at one moment. source: 0 live, 1 history average, 2 history maximum.
struct Snapshot
{
    std::vector<float> values;
    double sampleRate = 0.0;

    analysis::SpectrumView view() const
    {
        return { values.data(), static_cast<int>(values.size()), sampleRate };
    }
};

Snapshot snapshotSpectrum(const Processor& processor, int source)
{
    Snapshot snapshot;
    snapshot.sampleRate = processor.getSampleRateForDisplay();
    const auto bins = processor.getSpectrumBins();
    snapshot.values.resize(static_cast<size_t>(bins));
    for (int bin = 0; bin < bins; ++bin)
    {
        snapshot.values[static_cast<size_t>(bin)] = source == 1 ? processor.getHistoryAverageMagnitude(bin)
                                                  : source == 2 ? processor.getHistoryMaximumMagnitude(bin)
                                                                : processor.getMagnitude(bin);
    }
    return snapshot;
}

juce::String describePeak(const SpectralPeak& peak)
{
    if (!peak.valid)
        return "No se detecta un pico por encima del umbral de análisis."_u;

    return juce::String(peak.frequency, 2) + " hercios. Nivel estimado: "
         + juce::String(analysis::magnitudeToDb(peak.magnitude), 1) + " dBFS.";
}

constexpr std::array<const char*, 6> frequencyBandNames
{
    "Subgraves", "Graves", "Medios graves", "Medios", "Medios agudos", "Agudos"
};

double bandHighEdge(size_t band, double sampleRate)
{
    return band + 1 == Processor::frequencyBandCount
        ? sampleRate * 0.5
        : Processor::frequencyBandEdges[band + 1];
}

juce::String makeBandReport(const juce::String& bandName, const SpectralPeak& peak)
{
    return bandName + ": " + describePeak(peak);
}

juce::String describeFrequencyLevel(const Snapshot& snapshot, double requestedFrequency)
{
    const auto sampleRate = snapshot.sampleRate;
    if (sampleRate <= 0.0 || requestedFrequency <= 0.0 || requestedFrequency > sampleRate * 0.5)
        return "Frecuencia fuera del rango válido."_u;

    const auto magnitude = analysis::magnitudeAtFrequency(snapshot.view(), requestedFrequency);
    if (magnitude <= analysis::silenceFloor)
        return juce::String(requestedFrequency, 2)
             + " hercios. No se detecta señal significativa en esa frecuencia."_u;

    return juce::String(requestedFrequency, 2) + " hercios. Nivel estimado en esa frecuencia: "
         + juce::String(analysis::magnitudeToDb(magnitude), 1)
         + " dBFS. Valor interpolado entre bins de la FFT."_u;
}

juce::String frequencyToText(double frequency)
{
    return juce::String(frequency, 6).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
}
}

//==============================================================================
bool ResultTextEditor::keyPressed(const juce::KeyPress& key)
{
    if (isShortcut && isShortcut(key))
        return false; // plugin-wide shortcut

    const auto modifiers = key.getModifiers();

    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::backspaceKey || code == juce::KeyPress::deleteKey)
        return true;

    if (modifiers.isShiftDown() && code == juce::KeyPress::insertKey) // paste
        return true;

    if (modifiers.isCommandDown())
    {
        const auto letter = juce::CharacterFunctions::toUpperCase(static_cast<juce::juce_wchar>(code));
        if (letter == 'X' || letter == 'V' || letter == 'Z' || letter == 'Y')
            return true;
    }

    return juce::TextEditor::keyPressed(key);
}

void ResultTextEditor::addPopupMenuItems(juce::PopupMenu& menu, const juce::MouseEvent*)
{
    menu.addItem(juce::StandardApplicationCommandIDs::copy, "Copiar"_u,
                 getHighlightedRegion().getLength() > 0);
    menu.addItem(juce::StandardApplicationCommandIDs::selectAll, "Seleccionar todo"_u);
}

void ResultTextEditor::performPopupMenuAction(int menuItemID)
{
    if (menuItemID == juce::StandardApplicationCommandIDs::copy
        || menuItemID == juce::StandardApplicationCommandIDs::selectAll)
        juce::TextEditor::performPopupMenuAction(menuItemID);
}

//==============================================================================
namespace
{
struct Palette
{
    juce::uint32 background, outline, accent, accentText, button, text, muted, field;
};
const Palette normalPalette       { 0xff1b1f24, 0xff4b5a6b, 0xff2f6fb5, 0xffffffff, 0xff2c3540, 0xffe6edf3, 0xffb8c7d8, 0xff14181d };
const Palette highContrastPalette { 0xff000000, 0xffffffff, 0xffffd400, 0xff000000, 0xff1a1a1a, 0xffffffff, 0xffffffff, 0xff000000 };

void styleButton(const Palette& p, juce::TextButton& button, bool primary)
{
    button.setColour(juce::TextButton::buttonColourId, juce::Colour(primary ? p.accent : p.button));
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(p.accent));
    button.setColour(juce::TextButton::textColourOffId, juce::Colour(primary ? p.accentText : p.text));
    button.setColour(juce::TextButton::textColourOnId, juce::Colour(p.accentText));
    button.setHasFocusOutline(true);
}

juce::Rectangle<int> takeRow(juce::Rectangle<int>& area, int height, int gapAfter = 0)
{
    auto row = area.removeFromTop(height);
    area.removeFromTop(gapAfter);
    return row;
}

const char* tabNames[] = { "En vivo", "Captura", "Ajustes", "Ayuda" };

// "menos 12 decibelios": decibels as words, so the voice reads them naturally.
juce::String decibelWords(float amplitude)
{
    const auto db = juce::roundToInt(analysis::magnitudeToDb(amplitude));
    return (db < 0 ? "menos " + juce::String(-db) : juce::String(db)) + " decibelios";
}

// ----------------------------------------------------------------- timeline
using TimelinePoint = CamiloSpectrumAnalyzerAudioProcessor::TimelinePoint;
using Level = CamiloSpectrumAnalyzerAudioProcessorEditor::TimelineLevel;

// Every point of the timeline in chronological order. A point that could not be read
// (it was being rewritten) keeps its place with bar = -1, so indices stay aligned.
std::vector<TimelinePoint> loadTimeline(const Processor& processor)
{
    std::vector<TimelinePoint> points;
    const auto count = processor.getTimelinePointCount();
    points.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        TimelinePoint point;
        if (!processor.getTimelinePoint(i, point))
            point.bar = -1;
        points.push_back(point);
    }
    return points;
}

int groupKey(const TimelinePoint& point, int index, Level level)
{
    return level == Level::point ? index : level == Level::beat ? point.bar * 1000 + point.beat : point.bar;
}

int groupStart(const std::vector<TimelinePoint>& points, int index, Level level)
{
    if (level == Level::point || index <= 0)
        return juce::jmax(0, index);
    const auto key = groupKey(points[static_cast<size_t>(index)], index, level);
    while (index > 0 && groupKey(points[static_cast<size_t>(index - 1)], index - 1, level) == key)
        --index;
    return index;
}

int groupEnd(const std::vector<TimelinePoint>& points, int index, Level level)
{
    const auto last = static_cast<int>(points.size()) - 1;
    if (level == Level::point || index >= last)
        return juce::jmin(last, index);
    const auto key = groupKey(points[static_cast<size_t>(index)], index, level);
    while (index < last && groupKey(points[static_cast<size_t>(index + 1)], index + 1, level) == key)
        ++index;
    return index;
}

struct BandBest
{
    double frequency = 0.0;
    float magnitude = 0.0f;
    int beat = 0;
    int percent = 0;
    bool valid = false;
};

struct GroupSummary
{
    int first = 0, last = 0, readings = 0;
    int bar = 0, firstBeat = 0, lastBeat = 0, numerator = 4, denominator = 4, windowMilliseconds = 0;
    double bpm = 0.0;
    std::array<BandBest, Processor::frequencyBandCount> bands {};
    int strongestBand = -1;
};

GroupSummary summarise(const std::vector<TimelinePoint>& points, int index, Level level)
{
    GroupSummary summary;
    summary.first = groupStart(points, index, level);
    summary.last = groupEnd(points, index, level);
    summary.firstBeat = std::numeric_limits<int>::max();
    for (int i = summary.first; i <= summary.last; ++i)
    {
        const auto& point = points[static_cast<size_t>(i)];
        if (point.bar < 0)
            continue;
        ++summary.readings;
        summary.bar = point.bar;
        summary.numerator = point.numerator;
        summary.denominator = point.denominator;
        summary.bpm = point.bpm;
        summary.windowMilliseconds = point.windowMilliseconds;
        summary.firstBeat = juce::jmin(summary.firstBeat, point.beat);
        summary.lastBeat = juce::jmax(summary.lastBeat, point.beat);
        for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
            if (point.frequencies[band] > 0.0 && point.magnitudes[band] > summary.bands[band].magnitude)
                summary.bands[band] = { point.frequencies[band], point.magnitudes[band], point.beat, point.percent, true };
    }
    if (summary.readings == 0)
        summary.firstBeat = 0;

    float strongest = 0.0f;
    for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
        if (summary.bands[band].valid && summary.bands[band].magnitude > strongest)
        {
            strongest = summary.bands[band].magnitude;
            summary.strongestBand = static_cast<int>(band);
        }
    return summary;
}

juce::String levelName(Level level)
{
    return level == Level::point ? "porción"_u : level == Level::beat ? "pulso" : "compás"_u;
}

}

//==============================================================================
CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& owner, std::unique_ptr<SpeechBackend> speechBackend)
    : AudioProcessorEditor(&owner), audioProcessor(owner)
{
    setLookAndFeel(&lookAndFeel);
    setResizable(true, true);
    setResizeLimits(880, 740, 1600, 1400);
    setSize(920, 820);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    buildHeader();
    buildTabs();
    buildLivePage();
    buildCapturePage();
    buildSettingsPage();
    buildHelpPage();
    buildResultArea();

    for (auto* field : { &frequencyInput, &goToBarInput })
        field->isShortcut = [this](const juce::KeyPress& key) { return shortcuts::find(key, shortcutProfile()) != nullptr; };
    for (auto* box : { &helpText, &result })
        box->isShortcut = [this](const juce::KeyPress& key) { return shortcuts::find(key, shortcutProfile()) != nullptr; };

    speech = std::make_unique<SpeechService>(std::move(speechBackend),
                                             [this](SpeechBackend::Result outcome) { onSpeechResult(outcome); });

    refreshShortcutTexts();
    applyAppearance();
    showTab(static_cast<Tab>(audioProcessor.getLastTab()), false);
    refreshStatus();
    diagnostics::log("Editor abierto"_u);
    startTimer(500);
}

CamiloSpectrumAnalyzerAudioProcessorEditor::~CamiloSpectrumAnalyzerAudioProcessorEditor()
{
    stopTimer();
    diagnostics::log("Editor cerrado"_u);
    setLookAndFeel(nullptr);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::visibilityChanged()
{
    // The first time the window appears, put the keyboard focus on the current tab,
    // so the screen reader starts from a predictable place.
    if (!initialFocusDone && isShowing())
    {
        initialFocusDone = true;
        juce::Component::SafePointer<CamiloSpectrumAnalyzerAudioProcessorEditor> safeThis(this);
        juce::MessageManager::callAsync([safeThis]
        {
            if (auto* editor = safeThis.getComponent())
                editor->tabButtons[static_cast<size_t>(editor->currentTab)].grabKeyboardFocus();
        });
    }
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::withShortcut(const juce::String& description, shortcuts::Action action) const
{
    const auto profile = shortcutProfile();
    for (const auto& entry : shortcuts::all())
        if (entry.action == action)
        {
            const juce::String spokenModifiers = profile == 1 ? "Control más Alt más Mayúscula más "_u
                                               : profile == 2 ? "Control más Mayúscula más "_u
                                                              : "Control más Alt más "_u;
            return description + " Atajo: "_u + spokenModifiers + entry.keyName + "."_u;
        }
    return description;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshShortcutTexts()
{
    for (const auto& updater : shortcutTextUpdaters)
        updater();
    refreshHelpText();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshHelpText()
{
    const auto text = shortcuts::makeHelpText(shortcutProfile());
    if (helpText.getText() != text)
        helpText.setText(text, juce::dontSendNotification);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildHeader()
{
    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(juce::FontOptions(22.0f, juce::Font::bold)));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Analizador de espectro con lectura directa mediante NVDA."_u);
    addAndMakeVisible(heading);

    statusBar.setFont(juce::Font(juce::FontOptions(14.0f)));
    statusBar.setMinimumHorizontalScale(1.0f);
    statusBar.setTitle("Estado general"_u);
    statusBar.setDescription("Resume si llega audio, la frecuencia de muestreo, la captura y el estado de NVDA. Se actualiza sola."_u);
    addAndMakeVisible(statusBar);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildTabs()
{
    for (size_t i = 0; i < tabButtons.size(); ++i)
    {
        auto& button = tabButtons[i];
        const auto name = juce::String(tabNames[i]);
        const auto number = juce::String(static_cast<int>(i) + 1);
        button.setButtonText(name);
        button.setRadioGroupId(1001);
        button.setClickingTogglesState(true);
        button.setTitle("Pestaña "_u + name);
        const auto action = static_cast<shortcuts::Action>(static_cast<int>(shortcuts::Action::tabLive) + static_cast<int>(i));
        shortcutTextUpdaters.push_back([this, &button, number, action]
        {
            button.setDescription(withShortcut("Pestaña "_u + number + " de 4. Con el foco aquí, las flechas izquierda y derecha cambian de pestaña."_u, action));
        });
        button.onClick = [this, i] { showTab(static_cast<Tab>(i)); };
        button.onKey = [this, i](const juce::KeyPress& key)
        {
            if (key.getModifiers().isAnyModifierKeyDown())
                return false;
            int target = -1;
            if (key.isKeyCode(juce::KeyPress::leftKey))       target = (static_cast<int>(i) + 3) % 4;
            else if (key.isKeyCode(juce::KeyPress::rightKey)) target = (static_cast<int>(i) + 1) % 4;
            else if (key.isKeyCode(juce::KeyPress::homeKey))  target = 0;
            else if (key.isKeyCode(juce::KeyPress::endKey))   target = 3;
            if (target < 0)
                return false;
            showTab(static_cast<Tab>(target)); // also moves the focus to that tab
            return true;
        };
        addAndMakeVisible(button);
    }
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildLivePage()
{
    const auto add = [this](juce::Component& component)
    {
        addAndMakeVisible(component);
        pages[static_cast<size_t>(Tab::live)].push_back(&component);
    };
    const auto configure = [&](juce::TextButton& button, const juce::String& title, const juce::String& description,
                               std::function<void()> callback, shortcuts::Action* action = nullptr)
    {
        button.setTitle(title);
        button.onClick = std::move(callback);
        if (action != nullptr)
        {
            const auto act = *action;
            shortcutTextUpdaters.push_back([this, &button, description, act] { button.setDescription(withShortcut(description, act)); });
        }
        else
            button.setDescription(description);
        add(button);
    };
    shortcuts::Action summaryAction = shortcuts::Action::liveSummary, peaksAction = shortcuts::Action::liveTopPeaks,
                      noteAction = shortcuts::Action::fundamentalNote;

    add(liveReportsGroup);
    add(liveQueriesGroup);

    configure(fullButton, "Resumen completo"_u,
        "Lee el pico dominante de cada una de las seis bandas de frecuencia."_u,
        [this] { readFullReport(); }, &summaryAction);
    configure(peaksButton, "Diez picos"_u,
        "Lee los diez picos más destacados del espectro actual."_u,
        [this] { readTopPeaksList(); }, &peaksAction);
    configure(fundamentalButton, "Nota fundamental"_u,
        "Estima la nota fundamental a partir de la serie de armónicos."_u,
        [this] { readFundamentalNote(); }, &noteAction);

    bandLabel.setTitle("Selector de banda de frecuencia");
    bandLabel.setDescription("Selecciona una de las seis bandas del espectro para consultar su pico dominante.");
    add(bandLabel);
    const char* bandChoices[] = { "Subgraves, 20 a 60 Hz", "Graves, 60 a 250 Hz",
        "Medios graves, 250 a 500 Hz", "Medios, 500 Hz a 2 kHz",
        "Medios agudos, 2 a 6 kHz", "Agudos, 6 kHz hasta Nyquist" };
    for (int i = 0; i < 6; ++i)
        bandSelector.addItem(bandChoices[i], i + 1);
    bandSelector.setSelectedId(1, juce::dontSendNotification);
    bandSelector.setTitle("Banda de frecuencia");
    bandSelector.setDescription("Elige subgraves, graves, medios graves, medios, medios agudos o agudos.");
    bandSelector.setHasFocusOutline(true);
    add(bandSelector);
    configure(readBandButton, "Consultar banda",
        "Lee el pico dominante de la banda elegida en el selector.",
        [this] { readSelectedBand(); });

    frequencyLabel.setTitle("Campo de frecuencia");
    frequencyLabel.setDescription("Etiqueta del campo donde se introduce la frecuencia que se desea consultar, en hercios.");
    add(frequencyLabel);
    frequencyInput.setText(juce::String(audioProcessor.getCustomFrequency(), 6).trimCharactersAtEnd("0").trimCharactersAtEnd("."),
                           juce::dontSendNotification);
    frequencyInput.setInputRestrictions(12, "0123456789.,");
    frequencyInput.setTitle("Frecuencia en hercios");
    shortcutTextUpdaters.push_back([this]
    {
        frequencyInput.setDescription(withShortcut("Escribe una frecuencia en hercios, por ejemplo 1000, y pulsa Enter."_u, shortcuts::Action::focusFrequency));
    });
    frequencyInput.onReturnKey = [this] { readCustomFrequency(); };
    frequencyInput.setHasFocusOutline(true);
    add(frequencyInput);
    configure(frequencyButton, "Consultar frecuencia",
        "Consulta el nivel estimado en la frecuencia escrita en el campo."_u,
        [this] { readCustomFrequency(); });
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildCapturePage()
{
    const auto add = [this](juce::Component& component)
    {
        addAndMakeVisible(component);
        pages[static_cast<size_t>(Tab::capture)].push_back(&component);
    };
    const auto configure = [&](juce::TextButton& button, const juce::String& title, const juce::String& description,
                               std::function<void()> callback, shortcuts::Action action)
    {
        button.setTitle(title);
        button.onClick = std::move(callback);
        shortcutTextUpdaters.push_back([this, &button, description, action] { button.setDescription(withShortcut(description, action)); });
        add(button);
    };

    for (auto* group : { &captureGroup, &captureResultsGroup, &timelineGroup })
        add(*group);

    captureStateLabel.setJustificationType(juce::Justification::topLeft);
    captureStateLabel.setTitle("Estado de la captura"_u);
    captureStateLabel.setDescription("Indica si la captura está activa, cuántas ventanas y posiciones musicales lleva."_u);
    add(captureStateLabel);
    configure(captureToggleButton, "Iniciar captura"_u,
        "Inicia una captura nueva (borra la anterior) o detiene la que está activa. Al detenerla se lee el informe."_u,
        [this] { toggleCapture(); }, shortcuts::Action::toggleCapture);
    configure(clearHistoryButton, "Borrar captura"_u,
        "Borra los datos acumulados y detiene la captura."_u,
        [this] { clearHistory(); }, shortcuts::Action::clearHistory);

    configure(historyReportButton, "Informe de la captura"_u,
        "Lee los picos del promedio y los máximos registrados en cada banda."_u,
        [this] { readHistoryReport(); }, shortcuts::Action::historyReport);
    configure(historyPeaksButton, "Picos de la captura"_u,
        "Lee los diez picos más fuertes registrados durante la captura."_u,
        [this] { readHistoryPeaks(); }, shortcuts::Action::historyPeaks);

    timelinePositionLabel.setJustificationType(juce::Justification::topLeft);
    timelinePositionLabel.setTitle("Posición de la cronología"_u);
    timelinePositionLabel.setDescription("Indica qué posición de la cronología está seleccionada, cuántas hay y con qué nivel se lee: porción, pulso o compás."_u);
    add(timelinePositionLabel);
    configure(previousBarButton, "Compás anterior"_u, "Selecciona y lee el resumen del compás anterior."_u,
        [this] { moveTimeline(TimelineLevel::bar, -1); }, shortcuts::Action::previousBar);
    configure(nextBarButton, "Compás siguiente"_u, "Selecciona y lee el resumen del compás siguiente."_u,
        [this] { moveTimeline(TimelineLevel::bar, 1); }, shortcuts::Action::nextBar);
    configure(previousBeatButton, "Pulso anterior"_u, "Selecciona y lee el resumen del pulso anterior."_u,
        [this] { moveTimeline(TimelineLevel::beat, -1); }, shortcuts::Action::previousBeat);
    configure(nextBeatButton, "Pulso siguiente"_u, "Selecciona y lee el resumen del pulso siguiente."_u,
        [this] { moveTimeline(TimelineLevel::beat, 1); }, shortcuts::Action::nextBeat);
    configure(readPointButton, "Leer posición actual"_u,
        "Vuelve a leer la posición seleccionada, con el mismo nivel que usaste por última vez: porción, pulso o compás."_u,
        [this] { readTimeline(); }, shortcuts::Action::readTimeline);

    goToBarLabel.setTitle("Campo del número de compás"_u);
    goToBarLabel.setDescription("Etiqueta del campo donde se escribe el compás al que se quiere saltar."_u);
    add(goToBarLabel);
    goToBarInput.setInputRestrictions(6, "0123456789");
    goToBarInput.setTitle("Ir al compás"_u);
    shortcutTextUpdaters.push_back([this]
    {
        goToBarInput.setDescription(withShortcut("Escribe un número de compás y pulsa Enter para leer el resumen de ese compás."_u, shortcuts::Action::focusGoToBar));
    });
    goToBarInput.onReturnKey = [this] { goToBar(); };
    goToBarInput.setHasFocusOutline(true);
    add(goToBarInput);
    goToBarButton.setTitle("Ir al compás indicado"_u);
    goToBarButton.setDescription("Salta al compás escrito en el campo y lee su resumen."_u);
    goToBarButton.onClick = [this] { goToBar(); };
    add(goToBarButton);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::fillTimelineWindowChoices()
{
    timelineWindowSelector.clear(juce::dontSendNotification);
    const char* names[] = { "Detalle de frecuencia", "Equilibrada", "Detalle temporal" };
    for (int window = 0; window < 3; ++window)
    {
        const auto milliseconds = audioProcessor.getTimelineWindowMilliseconds(window);
        const auto step = audioProcessor.getTimelineBinWidth(window);
        timelineWindowSelector.addItem(juce::String(names[window]) + ", "_u + juce::String(juce::roundToInt(milliseconds))
                                       + " ms, " + juce::String(step, 1) + " Hz", window + 1);
    }
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildSettingsPage()
{
    const auto add = [this](juce::Component& component)
    {
        addAndMakeVisible(component);
        pages[static_cast<size_t>(Tab::settings)].push_back(&component);
    };
    const auto configure = [&](juce::TextButton& button, const juce::String& title, const juce::String& description,
                               std::function<void()> callback)
    {
        button.setTitle(title);
        button.setDescription(description);
        button.onClick = std::move(callback);
        add(button);
    };
    const auto combo = [&](juce::Label& label, juce::ComboBox& box, const juce::String& labelTitle, const juce::String& labelDescription,
                           const juce::String& boxTitle, const juce::String& boxDescription)
    {
        label.setTitle(labelTitle);
        label.setDescription(labelDescription);
        add(label);
        box.setTitle(boxTitle);
        box.setDescription(boxDescription);
        box.setHasFocusOutline(true);
        add(box);
    };

    for (auto* group : { &timelineSettingsGroup, &readingGroup, &appearanceGroup, &shortcutsGroup, &speechGroup, &toolsGroup })
        add(*group);

    // timeline
    timelineResolution.addItem("Cada 10 por ciento", 10);
    timelineResolution.addItem("Cada 5 por ciento", 5);
    timelineResolution.addItem("Cada 1 por ciento", 1);
    timelineResolution.setSelectedId(audioProcessor.getTimelineResolutionPercent(), juce::dontSendNotification);
    timelineResolution.onChange = [this] { audioProcessor.setTimelineResolutionPercent(timelineResolution.getSelectedId()); };
    combo(timelineResolutionLabel, timelineResolution,
          "Resolución de la cronología"_u, "Elige cada cuántos puntos porcentuales del pulso se agrupan las lecturas: diez, cinco o uno por ciento."_u,
          "Resolución de la cronología musical"_u, "Selecciona la separación entre posiciones de la cronología musical. Una resolución fina solo tiene sentido con una ventana de análisis corta."_u);

    fillTimelineWindowChoices();
    timelineWindowSelector.setSelectedId(audioProcessor.getTimelineWindow() + 1, juce::dontSendNotification);
    timelineWindowSelector.onChange = [this] { audioProcessor.setTimelineWindow(timelineWindowSelector.getSelectedId() - 1); };
    combo(timelineWindowLabel, timelineWindowSelector,
          "Ventana de la cronología"_u, "Elige la duración de la ventana de análisis de la cronología. Una ventana corta sigue mejor los cambios en el tiempo, pero distingue peor las notas graves."_u,
          "Ventana de la cronología musical"_u, "Selecciona detalle de frecuencia, equilibrada o detalle temporal. Cada opción indica la duración de la ventana y el paso en hercios."_u);

    // readings and notes
    conciseSelector.addItem("Completas", 1);
    conciseSelector.addItem("Concisas", 2);
    conciseSelector.setSelectedId(audioProcessor.isConciseReadings() ? 2 : 1, juce::dontSendNotification);
    conciseSelector.onChange = [this] { audioProcessor.setConciseReadings(conciseSelector.getSelectedId() == 2); };
    combo(conciseLabel, conciseSelector,
          "Detalle de las lecturas"_u, "Elige si las lecturas son completas o concisas. Las concisas dicen solo lo esencial."_u,
          "Detalle de las lecturas"_u, "Completas: informes con todos los datos. Concisas: una frase corta con lo esencial. Se puede alternar con un atajo."_u);

    octaveSelector.addItem("Do central = Do 4 (estándar MIDI)"_u, 4);
    octaveSelector.addItem("Do central = Do 3 (Yamaha)"_u, 3);
    octaveSelector.setSelectedId(audioProcessor.getMiddleCOctave(), juce::dontSendNotification);
    octaveSelector.onChange = [this] { audioProcessor.setMiddleCOctave(octaveSelector.getSelectedId()); };
    combo(octaveLabel, octaveSelector,
          "Numeración de octavas"_u, "Elige cómo se numera la octava del Do central al nombrar las notas."_u,
          "Numeración de octavas"_u, "Elige si el Do central se llama Do 4, como en MIDI, o Do 3, como en los teclados Yamaha."_u);

    // appearance
    textSizeSelector.addItem("Normal (100 %)", 100);
    textSizeSelector.addItem("Grande (125 %)", 125);
    textSizeSelector.addItem("Muy grande (150 %)", 150);
    textSizeSelector.addItem("Enorme (200 %)", 200);
    textSizeSelector.setSelectedId(audioProcessor.getUiScalePercent(), juce::dontSendNotification);
    textSizeSelector.onChange = [this]
    {
        audioProcessor.setUiScalePercent(textSizeSelector.getSelectedId());
        applyAppearance();
    };
    combo(textSizeLabel, textSizeSelector,
          "Tamaño del texto"_u, "Elige el tamaño de toda la ventana del plugin."_u,
          "Tamaño del texto"_u, "Agranda toda la ventana: normal, grande, muy grande o enorme. Una ventana grande necesita más espacio en pantalla."_u);

    contrastSelector.addItem("Normal", 1);
    contrastSelector.addItem("Alto contraste", 2);
    contrastSelector.setSelectedId(audioProcessor.isHighContrast() ? 2 : 1, juce::dontSendNotification);
    contrastSelector.onChange = [this]
    {
        audioProcessor.setHighContrast(contrastSelector.getSelectedId() == 2);
        applyAppearance();
    };
    combo(contrastLabel, contrastSelector,
          "Contraste"_u, "Elige los colores de la ventana."_u,
          "Contraste"_u, "Normal, o alto contraste: fondo negro, texto blanco y detalles amarillos."_u);

    // shortcuts
    for (int profile = 0; profile < shortcuts::profileCount; ++profile)
        shortcutProfileSelector.addItem(shortcuts::profileName(profile), profile + 1);
    shortcutProfileSelector.setSelectedId(audioProcessor.getShortcutProfile() + 1, juce::dontSendNotification);
    shortcutProfileSelector.onChange = [this]
    {
        audioProcessor.setShortcutProfile(shortcutProfileSelector.getSelectedId() - 1);
        refreshShortcutTexts();
        speakOnly("Los atajos ahora usan "_u + shortcuts::profileName(shortcutProfile()) + "."_u);
    };
    combo(shortcutProfileLabel, shortcutProfileSelector,
          "Modificadores de los atajos"_u, "Elige las teclas que se pulsan junto a la tecla de cada atajo."_u,
          "Modificadores de los atajos"_u, "Control y Alt, Control y Alt y Mayúscula, o Control y Mayúscula. Cambia todos los atajos a la vez; cámbialo si REAPER o el controlador de gráficos se quedan alguna combinación."_u);
    shortcutHintLabel.setJustificationType(juce::Justification::topLeft);
    shortcutHintLabel.setText("Cambia todos los atajos a la vez. Útil si REAPER o los gráficos de Intel se quedan alguna combinación."_u, juce::dontSendNotification);
    shortcutHintLabel.setTitle("Ayuda sobre los modificadores"_u);
    shortcutHintLabel.setDescription("Explica para qué sirve el selector de modificadores."_u);
    add(shortcutHintLabel);

    // speech and tools
    nvdaStatusLabel.setJustificationType(juce::Justification::topLeft);
    nvdaStatusLabel.setText("NVDA: pendiente de la primera lectura."_u, juce::dontSendNotification);
    nvdaStatusLabel.setTitle("Estado de NVDA"_u);
    nvdaStatusLabel.setDescription("Indica si la última lectura llegó a NVDA. Si no llega, el motivo aparece aquí y las lecturas solo se muestran en el cuadro de resultados."_u);
    add(nvdaStatusLabel);
    configure(testSpeechButton, "Probar lectura por voz"_u,
        "Envía una frase de prueba a NVDA para comprobar que las lecturas llegan."_u,
        [this] { testSpeech(); });

    configure(diagnosticsButton, "Leer diagnóstico"_u,
        "Lee el estado del plugin: versión, frecuencia de muestreo, bloque, FFT, audio recibido, NVDA y las últimas líneas del registro."_u,
        [this] { readDiagnostics(); });
    shortcutTextUpdaters.push_back([this]
    {
        diagnosticsButton.setDescription(withShortcut("Lee el estado del plugin: versión, frecuencia de muestreo, bloque, FFT, audio recibido, NVDA y las últimas líneas del registro."_u, shortcuts::Action::diagnostics));
    });
    configure(copyDiagnosticsButton, "Copiar diagnóstico"_u,
        "Copia el texto del diagnóstico al portapapeles, para pegarlo en un mensaje."_u,
        [this] { copyDiagnostics(); });
    configure(showLogButton, "Mostrar archivo de registro"_u,
        "Abre la carpeta donde se guarda el archivo de registro del plugin."_u,
        [this] { showLogFile(); });
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildHelpPage()
{
    helpText.setMultiLine(true);
    helpText.setReadOnly(false);
    helpText.setInputFilter(&rejectResultEditing, false);
    helpText.setScrollbarsShown(true);
    helpText.setCaretVisible(true);
    helpText.setWantsKeyboardFocus(true);
    helpText.setHasFocusOutline(true);
    helpText.setTitle("Ayuda y atajos"_u);
    helpText.setDescription("Explica cómo trabajar con el plugin y lista todos los atajos de teclado. La escritura está bloqueada; usa las flechas para leerla."_u);
    helpText.setText(shortcuts::makeHelpText(shortcutProfile()), juce::dontSendNotification);
    helpText.setFont(juce::Font(juce::FontOptions(15.0f)));
    addAndMakeVisible(helpText);
    pages[static_cast<size_t>(Tab::help)].push_back(&helpText);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildResultArea()
{
    addAndMakeVisible(outputGroup);

    result.setMultiLine(true);
    // Keep the native text-navigation caret active for screen readers.
    // Editing is blocked by ResultTextEditor and rejectResultEditing instead of
    // JUCE's read-only mode, whose Windows accessibility bridge can expose
    // multiline content as a non-navigable text range in some screen readers.
    result.setReadOnly(false);
    result.setInputFilter(&rejectResultEditing, false);
    result.setScrollbarsShown(true);
    result.setCaretVisible(true);
    result.setWantsKeyboardFocus(true);
    result.setHasFocusOutline(true);
    result.setTitle("Cuadro de lectura de resultados");
    result.setDescription("Cuadro multilínea con la última lectura. La escritura está bloqueada; usa las flechas para recorrer líneas y las combinaciones de navegación de texto de NVDA para revisar palabras y caracteres. Puedes seleccionar y copiar el contenido."_u);
    result.setText("Bienvenido. Con el audio sonando, pulsa "_u + shortcuts::modifierPrefix(shortcutProfile()) + "R para leer un resumen del análisis. "_u
                   + shortcuts::modifierPrefix(shortcutProfile()) + "A abre la ayuda con todos los atajos."_u,
                   juce::dontSendNotification);
    result.setFont(juce::Font(juce::FontOptions(15.0f)));
    addAndMakeVisible(result);

    const auto configure = [&](juce::TextButton& button, const juce::String& title, const juce::String& description,
                               std::function<void()> callback, shortcuts::Action action)
    {
        button.setTitle(title);
        button.onClick = std::move(callback);
        shortcutTextUpdaters.push_back([this, &button, description, action] { button.setDescription(withShortcut(description, action)); });
        addAndMakeVisible(button);
    };
    configure(repeatButton, "Repetir lectura"_u, "Vuelve a leer en voz alta la última lectura."_u,
        [this] { repeatLastReading(); }, shortcuts::Action::repeatReading);
    configure(stopSpeechButton, "Callar voz"_u, "Silencia la voz de NVDA ahora mismo y descarta lo que estuviera pendiente."_u,
        [this] { stopSpeech(); }, shortcuts::Action::stopSpeech);
    configure(copyResultButton, "Copiar resultado"_u, "Copia el texto del cuadro de resultados al portapapeles."_u,
        [this] { copyResult(); }, shortcuts::Action::copyResult);
    configure(saveReportButton, "Guardar informe"_u,
        "Guarda el resultado en un archivo de texto y lo abre en el editor de texto de Windows, para repasarlo con calma."_u,
        [this] { saveReport(); }, shortcuts::Action::saveReport);
}

//==============================================================================
void CamiloSpectrumAnalyzerAudioProcessorEditor::applyAppearance()
{
    const auto& p = audioProcessor.isHighContrast() ? highContrastPalette : normalPalette;

    lookAndFeel.setColour(juce::ComboBox::outlineColourId, juce::Colour(p.outline));
    lookAndFeel.setColour(juce::PopupMenu::backgroundColourId, juce::Colour(p.field));
    lookAndFeel.setColour(juce::PopupMenu::textColourId, juce::Colour(p.text));
    lookAndFeel.setColour(juce::PopupMenu::headerTextColourId, juce::Colour(p.text));
    lookAndFeel.setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(p.accent));
    lookAndFeel.setColour(juce::PopupMenu::highlightedTextColourId, juce::Colour(p.accentText));
    lookAndFeel.setColour(juce::ScrollBar::thumbColourId, juce::Colour(p.muted));

    const juce::Component* primaryButtons[] = { &fullButton, &captureToggleButton, &readPointButton };
    const juce::Component* mutedLabels[] = { &statusBar, &captureStateLabel, &timelinePositionLabel, &nvdaStatusLabel, &shortcutHintLabel };

    for (auto* child : getChildren())
    {
        if (auto* button = dynamic_cast<juce::TextButton*>(child))
        {
            const auto primary = std::find(std::begin(primaryButtons), std::end(primaryButtons), child) != std::end(primaryButtons);
            styleButton(p, *button, primary);
        }
        else if (auto* label = dynamic_cast<juce::Label*>(child))
        {
            const auto muted = std::find(std::begin(mutedLabels), std::end(mutedLabels), child) != std::end(mutedLabels);
            label->setColour(juce::Label::textColourId, juce::Colour(muted ? p.muted : p.text));
            label->setMinimumHorizontalScale(1.0f); // wrap long text instead of squeezing it
        }
        else if (auto* group = dynamic_cast<juce::GroupComponent*>(child))
        {
            group->setColour(juce::GroupComponent::outlineColourId, juce::Colour(p.outline));
            group->setColour(juce::GroupComponent::textColourId, juce::Colour(p.text));
            group->setTitle(group->getText()); // screen readers announce the group by its title
        }
        else if (auto* box = dynamic_cast<juce::ComboBox*>(child))
        {
            box->setColour(juce::ComboBox::backgroundColourId, juce::Colour(p.field));
            box->setColour(juce::ComboBox::textColourId, juce::Colour(p.text));
            box->setColour(juce::ComboBox::outlineColourId, juce::Colour(p.outline));
            box->setColour(juce::ComboBox::arrowColourId, juce::Colour(p.text));
        }
        else if (auto* editor = dynamic_cast<juce::TextEditor*>(child))
        {
            editor->setColour(juce::TextEditor::backgroundColourId, juce::Colour(p.field));
            editor->setColour(juce::TextEditor::textColourId, juce::Colour(p.text));
            editor->setColour(juce::TextEditor::outlineColourId, juce::Colour(p.outline));
            editor->setColour(juce::TextEditor::focusedOutlineColourId, juce::Colour(p.accent));
            editor->setColour(juce::TextEditor::highlightColourId, juce::Colour(p.accent));
            editor->setColour(juce::TextEditor::highlightedTextColourId, juce::Colour(p.accentText));
            editor->setColour(juce::CaretComponent::caretColourId, juce::Colour(p.text));
        }
    }
    heading.setColour(juce::Label::textColourId, juce::Colour(p.text));

    const auto scale = static_cast<float>(audioProcessor.getUiScalePercent()) / 100.0f;
    if (std::abs(getTransform().getScaleFactor() - scale) > 0.001f)
        setScaleFactor(scale);

    sendLookAndFeelChange();
    repaint();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::paint(juce::Graphics& g)
{
    const auto& p = audioProcessor.isHighContrast() ? highContrastPalette : normalPalette;
    g.fillAll(juce::Colour(p.background));
    g.setColour(juce::Colour(p.outline));
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(6.0f), 8.0f, audioProcessor.isHighContrast() ? 2.0f : 1.0f);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(16);
    heading.setBounds(takeRow(area, 34));
    statusBar.setBounds(takeRow(area, 40, 6)); // two lines when the window is narrow

    auto tabRow = takeRow(area, 38, 8);
    const auto tabWidth = juce::jmin(170, tabRow.getWidth() / 4);
    for (auto& button : tabButtons)
    {
        button.setBounds(tabRow.removeFromLeft(tabWidth));
        tabRow.removeFromLeft(4);
    }

    const auto contentHeight = juce::jlimit(350, 420, area.getHeight() * 55 / 100);
    const auto content = takeRow(area, contentHeight, 8);
    layoutLivePage(content);
    layoutCapturePage(content);
    layoutSettingsPage(content);
    helpText.setBounds(content);

    outputGroup.setBounds(area);
    auto output = area.reduced(12);
    output.removeFromTop(16);
    auto buttons = takeRow(output, 32, 6);
    const auto buttonWidth = juce::jmin(190, (buttons.getWidth() - 24) / 4);
    for (auto* button : { &saveReportButton, &copyResultButton, &stopSpeechButton, &repeatButton })
    {
        button->setBounds(buttons.removeFromRight(buttonWidth));
        buttons.removeFromRight(8);
    }
    result.setBounds(output);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::layoutLivePage(juce::Rectangle<int> area)
{
    auto left = area.removeFromLeft(area.getWidth() * 40 / 100);
    area.removeFromLeft(10);
    auto right = area;
    liveReportsGroup.setBounds(left);
    liveQueriesGroup.setBounds(right);

    auto reports = left.reduced(14);
    reports.removeFromTop(18);
    fullButton.setBounds(takeRow(reports, 48, 10));
    peaksButton.setBounds(takeRow(reports, 48, 10));
    fundamentalButton.setBounds(takeRow(reports, 48));

    auto queries = right.reduced(14);
    queries.removeFromTop(18);
    bandLabel.setBounds(takeRow(queries, 22, 2));
    auto bandRow = takeRow(queries, 34, 20);
    readBandButton.setBounds(bandRow.removeFromRight(160));
    bandRow.removeFromRight(8);
    bandSelector.setBounds(bandRow);
    frequencyLabel.setBounds(takeRow(queries, 22, 2));
    auto frequencyRow = takeRow(queries, 34);
    frequencyButton.setBounds(frequencyRow.removeFromRight(200));
    frequencyRow.removeFromRight(8);
    frequencyInput.setBounds(frequencyRow);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::layoutCapturePage(juce::Rectangle<int> area)
{
    const auto total = area.getWidth();
    auto first = area.removeFromLeft(total * 27 / 100);
    area.removeFromLeft(10);
    auto second = area.removeFromLeft(total * 30 / 100);
    area.removeFromLeft(10);
    auto third = area;
    captureGroup.setBounds(first);
    captureResultsGroup.setBounds(second);
    timelineGroup.setBounds(third);

    auto capture = first.reduced(14);
    capture.removeFromTop(18);
    captureStateLabel.setBounds(takeRow(capture, 84, 8));
    captureToggleButton.setBounds(takeRow(capture, 48, 10));
    clearHistoryButton.setBounds(takeRow(capture, 38));

    auto results = second.reduced(14);
    results.removeFromTop(18);
    historyReportButton.setBounds(takeRow(results, 48, 10));
    historyPeaksButton.setBounds(takeRow(results, 48));

    auto timeline = third.reduced(14);
    timeline.removeFromTop(18);
    timelinePositionLabel.setBounds(takeRow(timeline, 52, 6));
    const auto pair = [&](juce::TextButton& left, juce::TextButton& right)
    {
        auto row = takeRow(timeline, 36, 6);
        left.setBounds(row.removeFromLeft(row.getWidth() / 2 - 3));
        row.removeFromLeft(6);
        right.setBounds(row);
    };
    pair(previousBarButton, nextBarButton);
    pair(previousBeatButton, nextBeatButton);
    readPointButton.setBounds(takeRow(timeline, 38, 12));
    goToBarLabel.setBounds(takeRow(timeline, 22, 2));
    auto barRow = takeRow(timeline, 34);
    goToBarButton.setBounds(barRow.removeFromRight(70));
    barRow.removeFromRight(8);
    goToBarInput.setBounds(barRow);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::layoutSettingsPage(juce::Rectangle<int> area)
{
    const auto width = (area.getWidth() - 20) / 3;
    const auto rowHeight = (area.getHeight() - 10) / 2;
    auto top = area.removeFromTop(rowHeight);
    area.removeFromTop(10);
    auto bottom = area;

    const auto column = [&](juce::Rectangle<int>& row)
    {
        auto cell = row.removeFromLeft(width);
        row.removeFromLeft(10);
        return cell;
    };
    auto cell1 = column(top), cell2 = column(top), cell3 = top;
    auto cell4 = column(bottom), cell5 = column(bottom), cell6 = bottom;
    timelineSettingsGroup.setBounds(cell1);
    readingGroup.setBounds(cell2);
    appearanceGroup.setBounds(cell3);
    shortcutsGroup.setBounds(cell4);
    speechGroup.setBounds(cell5);
    toolsGroup.setBounds(cell6);

    const auto inner = [](juce::Rectangle<int> cell) { cell = cell.reduced(14); cell.removeFromTop(18); return cell; };
    const auto labelAndCombo = [&](juce::Rectangle<int>& r, juce::Label& label, juce::ComboBox& box, int gap)
    {
        label.setBounds(takeRow(r, 22, 2));
        box.setBounds(takeRow(r, 32, gap));
    };

    auto a = inner(cell1);
    labelAndCombo(a, timelineResolutionLabel, timelineResolution, 10);
    labelAndCombo(a, timelineWindowLabel, timelineWindowSelector, 0);

    auto b = inner(cell2);
    labelAndCombo(b, conciseLabel, conciseSelector, 10);
    labelAndCombo(b, octaveLabel, octaveSelector, 0);

    auto c = inner(cell3);
    labelAndCombo(c, textSizeLabel, textSizeSelector, 10);
    labelAndCombo(c, contrastLabel, contrastSelector, 0);

    auto d = inner(cell4);
    labelAndCombo(d, shortcutProfileLabel, shortcutProfileSelector, 8);
    shortcutHintLabel.setBounds(d);

    auto e = inner(cell5);
    nvdaStatusLabel.setBounds(takeRow(e, 70, 8));
    testSpeechButton.setBounds(takeRow(e, 36));

    auto f = inner(cell6);
    diagnosticsButton.setBounds(takeRow(f, 36, 8));
    copyDiagnosticsButton.setBounds(takeRow(f, 36, 8));
    showLogButton.setBounds(takeRow(f, 36));
}

//==============================================================================
void CamiloSpectrumAnalyzerAudioProcessorEditor::showTab(Tab tab, bool announceIt)
{
    currentTab = tab;
    const auto index = static_cast<size_t>(tab);
    audioProcessor.setLastTab(static_cast<int>(index));
    for (size_t i = 0; i < pages.size(); ++i)
    {
        tabButtons[i].setToggleState(i == index, juce::dontSendNotification);
        for (auto* component : pages[i])
            component->setVisible(i == index);
    }
    resized();
    repaint();

    if (announceIt)
    {
        if (tabButtons[index].isShowing())
            tabButtons[index].grabKeyboardFocus();
        speakOnly("Pestaña "_u + juce::String(tabNames[index]) + ", "_u + juce::String(static_cast<int>(index) + 1) + " de 4."_u);
    }
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::setLabelText(juce::Label& label, const juce::String& text)
{
    if (label.getText() != text)
        label.setText(text, juce::dontSendNotification);
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeStatusText() const
{
    juce::String text("Audio: ");
    if (audioProcessor.getBlockCount() == 0)
        text << "todavía no llega"_u;
    else if (audioProcessor.getSecondsSinceLastBlock() > 1.0)
        text << "detenido"_u;
    else
        text << "llega";

    text << ". " << juce::String(audioProcessor.getSampleRateForDisplay(), 0) << " hercios, FFT de "_u
         << audioProcessor.getFftSize() << " puntos. Captura: "_u
         << (audioProcessor.isHistoryRecording() ? "activa" : "detenida") << ". NVDA: "_u;
    if (!speechResultKnown)
        text << "sin lecturas todavía."_u;
    else
        text << (lastSpeechResult == SpeechBackend::Result::ok ? "conectado." : "no disponible.");
    return text;
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeCaptureStateText() const
{
    const auto frames = audioProcessor.getHistoryFrameCount();
    const auto points = audioProcessor.getTimelinePointCount();
    if (!audioProcessor.isHistoryRecording() && frames == 0 && points == 0)
        return "Sin captura. Pulsa «Iniciar captura» con el audio sonando."_u;

    const auto seconds = estimateHistoryDurationSeconds(frames, audioProcessor.getSampleRateForDisplay(),
                                                        audioProcessor.getFftSize(), audioProcessor.getHopSize());
    return (audioProcessor.isHistoryRecording() ? "Captura activa: " : "Captura detenida: ")
         + juce::String(static_cast<juce::int64>(frames)) + " ventanas (unos "_u + juce::String(seconds, 1)
         + " s), "_u + juce::String(points) + " posiciones musicales."_u;
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeTimelinePositionText() const
{
    const auto count = audioProcessor.getTimelinePointCount();
    if (count == 0)
        return "Cronología vacía. Necesita una captura con la posición musical de REAPER."_u;

    Processor::TimelinePoint point;
    if (selectedTimelineIndex >= 0 && selectedTimelineIndex < count
        && audioProcessor.getTimelinePoint(selectedTimelineIndex, point))
        return "Posición "_u + juce::String(selectedTimelineIndex + 1) + " de " + juce::String(count)
             + ": compás "_u + juce::String(point.bar) + ", pulso " + juce::String(point.beat)
             + ". Nivel de lectura: "_u + levelName(timelineLevel) + "."_u;

    return "Sin posición seleccionada. Hay "_u + juce::String(count) + " posiciones."_u;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshStatus()
{
    setLabelText(statusBar, makeStatusText());
    setLabelText(captureStateLabel, makeCaptureStateText());
    setLabelText(timelinePositionLabel, makeTimelinePositionText());

    const auto toggleText = audioProcessor.isHistoryRecording() ? "Detener captura"_u : "Iniciar captura"_u;
    if (captureToggleButton.getButtonText() != toggleText)
    {
        captureToggleButton.setButtonText(toggleText);
        captureToggleButton.setTitle(toggleText);
    }
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::announce(const juce::String& message)
{
    // When the last reading did not reach NVDA, say so inside the results box
    // too: NVDA reads that box natively when it receives focus.
    auto shown = message;
    if (speechResultKnown && lastSpeechResult != SpeechBackend::Result::ok)
        shown = "AVISO: "_u + SpeechBackend::describe(lastSpeechResult) + "\n\n" + message;

    displayResult(shown);
    lastSpoken = message;
    speakOnly(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::speakOnly(const juce::String& message)
{
    juce::Component::SafePointer<CamiloSpectrumAnalyzerAudioProcessorEditor> safeThis(this);
    const auto generation = speechGeneration;
    juce::Timer::callAfterDelay(150, [safeThis, message, generation]
    {
        if (auto* editor = safeThis.getComponent())
            if (editor->speech != nullptr && editor->speechGeneration == generation)
                editor->speech->say(message);
    });
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::stopSpeech()
{
    ++speechGeneration; // readings that were waiting for their turn are dropped
    if (speech != nullptr)
        speech->cancel();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::toggleConcise()
{
    const auto nowConcise = !audioProcessor.isConciseReadings();
    audioProcessor.setConciseReadings(nowConcise);
    conciseSelector.setSelectedId(nowConcise ? 2 : 1, juce::dontSendNotification);
    speakOnly(nowConcise ? "Lecturas concisas."_u : "Lecturas completas."_u);
}

//==============================================================================
bool CamiloSpectrumAnalyzerAudioProcessorEditor::perform(shortcuts::Action action)
{
    using shortcuts::Action;
    switch (action)
    {
        case Action::liveSummary:       readFullReport(); return true;
        case Action::liveTopPeaks:      readTopPeaksList(); return true;
        case Action::fundamentalNote:   readFundamentalNote(); return true;
        case Action::focusFrequency:
            showTab(Tab::live, false);
            if (frequencyInput.isShowing())
                frequencyInput.grabKeyboardFocus();
            frequencyInput.selectAll();
            speakOnly("Campo de frecuencia en hercios. Escribe el valor y pulsa Enter."_u);
            return true;
        case Action::toggleCapture:     toggleCapture(); return true;
        case Action::historyReport:     readHistoryReport(); return true;
        case Action::historyPeaks:      readHistoryPeaks(); return true;
        case Action::clearHistory:      clearHistory(); return true;
        case Action::readTimeline:      readTimeline(); return true;
        case Action::previousBeat:      moveTimeline(TimelineLevel::beat, -1); return true;
        case Action::nextBeat:          moveTimeline(TimelineLevel::beat, 1); return true;
        case Action::previousBar:       moveTimeline(TimelineLevel::bar, -1); return true;
        case Action::nextBar:           moveTimeline(TimelineLevel::bar, 1); return true;
        case Action::previousPoint:     moveTimeline(TimelineLevel::point, -1); return true;
        case Action::nextPoint:         moveTimeline(TimelineLevel::point, 1); return true;
        case Action::firstPoint:        selectTimelinePosition(0); return true;
        case Action::lastPoint:         selectTimelinePosition(std::numeric_limits<int>::max()); return true;
        case Action::focusGoToBar:
            showTab(Tab::capture, false);
            if (goToBarInput.isShowing())
                goToBarInput.grabKeyboardFocus();
            goToBarInput.selectAll();
            speakOnly("Ir al compás. Escribe el número de compás y pulsa Enter."_u);
            return true;
        case Action::tabLive:           showTab(Tab::live); return true;
        case Action::tabCapture:        showTab(Tab::capture); return true;
        case Action::tabSettings:       showTab(Tab::settings); return true;
        case Action::tabHelp:           showTab(Tab::help); return true;
        case Action::help:              openHelp(); return true;
        case Action::diagnostics:       readDiagnostics(); return true;
        case Action::repeatReading:     repeatLastReading(); return true;
        case Action::stopSpeech:        stopSpeech(); return true;
        case Action::toggleConcise:     toggleConcise(); return true;
        case Action::copyResult:        copyResult(); return true;
        case Action::saveReport:        saveReport(); return true;
    }
    return false;
}

bool CamiloSpectrumAnalyzerAudioProcessorEditor::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    if (const auto* shortcut = shortcuts::find(key, shortcutProfile()))
        return perform(shortcut->action);
    return false;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::toggleCapture()
{
    if (audioProcessor.isHistoryRecording())
        stopHistoryCapture();
    else
        startHistoryCapture();
}

//==============================================================================
// Timeline: one reading can cover a single point (the finest detail), a whole beat
// or a whole bar. Beats and bars are summaries: the strongest peak of each band
// across everything that was recorded inside them.
void CamiloSpectrumAnalyzerAudioProcessorEditor::readTimeline()
{
    if (audioProcessor.getTimelinePointCount() == 0)
    {
        readTimelinePoint(); // says that the timeline is empty
        return;
    }
    if (timelineLevel == TimelineLevel::point && !concise())
        readTimelinePoint();
    else
        readTimelineSummary(timelineLevel);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTimelineSummary(TimelineLevel level)
{
    const auto points = loadTimeline(audioProcessor);
    if (points.empty())
    {
        readTimelinePoint();
        return;
    }

    if (selectedTimelineIndex < 0 || selectedTimelineIndex >= static_cast<int>(points.size()))
        selectedTimelineIndex = static_cast<int>(points.size()) - 1;
    selectedTimelineIndex = groupStart(points, selectedTimelineIndex, level);
    const auto s = summarise(points, selectedTimelineIndex, level);
    refreshStatus();

    juce::String message;
    if (s.readings == 0)
    {
        message = "Esta posición no se pudo leer. Vuelve a intentarlo."_u;
    }
    else if (concise())
    {
        message = "Compás "_u + juce::String(s.bar);
        if (level != TimelineLevel::bar)
            message << ", pulso " << (level == TimelineLevel::beat ? juce::String(s.firstBeat) : juce::String(points[static_cast<size_t>(s.first)].beat));
        if (level == TimelineLevel::point)
            message << ", " << points[static_cast<size_t>(s.first)].percent << " por ciento"_u;
        message << ": ";
        if (s.strongestBand < 0)
            message << "sin picos."_u;
        else
        {
            const auto& b = s.bands[static_cast<size_t>(s.strongestBand)];
            message << juce::String(b.frequency, 1) << " hercios, " << decibelWords(b.magnitude) << " ("
                    << juce::String(frequencyBandNames[static_cast<size_t>(s.strongestBand)]).toLowerCase() << ")";
            if (level == TimelineLevel::bar)
                message << ", en el pulso " << b.beat;
            message << ".";
        }
    }
    else
    {
        const auto where = level == TimelineLevel::bar ? "en el pulso " : "hacia el ";
        message << (level == TimelineLevel::bar ? "COMPÁS "_u + juce::String(s.bar) + "\n\n"
                                                : "PULSO " + juce::String(s.firstBeat) + " DEL COMPÁS "_u + juce::String(s.bar) + "\n\n");
        if (level == TimelineLevel::bar)
            message << "Pulsos registrados: del "_u << s.firstBeat << " al " << s.lastBeat << " (" << s.readings << " lecturas)\n"_u;
        else
            message << "Lecturas incluidas: "_u << s.readings << "\n"_u;
        message << "Métrica: "_u << s.numerator << " por " << s.denominator << "; tempo " << juce::String(s.bpm, 2) << " BPM\n"_u
                << "Cada lectura abarca unos "_u << s.windowMilliseconds << " milisegundos.\n"_u;
        if (s.strongestBand >= 0)
        {
            const auto& b = s.bands[static_cast<size_t>(s.strongestBand)];
            message << "Lo más fuerte "_u << (level == TimelineLevel::bar ? "del compás"_u : "del pulso") << ": " << juce::String(b.frequency, 2)
                    << " hercios ("_u << juce::String(frequencyBandNames[static_cast<size_t>(s.strongestBand)]).toLowerCase()
                    << "), " << juce::String(analysis::magnitudeToDb(b.magnitude), 1) << " dBFS.\n"_u;
        }
        message << "\nPICO MÁS FUERTE DE CADA BANDA\n"_u;
        for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
        {
            const auto& b = s.bands[band];
            if (!b.valid)
            {
                message << frequencyBandNames[band] << ": sin pico significativo.\n"_u;
                continue;
            }
            message << frequencyBandNames[band] << ": " << juce::String(b.frequency, 2) << " hercios, "
                    << juce::String(analysis::magnitudeToDb(b.magnitude), 1) << " dBFS, " << where
                    << (level == TimelineLevel::bar ? juce::String(b.beat) : juce::String(b.percent) + " % del pulso") << "\n";
        }
        message << "\nPulso o compás anterior y siguiente: "_u << shortcuts::modifierPrefix(shortcutProfile())
                << "flechas.";
    }

    announce(pendingTimelineNote + message);
    pendingTimelineNote = {};
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::moveTimeline(TimelineLevel level, int direction)
{
    const auto points = loadTimeline(audioProcessor);
    if (points.empty())
    {
        readTimelinePoint(); // says that the timeline is empty
        return;
    }

    timelineLevel = level;
    const auto last = static_cast<int>(points.size()) - 1;
    if (selectedTimelineIndex < 0 || selectedTimelineIndex > last)
    {
        selectedTimelineIndex = direction > 0 ? 0 : last;
    }
    else
    {
        const auto current = groupStart(points, selectedTimelineIndex, level);
        int target = -1;
        if (direction > 0)
        {
            const auto end = groupEnd(points, current, level);
            if (end < last)
                target = end + 1;
        }
        else if (current > 0)
        {
            target = groupStart(points, current - 1, level);
        }

        if (target < 0)
        {
            selectedTimelineIndex = current;
            const auto feminine = level == TimelineLevel::point;
            const auto word = levelName(level);
            pendingTimelineNote = direction > 0
                ? (feminine ? "Es la última "_u : "Es el último "_u) + word + (feminine ? " registrada.\n\n" : " registrado.\n\n")
                : (feminine ? "Es la primera "_u : "Es el primer "_u) + word + (feminine ? " registrada.\n\n" : " registrado.\n\n");
        }
        else
        {
            selectedTimelineIndex = target;
        }
    }
    selectedTimelineIndex = groupStart(points, selectedTimelineIndex, level);
    readTimeline();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::selectTimelinePosition(int index)
{
    const auto count = audioProcessor.getTimelinePointCount();
    if (count > 0)
        selectedTimelineIndex = juce::jlimit(0, count - 1, index);
    readTimeline();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::goToBar()
{
    const auto points = loadTimeline(audioProcessor);
    const auto text = goToBarInput.getText().trim();
    if (points.empty())
    {
        announce("Todavía no hay posiciones musicales en la captura. Inicia una captura mientras REAPER reproduce audio."_u);
        return;
    }
    if (text.isEmpty())
    {
        announce("Escribe el número de compás al que quieres ir."_u);
        return;
    }

    const auto bar = text.getIntValue();
    int found = -1;
    int lastBar = 0;
    int foundBar = 0;
    for (size_t i = 0; i < points.size(); ++i)
    {
        if (points[i].bar < 0)
            continue;
        lastBar = points[i].bar;
        if (points[i].bar >= bar)
        {
            found = static_cast<int>(i);
            foundBar = points[i].bar;
            break;
        }
    }

    timelineLevel = TimelineLevel::bar;
    if (found < 0)
    {
        selectedTimelineIndex = static_cast<int>(points.size()) - 1;
        pendingTimelineNote = "El compás "_u + juce::String(bar) + " no está registrado; el último registrado es el "_u
                            + juce::String(lastBar) + ". Se muestra ese compás.\n\n"_u;
    }
    else
    {
        selectedTimelineIndex = found;
        if (foundBar != bar)
            pendingTimelineNote = "No hay lecturas en el compás "_u + juce::String(bar) + "; se muestra el primero posterior, el "_u
                                + juce::String(foundBar) + ".\n\n"_u;
    }
    readTimeline();
}

//==============================================================================
void CamiloSpectrumAnalyzerAudioProcessorEditor::repeatLastReading()
{
    if (lastSpoken.isEmpty())
        speakOnly("Todavía no hay ninguna lectura que repetir."_u);
    else
        speakOnly(lastSpoken);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::copyResult()
{
    clipboardWriter(result.getText());
    speakOnly("Resultado copiado al portapapeles."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::copyDiagnostics()
{
    clipboardWriter(makeDiagnosticsText());
    speakOnly("Diagnóstico copiado al portapapeles."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::saveReport()
{
    const auto file = reports::save(result.getText());
    if (!file.existsAsFile())
    {
        diagnostics::log("No se pudo guardar el informe en "_u + reports::getFolder().getFullPathName());
        speakOnly("No se pudo guardar el informe. Comprueba que la carpeta Documentos se puede escribir."_u);
        return;
    }

    diagnostics::log("Informe guardado: "_u + file.getFullPathName());
    fileOpener(file);
    speakOnly("Informe guardado en "_u + file.getFullPathName() + " y abierto en el editor de texto."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::testSpeech()
{
    speakOnly("Prueba de lectura por voz. Si oyes esto, NVDA recibe las lecturas del plugin."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::showLogFile()
{
    const auto file = diagnostics::getLogFile();
    if (!file.existsAsFile())
        diagnostics::log("Carpeta del registro abierta desde el plugin"_u);
    file.revealToUser();
    speakOnly("Se abrió la carpeta del archivo de registro."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::openHelp()
{
    showTab(Tab::help, false);
    if (helpText.isShowing())
        helpText.grabKeyboardFocus();
    helpText.setCaretPosition(0);
    speakOnly(shortcuts::makeHelpText(shortcutProfile()));
}

//==============================================================================
juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeConciseAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    juce::String text("Picos: "_u);
    analysis::SpectralPeak strongest;
    int strongestBand = -1;
    bool any = false;
    for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
    {
        const auto peak = analysis::findBandPeak(spectrum.view(), Processor::frequencyBandEdges[band], bandHighEdge(band, sampleRate));
        if (!peak.valid)
            continue;
        text << (any ? ", " : "") << juce::String(frequencyBandNames[band]).toLowerCase() << " " << juce::String(peak.frequency, 0) << " hercios";
        any = true;
        if (peak.magnitude > strongest.magnitude)
        {
            strongest = peak;
            strongestBand = static_cast<int>(band);
        }
    }
    if (!any)
        return "Sin picos."_u;
    text << ". El más fuerte: "_u << juce::String(strongest.frequency, 1) << " hercios, " << decibelWords(strongest.magnitude) << ".";
    juce::ignoreUnused(strongestBand);
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFullReport()
{
    announce(liveReadingNotice() + (concise() ? makeConciseAnalysisText() : makeAnalysisText()));
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeaksList()
{
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto peaks = analysis::findTopPeaks(spectrum.view());
    juce::String message;
    if (concise())
    {
        int shown = 0;
        for (const auto& peak : peaks)
        {
            if (!peak.valid || shown >= 5)
                break;
            message << (shown == 0 ? "Picos: "_u : juce::String("; ")) << juce::String(peak.frequency, 1) << " hercios, " << decibelWords(peak.magnitude);
            ++shown;
        }
        message << (shown == 0 ? "Sin picos."_u : juce::String("."));
    }
    else
    {
        message = "DIEZ PICOS DEL ANÁLISIS EN VIVO\nOrdenados de mayor a menor nivel.\n\n"_u;
        int available = 0;
        for (int i = 0; i < static_cast<int>(peaks.size()); ++i)
        {
            if (!peaks[static_cast<size_t>(i)].valid)
                continue;
            ++available;
            message << "Posición "_u << juce::String(i + 1)
                    << "\n" << describePeak(peaks[static_cast<size_t>(i)]) << "\n\n";
        }
        if (available == 0)
            message << "No se detectaron picos por encima del umbral de análisis."_u;
        else if (available < static_cast<int>(peaks.size()))
            message << "Se encontraron " << available << " picos diferenciados."_u;
    }
    announce(liveReadingNotice() + message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFundamentalNote()
{
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto fundamental = analysis::estimateFundamental(spectrum.view());
    juce::String message;

    if (!fundamental.valid)
    {
        message = concise() ? "Sin nota clara."_u
                            : "No se pudo estimar una nota fundamental. Reproduce una señal tonal estable y con suficiente nivel."_u;
    }
    else
    {
        const auto octave = audioProcessor.getMiddleCOctave();
        const auto note = analysis::describeNote(fundamental.frequency, octave);
        const auto alternative = fundamental.alternativeFrequency > 0.0
            ? analysis::describeNote(fundamental.alternativeFrequency, octave) : analysis::NoteInfo();

        if (concise())
        {
            message = note.name + ", "
                    + (std::abs(note.cents) <= 2 ? juce::String("afinada")
                       : juce::String(std::abs(note.cents)) + (note.cents > 0 ? " cents alta"_u : " cents baja"_u));
            if (fundamental.alternativeFrequency > 0.0)
                message << ". Octava dudosa, también "_u << alternative.name;
            message << ".";
        }
        else
        {
            message = juce::String("NOTA FUNDAMENTAL ESTIMADA\n\n")
                    + "Nota: " + note.name + "\n"
                    + "Frecuencia: " + juce::String(fundamental.frequency, 2) + " hercios\n"
                    + "Desviación: "_u + (note.cents > 0 ? "+" : "") + juce::String(note.cents) + " cents\n";

            if (fundamental.fundamentalPresent)
                message << "Nivel estimado: " << juce::String(analysis::magnitudeToDb(fundamental.fundamentalMagnitude), 1) << " dBFS\n";
            else
                message << "La frecuencia fundamental no aparece en el espectro; se estimó a partir de sus armónicos.\n"_u;

            if (fundamental.alternativeFrequency > 0.0)
                message << "Octava dudosa: el espectro también encaja con "_u << alternative.name << " ("
                        << juce::String(fundamental.alternativeFrequency, 2) << " hercios).\n"_u;

            message << "Armónicos detectados: "_u << fundamental.harmonicsFound
                    << " de " << fundamental.harmonicsExpected << "\n\n"
                    << "La detección se basa en la estructura armónica y puede fallar con acordes, percusión, ruido o varias fuentes simultáneas."_u;
        }
    }
    announce(liveReadingNotice() + message);
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    juce::String text;
    text << "ANÁLISIS DE FRECUENCIAS\n"_u
         << "Frecuencia de muestreo: " << juce::String(sampleRate, 0) << " hercios.\n"
         << "FFT: " << juce::String(audioProcessor.getFftSize()) << " muestras; resolución nominal: "_u
         << juce::String(sampleRate / audioProcessor.getFftSize(), 3)
         << " hercios por bin; solapamiento: 75 por ciento.\n\n";

    for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
    {
        const auto peak = analysis::findBandPeak(spectrum.view(), Processor::frequencyBandEdges[band],
                                                 bandHighEdge(band, sampleRate));
        text << makeBandReport(frequencyBandNames[band], peak) << "\n";
    }

    text << "\nLos canales izquierdo y derecho se analizan por separado y se combinan por potencia. "_u
         << "Una señal presente en un solo canal se lee unos 3 decibelios más baja. "_u
         << "Los picos dominantes no equivalen necesariamente a la frecuencia fundamental. "_u
         << "La precisión depende del contenido, ruido, transitorios y frecuencia de muestreo."_u;

    if (const auto replaced = audioProcessor.getSanitisedSampleCount(); replaced > 0)
        text << "\n\nAVISO: desde que se cargó el plugin se sustituyeron "_u
             << juce::String(static_cast<juce::int64>(replaced))
             << " muestras no válidas (NaN, infinito o valores absurdos) en la entrada. Revisa los plugins anteriores en la cadena."_u;
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::displayResult(const juce::String& text)
{
    result.setText(text, juce::dontSendNotification);
    result.setCaretPosition(0);
    if (result.isShowing())
        result.grabKeyboardFocus();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::onSpeechResult(SpeechBackend::Result outcome)
{
    if (!speechResultKnown || lastSpeechResult != outcome)
        diagnostics::log("NVDA: " + SpeechBackend::describe(outcome));
    speechResultKnown = true;
    lastSpeechResult = outcome;
    setLabelText(nvdaStatusLabel, SpeechBackend::describe(outcome));
    refreshStatus();
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::liveReadingNotice() const
{
    if (audioProcessor.getBlockCount() == 0)
        return "AVISO: el plugin todavía no ha recibido audio. Reproduce algo en REAPER.\n\n"_u;

    const auto silentSeconds = audioProcessor.getSecondsSinceLastBlock();
    if (silentSeconds > 1.0)
        return "AVISO: no llega audio al plugin desde hace "_u + juce::String(silentSeconds, 1)
             + " segundos (transporte detenido, pista silenciada o plugin en bypass). Las lecturas corresponden al último audio recibido.\n\n"_u;

    return {};
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshAnalysis()
{
    displayResult(makeAnalysisText());
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readSelectedBand()
{
    const auto selected = bandSelector.getSelectedId();
    if (selected < 1 || selected > 6)
        return;

    const auto band = static_cast<size_t>(selected - 1);
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto peak = analysis::findBandPeak(spectrum.view(), Processor::frequencyBandEdges[band],
                                             bandHighEdge(band, sampleRate));
    announce(liveReadingNotice() + makeBandReport(frequencyBandNames[band], peak));
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readCustomFrequency()
{
    const auto frequencyText = frequencyInput.getText().trim().replace(",", ".");
    const auto requestedFrequency = frequencyText.getDoubleValue();
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    juce::String message;

    if (frequencyText.isEmpty() || requestedFrequency <= 0.0
        || sampleRate <= 0.0 || requestedFrequency > sampleRate * 0.5)
    {
        message = "Frecuencia no válida. Introduce un valor mayor que cero y no superior a "_u
                + juce::String(sampleRate * 0.5, 0)
                + " hercios, que es el límite de Nyquist actual."_u;
    }
    else
    {
        audioProcessor.setCustomFrequency(requestedFrequency);
        message = describeFrequencyLevel(snapshotSpectrum(audioProcessor, 0), requestedFrequency);
    }

    announce(liveReadingNotice() + message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::startHistoryCapture()
{
    selectedTimelineIndex = -1;
    audioProcessor.startHistoryCapture();
    refreshStatus();
    announce("Captura iniciada. El historial anterior se ha borrado. El analizador acumulará espectros mientras reciba audio."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::stopHistoryCapture()
{
    audioProcessor.stopHistoryCapture();
    refreshStatus();

    // Stopping a capture should immediately present the accumulated analysis,
    // not replace the results area with a one-line confirmation.
    readHistoryReport();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readHistoryReport()
{
    const auto frames = audioProcessor.getHistoryFrameCount();
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    juce::String message;
    if (frames == 0)
    {
        message = "El historial está vacío. Inicia una captura con el botón «Iniciar captura» mientras se reproduce audio."_u;
    }
    else
    {
        const auto averageSpectrum = snapshotSpectrum(audioProcessor, 1);
        const auto maximumSpectrum = snapshotSpectrum(audioProcessor, 2);
        const auto seconds = estimateHistoryDurationSeconds(frames, sampleRate, audioProcessor.getFftSize(), audioProcessor.getHopSize());
        message << "INFORME DEL HISTORIAL\n\n"
                << "Estado de captura: " << (audioProcessor.isHistoryRecording() ? "activa" : "detenida") << "\n"
                << "Ventanas acumuladas: " << juce::String(static_cast<juce::int64>(frames)) << "\n"
                << "Posiciones musicales registradas: "_u
                << juce::String(audioProcessor.getTimelinePointCount()) << "\n"
                << "Duración aproximada: "_u << juce::String(seconds, 1) << " segundos\n";
        for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
        {
            const auto low = Processor::frequencyBandEdges[band];
            const auto high = bandHighEdge(band, sampleRate);
            const auto average = analysis::findBandPeak(averageSpectrum.view(), low, high);
            const auto maximum = analysis::findBandPeak(maximumSpectrum.view(), low, high);
            message << "\n" << frequencyBandNames[band] << "\n"
                    << "Pico del promedio espectral: " << describePeak(average) << "\n"
                    << "Pico máximo registrado: "_u << describePeak(maximum) << "\n";
        }
        message << "El promedio representa la media de las magnitudes espectrales capturadas; los máximos conservan el mayor nivel observado en cada frecuencia."_u;
    }
    announce(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readHistoryPeaks()
{
    const auto frames = audioProcessor.getHistoryFrameCount();
    juce::String message;
    if (frames == 0)
    {
        message = "El historial está vacío. Inicia una captura con el botón «Iniciar captura» mientras se reproduce audio."_u;
    }
    else
    {
        const auto spectrum = snapshotSpectrum(audioProcessor, 2);
        const auto peaks = analysis::findTopPeaks(spectrum.view());
        message = "DIEZ PICOS MÁS FUERTES DEL HISTORIAL\nOrdenados por nivel máximo registrado.\n\n"_u;
        int available = 0;
        for (int i = 0; i < static_cast<int>(peaks.size()); ++i)
        {
            if (!peaks[static_cast<size_t>(i)].valid)
                continue;
            ++available;
            message << "Posición "_u << juce::String(i + 1)
                    << "\n" << describePeak(peaks[static_cast<size_t>(i)]) << "\n\n";
        }
        if (available == 0)
            message << "No se detectaron picos por encima del umbral."_u;
    }
    announce(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::clearHistory()
{
    selectedTimelineIndex = -1;
    audioProcessor.clearHistory();
    refreshStatus();
    announce("Historial borrado. La captura está detenida."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTimelinePoint()
{
    const auto count = audioProcessor.getTimelinePointCount();
    juce::String message;
    if (count == 0)
    {
        message = "Todavía no hay posiciones musicales en el historial. Inicia la captura mientras REAPER reproduce audio."_u;
    }
    else
    {
        if (selectedTimelineIndex < 0)
            selectedTimelineIndex = count - 1;
        selectedTimelineIndex = juce::jlimit(0, count - 1, selectedTimelineIndex);
        Processor::TimelinePoint point;
        if (!audioProcessor.getTimelinePoint(selectedTimelineIndex, point))
        {
            message = "El punto del historial está siendo actualizado. Vuelve a consultarlo."_u;
        }
        else
        {
            message << "CRONOLOGÍA MUSICAL\n\n"_u
                    << "Posición "_u << (selectedTimelineIndex + 1) << " de " << count << "\n"
                    << "Compás: "_u << point.bar << "\n"
                    << "Pulso: " << point.beat << "\n"
                    << "Porcentaje del pulso: " << point.percent << " %\n"
                    << "Métrica: "_u << point.numerator << " por " << point.denominator << "\n"
                    << "Tempo comunicado por REAPER: " << juce::String(point.bpm, 2) << " BPM\n"
                    << "Cada lectura del espectro abarca unos "_u
                    << juce::String(point.windowMilliseconds)
                    << " milisegundos centrados en esta posición.\n\n"_u
                    << "PICOS POR BANDA\n";

            for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
            {
                if (point.frequencies[band] <= 0.0 || point.magnitudes[band] <= analysis::silenceFloor)
                {
                    message << frequencyBandNames[band] << ": sin pico significativo.\n";
                    continue;
                }
                message << frequencyBandNames[band] << ": " << juce::String(point.frequencies[band], 2)
                        << " hercios, " << juce::String(analysis::magnitudeToDb(point.magnitudes[band]), 1) << " dBFS\n";
            }
            message << "Para recorrer las porciones usa "_u + shortcuts::modifierPrefix(shortcutProfile()) + "Re Pág y Av Pág."_u;
        }
    }
    refreshStatus();
    announce(pendingTimelineNote + message);
    pendingTimelineNote = {};
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::checkHealth()
{
    const auto sanitised = audioProcessor.getSanitisedSampleCount();
    if (sanitised > loggedSanitisedSamples)
    {
        diagnostics::log("La entrada contiene valores no válidos (NaN, infinito o absurdos): "_u
                         + juce::String(static_cast<juce::int64>(sanitised - loggedSanitisedSamples))
                         + " muestras sustituidas desde el último aviso, "_u
                         + juce::String(static_cast<juce::int64>(sanitised)) + " en total."_u);
        loggedSanitisedSamples = sanitised;
    }

    const auto invalidHost = audioProcessor.getInvalidHostDataCount();
    if (invalidHost > loggedInvalidHostBlocks)
    {
        diagnostics::log("El host envió datos de posición musical no válidos en "_u
                         + juce::String(static_cast<juce::int64>(invalidHost - loggedInvalidHostBlocks))
                         + " bloques desde el último aviso."_u);
        loggedInvalidHostBlocks = invalidHost;
    }

    const auto receiving = audioProcessor.getBlockCount() > 0 && audioProcessor.getSecondsSinceLastBlock() <= 1.0;
    if (audioStateKnown && receiving != wasReceivingAudio)
        diagnostics::log(receiving ? "Vuelve a llegar audio al plugin."_u
                                   : "Ya no llega audio al plugin (más de 1 segundo sin bloques)."_u);
    audioStateKnown = true;
    wasReceivingAudio = receiving;

    refreshStatus();
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeDiagnosticsText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto fftSize = audioProcessor.getFftSize();
    const auto silentSeconds = audioProcessor.getSecondsSinceLastBlock();
    juce::String text;
    text << "DIAGNÓSTICO\n\n"_u
         << "Versión del plugin: "_u << JucePlugin_VersionString << "\n"
         << "Programa anfitrión: "_u << juce::PluginHostType().getHostDescription() << "\n"
         << "Frecuencia de muestreo: " << juce::String(sampleRate, 0) << " hercios\n"
         << "Tamaño de bloque más reciente: "_u << audioProcessor.getLastBlockSize() << " muestras\n"
         << "FFT del análisis: "_u << fftSize << " muestras, "_u
         << juce::String(sampleRate / fftSize, 2) << " hercios por bin, ventana de "_u
         << juce::String(juce::roundToInt(1000.0 * fftSize / std::max(1.0, sampleRate))) << " ms\n"
         << "Ventana de la cronología: "_u
         << juce::String(juce::roundToInt(audioProcessor.getTimelineWindowMilliseconds(audioProcessor.getTimelineWindow())))
         << " ms\n";

    if (audioProcessor.getBlockCount() == 0)
        text << "Audio recibido: todavía ningún bloque\n"_u;
    else
        text << "Audio recibido: " << juce::String(static_cast<juce::int64>(audioProcessor.getBlockCount()))
             << " bloques; el último hace "_u << juce::String(silentSeconds, 1) << " segundos\n"_u;

    text << "Posición musical y tempo del host: "_u
         << (audioProcessor.isMusicalPositionAvailable() ? "recibidos" : "no recibidos") << "\n"
         << "Muestras no válidas sustituidas: "_u
         << juce::String(static_cast<juce::int64>(audioProcessor.getSanitisedSampleCount())) << "\n"
         << "Bloques con datos de posición no válidos: "_u
         << juce::String(static_cast<juce::int64>(audioProcessor.getInvalidHostDataCount())) << "\n"
         << "Estado de NVDA: "_u
         << (speechResultKnown ? SpeechBackend::describe(lastSpeechResult) : "todavía no se ha enviado ninguna lectura"_u) << "\n\n"
         << "Archivo de registro: "_u << diagnostics::getLogFile().getFullPathName() << "\n";

    const auto tail = diagnostics::tail(12);
    text << (tail.isEmpty() ? juce::String("El registro todavía está vacío."_u) : "Últimas líneas del registro:\n"_u + tail);
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readDiagnostics()
{
    announce(makeDiagnosticsText());
}
