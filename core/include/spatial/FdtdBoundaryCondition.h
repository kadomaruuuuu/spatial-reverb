#pragma once

#include "spatial/AcousticImpedanceModel.h"
#include "spatial/FdtdGrid.h"
#include "spatial/RoomModel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spatial
{

// The admittance of each of the six faces, in the order of Face. The
// default is six rigid walls.
using FdtdWalls = std::array<BoundaryAdmittance, faceCount>;

// The absorbing walls of the FDTD solver (docs/acoustic-model.md 8.9,
// docs/acoustic-boundary-conditions.md 3): the finite-volume boundary of R25
// (eq. (21), (28), (29)) written for the pressure-only update.
//
// A cell j with faces on absorbing walls is updated as
//   (1 + beta_j) p^{n+1} = P + sum over its wall faces f of (lambda_f / 2)
//       [ g0_f p^{n-1} + sum over the branches m of
//         ( u_m^{n-1} - eta_m (p^n / 2 + a_m u_m^n - k_m w_m^n) ) ],
//   beta_j = sum_f (lambda_f / 2) (g0_f + sum_m eta_m / 2),
// where P is the rigid-wall update (2 p^n - p^{n-1} + Laplacian + source),
// lambda_f = c dt / d_a for the axis a normal to the face, and per branch
//   eta = 1 / (l / dt + r / 2 + k dt / 4),  a = l / dt - r / 2 - k dt / 4.
// The branch state then moves on:
//   u^{n+1} = eta ((p^{n+1} + p^n) / 2 + a u^n - k w^n),
//   w^{n+1} = w^n + (dt / 2) (u^{n+1} + u^n).
// u = rho c v (Pa) is the branch's normal velocity times rho c, w its time
// integral. Cells on rigid faces only are not touched, so six rigid walls
// give the LF-Step 1 solver bit for bit.
class FdtdBoundaryCondition
{
public:
    // Empty (nothing to do) when every wall is rigid. The admittances must
    // be valid (BoundaryAdmittance::valid).
    FdtdBoundaryCondition (const FdtdGrid& grid, const FdtdWalls& walls);

    // True when no cell is at an absorbing wall.
    [[nodiscard]] bool rigid() const noexcept { return cells.empty(); }

    // Copies p^{n-1} of the boundary cells. Call before the interior update
    // overwrites it.
    void keepPrevious (std::span<const double> previous) noexcept;

    // next holds the rigid-wall p^{n+1} (with the source); current is p^n.
    // Replaces next at the boundary cells and moves the wall state on to
    // step n + 1.
    void apply (std::span<const double> current, std::span<double> next) noexcept;

    // The energy stored in the walls between n-1 and n (Pa^2 m), the part of
    // the scheme's conserved quantity that the walls hold:
    //   (1 / (2 c)) sum over the wall faces of S sum_m
    //       [ l ((u^n - u^{n-1}) / dt)^2 + k ((u^n + u^{n-1}) / 2)^2 ],
    // with S the area of the cell face (docs/acoustic-model.md 8.9).
    [[nodiscard]] double energy() const noexcept;

    // Doubles of wall state (for the memory summary).
    [[nodiscard]] std::size_t stateSize() const noexcept { return state.size(); }

private:
    struct BranchCoefficients
    {
        double eta = 0.0;
        double a = 0.0;
        double stiffness = 0.0; // k
        double mass = 0.0;      // l
    };

    struct FaceCoefficients
    {
        double conductance = 0.0;
        double halfCourant = 0.0; // lambda_a / 2
        double areaM2 = 0.0;      // area of one cell face on this wall
        std::vector<BranchCoefficients> branches;
    };

    struct FaceEntry
    {
        std::uint32_t face = 0;
        std::size_t stateOffset = 0; // 3 doubles per branch: u^n, u^{n-1}, w^n
    };

    struct Cell
    {
        std::size_t index = 0;
        double inverseDenominator = 1.0; // 1 / (1 + beta_j)
        std::size_t firstEntry = 0;
        std::size_t entryCount = 0;
    };

    std::array<FaceCoefficients, faceCount> faces;
    std::vector<Cell> cells;
    std::vector<FaceEntry> entries;
    std::vector<double> state;
    std::vector<double> previousPressure; // p^{n-1} per cell
    double timeStep = 0.0;
    double speedOfSound = 0.0;
};

} // namespace spatial
