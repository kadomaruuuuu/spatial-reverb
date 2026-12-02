#pragma once

#include "spatial/Fft.h"
#include "spatial/FrequencyBands.h"
#include "spatial/ImageSourceEngine.h"
#include "spatial/IrTimeFrame.h"

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace spatial
{

// Turns image sources into the direct sound and early reflection IR
// (docs/acoustic-model.md 5.2). Mono; the left and right weights are added
// in Step 5.

// Supported sample rates. Others are clamped (NaN becomes the minimum).
inline constexpr double minSampleRateHz = 8000.0;
inline constexpr double maxSampleRateHz = 384000.0;

[[nodiscard]] double clampSampleRate (double sampleRateHz) noexcept;

// Length N of the two parts of a reflection FIR (the minimum-phase part and
// the fractional delay): an even number close to 256 * fs / 48000 (about
// 5.33 ms), at least 2. The FIR itself has up to 2N - 1 taps.
[[nodiscard]] std::size_t reflectionFilterLength (double sampleRateHz) noexcept;

// The FIR of one reflection: taps[k] is added to the IR sample
// firstSample + k.
struct ReflectionFilter
{
    std::ptrdiff_t firstSample = 0;
    std::vector<double> taps;
};

// Designs reflection FIRs for one sample rate (docs/acoustic-model.md 5.2).
// With N = reflectionFilterLength and an FFT of size M (the power of two
// >= 4N), a reflection with band amplitudes a_b at the sample position
// p = n0 + frac (n0 = floor(p)) becomes the convolution of two parts:
//
// The minimum-phase part, with the magnitude A(f) = sum_b a_b W_b(f)
// (BandSplit.h) at f = m fs / M, by the real cepstrum:
// 1. c = inverse FFT of log max(A(f), floor * max A);
// 2. fold c onto the positive quefrencies: c[0], 2 c[1..M/2-1], c[M/2],
//    0 above;
// 3. the FFT of that, exp, then the inverse FFT;
// 4. cut to the first N samples; the second half is tapered with a half
//    cosine: w(k) = (1 + cos(pi (k - N/2) / (N/2))) / 2 for k >= N/2.
// If all a_b are equal, A(f) is flat and this part is the single tap a_0.
//
// The fractional delay: a sinc centred on D = N/2 - 1 + frac, times a Hann
// window centred on D: h[j] = sinc(j - D) (1 + cos(2 pi (j - D) / N)) / 2
// for j = 0..N-1.
//
// Tap k of the convolution lands on the sample n0 - N/2 + 1 + k. Two cases
// are exact shortcuts: a flat A(f) gives a_0 times the fractional delay (N
// taps), and frac = 0 gives the minimum-phase part starting on the sample
// n0 (N taps). The design is the same for every position, so the FIR
// changes continuously with p. Only the fractional delay reaches before the
// arrival (at most N/2 - 1 samples, and not at all when frac = 0).
class ReflectionFilterDesigner
{
public:
    // A(f) is kept at or above this fraction of its largest value
    // (-120 dB), so that log A(f) is finite.
    static constexpr double minimumPhaseFloor = 1e-6;

    explicit ReflectionFilterDesigner (double sampleRateHz);

    [[nodiscard]] double sampleRateHz() const noexcept { return rate; }
    [[nodiscard]] std::size_t filterLength() const noexcept { return taps; }
    [[nodiscard]] std::size_t fftSize() const noexcept { return fft.size(); }

    // Empty if the position is not finite.
    [[nodiscard]] ReflectionFilter design (const SimulationBands& amplitude, double positionSamples) const;

private:
    // A(f) at f = bin fs / M, for bin <= M/2.
    [[nodiscard]] double magnitude (const SimulationBands& amplitude, std::size_t bin) const noexcept;

    // The minimum-phase part in work[0..N-1] (steps 1 to 4), the rest 0.
    void minimumPhasePart (const SimulationBands& amplitude, std::vector<std::complex<double>>& work) const;

    double rate;
    std::size_t taps;
    Fft fft;
    std::vector<SimulationBands> bandWeights; // W_b(m fs / M) for m = 0..M/2
};

struct ReflectionRenderSettings
{
    double sampleRateHz = 48000.0;
    IrTimeFrame timeFrame;

    // Orders to render: 0..0 for the direct sound, 1..N_ism for the early
    // reflections.
    int minOrder = 1;
    int maxOrder = ImageSourceSettings::maxOrderLimit;
};

// Length of the fade-out at the end of the IR (acoustic-model.md 5.5).
inline constexpr double irFadeOutSeconds = 0.02;

// The IR of the images whose order is in the range, at the settings' sample
// rate and time frame: sample n is at the emission time origin + n / fs.
// Each image becomes ReflectionFilterDesigner::design. Taps before sample 0
// (the part of the fractional delay that reaches before the origin) or at or
// after the end of the frame (T_ir) are dropped. The last 20 ms before T_ir are
// faded out with a half cosine.
// The result ends at the last non-zero sample (empty if there is none).
[[nodiscard]] std::vector<float> renderReflections (std::span<const ImageSource> images, const ReflectionRenderSettings& settings);

} // namespace spatial
