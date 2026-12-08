#pragma once

#include "spatial/FrequencyBands.h"
#include "spatial/ImpulseResponseGenerator.h"
#include "spatial/IrChannel.h"
#include "spatial/Medium.h"
#include "spatial/RoomModel.h"

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// Room acoustic parameters measured on the IR itself
// (docs/acoustic-model.md 6), not predicted from the inputs.
//
// Band split: the IR is filtered with zero-phase octave filters
// (analysisBandWeights) through one FFT. Their crossovers are power
// complementary (cos and sin), unlike the filters the late reverberation is
// built with (LateReverb.h, cos^2 and sin^2 on the same edges). Time 0 is
// the arrival of the direct sound (t_wet = 0); the band signals also keep
// the part the zero-phase filters spread before 0, which counts in the
// energies but not in the decay fits (they start at t = 0).
//
// Decay range and the end of the IR, a simplified form of Lundeby et al.
// [R20]: the band power p_j (energy per second) of 10 ms blocks up to T_ir
// minus the 20 ms fade-out.
//   1. The last block above 10^-15 of the largest block ends the IR's
//      energy (floating-point rounding lies below that).
//   2. The floor: the mean power of the last 10 % of the blocks up to it
//      (at least one block, and at least 10^-15 of the largest).
//   3. The late decay rate s (dB/s): the least-squares line through the
//      levels of the blocks after the largest one that lie 10 to 40 dB
//      above the floor and at least 5 dB below the largest block; if fewer
//      than 3 blocks qualify, every block from 10 dB above the floor up to
//      5 dB below the largest one.
//   4. The crossing time t_c where the line meets the floor, no later than
//      the end of the last block above the floor.
// The Schroeder integral [R8] runs up to t_c and the energy after it is the
// continuation of the line, C = p(t_c) * 10 / (-s ln 10):
//   EDC(t) = sum_{t <= n/fs < t_c} x_b[n]^2 + C.
// The decay range is 10 log10(EDC(start) / C). If fewer than 3 blocks can
// be fitted, or s >= 0, the decay range is 0.
//
// Reverberation times: the least-squares line through EDC(t) in dB between
// two levels, sample by sample; RT60 = -60 / slope. T30 uses -5 to -35 dB
// and needs a decay range of 45 dB, T20 -5 to -25 dB and 35 dB, EDT 0 to
// -10 dB and 20 dB (each a 10 dB margin above the end of the evaluation
// range). A value that is missing could not be measured.

// The analysis band weights at a frequency: octave bands between the
// base-10 band edges f_b 10^(-0.15) and f_b 10^(+0.15) (the edges of the
// air absorption, Medium.h), with a crossover 1/3 octave wide around each
// edge e: for u = log2(f / e) in [-1/6, 1/6] the band below has
// cos(theta) and the band above sin(theta), theta = pi/4 (6u + 1). Band 0
// reaches down to 0 Hz, band 7 up without limit. The squares of the weights
// add up to 1 at every frequency, so the band energies add up to the total.
[[nodiscard]] SimulationBands analysisBandWeights (double frequencyHz) noexcept;

struct BandDecay
{
    double decayRangeDb = 0.0;
    std::optional<double> t30Seconds;
    std::optional<double> t20Seconds;
    std::optional<double> edtSeconds;
    // 10 log10(E(t < 80 ms) / E(t >= 80 ms)); missing when there is no
    // energy after 80 ms.
    std::optional<double> c80Db;
    // Energy of the band signal (sum of squares).
    double energy = 0.0;
};

// T30 if it could be measured, else T20, else nothing.
[[nodiscard]] std::optional<double> reverberationTimeSeconds (const BandDecay& decay) noexcept;

struct DecayAnalysis
{
    std::array<BandDecay, simulationBandCount> bands {};
    // EDC(t) in dB relative to EDC(start), every edcStepSeconds from t = 0,
    // up to t_end; floored at -200 dB.
    double edcStepSeconds = 0.001;
    std::array<std::vector<float>, simulationBandCount> edcDb {};
};

// The band decays of one waveform whose sample 0 is at t_wet = 0.
// lengthSeconds is T_ir of the frame it was made in (the fade-out sits
// before it).
[[nodiscard]] DecayAnalysis analyzeDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds);

// Asked between the parts of an analysis (after the transforms and after
// each band); when it returns true, the analysis stops there and returns
// nothing (docs/threading-model.md 2, Step 10). An empty function never
// stops it.
using AnalysisStopCheck = std::function<bool()>;

// analyzeDecay that can stop part way.
[[nodiscard]] std::optional<DecayAnalysis> analyzeDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds,
                                                         const AnalysisStopCheck& shouldStop);

// The bands of the low-frequency decay (LF-Step 7b, owner's decision
// 2026-12-08; docs/acoustic-model.md 8.14): the octave bands of the same
// base-10 series below the analysis bands, nominally 31.5, 63, 125, 250 and
// 500 Hz (midband 1000 * 10^(3k/10) Hz, k = -5 .. -1), with the crossovers of
// analysisBandWeights at the edges f_m 10^(+-0.15). The 31.5 Hz band reaches
// down to 0 Hz; above the 500 Hz band, one more band (index
// lowDecayBandCount) takes the rest, so that the squares of the weights add
// up to 1 at every frequency. Unlike the analysis bands, the 125 Hz band here
// starts at its lower edge (about 89 Hz): its values differ from those of
// the analysis tab's 125 Hz band, which reaches down to 0 Hz.
inline constexpr std::size_t lowDecayBandCount = 5;
inline constexpr std::array<double, lowDecayBandCount> lowDecayNominalFrequenciesHz { 31.5, 63.0, 125.0, 250.0, 500.0 };
inline constexpr std::array<double, lowDecayBandCount> lowDecayExactFrequenciesHz {
    31.622776601683793, 63.095734448019336, 125.89254117941672, 251.18864315095797, 501.18723362727229
};

// The weights of the low-frequency decay bands at a frequency: index b <
// lowDecayBandCount the band b, index lowDecayBandCount the rest above the
// 500 Hz band, the others 0.
[[nodiscard]] SimulationBands lowDecayBandWeights (double frequencyHz) noexcept;

// The lower edge of a low-frequency decay band: 0 for the 31.5 Hz band,
// f_m 10^(-0.15) for the others (the middle of the crossover below it).
[[nodiscard]] double lowDecayBandLowerEdgeHz (std::size_t band) noexcept;

// The low-frequency decay bands to show for a crossover f_c: those whose
// lower edge is below f_c (bands 0 .. count - 1). At least 1.
[[nodiscard]] std::size_t lowDecayBandCountBelow (double crossoverHz) noexcept;

// analyzeDecay with the low-frequency decay bands, for bands 0 ..
// bandCount - 1 only (at most lowDecayBandCount); the other entries of the
// result stay empty. The same steps and the same values as a run with more
// bands, for the bands both have.
[[nodiscard]] std::optional<DecayAnalysis> analyzeLowDecay (std::span<const float> waveform, double sampleRateHz, double lengthSeconds,
                                                            std::size_t bandCount, const AnalysisStopCheck& shouldStop = {});

struct AcousticAnalysis
{
    DecayAnalysis decay;
    // Broadband C80 of the whole IR.
    std::optional<double> c80Db;
    // Direct sound energy over the energy of early + late, broadband and
    // per band (band energies from the spectrum, with the filters H_b^2).
    // Missing when either part is 0.
    std::optional<double> directToReverberantDb;
    std::array<std::optional<double>, simulationBandCount> directToReverberantBandsDb {};
    // The initial time delay gap, from the image sources.
    std::optional<double> firstReflectionSeconds;
    // Energy spectrum of the whole IR in 1/3-octave bands: centres
    // 1000 * 2^(k/3) Hz from about 20 Hz up to the last band below fs / 2;
    // the level is 10 log10 of the mean of |X(f)|^2 over the band (0 dB for
    // a unit impulse).
    std::vector<double> thirdOctaveFrequenciesHz;
    std::vector<double> thirdOctaveLevelsDb;
};

// The analysis of one channel of the IR: direct + early + late.
[[nodiscard]] AcousticAnalysis analyzeImpulseResponse (const ImpulseResponse& response, IrChannel channel = IrChannel::mono);

// analyzeImpulseResponse that can stop part way: the same values when
// shouldStop never returns true.
[[nodiscard]] std::optional<AcousticAnalysis> analyzeImpulseResponse (const ImpulseResponse& response, IrChannel channel,
                                                                      const AnalysisStopCheck& shouldStop);

// The 1/3-octave energy spectrum of a waveform (AcousticAnalysis).
void thirdOctaveSpectrum (std::span<const float> waveform, double sampleRateHz, std::vector<double>& frequenciesHz, std::vector<double>& levelsDb);

// Diffuse-field estimates for comparison only (acoustic-model.md 6):
//   Sabine:  T = 24 ln(10) V / (c (sum S_i alpha_i + 4 m V))
//   Eyring:  T = 24 ln(10) V / (c (-S ln(1 - alpha_mean) + 4 m V))
// with m = alpha_air(f_b) ln(10) / 10, the pure tone at the midband
// frequency (Medium::airAbsorptionDecibelsPerMetre), and the materials'
// absorption per simulation band. 24 ln(10) / c is about 0.161 s/m at
// 343 m/s. Eyring gives 0 when the mean absorption is 1.
[[nodiscard]] SimulationBands sabineReverberationTimeSeconds (const RoomModel& room, const Medium& medium) noexcept;
[[nodiscard]] SimulationBands eyringReverberationTimeSeconds (const RoomModel& room, const Medium& medium) noexcept;

} // namespace spatial
