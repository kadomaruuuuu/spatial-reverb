#pragma once

#include "spatial/ImpulseResponseGenerator.h"
#include "spatial/IrChannel.h"
#include "spatial/WaveImpulseResponseGenerator.h"

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace spatial
{

// The hybrid IR (LF-Step 4; docs/hybrid-ir-design.md 5 and 7,
// docs/acoustic-model.md 8.12): the low-frequency IR h_wave of the wave
// simulation below the crossover frequency f_c, the geometric IR h_geo above
// it, in the form of a difference:
//
//   x_low = l * h_wave
//   early = h_geo,early - l * h_geo,early + w_e x_low
//   late  = h_geo,late  - l * h_geo,late  + w_l x_low
//
// (* is the convolution). l is the zero-phase crossover weight
// (crossoverWeightTaps): its high-pass side is delta - l, so the weights add
// up to 1 at every frequency. w_e and w_l = 1 - w_e split the low band in
// time (earlyWindowWeight): an approximation for music production, not the
// physical boundary between early and late (hybrid-ir-design.md 7). With
// equal levels,
//
//   early + late = h_geo + l * d,  d = h_wave - h_geo,
//
// so equal inputs give h_geo back, and above the transition band the result
// is h_geo to l's stop band. The direct sound is not changed.
//
// This late part is that of HybridLateWeight::amplitude, kept to compare. By
// default (HybridLateWeight::energy, owner's decision, 2026-12-06) the late
// part is instead
//
//   late = b * h_geo,late + w_l (a * h_wave)
//        = h_geo,late + w_l (a * h_wave) - (delta - b) * h_geo,late,
//
// with a and b complementary in energy (crossoverEnergyWeightTaps); the
// early part is the same in both. Equal inputs then give back h_geo only
// outside the transition band; inside it the late part gains up to sqrt(2)
// where the two inputs are in phase, and its correction reaches H = 3 M
// before and after each arrival (docs/known-limitations.md 2.14).
//
// The correction term c (c = l * d with the amplitude weights: the parts
// l * ... above; with the energy weights the late part's a and b in place of
// l) reaches before t_wet = 0 and past T_ir. Before 0 it is cut (as the
// low-frequency IR is; hybrid-ir-design.md 5.6); past T_ir it is dropped;
// within the last 20 ms of T_ir it is faded out once more with the IR's end
// fade (applyIrFadeOut), so the low band gets the fade twice. The cut and the
// fade mix frequencies: the result above the transition band is not exactly
// h_geo. Their energies are recorded (HybridImpulseResponse); with the
// amplitude weights and equal levels the high band of the change is bounded
// by (1e-4 |d| + sqrt(E_cut + E_tail + E_fade))^2 (wave-acoustics-validation.md
// 6.1; the bound with the energy weights in 6.3).

// The crossover weight l.
struct CrossoverWeightShape
{
    // Attenuation A of the Kaiser window: beta = 0.1102 (A - 8.7). With 82 dB
    // the pass and stop band errors are below 1e-4 (80 dB gave 1.3e-4; a
    // one-off calculation, hybrid-ir-design.md 5.3).
    static constexpr double attenuationDb = 82.0;
};

// l as a finite symmetric FIR: the Kaiser-windowed sinc
//   l[n] = (2 f_c / fs) sinc(2 f_c / fs (n - M)) kaiser(n - M),  n = 0 .. 2M,
// with M from Kaiser's length formula for the transition band
// [(2 - sqrt 2) f_c, sqrt(2) f_c]:
//   M = ceil((A - 7.95) / (2.285 2 pi (2 sqrt(2) - 2) f_c / fs) / 2).
// Its frequency response is real (zero phase about sample M), 1/2 at f_c,
// within 1e-4 of 1 below the transition band and of 0 above it. M / fs does
// not depend on the rate: 15.6 ms at 200 Hz, 39 ms at 80 Hz, 6.2 ms at
// 500 Hz. Empty when a value is not finite or not positive or sqrt(2) f_c
// >= fs / 2.
[[nodiscard]] std::vector<double> crossoverWeightTaps (double sampleRateHz, double crossoverHz);

// The (real) frequency response of a symmetric FIR such as l.
[[nodiscard]] double crossoverWeightResponse (std::span<const double> taps, double sampleRateHz, double frequencyHz) noexcept;

// The late part's weights (owner's decisions, 2026-12-06): complementary in
// energy (a and b, the default: defaultHybridLateWeight), or, to compare, in
// amplitude (l and delta - l; docs/hybrid-ir-design.md 5.8). The early part
// always uses l.
enum class HybridLateWeight
{
    amplitude,
    energy
};

inline constexpr HybridLateWeight defaultHybridLateWeight = HybridLateWeight::energy;

// The shape of a and b.
struct CrossoverEnergyWeightShape
{
    // H = lengthFactor M (M: l's half length). The largest difference from
    // the ideal weights was 1.3e-4 at 2.5 M, 2.5e-5 at 3 M and 1.1e-6 at 4 M,
    // at any rate and f_c (a one-off calculation, hybrid-ir-design.md 5.8).
    static constexpr std::size_t lengthFactor = 3;
    // The frequency grid has at least gridFactor (2H + 1) points.
    static constexpr std::size_t gridFactor = 8;
};

// a and b: the ideal responses
//   A = L / s,  B = (1 - L) / s,  s = sqrt(L^2 + (1 - L)^2),
// with L the response of l (crossoverWeightTaps), computed on a grid of a
// power of 2 at least gridFactor (2H + 1) points, transformed back and cut
// to the 2H + 1 taps about the centre (no window). Both symmetric (zero
// phase about sample H). Empty when l is, or when the grid would exceed
// Fft::maxOrder.
struct CrossoverEnergyWeights
{
    std::vector<double> low;  // a
    std::vector<double> high; // b
};

[[nodiscard]] CrossoverEnergyWeights crossoverEnergyWeightTaps (double sampleRateHz, double crossoverHz);

// The time window that splits the low band into early and late
// (owner's decision, 2026-12-06).
struct EarlyLateWindowShape
{
    // The boundary is at 80 ms, with a 40 ms half cosine around it.
    static constexpr double startSeconds = 0.06;
    static constexpr double endSeconds = 0.10;
};

// w_e(t): 1 up to 60 ms, (1 + cos(pi (t - 60 ms) / 40 ms)) / 2 up to 100 ms,
// 0 after (and 1 before t = 0). w_l = 1 - w_e.
[[nodiscard]] double earlyWindowWeight (double timeSeconds) noexcept;

// The low-frequency input of the combination at the host's rate:
// channels[c][i] is h_wave at t_wet = (i - leadSamples) / fs. Channels
// shorter than leadSamples + the IR's length count as 0 beyond their end.
struct HybridLowInput
{
    std::size_t leadSamples = 0;
    std::array<std::vector<double>, irChannelCount> channels;
};

// The input from a low-frequency IR: every host sample the internal signals
// reach before t_wet = 0 (wavePreOriginSamples), not faded, then
// [0, T_ir) faded at its end like the IR (step 6). The part from t_wet = 0
// is the IR before its conversion to float, to the bit. Empty channels when
// the IR is not accepted.
[[nodiscard]] HybridLowInput makeHybridLowInput (const WaveImpulseResponse& wave);

enum class HybridIrStatus
{
    combined,
    geometricNotAccepted,
    waveNotAccepted,
    // The two IRs have different sample rates or time frames.
    sampleRateMismatch,
    timeFrameMismatch,
    // f_c is outside [80, 500] Hz (CrossoverSettings).
    crossoverOutOfRange,
    // sqrt(2) f_c is above the flat band of the low-frequency IR
    // (crossoverFitsWaveBand): the wave simulation must be run again with a
    // higher f_max.
    crossoverAboveWaveBand,
    // The FFT would exceed Fft::maxOrder.
    tooLong
};

// Energies relative to that of x_low within [0, T_ir) (lowEnergy), for the
// sum (early + late at equal levels) and for each part.
struct HybridEnergyRatios
{
    double sum = 0.0;
    double early = 0.0;
    double late = 0.0;
};

struct HybridImpulseResponse
{
    HybridIrStatus status = HybridIrStatus::geometricNotAccepted;
    // The geometric IR with its early and late parts replaced. Empty
    // (not accepted) unless combined. A channel the geometric IR does not
    // have (left and right of the headphone playback without an HRTF) stays
    // empty.
    ImpulseResponse response;

    double crossoverHz = 0.0;
    double transitionLowerHz = 0.0;
    double transitionUpperHz = 0.0;
    // M of l at the IR's rate.
    std::size_t weightHalfLengthSamples = 0;
    // The weights of the late part, and their half length (M, or H of a
    // and b).
    HybridLateWeight lateWeight = defaultHybridLateWeight;
    std::size_t lateWeightHalfLengthSamples = 0;
    // Host samples of the low-frequency input before t_wet = 0.
    std::size_t lowLeadSamples = 0;

    // sum over t_wet < 0 of c^2 (c of the sum, of early, of late), relative
    // to lowEnergy: what the cut at t_wet = 0 removes.
    std::array<HybridEnergyRatios, irChannelCount> cutBeforeOrigin {};
    // sum over t_wet >= T_ir of c^2 plus what the second fade removes,
    // sum of ((1 - f) c)^2, relative to lowEnergy.
    std::array<HybridEnergyRatios, irChannelCount> endLoss {};
    // sum over [0, T_ir) of x_low^2.
    std::array<double, irChannelCount> lowEnergy {};

    [[nodiscard]] bool accepted() const noexcept { return status == HybridIrStatus::combined; }
};

// The mark that much was cut before time 0 (owner's decision, 2026-12-06):
// the largest cutBeforeOrigin[c].sum over the channels is above
// HybridCutMark::ratio (1 %). A provisional guide, not a limit of
// audibility (docs/hybrid-ir-design.md 5.6). Shown on screen from LF-Step 7.
struct HybridCutMark
{
    static constexpr double ratio = 0.01;
};

// The largest cutBeforeOrigin[c].sum over the three channels (a channel the
// IR does not have holds 0); 0 when not combined.
[[nodiscard]] double largestCutBeforeOrigin (const HybridImpulseResponse& hybrid) noexcept;

// largestCutBeforeOrigin (hybrid) > HybridCutMark::ratio.
[[nodiscard]] bool hybridCutIsMarked (const HybridImpulseResponse& hybrid) noexcept;

// The combination of a geometric IR and a low-frequency IR of the same
// scene: they must both be accepted, have the same sample rate and time
// frame (the same number of samples and origins within 1e-9 s), and f_c must
// be within [80, 500] Hz and fit the low-frequency IR's band
// (crossoverFitsWaveBand). Mono, left and right are combined channel by
// channel. Runs on the calling thread.
[[nodiscard]] HybridImpulseResponse combineHybridImpulseResponse (const ImpulseResponse& geometric, const WaveImpulseResponse& wave,
                                                                  double crossoverHz,
                                                                  HybridLateWeight lateWeight = defaultHybridLateWeight);

// The same with the low-frequency input given directly (the tests use it to
// put in other signals). Only the geometric IR's acceptance, the range of
// f_c and the FFT's size are checked.
[[nodiscard]] HybridImpulseResponse combineHybridImpulseResponse (const ImpulseResponse& geometric, const HybridLowInput& low,
                                                                  double crossoverHz,
                                                                  HybridLateWeight lateWeight = defaultHybridLateWeight);

// The low-frequency IR alone, for the audition Wave Only (LF-Step 7b, owner's
// decision 2026-12-08; docs/hybrid-ir-design.md 9): the geometric IR with
// its early and late parts replaced by w_e(t) x(t) and (1 - w_e(t)) x(t),
// where x is the low-frequency input from t_wet = 0 (makeHybridLowInput:
// the low-frequency IR before its conversion to float, faded at its end).
// What lies before t_wet = 0 is cut, as in the combination; no crossover
// weight is applied, and nothing is normalised. The direct sound and the
// rest are the geometric IR's (the direct sound is the Dry signal). A channel
// the geometric IR does not have stays empty. Not accepted unless both IRs
// are accepted and have the same sample rate and time frame (as
// combineHybridImpulseResponse).
[[nodiscard]] ImpulseResponse makeWaveOnlyImpulseResponse (const ImpulseResponse& geometric, const WaveImpulseResponse& wave);

} // namespace spatial
