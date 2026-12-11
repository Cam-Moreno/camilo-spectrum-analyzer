#pragma once
#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cstdint>
#include "SpectrumAnalyser.h"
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

    // The analysis FFT adapts to the sample rate so that the bin width stays near
    // 1.4 Hz: 32768 points at 44.1/48 kHz, 65536 at 88.2/96 kHz, and so on.
    static constexpr int minimumFftOrder = 12;
    static constexpr int maximumFftOrder = 18;
    static constexpr int maximumSpectrumBins = (1 << (maximumFftOrder - 1)) + 1;
    static int chooseFftOrder(double sampleRate) noexcept;
    static int fftSizeFor(double sampleRate) noexcept { return 1 << chooseFftOrder(sampleRate); }
    // FFT order giving a window of about `seconds` at this sample rate.
    static int fftOrderForDuration(double sampleRate, double seconds) noexcept;

    int getFftOrder() const noexcept { return currentFftOrder.load(std::memory_order_relaxed); }
    int getFftSize() const noexcept { return 1 << getFftOrder(); }
    int getHopSize() const noexcept { return getFftSize() / 4; }
    int getSpectrumBins() const noexcept { return getFftSize() / 2 + 1; }

    static constexpr size_t frequencyBandCount = 6;
    static constexpr std::array<double, frequencyBandCount> frequencyBandEdges
        { 20.0, 60.0, 250.0, 500.0, 2000.0, 6000.0 };

    // Live and history spectra hold linear peak amplitudes (1.0 = 0 dBFS).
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
        int windowMilliseconds = 0; // length of the analysis window behind this point
        std::array<double, frequencyBandCount> frequencies {};
        std::array<float, frequencyBandCount> magnitudes {};
    };
    static constexpr int maxTimelinePoints = 8192;
    int getTimelinePointCount() const noexcept;
    bool getTimelinePoint(int chronologicalIndex, TimelinePoint& destination) const noexcept;
    void setTimelineResolutionPercent(int percent) noexcept;
    int getTimelineResolutionPercent() const noexcept
    {
        return timelineResolutionPercent.load(std::memory_order_relaxed);
    }

    // Window behind the timeline readings: 0 = same long window as the live analysis
    // (best frequency detail), 1 = balanced (about 186 ms), 2 = time detail (about 93 ms).
    enum TimelineWindow { frequencyDetail = 0, balanced = 1, timeDetail = 2 };
    void setTimelineWindow(int window) noexcept;
    int getTimelineWindow() const noexcept { return timelineWindow.load(std::memory_order_relaxed); }
    // Window length in milliseconds and frequency step in hertz for a timeline window choice.
    double getTimelineWindowMilliseconds(int window) const noexcept;
    double getTimelineBinWidth(int window) const noexcept;

    std::uint64_t getHistoryFrameCount() const noexcept { return historyFrameCount.load(std::memory_order_relaxed); }
    bool isHistoryRecording() const noexcept { return historyRecording.load(std::memory_order_relaxed); }
    void startHistoryCapture() noexcept;
    void stopHistoryCapture() noexcept { historyRecording.store(false, std::memory_order_relaxed); }
    void clearHistory() noexcept;
    double getSampleRateForDisplay() const noexcept { return currentSampleRate.load(std::memory_order_relaxed); }

    // Health information for the editor and the diagnostic report.
    std::uint64_t getBlockCount() const noexcept { return blockCount.load(std::memory_order_relaxed); }
    // Seconds since the last audio block reached the plugin (infinity if none yet).
    double getSecondsSinceLastBlock() const noexcept;
    // Input samples that were NaN, infinite or absurdly large and were replaced.
    std::uint64_t getSanitisedSampleCount() const noexcept { return sanitisedSampleCount.load(std::memory_order_relaxed); }
    // Blocks in which the host sent unusable musical position data (NaN, infinity, ...).
    std::uint64_t getInvalidHostDataCount() const noexcept { return invalidHostDataCount.load(std::memory_order_relaxed); }
    int getLastBlockSize() const noexcept { return lastBlockSize.load(std::memory_order_relaxed); }
    // True when the last block came with a usable PPQ position and tempo.
    bool isMusicalPositionAvailable() const noexcept { return musicalPositionAvailable.load(std::memory_order_relaxed); }

    // Interface settings, saved with the project.
    void setConciseReadings(bool concise) noexcept { conciseReadings.store(concise, std::memory_order_relaxed); }
    bool isConciseReadings() const noexcept { return conciseReadings.load(std::memory_order_relaxed); }
    // 0: Ctrl+Alt, 1: Ctrl+Alt+Shift, 2: Ctrl+Shift (see Shortcuts.h).
    void setShortcutProfile(int profile) noexcept { shortcutProfile.store(juce::jlimit(0, 2, profile), std::memory_order_relaxed); }
    int getShortcutProfile() const noexcept { return shortcutProfile.load(std::memory_order_relaxed); }
    // Text size as a percentage: 100, 125, 150 or 200.
    void setUiScalePercent(int percent) noexcept;
    int getUiScalePercent() const noexcept { return uiScalePercent.load(std::memory_order_relaxed); }
    void setHighContrast(bool enabled) noexcept { highContrast.store(enabled, std::memory_order_relaxed); }
    bool isHighContrast() const noexcept { return highContrast.load(std::memory_order_relaxed); }
    // The tab the editor opens on (0 to 3).
    void setLastTab(int tab) noexcept { lastTab.store(juce::jlimit(0, 3, tab), std::memory_order_relaxed); }
    int getLastTab() const noexcept { return lastTab.load(std::memory_order_relaxed); }

    // Settings saved with the project.
    void setCustomFrequency(double hertz) noexcept { customFrequency.store(hertz, std::memory_order_relaxed); }
    double getCustomFrequency() const noexcept { return customFrequency.load(std::memory_order_relaxed); }
    // 4: middle C is "Do 4" (MIDI / scientific). 3: middle C is "Do 3" (Yamaha).
    void setMiddleCOctave(int octave) noexcept { middleCOctave.store(octave == 3 ? 3 : 4, std::memory_order_relaxed); }
    int getMiddleCOctave() const noexcept { return middleCOctave.load(std::memory_order_relaxed); }

private:
    struct HostPosition
    {
        bool valid = false; // usable PPQ and tempo
        double blockPpq = 0.0, barStartPpq = 0.0, bpm = 0.0;
        int barNumber = 1, numerator = 4, denominator = 4;
    };

    void publishLiveFrame() noexcept;
    void recordTimelinePoint(const analysis::SpectrumView& spectrum, int windowMilliseconds,
                             double ppqPosition, const HostPosition& host) noexcept;
    void storeTimelinePoint(const TimelinePoint& point, bool append) noexcept;
    // Zeroes the accumulated data (not the recording flag). Called from the UI
    // thread and again by the audio thread at the next block, so a clear that
    // races with a frame being accumulated cannot leave stale data behind.
    void resetHistoryData() noexcept;

    // Audio-thread state (allocated in prepareToPlay, never while processing).
    SpectrumAnalyser liveAnalyser;
    std::array<SpectrumAnalyser, 2> timelineAnalysers; // [0] balanced, [1] time detail
    int activeTimelineWindow = 0;

    // Shared with the UI thread. Sized for the largest FFT so they never reallocate.
    std::array<std::atomic<float>, maximumSpectrumBins> magnitudes {};
    std::array<std::atomic<float>, maximumSpectrumBins> historySums {};
    std::array<std::atomic<float>, maximumSpectrumBins> historyMaximums {};
    std::atomic<std::uint64_t> historyFrameCount { 0 };
    std::atomic<bool> historyRecording { false };
    std::atomic<bool> historyClearPending { false };
    std::atomic<int> currentFftOrder { 15 };
    std::atomic<double> currentSampleRate { 44100.0 };
    std::atomic<double> customFrequency { 1000.0 };
    std::atomic<int> middleCOctave { 4 };
    std::atomic<std::uint64_t> blockCount { 0 };
    std::atomic<double> lastBlockMilliseconds { 0.0 };
    std::atomic<std::uint64_t> sanitisedSampleCount { 0 };
    std::atomic<std::uint64_t> invalidHostDataCount { 0 };
    std::atomic<int> lastBlockSize { 0 };
    std::atomic<bool> musicalPositionAvailable { false };
    std::atomic<int> timelineWindow { 1 };
    std::atomic<bool> conciseReadings { false };
    std::atomic<int> shortcutProfile { 0 };
    std::atomic<int> uiScalePercent { 100 };
    std::atomic<bool> highContrast { false };
    std::atomic<int> lastTab { 0 };

    struct AtomicTimelinePoint
    {
        std::atomic<std::uint64_t> stamp { 0 };
        std::atomic<int> bar { 0 }, beat { 0 }, percent { 0 };
        std::atomic<int> numerator { 4 }, denominator { 4 }, windowMilliseconds { 0 };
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
