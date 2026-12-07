#pragma once
#include <JuceHeader.h>
#include <array>

// Pure spectrum-analysis helpers shared by the audio processor (timeline) and
// the editor (readouts). They only read a spectrum, so they can be unit-tested
// without a host. Spectra hold linear *peak amplitudes* (a sine of amplitude 1
// reads 1.0, i.e. 0 dBFS) whatever the FFT size, so values from FFTs of
// different sizes can be compared directly.
namespace analysis
{
constexpr float silenceFloor = 1.0e-10f; // amplitude, -200 dBFS
constexpr double minimumPeakSeparationInBins = 4.0;
// Peaks weaker than this (relative to the strongest) are not listed: it hides
// the Hann window side lobes of a single tone (about -48 dB from 4.5 bins away).
constexpr double topPeakRelativeFloorDb = -45.0;
constexpr double lowestAnalysisHz = 20.0;

// A read-only view of one spectrum: bins = fftSize / 2 + 1 values from 0 Hz to Nyquist.
struct SpectrumView
{
    const float* data = nullptr;
    int bins = 0;
    double sampleRate = 0.0;

    int lastBin() const noexcept { return bins - 1; }
    int fftSize() const noexcept { return 2 * (bins - 1); }
    double binWidth() const noexcept { return bins > 1 ? sampleRate / static_cast<double> (fftSize()) : 0.0; }
    bool isValid() const noexcept { return data != nullptr && bins > 16 && sampleRate > 0.0; }
};

struct SpectralPeak
{
    double frequency = 0.0;
    float magnitude = 0.0f; // peak amplitude corrected for scalloping loss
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
    // Another fundamental one octave away scored almost as well: the octave is uncertain.
    double alternativeFrequency = 0.0;
    bool valid = false;
};

struct NoteInfo
{
    juce::String name;
    int midiNote = 0;
    int cents = 0;
};

inline float magnitudeToDb (float amplitude)
{
    return juce::Decibels::gainToDecibels (amplitude, -120.0f);
}

// Three-point parabolic interpolation in the log-magnitude domain gives the
// frequency offset of a local maximum; dividing the centre bin by the Hann
// response at that offset removes the scalloping loss (up to 1.4 dB).
SpectralPeak interpolatePeak (const SpectrumView& spectrum, int bin);

// Strongest local maximum between lowHz and highHz. A monotonic slope (the skirt
// of a peak that belongs to a neighbouring band) is not reported as a peak.
SpectralPeak findBandPeak (const SpectrumView& spectrum, double lowHz, double highHz);

std::array<SpectralPeak, 10> findTopPeaks (const SpectrumView& spectrum);

// Amplitude at an arbitrary frequency (quadratic interpolation in log domain).
float magnitudeAtFrequency (const SpectrumView& spectrum, double frequency);

FundamentalEstimate estimateFundamental (const SpectrumView& spectrum);

// middleCOctave: 4 for the MIDI/scientific convention (C4 = 261.63 Hz), 3 for Yamaha.
NoteInfo describeNote (double frequency, int middleCOctave);
}
