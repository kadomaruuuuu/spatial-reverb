#pragma once

#include "spatial/Vec3.h"

namespace spatial
{

// Facing direction as two angles (docs/acoustic-model.md 1):
// yaw = rotation about the z axis; 0 degrees faces +y, positive turns
// counter-clockwise seen from above (90 degrees faces -x).
// pitch = elevation; positive faces upwards. There is no roll.
struct Orientation
{
    double yawDegrees = 0.0;
    double pitchDegrees = 0.0;

    friend constexpr bool operator== (const Orientation&, const Orientation&) = default;
};

// Unit vector of the facing direction:
// (-sin(yaw) cos(pitch), cos(yaw) cos(pitch), sin(pitch)).
[[nodiscard]] Vec3 forwardDirection (const Orientation& orientation) noexcept;

// Unit vector towards the listener's left ear: (-cos(yaw), -sin(yaw), 0).
// Without roll the ears stay level, so pitch does not change it.
[[nodiscard]] Vec3 leftDirection (const Orientation& orientation) noexcept;

} // namespace spatial
