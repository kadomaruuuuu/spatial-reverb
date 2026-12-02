#include <spatial/AcousticMaterial.h>
#include <spatial/RandomStream.h>
#include <spatial/SimulationScene.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using Catch::Matchers::WithinAbs;
using spatial::MovedObject;
using spatial::SimulationScene;
using spatial::Vec3;

namespace
{
SimulationScene makeScene (spatial::RoomDimensions size, Vec3 sourceM, Vec3 listenerM)
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("concrete"));
    return SimulationScene { spatial::RoomModel (size, materials), { sourceM, {} }, { listenerM, {} }, spatial::Medium() };
}

void checkPoint (const Vec3& actual, const Vec3& expected)
{
    CHECK_THAT (actual.x, WithinAbs (expected.x, 1e-12));
    CHECK_THAT (actual.y, WithinAbs (expected.y, 1e-12));
    CHECK_THAT (actual.z, WithinAbs (expected.z, 1e-12));
}
} // namespace

TEST_CASE ("Positions that satisfy the constraints are left alone", "[core][scene]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 2.0, 1.5 }, { 5.0, 4.0, 1.2 });
    CHECK (spatial::satisfiesPositionConstraints (scene));

    const auto constrained = spatial::applyPositionConstraints (scene);
    CHECK (constrained.source.positionM == scene.source.positionM);
    CHECK (constrained.listener.positionM == scene.listener.positionM);

    // Exactly on the limits is allowed.
    CHECK (spatial::satisfiesPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 0.1, 0.1, 0.1 }, { 9.9, 7.9, 3.9 })));
    CHECK (spatial::satisfiesPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 5.0, 4.0, 1.0 }, { 5.2, 4.0, 1.0 })));
}

TEST_CASE ("Points too near a face or outside the room are clamped", "[core][scene]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { -1.0, 9.0, 5.0 }, { 5.0, 0.05, 0.0 });
    CHECK_FALSE (spatial::satisfiesPositionConstraints (scene));

    const auto constrained = spatial::applyPositionConstraints (scene);
    checkPoint (constrained.source.positionM, { 0.1, 7.9, 3.9 });
    checkPoint (constrained.listener.positionM, { 5.0, 0.1, 0.1 });
    CHECK (spatial::satisfiesPositionConstraints (constrained));

    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto broken = spatial::applyPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { nan, nan, nan }, { 5.0, 4.0, 1.2 }));
    checkPoint (broken.source.positionM, { 0.1, 0.1, 0.1 });
    CHECK (spatial::satisfiesPositionConstraints (broken));
}

TEST_CASE ("A source too close to the listener is moved away from it", "[core][scene]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 5.05, 4.0, 1.2 }, { 5.0, 4.0, 1.2 });
    CHECK_FALSE (spatial::satisfiesPositionConstraints (scene));

    // The source moves by default, along the line from the listener.
    const auto bySource = spatial::applyPositionConstraints (scene);
    checkPoint (bySource.source.positionM, { 5.2, 4.0, 1.2 });
    checkPoint (bySource.listener.positionM, { 5.0, 4.0, 1.2 });

    // When the user drags the listener, the listener moves instead.
    const auto byListener = spatial::applyPositionConstraints (scene, MovedObject::listener);
    checkPoint (byListener.source.positionM, { 5.05, 4.0, 1.2 });
    checkPoint (byListener.listener.positionM, { 4.85, 4.0, 1.2 });

    // An oblique offset keeps its direction.
    const auto oblique = spatial::applyPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 5.03, 4.04, 2.0 }, { 5.0, 4.0, 2.0 }));
    checkPoint (oblique.source.positionM, { 5.0 + 0.2 * 0.6, 4.0 + 0.2 * 0.8, 2.0 });
}

TEST_CASE ("Two objects at the same point are separated along +x", "[core][scene]")
{
    const auto constrained = spatial::applyPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 3.0, 3.0, 1.0 }, { 3.0, 3.0, 1.0 }));
    checkPoint (constrained.source.positionM, { 3.2, 3.0, 1.0 });
    checkPoint (constrained.listener.positionM, { 3.0, 3.0, 1.0 });
}

TEST_CASE ("A move that would leave the room goes the other way", "[core][scene]")
{
    // Away from the listener is +x, past the limit 9.9: the source goes to -x.
    const auto constrained = spatial::applyPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 9.9, 4.0, 1.2 }, { 9.85, 4.0, 1.2 }));
    checkPoint (constrained.source.positionM, { 9.65, 4.0, 1.2 });

    // Both at the far corner after clamping: +x is out, -x fits.
    const auto corner = spatial::applyPositionConstraints (makeScene ({ 10.0, 8.0, 4.0 }, { 12.0, 9.0, 5.0 }, { 9.95, 7.95, 3.95 }));
    checkPoint (corner.listener.positionM, { 9.9, 7.9, 3.9 });
    checkPoint (corner.source.positionM, { 9.7, 7.9, 3.9 });
}

TEST_CASE ("When both directions on the line leave the room, the y axis is used", "[core][scene]")
{
    // Smallest room: the allowed box is 0.1 to 0.9 m on every axis. The
    // listener sits near the corner x = y = 0.9 and the source lies along
    // (1, -1, 0) from it: +away leaves through x, -away through y, +y leaves,
    // -y fits.
    const auto offset = 0.05 / std::sqrt (2.0);
    const auto scene = makeScene ({ 1.0, 1.0, 1.0 }, { 0.8 + offset, 0.8 - offset, 0.5 }, { 0.8, 0.8, 0.5 });
    const auto constrained = spatial::applyPositionConstraints (scene);
    checkPoint (constrained.source.positionM, { 0.8, 0.6, 0.5 });
    CHECK (spatial::satisfiesPositionConstraints (constrained));
}

TEST_CASE ("Shrinking the room pulls both objects in", "[core][scene]")
{
    auto scene = makeScene ({ 20.0, 15.0, 6.0 }, { 18.0, 12.0, 5.0 }, { 16.0, 14.0, 1.5 });
    REQUIRE (spatial::satisfiesPositionConstraints (scene));

    scene.room = spatial::RoomModel ({ 5.0, 4.0, 3.0 }, { scene.room.material (spatial::Face::left), scene.room.material (spatial::Face::right),
                                                          scene.room.material (spatial::Face::front), scene.room.material (spatial::Face::back),
                                                          scene.room.material (spatial::Face::floor), scene.room.material (spatial::Face::ceiling) });
    CHECK_FALSE (spatial::satisfiesPositionConstraints (scene));

    const auto constrained = spatial::applyPositionConstraints (scene);
    checkPoint (constrained.listener.positionM, { 4.9, 3.9, 1.5 });
    checkPoint (constrained.source.positionM, { 4.9, 3.9, 2.9 });
    CHECK (spatial::satisfiesPositionConstraints (constrained));
}

TEST_CASE ("Any input ends up satisfying the constraints", "[core][scene]")
{
    spatial::RandomStream random (42, 0);
    const auto uniform = [&random] (double low, double high) { return low + (high - low) * random.nextDouble(); };

    for (int i = 0; i < 20000; ++i)
    {
        const spatial::RoomDimensions size { uniform (1.0, 100.0), uniform (1.0, 100.0), uniform (1.0, 50.0) };

        // Half of the cases put the two close together, near a random spot
        // that may be outside the room.
        const Vec3 listener { uniform (-1.0, size.widthM + 1.0), uniform (-1.0, size.depthM + 1.0), uniform (-1.0, size.heightM + 1.0) };
        const auto spread = i % 2 == 0 ? 0.3 : size.widthM;
        const Vec3 source = listener + Vec3 { uniform (-spread, spread), uniform (-spread, spread), uniform (-spread, spread) };

        const auto moved = i % 3 == 0 ? MovedObject::listener : MovedObject::source;
        const auto scene = makeScene (size, source, listener);
        const auto constrained = spatial::applyPositionConstraints (scene, moved);

        CAPTURE (i, size.widthM, size.depthM, size.heightM);
        REQUIRE (spatial::satisfiesPositionConstraints (constrained));

        // The object that is not moved is only clamped.
        const auto& keptBefore = moved == MovedObject::source ? scene.listener.positionM : scene.source.positionM;
        const auto& keptAfter = moved == MovedObject::source ? constrained.listener.positionM : constrained.source.positionM;
        REQUIRE (keptAfter.x == std::clamp (keptBefore.x, 0.1, constrained.room.dimensions().widthM - 0.1));
        REQUIRE (keptAfter.y == std::clamp (keptBefore.y, 0.1, constrained.room.dimensions().depthM - 0.1));
        REQUIRE (keptAfter.z == std::clamp (keptBefore.z, 0.1, constrained.room.dimensions().heightM - 0.1));

        // Applying the constraints again changes nothing.
        const auto again = spatial::applyPositionConstraints (constrained, moved);
        REQUIRE (again.source.positionM == constrained.source.positionM);
        REQUIRE (again.listener.positionM == constrained.listener.positionM);
    }
}
