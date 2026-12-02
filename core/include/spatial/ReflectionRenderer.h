#pragma once

#include "spatial/Fft.h"
#include "spatial/FrequencyBands.h"
#include "spatial/ImageSourceEngine.h"
#include "spatial/IrTimeFrame.h"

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

// Taps of the FIR of one reflection: an even number close to
// 256 * fs / 48000 (about 5.33 ms), at least 2.
[[nodiscard]] std::size_t reflectionFilterLength (double sampleRateHz) noexcept;

// The FIR of one reflection: taps[k] is added to the IR sample
// firstSample + k.
struct ReflectionFilter
{
    std::ptrdiff_t firstSample = 0;
    std::vector<double> taps;
};

// Designs reflection FIRs for one sample rate. With N taps and an FFT of
// size M (the power of two >= 4N), a reflection with band amplitudes a_b
// centred on the sample position p = n0 + frac (n0 = floor(p)) becomes:
// 1. the magnitude A(f) = sum_b a_b W_b(f) (BandSplit.h), at f = m fs / M;
// 2. times the linear phase exp(-j 2 pi f D / fs), D = N/2 - 1 + frac
//    (the Nyquist bin keeps only its real part);
// 3. the inverse FFT, cut to its first N samples, times a Hann window
//    centred on D: w(x) = (1 + cos(2 pi x / N)) / 2 for |x| < N/2;
// 4. tap k lands on the sample n0 - N/2 + 1 + k.
class ReflectionFilterDesigner
{
public:
    explicit ReflectionFilterDesigner (double sampleRateHz);

    [[nodiscard]] double sampleRateHz() const noexcept { return rate; }
    [[nodiscard]] std::size_t filterLength() const noexcept { return taps; }
    [[nodiscard]] std::size_t fftSize() const noexcept { return fft.size(); }

    [[nodiscard]] ReflectionFilter design (const SimulationBands& amplitude, double positionSamples) const;

private:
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
// Taps before sample 0 or at or after the end of the frame (T_ir) are
// dropped. The last 20 ms before T_ir are faded out with a half cosine.
// The result ends at the last non-zero sample (empty if there is none).
[[nodiscard]] std::vector<float> renderReflections (std::span<const ImageSource> images, const ReflectionRenderSettings& settings);

} // namespace spatial
