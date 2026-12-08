#include "spatial/FdtdParallelSolver.h"

#include "spatial/FdtdSliceRecorder.h"

#include <algorithm>
#include <atomic>
#include <utility>

namespace spatial
{
namespace
{
std::atomic<std::size_t> workersRunning { 0 };

// The axis normal to a face (as FdtdBoundaryCondition).
constexpr std::array<std::size_t, faceCount> faceAxis { 0, 0, 1, 1, 2, 2 };

std::size_t clampThreads (std::size_t count) noexcept
{
    return std::clamp<std::size_t> (count, 1, FdtdParallelSolver::maxThreadCount);
}

// The faces cell (i, j, k) lies on: bit faceIndex(f) for each face f.
unsigned facesOfCell (std::size_t i, std::size_t j, std::size_t k, const std::array<std::size_t, fdtdAxisCount>& counts) noexcept
{
    unsigned faces = 0;
    if (i == 0)
        faces |= 1u << faceIndex (Face::left);
    if (i + 1 == counts[0])
        faces |= 1u << faceIndex (Face::right);
    if (j == 0)
        faces |= 1u << faceIndex (Face::front);
    if (j + 1 == counts[1])
        faces |= 1u << faceIndex (Face::back);
    if (k == 0)
        faces |= 1u << faceIndex (Face::floor);
    if (k + 1 == counts[2])
        faces |= 1u << faceIndex (Face::ceiling);
    return faces;
}
} // namespace

FdtdParallelSolver::FdtdParallelSolver (const FdtdGrid& grid, const FdtdWalls& walls, std::size_t threadCount)
    : cells (grid),
      fieldA (grid.cellCount(), 0.0),
      fieldB (grid.cellCount(), 0.0),
      fieldCurrent (fieldA.data()),
      fieldPrevious (fieldB.data()),
      halfTimeStep (0.5 * grid.timeStepSeconds()),
      threads (clampThreads (threadCount)),
      stepBarrier (threads)
{
    const auto& counts = grid.cellCounts();
    const auto nx = counts[0];
    const auto ny = counts[1];
    const auto nz = counts[2];
    const auto dt = grid.timeStepSeconds();

    // The coefficients of each absorbing face, by the same expressions as
    // FdtdBoundaryCondition.
    struct FaceData
    {
        bool absorbing = false;
        double conductance = 0.0;
        double halfCourant = 0.0;
        std::size_t firstBranch = 0;
        std::size_t branchCount = 0;
    };
    std::array<FaceData, faceCount> faceData;
    unsigned absorbingFaces = 0;
    for (const auto face : allFaces)
    {
        const auto f = faceIndex (face);
        const auto& wall = walls[f];
        if (wall.rigid() || ! wall.valid())
            continue;
        auto& data = faceData[f];
        data.absorbing = true;
        data.conductance = wall.conductance;
        data.halfCourant = 0.5 * grid.speedOfSound() * dt / grid.spacingM (faceAxis[f]);
        data.firstBranch = branchEta.size();
        data.branchCount = wall.branches.size();
        for (const auto& branch : wall.branches)
        {
            const auto sum = branch.massSeconds / dt + 0.5 * branch.resistance + 0.25 * branch.stiffnessPerSecond * dt;
            const auto difference = branch.massSeconds / dt - 0.5 * branch.resistance - 0.25 * branch.stiffnessPerSecond * dt;
            branchEta.push_back (1.0 / sum);
            branchA.push_back (difference);
            branchStiffness.push_back (branch.stiffnessPerSecond);
        }
        absorbingFaces |= 1u << f;
    }

    // The wall cells by their set of absorbing faces, each set in index order.
    std::array<std::vector<std::size_t>, std::size_t { 1 } << faceCount> cellsByFaces;
    if (absorbingFaces != 0)
    {
        const auto add = [&] (std::size_t i, std::size_t j, std::size_t k) {
            const auto faces = facesOfCell (i, j, k, counts) & absorbingFaces;
            if (faces != 0)
                cellsByFaces[faces].push_back (grid.cellIndex (i, j, k));
        };
        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
            {
                if (k == 0 || k + 1 == nz || j == 0 || j + 1 == ny)
                {
                    for (std::size_t i = 0; i < nx; ++i)
                        add (i, j, k);
                }
                else
                {
                    add (0, j, k);
                    if (nx > 1)
                        add (nx - 1, j, k);
                }
            }
    }

    std::size_t stateSize = 0;
    for (unsigned faces = 1; faces < cellsByFaces.size(); ++faces)
    {
        const auto& members = cellsByFaces[faces];
        if (members.empty())
            continue;
        WallGroup group;
        group.firstCell = wallCells.size();
        group.cellCount = members.size();
        group.firstState = stateSize;
        double beta = 0.0;
        std::size_t branches = 0;
        for (const auto face : allFaces)
        {
            const auto f = faceIndex (face);
            if ((faces & (1u << f)) == 0)
                continue;
            const auto& data = faceData[f];
            // beta_j = sum_f (lambda_f / 2) (g0_f + sum_m eta_m / 2), summed as in FdtdBoundaryCondition.
            double admittance = data.conductance;
            for (std::size_t m = data.firstBranch; m < data.firstBranch + data.branchCount; ++m)
                admittance += 0.5 * branchEta[m];
            beta += data.halfCourant * admittance;

            group.conductance[group.faces] = data.conductance;
            group.halfCourant[group.faces] = data.halfCourant;
            group.firstBranch[group.faces] = data.firstBranch;
            group.branchCount[group.faces] = data.branchCount;
            ++group.faces;
            branches += data.branchCount;
        }
        group.inverseDenominator = 1.0 / (1.0 + beta);
        group.branches = branches;
        stateSize += 3 * branches * group.cellCount;
        wallCells.insert (wallCells.end(), members.begin(), members.end());
        wallGroups.push_back (group);
    }
    wallState.assign (stateSize, 0.0);
    wallPressureBefore.assign (wallCells.size(), 0.0);

    // The shares: slabs of consecutive z planes, and ranges of wall cells of
    // about the same work (one unit per cell, face and branch).
    shares.resize (threads);
    for (std::size_t t = 0; t < threads; ++t)
    {
        const auto first = t * nz / threads;
        shares[t].firstPlane = first;
        shares[t].planeCount = (t + 1) * nz / threads - first;
    }
    double totalWork = 0.0;
    for (const auto& group : wallGroups)
        totalWork += static_cast<double> (group.cellCount) * static_cast<double> (1 + group.faces + group.branches);
    std::size_t t = 0;
    double assigned = 0.0;
    std::size_t cell = 0;
    for (const auto& group : wallGroups)
    {
        const auto unit = static_cast<double> (1 + group.faces + group.branches);
        for (std::size_t c = 0; c < group.cellCount; ++c, ++cell)
        {
            // Cell `cell` goes to the first thread whose share of the work it is still below.
            while (t + 1 < threads && assigned >= totalWork * static_cast<double> (t + 1) / static_cast<double> (threads))
            {
                ++t;
                shares[t].firstWallCell = cell;
            }
            ++shares[t].wallCellCount;
            assigned += unit;
        }
    }
    for (++t; t < threads; ++t)
        shares[t].firstWallCell = wallCells.size();

    workers.reserve (threads - 1);
    try
    {
        for (std::size_t worker = 1; worker < threads; ++worker)
            workers.emplace_back ([this, worker] { work (worker); });
    }
    catch (...)
    {
        // The workers already started wait at the first barrier: release
        // them with stopping set, without the ones that did not start.
        stopping = true;
        for (auto missing = workers.size() + 1; missing < threads; ++missing)
            stepBarrier.arriveAndDrop();
        stepBarrier.arriveAndWait();
        for (auto& worker : workers)
            worker.join();
        throw;
    }
}

FdtdParallelSolver::~FdtdParallelSolver()
{
    stopWorkers();
}

void FdtdParallelSolver::stopWorkers() noexcept
{
    if (workers.empty())
        return;
    stopping = true;
    stepBarrier.arriveAndWait();
    for (auto& worker : workers)
        worker.join();
    workers.clear();
}

std::size_t FdtdParallelSolver::runningWorkers() noexcept
{
    return workersRunning.load();
}

bool FdtdParallelSolver::setState (std::span<const double> currentField, std::span<const double> previousField)
{
    const auto size = cells.cellCount();
    if (currentField.size() != size || previousField.size() != size)
        return false;
    std::copy (currentField.begin(), currentField.end(), fieldCurrent);
    std::copy (previousField.begin(), previousField.end(), fieldPrevious);
    // What FdtdBoundaryCondition::keepPrevious would copy at the next step.
    for (std::size_t c = 0; c < wallCells.size(); ++c)
        wallPressureBefore[c] = previousField[wallCells[c]];
    return true;
}

void FdtdParallelSolver::work (std::size_t thread) noexcept
{
    workersRunning.fetch_add (1);
    const auto& share = shares[thread];
    for (;;)
    {
        stepBarrier.arriveAndWait();
        if (stopping)
            break;
        if (sliceRecorder != nullptr)
            sliceRecorder->observe (stepIndex, current(), thread, threads);
        updatePlanes (share);
        stepBarrier.arriveAndWait();
        correctWalls (share);
        stepBarrier.arriveAndWait();
    }
    workersRunning.fetch_sub (1);
}

void FdtdParallelSolver::advance (std::span<const FdtdCellWeight> injection, double amountPa) noexcept
{
    stepInjection = injection;
    stepAmount = amountPa;
    if (workers.empty())
    {
        if (sliceRecorder != nullptr)
            sliceRecorder->observe (stepIndex, current(), 0, threads);
        updatePlanes (shares[0]);
        correctWalls (shares[0]);
    }
    else
    {
        stepBarrier.arriveAndWait();
        if (sliceRecorder != nullptr)
            sliceRecorder->observe (stepIndex, current(), 0, threads);
        updatePlanes (shares[0]);
        stepBarrier.arriveAndWait();
        correctWalls (shares[0]);
        stepBarrier.arriveAndWait();
    }
    std::swap (fieldCurrent, fieldPrevious);
    ++stepIndex;
}

// The rigid-wall update of the planes of a slab and the source in them:
// the loop of FdtdSolver::advance, restricted to the slab.
void FdtdParallelSolver::updatePlanes (const Share& share) noexcept
{
    const auto nx = cells.cellCount (0);
    const auto ny = cells.cellCount (1);
    const auto nz = cells.cellCount (2);
    const auto plane = nx * ny;
    const auto lx = cells.courantSquared (0);
    const auto ly = cells.courantSquared (1);
    const auto lz = cells.courantSquared (2);

    const double* const current = fieldCurrent;
    double* const nextField = fieldPrevious; // p^{n-1} is overwritten with p^{n+1}

    for (std::size_t k = share.firstPlane; k < share.firstPlane + share.planeCount; ++k)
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

    // The source, in the order of the injection, after the update of its cells.
    const auto begin = share.firstPlane * plane;
    const auto end = (share.firstPlane + share.planeCount) * plane;
    const auto size = cells.cellCount();
    for (const auto& [cell, weight] : stepInjection)
        if (cell < size && cell >= begin && cell < end)
            nextField[cell] += stepAmount * weight;
}

// The correction of the wall cells of a range: the arithmetic of
// FdtdBoundaryCondition::apply. Each cell sees the same operations in the
// same order as there; the cells of a block go through each operation
// together.
void FdtdParallelSolver::correctWalls (const Share& share) noexcept
{
    constexpr std::size_t blockSize = 128;
    std::array<double, blockSize> pressureNow;
    std::array<double, blockSize> pressureNext;
    std::array<double, blockSize> sum;
    std::array<double, blockSize> term;

    const double* const current = fieldCurrent;
    double* const next = fieldPrevious;
    const auto shareEnd = share.firstWallCell + share.wallCellCount;
    for (const auto& group : wallGroups)
    {
        const auto from = std::max (group.firstCell, share.firstWallCell);
        const auto to = std::min (group.firstCell + group.cellCount, shareEnd);
        for (auto blockStart = from; blockStart < to; blockStart += blockSize)
        {
            const auto count = std::min (blockSize, to - blockStart);
            const std::size_t* const index = wallCells.data() + blockStart;
            double* const before = wallPressureBefore.data() + blockStart;
            // The state of branch `slot` of the group for this block.
            const auto stateOf = [&] (std::size_t slot) noexcept {
                return wallState.data() + group.firstState + 3 * slot * group.cellCount + (blockStart - group.firstCell);
            };

            for (std::size_t c = 0; c < count; ++c)
            {
                pressureNow[c] = current[index[c]];
                sum[c] = 0.0;
            }

            std::size_t slot = 0;
            for (std::size_t f = 0; f < group.faces; ++f)
            {
                const auto conductance = group.conductance[f];
                for (std::size_t c = 0; c < count; ++c)
                    term[c] = conductance * before[c];
                const auto firstBranch = group.firstBranch[f];
                for (auto m = firstBranch; m < firstBranch + group.branchCount[f]; ++m, ++slot)
                {
                    const double* const u = stateOf (slot);
                    const double* const uBefore = u + group.cellCount;
                    const double* const w = uBefore + group.cellCount;
                    const auto eta = branchEta[m];
                    const auto a = branchA[m];
                    const auto stiffness = branchStiffness[m];
                    for (std::size_t c = 0; c < count; ++c)
                        term[c] += uBefore[c] - eta * (0.5 * pressureNow[c] + a * u[c] - stiffness * w[c]);
                }
                const auto halfCourant = group.halfCourant[f];
                for (std::size_t c = 0; c < count; ++c)
                    sum[c] += halfCourant * term[c];
            }

            const auto inverseDenominator = group.inverseDenominator;
            for (std::size_t c = 0; c < count; ++c)
            {
                const auto value = (next[index[c]] + sum[c]) * inverseDenominator;
                next[index[c]] = value;
                pressureNext[c] = value;
            }

            slot = 0;
            for (std::size_t f = 0; f < group.faces; ++f)
            {
                const auto firstBranch = group.firstBranch[f];
                for (auto m = firstBranch; m < firstBranch + group.branchCount[f]; ++m, ++slot)
                {
                    double* const u = stateOf (slot);
                    double* const uBefore = u + group.cellCount;
                    double* const w = uBefore + group.cellCount;
                    const auto eta = branchEta[m];
                    const auto a = branchA[m];
                    const auto stiffness = branchStiffness[m];
                    for (std::size_t c = 0; c < count; ++c)
                    {
                        const auto uNow = u[c];
                        const auto uNext = eta * (0.5 * (pressureNext[c] + pressureNow[c]) + a * uNow - stiffness * w[c]);
                        w[c] += halfTimeStep * (uNext + uNow);
                        uBefore[c] = uNow;
                        u[c] = uNext;
                    }
                }
            }

            // p^n here is p^{n-1} at the next step.
            for (std::size_t c = 0; c < count; ++c)
                before[c] = pressureNow[c];
        }
    }
}

FdtdRunResult runFdtdParallel (const FdtdGrid& grid, const FdtdWalls& walls, const AcousticExcitation& source,
                               std::span<const AcousticReceiver> receivers, std::size_t sampleCount, std::size_t threadCount,
                               const std::function<bool()>& keepGoing, const std::function<void (double)>& progress,
                               FdtdSliceRecorder* recorder)
{
    FdtdRunResult result;
    result.receiverSignals.resize (receivers.size());
    for (auto& signal : result.receiverSignals)
        signal.assign (sampleCount, 0.0);

    FdtdParallelSolver solver (grid, walls, threadCount);
    solver.setRecorder (recorder);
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

    // The last field, which no step reads.
    if (recorder != nullptr && sampleCount > 0)
        recorder->observe (solver.step(), solver.current(), 0, 1);

    result.samples = sampleCount;
    result.completed = true;
    return result;
}

} // namespace spatial
