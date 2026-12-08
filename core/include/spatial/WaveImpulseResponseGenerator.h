#pragma once

#include "spatial/IrChannel.h"
#include "spatial/IrTimeFrame.h"
#include "spatial/LateReverb.h"
#include "spatial/SimulationCache.h"
#include "spatial/SimulationScene.h"
#include "spatial/WaveField.h"

#include <array>
#include <complex>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// The low-frequency IR (h_wave) of a scene from the wave simulation
// (docs/hybrid-ir-design.md 3, docs/acoustic-model.md 8.11):
// 1. three receivers: the listener (mono) and two points earDistanceM apart
//    along the listener's left direction (left, right);
// 2. the wave simulation (simulateWaveField) with its free-field reference;
// 3. the reference, closed at T_ref, subtracted from the room's signals;
// 4. the excitation removed by dividing complex spectra, with the band
//    weights: H = D W_top W_hp / S (WaveExcitationRemoval);
// 5. the time aligned (t_wet = n dt - d_direct / c, with d_direct to the
//    listener for all three) and converted to the host's rate by
//    band-limited interpolation (BandLimitedInterpolator), times
//    fs / fs_host so that the IR's discrete-time Fourier transform at the
//    host's rate is that of step 4 at fs: the gain of convolving with its
//    samples does not depend on the rate (1 / r for a path of r metres, as
//    in the geometric IR);
// 6. the last 20 ms faded out (applyIrFadeOut). No normalisation.
// HybridIrCombiner.h combines it with the geometric IR (LF-Step 4); the
// plug-in does so through WaveAcousticsEngine.h (LF-Step 6).

// The band of the low-frequency IR.
struct WaveBand
{
    // f_low: the high-pass is 3 dB down here.
    double lowerHz = 0.0;
    // f_max 2^(-1/3): W_top is 1 up to here within its ripple. The
    // crossover weight of the hybrid IR must reach 0 by this frequency.
    double flatUpperHz = 0.0;
    // f_max: W_top reaches its stop band here; nothing is kept above.
    double upperHz = 0.0;
};

// Shape of the upper weight W_top (hybrid-ir-design.md 3.4, 5.5).
struct WaveTopWeightShape
{
    // Kaiser window parameter: ripple and stop band about 3e-5 (-90 dB).
    static constexpr double kaiserBeta = 9.0;
    // The flat band ends at f_max times this (2^(-1/3)).
    static constexpr double flatUpperRatio = 0.79370052598409973738;
};

// W_top as a finite symmetric FIR: the Kaiser-windowed sinc
//   w[n] = (2 f_c / fs) sinc(2 f_c / fs (n - M)) kaiser(n - M),  n = 0 .. 2M,
// with f_c the middle of [f_max 2^(-1/3), f_max] and M from Kaiser's length
// formula for the window's attenuation A = beta / 0.1102 + 8.7:
//   M = ceil((A - 7.95) / (2.285 2 pi (f_max - f_max 2^(-1/3)) / fs) / 2).
// Its frequency response is real (zero phase about sample M). Empty when a
// value is not finite or not positive or upperHz >= fs / 2.
[[nodiscard]] std::vector<double> waveTopWeightTaps (double sampleRateHz, double upperHz);

// The high-pass W_hp: the second-order Butterworth high-pass with its
// -3 dB point at lowerHz, by the bilinear transform with prewarping
// (K = tan(pi f_low / fs)):
//   W_hp(z) = b0 (1 - z^-1)^2 / (1 + a1 z^-1 + a2 z^-2),
//   b0 = 1 / (1 + sqrt(2) K + K^2), a1 = 2 (K^2 - 1) b0, a2 = (1 - sqrt(2) K + K^2) b0,
// evaluated at z = exp(j 2 pi f / fs). It is causal and its magnitude is at
// most 1 at every frequency.
[[nodiscard]] std::complex<double> waveHighPassResponse (double frequencyHz, double sampleRateHz, double lowerHz) noexcept;

// The weight of the low edge (hybrid-ir-design.md 3.4). The IR uses
// causalHighPass (owner's decision, 2026-12-06); the other two exist for the
// comparison in the benchmark.
enum class WaveLowEdge
{
    causalHighPass,    // W_hp
    zeroPhaseHighPass, // |W_hp|: the same magnitude without its phase
    none               // 1 (the bin at 0 Hz is set to 0)
};

// The excitation removal (step 4; fdtd-numerical-scheme.md 6.5). For a
// signal x[n] (counted from the step the excitation starts on):
//   Y[k] = X[k] W_top[k] W_low[k] / S[k] for 0 <= f_k <= f_max, else 0,
// on an FFT of N = nextPowerOfTwo(x.size() + leadSamples() + tailSamples())
// points, with S the complex spectrum of the excitation, W_top the
// frequency response of waveTopWeightTaps and W_low that of the low edge.
// The inverse transform is the response to an ideal impulse at step 0,
// limited to the band: neither the pulse's shape nor the time to its centre
// is left.
//
// At 0 Hz both S and W_hp are 0. When the excitation has a double zero there
// (its two running sums end at 0 to rounding, as differencedLowPassPulse),
// S = (1 - z^-1)^2 L with L the excitation summed twice, and the ratio is
// computed in that form, with no cancellation near 0 Hz:
//   W_hp / S = b0 / (A L),  |W_hp| / S = -b0 z / (|A| L),
// A = 1 + a1 z^-1 + a2 z^-2. The bin at 0 Hz is then
// X[0] W_top[0] b0 / (A(1) L(1)), not 0: with rigid walls the update keeps
// the volume put in (a double pole at 0 Hz) and the IR's sum is not 0
// (acoustic-model.md 8.11). Setting that bin to 0 would subtract the mean
// over the FFT from every sample, which depends on the length of the run.
// For other excitations W_low / S is used and the bin at 0 Hz is 0; with
// none it is 0 too.
//
// W_hp alone is causal; the whole chain is not: W_top is symmetric and
// reaches topHalfLength() samples before an arrival, and the division by
// S moves the signal earlier by the time to the pulse's centre. The output
// therefore starts leadSamples() before step 0. Setting the bins above f_max
// to 0 cuts off the stop band of W_top (at most about 3e-5); that part, and
// only that part, of the weight reaches beyond its half length.
class WaveExcitationRemoval
{
public:
    WaveExcitationRemoval (std::span<const double> excitation, double sampleRateHz, const WaveBand& band,
                           WaveLowEdge lowEdge = WaveLowEdge::causalHighPass);

    // False when the excitation is empty, a value is not finite or not
    // positive, lowerHz >= upperHz or upperHz >= fs / 2.
    [[nodiscard]] bool valid() const noexcept { return ! topTaps.empty(); }

    [[nodiscard]] double sampleRateHz() const noexcept { return rate; }
    [[nodiscard]] const WaveBand& band() const noexcept { return edges; }

    // M of waveTopWeightTaps.
    [[nodiscard]] std::size_t topHalfLength() const noexcept { return topTaps.size() / 2; }
    // The excitation's length + M + 64: output sample i of process() is at
    // time (i - leadSamples()) / fs after step 0.
    [[nodiscard]] std::size_t leadSamples() const noexcept { return lead; }
    // Zeros added after the signal for the tail of W_hp: 10 / f_low seconds
    // (about 0.4 s brings its impulse response below 1e-16 at 20 Hz).
    [[nodiscard]] std::size_t tailSamples() const noexcept { return tail; }

    // The first outputSamples samples of the result, starting leadSamples()
    // before step 0. Empty when not valid or the FFT would exceed
    // Fft::maxOrder.
    [[nodiscard]] std::vector<double> process (std::span<const double> signal, std::size_t outputSamples) const;

    // Sum of the squares of the whole result (the FFT circle).
    [[nodiscard]] double processedEnergy (std::span<const double> signal) const;

private:
    [[nodiscard]] std::vector<std::complex<double>> transform (std::span<const double> signal) const;

    double rate = 0.0;
    WaveBand edges;
    WaveLowEdge low = WaveLowEdge::causalHighPass;
    std::vector<double> excitationSamples;
    // L: the excitation summed twice, when it has a double zero at 0 Hz.
    std::vector<double> summedTwice;
    std::vector<double> topTaps;
    std::size_t lead = 0;
    std::size_t tail = 0;
};

// The band-limited interpolation from the simulation's rate to the host's
// (step 5; hybrid-ir-design.md 3.2): the Kaiser-windowed sinc
//   k(x) = sinc(x) I0(beta sqrt(1 - (x / Q)^2)) / I0(beta),  |x| < Q,
// read from a table of tableResolution points per sample with linear
// interpolation. It is exact at the samples themselves. The defaults were
// chosen from the accuracy measured in the benchmark
// (docs/wave-acoustics-benchmark.md).
class BandLimitedInterpolator
{
public:
    static constexpr std::size_t defaultHalfWidth = 6;
    static constexpr double defaultKaiserBeta = 16.0;
    static constexpr std::size_t tableResolution = 4096;

    explicit BandLimitedInterpolator (std::size_t halfWidth = defaultHalfWidth, double kaiserBeta = defaultKaiserBeta);

    [[nodiscard]] std::size_t halfWidth() const noexcept { return width; }

    // The value at the fractional position (in samples) of the signal;
    // samples outside it count as 0. 0 for a position that is not finite.
    [[nodiscard]] double at (std::span<const double> signal, double positionSamples) const noexcept;

private:
    [[nodiscard]] double kernel (double x) const noexcept;

    std::size_t width = defaultHalfWidth;
    std::vector<double> table;
};

struct WaveImpulseResponseSettings
{
    static constexpr double defaultMaximumFrequencyHz = 400.0;
    static constexpr double defaultLowerEdgeHz = 20.0;
    // Windows of the tail check and the level it must reach
    // (hybrid-ir-design.md 3.3): the window before the end fade must be
    // 60 dB below the strongest window.
    static constexpr double tailWindowSeconds = 0.05;
    static constexpr double tailDecayLimitDb = -60.0;

    // Upper edge of the wave simulation (f_max).
    double maximumFrequencyHz = defaultMaximumFrequencyHz;
    double pointsPerWavelength = WaveFieldRequest::defaultPointsPerWavelength;
    // The host's rate; clamped like clampSampleRate. Its Nyquist frequency
    // must not be below maximumFrequencyHz (waveBandFitsSampleRate).
    double sampleRateHz = 48000.0;
    // T_ir; clamped like the IR length (wetTimeFrame).
    double lengthSeconds = 2.0;
    // Distance between the left and right receivers (the same value as the
    // late reverberation's two points; owner's decision, 2026-12-06).
    double earDistanceM = LateReverbSettings::defaultEarDistanceM;
    // f_low.
    double lowerEdgeHz = defaultLowerEdgeHz;
    // Threads of the wave simulation (WaveFieldRequest::threadCount). The
    // IR does not depend on it.
    std::size_t threadCount = 1;
    // The budget of the wave simulation (WaveFieldRequest::budget, LF-Step
    // 5b). The IR does not depend on it; a request over it is not computed.
    WaveFieldBudget budget;

    // Record the slices of the field (LF-Step 7c; WaveFieldSliceRequest)
    // through the listener, at waveFieldSliceFrequencies up to
    // maximumFrequencyHz times sliceUpperRatio: the crossover f_c, with the
    // plug-in's f_max = 2 f_c (a static_assert in WaveAcousticsEngine.cpp
    // keeps the two together). The frequencies follow f_max, so that a
    // result kept for a higher f_max serves a lower crossover
    // (generateCachedWaveImpulseResponse). The plug-in records them; the
    // CLI and the checks do not. The IR does not depend on it.
    static constexpr double sliceUpperRatio = 0.5;
    bool recordSlices = false;
};

struct WaveReceiver
{
    Vec3 positionM;
    // True when a coordinate was moved to minDistanceFromFaceM from a face.
    bool clamped = false;
};

struct WaveImpulseResponse
{
    // False when the scene does not satisfy the position constraints, the
    // wave simulation could not be made for it (over its budget included),
    // or the run was stopped: then the channels are empty.
    bool accepted = false;
    double sampleRateHz = 0.0;
    IrTimeFrame timeFrame;
    // mono = the listener's point, left and right = the two points; each
    // ends at its last non-zero sample. The mono channel does not depend on
    // the playback mode (there is none here).
    IrChannels channels;
    std::array<WaveReceiver, irChannelCount> receivers;
    WaveBand band;

    // The result of step 4 at the simulation's rate, before the time
    // alignment: internalSignals[c][i] is at time
    // (i - internalLeadSamples) / internalSampleRateHz after the emission,
    // up to the end of the IR and the interpolation's half width.
    double internalSampleRateHz = 0.0;
    std::size_t internalLeadSamples = 0;
    std::array<std::vector<double>, irChannelCount> internalSignals;

    WaveFieldGridSummary grid;
    WaveFieldGridSummary referenceGrid;
    std::array<WaveFieldWall, faceCount> walls;
    // T_ref, T_tail and the top of the excitation (WaveFieldResult).
    double referenceSeconds = 0.0;
    double referenceTailSeconds = 0.0;
    double excitationTopFrequencyHz = 0.0;

    // No estimate of the direct sound that the closed reference leaves is
    // recorded: the candidate (the reference's last freeFieldFadeSeconds,
    // not faded, through step 4) fell below the measured bound in some
    // conditions of the benchmark (wave-acoustics-validation.md 5.1).
    // Energy of the result of step 4 before t_wet = 0, relative to its
    // energy within [0, T_ir) (hybrid-ir-design.md 3.4): what the time
    // alignment cuts off.
    std::array<double, irChannelCount> cutBeforeOriginRatio {};
    // Energy of the mono channel in the last tailWindowSeconds window before
    // the end fade, relative to its strongest window, in dB; lengthTooShort
    // when it is above tailDecayLimitDb.
    double tailDecayDb = 0.0;
    bool lengthTooShort = false;

    // The slices of the simulation (WaveImpulseResponseSettings::
    // recordSlices), shared with the result it was made from; null without
    // them.
    std::shared_ptr<const WaveFieldSlices> slices;
};

// True when f_max is at most half the host's rate (clamped like
// clampSampleRate): the IR has nothing above f_max, so its conversion to the
// host's rate folds nothing back (hybrid-ir-design.md 3.2). The generator
// refuses settings for which this is false.
[[nodiscard]] bool waveBandFitsSampleRate (double maximumFrequencyHz, double sampleRateHz) noexcept;

// The request generateWaveImpulseResponse makes: the scene's room,
// materials, speed of sound and source; the three receivers; the settings'
// maximum frequency and points per wavelength; the free-field reference with
// the tail multiple 1; the duration T_ir + (W_top's half length + the
// interpolation's half width + 64 samples) / fs, so that the end of the run
// does not reach the IR (wave-acoustics-validation.md 5, item 8); and, with
// recordSlices, the slices through the listener with the default frames
// and limits. Empty
// when the scene does not satisfy the position constraints, f_max does not
// fit the host's rate (waveBandFitsSampleRate) or no grid can be made.
[[nodiscard]] std::optional<WaveFieldRequest> makeWaveFieldRequest (const SimulationScene& scene, const WaveImpulseResponseSettings& settings);

// Steps 3 to 6 on the result of a request (from makeWaveFieldRequest, or one
// changed from it for a check: a longer duration or a larger tail
// multiple). The receivers are those of the request (mono, left, right). Not
// accepted when the result is not complete, has no reference, or its f_max
// does not fit the host's rate (waveBandFitsSampleRate).
[[nodiscard]] WaveImpulseResponse buildWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                                            const WaveFieldRequest& request, const WaveFieldResult& result);

// The number of host samples before t_wet = 0 that the internal signals
// reach: ceil(((internalLeadSamples + Q) / fs + d_direct / c) fs_host), with
// Q the interpolation's half width (LF-Step 4; hybrid-ir-design.md 7). Before
// that the values of waveSamplesAtHostRate are 0: the series starts
// internalLeadSamples before the emission, and the excitation removal leaves
// nothing more than W_top's half length before an arrival (beyond it, only
// W_top's stop band, about 3e-5; WaveExcitationRemoval). 0 when not accepted.
[[nodiscard]] std::size_t wavePreOriginSamples (const WaveImpulseResponse& response) noexcept;

// Step 5 again, from the internal signals, for any range of host samples:
// sample k of the result is the channel at t_wet = (firstSample + k) /
// fs_host; firstSample may be negative. Not faded (step 6 is not applied).
// For firstSample = 0 and the IR's length, the values are those of the
// channel before the fade, to the bit (they are made by the same code).
// Positions the internal signals do not reach give 0. Empty when not
// accepted (LF-Step 4: the hybrid combination needs the part before
// t_wet = 0, which the channels do not hold).
[[nodiscard]] std::vector<double> waveSamplesAtHostRate (const WaveImpulseResponse& response, IrChannel channel, std::ptrdiff_t firstSample,
                                                         std::size_t count);

// The whole pipeline on the calling thread. keepGoing and progress go to
// simulateWaveField; when keepGoing stops it, the result is not accepted.
// Not accepted either when the request is over settings.budget
// (estimateWaveField says by how much).
[[nodiscard]] WaveImpulseResponse generateWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                                               const std::function<bool()>& keepGoing = {},
                                                               const std::function<void (double)>& progress = {});

// The low-frequency IR through a cache (LF-Step 5b; docs/wave-acoustics-design.md 7).
struct CachedWaveImpulseResponse
{
    WaveImpulseResponse response;
    // True when the simulation came from the cache (none ran).
    bool fromCache = false;
    // f_max of the simulation used: settings.maximumFrequencyHz, or that of
    // a kept result (the IR's band is then that one's). 0 when no request
    // could be made.
    double maximumFrequencyHz = 0.0;
};

// generateWaveImpulseResponse with a cache. The simulation of the request
// (makeWaveFieldRequest) is taken from the cache when it is kept there.
// Otherwise a kept result for the same scene and settings with another
// maximum frequency, at least minimumMaximumFrequencyHz, is used: the lowest
// such whose IR can be made with these settings (one it cannot be made from,
// as when f_low is at or above its band, is passed over). Pass
// minimumWaveMaximumFrequency(f_c), so that lowering the
// crossover computes nothing again (wave-acoustics-design.md 7); a value
// that is not below settings.maximumFrequencyHz, or NaN, allows the request
// itself only. Otherwise the request is simulated (within settings.budget;
// keepGoing and progress as in generateWaveImpulseResponse) and its result
// kept when it is complete. The IR is built from the result with the
// settings given (their host rate and f_low), so it is, to the bit, the IR
// generateWaveImpulseResponse makes for the settings with the maximum
// frequency of the result used. beforeSimulation, if given, is called once
// on the calling thread just before a simulation starts (never when the
// cache gives the result; LF-Step 6: the plug-in waits there for its turn,
// WaveSimulationGate); when it returns false nothing is simulated and the
// IR is not accepted, as when keepGoing stops the run.
[[nodiscard]] CachedWaveImpulseResponse generateCachedWaveImpulseResponse (const SimulationScene& scene, const WaveImpulseResponseSettings& settings,
                                                                          SimulationCache& cache, double minimumMaximumFrequencyHz,
                                                                          const std::function<bool()>& keepGoing = {},
                                                                          const std::function<void (double)>& progress = {},
                                                                          const std::function<bool()>& beforeSimulation = {});

} // namespace spatial
