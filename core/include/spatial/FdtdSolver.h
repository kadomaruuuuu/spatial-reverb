#pragma once

#include "spatial/AcousticExcitation.h"
#include "spatial/AcousticReceiver.h"
#include "spatial/FdtdBoundaryCondition.h"
#include "spatial/FdtdGrid.h"

#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace spatial
{

// The reference solver of the low-frequency wave simulation
// (docs/acoustic-model.md 8.2, docs/fdtd-numerical-scheme.md 3): the
// second-order pressure-only leapfrog on the 7-point stencil, in double
// precision, on the calling thread.
//
// Each step computes, for every cell,
//   p^{n+1} = 2 p^n - p^{n-1}
//           + sum over the axes a of lambda_a^2 ((p_next - p) + (p_prev - p))
//           + (added source term),
// where a neighbour beyond a wall counts as the cell itself, so its term is
// exactly 0: no flow through a rigid wall (fdtd-numerical-scheme.md 3.4).
// The cells at absorbing walls are then corrected by FdtdBoundaryCondition
// (docs/acoustic-model.md 8.9). With six rigid walls nothing is corrected
// and the result is that of LF-Step 1 bit for bit.
class FdtdSolver
{
public:
    // A solver at step 0 with p^0 = p^{-1} = 0 and the walls at rest. A wall
    // whose admittance is not valid (BoundaryAdmittance::valid) is treated
    // as rigid; the entry (simulateWaveField) only passes valid ones.
    explicit FdtdSolver (const FdtdGrid& grid, const FdtdWalls& walls = {});

    [[nodiscard]] const FdtdGrid& grid() const noexcept { return cells; }

    // n of current().
    [[nodiscard]] std::size_t step() const noexcept { return stepIndex; }

    // p^n and p^{n-1}, laid out as FdtdGrid::cellIndex.
    [[nodiscard]] std::span<const double> current() const noexcept { return fieldCurrent; }
    [[nodiscard]] std::span<const double> previous() const noexcept { return fieldPrevious; }

    // Sets p^n and p^{n-1} (initial conditions for tests). Returns false and
    // changes nothing when a size differs from the cell count. The wall
    // state is not changed.
    bool setState (std::span<const double> currentField, std::span<const double> previousField);

    // Computes p^{n+1}, adds amountPa * w_j to each cell j of injection, and
    // moves on to step n + 1. For a point source, amountPa is
    // pointSourceGain(grid) * s^n.
    void advance (std::span<const FdtdCellWeight> injection, double amountPa) noexcept;
    void advance() noexcept { advance ({}, 0.0); }

    // The quantity the scheme conserves between p^{n-1} and p^n (Pa^2 m):
    //   E^{n-1/2} = (V / 2) [ sum_j (p^n_j - p^{n-1}_j)^2 / (c dt)^2
    //                       + sum_a (1 / d_a^2) sum over the inner faces
    //                         normal to a of (p^n_j - p^n_k)(p^{n-1}_j - p^{n-1}_k) ]
    //             + (energy stored in the walls, FdtdBoundaryCondition::energy).
    // Constant with rigid or lossless walls and never increasing with
    // absorbing ones, while no source is active (docs/acoustic-model.md 8.5,
    // 8.9).
    [[nodiscard]] double energy() const noexcept;

    // The part of energy() stored in the walls.
    [[nodiscard]] double wallEnergy() const noexcept { return boundary.energy(); }

    // Doubles of wall state.
    [[nodiscard]] std::size_t wallStateSize() const noexcept { return boundary.stateSize(); }

private:
    FdtdGrid cells;
    FdtdBoundaryCondition boundary;
    std::vector<double> fieldCurrent;
    std::vector<double> fieldPrevious;
    std::size_t stepIndex = 0;
};

struct FdtdRunResult
{
    // receiverSignals[r][n] = pressure at receiver r at time n dt (Pa), with
    // p^0 = 0. Shorter than requested when the run was stopped.
    std::vector<std::vector<double>> receiverSignals;
    std::size_t samples = 0;
    bool completed = false;
};

// Runs a fresh solver with one point source and records sampleCount samples
// (p^0 .. p^{sampleCount-1}) at each receiver. keepGoing, if given, is asked
// before each step and stops the run when it returns false; progress, if
// given, receives the fraction of samples recorded after each step.
[[nodiscard]] FdtdRunResult runFdtd (const FdtdGrid& grid, const FdtdWalls& walls, const AcousticExcitation& source,
                                     std::span<const AcousticReceiver> receivers, std::size_t sampleCount,
                                     const std::function<bool()>& keepGoing = {}, const std::function<void (double)>& progress = {});

// The same with six rigid walls.
[[nodiscard]] FdtdRunResult runFdtd (const FdtdGrid& grid, const AcousticExcitation& source, std::span<const AcousticReceiver> receivers,
                                     std::size_t sampleCount, const std::function<bool()>& keepGoing = {},
                                     const std::function<void (double)>& progress = {});

} // namespace spatial
