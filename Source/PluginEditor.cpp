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

SpectralPeak findPeakInBand(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                            double sampleRate,
                            double lowHz,
                            double highHz)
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
        const auto magnitude = processor.getMagnitude(bin);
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
        const auto left = std::log(juce::jmax(processor.getMagnitude(strongestBin - 1), 1.0e-20f));
        const auto centre = std::log(juce::jmax(strongestMagnitude, 1.0e-20f));
        const auto right = std::log(juce::jmax(processor.getMagnitude(strongestBin + 1), 1.0e-20f));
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
                                                   double sampleRate)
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
        const auto left = processor.getMagnitude(bin - 1);
        const auto centre = processor.getMagnitude(bin);
        const auto right = processor.getMagnitude(bin + 1);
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
    setSize(720, 555);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(22.0f, juce::Font::bold));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Analizador de espectro con lectura directa mediante NVDA.");
    addAndMakeVisible(heading);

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

    configureButton(bassButton, "Leer graves", "Lee con NVDA el pico dominante entre 20 y 250 hercios. Tecla F1.",
                    [this] { readBass(); });
    configureButton(midsButton, "Leer medios", "Lee con NVDA el pico dominante entre 250 hercios y 4 kilohercios. Tecla F2.",
                    [this] { readMids(); });
    configureButton(highsButton, "Leer agudos", "Lee con NVDA el pico dominante desde 4 kilohercios hasta Nyquist. Tecla F3.",
                    [this] { readHighs(); });
    configureButton(fullButton, "Leer informe completo", "Lee con NVDA los tres picos dominantes. Tecla F4.",
                    [this] { readFullReport(); });
    configureButton(peaksButton, "Leer lista de diez picos", juce::String("Lee con NVDA los diez picos m") + juce::String::charToString(0x00E1) + "s destacados. Tecla F5; las teclas 1 a 9 y 0 leen cada posici" + juce::String::charToString(0x00F3) + "n.",
                    [this] { readTopPeaksList(); });

    frequencyLabel.setTitle("Campo de frecuencia");
    frequencyLabel.setDescription("Etiqueta del campo donde se introduce la frecuencia que se desea consultar, en hercios.");
    addAndMakeVisible(frequencyLabel);
    frequencyInput.setText("1000", juce::dontSendNotification);
    frequencyInput.setInputRestrictions(12, "0123456789.,");
    frequencyInput.setTitle("Frecuencia en hercios");
    frequencyInput.setDescription("Escribe una frecuencia en hercios, por ejemplo 1000, y pulsa Enter o el botón Consultar frecuencia. También puedes usar F6.");
    frequencyInput.onReturnKey = [this] { readCustomFrequency(); };
    addAndMakeVisible(frequencyInput);
    configureButton(frequencyButton, "Consultar frecuencia", "Consulta con NVDA el nivel estimado en la frecuencia escrita. Pulsa F6 para ir al campo y Enter para consultar.",
                    [this] { readCustomFrequency(); });
    configureButton(fundamentalButton, "Detectar nota fundamental", juce::String("Estima la nota fundamental a partir de la serie de arm") + juce::String::charToString(0x00F3) + "nicos. Tecla F7.",
                    [this] { readFundamentalNote(); });

    result.setMultiLine(true);
    result.setReadOnly(true);
    result.setScrollbarsShown(true);
    result.setCaretVisible(false);
    result.setWantsKeyboardFocus(false);
    result.setTitle("Resultados del análisis");
    result.setDescription("Resumen textual de los últimos resultados. F1 a F4 consultan bandas e informe; F5 lee los diez picos; las teclas 1 a 9 y 0 consultan cada posición.");
    result.setText("F1: graves. F2: medios. F3: agudos. F4: informe completo. F5: lista de diez picos. Teclas 1 a 9 y 0: consultar posiciones 1 a 10.",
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
    auto area = getLocalBounds().reduced(24);
    heading.setBounds(area.removeFromTop(48));
    area.removeFromTop(12);
    bassButton.setBounds(area.removeFromTop(42));
    area.removeFromTop(7);
    midsButton.setBounds(area.removeFromTop(42));
    area.removeFromTop(7);
    highsButton.setBounds(area.removeFromTop(42));
    area.removeFromTop(7);
    fullButton.setBounds(area.removeFromTop(42));
    area.removeFromTop(7);
    peaksButton.setBounds(area.removeFromTop(42));
    area.removeFromTop(10);
    frequencyLabel.setBounds(area.removeFromTop(24));
    frequencyInput.setBounds(area.removeFromTop(34));
    area.removeFromTop(6);
    frequencyButton.setBounds(area.removeFromTop(38));
    area.removeFromTop(6);
    fundamentalButton.setBounds(area.removeFromTop(38));
    area.removeFromTop(10);
    result.setBounds(area);
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto bass = findPeakInBand(audioProcessor, sampleRate, 20.0, 250.0);
    const auto mids = findPeakInBand(audioProcessor, sampleRate, 250.0, 4000.0);
    const auto highs = findPeakInBand(audioProcessor, sampleRate, 4000.0, sampleRate * 0.5);

    juce::String text;
    text << "ANALISIS DE FRECUENCIAS\n"
         << "Frecuencia de muestreo: " << juce::String(sampleRate, 0) << " hercios.\n"
         << "FFT: 32768 muestras; resolucion nominal: "
         << juce::String(sampleRate / CamiloSpectrumAnalyzerAudioProcessor::fftSize, 3)
         << " hercios por bin; solapamiento: 75 por ciento.\n\n"
         << makeBandReport("GRAVES, 20 a 250 Hz", bass) << "\n\n"
         << makeBandReport("MEDIOS, 250 Hz a 4 kHz", mids) << "\n\n"
         << makeBandReport("AGUDOS, 4 kHz a Nyquist", highs) << "\n\n"
         << "Los canales izquierdo y derecho se analizan por separado y se combinan por potencia. "
         << "Los picos dominantes no equivalen necesariamente a la frecuencia fundamental. "
         << "La precision depende del contenido, ruido, transitorios y frecuencia de muestreo.";
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshAnalysis()
{
    result.setText(makeAnalysisText(), juce::dontSendNotification);
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readBass()
{
    const auto peak = findPeakInBand(audioProcessor, audioProcessor.getSampleRateForDisplay(), 20.0, 250.0);
    const auto message = makeBandReport("Graves", peak);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    refreshAnalysis();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readMids()
{
    const auto peak = findPeakInBand(audioProcessor, audioProcessor.getSampleRateForDisplay(), 250.0, 4000.0);
    const auto message = makeBandReport("Medios", peak);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    refreshAnalysis();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readHighs()
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto peak = findPeakInBand(audioProcessor, sampleRate, 4000.0, sampleRate * 0.5);
    const auto message = makeBandReport("Agudos", peak);
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    refreshAnalysis();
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
    refreshAnalysis();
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
    refreshAnalysis();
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
    refreshAnalysis();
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

        message = "Nota fundamental estimada: " + note + ". Frecuencia: "
                + juce::String(fundamental.frequency, 2) + " hercios. "
                + "Desviación aproximada: " + juce::String(cents) + " cents. "
                + "Nivel estimado del fundamental: " + juce::String(levelDb, 1)
                + " dBFS. La detección se basa en la estructura armónica y puede fallar "
                  "con acordes, percusión, ruido o señales con varios sonidos simultáneos.";
    }
#if JUCE_WINDOWS
    if (!getNvdaSpeaker().speak(message))
        juce::Logger::writeToLog("No se pudo comunicar con NVDA. Comprueba que NVDA este abierto y que nvdaControllerClient.dll este junto al plugin.");
#else
    juce::Logger::writeToLog("La lectura directa de NVDA solo esta disponible en Windows.");
#endif
    refreshAnalysis();
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::readTopPeaksList()
{
    const auto peaks = findTopPeaks(audioProcessor, audioProcessor.getSampleRateForDisplay());
    juce::String message("Las diez frecuencias más destacadas, ordenadas de mayor a menor nivel. ");
    int available = 0;
    for (int i = 0; i < static_cast<int>(peaks.size()); ++i)
    {
        if (!peaks[static_cast<size_t>(i)].valid)
            continue;
        ++available;
        message << "Posición " << (i == 9 ? "diez" : juce::String(i + 1))
                << ". " << describePeak(peaks[static_cast<size_t>(i)]) << " ";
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
    refreshAnalysis();
}

bool CamiloSpectrumAnalyzerAudioProcessorEditor::keyPressed(const juce::KeyPress& key,
                                                              juce::Component*)
{
    if (key.getKeyCode() == juce::KeyPress::F1Key)
    {
        readBass();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F2Key)
    {
        readMids();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F3Key)
    {
        readHighs();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F4Key)
    {
        readFullReport();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F5Key)
    {
        readTopPeaksList();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F6Key)
    {
        frequencyInput.grabKeyboardFocus();
        frequencyInput.selectAll();
        return true;
    }
    if (key.getKeyCode() == juce::KeyPress::F7Key)
    {
        readFundamentalNote();
        return true;
    }

    const auto character = key.getTextCharacter();
    if (character >= '1' && character <= '9')
    {
        readTopPeak(static_cast<int>(character - '1'));
        return true;
    }
    if (character == '0')
    {
        readTopPeak(9);
        return true;
    }
    return false;
}
