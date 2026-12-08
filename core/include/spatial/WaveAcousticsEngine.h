#pragma once

#include "spatial/CrossoverFrequencyEstimator.h"
#include "spatial/HybridIrCombiner.h"
#include "spatial/ImpulseResponseGenerator.h"
#include "spatial/SimulationCache.h"
#include "spatial/SimulationScene.h"
#include "spatial/WaveField.h"
#include "spatial/WaveImpulseResponseGenerator.h"

#include <cstddef>
#include <functional>
#include <optional>

namespace spatial
{

// The low-frequency wave simulation of a space, from its settings to the
// hybrid IR (docs/wave-acoustics-design.md 4.2 and 8; LF-Step 6, owner's
// decisions 2026-12-07). It joins the parts made in LF-Steps 3 to 5b:
// the choice of the crossover f_c (Manual or Auto) within the budget
// (fitCrossoverToBudget), the low-frequency IR through a cache
// (generateCachedWaveImpulseResponse) and the combination with the
// geometric IR (combineHybridImpulseResponse). The plug-in's management
// thread calls it (one engine, and so one cache, per instance); it is not
// thread-safe.
//
// What is fixed (LF-Step 6; kept in LF-Step 7, owner's decision 2026-12-07:
// the screen shows them as values only): f_max = 2 f_c
// (defaultWaveMaximumFrequency), 8 points per wavelength, the IR's length,
// f_low = 20 Hz, the ear distance of the late reverberation and the late
// part's energy weights (defaultHybridLateWeight).

enum class CrossoverMode
{
    manual,
    automatic
};

// The settings saved with the space (docs/wave-acoustics-design.md 5.1;
// owner's decisions 2026-12-07): off by default, Manual at 200 Hz, within
// the budget.
struct WaveAcousticsSettings
{
    static constexpr double defaultCrossoverHz = 200.0;

    bool enabled = false;
    CrossoverMode crossoverMode = CrossoverMode::manual;
    // Manual's f_c; clamped into [80, 500] Hz when used
    // (clampCrossoverFrequency). Auto does not use it.
    double crossoverHz = defaultCrossoverHz;
    // The user lifted the limit of the cell updates (LF-Step 7: the screen's
    // "更新の回数の上限を外す"; the CLI's --wave-over-budget). The memory
    // limit stays: Manual is then refused only over the memory, and Auto
    // lowers f_c for the memory only.
    bool allowOverBudget = false;
};

// True when the two settings make the same IR: both off, or both on with
// the same mode, the same allowOverBudget and, for Manual, the same clamped
// f_c. Exact comparison.
[[nodiscard]] bool sameWaveAcousticsEffect (const WaveAcousticsSettings& a, const WaveAcousticsSettings& b) noexcept;

// What became of the low band.
enum class WaveAcousticsOutcome
{
    // Not enabled: the geometric IR.
    off,
    // The hybrid IR.
    combined,
    // Manual: the request is over the budget (the estimate says which
    // limit). The value is not changed; the IR is the geometric one.
    overBudget,
    // Auto: no f_c down to 80 Hz fits the budget; the geometric IR.
    noCrossoverFits,
    // No request could be made for the scene (the position constraints, a
    // grid of too many cells, ...); the geometric IR.
    notComputable,
    // keepGoing (or beforeSimulation) stopped it: no IR for this request.
    stopped,
    // The caller gave the low band up on the user's request (the plug-in's
    // Cancel, LF-Step 7); the geometric IR. The engine never sets it.
    cancelled,
    // A worker thread of the simulation could not be started
    // (std::system_error); the geometric IR.
    threadsUnavailable,
    // The low-frequency IR was not made; the geometric IR.
    waveFailed,
    // The combination refused the two IRs (hybridStatus says why); the
    // geometric IR.
    hybridFailed,
    // The hybrid IR holds NaN or Inf; the geometric IR.
    notFinite
};

// What was decided and computed, for the screen (LF-Step 7) and the tests.
struct WaveAcousticsReport
{
    WaveAcousticsOutcome outcome = WaveAcousticsOutcome::off;
    CrossoverMode crossoverMode = CrossoverMode::manual;
    // Manual: the clamped f_c; Auto: the estimate before the budget.
    double requestedCrossoverHz = 0.0;
    // The f_c used (Auto: lowered within the budget). 0 when off.
    double crossoverHz = 0.0;
    // Auto: what f_c was estimated from, and the 1/24 octave steps it was
    // lowered by for the budget.
    std::optional<CrossoverEstimate> automatic;
    std::size_t loweredSteps = 0;
    // The estimate of the request at crossoverHz (empty when none could be
    // made), and the budget it was checked against (allowOverBudget lifts
    // its cell updates).
    std::optional<WaveFieldEstimate> estimate;
    WaveFieldBudget budget;
    // f_max of the simulation used (that of a kept result when the crossover
    // was lowered), whether it came from the cache, the threads it was asked
    // to run on and its grid.
    double maximumFrequencyHz = 0.0;
    bool fromCache = false;
    std::size_t threadCount = 0;
    WaveFieldGridSummary grid;
    // The combination's status (combined unless outcome is hybridFailed).
    HybridIrStatus hybridStatus = HybridIrStatus::geometricNotAccepted;
};

// The decisions made before anything is computed.
struct WaveAcousticsPlan
{
    // False: nothing is computed, and report.outcome says why (off,
    // overBudget, noCrossoverFits, notComputable).
    bool proceeds = false;
    WaveAcousticsReport report;
    // The settings of the low-frequency IR: f_max = 2 f_c, the IR's length,
    // the host's rate, the threads and the budget.
    WaveImpulseResponseSettings waveSettings;
};

// The low-frequency IR of a plan.
struct WaveAcousticsLowBand
{
    CachedWaveImpulseResponse wave;
    bool stopped = false;
    bool threadsUnavailable = false;
};

struct WaveAcousticsResult
{
    WaveAcousticsReport report;
    // The hybrid IR when report.outcome is combined; otherwise not accepted
    // (the geometric IR is the one to use).
    ImpulseResponse response;
};

class WaveAcousticsEngine
{
public:
    // threadCount goes to every simulation (WaveFieldRequest::threadCount;
    // clamped to at least 1).
    explicit WaveAcousticsEngine (WaveFieldBudget budget = {}, std::size_t threadCount = 1);

    // The crossover and the budget: Manual clamps f_c and refuses a request
    // over the budget; Auto estimates f_c (estimateCrossoverFrequency) and
    // lowers it within the budget (fitCrossoverToBudget). The budget is the
    // engine's, without the limit of the cell updates when
    // settings.allowOverBudget. sampleRateHz is the
    // host's rate (the low-frequency IR is made at it; the simulation does not
    // depend on it).
    [[nodiscard]] WaveAcousticsPlan plan (const SimulationScene& scene, double irLengthSeconds, const WaveAcousticsSettings& settings,
                                          double sampleRateHz) const;

    // The low-frequency IR of a plan that proceeds, through the cache
    // (generateCachedWaveImpulseResponse with minimumWaveMaximumFrequency
    // (f_c)): beforeSimulation, keepGoing and progress go there. A run that is
    // stopped, or whose threads cannot be started, says so. Throws what
    // allocation throws (std::bad_alloc).
    [[nodiscard]] WaveAcousticsLowBand simulate (const SimulationScene& scene, const WaveAcousticsPlan& plan,
                                                 const std::function<bool()>& beforeSimulation = {}, const std::function<bool()>& keepGoing = {},
                                                 const std::function<void (double)>& progress = {});

    // The hybrid IR of the geometric IR and the low band (the late part with
    // the energy weights), checked for NaN and Inf.
    [[nodiscard]] static WaveAcousticsResult combine (const WaveAcousticsPlan& plan, const ImpulseResponse& geometric, const WaveAcousticsLowBand& low);

    // plan, simulate and combine on the calling thread.
    [[nodiscard]] WaveAcousticsResult makeImpulseResponse (const SimulationScene& scene, const ImpulseResponse& geometric, double irLengthSeconds,
                                                           const WaveAcousticsSettings& settings, const std::function<bool()>& keepGoing = {},
                                                           const std::function<void (double)>& progress = {});

    [[nodiscard]] const WaveFieldBudget& budget() const noexcept { return limits; }
    [[nodiscard]] std::size_t threadCount() const noexcept { return threads; }
    [[nodiscard]] SimulationCache& cache() noexcept { return results; }
    [[nodiscard]] const SimulationCache& cache() const noexcept { return results; }

private:
    WaveFieldBudget limits;
    std::size_t threads = 1;
    SimulationCache results;
};

} // namespace spatial
