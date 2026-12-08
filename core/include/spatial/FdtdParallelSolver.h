#pragma once

#include "spatial/AcousticExcitation.h"
#include "spatial/AcousticReceiver.h"
#include "spatial/FdtdBoundaryCondition.h"
#include "spatial/FdtdGrid.h"
#include "spatial/FdtdSolver.h"
#include "spatial/SpinYieldBarrier.h"

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <thread>
#include <vector>

namespace spatial
{

class FdtdSliceRecorder;

// The solver of the wave simulation (simulateWaveField; LF-Step 5,
// docs/fdtd-numerical-scheme.md 15): the update of FdtdSolver with the
// memory layout and the loops rearranged, on one or more threads. FdtdSolver
// stays as the reference it is compared with.
//
// Its fields are those of FdtdSolver bit for bit, for every thread count
// (owner's decision, 2026-12-07): every cell is computed by the same
// operations in the same order as there; only the layout of the wall data
// and which thread computes which cell differ.
//
// - The interior: the rigid-wall update row by row, as FdtdSolver.
// - The walls: the cells at absorbing walls are grouped by the set of faces
//   they lie on (at most 26 groups: 6 faces, 12 edges, 8 corners). The
//   cells of a group share their coefficients, which are stored once per
//   group, and their state is kept in plain arrays, one per branch and
//   quantity, in place of FdtdBoundaryCondition's per-cell entries and
//   per-face vectors of branches. The cells of a group are corrected in
//   blocks, each operation of the formula for the whole block before the
//   next, so the compiler can vectorise across cells while each cell sees
//   the same operations in the same order. p^{n-1} of a wall cell is the
//   p^n its correction read one step before, so it is not copied from the
//   field before the update.
//
// Threads: the constructor starts threadCount - 1 workers and the
// destructor stops them; the thread that calls advance is the remaining
// one. The z planes are cut into threadCount slabs of consecutive planes
// and the wall cells into threadCount ranges of about the same work. One
// step:
//   1. each thread updates the planes of its slab and adds the source to
//      the cells of its slab (in the order of the injection);
//   2. barrier; each thread corrects the wall cells of its range;
//   3. barrier; advance returns on the calling thread.
// The workers then wait at a third barrier for the next advance (or the
// destructor). A slices' recorder (setRecorder) reads p^n at the start of
// phase 1 on every thread. The barriers are SpinYieldBarrier: std::barrier until
// 2026-12-07, whose waits were very slow on macOS with more threads than
// processors (docs/wave-acoustics-benchmark.md 12). With one thread there
// are no workers and no barriers.
class FdtdParallelSolver
{
public:
    // Most threads of one solver.
    static constexpr std::size_t maxThreadCount = 256;

    // A solver at step 0 with p^0 = p^{-1} = 0 and the walls at rest, as
    // FdtdSolver. threadCount is clamped to [1, maxThreadCount]; more
    // threads than z planes are allowed (the extra ones update no plane but
    // still take wall cells). An invalid wall is treated as rigid, as in
    // FdtdSolver. Throws what std::thread throws when a worker cannot be
    // started (the workers already started are stopped first).
    FdtdParallelSolver (const FdtdGrid& grid, const FdtdWalls& walls = {}, std::size_t threadCount = 1);
    ~FdtdParallelSolver();

    FdtdParallelSolver (const FdtdParallelSolver&) = delete;
    FdtdParallelSolver& operator= (const FdtdParallelSolver&) = delete;

    [[nodiscard]] const FdtdGrid& grid() const noexcept { return cells; }
    [[nodiscard]] std::size_t threadCount() const noexcept { return threads; }

    // n of current().
    [[nodiscard]] std::size_t step() const noexcept { return stepIndex; }

    // p^n and p^{n-1}, laid out as FdtdGrid::cellIndex.
    [[nodiscard]] std::span<const double> current() const noexcept { return { fieldCurrent, cells.cellCount() }; }
    [[nodiscard]] std::span<const double> previous() const noexcept { return { fieldPrevious, cells.cellCount() }; }

    // As FdtdSolver::setState. The wall state is not changed.
    bool setState (std::span<const double> currentField, std::span<const double> previousField);

    // As FdtdSolver::advance: computes p^{n+1}, adds amountPa * w_j to each
    // cell j of injection, and moves on to step n + 1. Call from one thread
    // at a time.
    void advance (std::span<const FdtdCellWeight> injection, double amountPa) noexcept;
    void advance() noexcept { advance ({}, 0.0); }

    // The slices' recorder (LF-Step 7c): at the start of each step (phase 1)
    // every thread passes p^n to recorder->observe with its index, before
    // it updates its planes. p^n is not written during the step, so the
    // fields stay the same to the bit. Set it before the first advance; null
    // records nothing.
    void setRecorder (FdtdSliceRecorder* recorder) noexcept { sliceRecorder = recorder; }

    // Doubles of wall state (the same as FdtdSolver::wallStateSize).
    [[nodiscard]] std::size_t wallStateSize() const noexcept { return wallState.size(); }

    // Worker threads of all solvers of the process that have started and not
    // yet finished (for the tests: a run leaves none behind).
    [[nodiscard]] static std::size_t runningWorkers() noexcept;

private:
    // Cells at absorbing walls that lie on the same set of faces.
    struct WallGroup
    {
        std::size_t firstCell = 0; // into wallCells / wallPressureBefore
        std::size_t cellCount = 0;
        // The state from firstState in wallState: for each branch of the
        // group (face after face), three arrays of cellCount doubles: u^n,
        // u^{n-1} and w^n of each cell.
        std::size_t firstState = 0;
        std::size_t branches = 0;
        double inverseDenominator = 1.0; // 1 / (1 + beta)
        std::size_t faces = 0;
        // Per face of the group, in the order of Face: g0, lambda_a / 2 and
        // the range of its branches in branchEta / branchA / branchStiffness.
        std::array<double, spatial::faceCount> conductance {};
        std::array<double, spatial::faceCount> halfCourant {};
        std::array<std::size_t, spatial::faceCount> firstBranch {};
        std::array<std::size_t, spatial::faceCount> branchCount {};
    };

    // A thread's share of one step.
    struct Share
    {
        std::size_t firstPlane = 0;
        std::size_t planeCount = 0;
        std::size_t firstWallCell = 0; // in the order of the groups
        std::size_t wallCellCount = 0;
    };

    void updatePlanes (const Share& share) noexcept;
    void correctWalls (const Share& share) noexcept;
    void work (std::size_t thread) noexcept;
    void stopWorkers() noexcept;

    FdtdGrid cells;
    std::vector<double> fieldA;
    std::vector<double> fieldB;
    double* fieldCurrent = nullptr;
    double* fieldPrevious = nullptr;
    std::size_t stepIndex = 0;

    std::vector<WallGroup> wallGroups;
    std::vector<std::size_t> wallCells; // cell index per wall cell, group after group
    std::vector<double> wallPressureBefore; // p^{n-1} per wall cell
    std::vector<double> wallState;
    std::vector<double> branchEta;
    std::vector<double> branchA;
    std::vector<double> branchStiffness;
    double halfTimeStep = 0.0;

    std::size_t threads = 1;
    std::vector<Share> shares;
    // Set by advance before the first barrier, read by the workers after it.
    std::span<const FdtdCellWeight> stepInjection;
    double stepAmount = 0.0;
    FdtdSliceRecorder* sliceRecorder = nullptr;
    bool stopping = false;
    SpinYieldBarrier stepBarrier;
    std::vector<std::thread> workers;
};

// runFdtd on threadCount threads with FdtdParallelSolver: the same signals,
// samples, completion and calls of keepGoing and progress (on the calling
// thread, between the steps). threadCount is clamped as in the solver. The
// workers are started for the run and stopped before it returns, also when
// keepGoing stops it. A recorder, if given, observes p^0 .. p^{N-1} (the
// last on the calling thread after the last step, when the run completes);
// its threadCount must be at least the solver's.
[[nodiscard]] FdtdRunResult runFdtdParallel (const FdtdGrid& grid, const FdtdWalls& walls, const AcousticExcitation& source,
                                             std::span<const AcousticReceiver> receivers, std::size_t sampleCount, std::size_t threadCount,
                                             const std::function<bool()>& keepGoing = {}, const std::function<void (double)>& progress = {},
                                             FdtdSliceRecorder* recorder = nullptr);

} // namespace spatial
