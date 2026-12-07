#pragma once
#include <JuceHeader.h>
#include <memory>
#include <vector>

// Overlapping (75 %) Hann-windowed spectrum analysis of a stereo signal.
//
// Left and right are analysed independently and their power is averaged, which
// avoids the phase cancellation of simply summing the channels. One complex FFT
// does both channels: z = w*L + j*w*R, and the two spectra are separated afterwards.
// The resulting spectrum holds linear peak amplitudes (a sine of amplitude 1 reads 1.0).
//
// prepare() allocates; push(), analyse() and advance() never do, so they are safe
// on the audio thread. All methods must be called from one thread at a time.
class SpectrumAnalyser
{
public:
    // smoothing = 1: each frame stands alone. Smaller values average successive frames
    // exponentially (0.35 = a short average that steadies the peak readouts).
    void prepare (int fftOrder, float smoothingFactor);
    void reset() noexcept;

    bool isPrepared() const noexcept { return size > 0; }
    int getFftSize() const noexcept { return size; }
    int getBins() const noexcept { return size / 2 + 1; }
    int getHopSize() const noexcept { return size / 4; }

    // Adds one (already sanitised) stereo sample. Returns true when a full frame is
    // ready: call analyse() (or advance() to skip it) before pushing more samples.
    bool push (float left, float right) noexcept
    {
        leftFifo[static_cast<size_t> (index)] = left;
        rightFifo[static_cast<size_t> (index)] = right;
        return ++index == size;
    }

    // FFT of the full FIFO, then slide it by one hop. Updates spectrum().
    void analyse() noexcept;
    // Slide the FIFO by one hop without computing the FFT (nobody needs this frame).
    void advance() noexcept;

    const float* spectrum() const noexcept { return averaged.data(); }

private:
    int size = 0;
    int index = 0;
    float smoothing = 1.0f;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    std::vector<float> leftFifo, rightFifo;
    std::vector<juce::dsp::Complex<float>> packedInput, packedOutput;
    std::vector<float> averaged;
};
