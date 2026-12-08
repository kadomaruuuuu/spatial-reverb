#pragma once

#include "spatial/AcousticImpedanceModel.h"
#include "spatial/AcousticMaterial.h"
#include "spatial/RoomModel.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace spatial
{

// The entry of the low-frequency wave simulation: the fourth extension point
// of docs/architecture.md 6. Callers see only the request and the result;
// neither names the numerical method. There is one method (FDTD,
// docs/acoustic-model.md 8) and no interface to choose between methods; a
// second method would keep these two types and split the entry then.
//
// The walls are locally reacting, with impedances fitted to the materials'
// absorption coefficients (docs/acoustic-model.md 8.10); the assumptions of
// that conversion come back in the result.

// The budget of one simulation (docs/wave-acoustics-design.md 6.2; owner's
// decision, 2026-12-07, from the measurements of LF-Step 5,
// wave-acoustics-benchmark.md 10). estimateWaveField checks a request
// against it before anything large is allocated, and simulateWaveField
// refuses a request that does not fit.
struct WaveFieldBudget
{
    // 3 * 10^10 cell updates, the room's and the reference's together.
    static constexpr std::uint64_t defaultMaxCellUpdates = 30'000'000'000ULL;
    // 512 MiB of working memory (WaveFieldEstimate::memoryBytes).
    static constexpr std::size_t defaultMaxMemoryBytes = std::size_t { 512 } * 1024 * 1024;

    std::uint64_t maxCellUpdates = defaultMaxCellUpdates;
    std::size_t maxMemoryBytes = defaultMaxMemoryBytes;

    // No limit at all: for the benchmarks and the checks that compute very
    // large grids on purpose. The product keeps the memory limit even when
    // the user asks to compute over the budget (it lifts maxCellUpdates
    // only).
    [[nodiscard]] static constexpr WaveFieldBudget unlimited() noexcept
    {
        return { std::numeric_limits<std::uint64_t>::max(), std::numeric_limits<std::size_t>::max() };
    }
};

struct WaveFieldRequest
{
    // The same as the grid's default (8; docs/fdtd-numerical-scheme.md 5.4).
    static constexpr double defaultPointsPerWavelength = 8.0;
    // Longest duration accepted (the longest IR is 10 s).
    static constexpr double maxDurationSeconds = 60.0;
    // Longest run accepted, in samples of the simulation's own rate (2^24,
    // 128 MiB per receiver signal). A guard against requests whose grid has
    // a very high sample rate (a room of millimetres) or whose excitation is
    // very long (a maximum frequency far below the room's lowest mode); a
    // 10 s IR at 1 kHz and the default 8 points per wavelength needs about
    // 1.5 * 10^5. The budget (WaveFieldBudget) is the limit that matters in
    // practice.
    static constexpr std::size_t maxSampleCount = std::size_t { 1 } << 24;

    RoomDimensions room;
    // One material per face, in the order of Face. Only the absorption
    // coefficients are used (not the scattering). The default material
    // absorbs nothing: a rigid wall.
    std::array<AcousticMaterial, faceCount> materials {};
    double speedOfSoundMetresPerSecond = 0.0;
    Vec3 sourcePositionM;
    std::vector<Vec3> receiverPositionsM;
    // Upper edge of the band the simulation is accurate in.
    double maximumFrequencyHz = 200.0;
    // Grid points per wavelength at maximumFrequencyHz.
    double pointsPerWavelength = defaultPointsPerWavelength;
    // Length of the response wanted after the excitation and the direct path
    // (T). The run lasts the whole excitation (L samples), the travel time to
    // the farthest receiver and then T: L + ceil((T + d_max / c) fs) samples
    // (docs/wave-acoustics-design.md 6.1). The excitation is never cut off,
    // however short T is.
    double durationSeconds = 1.0;

    // Also compute the free-field reference (docs/hybrid-ir-design.md 4.2):
    // the same source and receivers on the same discrete system (the same
    // spacing, time step and excitation, the same positions inside their
    // cells) without the room's walls, up to the time T_ref given in
    // WaveFieldResult::freeFieldReferenceSeconds. Subtracting it from the
    // receiver signals removes the direct sound. False by default: then
    // nothing of it is computed and the result is the same as without it.
    bool freeFieldReference = false;
    // Range of freeFieldTailMultiple.
    static constexpr double minFreeFieldTailMultiple = 1.0;
    static constexpr double maxFreeFieldTailMultiple = 16.0;
    // How many times the tail time T_tail the reference waits after the
    // excitation (k in T_ref = d_max / c + T_exc + k T_tail). The
    // low-frequency IR uses 1; the convergence checks of the reference
    // length use more (docs/wave-acoustics-validation.md 5, item 4b).
    double freeFieldTailMultiple = 1.0;

    // Threads the runs use: the calling thread and threadCount - 1 workers
    // started for each run (FdtdParallelSolver; owner's decision,
    // 2026-12-07). From 1 to FdtdParallelSolver::maxThreadCount. The result
    // is the same to the bit for every count. How many the plug-in uses is
    // decided in LF-Step 6.
    std::size_t threadCount = 1;

    // The limits of this request (LF-Step 5b). Not part of the result: a
    // request that fits gives the same result under any budget.
    WaveFieldBudget budget;
};

// The version of the results simulateWaveField gives (LF-Step 5b). Raised
// whenever a change makes the result of the same request differ (the
// scheme, the excitation, the wall fit, the reference), so that a result
// kept from another version is never used (SimulationCache,
// docs/wave-acoustics-design.md 7). 1: the solver of LF-Step 5
// (FdtdParallelSolver) and the wall fit of LF-Step 2b.
inline constexpr std::uint32_t waveFieldSolverVersion = 1;

// How a face's material became a wall (the assumptions, for display).
struct WaveFieldWall
{
    std::string materialId;
    // The fitted admittance, the octave bands used with their target and
    // fitted absorption, the clamped bands, the extrapolation below 125 Hz,
    // the fit error and whether it is within the tolerance.
    BoundaryFit fit;
};

// What the simulation grid was, for display and budgets.
struct WaveFieldGridSummary
{
    std::array<std::size_t, 3> cellCounts {};
    std::array<double, 3> spacingM {};
    std::size_t cellCount = 0;
    std::size_t memoryBytes = 0;
};

struct WaveFieldResult
{
    // receiverSignals[r][n]: the pressure (Pa) at receiver r at time
    // timeOriginSeconds + n / sampleRateHz, in response to `excitation`.
    // Each has the length of the run (see WaveFieldRequest::durationSeconds);
    // shorter when the run was stopped.
    std::vector<std::vector<double>> receiverSignals;
    // The simulation's own sample rate (not the host's).
    double sampleRateHz = 0.0;
    // Upper edge of the valid band (the request's maximum frequency).
    double validBandUpperHz = 0.0;
    // Time of sample 0, counted from the moment sample 0 of the excitation is
    // emitted. Dividing the spectra of a receiver signal and of `excitation`,
    // both counted from sample 0, gives the impulse response from that moment
    // (docs/fdtd-numerical-scheme.md 6.5).
    double timeOriginSeconds = 0.0;
    // The source strength s^n (Pa m) that was emitted, at sampleRateHz. In
    // free field the pressure at distance r is s(t - r/c) / r.
    std::vector<double> excitation;
    WaveFieldGridSummary grid;
    // The six walls, in the order of Face.
    std::array<WaveFieldWall, faceCount> walls;

    // The free-field reference (WaveFieldRequest::freeFieldReference); all
    // empty or 0 when it was not requested.
    //
    // freeFieldSignals[r][n]: the pressure (Pa) at receiver r at the same
    // times as receiverSignals, without the walls. Open: it is not faded.
    // Each has ceil(freeFieldReferenceSeconds sampleRateHz) samples (fewer
    // when the run was stopped); closeFreeFieldReference closes it at any
    // earlier T_ref. Within its length it is the direct sound of the room's
    // discrete system to rounding: the boundary of its box is so far away
    // that nothing reflected there comes back before its end.
    std::vector<std::vector<double>> freeFieldSignals;
    // d_max / c + T_exc: the direct path to the farthest receiver and the
    // whole excitation (its length L / fs).
    double freeFieldBaseSeconds = 0.0;
    // T_tail = d_max (1 / v_g,min - 1 / c) + freeFieldFadeSeconds
    // + freeFieldMarginSeconds (hybrid-ir-design.md 4.3).
    double freeFieldTailSeconds = 0.0;
    // T_ref = freeFieldBaseSeconds + k freeFieldTailSeconds with the
    // requested multiple k.
    double freeFieldReferenceSeconds = 0.0;
    // The top of the excitation: the frequency above which its spectrum
    // stays below freeFieldTopLevel of its largest value up to fs / 2.
    double freeFieldTopFrequencyHz = 0.0;
    // v_g,min: the slowest axial group velocity at that frequency
    // (FdtdGrid::slowestAxialGroupVelocity).
    double freeFieldSlowestGroupVelocity = 0.0;
    // The box the reference was computed in: the bounding boxes of the
    // prolate spheroids with the source and a receiver as foci and the major
    // axis c T_ref, plus freeFieldMarginCells on every side, on the room's
    // cell boundaries.
    WaveFieldGridSummary freeFieldGrid;
    // Time steps of the reference (ceil(T_ref fs)).
    std::size_t freeFieldSamples = 0;

    bool completed = false;
    // waveFieldSolverVersion of the code that made it.
    std::uint32_t solverVersion = 0;
};

// Constants of the free-field reference (docs/hybrid-ir-design.md 4.3).
// The half cosine that closes it.
inline constexpr double freeFieldFadeSeconds = 0.002;
// Allowance added to the tail time.
inline constexpr double freeFieldMarginSeconds = 0.001;
// The level (relative to the largest value of the excitation's spectrum)
// that defines the top of the excitation: -80 dB, the criterion of the
// residual direct sound (owner's decision, 2026-12-06).
inline constexpr double freeFieldTopLevel = 1e-4;
// Cells added on every side of the reference box. The spheroids keep the
// continuum's reflections from the box out of the reference; on the grid,
// the update reaches one cell per step (about 1.8 times c along an axis),
// and the reflection from the box is preceded by a tiny part that grows
// about 2.3 times per sample (measured in LF-Step 3). With 4 cells it
// reached 2e-9 of the peak at T_ref. Each further cell adds about 3.6 steps
// to the way there and back (2 cells at 0.55 cells per step), a factor of
// about 20 (an estimate); with 8 cells the reference equals a longer one to
// 1e-12 of its peak up to T_ref (tested).
inline constexpr std::size_t freeFieldMarginCells = 8;

// The free-field reference closed at endSeconds (T_ref): sample n is kept
// for n < N = ceil(endSeconds fs) (at most open.size()), the last
// F = max(1, round(freeFieldFadeSeconds fs)) of them (at most N) are
// multiplied by the half cosine (1 + cos(pi (i + 1) / F)) / 2,
// i = 0..F-1, reaching 0 on sample N - 1, and nothing after N is kept. Empty
// when the rate or the time is not positive and finite.
[[nodiscard]] std::vector<double> closeFreeFieldReference (std::span<const double> open, double sampleRateHz, double endSeconds);

// Which limit of the budget a request exceeds. The memory comes first: it is
// the limit that is never lifted.
enum class WaveFieldBudgetCheck
{
    withinBudget,
    overMemory,
    overCellUpdates
};

// What a request will cost, before it runs (docs/wave-acoustics-design.md
// 6.1; LF-Step 5b). The grids and the steps are those simulateWaveField
// uses, to the cell and the step (the same code makes them).
struct WaveFieldEstimate
{
    WaveFieldGridSummary grid;
    // The simulation's own sample rate, 1 / dt (LF-Step 7: shown before a
    // run, and for a request over its budget).
    double sampleRateHz = 0.0;
    // Time steps of the room's run.
    std::size_t steps = 0;
    // The free-field reference's grid and steps; empty and 0 without it.
    WaveFieldGridSummary referenceGrid;
    std::size_t referenceSteps = 0;
    // Cells of the room's grid next to a face whose material absorbs
    // anything (an absorption coefficient above 0), and those faces' cell
    // faces (a cell in an edge or a corner has two or three).
    std::size_t wallCellCount = 0;
    std::size_t wallFaceCount = 0;
    // cells x steps of the room plus those of the reference.
    std::uint64_t cellUpdates = 0;
    // The larger of the two phases (the room's solver is gone before the
    // reference's is made):
    //   room:      the pressure arrays (2 x cells x 8 bytes), the wall cells
    //              (an index, p^{n-1} and an index while they are sorted:
    //              24 bytes each), the wall state with the largest number of
    //              branches (BoundaryFit::maxBranches, 3 doubles each,
    //              per wall face) and the receiver signals (receivers x steps
    //              x 8 bytes);
    //   reference: its pressure arrays, the room's receiver signals and its
    //              own (receivers x its steps x 8 bytes).
    // Small arrays (the excitation, the branch coefficients, the source's
    // weights) are left out. An upper bound of the wall state, since the
    // fitted number of branches is not known before the fit.
    std::size_t memoryBytes = 0;
    // Against the request's budget.
    WaveFieldBudgetCheck budgetCheck = WaveFieldBudgetCheck::withinBudget;
};

// The estimate of a request, without fitting the walls or allocating the
// grids. Empty for the requests simulateWaveField finds not valid (the same
// checks, a material's absorption coefficients included); a request over
// its budget is estimated, with budgetCheck saying which limit it exceeds.
[[nodiscard]] std::optional<WaveFieldEstimate> estimateWaveField (const WaveFieldRequest& request);

// Simulates the request on the calling thread and threadCount - 1 workers
// (FdtdParallelSolver: the fields of FdtdSolver to the bit). keepGoing, if
// given, is asked on the calling thread before each time step and stops the
// run when it returns false (the result then has completed = false; the
// workers are stopped before it returns); progress, if given, receives the
// fraction done on the calling thread. Throws what std::thread throws
// (std::system_error) when a worker cannot be started, after stopping the
// workers already started. Empty when the request is not valid:
// the thread count is 0 or above FdtdParallelSolver::maxThreadCount, a grid
// cannot be made for it
// (see FdtdGrid::create), there is no receiver, a position is outside the
// room or not finite, the duration is not positive or above
// maxDurationSeconds, the excitation cannot be made for the grid's sample
// rate (see lowPassPulse), the run would be longer than maxSampleCount
// samples, or a material's absorption coefficient is not finite or is
// negative. With freeFieldReference also when the tail multiple is outside
// its range, the top of the excitation does not propagate along every axis,
// or the reference would exceed maxSampleCount samples or
// FdtdGridSettings::maxCellCount cells. Also empty when the request is over
// its budget (estimateWaveField says which limit). These checks come before
// any large allocation and before the walls are fitted; keepGoing and
// progress are not called then. With the reference, keepGoing stops both runs and progress
// counts the updates of both (room first, then the reference); completed is
// true only when both ran to the end.
[[nodiscard]] std::optional<WaveFieldResult> simulateWaveField (const WaveFieldRequest& request, const std::function<bool()>& keepGoing = {},
                                                                const std::function<void (double)>& progress = {});

} // namespace spatial
