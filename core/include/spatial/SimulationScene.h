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
// Inputs that set a position without a path (numbers, room resizing,
// presets, restored states, the CLI) and the simulation entry use this
// function. Dragging uses applyDragConstraints.
[[nodiscard]] SimulationScene applyPositionConstraints (SimulationScene scene, MovedObject moved = MovedObject::source);

// One step of a drag (docs/acoustic-model.md 1.1, gui-design.md 2): the
// moved object goes from where it is towards targetM in a straight line and
// stops at the first limit on the way, so it never jumps past the other
// object or to the other side of it.
// 1. targetM is clamped into the allowed box, coordinate by coordinate: the
//    object stops at a face and can still slide along it. A NaN coordinate
//    keeps its current value.
// 2. If the line from the current position to the clamped target enters the
//    sphere of radius minSourceListenerDistanceM around the other object,
//    the object stops where the line first meets the sphere. Moving away
//    from the sphere, or along a line that misses it, is not limited.
// If the scene does not satisfy the constraints to begin with,
// applyPositionConstraints fixes it first. The other object never moves.
[[nodiscard]] SimulationScene applyDragConstraints (SimulationScene scene, MovedObject moved, const Vec3& targetM);

} // namespace spatial
