#include "SpectrumAnalyser.h"
#include <algorithm>
#include <cmath>

void SpectrumAnalyser::prepare (int fftOrder, float smoothingFactor)
{
    fftOrder = juce::jlimit (4, 20, fftOrder);
    size = 1 << fftOrder;
    smoothing = juce::jlimit (0.01f, 1.0f, smoothingFactor);
    fft = std::make_unique<juce::dsp::FFT> (fftOrder);

    // Periodic Hann window (coherent gain exactly 0.5), not normalised.
    window.resize (static_cast<size_t> (size));
    for (int n = 0; n < size; ++n)
        window[static_cast<size_t> (n)] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi
                                                                  * static_cast<float> (n) / static_cast<float> (size));

    leftFifo.assign (static_cast<size_t> (size), 0.0f);
    rightFifo.assign (static_cast<size_t> (size), 0.0f);
    packedInput.assign (static_cast<size_t> (size), {});
    packedOutput.assign (static_cast<size_t> (size), {});
    averaged.assign (static_cast<size_t> (getBins()), 0.0f);
    index = 0;
}

void SpectrumAnalyser::reset() noexcept
{
    std::fill (leftFifo.begin(), leftFifo.end(), 0.0f);
    std::fill (rightFifo.begin(), rightFifo.end(), 0.0f);
    std::fill (averaged.begin(), averaged.end(), 0.0f);
    index = 0;
}

void SpectrumAnalyser::advance() noexcept
{
    const auto hop = getHopSize();
    std::move (leftFifo.begin() + hop, leftFifo.end(), leftFifo.begin());
    std::move (rightFifo.begin() + hop, rightFifo.end(), rightFifo.begin());
    index = size - hop;
}

void SpectrumAnalyser::analyse() noexcept
{
    for (size_t n = 0; n < static_cast<size_t> (size); ++n)
        packedInput[n] = { leftFifo[n] * window[n], rightFifo[n] * window[n] };

    fft->perform (packedInput.data(), packedOutput.data(), false);

    // |X| of a sine of amplitude A under this window is A * N / 4.
    const auto scale = 4.0f / static_cast<float> (size);
    for (int bin = 0; bin < getBins(); ++bin)
    {
        const auto a = packedOutput[static_cast<size_t> (bin)];
        const auto b = packedOutput[static_cast<size_t> ((size - bin) % size)];
        // X_left = (a + conj(b)) / 2 ; X_right = (a - conj(b)) / (2j)
        const auto leftReal = 0.5f * (a.real() + b.real());
        const auto leftImag = 0.5f * (a.imag() - b.imag());
        const auto rightReal = 0.5f * (a.imag() + b.imag());
        const auto rightImag = 0.5f * (b.real() - a.real());
        auto amplitude = scale * std::sqrt (0.5f * (leftReal * leftReal + leftImag * leftImag
                                                    + rightReal * rightReal + rightImag * rightImag));
        if (! std::isfinite (amplitude))
            amplitude = 0.0f;

        auto& value = averaged[static_cast<size_t> (bin)];
        value += smoothing * (amplitude - value);
    }

    advance();
}
