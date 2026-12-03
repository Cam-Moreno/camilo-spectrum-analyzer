#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>
#include <algorithm>

CamiloSpectrumAnalyzerAudioProcessor::CamiloSpectrumAnalyzerAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& value : magnitudes)
        value.store(0.0f, std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate.store(sampleRate, std::memory_order_relaxed);
    fifoIndex = 0;
    leftFifo.fill(0.0f);
    rightFifo.fill(0.0f);
    fftData.fill(0.0f);
    leftSpectrum.fill(0.0f);
    averagedSpectrum.fill(0.0f);
    for (auto& value : magnitudes)
        value.store(0.0f, std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::analyseFrame() noexcept
{
    // Analyse left and right independently. Averaging their power avoids phase
    // cancellation that can occur when stereo channels are simply summed.
    std::fill(fftData.begin(), fftData.end(), 0.0f);
    std::copy(leftFifo.begin(), leftFifo.end(), fftData.begin());
    window.multiplyWithWindowingTable(fftData.data(), fftSize);
    fft.performFrequencyOnlyForwardTransform(fftData.data());
    std::copy_n(fftData.begin(), spectrumBins, leftSpectrum.begin());

    std::fill(fftData.begin(), fftData.end(), 0.0f);
    std::copy(rightFifo.begin(), rightFifo.end(), fftData.begin());
    window.multiplyWithWindowingTable(fftData.data(), fftSize);
    fft.performFrequencyOnlyForwardTransform(fftData.data());

    constexpr float smoothing = 0.35f;
    for (int bin = 0; bin < spectrumBins; ++bin)
    {
        const auto left = leftSpectrum[static_cast<size_t>(bin)];
        const auto right = fftData[static_cast<size_t>(bin)];
        const auto powerMean = std::sqrt(0.5f * (left * left + right * right));

        // Short exponential averaging stabilizes the peak readout without
        // adding a long moving-average window.
        auto& average = averagedSpectrum[static_cast<size_t>(bin)];
        average += smoothing * (powerMean - average);
        magnitudes[static_cast<size_t>(bin)].store(average, std::memory_order_relaxed);
    }
}

void CamiloSpectrumAnalyzerAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                          juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const auto inputChannels = getTotalNumInputChannels();
    const auto outputChannels = getTotalNumOutputChannels();

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    const auto* left = inputChannels > 0 ? buffer.getReadPointer(0) : nullptr;
    const auto* right = inputChannels > 1 ? buffer.getReadPointer(1) : left;

    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        leftFifo[static_cast<size_t>(fifoIndex)] = left != nullptr ? left[sample] : 0.0f;
        rightFifo[static_cast<size_t>(fifoIndex)] = right != nullptr ? right[sample] : 0.0f;
        ++fifoIndex;

        if (fifoIndex == fftSize)
        {
            analyseFrame();

            // 75 percent overlap: retain the most recent three quarters.
            std::move(leftFifo.begin() + hopSize, leftFifo.end(), leftFifo.begin());
            std::move(rightFifo.begin() + hopSize, rightFifo.end(), rightFifo.begin());
            fifoIndex = fftSize - hopSize;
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
