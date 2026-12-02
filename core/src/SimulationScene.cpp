#include "spatial/SimulationScene.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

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

SimulationScene applyDragConstraints (SimulationScene scene, MovedObject moved, const Vec3& targetM)
{
    scene = applyPositionConstraints (std::move (scene), moved);

    auto& movedPosition = moved == MovedObject::source ? scene.source.positionM : scene.listener.positionM;
    const auto& otherPosition = moved == MovedObject::source ? scene.listener.positionM : scene.source.positionM;

    const auto keepIfNaN = [] (double target, double current) { return std::isnan (target) ? current : target; };
    const auto target = clampIntoAllowedBox ({ keepIfNaN (targetM.x, movedPosition.x),
                                               keepIfNaN (targetM.y, movedPosition.y),
                                               keepIfNaN (targetM.z, movedPosition.z) },
                                             scene.room.dimensions());

    // Points on the way: p(t) = start + t * step, 0 <= t <= 1. They are all in
    // the allowed box, because the box is convex and both ends are in it.
    // p(t) is inside the sphere around the other object where
    // g(t) = a t^2 + b t + c < 0.
    const auto step = target - movedPosition;
    const auto fromOther = movedPosition - otherPosition;
    const auto a = dot (step, step);
    const auto b = 2.0 * dot (fromOther, step);
    const auto c = dot (fromOther, fromOther) - minSourceListenerDistanceM * minSourceListenerDistanceM;
    const auto discriminant = b * b - 4.0 * a * c;

    auto stops = false;
    auto stopAt = 0.0;
    if (a > 0.0 && discriminant > 0.0)
    {
        // Roots without cancellation (Numerical Recipes, 3rd ed., 5.6).
        const auto q = -0.5 * (b + std::copysign (std::sqrt (discriminant), b));
        const auto t1 = std::min (q / a, c / q);
        const auto t2 = std::max (q / a, c / q);

        if (t1 >= 0.0)
        {
            stops = t1 < 1.0; // the line enters the sphere ahead
            stopAt = t1;
        }
        else
        {
            // The sphere lies behind (t2 <= 0), or the start is on it within
            // the tolerance (t2 > 0): stay if moving into it, go freely if
            // moving out of it.
            stops = t2 > 0.0 && b < 0.0;
        }
    }

    movedPosition = stops ? clampIntoAllowedBox (movedPosition + stopAt * step, scene.room.dimensions()) : target;
    return scene;
}

} // namespace spatial
