#include "spatial/FdtdSolver.h"

#include <algorithm>
#include <utility>

namespace spatial
{

FdtdSolver::FdtdSolver (const FdtdGrid& grid, const FdtdWalls& walls)
    : cells (grid), boundary (grid, walls), fieldCurrent (grid.cellCount(), 0.0), fieldPrevious (grid.cellCount(), 0.0)
{
}

bool FdtdSolver::setState (std::span<const double> currentField, std::span<const double> previousField)
{
    if (currentField.size() != fieldCurrent.size() || previousField.size() != fieldPrevious.size())
        return false;
    std::copy (currentField.begin(), currentField.end(), fieldCurrent.begin());
    std::copy (previousField.begin(), previousField.end(), fieldPrevious.begin());
    return true;
}

void FdtdSolver::advance (std::span<const FdtdCellWeight> injection, double amountPa) noexcept
{
    const auto nx = cells.cellCount (0);
    const auto ny = cells.cellCount (1);
    const auto nz = cells.cellCount (2);
    const auto plane = nx * ny;
    const auto lx = cells.courantSquared (0);
    const auto ly = cells.courantSquared (1);
    const auto lz = cells.courantSquared (2);

    const double* const current = fieldCurrent.data();
    double* const nextField = fieldPrevious.data(); // p^{n-1} is overwritten with p^{n+1}
    if (! boundary.rigid())
        boundary.keepPrevious (fieldPrevious);

    for (std::size_t k = 0; k < nz; ++k)
        for (std::size_t j = 0; j < ny; ++j)
        {
            const auto rowStart = nx * (j + ny * k);
            const double* const row = current + rowStart;
            // A neighbour row beyond a wall is the row itself: its difference is 0.
            const double* const yMinus = j > 0 ? row - nx : row;
            const double* const yPlus = j + 1 < ny ? row + nx : row;
            const double* const zMinus = k > 0 ? row - plane : row;
            const double* const zPlus = k + 1 < nz ? row + plane : row;
            double* const next = nextField + rowStart;

            const auto update = [&] (std::size_t i, double xMinus, double xPlus) noexcept
            {
                const auto p = row[i];
                const auto laplacian = lx * ((xPlus - p) + (xMinus - p))
                                     + ly * ((yPlus[i] - p) + (yMinus[i] - p))
                                     + lz * ((zPlus[i] - p) + (zMinus[i] - p));
                next[i] = 2.0 * p - next[i] + laplacian;
            };

            if (nx == 1)
            {
                update (0, row[0], row[0]);
                continue;
            }
            update (0, row[0], row[1]);
            for (std::size_t i = 1; i + 1 < nx; ++i)
                update (i, row[i - 1], row[i + 1]);
            update (nx - 1, row[nx - 2], row[nx - 1]);
        }

    for (const auto& [cell, weight] : injection)
        if (cell < fieldPrevious.size())
            nextField[cell] += amountPa * weight;

    if (! boundary.rigid())
        boundary.apply (fieldCurrent, fieldPrevious);

    std::swap (fieldCurrent, fieldPrevious);
    ++stepIndex;
}

double FdtdSolver::energy() const noexcept
{
    const auto nx = cells.cellCount (0);
    const auto ny = cells.cellCount (1);
    const auto nz = cells.cellCount (2);
    const auto c = cells.speedOfSound();
    const auto dt = cells.timeStepSeconds();

    double change = 0.0;
    for (std::size_t index = 0; index < fieldCurrent.size(); ++index)
    {
        const auto difference = fieldCurrent[index] - fieldPrevious[index];
        change += difference * difference;
    }

    const std::array<std::size_t, fdtdAxisCount> strides { 1, nx, nx * ny };
    double faces = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto stride = strides[axis];
        const auto spacing = cells.spacingM (axis);
        double sum = 0.0;
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i)
                {
                    const std::array<std::size_t, fdtdAxisCount> position { i, j, k };
                    if (position[axis] + 1 >= cells.cellCount (axis))
                        continue;
                    const auto here = cells.cellIndex (i, j, k);
                    const auto there = here + stride;
                    sum += (fieldCurrent[here] - fieldCurrent[there]) * (fieldPrevious[here] - fieldPrevious[there]);
                }
        faces += sum / (spacing * spacing);
    }

    return 0.5 * cells.cellVolumeM3() * (change / (c * c * dt * dt) + faces) + boundary.energy();
}

FdtdRunResult runFdtd (const FdtdGrid& grid, const AcousticExcitation& source, std::span<const AcousticReceiver> receivers,
                       std::size_t sampleCount, const std::function<bool()>& keepGoing, const std::function<void (double)>& progress)
{
    return runFdtd (grid, FdtdWalls {}, source, receivers, sampleCount, keepGoing, progress);
}

FdtdRunResult runFdtd (const FdtdGrid& grid, const FdtdWalls& walls, const AcousticExcitation& source,
                       std::span<const AcousticReceiver> receivers, std::size_t sampleCount, const std::function<bool()>& keepGoing,
                       const std::function<void (double)>& progress)
{
    FdtdRunResult result;
    result.receiverSignals.resize (receivers.size());
    for (auto& signal : result.receiverSignals)
        signal.assign (sampleCount, 0.0);

    FdtdSolver solver (grid, walls);
    for (std::size_t n = 0; n < sampleCount; ++n)
    {
        if (keepGoing && ! keepGoing())
        {
            for (auto& signal : result.receiverSignals)
                signal.resize (n);
            result.samples = n;
            return result;
        }

        // p^n comes from the step that adds s^{n-1}.
        if (n > 0)
            solver.advance (source.weights(), source.gain() * source.value (n - 1));

        for (std::size_t r = 0; r < receivers.size(); ++r)
            result.receiverSignals[r][n] = receivers[r].read (solver.current());

        if (progress)
            progress (static_cast<double> (n + 1) / static_cast<double> (sampleCount));
    }

    result.samples = sampleCount;
    result.completed = true;
    return result;
}

} // namespace spatial
