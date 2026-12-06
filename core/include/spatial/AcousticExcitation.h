#pragma once

#include "spatial/FdtdGrid.h"
#include "spatial/Vec3.h"

#include <cstddef>
#include <vector>

namespace spatial
{

// The point source of the low-frequency wave simulation
// (docs/acoustic-model.md 8.3, docs/fdtd-numerical-scheme.md 6).
//
// The source strength s(t) is in Pa m: in free field the pressure at distance
// r is s(t - r/c) / r, so s = delta gives the same reference as the geometric
// simulation (amplitude 1 at 1 m). Step n adds
//   (4 pi c^2 dt^2 / V) w_j s^n
// to p^{n+1} of each of the eight cells j around the source, with the
// trilinear weights w_j of FdtdGrid::pointWeights.

// 4 pi c^2 dt^2 / V: the pressure added to p^{n+1} of a cell for s^n = 1 Pa m
// put entirely into that cell.
[[nodiscard]] double pointSourceGain (const FdtdGrid& grid) noexcept;

// Shape of the low-pass pulse.
struct LowPassPulseShape
{
    // Half the pulse length, in periods of the cutoff frequency.
    static constexpr double halfWidthPeriods = 4.0;
    // Kaiser window parameter. With 15 the side lobes are about -145 dB:
    // with the cutoff at 1.2 f_max, the pulse is below -146 dB of its gain at
    // 0 Hz from 2.2 f_max to fs / 2 (8 points per wavelength), and above
    // -1.3 dB up to f_max. LF-Step 1 used 9 (side lobes about -90 dB);
    // LF-Step 3 raised it: the slow components above the top of the
    // excitation arrive after the free-field reference ends, and the
    // division by the excitation's spectrum lifts what they leak into the
    // lowest frequencies, so with 9 the residual direct sound reached
    // -80 dB 13 m away (docs/wave-acoustics-validation.md 5.1).
    static constexpr double kaiserBeta = 15.0;
    // Longest half length accepted, in samples (2^20; the pulse then has at
    // most 2^21 + 1 samples, 16 MiB). It is reached only when the cutoff is
    // a tiny fraction of the sample rate (fs / fc above 2^18), far from any
    // useful request: at the default 8 points per wavelength fs / fc is
    // about 12.
    static constexpr std::size_t maxHalfWidthSamples = std::size_t { 1 } << 20;
};

// A Kaiser-windowed sinc low-pass pulse with unit sum (gain 1 at 0 Hz):
//   g[n] = (2 fc / fs) sinc(2 fc / fs (n - m)) kaiser[n] / sum,  n = 0 .. 2m,
// with m = ceil(halfWidthPeriods fs / fc). Its centre is sample m. Empty when
// a value is not finite or not positive, when cutoffHz >= fs / 2, or when m
// would exceed maxHalfWidthSamples (checked before any conversion to an
// integer, so any finite inputs are safe).
[[nodiscard]] std::vector<double> lowPassPulse (double sampleRateHz, double cutoffHz);

// The second difference of lowPassPulse, kept at full length (2m + 3
// samples): d[n] = g[n] - 2 g[n-1] + g[n-2]. Its sum and the sum of its
// running sums are 0, so it puts no net volume into a closed room and leaves
// no constant pressure (fdtd-numerical-scheme.md 6.4). Its centre is sample
// m + 1. Empty when lowPassPulse is. With the cutoff at 1.2 times the
// maximum frequency it is the excitation of the wave simulation
// (simulateWaveField): the provisional choice of LF-Step 1, kept in LF-Step 3
// with its two zeros at DC and a deeper stop band (acoustic-model.md 8.3).
[[nodiscard]] std::vector<double> differencedLowPassPulse (double sampleRateHz, double cutoffHz);

// A point source on a grid: its position, its eight cells and its signal.
class AcousticExcitation
{
public:
    // signalPaM is s^n for n = 0, 1, ... at the grid's sample rate; it is 0
    // after its end.
    AcousticExcitation (const FdtdGrid& grid, const Vec3& positionM, std::vector<double> signalPaM);

    [[nodiscard]] const Vec3& positionM() const noexcept { return position; }
    [[nodiscard]] const FdtdPointWeights& weights() const noexcept { return cellWeights; }
    [[nodiscard]] double gain() const noexcept { return sourceGain; }
    [[nodiscard]] const std::vector<double>& signal() const noexcept { return samples; }

    // s^n (0 after the end of the signal).
    [[nodiscard]] double value (std::size_t step) const noexcept { return step < samples.size() ? samples[step] : 0.0; }

private:
    Vec3 position;
    FdtdPointWeights cellWeights;
    double sourceGain;
    std::vector<double> samples;
};

} // namespace spatial
