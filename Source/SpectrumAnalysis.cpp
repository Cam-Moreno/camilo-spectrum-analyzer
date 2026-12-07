#include "SpectrumAnalysis.h"
#include "Utf8.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace analysis
{
namespace
{
// A local maximum is a Hann side lobe (not a component of the signal) when a
// clearly stronger bin sits within 5 bins of it: the first side lobes of a
// Hann-windowed tone are 31 dB, 41 dB, 48 dB ... below the main peak.
// Main-lobe response of the Hann window (1 at the bin centre, 0.849 half a bin away).
double hannResponse (double offsetInBins)
{
    const auto x = 3.14159265358979323846 * offsetInBins;
    if (std::abs (x) < 1.0e-9)
        return 1.0;
    return std::sin (x) / (x * (1.0 - offsetInBins * offsetInBins));
}

bool isMaskedBySidelobe (const float* spectrum, int lastBin, int bin)
{
    const auto limit = spectrum[bin] * 10.0f; // 20 dB
    for (int distance = 1; distance <= 5; ++distance)
    {
        if (bin - distance >= 0 && spectrum[bin - distance] > limit)
            return true;
        if (bin + distance <= lastBin && spectrum[bin + distance] > limit)
            return true;
    }
    return false;
}
}

SpectralPeak interpolatePeak (const SpectrumView& view, int bin)
{
    const auto* spectrum = view.data;
    const auto lastBin = view.lastBin();
    const auto binWidth = view.binWidth();
    const auto centre = spectrum[bin];
    double offset = 0.0;
    double peakMagnitude = centre;

    if (bin > 0 && bin < lastBin)
    {
        const auto left   = std::log (std::max (static_cast<double> (spectrum[bin - 1]), 1.0e-20));
        const auto middle = std::log (std::max (static_cast<double> (centre), 1.0e-20));
        const auto right  = std::log (std::max (static_cast<double> (spectrum[bin + 1]), 1.0e-20));
        const auto curvature = left - 2.0 * middle + right;

        if (curvature < -1.0e-12) // concave: a genuine maximum
        {
            offset = juce::jlimit (-0.5, 0.5, 0.5 * (left - right) / curvature);
            // The estimated offset is accurate to a few hundredths of a bin, so the
            // exact window response removes the scalloping loss better than the
            // parabola's own peak height.
            peakMagnitude = static_cast<double> (centre) / hannResponse (offset);
        }
    }

    return { (static_cast<double> (bin) + offset) * binWidth, static_cast<float> (peakMagnitude), true };
}

SpectralPeak findBandPeak (const SpectrumView& view, double lowHz, double highHz)
{
    if (! view.isValid())
        return {};

    const auto* spectrum = view.data;
    const auto lastBin = view.lastBin();
    const auto effectiveHigh = std::min (highHz, view.sampleRate * 0.5);
    if (effectiveHigh <= lowHz)
        return {};

    const auto binWidth = view.binWidth();
    const auto first = juce::jlimit (1, lastBin, static_cast<int> (std::ceil (lowHz / binWidth)));
    const auto last  = juce::jlimit (1, lastBin, static_cast<int> (std::floor (effectiveHigh / binWidth)));

    int bestBin = -1;
    float bestMagnitude = silenceFloor;

    for (int bin = first; bin <= last; ++bin)
    {
        const auto centre = spectrum[bin];
        if (centre <= bestMagnitude)
            continue;

        const auto right = bin < lastBin ? spectrum[bin + 1] : 0.0f;
        if (centre < spectrum[bin - 1] || centre <= right || isMaskedBySidelobe (spectrum, lastBin, bin))
            continue;

        bestMagnitude = centre;
        bestBin = bin;
    }

    if (bestBin < 0)
        return {};

    return interpolatePeak (view, bestBin);
}

std::array<SpectralPeak, 10> findTopPeaks (const SpectrumView& view)
{
    std::array<SpectralPeak, 10> result {};
    if (! view.isValid())
        return result;

    const auto* spectrum = view.data;
    const auto lastBin = view.lastBin();
    const auto binWidth = view.binWidth();
    const auto firstBin = std::max (2, static_cast<int> (std::ceil (lowestAnalysisHz / binWidth)));

    std::vector<SpectralPeak> candidates;
    candidates.reserve (2048);

    for (int bin = firstBin; bin < lastBin; ++bin)
    {
        const auto centre = spectrum[bin];
        if (centre < silenceFloor || centre < spectrum[bin - 1] || centre <= spectrum[bin + 1]
            || isMaskedBySidelobe (spectrum, lastBin, bin))
            continue;

        candidates.push_back (interpolatePeak (view, bin));
    }

    if (candidates.empty())
        return result;

    std::sort (candidates.begin(), candidates.end(),
               [] (const SpectralPeak& a, const SpectralPeak& b) { return a.magnitude > b.magnitude; });

    const auto relativeFloor = candidates.front().magnitude
                             * static_cast<float> (std::pow (10.0, topPeakRelativeFloorDb / 20.0));

    size_t accepted = 0;
    for (const auto& candidate : candidates)
    {
        if (accepted >= result.size() || candidate.magnitude < relativeFloor)
            break;

        bool tooClose = false;
        for (size_t j = 0; j < accepted; ++j)
        {
            if (std::abs (candidate.frequency - result[j].frequency) < minimumPeakSeparationInBins * binWidth)
            {
                tooClose = true;
                break;
            }
        }

        if (! tooClose)
            result[accepted++] = candidate;
    }

    return result;
}

float magnitudeAtFrequency (const SpectrumView& view, double frequency)
{
    if (! view.isValid() || frequency <= 0.0)
        return 0.0f;

    const auto* spectrum = view.data;
    const auto lastBin = view.lastBin();
    const auto position = frequency / view.binWidth();
    const auto nearest = juce::jlimit (1, lastBin - 1, static_cast<int> (std::lround (position)));
    const auto x = position - static_cast<double> (nearest);

    const auto a = std::log (std::max (static_cast<double> (spectrum[nearest - 1]), 1.0e-20));
    const auto b = std::log (std::max (static_cast<double> (spectrum[nearest]),     1.0e-20));
    const auto c = std::log (std::max (static_cast<double> (spectrum[nearest + 1]), 1.0e-20));

    const auto logMagnitude = b + 0.5 * (c - a) * x + 0.5 * (a - 2.0 * b + c) * x * x;
    return static_cast<float> (std::exp (logMagnitude));
}

FundamentalEstimate estimateFundamental (const SpectrumView& view)
{
    FundamentalEstimate result;
    if (! view.isValid())
        return result;

    const auto* spectrum = view.data;
    const auto lastBin = view.lastBin();
    const auto sampleRate = view.sampleRate;

    constexpr double minFundamental = 40.0;
    constexpr double maxFundamental = 1500.0;
    constexpr int maxHarmonics = 10;

    const auto binWidth = view.binWidth();
    const auto nyquist = sampleRate * 0.5;
    const auto peakFirstBin = juce::jlimit (2, lastBin - 2, static_cast<int> (std::ceil (minFundamental * 0.5 / binWidth)));
    const auto peakLastBin  = juce::jlimit (peakFirstBin + 1, lastBin - 1,
                                            static_cast<int> (std::floor (nyquist * 0.98 / binWidth)));

    // Noise floor: median magnitude between 40 Hz and 8 kHz.
    const auto noiseFirst = juce::jlimit (1, lastBin, static_cast<int> (std::ceil (minFundamental / binWidth)));
    const auto noiseLast  = juce::jlimit (noiseFirst + 1, lastBin,
                                          static_cast<int> (std::floor (std::min (8000.0, nyquist) / binWidth)));
    std::vector<float> region (spectrum + noiseFirst, spectrum + noiseLast + 1);
    std::nth_element (region.begin(), region.begin() + static_cast<std::ptrdiff_t> (region.size() / 2), region.end());
    const auto median = region[region.size() / 2];

    float strongest = 0.0f;
    for (int bin = peakFirstBin; bin <= peakLastBin; ++bin)
        strongest = std::max (strongest, spectrum[bin]);

    if (strongest <= silenceFloor)
        return result;

    // A peak must stand clearly above the noise floor and not be more than
    // 50 dB below the strongest component. White noise produces no peaks.
    const auto threshold = std::max ({ 8.0f * median, strongest * 0.00316228f, silenceFloor });

    std::vector<SpectralPeak> peaks;
    for (int bin = peakFirstBin; bin <= peakLastBin; ++bin)
    {
        const auto centre = spectrum[bin];
        if (centre >= threshold && centre >= spectrum[bin - 1] && centre > spectrum[bin + 1]
            && ! isMaskedBySidelobe (spectrum, lastBin, bin))
            peaks.push_back (interpolatePeak (view, bin));
    }

    if (peaks.empty())
        return result;

    std::sort (peaks.begin(), peaks.end(),
               [] (const SpectralPeak& a, const SpectralPeak& b) { return a.magnitude > b.magnitude; });
    if (peaks.size() > 48)
        peaks.resize (48);

    const auto referenceMagnitude = peaks.front().magnitude;

    struct Candidate
    {
        double frequency = 0.0;
        double score = 0.0;
        int hits = 0;
        int expected = 0;
        bool fundamentalPresent = false;
        float fundamentalMagnitude = 0.0f;
    };

    const auto evaluate = [&] (double f0)
    {
        Candidate candidate;
        candidate.expected = juce::jmin (maxHarmonics, static_cast<int> (std::floor (nyquist * 0.98 / f0)));
        if (candidate.expected < 2)
            return candidate;

        double weightTotal = 0.0, score = 0.0, estimateSum = 0.0, estimateWeight = 0.0;
        for (int harmonic = 1; harmonic <= candidate.expected; ++harmonic)
        {
            const auto weight = 1.0 / std::sqrt (static_cast<double> (harmonic));
            weightTotal += weight;

            const auto target = f0 * harmonic;
            const auto tolerance = std::max (1.5 * binWidth, 0.004 * target);
            const SpectralPeak* match = nullptr;
            for (const auto& peak : peaks)
                if (std::abs (peak.frequency - target) <= tolerance
                    && (match == nullptr || peak.magnitude > match->magnitude))
                    match = &peak;

            if (match == nullptr)
                continue;

            score += weight * std::sqrt (static_cast<double> (match->magnitude / referenceMagnitude));
            ++candidate.hits;
            estimateSum += (match->frequency / harmonic) * match->magnitude * harmonic;
            estimateWeight += static_cast<double> (match->magnitude) * harmonic;

            if (harmonic == 1)
            {
                candidate.fundamentalPresent = true;
                candidate.fundamentalMagnitude = match->magnitude;
            }
        }

        candidate.score = score / weightTotal;
        candidate.frequency = estimateWeight > 0.0 ? estimateSum / estimateWeight : f0;
        return candidate;
    };

    std::vector<Candidate> candidates;
    Candidate best;
    const auto strongestPeaks = std::min<size_t> (peaks.size(), 12);
    for (size_t i = 0; i < strongestPeaks; ++i)
    {
        for (int divisor = 1; divisor <= 6; ++divisor)
        {
            const auto f0 = peaks[i].frequency / divisor;
            if (f0 < minFundamental || f0 > maxFundamental)
                continue;

            const auto candidate = evaluate (f0);
            candidates.push_back (candidate);
            if (candidate.score > best.score * 1.02
                || (candidate.score >= best.score * 0.98 && best.frequency > 0.0
                    && candidate.frequency < best.frequency))
                best = candidate;
        }
    }

    if (best.score < 0.15 || (! best.fundamentalPresent && best.hits < 3))
        return result;

    // Octave ambiguity: a candidate one octave above or below that is nearly as
    // good (within 15 %) means the spectrum alone cannot decide between them.
    double alternative = 0.0;
    double alternativeScore = 0.0;
    for (const auto& candidate : candidates)
    {
        if (candidate.score < best.score * 0.85 || candidate.score > best.score * 1.02)
            continue;
        const auto ratio = candidate.frequency / best.frequency;
        const auto nearOctave = std::abs (ratio - 2.0) < 0.03 || std::abs (ratio - 0.5) < 0.015;
        if (nearOctave && candidate.score > alternativeScore)
        {
            alternative = candidate.frequency;
            alternativeScore = candidate.score;
        }
    }

    result.frequency = best.frequency;
    result.fundamentalMagnitude = best.fundamentalMagnitude;
    result.score = best.score;
    result.harmonicsFound = best.hits;
    result.harmonicsExpected = best.expected;
    result.fundamentalPresent = best.fundamentalPresent;
    result.alternativeFrequency = alternative;
    result.valid = true;
    return result;
}

NoteInfo describeNote (double frequency, int middleCOctave)
{
    NoteInfo info;
    if (frequency <= 0.0)
    {
        info.name = "desconocida";
        return info;
    }

    static const char* names[] = { "Do", "Do sostenido", "Re", "Re sostenido", "Mi", "Fa",
                                   "Fa sostenido", "Sol", "Sol sostenido", "La", "La sostenido", "Si" };

    const auto exact = 69.0 + 12.0 * std::log2 (frequency / 440.0);
    info.midiNote = static_cast<int> (std::lround (exact));
    info.cents = static_cast<int> (std::lround ((exact - info.midiNote) * 100.0));

    const auto pitchClass = ((info.midiNote % 12) + 12) % 12;
    const auto octave = static_cast<int> (std::floor (info.midiNote / 12.0)) - 1 + (middleCOctave - 4);
    info.name = juce::String (names[pitchClass]) + " " + juce::String (octave);
    return info;
}
}
