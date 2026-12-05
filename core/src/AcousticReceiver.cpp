#include "spatial/AcousticReceiver.h"

namespace spatial
{

AcousticReceiver::AcousticReceiver (const FdtdGrid& grid, const Vec3& positionM)
    : position (positionM), cellWeights (grid.pointWeights (positionM))
{
}

double AcousticReceiver::read (std::span<const double> field) const noexcept
{
    double sum = 0.0;
    for (const auto& [cell, weight] : cellWeights)
        if (cell < field.size())
            sum += weight * field[cell];
    return sum;
}

} // namespace spatial
