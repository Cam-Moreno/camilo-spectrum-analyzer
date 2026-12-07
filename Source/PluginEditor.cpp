#include "PluginEditor.h"
#include "DiagnosticLog.h"
#include <cmath>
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
    const auto modifiers = key.getModifiers();
    if (modifiers.isCtrlDown() && modifiers.isAltDown())
        return false; // plugin-wide shortcut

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
constexpr juce::uint32 colourBackground = 0xff1b1f24;
constexpr juce::uint32 colourOutline    = 0xff4b5a6b;
constexpr juce::uint32 colourAccent     = 0xff2f6fb5;
constexpr juce::uint32 colourButton     = 0xff2c3540;
constexpr juce::uint32 colourText       = 0xffe6edf3;
constexpr juce::uint32 colourMuted      = 0xffb8c7d8;

void styleButton(juce::TextButton& button, bool primary = false)
{
    button.setColour(juce::TextButton::buttonColourId, juce::Colour(primary ? colourAccent : colourButton));
    button.setColour(juce::TextButton::buttonOnColourId, juce::Colour(colourAccent));
    button.setColour(juce::TextButton::textColourOffId, juce::Colour(colourText));
    button.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    button.setHasFocusOutline(true);
}

void styleGroup(juce::GroupComponent& group)
{
    group.setColour(juce::GroupComponent::outlineColourId, juce::Colour(colourOutline));
    group.setColour(juce::GroupComponent::textColourId, juce::Colour(colourText));
    group.setTitle(group.getText()); // screen readers announce the group by its title
}

void styleLabel(juce::Label& label, bool muted = false)
{
    label.setColour(juce::Label::textColourId, juce::Colour(muted ? colourMuted : colourText));
    label.setMinimumHorizontalScale(1.0f); // wrap long text instead of squeezing it
}

juce::Rectangle<int> takeRow(juce::Rectangle<int>& area, int height, int gapAfter = 0)
{
    auto row = area.removeFromTop(height);
    area.removeFromTop(gapAfter);
    return row;
}

const char* tabNames[] = { "En vivo", "Captura", "Ajustes", "Ayuda" };
}

CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& owner, std::unique_ptr<SpeechBackend> speechBackend)
    : AudioProcessorEditor(&owner), audioProcessor(owner)
{
    setResizable(true, true);
    setResizeLimits(880, 640, 1600, 1300);
    setSize(920, 720);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    buildHeader();
    buildTabs();
    buildLivePage();
    buildCapturePage();
    buildSettingsPage();
    buildHelpPage();
    buildResultArea();

    speech = std::make_unique<SpeechService>(std::move(speechBackend),
                                             [this](SpeechBackend::Result outcome) { onSpeechResult(outcome); });

    showTab(Tab::live, false);
    refreshStatus();
    diagnostics::log("Editor abierto"_u);
    startTimer(500);
}

CamiloSpectrumAnalyzerAudioProcessorEditor::~CamiloSpectrumAnalyzerAudioProcessorEditor()
{
    stopTimer();
    diagnostics::log("Editor cerrado"_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildHeader()
{
    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(juce::FontOptions(22.0f, juce::Font::bold)));
    heading.setColour(juce::Label::textColourId, juce::Colour(colourText));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Analizador de espectro con lectura directa mediante NVDA."_u);
    addAndMakeVisible(heading);

    styleLabel(statusBar, true);
    statusBar.setFont(juce::Font(juce::FontOptions(14.0f)));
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
        button.setButtonText(name);
        button.setRadioGroupId(1001);
        button.setClickingTogglesState(true);
        button.setTitle("Pestaña "_u + name);
        button.setDescription("Pestaña "_u + juce::String(static_cast<int>(i) + 1) + " de 4. Atajo: Control más Alt más "_u
                              + juce::String(static_cast<int>(i) + 1) + "."_u);
        button.onClick = [this, i] { showTab(static_cast<Tab>(i)); };
        styleButton(button);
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
                               std::function<void()> callback, bool primary = false)
    {
        button.setTitle(title);
        button.setDescription(description);
        button.onClick = std::move(callback);
        styleButton(button, primary);
        add(button);
    };

    styleGroup(liveReportsGroup);
    styleGroup(liveQueriesGroup);
    add(liveReportsGroup);
    add(liveQueriesGroup);

    configure(fullButton, "Resumen completo"_u,
        "Lee el pico dominante de cada una de las seis bandas de frecuencia. Atajo: Control más Alt más R."_u,
        [this] { readFullReport(); }, true);
    configure(peaksButton, "Diez picos"_u,
        "Lee los diez picos más destacados del espectro actual. Atajo: Control más Alt más P."_u,
        [this] { readTopPeaksList(); });
    configure(fundamentalButton, "Nota fundamental"_u,
        "Estima la nota fundamental a partir de la serie de armónicos. Atajo: Control más Alt más N."_u,
        [this] { readFundamentalNote(); });

    styleLabel(bandLabel);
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

    styleLabel(frequencyLabel);
    frequencyLabel.setTitle("Campo de frecuencia");
    frequencyLabel.setDescription("Etiqueta del campo donde se introduce la frecuencia que se desea consultar, en hercios.");
    add(frequencyLabel);
    frequencyInput.setText(juce::String(audioProcessor.getCustomFrequency(), 6).trimCharactersAtEnd("0").trimCharactersAtEnd("."),
                           juce::dontSendNotification);
    frequencyInput.setInputRestrictions(12, "0123456789.,");
    frequencyInput.setTitle("Frecuencia en hercios");
    frequencyInput.setDescription("Escribe una frecuencia en hercios, por ejemplo 1000, y pulsa Enter. Atajo para llegar aquí: Control más Alt más F."_u);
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
                               std::function<void()> callback, bool primary = false)
    {
        button.setTitle(title);
        button.setDescription(description);
        button.onClick = std::move(callback);
        styleButton(button, primary);
        add(button);
    };

    for (auto* group : { &captureGroup, &captureResultsGroup, &timelineGroup })
    {
        styleGroup(*group);
        add(*group);
    }

    styleLabel(captureStateLabel, true);
    captureStateLabel.setJustificationType(juce::Justification::topLeft);
    captureStateLabel.setTitle("Estado de la captura"_u);
    captureStateLabel.setDescription("Indica si la captura está activa, cuántas ventanas y posiciones musicales lleva."_u);
    add(captureStateLabel);
    configure(captureToggleButton, "Iniciar captura"_u,
        "Inicia una captura nueva (borra la anterior) o detiene la que está activa. Al detenerla se lee el informe. Atajo: Control más Alt más Espacio."_u,
        [this] { toggleCapture(); }, true);
    configure(clearHistoryButton, "Borrar captura"_u,
        "Borra los datos acumulados y detiene la captura. Atajo: Control más Alt más B."_u,
        [this] { clearHistory(); });

    configure(historyReportButton, "Informe de la captura"_u,
        "Lee los picos del promedio y los máximos registrados en cada banda. Atajo: Control más Alt más H."_u,
        [this] { readHistoryReport(); });
    configure(historyPeaksButton, "Picos de la captura"_u,
        "Lee los diez picos más fuertes registrados durante la captura. Atajo: Control más Alt más Mayúscula más P."_u,
        [this] { readHistoryPeaks(); });

    styleLabel(timelinePositionLabel, true);
    timelinePositionLabel.setJustificationType(juce::Justification::topLeft);
    timelinePositionLabel.setTitle("Posición de la cronología"_u);
    timelinePositionLabel.setDescription("Indica qué posición de la cronología está seleccionada y cuántas hay."_u);
    add(timelinePositionLabel);
    configure(previousPointButton, "Anterior"_u, "Selecciona y lee la posición anterior. Atajo: Control más Alt más flecha izquierda."_u,
        [this] { moveTimelineSelection(-1); });
    configure(readPointButton, "Leer posición"_u, "Lee el compás, el pulso y los picos de cada banda de la posición seleccionada. Atajo: Control más Alt más T."_u,
        [this] { readTimelinePoint(); }, true);
    configure(nextPointButton, "Siguiente"_u, "Selecciona y lee la posición siguiente. Atajo: Control más Alt más flecha derecha."_u,
        [this] { moveTimelineSelection(1); });
    configure(firstPointButton, "Primera"_u, "Selecciona y lee la primera posición. Atajo: Control más Alt más Inicio."_u,
        [this] { selectTimelinePoint(0); });
    configure(lastPointButton, "Última"_u, "Selecciona y lee la última posición. Atajo: Control más Alt más Fin."_u,
        [this] { selectTimelinePoint(std::numeric_limits<int>::max()); });

    styleLabel(goToBarLabel);
    goToBarLabel.setTitle("Campo del número de compás"_u);
    goToBarLabel.setDescription("Etiqueta del campo donde se escribe el compás al que se quiere saltar."_u);
    add(goToBarLabel);
    goToBarInput.setInputRestrictions(6, "0123456789");
    goToBarInput.setTitle("Ir al compás"_u);
    goToBarInput.setDescription("Escribe un número de compás y pulsa Enter para leer la primera posición registrada desde ese compás. Atajo para llegar aquí: Control más Alt más G."_u);
    goToBarInput.onReturnKey = [this] { goToBar(); };
    goToBarInput.setHasFocusOutline(true);
    add(goToBarInput);
    configure(goToBarButton, "Ir"_u, "Salta al compás escrito en el campo y lee esa posición."_u,
        [this] { goToBar(); });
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
        styleButton(button);
        add(button);
    };

    for (auto* group : { &timelineSettingsGroup, &notationGroup, &toolsGroup })
    {
        styleGroup(*group);
        add(*group);
    }

    styleLabel(timelineResolutionLabel);
    timelineResolutionLabel.setTitle("Resolución de la cronología"_u);
    timelineResolutionLabel.setDescription("Elige cada cuántos puntos porcentuales del pulso se agrupan las lecturas: diez, cinco o uno por ciento."_u);
    add(timelineResolutionLabel);
    timelineResolution.addItem("Cada 10 por ciento", 10);
    timelineResolution.addItem("Cada 5 por ciento", 5);
    timelineResolution.addItem("Cada 1 por ciento", 1);
    timelineResolution.setSelectedId(audioProcessor.getTimelineResolutionPercent(), juce::dontSendNotification);
    timelineResolution.setTitle("Resolución de la cronología musical"_u);
    timelineResolution.setDescription("Selecciona la separación entre posiciones de la cronología musical. Una resolución fina solo tiene sentido con una ventana de análisis corta."_u);
    timelineResolution.onChange = [this] { audioProcessor.setTimelineResolutionPercent(timelineResolution.getSelectedId()); };
    timelineResolution.setHasFocusOutline(true);
    add(timelineResolution);

    styleLabel(timelineWindowLabel);
    timelineWindowLabel.setTitle("Ventana de la cronología"_u);
    timelineWindowLabel.setDescription("Elige la duración de la ventana de análisis de la cronología. Una ventana corta sigue mejor los cambios en el tiempo, pero distingue peor las notas graves."_u);
    add(timelineWindowLabel);
    fillTimelineWindowChoices();
    timelineWindowSelector.setSelectedId(audioProcessor.getTimelineWindow() + 1, juce::dontSendNotification);
    timelineWindowSelector.setTitle("Ventana de la cronología musical"_u);
    timelineWindowSelector.setDescription("Selecciona detalle de frecuencia, equilibrada o detalle temporal. Cada opción indica la duración de la ventana y el paso en hercios."_u);
    timelineWindowSelector.onChange = [this] { audioProcessor.setTimelineWindow(timelineWindowSelector.getSelectedId() - 1); };
    timelineWindowSelector.setHasFocusOutline(true);
    add(timelineWindowSelector);

    styleLabel(octaveLabel);
    octaveLabel.setTitle("Numeración de octavas"_u);
    octaveLabel.setDescription("Elige cómo se numera la octava del Do central al nombrar las notas."_u);
    add(octaveLabel);
    octaveSelector.addItem("Do central = Do 4 (estándar MIDI)"_u, 4);
    octaveSelector.addItem("Do central = Do 3 (Yamaha)"_u, 3);
    octaveSelector.setSelectedId(audioProcessor.getMiddleCOctave(), juce::dontSendNotification);
    octaveSelector.setTitle("Numeración de octavas"_u);
    octaveSelector.setDescription("Elige si el Do central se llama Do 4, como en MIDI, o Do 3, como en los teclados Yamaha."_u);
    octaveSelector.onChange = [this] { audioProcessor.setMiddleCOctave(octaveSelector.getSelectedId()); };
    octaveSelector.setHasFocusOutline(true);
    add(octaveSelector);

    styleLabel(nvdaStatusLabel, true);
    nvdaStatusLabel.setJustificationType(juce::Justification::topLeft);
    nvdaStatusLabel.setText("NVDA: pendiente de la primera lectura."_u, juce::dontSendNotification);
    nvdaStatusLabel.setTitle("Estado de NVDA"_u);
    nvdaStatusLabel.setDescription("Indica si la última lectura llegó a NVDA. Si no llega, el motivo aparece aquí y las lecturas solo se muestran en el cuadro de resultados."_u);
    add(nvdaStatusLabel);
    configure(testSpeechButton, "Probar lectura por voz"_u,
        "Envía una frase de prueba a NVDA para comprobar que las lecturas llegan."_u,
        [this] { testSpeech(); });

    configure(diagnosticsButton, "Leer diagnóstico"_u,
        "Lee el estado del plugin: versión, frecuencia de muestreo, bloque, FFT, audio recibido, NVDA y las últimas líneas del registro. Atajo: Control más Alt más D."_u,
        [this] { readDiagnostics(); });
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
    helpText.setText(shortcuts::makeHelpText(), juce::dontSendNotification);
    helpText.setFont(juce::Font(juce::FontOptions(15.0f)));
    addAndMakeVisible(helpText);
    pages[static_cast<size_t>(Tab::help)].push_back(&helpText);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::buildResultArea()
{
    styleGroup(outputGroup);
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
    result.setText("Bienvenido. Con el audio sonando, pulsa Ctrl+Alt+R para leer un resumen del análisis. Ctrl+Alt+A abre la ayuda con todos los atajos, y Ctrl+Alt+1 a 4 cambian de pestaña."_u,
                   juce::dontSendNotification);
    result.setFont(juce::Font(juce::FontOptions(15.0f)));
    addAndMakeVisible(result);

    repeatButton.setTitle("Repetir lectura"_u);
    repeatButton.setDescription("Vuelve a leer en voz alta la última lectura. Atajo: Control más Alt más E."_u);
    repeatButton.onClick = [this] { repeatLastReading(); };
    styleButton(repeatButton);
    addAndMakeVisible(repeatButton);

    copyResultButton.setTitle("Copiar resultado"_u);
    copyResultButton.setDescription("Copia el texto del cuadro de resultados al portapapeles. Atajo: Control más Alt más C."_u);
    copyResultButton.onClick = [this] { copyResult(); };
    styleButton(copyResultButton);
    addAndMakeVisible(copyResultButton);
}

//==============================================================================
void CamiloSpectrumAnalyzerAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(colourBackground));
    g.setColour(juce::Colour(colourOutline));
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(6.0f), 8.0f, 1.0f);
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

    const auto contentHeight = juce::jlimit(250, 340, area.getHeight() * 52 / 100);
    const auto content = takeRow(area, contentHeight, 8);
    layoutLivePage(content);
    layoutCapturePage(content);
    layoutSettingsPage(content);
    helpText.setBounds(content);

    outputGroup.setBounds(area);
    auto output = area.reduced(12);
    output.removeFromTop(16);
    auto buttons = takeRow(output, 32, 6);
    copyResultButton.setBounds(buttons.removeFromRight(170));
    buttons.removeFromRight(8);
    repeatButton.setBounds(buttons.removeFromRight(170));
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
    fullButton.setBounds(takeRow(reports, 44, 8));
    peaksButton.setBounds(takeRow(reports, 44, 8));
    fundamentalButton.setBounds(takeRow(reports, 44));

    auto queries = right.reduced(14);
    queries.removeFromTop(18);
    bandLabel.setBounds(takeRow(queries, 22, 2));
    auto bandRow = takeRow(queries, 34, 16);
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
    captureStateLabel.setBounds(takeRow(capture, 72, 6));
    captureToggleButton.setBounds(takeRow(capture, 44, 8));
    clearHistoryButton.setBounds(takeRow(capture, 34));

    auto results = second.reduced(14);
    results.removeFromTop(18);
    historyReportButton.setBounds(takeRow(results, 44, 8));
    historyPeaksButton.setBounds(takeRow(results, 44));

    auto timeline = third.reduced(14);
    timeline.removeFromTop(18);
    timelinePositionLabel.setBounds(takeRow(timeline, 40, 4));
    auto navigation = takeRow(timeline, 34, 6);
    const auto side = juce::jmax(94, navigation.getWidth() * 28 / 100);
    previousPointButton.setBounds(navigation.removeFromLeft(side));
    navigation.removeFromLeft(6);
    nextPointButton.setBounds(navigation.removeFromRight(side));
    navigation.removeFromRight(6);
    readPointButton.setBounds(navigation);
    auto ends = takeRow(timeline, 34, 12);
    firstPointButton.setBounds(ends.removeFromLeft(ends.getWidth() / 2 - 3));
    ends.removeFromLeft(6);
    lastPointButton.setBounds(ends);
    goToBarLabel.setBounds(takeRow(timeline, 22, 2));
    auto barRow = takeRow(timeline, 34);
    goToBarButton.setBounds(barRow.removeFromRight(70));
    barRow.removeFromRight(8);
    goToBarInput.setBounds(barRow);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::layoutSettingsPage(juce::Rectangle<int> area)
{
    const auto width = (area.getWidth() - 20) / 3;
    auto first = area.removeFromLeft(width);
    area.removeFromLeft(10);
    auto second = area.removeFromLeft(width);
    area.removeFromLeft(10);
    auto third = area;
    timelineSettingsGroup.setBounds(first);
    notationGroup.setBounds(second);
    toolsGroup.setBounds(third);

    auto timeline = first.reduced(14);
    timeline.removeFromTop(18);
    timelineResolutionLabel.setBounds(takeRow(timeline, 22, 2));
    timelineResolution.setBounds(takeRow(timeline, 32, 14));
    timelineWindowLabel.setBounds(takeRow(timeline, 22, 2));
    timelineWindowSelector.setBounds(takeRow(timeline, 32));

    auto notation = second.reduced(14);
    notation.removeFromTop(18);
    octaveLabel.setBounds(takeRow(notation, 22, 2));
    octaveSelector.setBounds(takeRow(notation, 32, 14));
    nvdaStatusLabel.setBounds(takeRow(notation, 64, 6));
    testSpeechButton.setBounds(takeRow(notation, 36));

    auto tools = third.reduced(14);
    tools.removeFromTop(18);
    diagnosticsButton.setBounds(takeRow(tools, 40, 8));
    copyDiagnosticsButton.setBounds(takeRow(tools, 40, 8));
    showLogButton.setBounds(takeRow(tools, 40));
}

//==============================================================================
void CamiloSpectrumAnalyzerAudioProcessorEditor::showTab(Tab tab, bool announceIt)
{
    currentTab = tab;
    const auto index = static_cast<size_t>(tab);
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
             + ": compás "_u + juce::String(point.bar) + ", pulso " + juce::String(point.beat) + ".";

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

void CamiloSpectrumAnalyzerAudioProcessorEditor::speakOnly(const juce::String& message)
{
    juce::Component::SafePointer<CamiloSpectrumAnalyzerAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(150, [safeThis, message]
    {
        if (auto* editor = safeThis.getComponent())
            if (editor->speech != nullptr)
                editor->speech->say(message);
    });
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
        case Action::readTimelinePoint: readTimelinePoint(); return true;
        case Action::previousPoint:     moveTimelineSelection(-1); return true;
        case Action::nextPoint:         moveTimelineSelection(1); return true;
        case Action::firstPoint:        selectTimelinePoint(0); return true;
        case Action::lastPoint:         selectTimelinePoint(std::numeric_limits<int>::max()); return true;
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
        case Action::diagnostics:       readDiagnostics(); return true;
        case Action::help:              openHelp(); return true;
        case Action::repeatReading:     repeatLastReading(); return true;
        case Action::copyResult:        copyResult(); return true;
    }
    return false;
}

bool CamiloSpectrumAnalyzerAudioProcessorEditor::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    if (const auto* shortcut = shortcuts::find(key))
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

void CamiloSpectrumAnalyzerAudioProcessorEditor::selectTimelinePoint(int index)
{
    const auto count = audioProcessor.getTimelinePointCount();
    if (count > 0)
        selectedTimelineIndex = juce::jlimit(0, count - 1, index);
    readTimelinePoint();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::goToBar()
{
    const auto count = audioProcessor.getTimelinePointCount();
    const auto text = goToBarInput.getText().trim();
    if (count == 0)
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
    for (int i = 0; i < count; ++i)
    {
        Processor::TimelinePoint point;
        if (!audioProcessor.getTimelinePoint(i, point))
            continue;
        lastBar = point.bar;
        if (point.bar >= bar)
        {
            found = i;
            foundBar = point.bar;
            break;
        }
    }

    if (found < 0)
    {
        selectedTimelineIndex = count - 1;
        pendingTimelineNote = "El compás "_u + juce::String(bar) + " no está registrado; el último registrado es el "_u
                            + juce::String(lastBar) + ". Se muestra la última posición.\n\n"_u;
    }
    else
    {
        selectedTimelineIndex = found;
        if (foundBar != bar)
            pendingTimelineNote = "No hay lecturas en el compás "_u + juce::String(bar) + "; se muestra la primera posterior, del compás "_u
                                + juce::String(foundBar) + ".\n\n"_u;
    }
    readTimelinePoint();
}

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
    speakOnly(shortcuts::makeHelpText());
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

void CamiloSpectrumAnalyzerAudioProcessorEditor::announce(const juce::String& message)
{
    // When the last reading did not reach NVDA, say so inside the results box
    // too: NVDA reads that box natively when it receives focus.
    auto shown = message;
    if (speechResultKnown && lastSpeechResult != SpeechBackend::Result::ok)
        shown = "AVISO: "_u + SpeechBackend::describe(lastSpeechResult) + "\n\n" + message;

    displayResult(shown);
    lastSpoken = message;

    juce::Component::SafePointer<CamiloSpectrumAnalyzerAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(150, [safeThis, message]
    {
        if (auto* editor = safeThis.getComponent())
            if (editor->speech != nullptr)
                editor->speech->say(message);
    });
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

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFullReport()
{
    announce(liveReadingNotice() + makeAnalysisText());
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
        message = "El historial está vacío. Inicia una captura con Ctrl más Alt más Espacio mientras se reproduce audio."_u;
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
        message = "El historial está vacío. Inicia una captura con Ctrl más Alt más Espacio mientras se reproduce audio."_u;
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
            message << "Usa Ctrl más Alt más flecha izquierda o derecha para recorrer las posiciones."_u;
        }
    }
    refreshStatus();
    announce(pendingTimelineNote + message);
    pendingTimelineNote = {};
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::moveTimelineSelection(int offset)
{
    const auto count = audioProcessor.getTimelinePointCount();
    if (count <= 0)
    {
        readTimelinePoint();
        return;
    }
    if (selectedTimelineIndex < 0)
        selectedTimelineIndex = offset < 0 ? count - 2 : count - 1;
    else
        selectedTimelineIndex = selectedTimelineIndex + offset;
    selectedTimelineIndex = juce::jlimit(0, count - 1, selectedTimelineIndex);
    readTimelinePoint();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFundamentalNote()
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto fundamental = analysis::estimateFundamental(spectrum.view());
    juce::String message;

    if (!fundamental.valid)
    {
        message = "No se pudo estimar una nota fundamental. Reproduce una señal tonal estable y con suficiente nivel."_u;
    }
    else
    {
        const auto note = analysis::describeNote(fundamental.frequency, audioProcessor.getMiddleCOctave());

        message = juce::String("NOTA FUNDAMENTAL ESTIMADA\n\n")
                + "Nota: " + note.name + "\n"
                + "Frecuencia: " + juce::String(fundamental.frequency, 2) + " hercios\n"
                + "Desviación: "_u + (note.cents > 0 ? "+" : "") + juce::String(note.cents) + " cents\n";

        if (fundamental.fundamentalPresent)
            message << "Nivel estimado: " << juce::String(analysis::magnitudeToDb(fundamental.fundamentalMagnitude), 1) << " dBFS\n";
        else
            message << "La frecuencia fundamental no aparece en el espectro; se estimó a partir de sus armónicos.\n"_u;

        if (fundamental.alternativeFrequency > 0.0)
        {
            const auto alternative = analysis::describeNote(fundamental.alternativeFrequency, audioProcessor.getMiddleCOctave());
            message << "Octava dudosa: el espectro también encaja con "_u << alternative.name << " ("
                    << juce::String(fundamental.alternativeFrequency, 2) << " hercios).\n"_u;
        }

        message << "Armónicos detectados: "_u << fundamental.harmonicsFound
                << " de " << fundamental.harmonicsExpected << "\n\n"
                << "La detección se basa en la estructura armónica y puede fallar con acordes, percusión, ruido o varias fuentes simultáneas."_u;
    }
    announce(liveReadingNotice() + message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeaksList()
{
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto peaks = analysis::findTopPeaks(spectrum.view());
    juce::String message("DIEZ PICOS DEL ANÁLISIS EN VIVO\nOrdenados de mayor a menor nivel.\n\n"_u);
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
    announce(liveReadingNotice() + message);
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
