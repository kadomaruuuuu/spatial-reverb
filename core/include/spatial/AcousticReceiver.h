#pragma once

#include "spatial/FdtdGrid.h"
#include "spatial/Vec3.h"

#include <span>

namespace spatial
{

// A receiver of the low-frequency wave simulation (docs/acoustic-model.md
// 8.4, docs/fdtd-numerical-scheme.md 7): it reads the pressure at any point by
// trilinear interpolation of the eight cell centres around it, with the same
// weights and the same mirroring at the walls as the source. Reading does not
// change the field.
class AcousticReceiver
{
public:
    AcousticReceiver (const FdtdGrid& grid, const Vec3& positionM);

    [[nodiscard]] const Vec3& positionM() const noexcept { return position; }
    [[nodiscard]] const FdtdPointWeights& weights() const noexcept { return cellWeights; }

    // The interpolated pressure of a field laid out as FdtdGrid::cellIndex.
    [[nodiscard]] double read (std::span<const double> field) const noexcept;

private:
    Vec3 position;
    FdtdPointWeights cellWeights;
};

} // namespace spatial
