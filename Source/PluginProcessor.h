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
    static constexpr size_t frequencyBandCount = 6;
    static constexpr std::array<double, frequencyBandCount + 1> frequencyBandEdges
        { 20.0, 60.0, 250.0, 500.0, 2000.0, 6000.0, 20000.0 };

    float getMagnitude(int bin) const noexcept;
    float getHistoryAverageMagnitude(int bin) const noexcept;
    float getHistoryMaximumMagnitude(int bin) const noexcept;

    struct TimelinePoint
    {
        int bar = 0;
        int beat = 0;
        int percent = 0;
        int numerator = 4;
        int denominator = 4;
        double bpm = 0.0;
        std::array<double, frequencyBandCount> frequencies {};
        std::array<float, frequencyBandCount> magnitudes {};
    };
    static constexpr int maxTimelinePoints = 2048;
    int getTimelinePointCount() const noexcept;
    bool getTimelinePoint(int chronologicalIndex, TimelinePoint& destination) const noexcept;
    void setTimelineResolutionPercent(int percent) noexcept;
    int getTimelineResolutionPercent() const noexcept
    {
        return timelineResolutionPercent.load(std::memory_order_relaxed);
    }
    std::uint64_t getHistoryFrameCount() const noexcept { return historyFrameCount.load(std::memory_order_relaxed); }
    bool isHistoryRecording() const noexcept { return historyRecording.load(std::memory_order_relaxed); }
    void startHistoryCapture() noexcept;
    void stopHistoryCapture() noexcept { historyRecording.store(false, std::memory_order_relaxed); }
    void clearHistory() noexcept;
    double getSampleRateForDisplay() const noexcept { return currentSampleRate.load(std::memory_order_relaxed); }

private:
    void analyseFrame(double ppqPosition, int barNumber, double barStartPpq,
                      int numerator, int denominator, double bpm,
                      bool musicalPositionValid) noexcept;
    void storeTimelinePoint(const TimelinePoint& point, bool append) noexcept;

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

    struct AtomicTimelinePoint
    {
        std::atomic<std::uint64_t> stamp { 0 };
        std::atomic<int> bar { 0 }, beat { 0 }, percent { 0 };
        std::atomic<int> numerator { 4 }, denominator { 4 };
        std::atomic<double> bpm { 0.0 };
        std::array<std::atomic<double>, frequencyBandCount> frequencies {};
        std::array<std::atomic<float>, frequencyBandCount> magnitudes {};
    };
    std::array<AtomicTimelinePoint, maxTimelinePoints> timelinePoints {};
    std::atomic<std::uint64_t> timelineWriteCount { 0 };
    std::atomic<int> timelineResolutionPercent { 10 };
    std::atomic<int> lastTimelineBar { -1 };
    std::atomic<int> lastTimelineBeat { -1 };
    std::atomic<int> lastTimelineBucket { -1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CamiloSpectrumAnalyzerAudioProcessor)
};
