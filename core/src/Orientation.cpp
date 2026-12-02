#include "spatial/Orientation.h"

#include <cmath>
#include <numbers>

namespace spatial
{

Vec3 forwardDirection (const Orientation& orientation) noexcept
{
    constexpr auto radiansPerDegree = std::numbers::pi / 180.0;
    const auto yaw = orientation.yawDegrees * radiansPerDegree;
    const auto pitch = orientation.pitchDegrees * radiansPerDegree;
    const auto horizontal = std::cos (pitch);
    return { -std::sin (yaw) * horizontal, std::cos (yaw) * horizontal, std::sin (pitch) };
}

Vec3 leftDirection (const Orientation& orientation) noexcept
{
    constexpr auto radiansPerDegree = std::numbers::pi / 180.0;
    const auto yaw = orientation.yawDegrees * radiansPerDegree;
    return { -std::cos (yaw), -std::sin (yaw), 0.0 };
}

} // namespace spatial
