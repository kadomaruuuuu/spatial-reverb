#pragma once

#include "spatial/AcousticListener.h"
#include "spatial/AcousticSource.h"
#include "spatial/Medium.h"
#include "spatial/RoomModel.h"

namespace spatial
{

// Everything the simulation needs to know about the space. Settings such as
// the ray count are added in later steps (docs/architecture.md 3.1).
struct SimulationScene
{
    RoomModel room;
    AcousticSource source;
    AcousticListener listener;
    Medium medium;
};

// Numerical limits on the positions (docs/acoustic-model.md 1.1).
inline constexpr double minDistanceFromFaceM = 0.1;
inline constexpr double minSourceListenerDistanceM = 0.2;

// Rounding allowance when checking the limits.
inline constexpr double positionToleranceM = 1e-9;

// The object the user is moving. Only this one is moved to keep the
// source and the listener apart. Loading and restoring use the source.
enum class MovedObject
{
    source,
    listener
};

// True when the source and the listener are at least minDistanceFromFaceM
// from every face and at least minSourceListenerDistanceM apart.
[[nodiscard]] bool satisfiesPositionConstraints (const SimulationScene& scene) noexcept;

// The scene with the positions moved to satisfy the constraints
// (docs/acoustic-model.md 1.1):
// 1. Each point is clamped to at least minDistanceFromFaceM from every face
//    (NaN coordinates become the lower limit).
// 2. If the two are closer than minSourceListenerDistanceM, the moved object
//    goes to that distance from the other one: away from it, or +x when both
//    are at the same point. If that leaves the allowed box, it tries the
//    opposite direction, then +y, -y, +z, -z. One of the y directions always
//    fits, because the room is at least 1 m in every direction.
// Every input path (numbers, dragging, room resizing, presets, restored
// states, the CLI) and the simulation entry use this function.
[[nodiscard]] SimulationScene applyPositionConstraints (SimulationScene scene, MovedObject moved = MovedObject::source);

} // namespace spatial
