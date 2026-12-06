// Tests of the grid of the low-frequency wave simulation
// (docs/wave-acoustics-validation.md 2, items 1 and 2).

#include <spatial/FdtdGrid.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double soundSpeed = 343.0; // validation 1: c is given explicitly in the tests

std::array<double, 3> lengthsOf (const spatial::RoomDimensions& room)
{
    return { room.widthM, room.depthM, room.heightM };
}

void checkGrid (const spatial::RoomDimensions& room, double maximumFrequencyHz, double pointsPerWavelength)
{
    CAPTURE (room.widthM, room.depthM, room.heightM, maximumFrequencyHz, pointsPerWavelength);
    const auto grid = spatial::FdtdGrid::create (room, soundSpeed, { maximumFrequencyHz, pointsPerWavelength });
    REQUIRE (grid.has_value());

    const auto target = soundSpeed / (maximumFrequencyHz * pointsPerWavelength);
    const auto lengths = lengthsOf (room);
    std::size_t product = 1;
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        CAPTURE (axis);
        const auto count = grid->cellCount (axis);
        const auto spacing = grid->spacingM (axis);
        // N_a d_a = L_a: the grid has exactly the size of the room.
        CHECK_THAT (static_cast<double> (count) * spacing, WithinRel (lengths[axis], 1e-12));
        // d_a <= c / (f_max N_lambda): at least N_lambda points per wavelength on every axis.
        CHECK (spacing <= target * (1.0 + 1e-12));
        // N_a = max(ceil(L_a / h), 8): one cell fewer would be coarser than the target.
        CHECK (count >= spatial::FdtdGridSettings::minCellsPerAxis);
        if (count > spatial::FdtdGridSettings::minCellsPerAxis)
            CHECK (static_cast<double> (count - 1) * target < lengths[axis]);
        product *= count;
    }
    CHECK (grid->cellCount() == product);
    CHECK (grid->pointsPerWavelength (maximumFrequencyHz) >= pointsPerWavelength * (1.0 - 1e-12));
    CHECK (grid->pressureMemoryBytes() == 2 * product * sizeof (double));
}
} // namespace

TEST_CASE ("FDTD grid: the cells fill the room exactly with at least the requested points per wavelength", "[fdtd]")
{
    checkGrid ({ 5.0, 4.0, 3.0 }, 200.0, 10.0);
    checkGrid ({ 5.0, 4.0, 3.0 }, 400.0, 8.0);
    checkGrid ({ 7.3, 11.9, 2.7 }, 333.0, 12.5);
    checkGrid ({ 1.0, 1.0, 1.0 }, 80.0, 10.0);    // smallest room: the lower limit of 8 cells applies
    checkGrid ({ 1.0, 1.0, 1.0 }, 1000.0, 10.0);
    checkGrid ({ 100.0, 100.0, 50.0 }, 80.0, 10.0); // largest room
    checkGrid ({ 2.0, 3.0, 4.0 }, 100.0, 2.0);     // lowest points per wavelength accepted
}

TEST_CASE ("FDTD grid: the 5 x 4 x 3 m room at 200 Hz and 10 points has the grid of the design", "[fdtd]")
{
    // fdtd-numerical-scheme.md 11.2: 30 x 24 x 18 cells, spacing 0.1667 m.
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { 200.0, 10.0 });
    REQUIRE (grid.has_value());
    CHECK (grid->cellCounts() == std::array<std::size_t, 3> { 30, 24, 18 });
    CHECK_THAT (grid->spacingM (0), WithinRel (5.0 / 30.0, 1e-15));
    CHECK_THAT (grid->spacingM (1), WithinRel (4.0 / 24.0, 1e-15));
    CHECK_THAT (grid->spacingM (2), WithinRel (3.0 / 18.0, 1e-15));
    CHECK (grid->cellCount() == 12960);
}

TEST_CASE ("FDTD grid: the lower limit of the cells per axis applies to small rooms and low frequencies", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 1.0, 1.5, 1.0 }, soundSpeed, { 50.0, 10.0 });
    REQUIRE (grid.has_value());
    CHECK (grid->cellCounts() == std::array<std::size_t, 3> { 8, 8, 8 });
    CHECK_THAT (grid->spacingM (0), WithinRel (0.125, 1e-15));
    CHECK_THAT (grid->spacingM (1), WithinRel (0.1875, 1e-15));
}

TEST_CASE ("FDTD grid: the time step is 0.95 of the stability limit", "[fdtd]")
{
    // c^2 dt^2 sum(1 / d_a^2) = 0.95^2 (validation 2, item 2).
    for (const auto& room : { spatial::RoomDimensions { 5.0, 4.0, 3.0 }, spatial::RoomDimensions { 7.3, 11.9, 2.7 },
                              spatial::RoomDimensions { 1.0, 1.0, 1.0 } })
    {
        const auto grid = spatial::FdtdGrid::create (room, soundSpeed, { 250.0, 10.0 });
        REQUIRE (grid.has_value());
        double sum = 0.0;
        for (std::size_t axis = 0; axis < 3; ++axis)
            sum += 1.0 / (grid->spacingM (axis) * grid->spacingM (axis));
        const auto dt = grid->timeStepSeconds();
        CHECK_THAT (soundSpeed * soundSpeed * dt * dt * sum, WithinRel (0.95 * 0.95, 1e-12));
        CHECK_THAT (grid->stabilityNumber(), WithinRel (0.95 * 0.95, 1e-12));
        CHECK_THAT (grid->sampleRateHz(), WithinRel (1.0 / dt, 1e-15));
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const auto courant = soundSpeed * dt / grid->spacingM (axis);
            CHECK_THAT (grid->courantSquared (axis), WithinRel (courant * courant, 1e-14));
        }
    }
}

TEST_CASE ("FDTD grid: a time step that breaks the stability condition is refused", "[fdtd]")
{
    const spatial::RoomDimensions room { 3.0, 2.0, 1.5 };
    const std::array<std::size_t, 3> counts { 30, 20, 15 }; // cubic cells of 0.1 m
    const auto limit = 0.1 / (soundSpeed * std::sqrt (3.0));

    CHECK (spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, limit).has_value());
    CHECK (spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, 0.95 * limit).has_value());
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, 1.001 * limit).has_value());
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, 2.0 * limit).has_value());

    // An axis of one cell has no pressure difference and does not count: a
    // tube of one cell's cross section is stable up to a Courant number of 1.
    const spatial::RoomDimensions tube { 2.0, 0.01, 0.01 };
    const std::array<std::size_t, 3> tubeCounts { 200, 1, 1 };
    const auto tubeStep = 0.01 / soundSpeed;
    const auto tubeGrid = spatial::FdtdGrid::withTimeStep (tube, tubeCounts, soundSpeed, tubeStep);
    REQUIRE (tubeGrid.has_value());
    CHECK_THAT (tubeGrid->stabilityNumber(), WithinRel (1.0, 1e-14));
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (tube, tubeCounts, soundSpeed, 1.001 * tubeStep).has_value());
}

TEST_CASE ("FDTD grid: invalid inputs give no grid", "[fdtd]")
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto infinity = std::numeric_limits<double>::infinity();
    const spatial::RoomDimensions room { 5.0, 4.0, 3.0 };

    CHECK_FALSE (spatial::FdtdGrid::create ({ 0.0, 4.0, 3.0 }, soundSpeed, { 200.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create ({ 5.0, nan, 3.0 }, soundSpeed, { 200.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create ({ 5.0, 4.0, -3.0 }, soundSpeed, { 200.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, 0.0, { 200.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, infinity, { 200.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, soundSpeed, { 0.0, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, soundSpeed, { nan, 10.0 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, soundSpeed, { 200.0, 1.99 }).has_value());
    CHECK_FALSE (spatial::FdtdGrid::create (room, soundSpeed, { 200.0, nan }).has_value());
    // More than 2^28 cells (about 9.3e8 here).
    CHECK_FALSE (spatial::FdtdGrid::create ({ 100.0, 100.0, 50.0 }, soundSpeed, { 2000.0, 10.0 }).has_value());
    // A positive room so small that 1 / d^2 overflows: the time step would
    // be 0 and the sample rate infinite.
    CHECK_FALSE (spatial::FdtdGrid::create ({ 1e-200, 1e-200, 1e-200 }, soundSpeed, { 200.0, 10.0 }).has_value());

    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, { 0, 4, 3 }, soundSpeed, 1e-4).has_value());
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, { 5, 4, 3 }, soundSpeed, 0.0).has_value());
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, { 5, 4, 3 }, soundSpeed, nan).has_value());
    // A positive time step whose sample rate 1 / dt is infinite.
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, { 5, 4, 3 }, soundSpeed, 1e-310).has_value());
    CHECK_FALSE (spatial::FdtdGrid::withTimeStep (room, { std::size_t { 1 } << 20, std::size_t { 1 } << 20, 1 }, soundSpeed, 1e-9).has_value());
}

TEST_CASE ("FDTD grid: cell centres and indices", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { 200.0, 10.0 });
    REQUIRE (grid.has_value());
    CHECK (grid->cellIndex (0, 0, 0) == 0);
    CHECK (grid->cellIndex (1, 0, 0) == 1);
    CHECK (grid->cellIndex (0, 1, 0) == 30);
    CHECK (grid->cellIndex (0, 0, 1) == 30 * 24);
    CHECK (grid->cellIndex (29, 23, 17) == grid->cellCount() - 1);

    const auto first = grid->cellCentreM (0, 0, 0);
    CHECK_THAT (first.x, WithinRel (0.5 * 5.0 / 30.0, 1e-15));
    CHECK_THAT (first.y, WithinRel (0.5 * 4.0 / 24.0, 1e-15));
    CHECK_THAT (first.z, WithinRel (0.5 * 3.0 / 18.0, 1e-15));
    const auto last = grid->cellCentreM (29, 23, 17);
    CHECK_THAT (last.x, WithinRel (5.0 - 0.5 * 5.0 / 30.0, 1e-15));
    CHECK_THAT (last.z, WithinRel (3.0 - 0.5 * 3.0 / 18.0, 1e-15));
}

TEST_CASE ("FDTD grid: point weights add up to 1 and reproduce linear fields", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { 200.0, 10.0 });
    REQUIRE (grid.has_value());

    // At a cell centre, all the weight is on that cell.
    {
        const auto weights = grid->pointWeights (grid->cellCentreM (7, 5, 3));
        double onCell = 0.0;
        double total = 0.0;
        for (const auto& [cell, weight] : weights)
        {
            total += weight;
            if (cell == grid->cellIndex (7, 5, 3))
                onCell += weight;
        }
        CHECK_THAT (total, WithinAbs (1.0, 1e-15));
        CHECK_THAT (onCell, WithinAbs (1.0, 1e-12));
    }

    // Away from the walls (more than half a cell), the weights interpolate a
    // linear field exactly.
    const auto field = [] (const spatial::Vec3& p) { return 1.5 + 2.0 * p.x - 3.0 * p.y + 0.7 * p.z; };
    for (const auto& point : { spatial::Vec3 { 1.234, 2.345, 1.456 }, spatial::Vec3 { 0.31, 0.27, 0.23 }, spatial::Vec3 { 4.63, 3.71, 2.79 },
                               spatial::Vec3 { 2.5, 2.0, 1.5 } })
    {
        CAPTURE (point.x, point.y, point.z);
        const auto weights = grid->pointWeights (point);
        double total = 0.0;
        double interpolated = 0.0;
        for (const auto& [cell, weight] : weights)
        {
            REQUIRE (cell < grid->cellCount());
            CHECK (weight >= 0.0);
            total += weight;
            const auto i = cell % 30;
            const auto j = (cell / 30) % 24;
            const auto k = cell / (30 * 24);
            interpolated += weight * field (grid->cellCentreM (i, j, k));
        }
        CHECK_THAT (total, WithinAbs (1.0, 1e-14));
        CHECK_THAT (interpolated, WithinAbs (field (point), 1e-12));
    }
}

TEST_CASE ("FDTD grid: a weight beyond a wall goes to the mirror cell inside", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { 200.0, 10.0 });
    REQUIRE (grid.has_value());

    // Within half a cell of the corner (0, 0, 0): every weight is on cell (0, 0, 0).
    for (const auto& point : { spatial::Vec3 { 0.0, 0.0, 0.0 }, spatial::Vec3 { 0.05, 0.02, 0.08 } })
    {
        double total = 0.0;
        for (const auto& [cell, weight] : grid->pointWeights (point))
        {
            CHECK (cell == 0);
            total += weight;
        }
        CHECK_THAT (total, WithinAbs (1.0, 1e-15));
    }

    // At the far corner, on cell (29, 23, 17); points outside are clamped onto the wall.
    for (const auto& point : { spatial::Vec3 { 5.0, 4.0, 3.0 }, spatial::Vec3 { 9.0, 4.5, 3.2 } })
        for (const auto& [cell, weight] : grid->pointWeights (point))
        {
            CHECK (cell == grid->cellIndex (29, 23, 17));
            CHECK (weight >= 0.0);
        }

    // NaN coordinates become 0.
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (const auto& [cell, weight] : grid->pointWeights ({ nan, nan, nan }))
        CHECK (cell == 0);
}

TEST_CASE ("FDTD grid: the phase velocity follows the dispersion relation", "[fdtd]")
{
    // Cubic cells at 0.95 of the limit, as in fdtd-numerical-scheme.md 5.2.
    const auto spacing = 0.1;
    const std::array<std::size_t, 3> counts { 40, 40, 40 };
    const auto dt = 0.95 * spacing / (soundSpeed * std::sqrt (3.0));
    const auto grid = spatial::FdtdGrid::withTimeStep ({ 4.0, 4.0, 4.0 }, counts, soundSpeed, dt);
    REQUIRE (grid.has_value());
    const auto lambda = soundSpeed * dt / spacing;

    // From a numerical wavenumber k the dispersion relation gives the
    // frequency in closed form; phaseVelocity, given that frequency, must
    // return omega / k. With 10 points per numerical wavelength the
    // deviations from c are those of the table of 5.2.
    const auto k = 2.0 * std::numbers::pi / (10.0 * spacing);
    const auto check = [&] (const spatial::Vec3& direction, double tableDeviation)
    {
        const auto unit = spatial::normalized (direction);
        double sum = 0.0;
        for (const auto component : { unit.x, unit.y, unit.z })
        {
            const auto s = std::sin (0.5 * k * component * spacing);
            sum += lambda * lambda * s * s;
        }
        const auto omega = 2.0 / dt * std::asin (std::sqrt (sum));
        const auto frequency = omega / (2.0 * std::numbers::pi);
        CAPTURE (direction.x, direction.y, direction.z, frequency);
        CHECK_THAT (grid->phaseVelocity (frequency, direction), WithinRel (omega / k, 1e-10));
        CHECK_THAT (omega / k / soundSpeed - 1.0, WithinAbs (tableDeviation, 0.00005));
    };
    check ({ 1.0, 0.0, 0.0 }, -0.0116);
    check ({ 1.0, 1.0, 0.0 }, -0.0033);
    check ({ 1.0, 1.0, 1.0 }, -0.0005);

    // At a frequency with 10 points per wavelength of c (how the grid counts
    // N_lambda), the numerical wave is shorter and the axial deviation is a
    // little larger than in the table.
    const auto frequency = soundSpeed / (10.0 * spacing);
    const auto axial = grid->phaseVelocity (frequency, { 1.0, 0.0, 0.0 }) / soundSpeed - 1.0;
    CHECK (axial < -0.0116);
    CHECK (axial > -0.0125);

    // Direction does not need to be a unit vector; the sign does not matter.
    CHECK_THAT (grid->phaseVelocity (frequency, { -3.0, 0.0, 0.0 }), WithinRel (grid->phaseVelocity (frequency, { 1.0, 0.0, 0.0 }), 1e-12));

    // Towards low frequencies the velocity tends to c.
    CHECK_THAT (grid->phaseVelocity (1.0, { 1.0, 0.0, 0.0 }), WithinRel (soundSpeed, 1e-6));

    // No velocity above the highest frequency the grid carries, or for a zero direction.
    CHECK (std::isnan (grid->phaseVelocity (0.6 * grid->sampleRateHz(), { 1.0, 0.0, 0.0 })));
    CHECK (std::isnan (grid->phaseVelocity (frequency, { 0.0, 0.0, 0.0 })));
    CHECK (std::isnan (grid->phaseVelocity (0.0, { 1.0, 0.0, 0.0 })));
}

TEST_CASE ("FDTD grid: the group velocity is the derivative of the dispersion relation and slowest along the axes", "[fdtd]")
{
    // LF-Step 3 (docs/fdtd-numerical-scheme.md 5.5, hybrid-ir-design.md 4.3):
    // the free-field reference waits for the slowest group velocity.
    const auto spacing = 0.1;
    const std::array<std::size_t, 3> counts { 40, 40, 40 };
    const auto dt = 0.95 * spacing / (soundSpeed * std::sqrt (3.0));
    const auto grid = spatial::FdtdGrid::withTimeStep ({ 4.0, 4.0, 4.0 }, counts, soundSpeed, dt);
    REQUIRE (grid.has_value());
    const auto lambda = soundSpeed * dt / spacing;

    // omega(k) in closed form along a direction whose components are equal
    // or 0 (axis, face and space diagonals): there the group velocity is
    // parallel to k, so |v_g| = d(omega)/dk along the direction. A central
    // difference agrees to 1e-6 (its own error is about 1e-9).
    const auto omegaOf = [&] (double k, const spatial::Vec3& unit)
    {
        double sum = 0.0;
        for (const auto component : { unit.x, unit.y, unit.z })
        {
            const auto s = std::sin (0.5 * k * component * spacing);
            sum += lambda * lambda * s * s;
        }
        return 2.0 / dt * std::asin (std::sqrt (sum));
    };
    for (const auto& direction : { spatial::Vec3 { 1.0, 0.0, 0.0 }, spatial::Vec3 { 1.0, 1.0, 0.0 }, spatial::Vec3 { 1.0, 1.0, 1.0 } })
    {
        const auto unit = spatial::normalized (direction);
        for (const auto pointsPerWavelength : { 20.0, 10.0, 6.0 })
        {
            const auto k = 2.0 * std::numbers::pi / (pointsPerWavelength * spacing);
            const auto step = 1e-4 * k;
            const auto derivative = (omegaOf (k + step, unit) - omegaOf (k - step, unit)) / (2.0 * step);
            const auto frequency = omegaOf (k, unit) / (2.0 * std::numbers::pi);
            CAPTURE (direction.x, direction.y, direction.z, pointsPerWavelength);
            CHECK_THAT (grid->groupVelocity (frequency, direction), WithinRel (derivative, 1e-6));
        }
    }

    // The table of 5.5: axial v_g / c at multiples of the maximum frequency
    // of 10 points per wavelength (given to three digits).
    const auto maximumFrequency = soundSpeed / (10.0 * spacing);
    const std::array<std::array<double, 2>, 5> table { { { 1.0, 0.964 }, { 1.2, 0.947 }, { 1.5, 0.915 }, { 1.6, 0.902 }, { 2.0, 0.837 } } };
    for (const auto& [ratio, velocity] : table)
    {
        CAPTURE (ratio);
        CHECK_THAT (grid->groupVelocity (ratio * maximumFrequency, { 1.0, 0.0, 0.0 }) / soundSpeed, WithinAbs (velocity, 0.0005));
    }

    // The axes are the slowest directions, on cubic and on uneven cells, up
    // to beyond the top of the excitation (about 1.84 f_max at 8 points).
    for (const auto& cells : { std::array<double, 3> { 0.1, 0.1, 0.1 }, std::array<double, 3> { 0.1, 0.12, 0.09 } })
    {
        const auto box = spatial::FdtdGrid::create ({ 40.0 * cells[0], 40.0 * cells[1], 40.0 * cells[2] }, soundSpeed,
                                                    { soundSpeed / (8.0 * std::max ({ cells[0], cells[1], cells[2] })), 8.0 });
        REQUIRE (box.has_value());
        const auto fMax = soundSpeed / (8.0 * std::max ({ box->spacingM (0), box->spacingM (1), box->spacingM (2) }));
        for (const auto ratio : { 0.5, 1.0, 1.3, 1.65, 1.85, 2.0 })
        {
            const auto frequency = ratio * fMax;
            const auto slowest = box->slowestAxialGroupVelocity (frequency);
            REQUIRE (slowest > 0.0);
            CHECK (slowest < soundSpeed);
            for (const auto& direction : { spatial::Vec3 { 1.0, 0.0, 0.0 }, spatial::Vec3 { 0.0, 1.0, 0.0 }, spatial::Vec3 { 0.0, 0.0, 1.0 },
                                           spatial::Vec3 { 1.0, 1.0, 0.0 }, spatial::Vec3 { 1.0, 1.0, 1.0 }, spatial::Vec3 { 0.8, 0.5, 0.33 },
                                           spatial::Vec3 { -0.2, 0.9, 0.4 }, spatial::Vec3 { 0.1, 0.05, 1.0 } })
            {
                CAPTURE (cells[1], ratio, direction.x, direction.y, direction.z);
                CHECK (box->groupVelocity (frequency, direction) >= slowest * (1.0 - 1e-12));
            }
        }
    }

    // Towards low frequencies it tends to c; above the axial limit there is
    // none, so the slowest axial velocity is NaN.
    CHECK_THAT (grid->groupVelocity (1.0, { 1.0, 0.0, 0.0 }), WithinRel (soundSpeed, 1e-6));
    CHECK (std::isnan (grid->groupVelocity (0.6 * grid->sampleRateHz(), { 1.0, 0.0, 0.0 })));
    CHECK (std::isnan (grid->groupVelocity (maximumFrequency, { 0.0, 0.0, 0.0 })));
    const auto axialLimit = std::asin (lambda) / (std::numbers::pi * dt);
    CHECK (grid->slowestAxialGroupVelocity (0.99 * axialLimit) > 0.0);
    CHECK (std::isnan (grid->slowestAxialGroupVelocity (1.01 * axialLimit)));
}

TEST_CASE ("FDTD grid: a grid with other cell counts keeps the spacing and the time step to the bit", "[fdtd]")
{
    // LF-Step 3: the free-field reference runs on such a grid
    // (hybrid-ir-design.md 4.2), so that it is the same discrete system.
    const auto grid = spatial::FdtdGrid::create ({ 6.3, 4.7, 2.9 }, soundSpeed, { 171.0, 8.0 });
    REQUIRE (grid.has_value());
    const std::array<std::size_t, 3> counts { 61, 9, 37 };
    const auto other = grid->withCellCounts (counts);
    REQUIRE (other.has_value());
    CHECK (other->cellCounts() == counts);
    CHECK (other->spacingsM() == grid->spacingsM());
    CHECK (other->timeStepSeconds() == grid->timeStepSeconds());
    CHECK (other->speedOfSound() == grid->speedOfSound());
    for (std::size_t axis = 0; axis < 3; ++axis)
        CHECK (other->courantSquared (axis) == grid->courantSquared (axis));
    CHECK (other->stabilityNumber() == grid->stabilityNumber());
    CHECK (other->dimensions().widthM == 61.0 * grid->spacingM (0));
    CHECK (other->dimensions().depthM == 9.0 * grid->spacingM (1));
    CHECK (other->dimensions().heightM == 37.0 * grid->spacingM (2));

    CHECK_FALSE (grid->withCellCounts ({ 0, 10, 10 }).has_value());
    CHECK_FALSE (grid->withCellCounts ({ 1024, 1024, 1024 }).has_value());
}
