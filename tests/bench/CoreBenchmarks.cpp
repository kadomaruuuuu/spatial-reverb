// Benchmarks of the acoustic simulation core (docs/performance.md).
// Not run by ctest. Run by hand, preferably in the release preset:
//   build/release/tests/spatial_core_bench --benchmark-samples 50

#include <spatial/AcousticMaterial.h>
#include <spatial/Medium.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace
{
spatial::RoomModel makeRoom()
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("concrete"));
    return spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials);
}
} // namespace

TEST_CASE ("Core benchmarks", "[!benchmark]")
{
    const auto room = makeRoom();

    // 1024 random rays from inside the room, prepared outside the timing.
    std::vector<spatial::Ray> rays;
    spatial::RandomStream setup (1, 0);
    for (int i = 0; i < 1024; ++i)
        rays.push_back ({ { 0.5 + 9.0 * setup.nextDouble(), 0.5 + 7.0 * setup.nextDouble(), 0.5 + 3.0 * setup.nextDouble() },
                          spatial::uniformSphereDirection (setup.nextDouble(), setup.nextDouble()) });

    BENCHMARK ("RoomModel::intersect, 1024 rays")
    {
        auto sum = 0.0;
        for (const auto& ray : rays)
            if (const auto hit = room.intersect (ray))
                sum += hit->distanceM;
        return sum;
    };

    BENCHMARK ("1024 bounces (intersect + Lambert or mirror direction)")
    {
        spatial::RandomStream random (2, 0);
        spatial::Ray ray = rays.front();
        auto sum = 0.0;
        for (int bounce = 0; bounce < 1024; ++bounce)
        {
            const auto hit = room.intersect (ray);
            if (! hit)
                break;
            sum += hit->distanceM;
            const auto direction = random.nextDouble() < 0.5
                                       ? spatial::lambertDirection (hit->normal, random.nextDouble(), random.nextDouble())
                                       : spatial::reflectDirection (ray.direction, hit->normal);
            ray = { hit->pointM, direction };
        }
        return sum;
    };

    BENCHMARK ("Medium construction (ISO 9613-1, 8 bands)")
    {
        return spatial::Medium (21.5, 43.0);
    };

    const spatial::Medium medium;
    BENCHMARK ("Medium::airEnergyFactors, 1024 distances")
    {
        auto sum = 0.0;
        for (int i = 0; i < 1024; ++i)
            sum += medium.airEnergyFactors (0.01 * i)[7];
        return sum;
    };

    BENCHMARK ("RandomStream::nextDouble x 1024")
    {
        spatial::RandomStream random (3, 0);
        auto sum = 0.0;
        for (int i = 0; i < 1024; ++i)
            sum += random.nextDouble();
        return sum;
    };

    BENCHMARK ("RandomStream construction x 1024")
    {
        std::uint64_t sum = 0;
        for (std::uint64_t index = 0; index < 1024; ++index)
            sum += spatial::RandomStream (4, index).nextUint64();
        return sum;
    };

    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("wood"));
    const spatial::SimulationScene scene { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials), { { 5.05, 4.0, 1.2 }, {} }, { { 5.0, 4.0, 1.2 }, {} }, medium };
    BENCHMARK ("applyPositionConstraints (copies the scene)")
    {
        return spatial::applyPositionConstraints (scene).source.positionM.x;
    };
}
