#pragma once

#include "spatial/AcousticImpedanceModel.h"
#include "spatial/AcousticMaterial.h"
#include "spatial/ModalAnalyzer.h"
#include "spatial/RoomModel.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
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

// A frequency of the slices' level maps (LF-Step 7c; WaveFieldSliceRequest).
struct WaveFieldSliceFrequency
{
    double frequencyHz = 0.0;
    // The rigid box's modes at this frequency (several when they coincide,
    // as in a cube); empty for a point of the 1/6-octave series.
    std::vector<ModeOrder> modes;

    bool operator== (const WaveFieldSliceFrequency&) const = default;
};

// The slices of the field to record during the room's run (LF-Step 7c,
// docs/wave-acoustics-design.md 9.1; owner's decision, 2026-12-08): the
// three planes of cells through the cell that contains throughM, normal to
// z (xy), y (xz) and x (yz). On them it keeps
// - frames: the pressure every frameIntervalSeconds from the excitation's
//   centre up to frameEndSeconds (not included), 8 bits per value
//   (encodeWaveFieldFrame);
// - level maps: for each frequency, the level of the pressure relative to
//   the free field 1 m from the source (the field's discrete-time Fourier
//   transform over the run, its end faded, divided by the excitation's;
//   acoustic-model.md 8.15).
// Recording only reads the pressure: the receiver signals and the reference
// are the same to the bit with or without it.
struct WaveFieldSliceRequest
{
    static constexpr double defaultFrameIntervalSeconds = 0.001;
    static constexpr double defaultFrameEndSeconds = 0.2;
    // The limits of one result (owner's decision, 2026-12-08): the frames'
    // codes (one byte each) and the maps' levels (4 bytes each). Over them,
    // the cells are averaged in blocks of n x n (WaveFieldSlices).
    static constexpr std::size_t defaultMaxFrameBytes = std::size_t { 6 } * 1024 * 1024;
    static constexpr std::size_t defaultMaxLevelBytes = std::size_t { 2 } * 1024 * 1024;
    // Guards against requests far from any use.
    static constexpr std::size_t maxFrequencyCount = 256;
    static constexpr std::size_t maxFrameCount = 10000;

    // The point the three planes go through (the plug-in: the listener).
    Vec3 throughM;
    // At most maxFrequencyCount, each finite, above 0 and at most the
    // request's maximumFrequencyHz (waveFieldSliceFrequencies).
    std::vector<WaveFieldSliceFrequency> frequencies;
    double frameIntervalSeconds = defaultFrameIntervalSeconds;
    double frameEndSeconds = defaultFrameEndSeconds;
    std::size_t maxFrameBytes = defaultMaxFrameBytes;
    std::size_t maxLevelBytes = defaultMaxLevelBytes;

    bool operator== (const WaveFieldSliceRequest&) const = default;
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

    // The slices to record during the room's run (LF-Step 7c); none by
    // default. They change nothing else of the result.
    std::optional<WaveFieldSliceRequest> slices;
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

// The three planes of the slices, in this order (WaveFieldSlices::slices).
enum class WaveFieldSlicePlane
{
    xy, // normal to z: the view from above
    xz, // normal to y: the view from the front
    yz  // normal to x: the view from the side
};
inline constexpr std::size_t waveFieldSliceCount = 3;

// One plane of cells of the slices.
struct WaveFieldSlice
{
    WaveFieldSlicePlane plane = WaveFieldSlicePlane::xy;
    // The axis normal to the plane (2, 1, 0) and the two axes in it, the
    // lower first (x and y, x and z, y and z): the horizontal and the
    // vertical axis of the view the plane is drawn in.
    std::size_t normalAxis = 2;
    std::array<std::size_t, 2> axes {};
    // The layer of cells along the normal (the one containing throughM) and
    // the position of its centre.
    std::size_t layer = 0;
    double positionM = 0.0;
    // Blocks of the frames and of the maps along axes[0] and axes[1]: block
    // (a, b) of a size n averages the cells a n .. a n + n - 1 along axes[0]
    // and b n .. b n + n - 1 along axes[1] that exist (the last blocks may
    // be narrower), in the layer.
    std::array<std::size_t, 2> frameCounts {};
    std::array<std::size_t, 2> levelCounts {};
    // frames[f B + b A + a] with A = frameCounts[0], B = A frameCounts[1]:
    // the code of block (a, b) in frame f (decodeWaveFieldFrame with
    // WaveFieldSlices::framePeaksPa[f]).
    std::vector<std::int8_t> frames;
    // levelsDb[q B + b A + a] with A and B of levelCounts: the level of
    // block (a, b) at frequency q, in dB relative to the free field 1 m from
    // the source. Where the transform is 0, lowestWaveFieldLevelDb.
    std::vector<float> levelsDb;
};

// The level given to a block whose transform is 0 (in place of -infinity).
inline constexpr float lowestWaveFieldLevelDb = -400.0f;

// The slices of one run (WaveFieldSliceRequest). Shared, never changed once
// made: the cache and the plug-in's display read the same one.
struct WaveFieldSlices
{
    WaveFieldSliceRequest request;
    // The room's grid.
    std::array<std::size_t, 3> cellCounts {};
    std::array<double, 3> spacingM {};
    // The cells containing throughM and the source.
    std::array<std::size_t, 3> throughCell {};
    std::array<std::size_t, 3> sourceCell {};
    std::array<WaveFieldSlice, waveFieldSliceCount> slices;
    // The sizes of the blocks, in cells: the smallest that keeps the codes
    // and the levels within the request's limits; for the maps, at least
    // the largest that keeps a block within 1/8 of the shortest wavelength
    // of the frequencies (WaveFieldSliceRequest).
    std::size_t frameBlock = 1;
    std::size_t levelBlock = 1;

    // The frames: their times after the excitation's centre (the field of
    // the step nearest to it), the largest magnitude of each over the three
    // planes (the scale of its codes), and the largest over every frame
    // without the blocks near the source (a cell of the block within 2
    // cells of the source's cell along every axis), or with them when every
    // block is near.
    std::vector<double> frameTimesSeconds;
    std::vector<float> framePeaksPa;
    double frameDisplayPeakPa = 0.0;

    // The maps: per frequency, the highest level of the three planes
    // without the blocks near the source (as above). The transform sums the
    // field every sumInterval steps, the last tenth of the run faded by a
    // half cosine (acoustic-model.md 8.15).
    std::vector<float> levelPeaksDb;
    std::size_t sumInterval = 1;

    // The bytes of the codes, the levels and the per-frame and
    // per-frequency values (what SimulationCache counts).
    [[nodiscard]] std::size_t bytes() const noexcept;
};

// The 8-bit code of a frame value (mu-law with mu = 255 on 127 steps each
// side of 0): with x = min(|v| / peak, 1) and the thresholds
//   T_k = ((1 + mu)^((k - 1/2) / 127) - 1) / mu,  k = 1 .. 127,
// the code is the number of thresholds at or below x, with the sign of v
// (127 rounds 127 ln(1 + mu x) / ln(1 + mu) to the nearest step). 0 when
// peak is not positive or a value is not finite.
inline constexpr double waveFieldFrameMu = 255.0;
[[nodiscard]] std::int8_t encodeWaveFieldFrame (double valuePa, double peakPa) noexcept;
// The codes of values with one peak: codes[i] = encodeWaveFieldFrame
// (values[i], peakPa), for the first min(sizes) values.
void encodeWaveFieldFrames (std::span<const float> valuesPa, double peakPa, std::span<std::int8_t> codes) noexcept;
// peak ((1 + mu)^(|q| / 127) - 1) / mu with the sign of q. Within
// 0.0224 (|v| + peak / mu) of the value encoded (for |v| <= peak).
[[nodiscard]] double decodeWaveFieldFrame (std::int8_t code, double peakPa) noexcept;

// The frequencies of the plug-in's level maps (owner's decision,
// 2026-12-08): the 16 lowest distinct frequencies of the rigid box's modes
// up to upperHz (modes within a relative 1e-9 of each other count as one),
// and 20 2^(k/6) Hz up to upperHz, in ascending order (a point of the
// series that is a mode's frequency is that mode's entry). Empty when a
// value is not finite or not positive.
inline constexpr std::size_t waveFieldSliceModeCount = 16;
inline constexpr double waveFieldSliceSeriesStartHz = 20.0;
[[nodiscard]] std::vector<WaveFieldSliceFrequency> waveFieldSliceFrequencies (const RoomDimensions& room, double speedOfSoundMetresPerSecond,
                                                                              double upperHz);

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

    // The slices (WaveFieldRequest::slices) of a complete room's run; null
    // when none were requested or the room's run was stopped.
    std::shared_ptr<const WaveFieldSlices> slices;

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
    // The slices (LF-Step 7c): the memory of their recording during the
    // room's run (the frames as 4-byte floats, the transform's sums, 16
    // bytes per block and frequency, and the means of 8 sums waiting to be
    // added, 8 bytes per block each) and of the result kept
    // (WaveFieldSlices::bytes); 0 without them.
    std::size_t sliceRecordingBytes = 0;
    std::size_t sliceResultBytes = 0;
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
    // The slices add their recording and their result to the room's phase
    // and their result to the reference's (LF-Step 7c).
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
// FdtdGridSettings::maxCellCount cells. With slices also when their point
// is outside the room or not finite, there are more than maxFrequencyCount
// frequencies or one is not finite, not positive or above the maximum
// frequency, the frame interval is not finite or not positive, the end of
// the frames is not finite, negative or above maxDurationSeconds, there
// would be more than maxFrameCount frames, or even blocks as large as the
// grid would exceed a limit. Also empty when the request is over
// its budget (estimateWaveField says which limit). These checks come before
// any large allocation and before the walls are fitted; keepGoing and
// progress are not called then. With the reference, keepGoing stops both runs and progress
// counts the updates of both (room first, then the reference); completed is
// true only when both ran to the end.
[[nodiscard]] std::optional<WaveFieldResult> simulateWaveField (const WaveFieldRequest& request, const std::function<bool()>& keepGoing = {},
                                                                const std::function<void (double)>& progress = {});

} // namespace spatial
