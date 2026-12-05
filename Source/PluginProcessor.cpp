#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>
#include <algorithm>
#include <limits>

CamiloSpectrumAnalyzerAudioProcessor::CamiloSpectrumAnalyzerAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& value : magnitudes)
        value.store(0.0f, std::memory_order_relaxed);
    clearHistory();
}

void CamiloSpectrumAnalyzerAudioProcessor::prepareToPlay(double sampleRate, int)
{
    // The host may call prepareToPlay again (block size change, transport or
    // graph changes). The capture is only discarded when the bin width changes.
    const auto sampleRateChanged = std::abs(currentSampleRate.load(std::memory_order_relaxed) - sampleRate) > 0.5;
    currentSampleRate.store(sampleRate, std::memory_order_relaxed);
    fifoIndex = 0;
    leftFifo.fill(0.0f);
    rightFifo.fill(0.0f);
    fftData.fill(0.0f);
    averagedSpectrum.fill(0.0f);
    for (auto& value : magnitudes)
        value.store(0.0f, std::memory_order_relaxed);
    if (sampleRateChanged)
        clearHistory();
}

void CamiloSpectrumAnalyzerAudioProcessor::resetHistoryData() noexcept
{
    for (auto& value : historySums)
        value.store(0.0f, std::memory_order_relaxed);
    for (auto& value : historyMaximums)
        value.store(0.0f, std::memory_order_relaxed);
    historyFrameCount.store(0, std::memory_order_relaxed);
    timelineWriteCount.store(0, std::memory_order_relaxed);
    lastTimelineBar.store(-1, std::memory_order_relaxed);
    lastTimelineBeat.store(-1, std::memory_order_relaxed);
    lastTimelineBucket.store(-1, std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::clearHistory() noexcept
{
    historyRecording.store(false, std::memory_order_relaxed);
    resetHistoryData();
    historyClearPending.store(true, std::memory_order_release);
}

void CamiloSpectrumAnalyzerAudioProcessor::startHistoryCapture() noexcept
{
    clearHistory();
    historyRecording.store(true, std::memory_order_relaxed);
}

float CamiloSpectrumAnalyzerAudioProcessor::getHistoryAverageMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= spectrumBins)
        return 0.0f;
    const auto frames = historyFrameCount.load(std::memory_order_relaxed);
    if (frames == 0)
        return 0.0f;
    return historySums[static_cast<size_t>(bin)].load(std::memory_order_relaxed)
         / static_cast<float>(frames);
}

float CamiloSpectrumAnalyzerAudioProcessor::getHistoryMaximumMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= spectrumBins)
        return 0.0f;
    return historyMaximums[static_cast<size_t>(bin)].load(std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::storeTimelinePoint(const TimelinePoint& point, bool append) noexcept
{
    const auto total = timelineWriteCount.load(std::memory_order_relaxed);
    if (!append && total == 0)
        append = true;
    const auto writeIndex = append ? total : total - 1;
    auto& slot = timelinePoints[static_cast<size_t>(writeIndex % maxTimelinePoints)];
    auto stamp = slot.stamp.load(std::memory_order_relaxed);
    if ((stamp & 1u) != 0u)
        ++stamp;
    // Seqlock writer: mark the slot as being written, and make sure that mark is
    // visible before any of the data stores below (needed on weakly ordered CPUs).
    slot.stamp.store(stamp + 1u, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    slot.bar.store(point.bar, std::memory_order_relaxed);
    slot.beat.store(point.beat, std::memory_order_relaxed);
    slot.percent.store(point.percent, std::memory_order_relaxed);
    slot.numerator.store(point.numerator, std::memory_order_relaxed);
    slot.denominator.store(point.denominator, std::memory_order_relaxed);
    slot.bpm.store(point.bpm, std::memory_order_relaxed);
    for (size_t band = 0; band < frequencyBandCount; ++band)
    {
        slot.frequencies[band].store(point.frequencies[band], std::memory_order_relaxed);
        slot.magnitudes[band].store(point.magnitudes[band], std::memory_order_relaxed);
    }
    slot.stamp.store(stamp + 2u, std::memory_order_release);
    if (append)
        timelineWriteCount.fetch_add(1, std::memory_order_relaxed);
}

int CamiloSpectrumAnalyzerAudioProcessor::getTimelinePointCount() const noexcept
{
    return static_cast<int>(juce::jmin<std::uint64_t>(
        timelineWriteCount.load(std::memory_order_relaxed), maxTimelinePoints));
}

bool CamiloSpectrumAnalyzerAudioProcessor::getTimelinePoint(
    int chronologicalIndex, TimelinePoint& destination) const noexcept
{
    const auto total = timelineWriteCount.load(std::memory_order_relaxed);
    const auto available = juce::jmin<std::uint64_t>(total, maxTimelinePoints);
    if (chronologicalIndex < 0 || static_cast<std::uint64_t>(chronologicalIndex) >= available)
        return false;

    const auto oldest = total - available;
    const auto slotIndex = static_cast<size_t>((oldest + static_cast<std::uint64_t>(chronologicalIndex))
                                                % maxTimelinePoints);
    const auto& slot = timelinePoints[slotIndex];
    const auto before = slot.stamp.load(std::memory_order_acquire);
    if (before == 0 || (before & 1u) != 0u)
        return false;

    destination.bar = slot.bar.load(std::memory_order_relaxed);
    destination.beat = slot.beat.load(std::memory_order_relaxed);
    destination.percent = slot.percent.load(std::memory_order_relaxed);
    destination.numerator = slot.numerator.load(std::memory_order_relaxed);
    destination.denominator = slot.denominator.load(std::memory_order_relaxed);
    destination.bpm = slot.bpm.load(std::memory_order_relaxed);
    for (size_t band = 0; band < frequencyBandCount; ++band)
    {
        destination.frequencies[band] = slot.frequencies[band].load(std::memory_order_relaxed);
        destination.magnitudes[band] = slot.magnitudes[band].load(std::memory_order_relaxed);
    }
    // Seqlock reader: the data loads must complete before the stamp is read again.
    std::atomic_thread_fence(std::memory_order_acquire);
    const auto after = slot.stamp.load(std::memory_order_relaxed);
    return before == after && (after & 1u) == 0u;
}

namespace
{
// Input beyond this (about +80 dBFS) is certainly not audio; clamping keeps the
// FFT and the squared magnitudes far from float overflow.
constexpr float maximumInputMagnitude = 1.0e4f;

inline float sanitiseSample(float value, std::uint64_t& replaced) noexcept
{
    if (std::abs(value) <= maximumInputMagnitude)
        return value;

    ++replaced;
    return std::isfinite(value) ? std::copysign(maximumInputMagnitude, value) : 0.0f;
}

inline int clampToInt(double value) noexcept
{
    return static_cast<int>(juce::jlimit(-1.0e9, 1.0e9, value));
}
}

double CamiloSpectrumAnalyzerAudioProcessor::getSecondsSinceLastBlock() const noexcept
{
    if (blockCount.load(std::memory_order_relaxed) == 0)
        return std::numeric_limits<double>::infinity();

    const auto elapsed = juce::Time::getMillisecondCounterHiRes()
                       - lastBlockMilliseconds.load(std::memory_order_relaxed);
    return juce::jmax(0.0, elapsed * 0.001);
}

void CamiloSpectrumAnalyzerAudioProcessor::setTimelineResolutionPercent(int percent) noexcept
{
    if (percent != 1 && percent != 5 && percent != 10)
        percent = 10;
    timelineResolutionPercent.store(percent, std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::analyseFrame(double ppqPosition, int barNumber,
                                                          double barStartPpq, int numerator,
                                                          int denominator, double bpm,
                                                          bool musicalPositionValid) noexcept
{
    // Left and right are analysed independently and their power is averaged, which
    // avoids the phase cancellation of simply summing the channels. One complex FFT
    // does both: z = w*L + j*w*R, and the two spectra are separated afterwards.
    std::copy(leftFifo.begin(), leftFifo.end(), fftData.begin());
    window.multiplyWithWindowingTable(fftData.data(), fftSize);
    std::copy(rightFifo.begin(), rightFifo.end(), fftData.begin() + fftSize);
    window.multiplyWithWindowingTable(fftData.data() + fftSize, fftSize);
    for (int n = 0; n < fftSize; ++n)
        packedInput[static_cast<size_t>(n)] = { fftData[static_cast<size_t>(n)],
                                                fftData[static_cast<size_t>(fftSize + n)] };
    fft.perform(packedInput.data(), packedOutput.data(), false);

    constexpr float smoothing = 0.35f;
    for (int bin = 0; bin < spectrumBins; ++bin)
    {
        const auto a = packedOutput[static_cast<size_t>(bin)];
        const auto b = packedOutput[static_cast<size_t>((fftSize - bin) % fftSize)];
        // X_left = (a + conj(b)) / 2 ; X_right = (a - conj(b)) / (2j)
        const auto leftReal = 0.5f * (a.real() + b.real());
        const auto leftImag = 0.5f * (a.imag() - b.imag());
        const auto rightReal = 0.5f * (a.imag() + b.imag());
        const auto rightImag = 0.5f * (b.real() - a.real());
        auto powerMean = std::sqrt(0.5f * (leftReal * leftReal + leftImag * leftImag
                                           + rightReal * rightReal + rightImag * rightImag));
        if (!std::isfinite(powerMean))
            powerMean = 0.0f;

        // Short exponential averaging stabilizes the peak readout without
        // adding a long moving-average window.
        auto& average = averagedSpectrum[static_cast<size_t>(bin)];
        average += smoothing * (powerMean - average);
        magnitudes[static_cast<size_t>(bin)].store(average, std::memory_order_relaxed);
    }

    if (historyRecording.load(std::memory_order_relaxed) && musicalPositionValid
        && denominator > 0 && numerator > 0 && ppqPosition >= 0.0)
    {
        const auto beatLength = 4.0 / static_cast<double>(denominator);
        const auto barLength = beatLength * static_cast<double>(numerator);
        const auto relativePpq = ppqPosition - barStartPpq;
        const auto barsFromStart = clampToInt(std::floor(relativePpq / barLength));
        const auto actualBar = juce::jmax(1, barNumber + barsFromStart);
        const auto withinBar = relativePpq - static_cast<double>(barsFromStart) * barLength;
        const auto beatOffset = juce::jlimit(0, numerator - 1,
            static_cast<int>(std::floor(withinBar / beatLength)));
        const auto withinBeat = withinBar - static_cast<double>(beatOffset) * beatLength;
        const auto percent = juce::jlimit(0, 99,
            static_cast<int>(std::floor((withinBeat / beatLength) * 100.0)));
        const auto resolution = timelineResolutionPercent.load(std::memory_order_relaxed);
        const auto bucket = (percent / resolution) * resolution;
        const auto beatNumber = beatOffset + 1;

        const bool newBucket = actualBar != lastTimelineBar || beatNumber != lastTimelineBeat
                            || bucket != lastTimelineBucket;
        TimelinePoint point;
        point.bar = actualBar;
        point.beat = beatNumber;
        point.percent = bucket;
        point.numerator = numerator;
        point.denominator = denominator;
        point.bpm = bpm;

        const auto sampleRate = currentSampleRate.load(std::memory_order_relaxed);
        for (size_t band = 0; band < frequencyBandCount; ++band)
        {
            const auto low = frequencyBandEdges[band];
            const auto high = band + 1 == frequencyBandCount
                ? sampleRate * 0.5 : frequencyBandEdges[band + 1];
            const auto peak = analysis::findBandPeak(averagedSpectrum.data(), sampleRate, low, high);
            point.frequencies[band] = peak.valid ? peak.frequency : 0.0;
            point.magnitudes[band] = peak.valid ? peak.magnitude : 0.0f;
        }

        if (!newBucket)
        {
            const auto total = timelineWriteCount.load(std::memory_order_relaxed);
            if (total > 0)
            {
                const auto& previous = timelinePoints[static_cast<size_t>((total - 1) % maxTimelinePoints)];
                for (size_t band = 0; band < frequencyBandCount; ++band)
                {
                    const auto previousMagnitude = previous.magnitudes[band].load(std::memory_order_relaxed);
                    if (previousMagnitude > point.magnitudes[band])
                    {
                        point.magnitudes[band] = previousMagnitude;
                        point.frequencies[band] = previous.frequencies[band].load(std::memory_order_relaxed);
                    }
                }
            }
        }
        storeTimelinePoint(point, newBucket);
        if (newBucket)
        {
            lastTimelineBar.store(actualBar, std::memory_order_relaxed);
            lastTimelineBeat.store(beatNumber, std::memory_order_relaxed);
            lastTimelineBucket.store(bucket, std::memory_order_relaxed);
        }
    }

    // Capture one smoothed spectrum frame without blocking the audio thread.
    // The audio thread is the only writer of these accumulators, so plain
    // load/store pairs are enough (no compare-and-swap loops). A clear requested
    // by the UI thread in the middle of this loop is repeated by the audio thread
    // at the start of the next block (historyClearPending), so no stale value survives.
    if (historyRecording.load(std::memory_order_relaxed))
    {
        for (int bin = 0; bin < spectrumBins; ++bin)
        {
            const auto index = static_cast<size_t>(bin);
            const auto value = averagedSpectrum[index];

            historySums[index].store(historySums[index].load(std::memory_order_relaxed) + value,
                                     std::memory_order_relaxed);
            if (value > historyMaximums[index].load(std::memory_order_relaxed))
                historyMaximums[index].store(value, std::memory_order_relaxed);
        }
        historyFrameCount.fetch_add(1, std::memory_order_relaxed);
    }
}

void CamiloSpectrumAnalyzerAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                          juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    blockCount.fetch_add(1, std::memory_order_relaxed);
    lastBlockMilliseconds.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed);
    if (historyClearPending.exchange(false, std::memory_order_acquire))
        resetHistoryData();
    const auto inputChannels = getTotalNumInputChannels();
    const auto outputChannels = getTotalNumOutputChannels();

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    const auto availableChannels = juce::jmin(inputChannels, buffer.getNumChannels());
    const auto* left = availableChannels > 0 ? buffer.getReadPointer(0) : nullptr;
    const auto* right = availableChannels > 1 ? buffer.getReadPointer(1) : left;

    bool musicalPositionValid = false;
    double blockPpq = 0.0, barStartPpq = 0.0, bpm = 0.0;
    int barNumber = 1, numerator = 4, denominator = 4;
    if (auto* host = getPlayHead())
    {
        if (const auto position = host->getPosition())
        {
            // Hosts are trusted to send sane values, but a NaN, an infinity or a
            // zero time signature must never reach integer casts or divisions.
            if (const auto ppq = position->getPpqPosition())
            {
                if (std::isfinite(*ppq) && std::abs(*ppq) < 1.0e9)
                {
                    blockPpq = *ppq;
                    musicalPositionValid = true;
                }
            }
            if (const auto tempo = position->getBpm())
                bpm = std::isfinite(*tempo) && *tempo > 0.0 && *tempo < 1.0e5 ? *tempo : 0.0;
            if (const auto signature = position->getTimeSignature())
            {
                numerator = juce::jlimit(1, 64, signature->numerator);
                denominator = juce::jlimit(1, 64, signature->denominator);
            }
            const auto barCount = position->getBarCount();
            const auto barLength = static_cast<double>(numerator) * 4.0 / static_cast<double>(denominator);
            if (const auto barStart = position->getPpqPositionOfLastBarStart())
                barStartPpq = std::isfinite(*barStart) ? *barStart : std::floor(blockPpq / barLength) * barLength;
            else
                barStartPpq = std::floor(blockPpq / barLength) * barLength;
            if (barCount && *barCount >= 0 && *barCount < 1000000000)
                barNumber = static_cast<int>(*barCount) + 1;
            else
                barNumber = clampToInt(std::floor(blockPpq / barLength)) + 1;
        }
    }

    int samplesProcessed = 0;
    std::uint64_t replacedSamples = 0;
    const auto sampleRate = currentSampleRate.load(std::memory_order_relaxed);
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        // The audio itself is never modified; only the copy used for analysis is cleaned.
        leftFifo[static_cast<size_t>(fifoIndex)] = left != nullptr ? sanitiseSample(left[sample], replacedSamples) : 0.0f;
        rightFifo[static_cast<size_t>(fifoIndex)] = right != nullptr
            ? (right == left ? leftFifo[static_cast<size_t>(fifoIndex)] : sanitiseSample(right[sample], replacedSamples))
            : 0.0f;
        ++fifoIndex;
        ++samplesProcessed;

        if (fifoIndex == fftSize)
        {
            const auto centreSample = samplesProcessed - fftSize / 2;
            const auto framePpq = musicalPositionValid && bpm > 0.0 && sampleRate > 0.0
                ? blockPpq + (static_cast<double>(centreSample) / sampleRate) * (bpm / 60.0)
                : blockPpq;
            analyseFrame(framePpq, barNumber, barStartPpq, numerator, denominator,
                         bpm, musicalPositionValid && bpm > 0.0);

            // 75 percent overlap: retain the most recent three quarters.
            std::move(leftFifo.begin() + hopSize, leftFifo.end(), leftFifo.begin());
            std::move(rightFifo.begin() + hopSize, rightFifo.end(), rightFifo.begin());
            fifoIndex = fftSize - hopSize;
        }
    }

    if (replacedSamples > 0)
        sanitisedSampleCount.fetch_add(replacedSamples, std::memory_order_relaxed);
}

bool CamiloSpectrumAnalyzerAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto& input = layouts.getMainInputChannelSet();
    const auto& output = layouts.getMainOutputChannelSet();
    return input == output
        && (input == juce::AudioChannelSet::stereo() || input == juce::AudioChannelSet::mono());
}

void CamiloSpectrumAnalyzerAudioProcessor::getStateInformation(juce::MemoryBlock& destination)
{
    juce::XmlElement xml("CamiloSpectrumAnalyzer");
    xml.setAttribute("version", 1);
    xml.setAttribute("timelineResolution", getTimelineResolutionPercent());
    xml.setAttribute("customFrequency", getCustomFrequency());
    xml.setAttribute("middleCOctave", getMiddleCOctave());
    copyXmlToBinary(xml, destination);
}

void CamiloSpectrumAnalyzerAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName("CamiloSpectrumAnalyzer"))
        return;

    setTimelineResolutionPercent(xml->getIntAttribute("timelineResolution", 10));
    const auto frequency = xml->getDoubleAttribute("customFrequency", 1000.0);
    setCustomFrequency(frequency > 0.0 ? frequency : 1000.0);
    setMiddleCOctave(xml->getIntAttribute("middleCOctave", 4));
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
