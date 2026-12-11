#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "DiagnosticLog.h"
#include <cmath>
#include <algorithm>
#include <limits>

namespace
{
constexpr double balancedWindowSeconds = 0.186;
constexpr double timeDetailWindowSeconds = 0.093;
}

CamiloSpectrumAnalyzerAudioProcessor::CamiloSpectrumAnalyzerAudioProcessor()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto& value : magnitudes)
        value.store(0.0f, std::memory_order_relaxed);
    clearHistory();
}

int CamiloSpectrumAnalyzerAudioProcessor::chooseFftOrder(double sampleRate) noexcept
{
    if (!(sampleRate > 0.0))
        return 15;
    return juce::jlimit(minimumFftOrder, maximumFftOrder,
                        juce::roundToInt(std::log2(sampleRate / 1.4)));
}

int CamiloSpectrumAnalyzerAudioProcessor::fftOrderForDuration(double sampleRate, double seconds) noexcept
{
    if (!(sampleRate > 0.0))
        return 13;
    return juce::jlimit(10, maximumFftOrder, juce::roundToInt(std::log2(sampleRate * seconds)));
}

void CamiloSpectrumAnalyzerAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    // The host may call prepareToPlay again (block size change, transport or
    // graph changes). The capture is only discarded when the bin width changes.
    const auto order = chooseFftOrder(sampleRate);
    const auto changed = std::abs(currentSampleRate.load(std::memory_order_relaxed) - sampleRate) > 0.5
                      || currentFftOrder.load(std::memory_order_relaxed) != order;

    liveAnalyser.prepare(order, 0.35f);
    // The timeline windows are never longer than the live one; no smoothing, so each
    // reading belongs to its own short stretch of time.
    timelineAnalysers[0].prepare(std::min(order, fftOrderForDuration(sampleRate, balancedWindowSeconds)), 1.0f);
    timelineAnalysers[1].prepare(std::min(order, fftOrderForDuration(sampleRate, timeDetailWindowSeconds)), 1.0f);
    activeTimelineWindow = timelineWindow.load(std::memory_order_relaxed);

    currentSampleRate.store(sampleRate, std::memory_order_relaxed);
    currentFftOrder.store(order, std::memory_order_relaxed);
    lastBlockSize.store(samplesPerBlock, std::memory_order_relaxed);

    const auto clearUpTo = changed ? maximumSpectrumBins : getSpectrumBins();
    for (int bin = 0; bin < clearUpTo; ++bin)
        magnitudes[static_cast<size_t>(bin)].store(0.0f, std::memory_order_relaxed);
    if (changed)
    {
        for (int bin = 0; bin < maximumSpectrumBins; ++bin)
        {
            historySums[static_cast<size_t>(bin)].store(0.0f, std::memory_order_relaxed);
            historyMaximums[static_cast<size_t>(bin)].store(0.0f, std::memory_order_relaxed);
        }
        clearHistory();
    }

    diagnostics::log("prepareToPlay: " + juce::String(sampleRate, 0) + " Hz, bloque de "
                     + juce::String(samplesPerBlock) + " muestras, FFT de " + juce::String(1 << order)
                     + " puntos (" + juce::String(sampleRate / static_cast<double>(1 << order), 2)
                     + " Hz por bin)" + (changed ? ", historial descartado" : ""));
}

void CamiloSpectrumAnalyzerAudioProcessor::resetHistoryData() noexcept
{
    const auto bins = getSpectrumBins();
    for (int bin = 0; bin < bins; ++bin)
    {
        historySums[static_cast<size_t>(bin)].store(0.0f, std::memory_order_relaxed);
        historyMaximums[static_cast<size_t>(bin)].store(0.0f, std::memory_order_relaxed);
    }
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

void CamiloSpectrumAnalyzerAudioProcessor::setTimelineWindow(int window) noexcept
{
    timelineWindow.store(juce::jlimit(0, 2, window), std::memory_order_relaxed);
}

void CamiloSpectrumAnalyzerAudioProcessor::setUiScalePercent(int percent) noexcept
{
    const auto valid = percent >= 175 ? 200 : percent >= 138 ? 150 : percent >= 112 ? 125 : 100;
    uiScalePercent.store(valid, std::memory_order_relaxed);
}

double CamiloSpectrumAnalyzerAudioProcessor::getTimelineWindowMilliseconds(int window) const noexcept
{
    const auto sampleRate = currentSampleRate.load(std::memory_order_relaxed);
    const auto liveOrder = currentFftOrder.load(std::memory_order_relaxed);
    const auto order = window == balanced ? std::min(liveOrder, fftOrderForDuration(sampleRate, balancedWindowSeconds))
                     : window == timeDetail ? std::min(liveOrder, fftOrderForDuration(sampleRate, timeDetailWindowSeconds))
                     : liveOrder;
    return 1000.0 * static_cast<double>(1 << order) / std::max(1.0, sampleRate);
}

double CamiloSpectrumAnalyzerAudioProcessor::getTimelineBinWidth(int window) const noexcept
{
    const auto sampleRate = currentSampleRate.load(std::memory_order_relaxed);
    return sampleRate / (getTimelineWindowMilliseconds(window) * 0.001 * std::max(1.0, sampleRate));
}

float CamiloSpectrumAnalyzerAudioProcessor::getHistoryAverageMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= getSpectrumBins())
        return 0.0f;
    const auto frames = historyFrameCount.load(std::memory_order_relaxed);
    if (frames == 0)
        return 0.0f;
    return historySums[static_cast<size_t>(bin)].load(std::memory_order_relaxed)
         / static_cast<float>(frames);
}

float CamiloSpectrumAnalyzerAudioProcessor::getHistoryMaximumMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= getSpectrumBins())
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
    slot.windowMilliseconds.store(point.windowMilliseconds, std::memory_order_relaxed);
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
    destination.windowMilliseconds = slot.windowMilliseconds.load(std::memory_order_relaxed);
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

void CamiloSpectrumAnalyzerAudioProcessor::publishLiveFrame() noexcept
{
    const auto bins = liveAnalyser.getBins();
    const auto* spectrum = liveAnalyser.spectrum();
    for (int bin = 0; bin < bins; ++bin)
        magnitudes[static_cast<size_t>(bin)].store(spectrum[bin], std::memory_order_relaxed);

    // Capture one spectrum frame without blocking the audio thread.
    // The audio thread is the only writer of these accumulators, so plain
    // load/store pairs are enough (no compare-and-swap loops). A clear requested
    // by the UI thread in the middle of this loop is repeated by the audio thread
    // at the start of the next block (historyClearPending), so no stale value survives.
    if (historyRecording.load(std::memory_order_relaxed))
    {
        for (int bin = 0; bin < bins; ++bin)
        {
            const auto index = static_cast<size_t>(bin);
            const auto value = spectrum[bin];

            historySums[index].store(historySums[index].load(std::memory_order_relaxed) + value,
                                     std::memory_order_relaxed);
            if (value > historyMaximums[index].load(std::memory_order_relaxed))
                historyMaximums[index].store(value, std::memory_order_relaxed);
        }
        historyFrameCount.fetch_add(1, std::memory_order_relaxed);
    }
}

void CamiloSpectrumAnalyzerAudioProcessor::recordTimelinePoint(const analysis::SpectrumView& spectrum,
                                                                 int windowMilliseconds,
                                                                 double ppqPosition,
                                                                 const HostPosition& host) noexcept
{
    if (!host.valid || ppqPosition < 0.0)
        return;

    const auto beatLength = 4.0 / static_cast<double>(host.denominator);
    const auto barLength = beatLength * static_cast<double>(host.numerator);
    const auto relativePpq = ppqPosition - host.barStartPpq;
    const auto barsFromStart = clampToInt(std::floor(relativePpq / barLength));
    const auto actualBar = juce::jmax(1, host.barNumber + barsFromStart);
    const auto withinBar = relativePpq - static_cast<double>(barsFromStart) * barLength;
    const auto beatOffset = juce::jlimit(0, host.numerator - 1,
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
    point.numerator = host.numerator;
    point.denominator = host.denominator;
    point.bpm = host.bpm;
    point.windowMilliseconds = windowMilliseconds;

    for (size_t band = 0; band < frequencyBandCount; ++band)
    {
        const auto low = frequencyBandEdges[band];
        const auto high = band + 1 == frequencyBandCount
            ? spectrum.sampleRate * 0.5 : frequencyBandEdges[band + 1];
        const auto peak = analysis::findBandPeak(spectrum, low, high);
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

namespace
{
// Reads the host's musical position. Hosts are trusted to send sane values, but a
// NaN, an infinity or a zero time signature must never reach integer casts or divisions.
// `rejected` is set when the host sent something unusable.
template <typename HostPosition>
HostPosition readHostPosition(juce::AudioPlayHead* playHead, bool& rejected)
{
    HostPosition host;
    if (playHead == nullptr)
        return host;

    const auto position = playHead->getPosition();
    if (!position)
        return host;

    bool ppqOk = false;
    if (const auto ppq = position->getPpqPosition())
    {
        ppqOk = std::isfinite(*ppq) && std::abs(*ppq) < 1.0e9;
        if (ppqOk)
            host.blockPpq = *ppq;
        else
            rejected = true;
    }

    bool bpmOk = false;
    if (const auto tempo = position->getBpm())
    {
        bpmOk = std::isfinite(*tempo) && *tempo > 0.0 && *tempo < 1.0e5;
        if (bpmOk)
            host.bpm = *tempo;
        else
            rejected = true;
    }

    if (const auto signature = position->getTimeSignature())
    {
        host.numerator = juce::jlimit(1, 64, signature->numerator);
        host.denominator = juce::jlimit(1, 64, signature->denominator);
    }

    const auto barLength = static_cast<double>(host.numerator) * 4.0 / static_cast<double>(host.denominator);
    const auto fallbackBarStart = std::floor(host.blockPpq / barLength) * barLength;
    if (const auto barStart = position->getPpqPositionOfLastBarStart())
    {
        if (std::isfinite(*barStart))
            host.barStartPpq = *barStart;
        else
        {
            host.barStartPpq = fallbackBarStart;
            rejected = true;
        }
    }
    else
        host.barStartPpq = fallbackBarStart;

    if (const auto barCount = position->getBarCount(); barCount && *barCount >= 0 && *barCount < 1000000000)
        host.barNumber = static_cast<int>(*barCount) + 1;
    else
        host.barNumber = clampToInt(std::floor(host.blockPpq / barLength)) + 1;

    host.valid = ppqOk && bpmOk;
    return host;
}
}

void CamiloSpectrumAnalyzerAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                                          juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    blockCount.fetch_add(1, std::memory_order_relaxed);
    lastBlockMilliseconds.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed);
    lastBlockSize.store(buffer.getNumSamples(), std::memory_order_relaxed);
    if (historyClearPending.exchange(false, std::memory_order_acquire))
        resetHistoryData();
    const auto inputChannels = getTotalNumInputChannels();
    const auto outputChannels = getTotalNumOutputChannels();

    for (int channel = inputChannels; channel < outputChannels; ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());

    if (!liveAnalyser.isPrepared())
        return; // the host did not call prepareToPlay: pass the audio through untouched

    const auto availableChannels = juce::jmin(inputChannels, buffer.getNumChannels());
    const auto* left = availableChannels > 0 ? buffer.getReadPointer(0) : nullptr;
    const auto* right = availableChannels > 1 ? buffer.getReadPointer(1) : left;

    bool hostDataRejected = false;
    const auto host = readHostPosition<HostPosition>(getPlayHead(), hostDataRejected);
    if (hostDataRejected)
        invalidHostDataCount.fetch_add(1, std::memory_order_relaxed);
    musicalPositionAvailable.store(host.valid, std::memory_order_relaxed);

    const auto sampleRate = currentSampleRate.load(std::memory_order_relaxed);
    const auto windowChoice = timelineWindow.load(std::memory_order_relaxed);
    if (windowChoice != activeTimelineWindow)
    {
        activeTimelineWindow = windowChoice;
        if (windowChoice > 0)
            timelineAnalysers[static_cast<size_t>(windowChoice - 1)].reset();
    }
    SpectrumAnalyser* timelineAnalyser = windowChoice > 0
        ? &timelineAnalysers[static_cast<size_t>(windowChoice - 1)] : nullptr;

    // Where in time (PPQ) the middle of the analysis window lies, for a window of
    // `windowSize` samples that has just been completed `samplesProcessed` samples
    // into this block.
    const auto framePpq = [&](int samplesProcessed, int windowSize)
    {
        const auto centreSample = samplesProcessed - windowSize / 2;
        return host.valid && sampleRate > 0.0
            ? host.blockPpq + (static_cast<double>(centreSample) / sampleRate) * (host.bpm / 60.0)
            : host.blockPpq;
    };

    int samplesProcessed = 0;
    std::uint64_t replacedSamples = 0;
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        // The audio itself is never modified; only the copy used for analysis is cleaned.
        const auto cleanLeft = left != nullptr ? sanitiseSample(left[sample], replacedSamples) : 0.0f;
        const auto cleanRight = right == nullptr ? 0.0f
                              : (right == left ? cleanLeft : sanitiseSample(right[sample], replacedSamples));
        ++samplesProcessed;

        if (liveAnalyser.push(cleanLeft, cleanRight))
        {
            liveAnalyser.analyse();
            publishLiveFrame();

            if (windowChoice == frequencyDetail && historyRecording.load(std::memory_order_relaxed))
                recordTimelinePoint({ liveAnalyser.spectrum(), liveAnalyser.getBins(), sampleRate },
                                    juce::roundToInt(1000.0 * liveAnalyser.getFftSize() / std::max(1.0, sampleRate)),
                                    framePpq(samplesProcessed, liveAnalyser.getFftSize()), host);
        }

        if (timelineAnalyser != nullptr && timelineAnalyser->push(cleanLeft, cleanRight))
        {
            if (historyRecording.load(std::memory_order_relaxed))
            {
                timelineAnalyser->analyse();
                recordTimelinePoint({ timelineAnalyser->spectrum(), timelineAnalyser->getBins(), sampleRate },
                                    juce::roundToInt(1000.0 * timelineAnalyser->getFftSize() / std::max(1.0, sampleRate)),
                                    framePpq(samplesProcessed, timelineAnalyser->getFftSize()), host);
            }
            else
            {
                timelineAnalyser->advance();
            }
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
    xml.setAttribute("timelineWindow", getTimelineWindow());
    xml.setAttribute("conciseReadings", isConciseReadings());
    xml.setAttribute("shortcutProfile", getShortcutProfile());
    xml.setAttribute("uiScale", getUiScalePercent());
    xml.setAttribute("highContrast", isHighContrast());
    xml.setAttribute("lastTab", getLastTab());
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
    setTimelineWindow(xml->getIntAttribute("timelineWindow", 1));
    setConciseReadings(xml->getBoolAttribute("conciseReadings", false));
    setShortcutProfile(xml->getIntAttribute("shortcutProfile", 0));
    setUiScalePercent(xml->getIntAttribute("uiScale", 100));
    setHighContrast(xml->getBoolAttribute("highContrast", false));
    setLastTab(xml->getIntAttribute("lastTab", 0));
}

float CamiloSpectrumAnalyzerAudioProcessor::getMagnitude(int bin) const noexcept
{
    if (bin < 0 || bin >= getSpectrumBins())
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
