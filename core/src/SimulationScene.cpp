#include "spatial/SimulationScene.h"

#include "detail/Clamp.h"

#include <array>

namespace spatial
{

namespace
{
Vec3 clampIntoAllowedBox (const Vec3& pointM, const RoomDimensions& size) noexcept
{
    return { detail::clampOrLow (pointM.x, minDistanceFromFaceM, size.widthM - minDistanceFromFaceM),
             detail::clampOrLow (pointM.y, minDistanceFromFaceM, size.depthM - minDistanceFromFaceM),
             detail::clampOrLow (pointM.z, minDistanceFromFaceM, size.heightM - minDistanceFromFaceM) };
}

bool isInAllowedBox (const RoomModel& room, const Vec3& pointM) noexcept
{
    return room.contains (pointM, minDistanceFromFaceM - positionToleranceM);
}

bool areFarEnoughApart (const Vec3& a, const Vec3& b) noexcept
{
    return distance (a, b) >= minSourceListenerDistanceM - positionToleranceM;
}
} // namespace

bool satisfiesPositionConstraints (const SimulationScene& scene) noexcept
{
    return isInAllowedBox (scene.room, scene.source.positionM)
        && isInAllowedBox (scene.room, scene.listener.positionM)
        && areFarEnoughApart (scene.source.positionM, scene.listener.positionM);
}

SimulationScene applyPositionConstraints (SimulationScene scene, MovedObject moved)
{
    const auto& size = scene.room.dimensions();
    scene.source.positionM = clampIntoAllowedBox (scene.source.positionM, size);
    scene.listener.positionM = clampIntoAllowedBox (scene.listener.positionM, size);

    auto& movedPosition = moved == MovedObject::source ? scene.source.positionM : scene.listener.positionM;
    const auto& otherPosition = moved == MovedObject::source ? scene.listener.positionM : scene.source.positionM;

    if (areFarEnoughApart (movedPosition, otherPosition))
        return scene;

    const auto offset = movedPosition - otherPosition;
    const auto offsetLength = length (offset);
    const auto away = offsetLength > 0.0 ? offset / offsetLength : Vec3 { 1.0, 0.0, 0.0 };

    const std::array<Vec3, 6> directions { away, -away, Vec3 { 0.0, 1.0, 0.0 }, Vec3 { 0.0, -1.0, 0.0 },
                                           Vec3 { 0.0, 0.0, 1.0 }, Vec3 { 0.0, 0.0, -1.0 } };

    for (const auto& direction : directions)
    {
        const auto candidate = otherPosition + minSourceListenerDistanceM * direction;
        if (isInAllowedBox (scene.room, candidate))
        {
            movedPosition = candidate;
            break;
        }
    }

    return scene;
}

} // namespace spatial
