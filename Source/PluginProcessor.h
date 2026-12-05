#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cstdint>
#include "SpectrumAnalysis.h"

class CamiloSpectrumAnalyzerAudioProcessor final : public juce::AudioProcessor
{
public:
    CamiloSpectrumAnalyzerAudioProcessor();
    ~CamiloSpectrumAnalyzerAudioProcessor() override = default;

    void prepareToPlay(double, int) override;
    void releaseResources() override {}
    using juce::AudioProcessor::processBlock;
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
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;

    static constexpr int fftOrder = analysis::fftOrder;
    static constexpr int fftSize = analysis::fftSize;
    static constexpr int hopSize = fftSize / 4;
    static constexpr int spectrumBins = analysis::spectrumBins;
    static constexpr size_t frequencyBandCount = 6;
    static constexpr std::array<double, frequencyBandCount> frequencyBandEdges
        { 20.0, 60.0, 250.0, 500.0, 2000.0, 6000.0 };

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

    // Health information for the editor.
    std::uint64_t getBlockCount() const noexcept { return blockCount.load(std::memory_order_relaxed); }
    // Seconds since the last audio block reached the plugin (infinity if none yet).
    double getSecondsSinceLastBlock() const noexcept;
    // Input samples that were NaN, infinite or absurdly large and were replaced.
    std::uint64_t getSanitisedSampleCount() const noexcept { return sanitisedSampleCount.load(std::memory_order_relaxed); }

    // Settings saved with the project.
    void setCustomFrequency(double hertz) noexcept { customFrequency.store(hertz, std::memory_order_relaxed); }
    double getCustomFrequency() const noexcept { return customFrequency.load(std::memory_order_relaxed); }
    // 4: middle C is "Do 4" (MIDI / scientific). 3: middle C is "Do 3" (Yamaha).
    void setMiddleCOctave(int octave) noexcept { middleCOctave.store(octave == 3 ? 3 : 4, std::memory_order_relaxed); }
    int getMiddleCOctave() const noexcept { return middleCOctave.load(std::memory_order_relaxed); }

private:
    void analyseFrame(double ppqPosition, int barNumber, double barStartPpq,
                      int numerator, int denominator, double bpm,
                      bool musicalPositionValid) noexcept;
    void storeTimelinePoint(const TimelinePoint& point, bool append) noexcept;
    // Zeroes the accumulated data (not the recording flag). Called from the UI
    // thread and again by the audio thread at the next block, so a clear that
    // races with a frame being accumulated cannot leave stale data behind.
    void resetHistoryData() noexcept;

    juce::dsp::FFT fft { fftOrder };
    // normalise = false keeps the Hann coherent gain at 0.5, which magnitudeToAmplitude() assumes.
    juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann, false };
    std::array<float, fftSize> leftFifo {};
    std::array<float, fftSize> rightFifo {};
    std::array<float, fftSize * 2> fftData {};
    // Both channels go through one complex FFT (left as the real part, right as the imaginary part).
    std::array<juce::dsp::Complex<float>, fftSize> packedInput {};
    std::array<juce::dsp::Complex<float>, fftSize> packedOutput {};
    std::array<float, spectrumBins> averagedSpectrum {};
    std::array<std::atomic<float>, spectrumBins> magnitudes {};
    std::array<std::atomic<float>, spectrumBins> historySums {};
    std::array<std::atomic<float>, spectrumBins> historyMaximums {};
    std::atomic<std::uint64_t> historyFrameCount { 0 };
    std::atomic<bool> historyRecording { false };
    std::atomic<bool> historyClearPending { false };
    int fifoIndex = 0;
    std::atomic<double> currentSampleRate { 44100.0 };
    std::atomic<double> customFrequency { 1000.0 };
    std::atomic<int> middleCOctave { 4 };
    std::atomic<std::uint64_t> blockCount { 0 };
    std::atomic<double> lastBlockMilliseconds { 0.0 };
    std::atomic<std::uint64_t> sanitisedSampleCount { 0 };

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
