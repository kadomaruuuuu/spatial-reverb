#include <spatial/Geometry.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/Vec3.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>

using Catch::Matchers::WithinAbs;
using spatial::Plane;
using spatial::Ray;
using spatial::Vec3;

TEST_CASE ("Vec3 arithmetic", "[core][geometry]")
{
    const Vec3 a { 1.0, 2.0, 3.0 };
    const Vec3 b { -4.0, 5.0, 0.5 };

    CHECK (a + b == Vec3 { -3.0, 7.0, 3.5 });
    CHECK (a - b == Vec3 { 5.0, -3.0, 2.5 });
    CHECK (2.0 * a == Vec3 { 2.0, 4.0, 6.0 });
    CHECK (a * 2.0 == Vec3 { 2.0, 4.0, 6.0 });
    CHECK (a / 2.0 == Vec3 { 0.5, 1.0, 1.5 });
    CHECK (-a == Vec3 { -1.0, -2.0, -3.0 });
    CHECK (spatial::dot (a, b) == 7.5);
    CHECK (spatial::cross (Vec3 { 1.0, 0.0, 0.0 }, Vec3 { 0.0, 1.0, 0.0 }) == Vec3 { 0.0, 0.0, 1.0 });
    CHECK (spatial::length (Vec3 { 3.0, 4.0, 12.0 }) == 13.0);
    CHECK (spatial::distance (Vec3 { 1.0, 1.0, 1.0 }, Vec3 { 4.0, 5.0, 1.0 }) == 5.0);
    CHECK_THAT (spatial::length (spatial::normalized (a)), WithinAbs (1.0, 1e-15));
    CHECK (spatial::normalized (Vec3 {}) == Vec3 {});
}

TEST_CASE ("A ray along an axis meets a plane at the hand-computed distance", "[core][geometry]")
{
    const Plane plane { { 1.0, 0.0, 0.0 }, 2.0 }; // x = 2
    const auto t = spatial::intersectRayPlane (Ray { { 0.0, 1.0, 1.0 }, { 1.0, 0.0, 0.0 } }, plane);
    REQUIRE (t.has_value());
    CHECK (*t == 2.0);
}

TEST_CASE ("An oblique ray meets a plane at the hand-computed distance", "[core][geometry]")
{
    // From the origin at 45 degrees in the x-y plane to x = 3: t = 3 * sqrt(2).
    const Plane plane { { 1.0, 0.0, 0.0 }, 3.0 };
    const Vec3 direction = spatial::normalized (Vec3 { 1.0, 1.0, 0.0 });
    const auto t = spatial::intersectRayPlane (Ray { {}, direction }, plane);
    REQUIRE (t.has_value());
    CHECK_THAT (*t, WithinAbs (3.0 * std::sqrt (2.0), 1e-12));

    const auto point = Vec3 {} + *t * direction;
    CHECK_THAT (point.x, WithinAbs (3.0, 1e-12));
    CHECK_THAT (point.y, WithinAbs (3.0, 1e-12));
}

TEST_CASE ("A ray parallel to a plane does not meet it", "[core][geometry]")
{
    const Plane floor { { 0.0, 0.0, 1.0 }, 0.0 };
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { 0.0, 0.0, 1.0 }, { 1.0, 0.0, 0.0 } }, floor).has_value());
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { 0.0, 0.0, 0.0 }, { 0.0, 1.0, 0.0 } }, floor).has_value());
}

TEST_CASE ("NaN in a ray gives no intersection", "[core][geometry]")
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const Plane floor { { 0.0, 0.0, 1.0 }, 0.0 };
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { 0.0, 0.0, nan }, { 0.0, 0.0, -1.0 } }, floor).has_value());
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { 0.0, 0.0, 1.0 }, { 0.0, 0.0, nan } }, floor).has_value());

    // A NaN in a component the plane does not depend on also counts.
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { nan, 0.0, 1.0 }, { 0.0, 0.0, -1.0 } }, floor).has_value());
    CHECK_FALSE (spatial::intersectRayPlane (Ray { { 0.0, 0.0, 1.0 }, { nan, 0.0, -1.0 } }, floor).has_value());
}

TEST_CASE ("A plane behind the ray is not met, a plane at the origin is met at 0", "[core][geometry]")
{
    const Plane plane { { 1.0, 0.0, 0.0 }, -1.0 }; // x = -1
    CHECK_FALSE (spatial::intersectRayPlane (Ray { {}, { 1.0, 0.0, 0.0 } }, plane).has_value());

    const auto t = spatial::intersectRayPlane (Ray { { -1.0, 0.0, 0.0 }, { 1.0, 0.0, 0.0 } }, plane);
    REQUIRE (t.has_value());
    CHECK (*t == 0.0);
}

TEST_CASE ("The reflection vector follows r = d - 2(d.n)n", "[core][geometry][reflection]")
{
    // 45 degrees onto the floor: the z component flips.
    const auto d = spatial::normalized (Vec3 { 1.0, 0.0, -1.0 });
    const auto r = spatial::reflectDirection (d, Vec3 { 0.0, 0.0, 1.0 });
    CHECK_THAT (r.x, WithinAbs (d.x, 1e-15));
    CHECK_THAT (r.y, WithinAbs (0.0, 1e-15));
    CHECK_THAT (r.z, WithinAbs (-d.z, 1e-15));

    // Normal incidence reverses the direction.
    CHECK (spatial::reflectDirection (Vec3 { 0.0, -1.0, 0.0 }, Vec3 { 0.0, 1.0, 0.0 }) == Vec3 { 0.0, 1.0, 0.0 });

    // The side the normal points to does not matter.
    CHECK (spatial::reflectDirection (d, Vec3 { 0.0, 0.0, -1.0 }) == r);
}

TEST_CASE ("Reflection keeps the length, and reflecting twice gives the original direction", "[core][geometry][reflection]")
{
    spatial::RandomStream random (7, 0);
    for (int i = 0; i < 1000; ++i)
    {
        const auto d = spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble());
        const auto n = spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble());
        const auto r = spatial::reflectDirection (d, n);

        CHECK_THAT (spatial::length (r), WithinAbs (1.0, 1e-12));
        CHECK_THAT (spatial::dot (r, n), WithinAbs (-spatial::dot (d, n), 1e-12)); // angle of incidence = angle of reflection

        const auto back = spatial::reflectDirection (r, n);
        CHECK_THAT (back.x, WithinAbs (d.x, 1e-12));
        CHECK_THAT (back.y, WithinAbs (d.y, 1e-12));
        CHECK_THAT (back.z, WithinAbs (d.z, 1e-12));
    }
}
