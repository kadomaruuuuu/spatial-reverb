#pragma once

#include "spatial/FrequencyBands.h"
#include "spatial/IrChannel.h"
#include "spatial/IrTimeFrame.h"
#include "spatial/RayTracingEngine.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace spatial
{

// The late reverberation IR from the energy histogram
// (docs/acoustic-model.md 5.4, method B):
//
// 1. Carriers: three Poisson pulse trains d_C, d_L, d_R of the IR's length
//    (poissonPulseTrain), independent of each other.
// 2. Band split: each carrier is filtered with the zero-phase band filters
//    H_b(f) = lateReverbBandWeights (below), which add up to 1, through one
//    FFT of the whole carrier.
// 3. Envelope: for every channel, band b and bin k, the gain
//      g_b[k] = sqrt( sum_window E_b / sum_window P_b )
//    where E_b is the histogram of the channel (sideEnergy below) and P_b the square sum of
//    the channel's carrier before the band split in each bin: P_C for mono,
//    rho_b P_C + (1 - rho_b) P_L for the left channel and the same with P_R
//    for the right one. The window is centred on bin k; it starts as the
//    smoothing window of the band (smoothingWindowSeconds) and is widened
//    by one bin on each side until it holds the energy of at least
//    minPulsesPerWindow pulses (sum P >= minPulsesPerWindow; every pulse is
//    +-1) or reaches maxWindowSeconds. A window without any pulse gives the
//    gain 0: the energy of that bin does not reach the waveform.
// 4. The squared gains g_b^2 are placed at the bin centres (k + 1/2) dt,
//    interpolated linearly from sample to sample (held before the first and
//    after the last centre), and the square root is taken per sample, so
//    that the energy, not the amplitude, is interpolated.
// 5. Sum: mono = sum_b g_b d_C,b; left = sum_b g_b (sqrt(rho_b) d_C,b +
//    sqrt(1 - rho_b) d_L,b); right likewise with d_R,b.
// The last 20 ms of T_ir are faded out (applyIrFadeOut).
//
// rho_b is interauralCorrelation (d_ear, c) for the speakers, or the HRTF's
// diffuse-field coherence for headphones (sideCorrelation below).

// Where the energy E_b of the left and right channels comes from.
enum class LateSideEnergy
{
    // The left and right channels of the histogram (energy panning; speakers).
    sideHistograms,
    // Half of the mono channel each (headphones: the ray tracing gives no
    // direction to apply the HRTF to, acoustic-model.md 5.3).
    halfMono
};

struct LateReverbSettings
{
    static constexpr double defaultMaxPulseRatePerSecond = 10000.0;
    static constexpr double defaultMinPulsesPerWindow = 8.0;
    static constexpr double defaultMaxWindowSeconds = 0.05;
    static constexpr double defaultEarDistanceM = 0.17;
    // The smoothing window of a band is max(1 / B_b, this), with the
    // octave bandwidth B_b = f_b / sqrt(2).
    static constexpr double minSmoothingSeconds = 0.002;

    // Clamped like clampSampleRate.
    double sampleRateHz = 48000.0;
    // Origin (d_direct / c for the Wet IR) and length T_ir; the length is
    // clamped like the IR length, a negative or NaN origin becomes 0.
    IrTimeFrame timeFrame;
    // V and c of the reflection density 4 pi c^3 t^2 / V. A volume that is
    // not finite and positive becomes 1 m^3; a speed of sound that is not
    // finite and positive becomes 343.2 m/s.
    double roomVolumeM3 = 1.0;
    double speedOfSoundMetresPerSecond = 343.2;
    // mu_max. Values that are not positive (or NaN) become the default,
    // values above 10^6 become 10^6.
    double maxPulseRatePerSecond = defaultMaxPulseRatePerSecond;
    // Values below 1 or NaN become 1.
    double minPulsesPerWindow = defaultMinPulsesPerWindow;
    // The window is never narrower than the smoothing window.
    double maxWindowSeconds = defaultMaxWindowSeconds;
    // d_ear of rho_b. Negative and NaN values become 0 (rho_b = 1).
    double earDistanceM = defaultEarDistanceM;
    // rho_b of every band, used instead of interauralCorrelation (earDistanceM, c)
    // when set (headphones: BinauralHrtf::interauralCoherence). Clamped into
    // 0..1; NaN becomes 0.
    std::optional<SimulationBands> sideCorrelation;
    LateSideEnergy sideEnergy = LateSideEnergy::sideHistograms;
    std::uint64_t seed = 0;
};

struct LateReverbStatistics
{
    // Pulses in the carriers C, L and R.
    std::array<std::size_t, 3> pulseCount {};
    // t_wet at which the pulse rate reaches mu_max (0 if it already has at
    // the origin).
    double denseFromSeconds = 0.0;
    // Per channel and band: the histogram energy (sum over the bins), and
    // the part of it in bins whose window held no pulse, which the waveform
    // does not carry.
    std::array<SimulationBands, irChannelCount> histogramEnergy {};
    std::array<SimulationBands, irChannelCount> unrepresentedEnergy {};
};

struct LateReverb
{
    IrChannels channels;
    LateReverbStatistics statistics;
};

// Width of the crossover between two neighbouring late reverberation bands.
inline constexpr double lateReverbCrossoverOctaves = 1.0 / 3.0;

// The band filters H_b of the late reverberation: octave bands between the
// base-10 band edges f_b 10^(-0.15) and f_b 10^(+0.15), with a crossover
// lateReverbCrossoverOctaves wide around each edge e: for
// u = log2(f / e) in [-w/2, w/2] the band below has cos^2(theta) and the band
// above sin^2(theta), theta = pi/4 (2u / w + 1). Band 0 reaches down to 0 Hz,
// band 7 up without limit. They add up to 1 at every frequency.
[[nodiscard]] SimulationBands lateReverbBandWeights (double frequencyHz) noexcept;

// mu(t) = min(4 pi c^3 t^2 / V, mu_max) in pulses per second, t the
// emission time t_emit in seconds (acoustic-model.md 5.4, [R6], [R3] (5.44)).
[[nodiscard]] double pulseRatePerSecond (double emissionTimeSeconds, double volumeM3, double speedOfSoundMetresPerSecond, double maxRatePerSecond) noexcept;

// The expected number of pulses between the emission times t0 and t1:
// the integral of pulseRatePerSecond.
[[nodiscard]] double expectedPulseCount (double t0Seconds, double t1Seconds, double volumeM3, double speedOfSoundMetresPerSecond, double maxRatePerSecond) noexcept;

// A Poisson pulse train with the rate mu(t) over the sample count of the
// frame: sample n covers the emission times origin + [n, n + 1) / fs. The
// pulse times are drawn by inverting the integral of mu (unit exponential
// steps), each pulse is +1 or -1 with equal probability and is added to the
// sample that contains its time. The random numbers come from
// RandomStream (seed, carrierStream), with streams above 2^62 so that they
// never meet the ray streams.
struct PulseTrain
{
    std::vector<double> samples;
    std::size_t pulseCount = 0;
};
inline constexpr std::uint64_t carrierStreamBase = std::uint64_t { 1 } << 62;
[[nodiscard]] PulseTrain poissonPulseTrain (const LateReverbSettings& settings, std::uint64_t carrierStream);

// rho_b = max(0, sinc(2 pi f_b d_ear / c)) at the exact midband frequencies
// (acoustic-model.md 5.4, [R6]).
[[nodiscard]] SimulationBands interauralCorrelation (double earDistanceM, double speedOfSoundMetresPerSecond) noexcept;

// beta_b: the mean of H_b(f)^2 over 0..fs/2 (acoustic-model.md 5.4), by the
// midpoint rule on 65536 points.
[[nodiscard]] SimulationBands bandPowerFractions (double sampleRateHz);

// max(sqrt(2) / f_b, minSmoothingSeconds) for the exact midband frequency f_b.
[[nodiscard]] double smoothingWindowSeconds (std::size_t band) noexcept;

// The half-width h (in bins) of the smoothing window of a band: the window
// has 2h + 1 bins, the odd count nearest to its length in bins
// (h = round((T / dt - 1) / 2), at least 0).
[[nodiscard]] std::size_t smoothingHalfWidthBins (std::size_t band, double binWidthSeconds) noexcept;

// The late reverberation of the histogram (method B above). The histogram's
// bin k covers t_wet in [k dt, (k + 1) dt); samples past its last bin get
// the gain of the last bin centre. Every channel has round(T_ir fs) samples
// before the fade and ends at its last non-zero sample.
[[nodiscard]] LateReverb renderLateReverb (const EnergyHistogram& histogram, const LateReverbSettings& settings);

} // namespace spatial
