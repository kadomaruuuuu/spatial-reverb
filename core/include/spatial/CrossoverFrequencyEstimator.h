#pragma once

#include "spatial/Medium.h"
#include "spatial/RoomModel.h"
#include "spatial/WaveImpulseResponseGenerator.h"

#include <cstddef>
#include <optional>

namespace spatial
{

// The crossover frequency f_c of the hybrid IR (HybridIrCombiner.h) and the
// upper edge f_max of the low-frequency IR it needs (docs/hybrid-ir-design.md
// 6, docs/acoustic-model.md 8.12; LF-Step 4).
struct CrossoverSettings
{
    // The range of f_c, for Manual and Auto alike (hybrid-ir-design.md 6.1).
    static constexpr double minFrequencyHz = 80.0;
    static constexpr double maxFrequencyHz = 500.0;
    // m of Auto: f_c = m f_S (owner's decision, 2026-12-06: 2 for now; to be
    // decided again from the measurements, wave-acoustics-benchmark.md 9).
    static constexpr double defaultMultiplier = 2.0;
    // The default f_max is this times f_c (owner's decision, 2026-12-06).
    static constexpr double defaultWaveMaximumRatio = 2.0;
};

// f_c clamped into [80, 500] Hz; NaN becomes 80.
[[nodiscard]] double clampCrossoverFrequency (double frequencyHz) noexcept;

// f_S = 2000 sqrt(T60 / V): the Schroeder frequency in Hz, with T60 in s and
// V in m^3 (references.md 5.4). 0 when either value is not finite or not
// positive.
[[nodiscard]] double schroederFrequencyHz (double reverberationTimeSeconds, double volumeM3) noexcept;

// The estimate of Auto and what it was made from.
struct CrossoverEstimate
{
    double volumeM3 = 0.0;
    // T60: the mean of the Eyring reverberation times at 125 and 250 Hz
    // (eyringReverberationTimeSeconds).
    double reverberationTimeSeconds = 0.0;
    // schroederFrequencyHz (T60, V).
    double schroederFrequencyHz = 0.0;
    double multiplier = CrossoverSettings::defaultMultiplier;
    // clamp(m f_S, 80, 500).
    double crossoverHz = CrossoverSettings::minFrequencyHz;
};

// Auto: f_c = clamp(m f_S, 80, 500). A multiplier that is not finite or not
// positive becomes the default. A room whose mean absorption is 1 has
// T60 = 0 and f_c = 80 Hz.
[[nodiscard]] CrossoverEstimate estimateCrossoverFrequency (const RoomModel& room, const Medium& medium,
                                                            double multiplier = CrossoverSettings::defaultMultiplier) noexcept;

// The transition band of the crossover weight: from (2 - sqrt 2) f_c to
// sqrt(2) f_c (HybridIrCombiner.h).
[[nodiscard]] double crossoverTransitionLowerHz (double crossoverHz) noexcept;
[[nodiscard]] double crossoverTransitionUpperHz (double crossoverHz) noexcept;

// 2 f_c.
[[nodiscard]] double defaultWaveMaximumFrequency (double crossoverHz) noexcept;

// The smallest f_max whose flat band (f_max 2^(-1/3)) reaches the top of the
// transition band: sqrt(2) 2^(1/3) f_c, about 1.782 f_c
// (hybrid-ir-design.md 6.3).
[[nodiscard]] double minimumWaveMaximumFrequency (double crossoverHz) noexcept;

// True when the transition band ends within the flat band of the
// low-frequency IR: sqrt(2) f_c <= band.flatUpperHz, with a relative
// allowance of 1e-12 for rounding (so that f_max =
// minimumWaveMaximumFrequency(f_c) is accepted).
[[nodiscard]] bool crossoverFitsWaveBand (double crossoverHz, const WaveBand& band) noexcept;

// The same for the band a low-frequency IR of this upper edge f_max has
// (flat up to f_max 2^(-1/3); WaveImpulseResponseGenerator.h), before it is
// made.
[[nodiscard]] bool crossoverFitsWaveMaximum (double crossoverHz, double maximumFrequencyHz) noexcept;

// Auto within the budget (docs/wave-acoustics-design.md 6.2; LF-Step 5b,
// owner's decision 2026-12-07). The candidates are the estimate f_c and then
// f_c 2^(-k/24), k = 1, 2, ..., while above 80 Hz, and last 80 Hz itself;
// each is checked with f_max = 2 f (defaultWaveMaximumFrequency) and the
// other settings as given (estimateWaveField with settings.budget). The
// first that fits is used. When none fits, the IR is the geometric one only.
struct CrossoverBudgetChoice
{
    // The 1/24 octave step of the candidates.
    static constexpr double stepsPerOctave = 24.0;

    // False: no candidate fits; the IR is the geometric one only.
    bool fits = false;
    // The f_c used (fits); otherwise the last candidate, 80 Hz.
    double crossoverHz = CrossoverSettings::minFrequencyHz;
    // The f_c asked for (the Auto estimate).
    double requestedHz = CrossoverSettings::minFrequencyHz;
    // Candidates passed over before crossoverHz (0: the estimate fits).
    std::size_t loweredSteps = 0;
    // Why the estimate itself did not fit (withinBudget when it fits).
    // Empty when no request or estimate could be made for it (a grid of
    // more than FdtdGridSettings::maxCellCount cells, for instance), which
    // counts as not fitting.
    std::optional<WaveFieldBudgetCheck> requestedCheck;
    // The estimate of crossoverHz (of 80 Hz when nothing fits; empty when
    // none could be made for it).
    std::optional<WaveFieldEstimate> estimate;
};

// The choice for f_c (clamped into [80, 500] Hz first). settings gives the
// points per wavelength, the length, the host rate, the ear distance and the
// budget; its maximumFrequencyHz is not used.
[[nodiscard]] CrossoverBudgetChoice fitCrossoverToBudget (const SimulationScene& scene, const WaveImpulseResponseSettings& settings, double crossoverHz);

} // namespace spatial
