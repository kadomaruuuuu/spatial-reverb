#pragma once

#include "spatial/RoomModel.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <optional>

namespace spatial
{

// The grid of the low-frequency wave simulation (docs/acoustic-model.md 8.1,
// docs/fdtd-numerical-scheme.md 2 and 4).
//
// The box room 0 <= x <= W, 0 <= y <= D, 0 <= z <= H is cut into
// N_x * N_y * N_z box cells. The walls lie on the cell faces and each cell
// holds one pressure value at its centre ((i + 1/2) dx, (j + 1/2) dy,
// (k + 1/2) dz). The spacing is chosen per axis so that N_a * d_a = L_a
// exactly.

inline constexpr std::size_t fdtdAxisCount = 3;

struct FdtdGridSettings
{
    // Grid points per wavelength at maximumFrequencyHz (N_lambda). The
    // owner chose 8 (2026-12-05) from the LF-Step 1 convergence check: the
    // smallest of 6, 8, 10, 12 and 16 that keeps every mode up to the
    // maximum frequency within 2 % of the continuous one
    // (fdtd-numerical-scheme.md 5.4, 14.2).
    static constexpr double defaultPointsPerWavelength = 8.0;
    // Below 2 points per wavelength the grid cannot hold the frequency at all.
    static constexpr double minPointsPerWavelength = 2.0;
    // Fraction of the stability limit used for the time step (fdtd-numerical-scheme.md 4.3).
    static constexpr double courantSafetyFactor = 0.95;
    // Lower limit of the cells per axis (decided in LF-Step 1,
    // fdtd-numerical-scheme.md 2.1): small rooms cost little, and with 8
    // cells a 1 m room has a spacing of 0.125 m, finer than the 0.17 m
    // between the two stereo receivers.
    static constexpr std::size_t minCellsPerAxis = 8;
    // Guard against sizes that cannot be allocated (2^28 cells, 4 GiB for
    // the two double arrays). The real budget is set in LF-Step 5.
    static constexpr std::size_t maxCellCount = std::size_t { 1 } << 28;

    double maximumFrequencyHz = 200.0;
    double pointsPerWavelength = defaultPointsPerWavelength;
};

// One of the eight cells a point is spread over, with its weight.
struct FdtdCellWeight
{
    std::size_t cell = 0;
    double weight = 0.0;
};

// The trilinear weights of a point (fdtd-numerical-scheme.md 6.3 and 7). They
// add up to 1. A weight that falls on a cell outside a wall is moved to the
// mirror cell inside, so the same cell can appear more than once.
using FdtdPointWeights = std::array<FdtdCellWeight, 8>;

class FdtdGrid
{
public:
    // Rounding allowance of the stability check.
    static constexpr double stabilityTolerance = 1e-12;

    // The grid for a maximum frequency (fdtd-numerical-scheme.md 2.1, 4.1):
    //   h = c / (f_max N_lambda), N_a = max(ceil(L_a / h), minCellsPerAxis),
    //   d_a = L_a / N_a, dt = 0.95 / (c sqrt(1/dx^2 + 1/dy^2 + 1/dz^2)).
    // Empty when a value is not finite or not positive, when the points per
    // wavelength are below the minimum, when the grid has more than
    // maxCellCount cells, or when the time step or the sample rate 1 / dt is
    // not positive and finite (a room so small that 1 / d^2 overflows).
    [[nodiscard]] static std::optional<FdtdGrid> create (const RoomDimensions& room, double speedOfSoundMetresPerSecond,
                                                         const FdtdGridSettings& settings);

    // A grid with the cell counts and the time step given directly, for
    // tests (for example a Courant number of 1 in a tube of one cell's cross
    // section). Empty when a value (or the sample rate 1 / dt) is not finite
    // or not positive, when a cell count is 0, when the grid has more than
    // maxCellCount cells, or
    // when the time step breaks the stability condition
    //   c^2 dt^2 sum(1 / d_a^2) <= 1 (+ stabilityTolerance),
    // where the sum runs over the axes with at least two cells: an axis of
    // one cell between two rigid walls has no pressure difference and adds
    // no term to the update.
    [[nodiscard]] static std::optional<FdtdGrid> withTimeStep (const RoomDimensions& room, std::array<std::size_t, fdtdAxisCount> cellCounts,
                                                               double speedOfSoundMetresPerSecond, double timeStepSeconds);

    // A grid with this grid's spacing, time step and speed of sound, copied
    // exactly, and other cell counts: the box N_a d_a along each axis. The
    // free-field reference of the low-frequency IR is computed on it, so
    // that it is the same discrete system as the room (hybrid-ir-design.md
    // 4.2). Empty when a count is 0 or the grid would have more than
    // maxCellCount cells. The stability number may differ from this grid's
    // only through the axes with a single cell.
    [[nodiscard]] std::optional<FdtdGrid> withCellCounts (std::array<std::size_t, fdtdAxisCount> cellCounts) const;

    [[nodiscard]] const RoomDimensions& dimensions() const noexcept { return room; }
    [[nodiscard]] double speedOfSound() const noexcept { return soundSpeed; }

    [[nodiscard]] std::size_t cellCount (std::size_t axis) const noexcept { return counts[axis]; }
    [[nodiscard]] const std::array<std::size_t, fdtdAxisCount>& cellCounts() const noexcept { return counts; }
    [[nodiscard]] std::size_t cellCount() const noexcept { return counts[0] * counts[1] * counts[2]; }

    [[nodiscard]] double spacingM (std::size_t axis) const noexcept { return spacings[axis]; }
    [[nodiscard]] const std::array<double, fdtdAxisCount>& spacingsM() const noexcept { return spacings; }
    [[nodiscard]] double cellVolumeM3() const noexcept { return spacings[0] * spacings[1] * spacings[2]; }

    [[nodiscard]] double timeStepSeconds() const noexcept { return timeStep; }
    [[nodiscard]] double sampleRateHz() const noexcept { return 1.0 / timeStep; }

    // lambda_a^2 = (c dt / d_a)^2.
    [[nodiscard]] double courantSquared (std::size_t axis) const noexcept { return courant2[axis]; }

    // c^2 dt^2 sum(1 / d_a^2) over the axes with at least two cells. At most
    // 1 for a stable grid; 0.95^2 for a grid from create().
    [[nodiscard]] double stabilityNumber() const noexcept;

    // Points per wavelength at frequencyHz on the coarsest axis:
    // c / (f max(d_a)).
    [[nodiscard]] double pointsPerWavelength (double frequencyHz) const noexcept;

    // Index of cell (i, j, k): i + N_x (j + N_y k).
    [[nodiscard]] std::size_t cellIndex (std::size_t i, std::size_t j, std::size_t k) const noexcept
    {
        return i + counts[0] * (j + counts[1] * k);
    }

    [[nodiscard]] Vec3 cellCentreM (std::size_t i, std::size_t j, std::size_t k) const noexcept;

    // The trilinear weights of a point. Coordinates are clamped into the
    // room; a NaN coordinate becomes 0.
    [[nodiscard]] FdtdPointWeights pointWeights (const Vec3& positionM) const noexcept;

    // Phase velocity of a plane wave of frequencyHz travelling along
    // direction (need not be unit), from the dispersion relation
    // (fdtd-numerical-scheme.md 5.1):
    //   sin^2(w dt / 2) = sum_a lambda_a^2 sin^2(k_a d_a / 2).
    // NaN when the frequency is not below the highest frequency the grid
    // carries in that direction, or when direction is zero.
    [[nodiscard]] double phaseVelocity (double frequencyHz, const Vec3& direction) const noexcept;

    // Magnitude of the group velocity d(omega)/dk of a plane wave of
    // frequencyHz whose wave vector points along direction (need not be
    // unit), from the dispersion relation (fdtd-numerical-scheme.md 5.5):
    //   d(omega)/dk_a = c^2 dt sin(k_a d_a) / (d_a sin(omega dt)),
    // |v_g| = sqrt(sum_a (d(omega)/dk_a)^2). Along an axis it is
    // c cos(k d / 2) / cos(omega dt / 2). NaN where phaseVelocity is NaN.
    [[nodiscard]] double groupVelocity (double frequencyHz, const Vec3& direction) const noexcept;

    // The smallest of the three axial group velocities at frequencyHz: the
    // slowest the energy of that frequency travels on this grid (the axes
    // are the slowest directions, fdtd-numerical-scheme.md 5.5). NaN when the
    // frequency does not propagate along every axis.
    [[nodiscard]] double slowestAxialGroupVelocity (double frequencyHz) const noexcept;

    // Bytes of the two pressure arrays (double).
    [[nodiscard]] std::size_t pressureMemoryBytes() const noexcept { return 2 * cellCount() * sizeof (double); }

private:
    FdtdGrid (const RoomDimensions& roomSize, std::array<std::size_t, fdtdAxisCount> cellCounts, double speed, double step) noexcept;
    FdtdGrid (std::array<std::size_t, fdtdAxisCount> cellCounts, std::array<double, fdtdAxisCount> spacing, double speed, double step) noexcept;

    // The wave number along the unit direction for omega (bisection on the
    // dispersion relation); NaN when the frequency does not propagate.
    [[nodiscard]] double waveNumber (double omega, const std::array<double, fdtdAxisCount>& unit) const noexcept;

    RoomDimensions room;
    double soundSpeed = 0.0;
    std::array<std::size_t, fdtdAxisCount> counts {};
    std::array<double, fdtdAxisCount> spacings {};
    std::array<double, fdtdAxisCount> courant2 {};
    double timeStep = 0.0;
};

} // namespace spatial
