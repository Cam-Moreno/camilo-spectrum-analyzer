#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cstdint>

class CamiloSpectrumAnalyzerAudioProcessor final : public juce::AudioProcessor
{
public:
    CamiloSpectrumAnalyzerAudioProcessor();
    ~CamiloSpectrumAnalyzerAudioProcessor() override = default;

    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

    static constexpr int fftOrder = 15;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int hopSize = fftSize / 4;
    static constexpr int spectrumBins = fftSize / 2 + 1;

    float getMagnitude(int bin) const noexcept;
    float getHistoryAverageMagnitude(int bin) const noexcept;
    float getHistoryMaximumMagnitude(int bin) const noexcept;
    std::uint64_t getHistoryFrameCount() const noexcept { return historyFrameCount.load(std::memory_order_relaxed); }
    bool isHistoryRecording() const noexcept { return historyRecording.load(std::memory_order_relaxed); }
    void startHistoryCapture() noexcept;
    void stopHistoryCapture() noexcept { historyRecording.store(false, std::memory_order_relaxed); }
    void clearHistory() noexcept;
    double getSampleRateForDisplay() const noexcept { return currentSampleRate.load(std::memory_order_relaxed); }

private:
    void analyseFrame() noexcept;

    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann };
    std::array<float, fftSize> leftFifo {};
    std::array<float, fftSize> rightFifo {};
    std::array<float, fftSize * 2> fftData {};
    std::array<float, spectrumBins> leftSpectrum {};
    std::array<float, spectrumBins> averagedSpectrum {};
    std::array<std::atomic<float>, spectrumBins> magnitudes {};
    std::array<std::atomic<float>, spectrumBins> historySums {};
    std::array<std::atomic<float>, spectrumBins> historyMaximums {};
    std::atomic<std::uint64_t> historyFrameCount { 0 };
    std::atomic<bool> historyRecording { false };
    int fifoIndex = 0;
    std::atomic<double> currentSampleRate { 44100.0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessor)
};
