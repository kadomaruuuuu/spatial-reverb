#pragma once

// Where the room view draws the room and what a point of the view picks
// (docs/gui-design.md 3): the projections of the four views, the way back
// from the screen to the room, the faces in drawing order, the face a click
// picks and the grid spacing. Kept apart from the component and without JUCE
// types, so that it can be tested by coordinates.
//
// Screen coordinates are pixels, x to the right and y downwards, as in the
// component.

#include <spatial/RoomModel.h>
#include <spatial/Vec3.h>

#include <array>
#include <optional>

namespace spatial::plugin
{

enum class RoomView : int
{
    // A perspective view from outside the room, turned by dragging.
    perspective,
    // From above: x to the right, y upwards on the screen, the floor behind.
    top,
    // From the front (y < 0): x to the right, z upwards, the back wall behind.
    front,
    // From the right (x > W): y to the right, z upwards, the left wall behind.
    side
};

struct ScreenPoint
{
    double x = 0.0;
    double y = 0.0;
};

struct ScreenArea
{
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;

    [[nodiscard]] ScreenPoint centre() const noexcept { return { x + 0.5 * width, y + 0.5 * height }; }
};

// The view's camera. The angles are used by the perspective view, the zoom
// by every view.
struct ViewCamera
{
    static constexpr double minElevationDegrees = -85.0;
    static constexpr double maxElevationDegrees = 85.0;
    static constexpr double minZoom = 0.5;
    static constexpr double maxZoom = 4.0;

    // The camera turns about the room's vertical axis: at 0 it looks from the
    // front (y < 0) towards +y; positive angles move it towards +x.
    double azimuthDegrees = -30.0;
    // Above the room's centre (negative: below).
    double elevationDegrees = 25.0;
    // 1: the room fits the area (with a margin).
    double zoom = 1.0;

    // The camera with the elevation and zoom kept within their limits and
    // the azimuth within -180 to 180 degrees.
    [[nodiscard]] ViewCamera limited() const noexcept;
};

// What the room view shows, kept by the processor and saved in the
// plug-in's state (the owner's decision in Step 9; not in the presets): the
// view, the layers (direct sound, early reflections, sample rays, and the
// field of the low band from LF-Step 7c) and the camera.
inline constexpr std::size_t roomViewLayerCount = 4;
struct RoomViewState
{
    RoomView view = RoomView::perspective;
    std::array<bool, roomViewLayerCount> layers { true, true, false, false };
    ViewCamera camera;
};

// A ray from the viewer through a point of the screen, in the room's
// coordinates. The direction has length 1.
struct ViewRay
{
    Vec3 originM;
    Vec3 direction;
};

class RoomViewGeometry
{
public:
    // The share of the area that the room (its bounding sphere in the
    // perspective view) fills at zoom 1.
    static constexpr double fill = 0.86;
    // A click this close to an edge of the room's frame (in a 2D view)
    // picks that wall.
    static constexpr double edgePickPixels = 8.0;

    RoomViewGeometry (RoomView view, const RoomDimensions& room, const ScreenArea& area, const ViewCamera& camera = {});

    [[nodiscard]] RoomView view() const noexcept { return kind; }
    [[nodiscard]] const RoomDimensions& room() const noexcept { return size; }

    // Where a point of the room appears. Every point of the room (and of a
    // margin around it the size of the room) is in front of the camera.
    [[nodiscard]] ScreenPoint project (const Vec3& pointM) const noexcept;
    // How far from the viewer along the view direction (larger: farther).
    [[nodiscard]] double depth (const Vec3& pointM) const noexcept;
    // The ray through a point of the screen: project() of any point on it
    // gives that screen point back.
    [[nodiscard]] ViewRay unproject (const ScreenPoint& point) const noexcept;

    // Pixels per metre at the room's centre (the perspective view: at the
    // depth of the centre).
    [[nodiscard]] double pixelsPerMetre() const noexcept;

    // True when the face is behind the room as seen from the viewer: the
    // viewer is on the room's side of its plane. In a 2D view the faces
    // parallel to the view direction are neither behind nor in front
    // (isEdgeOn).
    [[nodiscard]] bool isBehind (Face face) const noexcept;
    [[nodiscard]] bool isEdgeOn (Face face) const noexcept;
    // The faces in the order they are drawn: the ones behind first, the
    // farthest first (by the depth of their centre); then the others.
    [[nodiscard]] std::array<Face, faceCount> facesFarToNear() const noexcept;
    // The four corners of a face in order around it.
    [[nodiscard]] std::array<Vec3, 4> faceCorners (Face face) const noexcept;

    // The face a click at the point picks (docs/gui-design.md 3): in the
    // perspective view the face where the ray leaves the room (the faces in
    // front are transparent); in a 2D view the wall whose edge of the frame
    // is within edgePickPixels (the nearest), else the face behind. Empty
    // outside the room.
    [[nodiscard]] std::optional<Face> pickFace (const ScreenPoint& point) const noexcept;

    // Where a drag at the point moves an object that is at anchorM
    // (docs/gui-design.md 3). A 2D view moves the two axes of the screen and
    // keeps the third. The perspective view moves on the horizontal plane
    // through the anchor, or with `height` only up and down (on the vertical
    // plane through the anchor that faces the camera). Empty when that plane
    // is not hit in front of the camera, or is hit almost edge-on.
    [[nodiscard]] std::optional<Vec3> dragPoint (const ScreenPoint& point, const Vec3& anchorM, bool height) const noexcept;

    // The screen direction (length 1, or 0 for an axis along the view
    // direction) of the room's x, y and z axes at the room's centre.
    [[nodiscard]] std::array<ScreenPoint, 3> axisDirections() const noexcept;

    // The spacing of the grid: 1 m, or 5 m or 10 m when lines 1 m apart
    // would be closer than minGridPixels.
    static constexpr double minGridPixels = 10.0;
    [[nodiscard]] double gridSpacingM() const noexcept;
    // The face the grid is drawn on: the floor in the perspective and top
    // views, the face behind in the front and side views.
    [[nodiscard]] Face gridFace() const noexcept;

private:
    RoomView kind;
    RoomDimensions size;
    ScreenArea area;
    ViewCamera camera;
    Vec3 centreM;
    // The orthographic views: pixels per metre and the screen point of the
    // room's centre.
    double scale = 1.0;
    ScreenPoint screenCentre;
    // The perspective view: the camera's position and axes, and the focal
    // length in pixels.
    Vec3 eyeM;
    Vec3 forward;
    Vec3 right;
    Vec3 up;
    double focalPixels = 1.0;
};

} // namespace spatial::plugin
