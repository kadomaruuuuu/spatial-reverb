#include "spatial/FdtdBoundaryCondition.h"

#include <algorithm>
#include <utility>

namespace spatial
{
namespace
{
// The axis normal to a face.
constexpr std::array<std::size_t, faceCount> faceAxis { 0, 0, 1, 1, 2, 2 };

// The cells whose face lies on a wall, in index order.
std::vector<std::size_t> cellsOnFace (const FdtdGrid& grid, Face face)
{
    const auto nx = grid.cellCount (0);
    const auto ny = grid.cellCount (1);
    const auto nz = grid.cellCount (2);
    std::vector<std::size_t> result;
    for (std::size_t k = 0; k < nz; ++k)
        for (std::size_t j = 0; j < ny; ++j)
            for (std::size_t i = 0; i < nx; ++i)
            {
                const bool onFace = (face == Face::left && i == 0) || (face == Face::right && i + 1 == nx) || (face == Face::front && j == 0)
                                 || (face == Face::back && j + 1 == ny) || (face == Face::floor && k == 0) || (face == Face::ceiling && k + 1 == nz);
                if (onFace)
                    result.push_back (grid.cellIndex (i, j, k));
            }
    return result;
}
} // namespace

FdtdBoundaryCondition::FdtdBoundaryCondition (const FdtdGrid& grid, const FdtdWalls& walls)
    : timeStep (grid.timeStepSeconds()), speedOfSound (grid.speedOfSound())
{
    const auto dt = grid.timeStepSeconds();
    std::vector<std::pair<std::size_t, std::uint32_t>> cellFaces; // (cell, face)
    for (const auto face : allFaces)
    {
        const auto f = faceIndex (face);
        const auto& wall = walls[f];
        if (wall.rigid() || ! wall.valid()) // an invalid wall is not used (documented in the header of FdtdSolver)
            continue;

        const auto axis = faceAxis[f];
        auto& coefficients = faces[f];
        coefficients.conductance = wall.conductance;
        coefficients.halfCourant = 0.5 * grid.speedOfSound() * dt / grid.spacingM (axis);
        coefficients.areaM2 = grid.cellVolumeM3() / grid.spacingM (axis);
        for (const auto& branch : wall.branches)
        {
            const auto sum = branch.massSeconds / dt + 0.5 * branch.resistance + 0.25 * branch.stiffnessPerSecond * dt;
            const auto difference = branch.massSeconds / dt - 0.5 * branch.resistance - 0.25 * branch.stiffnessPerSecond * dt;
            coefficients.branches.push_back ({ 1.0 / sum, difference, branch.stiffnessPerSecond, branch.massSeconds });
        }

        for (const auto cell : cellsOnFace (grid, face))
            cellFaces.emplace_back (cell, static_cast<std::uint32_t> (f));
    }

    std::stable_sort (cellFaces.begin(), cellFaces.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

    std::size_t stateSize = 0;
    for (std::size_t first = 0; first < cellFaces.size();)
    {
        Cell cell;
        cell.index = cellFaces[first].first;
        cell.firstEntry = entries.size();
        double beta = 0.0;
        auto last = first;
        for (; last < cellFaces.size() && cellFaces[last].first == cell.index; ++last)
        {
            const auto f = cellFaces[last].second;
            const auto& coefficients = faces[f];
            double admittance = coefficients.conductance;
            for (const auto& branch : coefficients.branches)
                admittance += 0.5 * branch.eta;
            beta += coefficients.halfCourant * admittance;
            entries.push_back ({ f, stateSize });
            stateSize += 3 * coefficients.branches.size();
        }
        cell.entryCount = last - first;
        cell.inverseDenominator = 1.0 / (1.0 + beta);
        cells.push_back (cell);
        first = last;
    }
    state.assign (stateSize, 0.0);
    previousPressure.assign (cells.size(), 0.0);
}

void FdtdBoundaryCondition::keepPrevious (std::span<const double> previous) noexcept
{
    for (std::size_t c = 0; c < cells.size(); ++c)
        previousPressure[c] = previous[cells[c].index];
}

void FdtdBoundaryCondition::apply (std::span<const double> current, std::span<double> next) noexcept
{
    const auto halfStep = 0.5 * timeStep;
    for (std::size_t c = 0; c < cells.size(); ++c)
    {
        const auto& cell = cells[c];
        const auto pressureNow = current[cell.index];
        const auto pressureBefore = previousPressure[c];

        double sum = 0.0;
        for (std::size_t e = cell.firstEntry; e < cell.firstEntry + cell.entryCount; ++e)
        {
            const auto& coefficients = faces[entries[e].face];
            const double* s = state.data() + entries[e].stateOffset;
            double term = coefficients.conductance * pressureBefore;
            for (const auto& branch : coefficients.branches)
            {
                term += s[1] - branch.eta * (0.5 * pressureNow + branch.a * s[0] - branch.stiffness * s[2]);
                s += 3;
            }
            sum += coefficients.halfCourant * term;
        }

        const auto pressureNext = (next[cell.index] + sum) * cell.inverseDenominator;
        next[cell.index] = pressureNext;

        for (std::size_t e = cell.firstEntry; e < cell.firstEntry + cell.entryCount; ++e)
        {
            const auto& coefficients = faces[entries[e].face];
            double* s = state.data() + entries[e].stateOffset;
            for (const auto& branch : coefficients.branches)
            {
                const auto u = s[0];
                const auto uNext = branch.eta * (0.5 * (pressureNext + pressureNow) + branch.a * u - branch.stiffness * s[2]);
                s[2] += halfStep * (uNext + u);
                s[1] = u;
                s[0] = uNext;
                s += 3;
            }
        }
    }
}

double FdtdBoundaryCondition::energy() const noexcept
{
    double sum = 0.0;
    for (const auto& entry : entries)
    {
        const auto& coefficients = faces[entry.face];
        const double* s = state.data() + entry.stateOffset;
        double faceSum = 0.0;
        for (const auto& branch : coefficients.branches)
        {
            const auto change = (s[0] - s[1]) / timeStep;
            const auto mean = 0.5 * (s[0] + s[1]);
            faceSum += branch.mass * change * change + branch.stiffness * mean * mean;
            s += 3;
        }
        sum += coefficients.areaM2 * faceSum;
    }
    return sum / (2.0 * speedOfSound);
}

} // namespace spatial
