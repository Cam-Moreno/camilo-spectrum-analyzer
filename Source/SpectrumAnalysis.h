#pragma once
#include <JuceHeader.h>
#include <array>

// Pure spectrum-analysis helpers shared by the audio processor (timeline) and
// the editor (readouts). They only read a magnitude spectrum of spectrumBins
// values, so they can be unit-tested without a host.
namespace analysis
{
constexpr int fftOrder = 15;
constexpr int fftSize = 1 << fftOrder;
constexpr int spectrumBins = fftSize / 2 + 1;
constexpr int lastBin = spectrumBins - 1;

constexpr float silenceFloor = 1.0e-9f;
constexpr double minimumPeakSeparationInBins = 4.0;
// Peaks weaker than this (relative to the strongest) are not listed: it hides
// the Hann window side lobes of a single tone (about -48 dB from 4.5 bins away).
constexpr double topPeakRelativeFloorDb = -45.0;
constexpr double lowestAnalysisHz = 20.0;

struct SpectralPeak
{
    double frequency = 0.0;
    float magnitude = 0.0f; // peak magnitude corrected for scalloping loss
    bool valid = false;
};

struct FundamentalEstimate
{
    double frequency = 0.0;
    float fundamentalMagnitude = 0.0f; // 0 when the fundamental itself is absent
    double score = 0.0;
    int harmonicsFound = 0;
    int harmonicsExpected = 0;
    bool fundamentalPresent = false;
    bool valid = false;
};

struct NoteInfo
{
    juce::String name;
    int midiNote = 0;
    int cents = 0;
};

inline double binWidthFor (double sampleRate) { return sampleRate / static_cast<double> (fftSize); }

// Unnormalised FFT magnitude of a sine windowed with a non-normalised Hann window
// (coherent gain 0.5) -> peak amplitude: magnitude = amplitude * N / 4.
inline float magnitudeToAmplitude (float magnitude) { return 4.0f * magnitude / static_cast<float> (fftSize); }

inline float magnitudeToDb (float magnitude)
{
    return juce::Decibels::gainToDecibels (magnitudeToAmplitude (magnitude), -120.0f);
}

// Three-point parabolic interpolation in the log-magnitude domain gives the
// frequency offset of a local maximum; dividing the centre bin by the Hann
// response at that offset removes the scalloping loss (up to 1.4 dB).
SpectralPeak interpolatePeak (const float* spectrum, int bin, double binWidth);

// Strongest local maximum between lowHz and highHz. A monotonic slope (the skirt
// of a peak that belongs to a neighbouring band) is not reported as a peak.
SpectralPeak findBandPeak (const float* spectrum, double sampleRate, double lowHz, double highHz);

std::array<SpectralPeak, 10> findTopPeaks (const float* spectrum, double sampleRate);

// Magnitude at an arbitrary frequency (quadratic interpolation in log domain).
float magnitudeAtFrequency (const float* spectrum, double sampleRate, double frequency);

FundamentalEstimate estimateFundamental (const float* spectrum, double sampleRate);

// middleCOctave: 4 for the MIDI/scientific convention (C4 = 261.63 Hz), 3 for Yamaha.
NoteInfo describeNote (double frequency, int middleCOctave);
}
