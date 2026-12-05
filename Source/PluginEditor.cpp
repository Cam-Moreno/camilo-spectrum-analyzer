#include "PluginEditor.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <functional>
#include <vector>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace
{
using analysis::SpectralPeak;
using Processor = CamiloSpectrumAnalyzerAudioProcessor;

#if JUCE_WINDOWS
void nvdaModuleAnchor() {}

class NvdaSpeaker
{
public:
    // The library handle is intentionally never released: this object is a
    // function-local static destroyed while the plugin DLL is being unloaded
    // (under the loader lock), where FreeLibrary must not be called. Windows
    // unloads the small NVDA client DLL when the host process exits.
    ~NvdaSpeaker() = default;

    bool speak(const juce::String& message)
    {
        if (!load())
            return false;

        if (testIfRunning() != 0)
            return false;

        return speakText(message.toWideCharPointer()) == 0;
    }

private:
    using TestIfRunningFunction = long (__cdecl*)();
    using SpeakTextFunction = long (__cdecl*)(const wchar_t*);

    bool load()
    {
        if (library != nullptr)
            return testIfRunning != nullptr && speakText != nullptr;

        HMODULE pluginModule = nullptr;
        const auto address = reinterpret_cast<LPCWSTR>(&nvdaModuleAnchor);
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                address, &pluginModule))
            return false;

        std::array<wchar_t, 32768> modulePath {};
        const auto length = GetModuleFileNameW(pluginModule, modulePath.data(),
                                               static_cast<DWORD>(modulePath.size()));
        if (length == 0 || length >= modulePath.size())
            return false;

        const juce::File pluginBinary(juce::String(modulePath.data()));
        const auto dllFile = pluginBinary.getSiblingFile("nvdaControllerClient.dll");
        library = LoadLibraryW(dllFile.getFullPathName().toWideCharPointer());

        if (library == nullptr)
            return false;

        testIfRunning = reinterpret_cast<TestIfRunningFunction>(
            GetProcAddress(library, "nvdaController_testIfRunning"));
        speakText = reinterpret_cast<SpeakTextFunction>(
            GetProcAddress(library, "nvdaController_speakText"));

        if (testIfRunning == nullptr || speakText == nullptr)
        {
            FreeLibrary(library);
            library = nullptr;
            return false;
        }

        return true;
    }

    HMODULE library = nullptr;
    TestIfRunningFunction testIfRunning = nullptr;
    SpeakTextFunction speakText = nullptr;
};

NvdaSpeaker& getNvdaSpeaker()
{
    static NvdaSpeaker speaker;
    return speaker;
}
#endif

double estimateHistoryDurationSeconds(std::uint64_t frames, double sampleRate)
{
    if (frames == 0 || sampleRate <= 0.0)
        return 0.0;

    const auto coveredSamples =
        static_cast<double>(Processor::fftSize)
        + static_cast<double>(frames - 1) * Processor::hopSize;
    return coveredSamples / sampleRate;
}

// source: 0 live spectrum, 1 history average, 2 history maximum.
std::vector<float> snapshotSpectrum(const Processor& processor, int source)
{
    std::vector<float> spectrum(static_cast<size_t>(Processor::spectrumBins));
    for (int bin = 0; bin < Processor::spectrumBins; ++bin)
    {
        spectrum[static_cast<size_t>(bin)] = source == 1 ? processor.getHistoryAverageMagnitude(bin)
                                           : source == 2 ? processor.getHistoryMaximumMagnitude(bin)
                                                         : processor.getMagnitude(bin);
    }
    return spectrum;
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

juce::String describeFrequencyLevel(const std::vector<float>& spectrum, double sampleRate,
                                    double requestedFrequency)
{
    if (sampleRate <= 0.0 || requestedFrequency <= 0.0 || requestedFrequency > sampleRate * 0.5)
        return "Frecuencia fuera del rango válido."_u;

    const auto magnitude = analysis::magnitudeAtFrequency(spectrum.data(), sampleRate, requestedFrequency);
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
CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& owner)
    : AudioProcessorEditor(&owner), audioProcessor(owner)
{
    setResizable(true, true);
    setResizeLimits(640, 780, 1400, 1400);
    setSize(760, 820);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(juce::FontOptions(22.0f, juce::Font::bold)));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Analizador de espectro con lectura directa mediante NVDA."_u);
    addAndMakeVisible(heading);

    for (auto* group : { &liveGroup, &tuningGroup, &historyGroup, &outputGroup })
    {
        group->setColour(juce::GroupComponent::outlineColourId, juce::Colour(0xff60758c));
        group->setColour(juce::GroupComponent::textColourId, juce::Colour(0xffd8e3ef));
        addAndMakeVisible(*group);
    }

    const auto configureButton = [this](juce::TextButton& button,
                                        const juce::String& title,
                                        const juce::String& description,
                                        std::function<void()> callback)
    {
        button.setTitle(title);
        button.setDescription(description);
        button.onClick = std::move(callback);
        addAndMakeVisible(button);
    };

    bandLabel.setTitle("Selector de banda de frecuencia");
    bandLabel.setDescription("Selecciona una de las seis bandas del espectro para consultar su pico dominante.");
    addAndMakeVisible(bandLabel);
    const char* bandChoices[] = { "Subgraves, 20 a 60 Hz", "Graves, 60 a 250 Hz",
        "Medios graves, 250 a 500 Hz", "Medios, 500 Hz a 2 kHz",
        "Medios agudos, 2 a 6 kHz", "Agudos, 6 kHz hasta Nyquist" };
    for (int i = 0; i < 6; ++i)
        bandSelector.addItem(bandChoices[i], i + 1);
    bandSelector.setSelectedId(1, juce::dontSendNotification);
    bandSelector.setTitle("Banda de frecuencia");
    bandSelector.setDescription("Elige subgraves, graves, medios graves, medios, medios agudos o agudos.");
    addAndMakeVisible(bandSelector);
    configureButton(readBandButton, "Consultar banda seleccionada",
        "Lee con NVDA el pico dominante de la banda elegida en el selector.",
        [this] { readSelectedBand(); });
    configureButton(fullButton, "Leer informe completo",
        "Lee con NVDA los seis picos dominantes, uno por cada banda de frecuencia. Atajo: Control más Alt más R."_u,
        [this] { readFullReport(); });
    configureButton(peaksButton, "Leer lista de diez picos"_u,
        "Lee con NVDA los diez picos más destacados. Atajo: Control más Alt más P."_u,
        [this] { readTopPeaksList(); });

    frequencyLabel.setTitle("Campo de frecuencia");
    frequencyLabel.setDescription("Etiqueta del campo donde se introduce la frecuencia que se desea consultar, en hercios.");
    addAndMakeVisible(frequencyLabel);
    frequencyInput.setText(frequencyToText(audioProcessor.getCustomFrequency()), juce::dontSendNotification);
    frequencyInput.setInputRestrictions(12, "0123456789.,");
    frequencyInput.setTitle("Frecuencia en hercios");
    frequencyInput.setDescription("Escribe una frecuencia en hercios, por ejemplo 1000, y pulsa Enter o el botón Consultar frecuencia."_u);
    frequencyInput.onReturnKey = [this] { readCustomFrequency(); };
    addAndMakeVisible(frequencyInput);
    configureButton(frequencyButton, "Consultar frecuencia",
        "Consulta con NVDA el nivel estimado en la frecuencia escrita. Pulsa Enter en el campo para consultar. Atajo para ir al campo: Control más Alt más F."_u,
        [this] { readCustomFrequency(); });
    configureButton(fundamentalButton, "Detectar nota fundamental",
        "Estima la nota fundamental a partir de la serie de armónicos. Atajo: Control más Alt más N."_u,
        [this] { readFundamentalNote(); });

    octaveLabel.setTitle("Numeración de octavas"_u);
    octaveLabel.setDescription("Elige cómo se numera la octava del Do central al nombrar las notas."_u);
    addAndMakeVisible(octaveLabel);
    octaveSelector.addItem("Do central = Do 4 (estándar MIDI)"_u, 4);
    octaveSelector.addItem("Do central = Do 3 (Yamaha)"_u, 3);
    octaveSelector.setSelectedId(audioProcessor.getMiddleCOctave(), juce::dontSendNotification);
    octaveSelector.setTitle("Numeración de octavas"_u);
    octaveSelector.setDescription("Elige si el Do central se llama Do 4, como en MIDI, o Do 3, como en los teclados Yamaha."_u);
    octaveSelector.onChange = [this]
    {
        audioProcessor.setMiddleCOctave(octaveSelector.getSelectedId());
    };
    addAndMakeVisible(octaveSelector);

    configureButton(startHistoryButton, "Iniciar captura nueva",
        "Borra el historial anterior e inicia una captura de espectro. Atajo: Control más Alt más Espacio, que también detiene la captura."_u,
        [this] { startHistoryCapture(); });
    configureButton(stopHistoryButton, "Detener captura",
        "Detiene la captura y conserva los datos acumulados.",
        [this] { stopHistoryCapture(); });
    configureButton(historyReportButton, "Informe del historial",
        "Lee promedios y picos máximos acumulados por bandas. Atajo: Control más Alt más H."_u,
        [this] { readHistoryReport(); });
    configureButton(historyPeaksButton, "Picos del historial",
        "Lee los diez picos más fuertes registrados durante la captura. Atajo: Control más Alt más Mayúscula más P."_u,
        [this] { readHistoryPeaks(); });
    configureButton(clearHistoryButton, "Borrar historial",
        "Borra los datos acumulados y detiene la captura. Atajo: Control más Alt más B."_u,
        [this] { clearHistory(); });

    timelineResolutionLabel.setTitle("Resolución de la cronología"_u);
    timelineResolutionLabel.setDescription("Elige cada cuántos puntos porcentuales del pulso se agrupan las lecturas: diez, cinco o uno por ciento."_u);
    addAndMakeVisible(timelineResolutionLabel);
    timelineResolution.addItem("Cada 10 por ciento", 10);
    timelineResolution.addItem("Cada 5 por ciento", 5);
    timelineResolution.addItem("Cada 1 por ciento", 1);
    timelineResolution.setSelectedId(audioProcessor.getTimelineResolutionPercent(), juce::dontSendNotification);
    timelineResolution.setTitle("Resolución de la cronología musical"_u);
    timelineResolution.setDescription("Selecciona la separación entre posiciones de la cronología musical. Cada lectura del espectro abarca unos 743 milisegundos a 44,1 kilohercios, así que una resolución fina deja muchas posiciones sin lectura."_u);
    timelineResolution.onChange = [this]
    {
        audioProcessor.setTimelineResolutionPercent(timelineResolution.getSelectedId());
    };
    addAndMakeVisible(timelineResolution);
    timelineReadButton.setTitle("Leer posición seleccionada"_u);
    timelineReadButton.setDescription("Lee el compás, pulso, porcentaje dentro del pulso y los picos de las seis bandas de frecuencia del punto seleccionado. Usa Control más Alt más flecha izquierda o derecha para cambiar de punto."_u);
    timelineReadButton.onClick = [this] { readTimelinePoint(); };
    addAndMakeVisible(timelineReadButton);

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
    result.setTitle("Cuadro de lectura de resultados");
    result.setDescription("Cuadro multilínea de resultados. La escritura está bloqueada; usa las flechas para recorrer líneas y las combinaciones de navegación de texto de NVDA para revisar palabras y caracteres. Puedes seleccionar y copiar el contenido."_u);
    result.setText("Atajos, con la ventana del plugin enfocada y el Alt izquierdo: Ctrl+Alt+R resumen en vivo; Ctrl+Alt+P picos actuales; Ctrl+Alt+N nota fundamental; Ctrl+Alt+F frecuencia exacta; Ctrl+Alt+Espacio iniciar o detener captura; Ctrl+Alt+H informe del historial; Ctrl+Alt+Mayús+P picos históricos; Ctrl+Alt+T leer posición musical; Ctrl+Alt+flechas izquierda y derecha recorrer posiciones; Ctrl+Alt+B borrar historial."_u,
                   juce::dontSendNotification);
    result.setFont(juce::Font(juce::FontOptions(15.0f)));
    addAndMakeVisible(result);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(juce::Colour(0xff20242a));
    g.setColour(juce::Colour(0xff8ca8c7));
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(8.0f), 8.0f, 1.0f);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(18);
    heading.setBounds(area.removeFromTop(42));
    area.removeFromTop(8);

    const int gap = 10;
    const int columnWidth = (area.getWidth() - gap) / 2;
    auto top = area.removeFromTop(260);
    auto left = top.removeFromLeft(columnWidth);
    top.removeFromLeft(gap);
    auto right = top;

    liveGroup.setBounds(left);
    tuningGroup.setBounds(right);
    area.removeFromTop(8);
    historyGroup.setBounds(area.removeFromTop(290));
    area.removeFromTop(8);
    outputGroup.setBounds(area);

    auto live = liveGroup.getBounds().reduced(12);
    live.removeFromTop(20);
    bandLabel.setBounds(live.removeFromTop(24));
    bandSelector.setBounds(live.removeFromTop(34)); live.removeFromTop(5);
    readBandButton.setBounds(live.removeFromTop(34)); live.removeFromTop(5);
    fullButton.setBounds(live.removeFromTop(34)); live.removeFromTop(5);
    peaksButton.setBounds(live.removeFromTop(34));

    auto tuning = tuningGroup.getBounds().reduced(12);
    tuning.removeFromTop(20);
    frequencyLabel.setBounds(tuning.removeFromTop(24));
    frequencyInput.setBounds(tuning.removeFromTop(34)); tuning.removeFromTop(8);
    frequencyButton.setBounds(tuning.removeFromTop(36)); tuning.removeFromTop(8);
    fundamentalButton.setBounds(tuning.removeFromTop(36)); tuning.removeFromTop(8);
    octaveLabel.setBounds(tuning.removeFromTop(24));
    octaveSelector.setBounds(tuning.removeFromTop(30));

    auto history = historyGroup.getBounds().reduced(12);
    history.removeFromTop(20);
    timelineResolutionLabel.setBounds(history.removeFromTop(22));
    timelineResolution.setBounds(history.removeFromTop(30));
    history.removeFromTop(4);
    startHistoryButton.setBounds(history.removeFromTop(28)); history.removeFromTop(3);
    stopHistoryButton.setBounds(history.removeFromTop(28)); history.removeFromTop(3);
    historyReportButton.setBounds(history.removeFromTop(28)); history.removeFromTop(3);
    historyPeaksButton.setBounds(history.removeFromTop(28)); history.removeFromTop(3);
    clearHistoryButton.setBounds(history.removeFromTop(28)); history.removeFromTop(3);
    timelineReadButton.setBounds(history.removeFromTop(28));

    auto output = outputGroup.getBounds().reduced(12);
    output.removeFromTop(20);
    result.setBounds(output);
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    juce::String text;
    text << "ANÁLISIS DE FRECUENCIAS\n"_u
         << "Frecuencia de muestreo: " << juce::String(sampleRate, 0) << " hercios.\n"
         << "FFT: " << juce::String(Processor::fftSize) << " muestras; resolución nominal: "_u
         << juce::String(sampleRate / Processor::fftSize, 3)
         << " hercios por bin; solapamiento: 75 por ciento.\n\n";

    for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
    {
        const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate,
                                                 Processor::frequencyBandEdges[band],
                                                 bandHighEdge(band, sampleRate));
        text << makeBandReport(frequencyBandNames[band], peak) << "\n";
    }

    text << "\nLos canales izquierdo y derecho se analizan por separado y se combinan por potencia. "_u
         << "Una señal presente en un solo canal se lee unos 3 decibelios más baja. "_u
         << "Los picos dominantes no equivalen necesariamente a la frecuencia fundamental. "_u
         << "La precisión depende del contenido, ruido, transitorios y frecuencia de muestreo."_u;
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::displayResult(const juce::String& text)
{
    result.setText(text, juce::dontSendNotification);
    result.setCaretPosition(0);
    if (result.isShowing())
        result.grabKeyboardFocus();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::speak(const juce::String& message)
{
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA esté abierto y que nvdaControllerClient.dll esté junto al plugin."_u);
#else
    juce::ignoreUnused(message);
    juce::Logger::writeToLog("La lectura directa de NVDA solo está disponible en Windows."_u);
#endif
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::announce(const juce::String& message)
{
    displayResult(message);

    juce::Component::SafePointer<CamiloSpectrumAnalyzerAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(150, [safeThis, message]
    {
        if (auto* editor = safeThis.getComponent())
            editor->speak(message);
    });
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
    const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate,
                                             Processor::frequencyBandEdges[band],
                                             bandHighEdge(band, sampleRate));
    announce(makeBandReport(frequencyBandNames[band], peak));
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFullReport()
{
    announce(makeAnalysisText());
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
        message = describeFrequencyLevel(snapshotSpectrum(audioProcessor, 0), sampleRate, requestedFrequency);
    }

    announce(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::startHistoryCapture()
{
    selectedTimelineIndex = -1;
    audioProcessor.startHistoryCapture();
    announce("Captura iniciada. El historial anterior se ha borrado. El analizador acumulará espectros mientras reciba audio."_u);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::stopHistoryCapture()
{
    audioProcessor.stopHistoryCapture();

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
        const auto seconds = estimateHistoryDurationSeconds(frames, sampleRate);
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
            const auto average = analysis::findBandPeak(averageSpectrum.data(), sampleRate, low, high);
            const auto maximum = analysis::findBandPeak(maximumSpectrum.data(), sampleRate, low, high);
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
        const auto peaks = analysis::findTopPeaks(spectrum.data(), audioProcessor.getSampleRateForDisplay());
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
                    << juce::String(1000.0 * Processor::fftSize / audioProcessor.getSampleRateForDisplay(), 0)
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
    announce(message);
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
    const auto fundamental = analysis::estimateFundamental(spectrum.data(), sampleRate);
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

        message << "Armónicos detectados: "_u << fundamental.harmonicsFound
                << " de " << fundamental.harmonicsExpected << "\n\n"
                << "La detección se basa en la estructura armónica y puede fallar con acordes, percusión, ruido o varias fuentes simultáneas."_u;
    }
    announce(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeaksList()
{
    const auto spectrum = snapshotSpectrum(audioProcessor, 0);
    const auto peaks = analysis::findTopPeaks(spectrum.data(), audioProcessor.getSampleRateForDisplay());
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
    announce(message);
}

bool CamiloSpectrumAnalyzerAudioProcessorEditor::keyPressed(const juce::KeyPress& key,
                                                              juce::Component*)
{
    const auto modifiers = key.getModifiers();
    if (!modifiers.isCtrlDown() || !modifiers.isAltDown())
        return false;

    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::spaceKey)
    {
        if (audioProcessor.isHistoryRecording()) stopHistoryCapture();
        else startHistoryCapture();
        return true;
    }
    if (code == 'R' || code == 'r') { readFullReport(); return true; }
    if (code == 'P' || code == 'p')
    {
        if (modifiers.isShiftDown()) readHistoryPeaks();
        else readTopPeaksList();
        return true;
    }
    if (code == 'N' || code == 'n') { readFundamentalNote(); return true; }
    if (code == 'F' || code == 'f')
    {
        if (frequencyInput.isShowing())
            frequencyInput.grabKeyboardFocus();
        frequencyInput.selectAll();
        return true;
    }
    if (code == 'H' || code == 'h') { readHistoryReport(); return true; }
    if (code == 'B' || code == 'b') { clearHistory(); return true; }
    if (code == juce::KeyPress::leftKey) { moveTimelineSelection(-1); return true; }
    if (code == juce::KeyPress::rightKey) { moveTimelineSelection(1); return true; }
    if (code == 'T' || code == 't') { readTimelinePoint(); return true; }
    return false;
}
