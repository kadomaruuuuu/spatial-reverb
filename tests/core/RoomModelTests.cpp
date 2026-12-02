#include <spatial/AcousticMaterial.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/RoomModel.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <optional>

using Catch::Matchers::WithinAbs;
using spatial::Face;
using spatial::Ray;
using spatial::RoomModel;
using spatial::Vec3;

namespace
{
std::array<spatial::AcousticMaterial, spatial::faceCount> allFacesOf (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*material);
    return materials;
}

RoomModel makeRoom (double widthM, double depthM, double heightM)
{
    return RoomModel ({ widthM, depthM, heightM }, allFacesOf ("concrete"));
}

void checkHit (const std::optional<spatial::RoomHit>& hit, Face face, const Vec3& pointM, double distanceM)
{
    REQUIRE (hit.has_value());
    CHECK (hit->face == face);
    CHECK_THAT (hit->pointM.x, WithinAbs (pointM.x, 1e-12));
    CHECK_THAT (hit->pointM.y, WithinAbs (pointM.y, 1e-12));
    CHECK_THAT (hit->pointM.z, WithinAbs (pointM.z, 1e-12));
    CHECK_THAT (hit->distanceM, WithinAbs (distanceM, 1e-12));
    CHECK (hit->normal == spatial::inwardNormal (face));
}
} // namespace

TEST_CASE ("Room volume and areas", "[core][room]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);
    CHECK (room.volume() == 320.0);
    CHECK (room.surfaceArea() == 2.0 * (80.0 + 40.0 + 32.0));
    CHECK (room.faceArea (Face::left) == 32.0);
    CHECK (room.faceArea (Face::right) == 32.0);
    CHECK (room.faceArea (Face::front) == 40.0);
    CHECK (room.faceArea (Face::back) == 40.0);
    CHECK (room.faceArea (Face::floor) == 80.0);
    CHECK (room.faceArea (Face::ceiling) == 80.0);

    auto sum = 0.0;
    for (const auto face : spatial::allFaces)
        sum += room.faceArea (face);
    CHECK (sum == room.surfaceArea());
}

TEST_CASE ("Room sizes are clamped to the allowed range", "[core][room]")
{
    CHECK (makeRoom (0.5, 200.0, 60.0).dimensions() == spatial::RoomDimensions { 1.0, 100.0, 50.0 });
    CHECK (makeRoom (100.0, 1.0, 50.0).dimensions() == spatial::RoomDimensions { 100.0, 1.0, 50.0 });

    const auto nan = std::numeric_limits<double>::quiet_NaN();
    CHECK (makeRoom (nan, nan, nan).dimensions() == spatial::RoomDimensions { 1.0, 1.0, 1.0 });
}

TEST_CASE ("Each face keeps its own material", "[core][room]")
{
    auto room = makeRoom (5.0, 4.0, 3.0);
    room.setMaterial (Face::floor, *spatial::findPresetMaterial ("carpet"));
    CHECK (room.material (Face::floor).id == "carpet");
    CHECK (room.material (Face::ceiling).id == "concrete");
}

TEST_CASE ("Inward normals point into the room", "[core][room]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);
    const Vec3 centre { 5.0, 4.0, 2.0 };
    for (const auto face : spatial::allFaces)
    {
        const auto plane = room.facePlane (face);
        CHECK (spatial::length (plane.normal) == 1.0);
        CHECK (spatial::dot (plane.normal, centre) > plane.offset);
    }
}

TEST_CASE ("Axis-parallel rays from the centre hit each face", "[core][room][intersection]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);
    const Vec3 centre { 5.0, 4.0, 2.0 };

    checkHit (room.intersect (Ray { centre, { -1.0, 0.0, 0.0 } }), Face::left, { 0.0, 4.0, 2.0 }, 5.0);
    checkHit (room.intersect (Ray { centre, { 1.0, 0.0, 0.0 } }), Face::right, { 10.0, 4.0, 2.0 }, 5.0);
    checkHit (room.intersect (Ray { centre, { 0.0, -1.0, 0.0 } }), Face::front, { 5.0, 0.0, 2.0 }, 4.0);
    checkHit (room.intersect (Ray { centre, { 0.0, 1.0, 0.0 } }), Face::back, { 5.0, 8.0, 2.0 }, 4.0);
    checkHit (room.intersect (Ray { centre, { 0.0, 0.0, -1.0 } }), Face::floor, { 5.0, 4.0, 0.0 }, 2.0);
    checkHit (room.intersect (Ray { centre, { 0.0, 0.0, 1.0 } }), Face::ceiling, { 5.0, 4.0, 4.0 }, 2.0);
}

TEST_CASE ("An oblique ray hits the hand-computed point", "[core][room][intersection]")
{
    // From (1, 1, 1) along (1, 1, 1): z reaches 4 first, after 3 * sqrt(3).
    const auto room = makeRoom (10.0, 8.0, 4.0);
    const auto direction = spatial::normalized (Vec3 { 1.0, 1.0, 1.0 });
    checkHit (room.intersect (Ray { { 1.0, 1.0, 1.0 }, direction }), Face::ceiling, { 4.0, 4.0, 4.0 }, 3.0 * std::sqrt (3.0));

    // From (2, 1, 1) along (-2, 3, 0)/sqrt(13): x = 0 after sqrt(13), at y = 4.
    const auto direction2 = spatial::normalized (Vec3 { -2.0, 3.0, 0.0 });
    checkHit (room.intersect (Ray { { 2.0, 1.0, 1.0 }, direction2 }), Face::left, { 0.0, 4.0, 1.0 }, std::sqrt (13.0));
}

TEST_CASE ("A ray parallel to a face does not hit it", "[core][room][intersection]")
{
    // The ray runs along the floor (z = 0) and must hit the right wall.
    const auto room = makeRoom (10.0, 8.0, 4.0);
    checkHit (room.intersect (Ray { { 2.0, 3.0, 0.0 }, { 1.0, 0.0, 0.0 } }), Face::right, { 10.0, 3.0, 0.0 }, 8.0);
}

TEST_CASE ("A ray that hits an edge or a corner", "[core][room][intersection]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);

    // Edge between the right wall and the back wall, both 4 m away along
    // the diagonal: equal distances, the first face in the order wins.
    const auto diagonal = spatial::normalized (Vec3 { 1.0, 1.0, 0.0 });
    checkHit (room.intersect (Ray { { 6.0, 4.0, 2.0 }, diagonal }), Face::right, { 10.0, 8.0, 2.0 }, 4.0 * std::sqrt (2.0));

    // Corner (10, 8, 4), 2 m away on every axis.
    const auto toCorner = spatial::normalized (Vec3 { 1.0, 1.0, 1.0 });
    checkHit (room.intersect (Ray { { 8.0, 6.0, 2.0 }, toCorner }), Face::right, { 10.0, 8.0, 4.0 }, 2.0 * std::sqrt (3.0));

    // Corner (0, 0, 0).
    checkHit (room.intersect (Ray { { 2.0, 2.0, 2.0 }, -toCorner }), Face::left, { 0.0, 0.0, 0.0 }, 2.0 * std::sqrt (3.0));
}

TEST_CASE ("A ray that starts on a face goes to the opposite side", "[core][room][intersection]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);
    checkHit (room.intersect (Ray { { 0.0, 4.0, 2.0 }, { 1.0, 0.0, 0.0 } }), Face::right, { 10.0, 4.0, 2.0 }, 10.0);
    checkHit (room.intersect (Ray { { 3.0, 4.0, 0.0 }, { 0.0, 0.0, 1.0 } }), Face::ceiling, { 3.0, 4.0, 4.0 }, 4.0);
}

TEST_CASE ("Rays from outside the room or without a direction are not traced", "[core][room][intersection]")
{
    const auto room = makeRoom (10.0, 8.0, 4.0);

    // Within the rounding allowance the ray is traced.
    checkHit (room.intersect (Ray { { -1e-12, 4.0, 2.0 }, { 1.0, 0.0, 0.0 } }), Face::right, { 10.0, 4.0, 2.0 }, 10.0 + 1e-12);

    CHECK_FALSE (room.intersect (Ray { { -1.0, 4.0, 2.0 }, { 1.0, 0.0, 0.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 4.5 }, { 0.0, 0.0, -1.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { 0.0, 0.0, 0.0 } }).has_value());

    const auto nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE (room.intersect (Ray { { nan, 4.0, 2.0 }, { 1.0, 0.0, 0.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { nan, nan, nan } }).has_value());

    // One bad component is enough: it would otherwise be skipped like a
    // parallel axis and leak into the hit point.
    const auto inf = std::numeric_limits<double>::infinity();
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { nan, 1.0, 0.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { 0.6, nan, 0.8 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { 1.0, 0.0, nan } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { inf, 0.0, 0.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, 4.0, 2.0 }, { 0.0, -inf, 0.0 } }).has_value());
    CHECK_FALSE (room.intersect (Ray { { 5.0, nan, 2.0 }, { 1.0, 0.0, 0.0 } }).has_value());
}

TEST_CASE ("A ray bouncing many times stays inside the room", "[core][room][intersection]")
{
    // Mixed specular and diffuse bounces, as the ray tracer will do. Every
    // hit point must lie on its face, so rounding never lets a ray escape.
    const std::array<spatial::RoomDimensions, 3> sizes { { { 10.0, 8.0, 4.0 }, { 1.0, 1.0, 1.0 }, { 100.0, 3.7, 50.0 } } };

    for (const auto& size : sizes)
    {
        CAPTURE (size.widthM, size.depthM, size.heightM);
        const auto room = makeRoom (size.widthM, size.depthM, size.heightM);
        spatial::RandomStream random (2026, 12);

        Ray ray { { size.widthM * 0.3, size.depthM * 0.6, size.heightM * 0.5 },
                  spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble()) };

        for (int bounce = 0; bounce < 20000; ++bounce)
        {
            const auto hit = room.intersect (ray);
            REQUIRE (hit.has_value());
            REQUIRE (room.contains (hit->pointM));
            REQUIRE (hit->distanceM >= 0.0);

            const auto diffuse = random.nextDouble() < 0.5;
            const auto direction = diffuse ? spatial::lambertDirection (hit->normal, random.nextDouble(), random.nextDouble())
                                           : spatial::reflectDirection (ray.direction, hit->normal);
            REQUIRE (spatial::dot (direction, hit->normal) >= 0.0);
            ray = Ray { hit->pointM, spatial::normalized (direction) };
        }
    }
}
