#include "PluginEditor.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <functional>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

namespace
{
struct SpectralPeak
{
    double frequency = 0.0;
    float magnitude = 0.0f;
    bool valid = false;
};

#if JUCE_WINDOWS
void nvdaModuleAnchor() {}

class NvdaSpeaker
{
public:
    ~NvdaSpeaker()
    {
        if (library != nullptr)
            FreeLibrary(library);
    }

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
        static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize)
        + static_cast<double>(frames - 1)
          * CamiloSpectrumAnalyzerAudioProcessor::hopSize;
    return coveredSamples / sampleRate;
}

float getMagnitudeForSource(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                            int bin, int source)
{
    if (source == 1)
        return processor.getHistoryAverageMagnitude(bin);
    if (source == 2)
        return processor.getHistoryMaximumMagnitude(bin);
    return processor.getMagnitude(bin);
}

SpectralPeak findPeakInBand(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                            double sampleRate,
                            double lowHz,
                            double highHz,
                            int source = 0)
{
    constexpr int lastAvailableBin = CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1;
    const auto nyquist = sampleRate * 0.5;
    const auto effectiveHigh = juce::jmin(highHz, nyquist);
    if (effectiveHigh <= lowHz || sampleRate <= 0.0)
        return {};

    const auto binWidth = sampleRate / static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    const auto firstBin = juce::jlimit(1, lastAvailableBin,
        static_cast<int>(std::ceil(lowHz / binWidth)));
    const auto lastBin = juce::jlimit(1, lastAvailableBin,
        static_cast<int>(std::floor(effectiveHigh / binWidth)));

    if (firstBin > lastBin)
        return {};

    int strongestBin = firstBin;
    float strongestMagnitude = 0.0f;

    for (int bin = firstBin; bin <= lastBin; ++bin)
    {
        const auto magnitude = getMagnitudeForSource(processor, bin, source);
        if (magnitude > strongestMagnitude)
        {
            strongestMagnitude = magnitude;
            strongestBin = bin;
        }
    }

    if (strongestMagnitude <= 1.0e-9f)
        return {};

    // Three-point parabolic interpolation in the log-magnitude domain.
    // This estimates the centre of a stable spectral peak between FFT bins.
    double offset = 0.0;
    if (strongestBin > 1 && strongestBin < lastAvailableBin)
    {
        const auto left = std::log(juce::jmax(getMagnitudeForSource(processor, strongestBin - 1, source), 1.0e-20f));
        const auto centre = std::log(juce::jmax(strongestMagnitude, 1.0e-20f));
        const auto right = std::log(juce::jmax(getMagnitudeForSource(processor, strongestBin + 1, source), 1.0e-20f));
        const auto denominator = left - (2.0 * centre) + right;

        if (std::abs(denominator) > 1.0e-12)
            offset = juce::jlimit(-0.5, 0.5, 0.5 * (left - right) / denominator);
    }

    const auto frequency = (static_cast<double>(strongestBin) + offset) * binWidth;
    return { frequency, strongestMagnitude, true };
}

juce::String describePeak(const SpectralPeak& peak)
{
    if (!peak.valid)
        return "No se detecta un pico por encima del umbral de análisis.";

    // Hann coherent-gain correction: 4/N converts the unnormalised FFT
    // magnitude to an approximate peak amplitude for a bin-centred sine.
    constexpr auto fftSize = CamiloSpectrumAnalyzerAudioProcessor::fftSize;
    const auto amplitude = (4.0f * peak.magnitude) / static_cast<float>(fftSize);
    const auto levelDb = juce::Decibels::gainToDecibels(amplitude, -120.0f);

    return juce::String(peak.frequency, 2) + " hercios. Nivel estimado: "
         + juce::String(levelDb, 1) + " dBFS.";
}

std::array<SpectralPeak, 10> findTopPeaks(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                                                   double sampleRate,
                                                   int source = 0)
{
    std::array<SpectralPeak, 10> result {};
    if (sampleRate <= 0.0)
        return result;

    constexpr int lastBin = CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1;
    const auto binWidth = sampleRate / static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    std::array<SpectralPeak, CamiloSpectrumAnalyzerAudioProcessor::spectrumBins> candidates {};
    int candidateCount = 0;

    for (int bin = 2; bin < lastBin; ++bin)
    {
        const auto left = getMagnitudeForSource(processor, bin - 1, source);
        const auto centre = getMagnitudeForSource(processor, bin, source);
        const auto right = getMagnitudeForSource(processor, bin + 1, source);
        if (centre < 1.0e-9f || centre < left || centre <= right)
            continue;

        double offset = 0.0;
        const auto logLeft = std::log(juce::jmax(left, 1.0e-20f));
        const auto logCentre = std::log(juce::jmax(centre, 1.0e-20f));
        const auto logRight = std::log(juce::jmax(right, 1.0e-20f));
        const auto denominator = logLeft - (2.0 * logCentre) + logRight;
        if (std::abs(denominator) > 1.0e-12)
            offset = juce::jlimit(-0.5, 0.5, 0.5 * (logLeft - logRight) / denominator);

        candidates[static_cast<size_t>(candidateCount++)] = {
            (static_cast<double>(bin) + offset) * binWidth, centre, true
        };
    }

    std::sort(candidates.begin(), candidates.begin() + candidateCount,
              [](const SpectralPeak& a, const SpectralPeak& b)
              {
                  return a.magnitude > b.magnitude;
              });

    constexpr double minimumSeparationInBins = 4.0;
    int accepted = 0;
    for (int i = 0; i < candidateCount && accepted < static_cast<int>(result.size()); ++i)
    {
        const auto& candidate = candidates[static_cast<size_t>(i)];
        bool tooClose = false;
        for (int j = 0; j < accepted; ++j)
        {
            if (std::abs(candidate.frequency - result[static_cast<size_t>(j)].frequency)
                < minimumSeparationInBins * binWidth)
            {
                tooClose = true;
                break;
            }
        }
        if (!tooClose)
            result[static_cast<size_t>(accepted++)] = candidate;
    }
    return result;
}

constexpr std::array<const char*, 6> frequencyBandNames
{
    "Subgraves", "Graves", "Medios graves", "Medios", "Medios agudos", "Agudos"
};

juce::String makeBandReport(const juce::String& bandName,
                            const SpectralPeak& peak)
{
    return bandName + ": " + describePeak(peak);
}

juce::String describeFrequencyLevel(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                                    double sampleRate,
                                    double requestedFrequency)
{
    if (sampleRate <= 0.0 || requestedFrequency <= 0.0 || requestedFrequency > sampleRate * 0.5)
        return "Frecuencia fuera del rango válido.";

    constexpr int lastBin = CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1;
    const auto binWidth = sampleRate / static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    const auto position = requestedFrequency / binWidth;
    const auto lowerBin = juce::jlimit(0, lastBin, static_cast<int>(std::floor(position)));
    const auto upperBin = juce::jmin(lowerBin + 1, lastBin);
    const auto fraction = juce::jlimit(0.0, 1.0, position - static_cast<double>(lowerBin));
    const auto lowerMagnitude = processor.getMagnitude(lowerBin);
    const auto upperMagnitude = processor.getMagnitude(upperBin);
    const auto magnitude = static_cast<float>(lowerMagnitude + (upperMagnitude - lowerMagnitude) * fraction);

    if (magnitude <= 1.0e-9f)
        return juce::String(requestedFrequency, 2) + " hercios. No se detecta señal significativa en esa frecuencia.";

    constexpr auto fftSize = CamiloSpectrumAnalyzerAudioProcessor::fftSize;
    const auto amplitude = (4.0f * magnitude) / static_cast<float>(fftSize);
    const auto levelDb = juce::Decibels::gainToDecibels(amplitude, -120.0f);
    return juce::String(requestedFrequency, 2) + " hercios. Nivel estimado en esa frecuencia: "
         + juce::String(levelDb, 1) + " dBFS. Valor interpolado entre bins de la FFT.";
}

juce::String noteNameFromFrequency(double frequency)
{
    if (frequency <= 0.0)
        return "desconocida";
    const auto midiNote = static_cast<int>(std::round(69.0 + 12.0 * std::log2(frequency / 440.0)));
    static const char* names[] = { "Do", "Do sostenido", "Re", "Re sostenido", "Mi", "Fa",
                                   "Fa sostenido", "Sol", "Sol sostenido", "La", "La sostenido", "Si" };
    const auto pitchClass = ((midiNote % 12) + 12) % 12;
    const auto octave = midiNote / 12 - 1;
    return juce::String(names[pitchClass]) + " " + juce::String(octave);
}

SpectralPeak estimateFundamental(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                                 double sampleRate, double& confidence)
{
    confidence = 0.0;
    if (sampleRate <= 0.0)
        return {};

    constexpr double minFundamental = 40.0;
    constexpr double maxFundamental = 1500.0;
    constexpr int maxHarmonics = 10;
    constexpr int lastBin = CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1;
    const auto binWidth = sampleRate / static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    const auto nyquist = sampleRate * 0.5;
    const auto maxMagnitude = [&]()
    {
        float value = 0.0f;
        for (int bin = 1; bin <= lastBin; ++bin)
            value = juce::jmax(value, processor.getMagnitude(bin));
        return value;
    }();

    if (maxMagnitude <= 1.0e-9f)
        return {};

    const auto magnitudeAt = [&](double frequency)
    {
        const auto position = frequency / binWidth;
        const auto lower = juce::jlimit(0, lastBin, static_cast<int>(std::floor(position)));
        const auto upper = juce::jmin(lower + 1, lastBin);
        const auto fraction = juce::jlimit(0.0, 1.0, position - static_cast<double>(lower));
        return static_cast<double>(processor.getMagnitude(lower)
             + (processor.getMagnitude(upper) - processor.getMagnitude(lower)) * fraction);
    };

    double bestScore = 0.0;
    double bestFrequency = 0.0;
    double bestFundamentalMagnitude = 0.0;
    const auto upperFrequency = juce::jmin(maxFundamental, nyquist / 2.0);
    for (double candidate = minFundamental; candidate <= upperFrequency; candidate += 0.5)
    {
        const auto harmonics = juce::jmin(maxHarmonics,
            static_cast<int>(std::floor(nyquist / candidate)));
        if (harmonics < 2)
            continue;

        double weightedScore = 0.0;
        double weightTotal = 0.0;
        for (int harmonic = 1; harmonic <= harmonics; ++harmonic)
        {
            const auto weight = harmonic == 1 ? 2.0 : 1.0 / std::sqrt(static_cast<double>(harmonic));
            const auto magnitude = magnitudeAt(candidate * harmonic) / maxMagnitude;
            weightedScore += weight * std::sqrt(juce::jmax(0.0, magnitude));
            weightTotal += weight;
        }

        const auto score = weightedScore / weightTotal;
        if (score > bestScore)
        {
            bestScore = score;
            bestFrequency = candidate;
            bestFundamentalMagnitude = magnitudeAt(candidate);
        }
    }

    if (bestFrequency <= 0.0 || bestScore < 0.015)
        return {};

    confidence = bestScore;
    return { bestFrequency, static_cast<float>(bestFundamentalMagnitude), true };
}

}

CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    setSize(760, 930);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(22.0f, juce::Font::bold));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Analizador de espectro con lectura directa mediante NVDA.");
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
    configureButton(fullButton, "Leer informe completo", "Lee con NVDA los seis picos dominantes, uno por cada banda de frecuencia.",
                    [this] { readFullReport(); });
    configureButton(peaksButton, "Leer lista de diez picos", juce::String("Lee con NVDA los diez picos m") + juce::String::charToString(0x00E1) + "s destacados. Tecla F5; las teclas 1 a 9 y 0 leen cada posici" + juce::String::charToString(0x00F3) + "n.",
                    [this] { readTopPeaksList(); });

    frequencyLabel.setTitle("Campo de frecuencia");
    frequencyLabel.setDescription("Etiqueta del campo donde se introduce la frecuencia que se desea consultar, en hercios.");
    addAndMakeVisible(frequencyLabel);
    frequencyInput.setText("1000", juce::dontSendNotification);
    frequencyInput.setInputRestrictions(12, "0123456789.,");
    frequencyInput.setTitle("Frecuencia en hercios");
    frequencyInput.setDescription("Escribe una frecuencia en hercios, por ejemplo 1000, y pulsa Enter o el botón Consultar frecuencia.");
    frequencyInput.onReturnKey = [this] { readCustomFrequency(); };
    addAndMakeVisible(frequencyInput);
    configureButton(frequencyButton, "Consultar frecuencia", "Consulta con NVDA el nivel estimado en la frecuencia escrita. Pulsa Enter en el campo para consultar.",
                    [this] { readCustomFrequency(); });
    configureButton(fundamentalButton, "Detectar nota fundamental", juce::String("Estima la nota fundamental a partir de la serie de arm") + juce::String::charToString(0x00F3) + "nicos. Tecla F7.",
                    [this] { readFundamentalNote(); });
    configureButton(startHistoryButton, "Iniciar captura nueva", "Borra el historial anterior e inicia una captura de espectro.",
                    [this] { startHistoryCapture(); });
    configureButton(stopHistoryButton, "Detener captura", "Detiene la captura y conserva los datos acumulados.",
                    [this] { stopHistoryCapture(); });
    configureButton(historyReportButton, "Informe del historial", "Lee promedios y picos máximos acumulados por bandas.",
                    [this] { readHistoryReport(); });
    configureButton(historyPeaksButton, "Picos del historial", "Lee los diez picos más fuertes registrados durante la captura.",
                    [this] { readHistoryPeaks(); });
    configureButton(clearHistoryButton, "Borrar historial", "Borra los datos acumulados y detiene la captura.",
                    [this] { clearHistory(); });

    timelineResolutionLabel.setTitle("Resolución de la cronología");
    timelineResolutionLabel.setDescription("Elige cada cuántos puntos porcentuales del pulso se registra una posición: diez, cinco o uno por ciento.");
    addAndMakeVisible(timelineResolutionLabel);
    timelineResolution.addItem("Cada 10 por ciento", 10);
    timelineResolution.addItem("Cada 5 por ciento", 5);
    timelineResolution.addItem("Cada 1 por ciento", 1);
    timelineResolution.setSelectedId(10, juce::dontSendNotification);
    timelineResolution.setTitle("Resolución de la cronología musical");
    timelineResolution.setDescription("Selecciona la separación entre posiciones de la cronología musical. Una resolución más fina puede dejar posiciones sin muestra porque depende de la actualización temporal de la FFT.");
    timelineResolution.onChange = [this]
    {
        audioProcessor.setTimelineResolutionPercent(timelineResolution.getSelectedId());
    };
    addAndMakeVisible(timelineResolution);
    timelineReadButton.setTitle("Leer posición seleccionada");
    timelineReadButton.setDescription("Lee el compás, pulso, porcentaje dentro del pulso y los picos de las seis bandas de frecuencia del punto seleccionado. Usa Ctrl más Alt más flecha izquierda o derecha para cambiar de punto.");
    timelineReadButton.onClick = [this] { readTimelinePoint(); };
    addAndMakeVisible(timelineReadButton);

    result.setMultiLine(true);
    // Keep the native text-navigation caret active for screen readers.\n    // User text insertion is blocked by rejectResultEditing instead of\n    // JUCE's read-only mode, whose Windows accessibility bridge can expose\n    // multiline content as a non-navigable text range in some screen readers.\n    result.setReadOnly(false);\n    result.setInputFilter(&rejectResultEditing, false);
    result.setScrollbarsShown(true);
    result.setCaretVisible(true);
    result.setWantsKeyboardFocus(true);
    result.setTitle("Cuadro de lectura de resultados");
    result.setDescription("Cuadro multilínea de resultados. La escritura está bloqueada; usa las flechas para recorrer líneas y las combinaciones de navegación de texto de NVDA para revisar palabras y caracteres. Puedes seleccionar y copiar el contenido.");
    result.setText("Atajos: Ctrl+Alt+R resumen en vivo; Ctrl+Alt+P picos actuales; Ctrl+Alt+N nota fundamental; Ctrl+Alt+F frecuencia exacta; Ctrl+Alt+Espacio iniciar o detener captura; Ctrl+Alt+H informe del historial; Ctrl+Alt+Mayus+P picos históricos; Ctrl+Alt+T leer posición musical; Ctrl+Alt+flechas izquierda y derecha recorrer posiciones; Ctrl+Alt+Suprimir borrar historial.",
                   juce::dontSendNotification);
    result.setFont(juce::Font(15.0f));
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
    auto top = area.removeFromTop(300);
    auto left = top.removeFromLeft(columnWidth);
    top.removeFromLeft(gap);
    auto right = top;

    liveGroup.setBounds(left);
    tuningGroup.setBounds(right);
    historyGroup.setBounds(area.removeFromTop(300));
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
    fundamentalButton.setBounds(tuning.removeFromTop(36));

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
    juce::String text;
    text << "ANALISIS DE FRECUENCIAS\n"
         << "Frecuencia de muestreo: " << juce::String(sampleRate, 0) << " hercios.\n"
         << "FFT: 32768 muestras; resolucion nominal: "
         << juce::String(sampleRate / CamiloSpectrumAnalyzerAudioProcessor::fftSize, 3)
         << " hercios por bin; solapamiento: 75 por ciento.\n\n";

    for (size_t band = 0; band < CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount; ++band)
    {
        const auto low = CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band];
        const auto high = band + 1 == CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount
            ? sampleRate * 0.5
            : CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band + 1];
        const auto peak = findPeakInBand(audioProcessor, sampleRate, low, high);
        text << makeBandReport(frequencyBandNames[band], peak) << "\n";
    }

    text << "\nLos canales izquierdo y derecho se analizan por separado y se combinan por potencia. "
         << "Los picos dominantes no equivalen necesariamente a la frecuencia fundamental. "
         << "La precision depende del contenido, ruido, transitorios y frecuencia de muestreo.";
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::displayResult(const juce::String& text)
{
    result.setText(text, juce::dontSendNotification);
    result.setCaretPosition(0);
    result.grabKeyboardFocus();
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
    const auto low = CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band];
    const auto high = band + 1 == CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount
        ? sampleRate * 0.5
        : CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band + 1];
    const auto peak = findPeakInBand(audioProcessor, sampleRate, low, high);
    const auto message = makeBandReport(frequencyBandNames[band], peak);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFullReport()
{
    const auto report = makeAnalysisText();
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(report))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(report);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeak(int index)
{
    const auto peaks = findTopPeaks(audioProcessor, audioProcessor.getSampleRateForDisplay());
    const auto& peak = peaks[static_cast<size_t>(index)];
    const auto message = peak.valid
        ? "Pico número " + juce::String(index + 1) + ". " + describePeak(peak)
        : "La posición " + juce::String(index + 1) + " no está disponible. No se detectaron suficientes picos diferenciados.";
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readCustomFrequency()
{
    auto frequencyText = frequencyInput.getText().trim().replace(",", ".");
    const auto requestedFrequency = frequencyText.getDoubleValue();
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    juce::String message;

    if (frequencyText.isEmpty() || requestedFrequency <= 0.0
        || sampleRate <= 0.0 || requestedFrequency > sampleRate * 0.5)
    {
        message = "Frecuencia no válida. Introduce un valor mayor que cero y no superior a "
                + juce::String(sampleRate * 0.5, 0) + " hercios, que es el límite de Nyquist actual.";
    }
    else
    {
        message = describeFrequencyLevel(audioProcessor, sampleRate, requestedFrequency);
    }

#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(message);
}


void CamiloSpectrumAnalyzerAudioProcessorEditor::startHistoryCapture()
{
    audioProcessor.startHistoryCapture();
    const juce::String message("Captura iniciada. El historial anterior se ha borrado. El analizador acumulara espectros mientras reciba audio.");
    displayResult(message);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA al iniciar la captura.");
#endif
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
        message = "El historial está vacío. Inicia una captura con Ctrl más Alt más Espacio mientras se reproduce audio.";
    }
    else
    {
        const auto seconds = estimateHistoryDurationSeconds(frames, sampleRate);
        message << "INFORME DEL HISTORIAL\n\n"
                << "Estado de captura: " << (audioProcessor.isHistoryRecording() ? "activa" : "detenida") << "\n"
                << "Ventanas acumuladas: " << juce::String(static_cast<juce::int64>(frames)) << "\n"
                << "Posiciones musicales registradas: "
                << juce::String(audioProcessor.getTimelinePointCount()) << "\n"
                << "Duración aproximada: " << juce::String(seconds, 1) << " segundos\n";
        for (size_t band = 0; band < CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount; ++band)
        {
            const auto low = CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band];
            const auto high = band + 1 == CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount
                ? sampleRate * 0.5
                : CamiloSpectrumAnalyzerAudioProcessor::frequencyBandEdges[band + 1];
            const auto average = findPeakInBand(audioProcessor, sampleRate, low, high, 1);
            const auto maximum = findPeakInBand(audioProcessor, sampleRate, low, high, 2);
            message << "\n" << frequencyBandNames[band] << "\n"
                    << "Pico del promedio espectral: " << describePeak(average) << "\n"
                    << "Pico máximo registrado: " << describePeak(maximum) << "\n";
        }
        message << "El promedio representa la media de las magnitudes espectrales capturadas; los maximos conservan el mayor nivel observado en cada frecuencia.";
    }
    displayResult(message);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA al leer el historial.");
#endif
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readHistoryPeaks()
{
    const auto frames = audioProcessor.getHistoryFrameCount();
    juce::String message;
    if (frames == 0)
    {
        message = "El historial esta vacio. Inicia una captura con Ctrl más Alt más Espacio mientras se reproduce audio.";
    }
    else
    {
        const auto peaks = findTopPeaks(audioProcessor, audioProcessor.getSampleRateForDisplay(), 2);
        message = "DIEZ PICOS MÁS FUERTES DEL HISTORIAL\nOrdenados por nivel máximo registrado.\n\n";
        int available = 0;
        for (int i = 0; i < static_cast<int>(peaks.size()); ++i)
        {
            if (!peaks[static_cast<size_t>(i)].valid)
                continue;
            ++available;
            message << "Posición " << (i == 9 ? "10" : juce::String(i + 1))
                    << "\n" << describePeak(peaks[static_cast<size_t>(i)]) << "\n\n";
        }
        if (available == 0)
            message << "No se detectaron picos por encima del umbral.";
    }
    displayResult(message);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA al leer los picos historicos.");
#endif
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::clearHistory()
{
    audioProcessor.clearHistory();
    const juce::String message("Historial borrado. La captura esta detenida.");
    displayResult(message);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA al borrar el historial.");
#endif
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTimelinePoint()
{
    const auto count = audioProcessor.getTimelinePointCount();
    juce::String message;
    if (count == 0)
    {
        message = "Todavía no hay posiciones musicales en el historial. Inicia la captura mientras REAPER reproduce audio.";
    }
    else
    {
        if (selectedTimelineIndex < 0)
            selectedTimelineIndex = count - 1;
        selectedTimelineIndex = juce::jlimit(0, count - 1, selectedTimelineIndex);
        CamiloSpectrumAnalyzerAudioProcessor::TimelinePoint point;
        if (!audioProcessor.getTimelinePoint(selectedTimelineIndex, point))
        {
            message = "El punto del historial está siendo actualizado. Vuelve a consultarlo.";
        }
        else
        {
            message << "CRONOLOGÍA MUSICAL\n\n"
                    << "Posición " << (selectedTimelineIndex + 1) << " de " << count << "\n"
                    << "Compás: " << point.bar << "\n"
                    << "Pulso: " << point.beat << "\n"
                    << "Porcentaje del pulso: " << point.percent << " %\n"
                    << "Métrica: " << point.numerator << " por " << point.denominator << "\n"
                    << "Tempo comunicado por REAPER: " << juce::String(point.bpm, 2) << " BPM\n\n"
                    << "PICOS POR BANDA\n";

            for (size_t band = 0; band < CamiloSpectrumAnalyzerAudioProcessor::frequencyBandCount; ++band)
            {
                if (point.frequencies[band] <= 0.0 || point.magnitudes[band] <= 1.0e-9f)
                {
                    message << frequencyBandNames[band] << ": sin pico significativo.\n";
                    continue;
                }
                const auto amplitude = (4.0f * point.magnitudes[band])
                                     / static_cast<float>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
                const auto levelDb = juce::Decibels::gainToDecibels(amplitude, -120.0f);
                message << frequencyBandNames[band] << ": " << juce::String(point.frequencies[band], 2)
                        << " hercios, " << juce::String(levelDb, 1) << " dBFS\n";
            }
            message << "Usa Ctrl más Alt más flecha izquierda o derecha para recorrer las posiciones.";
        }
    }
    displayResult(message);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA al leer la cronología musical.");
#endif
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
        selectedTimelineIndex = juce::jlimit(0, count - 1, selectedTimelineIndex + offset);
    selectedTimelineIndex = juce::jlimit(0, count - 1, selectedTimelineIndex);
    readTimelinePoint();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readFundamentalNote()
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    double confidence = 0.0;
    const auto fundamental = estimateFundamental(audioProcessor, sampleRate, confidence);
    juce::String message;

    if (!fundamental.valid)
    {
        message = "No se pudo estimar una nota fundamental. Reproduce una señal tonal estable y con suficiente nivel.";
    }
    else
    {
        const auto note = noteNameFromFrequency(fundamental.frequency);
        const auto midiNote = static_cast<int>(std::round(69.0 + 12.0 * std::log2(fundamental.frequency / 440.0)));
        const auto cents = static_cast<int>(std::round(1200.0 * std::log2(
            fundamental.frequency / (440.0 * std::pow(2.0, (midiNote - 69) / 12.0)))));
        const auto amplitude = (4.0f * fundamental.magnitude)
                             / static_cast<float>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
        const auto levelDb = juce::Decibels::gainToDecibels(amplitude, -120.0f);

        message = juce::String("NOTA FUNDAMENTAL ESTIMADA\n\n")
                + "Nota: " + note + "\n"
                + "Frecuencia: " + juce::String(fundamental.frequency, 2) + " hercios\n"
                + "Desviación: " + juce::String(cents) + " cents\n"
                + "Nivel estimado: " + juce::String(levelDb, 1) + " dBFS\n\n"
                + "La detección se basa en la estructura armónica y puede fallar con acordes, "
                  "percusión, ruido o varias fuentes simultáneas.";
    }
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(message);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeaksList()
{
    const auto peaks = findTopPeaks(audioProcessor, audioProcessor.getSampleRateForDisplay());
    juce::String message("DIEZ PICOS DEL ANÁLISIS EN VIVO\nOrdenados de mayor a menor nivel.\n\n");
    int available = 0;
    for (int i = 0; i < static_cast<int>(peaks.size()); ++i)
    {
        if (!peaks[static_cast<size_t>(i)].valid)
            continue;
        ++available;
        message << "Posición " << (i == 9 ? "10" : juce::String(i + 1))
                << "\n" << describePeak(peaks[static_cast<size_t>(i)]) << "\n\n";
    }
    if (available == 0)
        message << "No se detectaron picos por encima del umbral de análisis.";
    else if (available < static_cast<int>(peaks.size()))
        message << "Se encontraron " << available << " picos diferenciados.";
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    displayResult(message);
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
        frequencyInput.grabKeyboardFocus();
        frequencyInput.selectAll();
        return true;
    }
    if (code == 'H' || code == 'h') { readHistoryReport(); return true; }
    if (code == juce::KeyPress::deleteKey) { clearHistory(); return true; }
    if (code == juce::KeyPress::leftKey) { moveTimelineSelection(-1); return true; }
    if (code == juce::KeyPress::rightKey) { moveTimelineSelection(1); return true; }
    if (code == 'T' || code == 't') { readTimelinePoint(); return true; }
    return false;
}
