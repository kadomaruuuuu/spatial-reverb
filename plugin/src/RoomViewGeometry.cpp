#include "RoomViewGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace spatial::plugin
{

namespace
{
constexpr double degreesToRadians = std::numbers::pi / 180.0;

// Below this, a drag plane is hit too nearly edge-on to follow the pointer
// (the cosine between the ray and the plane's normal).
constexpr double minPlaneCosine = 0.02;

double finiteOr (double value, double fallback) noexcept
{
    return std::isfinite (value) ? value : fallback;
}

double component (const Vec3& point, int axis) noexcept
{
    return axis == 0 ? point.x : (axis == 1 ? point.y : point.z);
}

// The orthographic views: the room axes along the screen's x and y, and the
// view direction (from the viewer into the room).
struct Axes
{
    int u = 0;
    int v = 1;
    Vec3 direction;
};

Axes orthographicAxes (RoomView view) noexcept
{
    switch (view)
    {
        case RoomView::front:
            return { 0, 2, { 0.0, 1.0, 0.0 } };
        case RoomView::side:
            return { 1, 2, { -1.0, 0.0, 0.0 } };
        case RoomView::top:
        case RoomView::perspective:
            break;
    }
    return { 0, 1, { 0.0, 0.0, -1.0 } };
}

double extentOf (const RoomDimensions& room, int axis) noexcept
{
    return axis == 0 ? room.widthM : (axis == 1 ? room.depthM : room.heightM);
}

Vec3 withComponent (Vec3 point, int axis, double value) noexcept
{
    if (axis == 0)
        point.x = value;
    else if (axis == 1)
        point.y = value;
    else
        point.z = value;
    return point;
}

// The faces at 0 and at the extent of each axis.
constexpr std::array<Face, 3> lowFaces { Face::left, Face::front, Face::floor };
constexpr std::array<Face, 3> highFaces { Face::right, Face::back, Face::ceiling };

Vec3 faceCentre (const RoomDimensions& room, Face face) noexcept
{
    const Vec3 centre { 0.5 * room.widthM, 0.5 * room.depthM, 0.5 * room.heightM };
    switch (face)
    {
        case Face::left:
            return { 0.0, centre.y, centre.z };
        case Face::right:
            return { room.widthM, centre.y, centre.z };
        case Face::front:
            return { centre.x, 0.0, centre.z };
        case Face::back:
            return { centre.x, room.depthM, centre.z };
        case Face::floor:
            return { centre.x, centre.y, 0.0 };
        case Face::ceiling:
            return { centre.x, centre.y, room.heightM };
    }
    return centre;
}
} // namespace

ViewCamera ViewCamera::limited() const noexcept
{
    const ViewCamera defaults;
    ViewCamera result;
    result.azimuthDegrees = std::remainder (finiteOr (azimuthDegrees, defaults.azimuthDegrees), 360.0);
    result.elevationDegrees = std::clamp (finiteOr (elevationDegrees, defaults.elevationDegrees), minElevationDegrees, maxElevationDegrees);
    result.zoom = std::clamp (finiteOr (zoom, defaults.zoom), minZoom, maxZoom);
    return result;
}

RoomViewGeometry::RoomViewGeometry (RoomView view, const RoomDimensions& roomIn, const ScreenArea& areaIn, const ViewCamera& cameraIn)
    : kind (view), size (roomIn), area (areaIn), camera (cameraIn.limited())
{
    centreM = { 0.5 * size.widthM, 0.5 * size.depthM, 0.5 * size.heightM };
    screenCentre = area.centre();
    const auto halfArea = 0.5 * std::max (1.0, std::min (area.width, area.height));

    if (kind != RoomView::perspective)
    {
        const auto axes = orthographicAxes (kind);
        const auto fitU = std::max (1.0, area.width) / extentOf (size, axes.u);
        const auto fitV = std::max (1.0, area.height) / extentOf (size, axes.v);
        scale = fill * std::min (fitU, fitV) * camera.zoom;
        return;
    }

    // The camera looks at the centre from 3 times the radius of the room's
    // bounding sphere: every point within 2 radii (the room's diagonal) of
    // the centre is at least 1 radius in front of it.
    const auto radiusM = 0.5 * length (Vec3 { size.widthM, size.depthM, size.heightM });
    const auto distanceM = 3.0 * radiusM;
    const auto azimuth = camera.azimuthDegrees * degreesToRadians;
    const auto elevation = camera.elevationDegrees * degreesToRadians;
    eyeM = centreM
         + distanceM * Vec3 { std::sin (azimuth) * std::cos (elevation), -std::cos (azimuth) * std::cos (elevation), std::sin (elevation) };
    forward = normalized (centreM - eyeM);
    right = normalized (cross (forward, Vec3 { 0.0, 0.0, 1.0 }));
    up = cross (right, forward);
    // The bounding sphere appears with the radius f tan(asin(1/3)).
    const auto tangent = std::tan (std::asin (radiusM / distanceM));
    focalPixels = fill * halfArea / tangent * camera.zoom;
}

ScreenPoint RoomViewGeometry::project (const Vec3& pointM) const noexcept
{
    if (kind != RoomView::perspective)
    {
        const auto axes = orthographicAxes (kind);
        return { screenCentre.x + (component (pointM, axes.u) - component (centreM, axes.u)) * scale,
                 screenCentre.y - (component (pointM, axes.v) - component (centreM, axes.v)) * scale };
    }
    const auto fromEye = pointM - eyeM;
    const auto ahead = std::max (dot (fromEye, forward), 1e-9);
    return { screenCentre.x + focalPixels * dot (fromEye, right) / ahead, screenCentre.y - focalPixels * dot (fromEye, up) / ahead };
}

double RoomViewGeometry::depth (const Vec3& pointM) const noexcept
{
    if (kind != RoomView::perspective)
        return dot (pointM - centreM, orthographicAxes (kind).direction);
    return dot (pointM - eyeM, forward);
}

ViewRay RoomViewGeometry::unproject (const ScreenPoint& point) const noexcept
{
    if (kind != RoomView::perspective)
    {
        const auto axes = orthographicAxes (kind);
        auto onPlane = centreM;
        onPlane = withComponent (onPlane, axes.u, component (centreM, axes.u) + (point.x - screenCentre.x) / scale);
        onPlane = withComponent (onPlane, axes.v, component (centreM, axes.v) - (point.y - screenCentre.y) / scale);
        // From in front of the room.
        const auto backM = length (Vec3 { size.widthM, size.depthM, size.heightM });
        return { onPlane - backM * axes.direction, axes.direction };
    }
    const auto direction = forward + ((point.x - screenCentre.x) / focalPixels) * right - ((point.y - screenCentre.y) / focalPixels) * up;
    return { eyeM, normalized (direction) };
}

double RoomViewGeometry::pixelsPerMetre() const noexcept
{
    if (kind != RoomView::perspective)
        return scale;
    return focalPixels / length (centreM - eyeM);
}

bool RoomViewGeometry::isBehind (Face face) const noexcept
{
    const auto normal = inwardNormal (face);
    if (kind != RoomView::perspective)
        return dot (normal, orthographicAxes (kind).direction) < -0.5;
    return dot (eyeM - faceCentre (size, face), normal) > 0.0;
}

bool RoomViewGeometry::isEdgeOn (Face face) const noexcept
{
    if (kind == RoomView::perspective)
        return false;
    return std::abs (dot (inwardNormal (face), orthographicAxes (kind).direction)) < 0.5;
}

std::array<Face, faceCount> RoomViewGeometry::facesFarToNear() const noexcept
{
    auto order = allFaces;
    const auto rank = [this] (Face face) { return isBehind (face) ? 0 : (isEdgeOn (face) ? 1 : 2); };
    std::stable_sort (order.begin(), order.end(), [&] (Face a, Face b) {
        if (rank (a) != rank (b))
            return rank (a) < rank (b);
        return depth (faceCentre (size, a)) > depth (faceCentre (size, b));
    });
    return order;
}

std::array<Vec3, 4> RoomViewGeometry::faceCorners (Face face) const noexcept
{
    const auto w = size.widthM;
    const auto d = size.depthM;
    const auto h = size.heightM;
    switch (face)
    {
        case Face::left:
            return { { { 0.0, 0.0, 0.0 }, { 0.0, d, 0.0 }, { 0.0, d, h }, { 0.0, 0.0, h } } };
        case Face::right:
            return { { { w, 0.0, 0.0 }, { w, d, 0.0 }, { w, d, h }, { w, 0.0, h } } };
        case Face::front:
            return { { { 0.0, 0.0, 0.0 }, { w, 0.0, 0.0 }, { w, 0.0, h }, { 0.0, 0.0, h } } };
        case Face::back:
            return { { { 0.0, d, 0.0 }, { w, d, 0.0 }, { w, d, h }, { 0.0, d, h } } };
        case Face::floor:
            return { { { 0.0, 0.0, 0.0 }, { w, 0.0, 0.0 }, { w, d, 0.0 }, { 0.0, d, 0.0 } } };
        case Face::ceiling:
            return { { { 0.0, 0.0, h }, { w, 0.0, h }, { w, d, h }, { 0.0, d, h } } };
    }
    return {};
}

std::optional<Face> RoomViewGeometry::pickFace (const ScreenPoint& point) const noexcept
{
    if (kind == RoomView::perspective)
    {
        // Where the ray leaves the room's box (the slab method).
        const auto ray = unproject (point);
        auto enter = -std::numeric_limits<double>::infinity();
        auto leave = std::numeric_limits<double>::infinity();
        std::optional<Face> leaving;
        for (auto axis = 0; axis < 3; ++axis)
        {
            const auto origin = component (ray.originM, axis);
            const auto step = component (ray.direction, axis);
            const auto extent = extentOf (size, axis);
            if (std::abs (step) < 1e-12)
            {
                if (origin < 0.0 || origin > extent)
                    return std::nullopt;
                continue;
            }
            const auto atLow = (0.0 - origin) / step;
            const auto atHigh = (extent - origin) / step;
            enter = std::max (enter, std::min (atLow, atHigh));
            const auto far = std::max (atLow, atHigh);
            if (far < leave)
            {
                leave = far;
                leaving = step > 0.0 ? highFaces[static_cast<std::size_t> (axis)] : lowFaces[static_cast<std::size_t> (axis)];
            }
        }
        if (enter > leave || leave < 0.0)
            return std::nullopt;
        return leaving;
    }

    const auto axes = orthographicAxes (kind);
    const auto u = component (centreM, axes.u) + (point.x - screenCentre.x) / scale;
    const auto v = component (centreM, axes.v) - (point.y - screenCentre.y) / scale;
    const auto extentU = extentOf (size, axes.u);
    const auto extentV = extentOf (size, axes.v);
    // Pixels from each edge of the frame, negative outside.
    const std::array<double, 4> inside { u * scale, (extentU - u) * scale, v * scale, (extentV - v) * scale };
    if (*std::min_element (inside.begin(), inside.end()) < -edgePickPixels)
        return std::nullopt;
    const std::array<Face, 4> edgeFaces { lowFaces[static_cast<std::size_t> (axes.u)], highFaces[static_cast<std::size_t> (axes.u)],
                                          lowFaces[static_cast<std::size_t> (axes.v)], highFaces[static_cast<std::size_t> (axes.v)] };
    std::optional<Face> nearest;
    auto nearestPixels = edgePickPixels;
    for (std::size_t edge = 0; edge < inside.size(); ++edge)
    {
        if (std::abs (inside[edge]) <= nearestPixels)
        {
            nearestPixels = std::abs (inside[edge]);
            nearest = edgeFaces[edge];
        }
    }
    if (nearest)
        return nearest;
    for (const auto face : allFaces)
        if (isBehind (face))
            return face;
    return std::nullopt;
}

std::optional<Vec3> RoomViewGeometry::dragPoint (const ScreenPoint& point, const Vec3& anchorM, bool height) const noexcept
{
    if (kind != RoomView::perspective)
    {
        const auto axes = orthographicAxes (kind);
        auto result = anchorM;
        result = withComponent (result, axes.u, component (centreM, axes.u) + (point.x - screenCentre.x) / scale);
        result = withComponent (result, axes.v, component (centreM, axes.v) - (point.y - screenCentre.y) / scale);
        return result;
    }

    const auto ray = unproject (point);
    // The horizontal plane through the anchor, or the vertical plane through
    // it whose normal is the camera's horizontal direction.
    const auto normal = height ? normalized (Vec3 { forward.x, forward.y, 0.0 }) : Vec3 { 0.0, 0.0, 1.0 };
    const auto cosine = dot (ray.direction, normal);
    if (std::abs (cosine) < minPlaneCosine)
        return std::nullopt;
    const auto along = dot (anchorM - ray.originM, normal) / cosine;
    if (! (along > 0.0) || ! std::isfinite (along))
        return std::nullopt;
    const auto hit = ray.originM + along * ray.direction;
    if (height)
        return Vec3 { anchorM.x, anchorM.y, hit.z };
    return Vec3 { hit.x, hit.y, anchorM.z };
}

std::array<ScreenPoint, 3> RoomViewGeometry::axisDirections() const noexcept
{
    std::array<ScreenPoint, 3> result {};
    const auto from = project (centreM);
    const auto stepM = 1e-3 * std::max ({ size.widthM, size.depthM, size.heightM });
    for (auto axis = 0; axis < 3; ++axis)
    {
        const auto to = project (withComponent (centreM, axis, component (centreM, axis) + stepM));
        const auto dx = to.x - from.x;
        const auto dy = to.y - from.y;
        const auto pixels = std::sqrt (dx * dx + dy * dy);
        // An axis along the view direction does not move on the screen.
        if (pixels > 1e-9)
            result[static_cast<std::size_t> (axis)] = { dx / pixels, dy / pixels };
    }
    return result;
}

double RoomViewGeometry::gridSpacingM() const noexcept
{
    const auto pixels = pixelsPerMetre();
    for (const auto spacingM : { 1.0, 5.0 })
        if (spacingM * pixels >= minGridPixels)
            return spacingM;
    return 10.0;
}

Face RoomViewGeometry::gridFace() const noexcept
{
    switch (kind)
    {
        case RoomView::front:
            return Face::back;
        case RoomView::side:
            return Face::left;
        case RoomView::top:
        case RoomView::perspective:
            break;
    }
    return Face::floor;
}

} // namespace spatial::plugin
