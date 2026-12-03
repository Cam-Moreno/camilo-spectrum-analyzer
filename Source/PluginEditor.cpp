#include "PluginEditor.h"

CamiloSpectrumAnalyzerAudioProcessorEditor::CamiloSpectrumAnalyzerAudioProcessorEditor(
    CamiloSpectrumAnalyzerAudioProcessor& processor)
    : AudioProcessorEditor(&processor), audioProcessor(processor)
{
    setSize(560, 300);
    setWantsKeyboardFocus(true);
    addKeyListener(this);

    heading.setText("Camilo Spectrum Analyzer", juce::dontSendNotification);
    heading.setFont(juce::Font(22.0f, juce::Font::bold));
    heading.setTitle("Nombre del complemento");
    heading.setDescription("Camilo Spectrum Analyzer");
    addAndMakeVisible(heading);

    result.setText("Pulsa Leer análisis para consultar la señal.", juce::dontSendNotification);
    result.setFont(juce::Font(17.0f));
    result.setJustificationType(juce::Justification::centredLeft);
    result.setTitle("Resultado del análisis");
    result.setDescription("Frecuencia dominante y nivel estimado en decibelios");
    result.setMinimum水平Scale(1.0f);
    addAndMakeVisible(result);

    readButton.setTitle("Leer análisis");
    readButton.setDescription("Lee la frecuencia dominante y el nivel de la señal. También puedes pulsar la tecla R.");
    readButton.onClick = [this] { refreshAnalysis(); };
    addAndMakeVisible(readButton);

    automaticRead.setTitle("Actualizar lectura automáticamente");
    automaticRead.setDescription("Actualiza el texto del resultado cada segundo. No fuerza anuncios de voz del lector de pantalla.");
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
    area.removeFromTop(18);
    readButton.setBounds(area.removeFromTop(42).removeFromLeft(220));
    area.removeFromTop(12);
    automaticRead.setBounds(area.removeFromTop(36));
    area.removeFromTop(18);
    result.setBounds(area.removeFromTop(100));
}

juce::String CamiloSpectrumAnalyzerAudioProcessorEditor::makeAnalysisText() const
{
    const auto sampleRate = audioProcessor.getSampleRateForDisplay();
    const auto binWidth = sampleRate / static_cast<double>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    const auto firstBin = juce::jmax(1, static_cast<int>(std::ceil(20.0 / binWidth)));
    const auto lastBin = juce::jmin(CamiloSpectrumAnalyzerAudioProcessor::spectrumBins - 1,
                                    static_cast<int>(20000.0 / binWidth));

    int strongestBin = firstBin;
    float strongestMagnitude = 0.0f;
    for (int bin = firstBin; bin <= lastBin; ++bin)
    {
        const auto magnitude = audioProcessor.getMagnitude(bin);
        if (magnitude > strongestMagnitude)
        {
            strongestMagnitude = magnitude;
            strongestBin = bin;
        }
    }

    if (strongestMagnitude <= 0.000001f)
        return "No se detecta señal por encima del umbral.";

    const auto frequency = static_cast<double>(strongestBin) * binWidth;
    const auto linearAmplitude = (2.0f * strongestMagnitude) /
                                static_cast<float>(CamiloSpectrumAnalyzerAudioProcessor::fftSize);
    const auto levelDb = juce::Decibels::gainToDecibels(linearAmplitude, -100.0f);

    return "Frecuencia dominante: " + juce::String(frequency, 1) + " hercios. "
         + "Nivel estimado: " + juce::String(levelDb, 1) + " dBFS.";
}

void CamiloSpectrumAnalyzerAudioProcessorEditor::refreshAnalysis()
{
    result.setText(makeAnalysisText(), juce::sendNotification);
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
        refreshAnalysis();
        return true;
    }
    return false;
}
