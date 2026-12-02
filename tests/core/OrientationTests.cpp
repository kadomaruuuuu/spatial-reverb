#include <spatial/AcousticListener.h>
#include <spatial/Orientation.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>

using Catch::Matchers::WithinAbs;
using spatial::Orientation;
using spatial::Vec3;

namespace
{
void checkDirection (const Vec3& actual, const Vec3& expected)
{
    CHECK_THAT (actual.x, WithinAbs (expected.x, 1e-15));
    CHECK_THAT (actual.y, WithinAbs (expected.y, 1e-15));
    CHECK_THAT (actual.z, WithinAbs (expected.z, 1e-15));
}
} // namespace

TEST_CASE ("Yaw 0 faces +y and positive yaw turns counter-clockwise", "[core][orientation]")
{
    checkDirection (spatial::forwardDirection ({ 0.0, 0.0 }), { 0.0, 1.0, 0.0 });
    checkDirection (spatial::forwardDirection ({ 90.0, 0.0 }), { -1.0, 0.0, 0.0 });
    checkDirection (spatial::forwardDirection ({ -90.0, 0.0 }), { 1.0, 0.0, 0.0 });
    checkDirection (spatial::forwardDirection ({ 180.0, 0.0 }), { 0.0, -1.0, 0.0 });

    // Counter-clockwise seen from above: +y turns towards -x, so the cross
    // product of the two directions points up.
    const auto before = spatial::forwardDirection ({ 10.0, 0.0 });
    const auto after = spatial::forwardDirection ({ 20.0, 0.0 });
    CHECK (spatial::cross (before, after).z > 0.0);
}

TEST_CASE ("Positive pitch faces upwards", "[core][orientation]")
{
    checkDirection (spatial::forwardDirection ({ 0.0, 90.0 }), { 0.0, 0.0, 1.0 });
    checkDirection (spatial::forwardDirection ({ 0.0, -90.0 }), { 0.0, 0.0, -1.0 });

    const auto half = std::sqrt (0.5);
    checkDirection (spatial::forwardDirection ({ 0.0, 45.0 }), { 0.0, half, half });
    checkDirection (spatial::forwardDirection ({ 90.0, -45.0 }), { -half, 0.0, -half });
}

TEST_CASE ("The forward direction is a unit vector", "[core][orientation]")
{
    for (auto yaw = -180.0; yaw <= 180.0; yaw += 15.0)
        for (auto pitch = -90.0; pitch <= 90.0; pitch += 15.0)
            CHECK_THAT (spatial::length (spatial::forwardDirection ({ yaw, pitch })), WithinAbs (1.0, 1e-15));
}

TEST_CASE ("The listener faces along its orientation", "[core][orientation]")
{
    const spatial::AcousticListener listener { { 1.0, 2.0, 1.2 }, { 90.0, 0.0 } };
    checkDirection (listener.forward(), { -1.0, 0.0, 0.0 });
    checkDirection (listener.left(), { 0.0, -1.0, 0.0 });
}

TEST_CASE ("The left ear points left of the facing direction and stays level", "[core][orientation]")
{
    // Facing +y with z up, the left is -x; facing -x, the left is -y.
    checkDirection (spatial::leftDirection ({ 0.0, 0.0 }), { -1.0, 0.0, 0.0 });
    checkDirection (spatial::leftDirection ({ 90.0, 0.0 }), { 0.0, -1.0, 0.0 });
    checkDirection (spatial::leftDirection ({ -90.0, 0.0 }), { 0.0, 1.0, 0.0 });
    checkDirection (spatial::leftDirection ({ 180.0, 0.0 }), { 1.0, 0.0, 0.0 });

    // Without roll, pitch does not tilt the ears.
    checkDirection (spatial::leftDirection ({ 30.0, 60.0 }), spatial::leftDirection ({ 30.0, 0.0 }));

    for (auto yaw = -180.0; yaw <= 180.0; yaw += 15.0)
        for (auto pitch = -90.0; pitch <= 90.0; pitch += 15.0)
        {
            const spatial::Orientation orientation { yaw, pitch };
            const auto left = spatial::leftDirection (orientation);
            const auto forward = spatial::forwardDirection (orientation);
            CHECK_THAT (spatial::length (left), WithinAbs (1.0, 1e-15));
            CHECK_THAT (left.z, WithinAbs (0.0, 1e-15));
            CHECK_THAT (spatial::dot (left, forward), WithinAbs (0.0, 1e-15));
            // Up, forward and left form a right-handed set: forward x left
            // has no downward part (it is up when the pitch is 0).
            CHECK (spatial::cross (forward, left).z >= -1e-15);
        }
}
