#include "spatial/FdtdGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace spatial
{
namespace
{
std::array<double, fdtdAxisCount> axisLengthsM (const RoomDimensions& room) noexcept
{
    return { room.widthM, room.depthM, room.heightM };
}

bool isPositiveFinite (double value) noexcept
{
    return std::isfinite (value) && value > 0.0;
}

bool validRoom (const RoomDimensions& room) noexcept
{
    return isPositiveFinite (room.widthM) && isPositiveFinite (room.depthM) && isPositiveFinite (room.heightM);
}

// A time step whose sample rate 1 / dt is also positive and finite.
bool validTimeStep (double timeStepSeconds) noexcept
{
    return isPositiveFinite (timeStepSeconds) && isPositiveFinite (1.0 / timeStepSeconds);
}

bool withinCellLimit (const std::array<std::size_t, fdtdAxisCount>& counts) noexcept
{
    const auto limit = FdtdGridSettings::maxCellCount;
    if (counts[0] == 0 || counts[1] == 0 || counts[2] == 0)
        return false;
    if (counts[0] > limit || counts[1] > limit / counts[0])
        return false;
    return counts[2] <= limit / (counts[0] * counts[1]);
}

// One axis of the trilinear weights: the two cell indices (mirrored into the
// room) and the weight of the second one.
struct AxisWeights
{
    std::size_t lower = 0;
    std::size_t upper = 0;
    double upperWeight = 0.0;
};

AxisWeights axisWeights (double coordinateM, double lengthM, double spacingM, std::size_t count) noexcept
{
    auto position = coordinateM;
    if (! (position >= 0.0))
        position = 0.0;
    if (position > lengthM)
        position = lengthM;

    // Continuous cell coordinate: 0 at the centre of the first cell.
    const auto u = position / spacingM - 0.5;
    const auto lowerIndex = std::floor (u);
    const auto fraction = u - lowerIndex;

    // lowerIndex is in [-1, count - 1]. Cell -1 lies outside the wall at 0
    // and mirrors to cell 0; cell `count` mirrors to cell count - 1.
    const auto mirror = [count] (double index) noexcept -> std::size_t
    {
        if (index < 0.0)
            return 0;
        const auto cell = static_cast<std::size_t> (index);
        return cell >= count ? count - 1 : cell;
    };
    return { mirror (lowerIndex), mirror (lowerIndex + 1.0), fraction };
}
} // namespace

FdtdGrid::FdtdGrid (const RoomDimensions& roomSize, std::array<std::size_t, fdtdAxisCount> cellCounts, double speed, double step) noexcept
    : room (roomSize), soundSpeed (speed), counts (cellCounts), timeStep (step)
{
    const auto lengths = axisLengthsM (room);
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        spacings[axis] = lengths[axis] / static_cast<double> (counts[axis]);
        const auto courant = soundSpeed * timeStep / spacings[axis];
        courant2[axis] = courant * courant;
    }
}

FdtdGrid::FdtdGrid (std::array<std::size_t, fdtdAxisCount> cellCounts, std::array<double, fdtdAxisCount> spacing, double speed, double step) noexcept
    : room { static_cast<double> (cellCounts[0]) * spacing[0], static_cast<double> (cellCounts[1]) * spacing[1],
             static_cast<double> (cellCounts[2]) * spacing[2] },
      soundSpeed (speed), counts (cellCounts), spacings (spacing), timeStep (step)
{
    // The same expression as the other constructor, so that equal spacings
    // and time steps give equal Courant numbers to the bit.
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto courant = soundSpeed * timeStep / spacings[axis];
        courant2[axis] = courant * courant;
    }
}

std::optional<FdtdGrid> FdtdGrid::create (const RoomDimensions& room, double speedOfSoundMetresPerSecond, const FdtdGridSettings& settings)
{
    if (! validRoom (room) || ! isPositiveFinite (speedOfSoundMetresPerSecond) || ! isPositiveFinite (settings.maximumFrequencyHz)
        || ! std::isfinite (settings.pointsPerWavelength) || settings.pointsPerWavelength < FdtdGridSettings::minPointsPerWavelength)
        return std::nullopt;

    const auto targetSpacingM = speedOfSoundMetresPerSecond / (settings.maximumFrequencyHz * settings.pointsPerWavelength);
    if (! isPositiveFinite (targetSpacingM))
        return std::nullopt;

    const auto lengths = axisLengthsM (room);
    std::array<std::size_t, fdtdAxisCount> counts {};
    double inverseSpacingSum = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        // The small allowance keeps a length that is a whole number of
        // target spacings from gaining a cell through rounding.
        const auto cells = std::ceil (lengths[axis] / targetSpacingM * (1.0 - 1e-12));
        if (! (cells <= static_cast<double> (FdtdGridSettings::maxCellCount)))
            return std::nullopt;
        counts[axis] = std::max (static_cast<std::size_t> (cells), FdtdGridSettings::minCellsPerAxis);
        const auto spacing = lengths[axis] / static_cast<double> (counts[axis]);
        inverseSpacingSum += 1.0 / (spacing * spacing);
    }
    if (! withinCellLimit (counts))
        return std::nullopt;

    // A room of extremely small (positive) size makes 1 / d^2 overflow and
    // the time step 0; it gets no grid.
    const auto timeStep = FdtdGridSettings::courantSafetyFactor / (speedOfSoundMetresPerSecond * std::sqrt (inverseSpacingSum));
    if (! validTimeStep (timeStep))
        return std::nullopt;
    return FdtdGrid (room, counts, speedOfSoundMetresPerSecond, timeStep);
}

std::optional<FdtdGrid> FdtdGrid::withTimeStep (const RoomDimensions& room, std::array<std::size_t, fdtdAxisCount> cellCounts,
                                                double speedOfSoundMetresPerSecond, double timeStepSeconds)
{
    if (! validRoom (room) || ! isPositiveFinite (speedOfSoundMetresPerSecond) || ! validTimeStep (timeStepSeconds)
        || ! withinCellLimit (cellCounts))
        return std::nullopt;

    FdtdGrid grid (room, cellCounts, speedOfSoundMetresPerSecond, timeStepSeconds);
    if (! (grid.stabilityNumber() <= 1.0 + stabilityTolerance))
        return std::nullopt;
    return grid;
}

std::optional<FdtdGrid> FdtdGrid::withCellCounts (std::array<std::size_t, fdtdAxisCount> cellCounts) const
{
    if (! withinCellLimit (cellCounts))
        return std::nullopt;
    return FdtdGrid (cellCounts, spacings, soundSpeed, timeStep);
}

double FdtdGrid::stabilityNumber() const noexcept
{
    double sum = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        if (counts[axis] >= 2)
            sum += courant2[axis];
    return sum;
}

double FdtdGrid::pointsPerWavelength (double frequencyHz) const noexcept
{
    const auto coarsest = std::max ({ spacings[0], spacings[1], spacings[2] });
    return soundSpeed / (frequencyHz * coarsest);
}

Vec3 FdtdGrid::cellCentreM (std::size_t i, std::size_t j, std::size_t k) const noexcept
{
    return { (static_cast<double> (i) + 0.5) * spacings[0],
             (static_cast<double> (j) + 0.5) * spacings[1],
             (static_cast<double> (k) + 0.5) * spacings[2] };
}

FdtdPointWeights FdtdGrid::pointWeights (const Vec3& positionM) const noexcept
{
    const auto lengths = axisLengthsM (room);
    const std::array<double, fdtdAxisCount> coordinates { positionM.x, positionM.y, positionM.z };
    std::array<AxisWeights, fdtdAxisCount> axes {};
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        axes[axis] = axisWeights (coordinates[axis], lengths[axis], spacings[axis], counts[axis]);

    FdtdPointWeights weights {};
    std::size_t corner = 0;
    for (int dk = 0; dk < 2; ++dk)
        for (int dj = 0; dj < 2; ++dj)
            for (int di = 0; di < 2; ++di)
            {
                const auto i = di == 0 ? axes[0].lower : axes[0].upper;
                const auto j = dj == 0 ? axes[1].lower : axes[1].upper;
                const auto k = dk == 0 ? axes[2].lower : axes[2].upper;
                const auto wx = di == 0 ? 1.0 - axes[0].upperWeight : axes[0].upperWeight;
                const auto wy = dj == 0 ? 1.0 - axes[1].upperWeight : axes[1].upperWeight;
                const auto wz = dk == 0 ? 1.0 - axes[2].upperWeight : axes[2].upperWeight;
                weights[corner++] = { cellIndex (i, j, k), wx * wy * wz };
            }
    return weights;
}

double FdtdGrid::waveNumber (double omega, const std::array<double, fdtdAxisCount>& unit) const noexcept
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto halfPhase = 0.5 * omega * timeStep;
    if (halfPhase >= 0.5 * std::numbers::pi)
        return nan;
    const auto target = std::sin (halfPhase) * std::sin (halfPhase);

    const auto dispersion = [this, &unit] (double k) noexcept
    {
        double sum = 0.0;
        for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        {
            const auto s = std::sin (0.5 * k * unit[axis] * spacings[axis]);
            sum += courant2[axis] * s * s;
        }
        return sum;
    };

    // The right-hand side grows with k until the first axis reaches
    // k n_a d_a = pi.
    double largest = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        largest = std::max (largest, unit[axis] * spacings[axis]);
    auto high = std::numbers::pi / largest;
    if (target > dispersion (high))
        return nan;

    double low = 0.0;
    for (int iteration = 0; iteration < 200 && high - low > 0.0; ++iteration)
    {
        const auto middle = 0.5 * (low + high);
        if (middle <= low || middle >= high)
            break;
        if (dispersion (middle) < target)
            low = middle;
        else
            high = middle;
    }
    return 0.5 * (low + high);
}

namespace
{
// |direction| / norm per axis, or empty when the direction is zero or not
// finite.
std::optional<std::array<double, fdtdAxisCount>> unitComponents (const Vec3& direction) noexcept
{
    const auto norm = length (direction);
    if (! isPositiveFinite (norm))
        return std::nullopt;
    return std::array<double, fdtdAxisCount> { std::abs (direction.x) / norm, std::abs (direction.y) / norm, std::abs (direction.z) / norm };
}
} // namespace

double FdtdGrid::phaseVelocity (double frequencyHz, const Vec3& direction) const noexcept
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto unit = unitComponents (direction);
    if (! isPositiveFinite (frequencyHz) || ! unit)
        return nan;

    const auto omega = 2.0 * std::numbers::pi * frequencyHz;
    const auto k = waveNumber (omega, *unit);
    return std::isnan (k) ? nan : omega / k;
}

double FdtdGrid::groupVelocity (double frequencyHz, const Vec3& direction) const noexcept
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto unit = unitComponents (direction);
    if (! isPositiveFinite (frequencyHz) || ! unit)
        return nan;

    const auto omega = 2.0 * std::numbers::pi * frequencyHz;
    const auto k = waveNumber (omega, *unit);
    if (std::isnan (k))
        return nan;

    const auto denominator = std::sin (omega * timeStep);
    double sum = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto component = soundSpeed * soundSpeed * timeStep * std::sin (k * (*unit)[axis] * spacings[axis]) / (spacings[axis] * denominator);
        sum += component * component;
    }
    return std::sqrt (sum);
}

double FdtdGrid::slowestAxialGroupVelocity (double frequencyHz) const noexcept
{
    auto slowest = std::numeric_limits<double>::infinity();
    for (const auto& axis : { Vec3 { 1.0, 0.0, 0.0 }, Vec3 { 0.0, 1.0, 0.0 }, Vec3 { 0.0, 0.0, 1.0 } })
    {
        const auto velocity = groupVelocity (frequencyHz, axis);
        if (! (velocity > 0.0))
            return std::numeric_limits<double>::quiet_NaN();
        slowest = std::min (slowest, velocity);
    }
    return slowest;
}

} // namespace spatial
