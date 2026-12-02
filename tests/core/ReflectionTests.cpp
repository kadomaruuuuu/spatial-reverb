#include <spatial/AcousticMaterial.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/Vec3.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <cstddef>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::Vec3;

TEST_CASE ("Reflected energy splits into absorbed, specular and diffuse parts", "[core][reflection]")
{
    // alpha = 0.2, s = 0.3: absorbed 0.2, specular 0.8 * 0.7, diffuse 0.8 * 0.3.
    const auto split = spatial::splitReflectedEnergy (1.0, 0.2, 0.3);
    CHECK_THAT (split.absorbed, WithinAbs (0.2, 1e-15));
    CHECK_THAT (split.specular, WithinAbs (0.56, 1e-15));
    CHECK_THAT (split.diffuse, WithinAbs (0.24, 1e-15));

    const auto mirror = spatial::splitReflectedEnergy (2.0, 0.0, 0.0);
    CHECK (mirror.absorbed == 0.0);
    CHECK (mirror.specular == 2.0);
    CHECK (mirror.diffuse == 0.0);

    const auto absorber = spatial::splitReflectedEnergy (2.0, 1.0, 0.5);
    CHECK (absorber.absorbed == 2.0);
    CHECK (absorber.specular == 0.0);
    CHECK (absorber.diffuse == 0.0);

    const auto diffuser = spatial::splitReflectedEnergy (1.0, 0.0, 1.0);
    CHECK (diffuser.specular == 0.0);
    CHECK (diffuser.diffuse == 1.0);
}

TEST_CASE ("The three parts of a reflection add up to the incident energy", "[core][reflection]")
{
    for (auto alpha = 0.0; alpha <= 1.0; alpha += 0.05)
    {
        for (auto s = 0.0; s <= 1.0; s += 0.05)
        {
            const auto incident = 0.37;
            const auto split = spatial::splitReflectedEnergy (incident, alpha, s);
            CAPTURE (alpha, s);
            CHECK_THAT (split.absorbed + split.specular + split.diffuse, WithinRel (incident, 1e-14));
            CHECK (split.absorbed >= 0.0);
            CHECK (split.specular >= -1e-16);
            CHECK (split.diffuse >= 0.0);
        }
    }
}

TEST_CASE ("A reflection keeps 1 - alpha of the energy in each band", "[core][reflection][bands]")
{
    for (const auto& material : spatial::presetMaterials())
    {
        CAPTURE (material.id);
        const auto factors = spatial::reflectionEnergyFactors (material);
        for (std::size_t band = 0; band < spatial::materialBandCount; ++band)
            CHECK (factors[band] == 1.0 - material.absorption[band]);
        CHECK (factors[7] == 1.0 - material.absorption[6]);
    }

    // After n reflections on concrete, 0.98^n of the 1 kHz energy is left.
    const auto& concrete = *spatial::findPresetMaterial ("concrete");
    auto energy = 1.0;
    for (int n = 0; n < 10; ++n)
        energy *= spatial::reflectionEnergyFactors (concrete)[3];
    CHECK_THAT (energy, WithinRel (std::pow (0.98, 10), 1e-14));
}

TEST_CASE ("Uniform sphere directions are unit vectors spread evenly", "[core][reflection][sampling]")
{
    // Known values: u1 = 0 gives +z, u1 -> 1 gives -z, u1 = 1/2 the equator.
    CHECK (spatial::uniformSphereDirection (0.0, 0.3) == Vec3 { 0.0, 0.0, 1.0 });
    const auto equator = spatial::uniformSphereDirection (0.5, 0.25);
    CHECK_THAT (equator.x, WithinAbs (0.0, 1e-15));
    CHECK_THAT (equator.y, WithinAbs (1.0, 1e-15));
    CHECK (equator.z == 0.0);

    spatial::RandomStream random (11, 0);
    constexpr int count = 200000;
    Vec3 sum;
    auto sumZSquared = 0.0;
    std::array<int, 8> octants {};

    for (int i = 0; i < count; ++i)
    {
        const auto d = spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble());
        REQUIRE_THAT (spatial::length (d), WithinAbs (1.0, 1e-12));
        sum += d;
        sumZSquared += d.z * d.z;
        const auto octant = (d.x > 0.0 ? 1 : 0) + (d.y > 0.0 ? 2 : 0) + (d.z > 0.0 ? 4 : 0);
        ++octants[static_cast<std::size_t> (octant)];
    }

    // Each component has mean 0 and variance 1/3; z^2 has mean 1/3 and
    // variance 1/5 - 1/9 = 4/45. Tolerance: 5 standard errors.
    const auto n = static_cast<double> (count);
    const auto componentTolerance = 5.0 * std::sqrt (1.0 / 3.0 / n);
    CHECK (std::abs (sum.x / n) < componentTolerance);
    CHECK (std::abs (sum.y / n) < componentTolerance);
    CHECK (std::abs (sum.z / n) < componentTolerance);
    CHECK (std::abs (sumZSquared / n - 1.0 / 3.0) < 5.0 * std::sqrt (4.0 / 45.0 / n));

    // Each octant gets 1/8 of the directions (binomial standard deviation).
    const auto expected = n / 8.0;
    const auto octantTolerance = 5.0 * std::sqrt (n * (1.0 / 8.0) * (7.0 / 8.0));
    for (const auto hits : octants)
        CHECK (std::abs (static_cast<double> (hits) - expected) < octantTolerance);
}

TEST_CASE ("Lambert directions follow the cosine law around the normal", "[core][reflection][sampling]")
{
    const std::array<Vec3, 8> normals { Vec3 { 1.0, 0.0, 0.0 }, Vec3 { -1.0, 0.0, 0.0 }, Vec3 { 0.0, 1.0, 0.0 },
                                        Vec3 { 0.0, -1.0, 0.0 }, Vec3 { 0.0, 0.0, 1.0 }, Vec3 { 0.0, 0.0, -1.0 },
                                        spatial::normalized (Vec3 { 1.0, -2.0, 0.5 }), spatial::normalized (Vec3 { -0.3, 0.1, -0.9 }) };

    for (const auto& normal : normals)
    {
        CAPTURE (normal.x, normal.y, normal.z);

        // u1 = 0 leaves along the normal.
        const auto straight = spatial::lambertDirection (normal, 0.0, 0.4);
        CHECK_THAT (straight.x, WithinAbs (normal.x, 1e-15));
        CHECK_THAT (straight.y, WithinAbs (normal.y, 1e-15));
        CHECK_THAT (straight.z, WithinAbs (normal.z, 1e-15));

        spatial::RandomStream random (13, 0);
        constexpr int count = 100000;
        auto sumCos = 0.0;
        auto sumCosSquared = 0.0;
        auto belowHalf = 0;
        Vec3 sumTangential;

        for (int i = 0; i < count; ++i)
        {
            const auto d = spatial::lambertDirection (normal, random.nextDouble(), random.nextDouble());
            REQUIRE_THAT (spatial::length (d), WithinAbs (1.0, 1e-12));
            const auto cosTheta = spatial::dot (d, normal);
            REQUIRE (cosTheta >= 0.0);
            sumCos += cosTheta;
            sumCosSquared += cosTheta * cosTheta;
            belowHalf += cosTheta < 0.5 ? 1 : 0;
            sumTangential += d - cosTheta * normal;
        }

        // With the density cos(theta) / pi: E[cos] = 2/3 (variance 1/18),
        // E[cos^2] = 1/2 (variance 1/12), P(cos < c) = c^2.
        const auto n = static_cast<double> (count);
        CHECK (std::abs (sumCos / n - 2.0 / 3.0) < 5.0 * std::sqrt (1.0 / 18.0 / n));
        CHECK (std::abs (sumCosSquared / n - 0.5) < 5.0 * std::sqrt (1.0 / 12.0 / n));
        CHECK (std::abs (belowHalf / n - 0.25) < 5.0 * std::sqrt (0.25 * 0.75 / n));

        // No preferred direction along the face: the tangential parts average out.
        CHECK (spatial::length (sumTangential / n) < 5.0 * std::sqrt (1.0 / 3.0 / n));
    }
}
