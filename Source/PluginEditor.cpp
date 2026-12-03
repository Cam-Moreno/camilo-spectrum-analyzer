#include "PluginEditor.h"

namespace
{
struct SpectralPeak
{
    double frequency = 0.0;
    float magnitude = 0.0f;
    bool valid = false;
};

SpectralPeak findPeakInBand(const CamiloSpectrumAnalyzerAudioProcessor& processor,
                            double sampleRate,
                            double lowHz,
                            double highHz)
{
    constexpr int fftSize = CamiloSpectrumAnalyzerAudioProcessor::fftSize;
    constexpr int lastAvailableBin = CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1;

    const auto binWidth = sampleRate / static_cast<double>(fftSize);
    const auto firstBin = juce::jlimit(1, lastAvailableBin,
        static_cast<int>(std::ceil(lowHz / binWidth)));
    const auto lastBin = juce::jlimit(1, lastAvailableBin,
        static_cast<int>(std::floor(highHz / binWidth)));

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

    if (strongestMagnitude <= 0.000001f)
        return {};

    // Parabolic interpolation on logarithmic magnitudes estimates the peak
    // between FFT bins and improves frequency readout for stable tonal signals.
    double offset = 0.0;
    if (strongestBin > 1 && strongestBin < lastAvailableBin)
    {
        const auto left = std::log(juce::jmax(processor.getMagnitude(strongestBin - 1), 1.0e-12f));
        const auto centre = std::log(juce::jmax(strongestMagnitude, 1.0e-12f));
        const auto right = std::log(juce::jmax(processor.getMagnitude(strongestBin + 1), 1.0e-12f));
        const auto denominator = left - (2.0 * centre) + right;

        if (std::abs(denominator) > 1.0e-12)
            offset = juce::jlimit(-0.5, 0.5, 0.5 * (left - right) / denominator);
    }

    const auto frequency = (static_cast<double>(strongestBin) + offset) * binWidth;
    return { frequency, strongestMagnitude, true };
}

juce::String describePeak(const SpectralPeak& peak, int fftSize)
{
    if (!peak.valid)
        return "No se detecta un pico claro en esta banda.";

    // Hann-window coherent-gain correction, expressed as an approximate dBFS peak.
    const auto amplitude = (4.0f * peak.magnitude) / static_cast<float>(fftSize);
    const auto levelDb = juce::Decibels::gainToDecibels(amplitude, -120.0f);

    return juce::String(peak.frequency, 2) + " hercios; nivel aproximado "
         + juce::String(levelDb, 1) + " dBFS.";
}
}

CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    setSize(600, 390);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(22.0f, juce::Font::bold));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Camilo Spectrum Analyzer");
    addAndMakeVisible(heading);

    result.setMultiLine(true);
    result.setReadOnly(true);
    result.setScrollbarsShown(true);
    result.setCaretVisible(false);
    result.setWantsKeyboardFocus(true);
    result.setTitle("Resultados del análisis");
    result.setDescription("Resultados legibles con lector de pantalla. Pulsa el botón Leer análisis para actualizar y consultar los resultados.");
    result.setText("Pulsa Leer análisis para consultar las frecuencias dominantes de graves, medios y agudos.",
                   juce::dontSendNotification);
    result.setFont(juce::Font(16.0f));
    result.setColour(juce::TextEditor::backgroundColourId, juce::Colour(0xff171a1f));
    result.setColour(juce::TextEditor::textColourId, juce::Colours::white);
    result.setColour(juce::TextEditor::outlineColourId, juce::Colour(0xff687789));
    addAndMakeVisible(result);

    readButton.setTitle("Leer análisis");
    readButton.setDescription("Actualiza los resultados y mueve el foco al texto para que puedas leerlo con NVDA. También puedes pulsar la tecla R.");
    readButton.onClick = [this] { refreshAnalysis(true); };
    addAndMakeVisible(readButton);

    automaticRead.setTitle("Actualizar lectura automáticamente");
    automaticRead.setDescription("Actualiza los resultados cada segundo. No cambia el foco ni fuerza anuncios de voz.");
    automaticRead.onClick = [this]
    {
        if (automaticRead.getToggleState())
            refreshAnalysis();
    };
    addAndMakeVisible(automaticRead);

    startTimerHz(2);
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
    readButton.setBounds(area.removeFromTop(42).removeFromLeft(220));
    area.removeFromTop(8);
    automaticRead.setBounds(area.removeFromTop(36));
    area.removeFromTop(12);
    result.setBounds(area);
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto bass = findPeakInBand(audioProcessor, sampleRate, 20.0, 250.0);
    const auto mids = findPeakInBand(audioProcessor, sampleRate, 250.0, 4000.0);
    const auto highs = findPeakInBand(audioProcessor, sampleRate, 4000.0, 20000.0);

    juce::String text;
    text << "ANALISIS DE FRECUENCIAS\n"
         << "Resolucion FFT: " << juce::String(sampleRate / CamiloSpectrumAnalyzerAudioProcessor::fftSize, 3)
         << " hercios por bin.\n\n"
         << "GRAVES, de 20 a 250 Hz: "
         << describePeak(bass, CamiloSpectrumAnalyzerAudioProcessor::fftSize) << "\n\n"
         << "MEDIOS, de 250 Hz a 4 kHz: "
         << describePeak(mids, CamiloSpectrumAnalyzerAudioProcessor::fftSize) << "\n\n"
         << "AGUDOS, de 4 a 20 kHz: "
         << describePeak(highs, CamiloSpectrumAnalyzerAudioProcessor::fftSize) << "\n\n"
         << "Nota: son picos dominantes del espectro, no necesariamente la frecuencia fundamental. "
         << "Los niveles son estimaciones y dependen de la señal y del enrutamiento del DAW.";
    return text;
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshAnalysis(bool focusResults)
{
    result.setText(makeAnalysisText(), juce::sendNotification);
    if (focusResults)
    {
        result.grabKeyboardFocus();
        result.setCaretPosition(0);
    }
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::timerCallback()
{
    if (automaticRead.getToggleState())
        refreshAnalysis();
}

bool CamiloSpectrumAnalyzerAudioProcessorEditor::keyPressed(const juce::KeyPress& key,
                                                              juce::Component*)
{
    if (key.getTextCharacter() == 'r' || key.getTextCharacter() == 'R')
    {
        refreshAnalysis(true);
        return true;
    }
    return false;
}
