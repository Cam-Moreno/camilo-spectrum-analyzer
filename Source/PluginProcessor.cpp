#include "PluginProcessor.h"
#include "PluginEditor.h"

CamiloSpectrumAnalyzerAudioProcessor::CamiloSpectrumAnalyzerAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& value : magnitudes)
        value.store(0.0f);
}

void CamiloSpectrumAnalyzerAudioProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate.store(sampleRate);
    fifoIndex = 0;
    fifo.fill(0.0f);
    fftData.fill(0.0f);
}

void CamiloSpectrumAnalyzerAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                          juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto inputChannels = getTotalNumInputChannels();
    const auto outputChannels = getTotalNumOutputChannels();

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    const auto samples = buffer.getNumSamples();
    for (int sample = 0; sample < samples; ++sample)
    {
        float monoSample = 0.0f;
        if (inputChannels > 0)
        {
            for (int channel = 0; channel < inputChannels; ++channel)
                monoSample += buffer.getReadPointer(channel)[sample];
            monoSample /= static_cast<float>(inputChannels);
        }

        fifo[static_cast<size_t>(fifoIndex++)] = monoSample;

        if (fifoIndex == fftSize)
        {
            std::fill(fftData.begin(), fftData.end(), 0.0f);
            std::copy(fifo.begin(), fifo.end(), fftData.begin());
            window.multiplyWithWindowingTable(fftData.data(), fftSize);
            fft.performFrequencyOnlyForwardTransform(fftData.data());

            for (int bin = 0; bin < spectrumBins; ++bin)
                magnitudes[static_cast<size_t>(bin)].store(fftData[static_cast<size_t>(bin)],
                                                           std::memory_order_relaxed);

            fifoIndex = 0;
        }
    }
}

float CamiloSpectrumAnalyzerAudioProcessor::getMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= spectrumBins)
        return 0.0f;
    return magnitudes[static_cast<size_t>(bin)].load(std::memory_order_relaxed);
}

juce::AudioProcessorEditor* CamiloSpectrumAnalyzerAudioProcessor::createEditor()
{
    return new CamiloSpectrumAnalyzerAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new CamiloSpectrumAnalyzerAudioProcessor();
}
