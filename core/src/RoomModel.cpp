#include "spatial/RoomModel.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <utility>

namespace spatial
{

Vec3 inwardNormal (Face face) noexcept
{
    switch (face)
    {
        case Face::left: return { 1.0, 0.0, 0.0 };
        case Face::right: return { -1.0, 0.0, 0.0 };
        case Face::front: return { 0.0, 1.0, 0.0 };
        case Face::back: return { 0.0, -1.0, 0.0 };
        case Face::floor: return { 0.0, 0.0, 1.0 };
        case Face::ceiling: return { 0.0, 0.0, -1.0 };
    }
    return {};
}

RoomModel::RoomModel (RoomDimensions dimensions, std::array<AcousticMaterial, faceCount> materials)
    : size { detail::clampOrLow (dimensions.widthM, minWidthM, maxWidthM),
             detail::clampOrLow (dimensions.depthM, minDepthM, maxDepthM),
             detail::clampOrLow (dimensions.heightM, minHeightM, maxHeightM) },
      faceMaterials (std::move (materials))
{
}

void RoomModel::setMaterial (Face face, AcousticMaterial material)
{
    faceMaterials[faceIndex (face)] = std::move (material);
}

double RoomModel::volume() const noexcept
{
    return size.widthM * size.depthM * size.heightM;
}

double RoomModel::surfaceArea() const noexcept
{
    return 2.0 * (size.widthM * size.depthM + size.widthM * size.heightM + size.depthM * size.heightM);
}

double RoomModel::faceArea (Face face) const noexcept
{
    switch (face)
    {
        case Face::left:
        case Face::right: return size.depthM * size.heightM;
        case Face::front:
        case Face::back: return size.widthM * size.heightM;
        case Face::floor:
        case Face::ceiling: return size.widthM * size.depthM;
    }
    return 0.0;
}

Plane RoomModel::facePlane (Face face) const noexcept
{
    // dot(n, p) >= offset holds inside the room.
    switch (face)
    {
        case Face::left: return { inwardNormal (face), 0.0 };
        case Face::right: return { inwardNormal (face), -size.widthM };
        case Face::front: return { inwardNormal (face), 0.0 };
        case Face::back: return { inwardNormal (face), -size.depthM };
        case Face::floor: return { inwardNormal (face), 0.0 };
        case Face::ceiling: return { inwardNormal (face), -size.heightM };
    }
    return {};
}

bool RoomModel::contains (const Vec3& pointM, double marginM) const noexcept
{
    return pointM.x >= marginM && pointM.x <= size.widthM - marginM
        && pointM.y >= marginM && pointM.y <= size.depthM - marginM
        && pointM.z >= marginM && pointM.z <= size.heightM - marginM;
}

std::optional<RoomHit> RoomModel::intersect (const Ray& ray) const noexcept
{
    if (! contains (ray.origin, -originToleranceM))
        return std::nullopt; // outside, or NaN in the origin

    if (! (std::isfinite (ray.direction.x) && std::isfinite (ray.direction.y) && std::isfinite (ray.direction.z)))
        return std::nullopt; // a NaN or infinite component would leak into the hit point

    // Only one face per axis can be hit: the low face (x = 0, y = 0, z = 0)
    // when the direction component is negative, the high one when it is
    // positive. Solving the three axes directly is the same as intersecting
    // the six face planes, but avoids testing faces the ray moves away from.
    const std::array<double, 3> origin { ray.origin.x, ray.origin.y, ray.origin.z };
    const std::array<double, 3> direction { ray.direction.x, ray.direction.y, ray.direction.z };
    const std::array<double, 3> extentM { size.widthM, size.depthM, size.heightM };
    constexpr std::array<Face, 3> lowFaces { Face::left, Face::front, Face::floor };
    constexpr std::array<Face, 3> highFaces { Face::right, Face::back, Face::ceiling };

    std::size_t hitAxis = 3; // none yet
    auto hitHigh = false;
    auto hitDistanceM = 0.0;

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto component = direction[axis];
        const auto high = component > 0.0;
        if (! high && ! (component < 0.0))
            continue; // parallel to both faces of this axis, or NaN

        // An origin up to originToleranceM outside the face gives a tiny
        // negative distance; the ray then hits the face where it starts.
        const auto targetM = high ? extentM[axis] : 0.0;
        const auto distanceM = std::max ((targetM - origin[axis]) / component, 0.0);

        // Strictly smaller: on an edge or a corner the first axis wins,
        // which is the order of Face.
        if (hitAxis == 3 || distanceM < hitDistanceM)
        {
            hitAxis = axis;
            hitHigh = high;
            hitDistanceM = distanceM;
        }
    }

    if (hitAxis == 3)
        return std::nullopt;

    const auto face = hitHigh ? highFaces[hitAxis] : lowFaces[hitAxis];

    // Put the point exactly on the face rectangle, so that rounding does not
    // let a reflected ray drift out of the room.
    std::array<double, 3> pointM {};
    for (std::size_t axis = 0; axis < 3; ++axis)
        pointM[axis] = std::clamp (origin[axis] + hitDistanceM * direction[axis], 0.0, extentM[axis]);
    pointM[hitAxis] = hitHigh ? extentM[hitAxis] : 0.0;

    return RoomHit { { pointM[0], pointM[1], pointM[2] }, hitDistanceM, face, inwardNormal (face) };
}

} // namespace spatial
