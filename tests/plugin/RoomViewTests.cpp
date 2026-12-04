// Tests of the room view (Step 8, docs/gui-design.md 3): the projections of
// the four views and the way back from the screen, the faces in drawing
// order, the face a click picks, the drag planes; then the component: the
// lines it draws are the projections of the simulation's paths, a drag moves
// the source or the listener within the constraints and shows in the space
// panel at once, a click on a face chooses its material, the buttons switch
// the view and the layers, a drag on empty space turns the perspective view
// and the wheel zooms. Mouse events are made and sent to the component
// directly; nothing needs a window.

#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "RoomViewGeometry.h"
#include "RoomViewport.h"

#include <spatial/AcousticMaterial.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

using Catch::Approx;
using spatial::Face;
using spatial::Vec3;
using spatial::plugin::PathsState;
using spatial::plugin::RoomView;
using spatial::plugin::RoomViewGeometry;
using spatial::plugin::RoomViewport;
using spatial::plugin::ScreenArea;
using spatial::plugin::ScreenPoint;
using spatial::plugin::SpatialReverbEditor;
using spatial::plugin::SpatialReverbProcessor;
using spatial::plugin::ViewCamera;
using Layer = RoomViewport::Layer;
using namespace std::chrono_literals;

namespace
{

const spatial::RoomDimensions room03 { 7.0, 6.0, 3.2 };
const ScreenArea area { 20.0, 40.0, 600.0, 400.0 };

std::vector<Vec3> roomCorners (const spatial::RoomDimensions& room)
{
    std::vector<Vec3> corners;
    for (const auto x : { 0.0, room.widthM })
        for (const auto y : { 0.0, room.depthM })
            for (const auto z : { 0.0, room.heightM })
                corners.push_back ({ x, y, z });
    return corners;
}

// Exactly the same value (the warnings forbid == on floating point).
bool same (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

bool samePoint (const Vec3& a, const Vec3& b)
{
    return same (a.x, b.x) && same (a.y, b.y) && same (a.z, b.z);
}

double pixelsBetween (const ScreenPoint& a, const ScreenPoint& b)
{
    return std::hypot (a.x - b.x, a.y - b.y);
}

double metresBetween (const Vec3& a, const Vec3& b)
{
    return spatial::length (a - b);
}

Vec3 faceCentre (const RoomViewGeometry& view, Face face)
{
    const auto corners = view.faceCorners (face);
    return 0.25 * (corners[0] + corners[1] + corners[2] + corners[3]);
}

} // namespace

TEST_CASE ("Room view geometry: every view puts the room inside the area, centred", "[plugin][roomview]")
{
    const auto view = GENERATE (RoomView::perspective, RoomView::top, RoomView::front, RoomView::side);
    const auto room = GENERATE (spatial::RoomDimensions { 7.0, 6.0, 3.2 }, spatial::RoomDimensions { 100.0, 1.0, 50.0 },
                                spatial::RoomDimensions { 1.0, 100.0, 1.0 });
    CAPTURE (static_cast<int> (view), room.widthM, room.depthM, room.heightM);
    for (const auto azimuth : { -170.0, -30.0, 0.0, 45.0, 120.0 })
        for (const auto elevation : { -85.0, 0.0, 25.0, 85.0 })
        {
            const RoomViewGeometry geometry (view, room, area, ViewCamera { azimuth, elevation, 1.0 });
            const auto centre = geometry.project ({ 0.5 * room.widthM, 0.5 * room.depthM, 0.5 * room.heightM });
            CHECK (centre.x == Approx (area.centre().x).margin (1e-9));
            CHECK (centre.y == Approx (area.centre().y).margin (1e-9));
            for (const auto& corner : roomCorners (room))
            {
                const auto point = geometry.project (corner);
                CHECK (point.x >= area.x);
                CHECK (point.x <= area.x + area.width);
                CHECK (point.y >= area.y);
                CHECK (point.y <= area.y + area.height);
                // In front of the viewer.
                if (view == RoomView::perspective)
                    CHECK (geometry.depth (corner) > 0.0);
            }
        }
}

TEST_CASE ("Room view geometry: the 2D views show two axes of the room, the perspective view all three", "[plugin][roomview]")
{
    struct Expected
    {
        RoomView view;
        int right;
        int upwards;
    };
    // The room axis along the screen's x, and the one upwards (y on the
    // screen goes down).
    for (const auto& expected : { Expected { RoomView::top, 0, 1 }, Expected { RoomView::front, 0, 2 }, Expected { RoomView::side, 1, 2 } })
    {
        CAPTURE (static_cast<int> (expected.view));
        const RoomViewGeometry geometry (expected.view, room03, area);
        const auto axes = geometry.axisDirections();
        for (auto axis = 0; axis < 3; ++axis)
        {
            CAPTURE (axis);
            const auto& direction = axes[static_cast<std::size_t> (axis)];
            if (axis == expected.right)
            {
                CHECK (direction.x == Approx (1.0));
                CHECK (direction.y == Approx (0.0).margin (1e-12));
            }
            else if (axis == expected.upwards)
            {
                CHECK (direction.x == Approx (0.0).margin (1e-12));
                CHECK (direction.y == Approx (-1.0));
            }
            else
            {
                CHECK (same (direction.x, 0.0));
                CHECK (same (direction.y, 0.0));
            }
        }
        // The same scale on both axes: the frame keeps the room's shape, and
        // the limiting side fills the share `fill` of the area.
        const auto scale = geometry.pixelsPerMetre();
        const auto origin = geometry.project ({ 0.0, 0.0, 0.0 });
        const auto far = geometry.project ({ room03.widthM, room03.depthM, room03.heightM });
        const auto extentOf = [] (int axis) { return axis == 0 ? room03.widthM : (axis == 1 ? room03.depthM : room03.heightM); };
        CHECK (std::abs (far.x - origin.x) == Approx (scale * extentOf (expected.right)));
        CHECK (std::abs (far.y - origin.y) == Approx (scale * extentOf (expected.upwards)));
        CHECK (std::max (std::abs (far.x - origin.x) / area.width, std::abs (far.y - origin.y) / area.height) == Approx (RoomViewGeometry::fill));
    }

    const RoomViewGeometry perspective (RoomView::perspective, room03, area);
    for (const auto& direction : perspective.axisDirections())
        CHECK (std::hypot (direction.x, direction.y) == Approx (1.0));
}

TEST_CASE ("Room view geometry: a screen point's ray projects back onto that point", "[plugin][roomview]")
{
    const auto view = GENERATE (RoomView::perspective, RoomView::top, RoomView::front, RoomView::side);
    CAPTURE (static_cast<int> (view));
    const RoomViewGeometry geometry (view, room03, area, ViewCamera { 63.0, -20.0, 1.7 });
    for (const auto& point : { ScreenPoint { 320.0, 240.0 }, ScreenPoint { 25.0, 45.0 }, ScreenPoint { 610.0, 430.0 }, ScreenPoint { 100.0, 400.0 } })
    {
        const auto ray = geometry.unproject (point);
        CHECK (spatial::length (ray.direction) == Approx (1.0));
        for (const auto along : { 1.0, 5.0, 12.0 })
        {
            const auto back = geometry.project (ray.originM + along * ray.direction);
            CHECK (pixelsBetween (back, point) < 1e-6);
        }
    }
}

TEST_CASE ("Room view geometry: the faces behind the room are drawn first", "[plugin][roomview]")
{
    SECTION ("the perspective view from the front left, above")
    {
        const RoomViewGeometry geometry (RoomView::perspective, room03, area, ViewCamera { -30.0, 25.0, 1.0 });
        for (const auto face : { Face::floor, Face::back, Face::right })
            CHECK (geometry.isBehind (face));
        for (const auto face : { Face::ceiling, Face::front, Face::left })
            CHECK_FALSE (geometry.isBehind (face));
        const auto order = geometry.facesFarToNear();
        for (std::size_t i = 0; i < 3; ++i)
            CHECK (geometry.isBehind (order[i]));
        for (std::size_t i = 3; i < order.size(); ++i)
            CHECK_FALSE (geometry.isBehind (order[i]));
    }
    SECTION ("from below and behind")
    {
        const RoomViewGeometry geometry (RoomView::perspective, room03, area, ViewCamera { 150.0, -40.0, 1.0 });
        for (const auto face : { Face::ceiling, Face::front, Face::left })
            CHECK (geometry.isBehind (face));
    }
    SECTION ("the 2D views")
    {
        struct Expected
        {
            RoomView view;
            Face behind;
            Face inFront;
        };
        for (const auto& expected : { Expected { RoomView::top, Face::floor, Face::ceiling }, Expected { RoomView::front, Face::back, Face::front },
                                      Expected { RoomView::side, Face::left, Face::right } })
        {
            const RoomViewGeometry geometry (expected.view, room03, area);
            const auto order = geometry.facesFarToNear();
            CHECK (order.front() == expected.behind);
            CHECK (order.back() == expected.inFront);
            CHECK (geometry.gridFace() == expected.behind);
            for (const auto face : spatial::allFaces)
                CHECK (geometry.isEdgeOn (face) == (face != expected.behind && face != expected.inFront));
        }
    }
}

TEST_CASE ("Room view geometry: a click picks the face behind, or the wall at the frame's edge", "[plugin][roomview]")
{
    SECTION ("the perspective view sees through the faces in front")
    {
        for (const auto& camera : { ViewCamera { -30.0, 25.0, 1.0 }, ViewCamera { 100.0, -50.0, 1.5 }, ViewCamera { 0.0, 80.0, 1.0 } })
        {
            const RoomViewGeometry geometry (RoomView::perspective, room03, area, camera);
            for (const auto face : spatial::allFaces)
            {
                CAPTURE (camera.azimuthDegrees, spatial::faceIndex (face));
                const auto picked = geometry.pickFace (geometry.project (faceCentre (geometry, face)));
                REQUIRE (picked.has_value());
                if (geometry.isBehind (face))
                    CHECK (*picked == face);
                else
                    CHECK (geometry.isBehind (*picked));
            }
            // Outside the room.
            CHECK_FALSE (geometry.pickFace ({ area.x + 1.0, area.y + 1.0 }).has_value());
        }
    }
    SECTION ("the top view")
    {
        const RoomViewGeometry geometry (RoomView::top, room03, area);
        const auto at = [&] (double x, double y) { return geometry.project ({ x, y, 0.0 }); };
        const auto pixel = 1.0 / geometry.pixelsPerMetre();
        CHECK (geometry.pickFace (at (3.5, 3.0)) == Face::floor);
        CHECK (geometry.pickFace (at (3.0 * pixel, 3.0)) == Face::left);
        CHECK (geometry.pickFace (at (-5.0 * pixel, 3.0)) == Face::left);
        CHECK (geometry.pickFace (at (7.0 - 3.0 * pixel, 3.0)) == Face::right);
        CHECK (geometry.pickFace (at (3.5, 3.0 * pixel)) == Face::front);
        CHECK (geometry.pickFace (at (3.5, 6.0 - 3.0 * pixel)) == Face::back);
        // Nearer to the front edge than to the left one.
        CHECK (geometry.pickFace (at (6.0 * pixel, 2.0 * pixel)) == Face::front);
        CHECK (geometry.pickFace (at (3.5, 12.0 * pixel)) == Face::floor);
        CHECK_FALSE (geometry.pickFace (at (-20.0 * pixel, 3.0)).has_value());
    }
    SECTION ("the front and side views")
    {
        const RoomViewGeometry front (RoomView::front, room03, area);
        const auto frontPixel = 1.0 / front.pixelsPerMetre();
        CHECK (front.pickFace (front.project ({ 3.5, 0.0, 1.6 })) == Face::back);
        CHECK (front.pickFace (front.project ({ 3.5, 0.0, 3.0 * frontPixel })) == Face::floor);
        CHECK (front.pickFace (front.project ({ 3.5, 0.0, 3.2 - 3.0 * frontPixel })) == Face::ceiling);
        const RoomViewGeometry side (RoomView::side, room03, area);
        const auto sidePixel = 1.0 / side.pixelsPerMetre();
        CHECK (side.pickFace (side.project ({ 0.0, 3.0, 1.6 })) == Face::left);
        CHECK (side.pickFace (side.project ({ 0.0, 3.0 * sidePixel, 1.6 })) == Face::front);
        CHECK (side.pickFace (side.project ({ 0.0, 6.0 - 3.0 * sidePixel, 1.6 })) == Face::back);
    }
}

TEST_CASE ("Room view geometry: a drag moves on the plane of the view, or up and down", "[plugin][roomview]")
{
    const Vec3 anchor { 2.0, 2.0, 1.5 };
    const Vec3 target { 4.5, 3.25, 2.25 };
    SECTION ("the 2D views keep the axis along the view")
    {
        const RoomViewGeometry top (RoomView::top, room03, area);
        CHECK (metresBetween (*top.dragPoint (top.project (target), anchor, false), { 4.5, 3.25, 1.5 }) < 1e-9);
        const RoomViewGeometry front (RoomView::front, room03, area);
        CHECK (metresBetween (*front.dragPoint (front.project (target), anchor, false), { 4.5, 2.0, 2.25 }) < 1e-9);
        const RoomViewGeometry side (RoomView::side, room03, area);
        CHECK (metresBetween (*side.dragPoint (side.project (target), anchor, false), { 2.0, 3.25, 2.25 }) < 1e-9);
    }
    SECTION ("the perspective view")
    {
        const RoomViewGeometry geometry (RoomView::perspective, room03, area, ViewCamera { -30.0, 25.0, 1.3 });
        // On the horizontal plane through the anchor.
        const Vec3 level { target.x, target.y, anchor.z };
        CHECK (metresBetween (*geometry.dragPoint (geometry.project (level), anchor, false), level) < 1e-9);
        // Up and down only.
        const Vec3 above { anchor.x, anchor.y, target.z };
        CHECK (metresBetween (*geometry.dragPoint (geometry.project (above), anchor, true), above) < 1e-9);
        CHECK (metresBetween (*geometry.dragPoint (geometry.project (target), anchor, true), { anchor.x, anchor.y, 0.0 }) > 0.0);
        const auto vertical = geometry.dragPoint (geometry.project (target), anchor, true);
        REQUIRE (vertical.has_value());
        CHECK (same (vertical->x, anchor.x));
        CHECK (same (vertical->y, anchor.y));
    }
    SECTION ("a plane seen edge-on is not followed")
    {
        // The camera at the height of the room's centre, looking level: the
        // horizontal plane at that height is a line on the screen.
        const RoomViewGeometry geometry (RoomView::perspective, room03, area, ViewCamera { 0.0, 0.0, 1.0 });
        const Vec3 centre { 3.5, 3.0, 1.6 };
        CHECK_FALSE (geometry.dragPoint (area.centre(), centre, false).has_value());
        // Above the horizon the plane is behind the camera.
        CHECK_FALSE (geometry.dragPoint ({ area.centre().x, area.y + 10.0 }, centre, false).has_value());
    }
}

TEST_CASE ("Room view geometry: the grid is 1 m apart unless that is too dense; the camera stays within its limits", "[plugin][roomview]")
{
    CHECK (same (RoomViewGeometry (RoomView::top, room03, area).gridSpacingM(), 1.0));
    // 0.86 x 4 = 3.4 px per metre: 5 m is 17 px apart.
    CHECK (same (RoomViewGeometry (RoomView::top, { 100.0, 100.0, 50.0 }, area).gridSpacingM(), 5.0));
    // In a small area 1.3 px per metre: 10 m.
    CHECK (same (RoomViewGeometry (RoomView::top, { 100.0, 100.0, 50.0 }, ScreenArea { 0.0, 0.0, 200.0, 150.0 }).gridSpacingM(), 10.0));
    CHECK (same (RoomViewGeometry (RoomView::top, { 40.0, 40.0, 10.0 }, area).gridSpacingM(), 5.0));
    CHECK (same (RoomViewGeometry (RoomView::top, { 40.0, 40.0, 10.0 }, area, ViewCamera { 0.0, 0.0, 4.0 }).gridSpacingM(), 1.0));

    const auto limited = ViewCamera { 540.0, 120.0, 99.0 }.limited();
    // 540 degrees is half a turn: 180 or -180.
    CHECK (std::abs (limited.azimuthDegrees) == Approx (180.0));
    CHECK (same (limited.elevationDegrees, ViewCamera::maxElevationDegrees));
    CHECK (same (limited.zoom, ViewCamera::maxZoom));
    const auto fallback = ViewCamera { std::nan (""), std::nan (""), 0.01 }.limited();
    CHECK (same (fallback.azimuthDegrees, ViewCamera {}.azimuthDegrees));
    CHECK (same (fallback.elevationDegrees, ViewCamera {}.elevationDegrees));
    CHECK (same (fallback.zoom, ViewCamera::minZoom));
}

// ---- The component ----

namespace
{

juce::MouseEvent mouseEvent (juce::Component& component, juce::Point<float> position, juce::Point<float> down,
                             juce::ModifierKeys modifiers = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier))
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), position, modifiers, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &component,
                             &component, now, down, now, 1, position != down);
}

juce::Point<float> toPoint (const ScreenPoint& point)
{
    return { static_cast<float> (point.x), static_cast<float> (point.y) };
}

// A press at `from`, moves to each point, a release at the last.
void dragAlong (RoomViewport& view, juce::Point<float> from, const std::vector<juce::Point<float>>& path,
                juce::ModifierKeys modifiers = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier))
{
    view.mouseDown (mouseEvent (view, from, from, modifiers));
    for (const auto& point : path)
        view.mouseDrag (mouseEvent (view, point, from, modifiers));
    view.mouseUp (mouseEvent (view, path.empty() ? from : path.back(), from, modifiers.withoutMouseButtons()));
}

void click (RoomViewport& view, juce::Point<float> at)
{
    dragAlong (view, at, {});
}

bool runMessageLoopUntil (const std::function<bool()>& condition, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (! condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
    }
    return true;
}

bool hasColourNear (const juce::Image& image, float x, float y, juce::Colour colour, int tolerance = 40)
{
    for (auto dy = -1; dy <= 1; ++dy)
        for (auto dx = -1; dx <= 1; ++dx)
        {
            const auto pixel = image.getPixelAt (juce::roundToInt (x) + dx, juce::roundToInt (y) + dy);
            if (std::abs (pixel.getRed() - colour.getRed()) < tolerance && std::abs (pixel.getGreen() - colour.getGreen()) < tolerance
                && std::abs (pixel.getBlue() - colour.getBlue()) < tolerance)
                return true;
        }
    return false;
}

// A room view of a processor, sized, with the paths of the processor's
// first ray tracing (no audio settings needed).
struct ViewFixture
{
    ViewFixture() : view (processor)
    {
        view.setLookAndFeel (&lookAndFeel);
        view.setSize (640, 480);
        REQUIRE (runMessageLoopUntil ([&] { return processor.simulation().latestPaths() != nullptr; }, 120s));
        view.update();
        REQUIRE (view.shownPaths() != nullptr);
    }
    ~ViewFixture() { view.setLookAndFeel (nullptr); }

    [[nodiscard]] juce::Point<float> screenOf (const Vec3& pointM) const { return toPoint (view.geometry().project (pointM)); }

    spatial::plugin::EditorLookAndFeel lookAndFeel;
    SpatialReverbProcessor processor;
    RoomViewport view;
};

} // namespace

TEST_CASE ("Room view: the lines drawn are the simulation's paths, projected", "[plugin][roomview][editor]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    view.setView (GENERATE (RoomView::perspective, RoomView::top, RoomView::front, RoomView::side));
    const auto paths = view.shownPaths();
    const auto geometry = view.geometry();
    CHECK_FALSE (view.pathsAreOld());

    const auto requireProjected = [&] (const RoomViewport::DrawnLine& line, const std::vector<Vec3>& pointsM) {
        REQUIRE (line.points.size() == pointsM.size());
        for (std::size_t i = 0; i < pointsM.size(); ++i)
        {
            const auto expected = geometry.project (pointsM[i]);
            CHECK (same (line.points[i].x, expected.x));
            CHECK (same (line.points[i].y, expected.y));
        }
    };

    const auto direct = view.layerLines (Layer::direct);
    REQUIRE (direct.size() == 1);
    REQUIRE (paths->direct.has_value());
    requireProjected (direct.front(), paths->direct->pointsM);

    // The weakest first: the strongest is drawn on top.
    const auto early = view.layerLines (Layer::early);
    REQUIRE (early.size() == paths->reflections.size());
    CHECK (early.size() == spatial::plugin::drawnReflectionCount);
    for (std::size_t i = 0; i < early.size(); ++i)
    {
        const auto& reflection = paths->reflections[paths->reflections.size() - 1 - i];
        requireProjected (early[i], reflection.pointsM);
        CHECK (early[i].colour.withAlpha (1.0f) == RoomViewport::orderColour (reflection.order));
    }

    const auto rays = view.layerLines (Layer::rays);
    REQUIRE (rays.size() == spatial::plugin::drawnRayCount);
    for (std::size_t i = 0; i < rays.size(); ++i)
        requireProjected (rays[i], paths->rays[i].pointsM);

    // On the image: the direct line half way between the icons, the icons
    // themselves.
    const auto& scene = fixture.processor.spaceSettings().scene;
    const auto source = fixture.screenOf (scene.source.positionM);
    const auto listener = fixture.screenOf (scene.listener.positionM);
    const auto middle = (source + listener) * 0.5f;
    auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
    CHECK (hasColourNear (image, middle.x, middle.y, RoomViewport::directColour));
    CHECK (hasColourNear (image, source.x, source.y, RoomViewport::sourceColour, 20));
    CHECK (hasColourNear (image, listener.x, listener.y, RoomViewport::listenerColour, 20));

    // Without the direct sound's layer, no such line there.
    view.layerButton (Layer::direct).onClick();
    CHECK_FALSE (view.isLayerVisible (Layer::direct));
    image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
    CHECK_FALSE (hasColourNear (image, middle.x, middle.y, RoomViewport::directColour, 25));
}

TEST_CASE ("Room view: paths of another position are drawn faintly until the new ones arrive", "[plugin][roomview][editor]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    auto settings = fixture.processor.spaceSettings();
    settings.scene = spatial::applyDragConstraints (settings.scene, spatial::MovedObject::source, settings.scene.source.positionM + Vec3 { 0.5, 0.0, 0.0 });
    // An edit waits 250 ms for its request: the old paths are faint.
    fixture.processor.editSpaceSettings (settings);
    view.update();
    CHECK (view.pathsAreOld());
    CHECK (view.pathsState() == PathsState::otherScene);
    CHECK (view.oldPathsNote() == juce::String::fromUTF8 ("薄い線は変更前の空間の経路（計算中）"));
    CHECK (view.layerLines (Layer::direct).front().colour.getFloatAlpha() < 0.5f);

    REQUIRE (runMessageLoopUntil ([&] {
        view.update();
        return ! view.pathsAreOld();
    }, 120s));
    CHECK (view.layerLines (Layer::direct).front().colour.getFloatAlpha() > 0.99f);
    CHECK (view.oldPathsNote().isEmpty());
    CHECK (samePoint (view.shownPaths()->direct->pointsM.front(), fixture.processor.spaceSettings().scene.source.positionM));
}

TEST_CASE ("Room view: a drag's Draft paths are drawn faintly once the pointer is up, until the chosen quality's arrive", "[plugin][roomview][editor][drag]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    auto& processor = fixture.processor;
    // The chosen conditions: Normal and a 3 s IR (a drag computes Draft,
    // 2 s).
    auto chosen = processor.spaceSettings();
    chosen.quality = spatial::SimulationQuality::normal;
    chosen.irLengthSeconds = 3.0;
    processor.setSpaceSettingsNow (chosen);
    REQUIRE (runMessageLoopUntil ([&] {
        view.update();
        return view.pathsState() == PathsState::current;
    }, 120s));

    // Hold the source somewhere else until its drag paths arrive: they are
    // current while it drags.
    view.setView (RoomView::top);
    const auto from = fixture.screenOf (processor.spaceSettings().scene.source.positionM);
    view.mouseDown (mouseEvent (view, from, from));
    view.mouseDrag (mouseEvent (view, from + juce::Point<float> (30.0f, 0.0f), from));
    REQUIRE (processor.isDraggingSpace());
    REQUIRE (runMessageLoopUntil ([&] {
        view.update();
        return view.pathsState() == PathsState::current;
    }, 120s));
    CHECK (view.shownPaths()->settings.quality == spatial::SimulationQuality::draft);
    CHECK (view.layerLines (Layer::direct).front().colour.getFloatAlpha() > 0.99f);

    // Up: the same position, but Normal and 3 s are computed now. The Draft
    // paths (and their count of reflections within 2 s) are faint, and the
    // legend says what they are.
    view.mouseUp (mouseEvent (view, from + juce::Point<float> (30.0f, 0.0f), from, {}));
    CHECK (view.pathsState() == PathsState::otherConditions);
    CHECK (view.oldPathsNote() == juce::String::fromUTF8 ("薄い線は Draft、IR 2 秒で計算した経路（いまの条件で計算中）"));
    CHECK (view.layerLines (Layer::direct).front().colour.getFloatAlpha() < 0.5f);

    REQUIRE (runMessageLoopUntil ([&] {
        view.update();
        return view.pathsState() == PathsState::current;
    }, 120s));
    CHECK (view.shownPaths()->settings.quality == spatial::SimulationQuality::normal);
    CHECK (same (view.shownPaths()->settings.irLengthSeconds, 3.0));
    CHECK (view.layerLines (Layer::direct).front().colour.getFloatAlpha() > 0.99f);
}

namespace
{

// The text as drawFittedText draws it in the area on at most `lines` lines:
// whole (no ellipsis) and inside the area.
void checkDrawnWhole (const juce::String& text, juce::Rectangle<int> textArea, int lines)
{
    CAPTURE (text, textArea.toString(), lines);
    juce::GlyphArrangement glyphs;
    glyphs.addFittedText (RoomViewport::legendFont(), text, static_cast<float> (textArea.getX()), static_cast<float> (textArea.getY()),
                          static_cast<float> (textArea.getWidth()), static_cast<float> (textArea.getHeight()), juce::Justification::topLeft, lines, 1.0f);
    juce::String drawn;
    for (auto i = 0; i < glyphs.getNumGlyphs(); ++i)
        if (! glyphs.getGlyph (i).isWhitespace())
            drawn << juce::String::charToString (glyphs.getGlyph (i).getCharacter());
    CHECK (drawn == text.removeCharacters (" "));
    const auto bounds = glyphs.getBoundingBox (0, -1, false);
    CHECK (bounds.getX() >= static_cast<float> (textArea.getX()) - 0.5f);
    CHECK (bounds.getRight() <= static_cast<float> (textArea.getRight()) + 0.5f);
    CHECK (bounds.getY() >= static_cast<float> (textArea.getY()) - 0.5f);
    CHECK (bounds.getBottom() <= static_cast<float> (textArea.getBottom()) + 0.5f);
}

} // namespace

TEST_CASE ("Room view: the hint and the notes on faint paths wrap and are drawn whole, at the smallest size too", "[plugin][roomview][editor]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    // The room view at the editor's minimum size (960 x 620) and at its
    // default size (1200 x 760) (docs/performance.md 13.3).
    const auto size = GENERATE (std::pair { 246, 380 }, std::pair { 416, 520 });
    view.setSize (size.first, size.second);
    CAPTURE (size.first);

    const auto textArea = view.legendTextArea();
    const auto lines = view.legendTextLines();
    CHECK (lines >= 1);
    CHECK (lines <= RoomViewport::maxLegendTextLines);
    CHECK (view.getLocalBounds().contains (textArea));
    CHECK (textArea.getY() > view.drawingArea().getBottom());
    if (size.first < 300)
        CHECK (lines >= 2);

    // The hint, the note on another scene (shown while an edit waits), the
    // note on other conditions (a drag's paths once the pointer is up), and
    // the longest of those for every quality.
    checkDrawnWhole (RoomViewport::hintText(), textArea, lines);
    auto settings = fixture.processor.spaceSettings();
    settings.scene = spatial::applyDragConstraints (settings.scene, spatial::MovedObject::source, settings.scene.source.positionM + Vec3 { 0.5, 0.0, 0.0 });
    fixture.processor.editSpaceSettings (settings);
    view.update();
    REQUIRE (view.pathsState() == PathsState::otherScene);
    checkDrawnWhole (view.oldPathsNote(), textArea, lines);
    checkDrawnWhole (RoomViewport::otherConditionsNote (SpatialReverbProcessor::dragRequestSettings (settings, 48000.0)), textArea, lines);
    for (const auto quality : { spatial::SimulationQuality::draft, spatial::SimulationQuality::normal, spatial::SimulationQuality::high,
                                spatial::SimulationQuality::ultra })
    {
        settings.quality = quality;
        settings.irLengthSeconds = 9.99;
        settings.customRayCount.reset();
        checkDrawnWhole (RoomViewport::otherConditionsNote (settings), textArea, lines);
        settings.customRayCount = 100'000u;
        checkDrawnWhole (RoomViewport::otherConditionsNote (settings), textArea, lines);
    }

    // As painted: a longer IR waits for its request, so the paths are of
    // other conditions; the note wraps onto the next line where one is too
    // narrow, and nothing is drawn below the legend's text area.
    settings = fixture.processor.spaceSettings();
    settings.scene = view.shownPaths()->settings.scene;
    settings.irLengthSeconds = view.shownPaths()->settings.irLengthSeconds + 1.0;
    fixture.processor.editSpaceSettings (settings);
    view.update();
    REQUIRE (view.pathsState() == PathsState::otherConditions);
    const auto note = view.oldPathsNote();
    const auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
    // How far the pixels in the rows of the text area go from the panel's
    // colour toward the note's (0: the panel, 1: the note's colour), the most
    // of them. Pixels of other colours are left out. The edges of glyphs are
    // blends of the two, and how much of a stroke is drawn at the full colour
    // depends on the font: on Windows (GitHub's runner, Step 10) no pixel of
    // the Japanese second line came within 30 of the colour in each channel,
    // so a row counts as holding the note when a pixel is at least halfway.
    // A row without any glyph stays at 0.
    const auto towardNote = [&] (int top, int bottom) {
        const auto& from = spatial::plugin::theme::panel;
        const auto& to = spatial::plugin::theme::warning;
        const auto dr = static_cast<float> (to.getRed() - from.getRed());
        const auto dg = static_cast<float> (to.getGreen() - from.getGreen());
        const auto db = static_cast<float> (to.getBlue() - from.getBlue());
        const auto lengthSquared = dr * dr + dg * dg + db * db;
        auto most = 0.0f;
        for (auto y = std::max (0, top); y < std::min (bottom, image.getHeight()); ++y)
            for (auto x = textArea.getX(); x < textArea.getRight(); ++x)
            {
                const auto pixel = image.getPixelAt (x, y);
                const auto pr = static_cast<float> (pixel.getRed() - from.getRed());
                const auto pg = static_cast<float> (pixel.getGreen() - from.getGreen());
                const auto pb = static_cast<float> (pixel.getBlue() - from.getBlue());
                const auto t = (pr * dr + pg * dg + pb * db) / lengthSquared;
                const auto er = pr - t * dr;
                const auto eg = pg - t * dg;
                const auto eb = pb - t * db;
                if (er * er + eg * eg + eb * eb <= 30.0f * 30.0f)
                    most = std::max (most, t);
            }
        return most;
    };
    const auto lineHeight = textArea.getHeight() / lines;
    const auto oneLine = juce::GlyphArrangement::getStringWidth (RoomViewport::legendFont(), note) <= static_cast<float> (textArea.getWidth());
    const auto firstLine = towardNote (textArea.getY(), textArea.getY() + lineHeight);
    const auto secondLine = towardNote (textArea.getY() + lineHeight, textArea.getY() + 2 * lineHeight);
    const auto belowText = towardNote (textArea.getBottom() + 1, view.getHeight());
    CAPTURE (note, oneLine, lineHeight, firstLine, secondLine, belowText, spatial::plugin::editorTypefaceName());
    CHECK (firstLine >= 0.5f);
    CHECK ((secondLine >= 0.5f) == ! oneLine);
    CHECK (belowText < 0.5f);
    if (size.first < 300)
        CHECK_FALSE (oneLine);
}

TEST_CASE ("Room view: the buttons switch the view and the layers; the perspective view turns and zooms", "[plugin][roomview][editor]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    CHECK (view.view() == RoomView::perspective);
    CHECK (view.isLayerVisible (Layer::direct));
    CHECK (view.isLayerVisible (Layer::early));
    CHECK_FALSE (view.isLayerVisible (Layer::rays));

    for (const auto which : { RoomView::top, RoomView::front, RoomView::side, RoomView::perspective })
    {
        view.viewButton (which).onClick();
        CHECK (view.view() == which);
        CHECK (view.geometry().view() == which);
        CHECK (view.viewButton (which).getToggleState());
    }
    view.layerButton (Layer::rays).onClick();
    CHECK (view.isLayerVisible (Layer::rays));
    CHECK (view.layerButton (Layer::rays).getToggleState());

    // A drag on empty space turns the camera: 0.4 degrees per pixel.
    const auto before = view.camera();
    const auto corner = juce::Point<float> (static_cast<float> (view.drawingArea().getX()) + 5.0f, static_cast<float> (view.drawingArea().getY()) + 5.0f);
    REQUIRE_FALSE (view.objectAt (corner).has_value());
    dragAlong (view, corner, { corner + juce::Point<float> (10.0f, 0.0f), corner + juce::Point<float> (50.0f, 20.0f) });
    CHECK (view.camera().azimuthDegrees == Approx (before.azimuthDegrees - 50.0 * RoomViewport::degreesPerPixel));
    CHECK (view.camera().elevationDegrees == Approx (before.elevationDegrees + 20.0 * RoomViewport::degreesPerPixel));
    // The space did not change.
    CHECK_FALSE (fixture.processor.hasPendingSpaceRequest());

    // The wheel zooms, within the limits.
    juce::MouseWheelDetails wheel {};
    wheel.deltaY = 0.25f;
    view.mouseWheelMove (mouseEvent (view, corner, corner, {}), wheel);
    CHECK (view.camera().zoom == Approx (std::pow (2.0, 0.5)));
    wheel.deltaY = 10.0f;
    view.mouseWheelMove (mouseEvent (view, corner, corner, {}), wheel);
    CHECK (same (view.camera().zoom, ViewCamera::maxZoom));

    // A 2D view does not turn.
    view.setView (RoomView::top);
    const auto turned = view.camera();
    dragAlong (view, corner, { corner + juce::Point<float> (40.0f, 30.0f) });
    CHECK (same (view.camera().azimuthDegrees, turned.azimuthDegrees));
}

TEST_CASE ("Room view: dragging the source or the listener moves it within the constraints, as drag requests", "[plugin][roomview][editor][drag]")
{
    ViewFixture fixture;
    auto& view = fixture.view;
    auto& processor = fixture.processor;
    const auto& scene = [&]() -> const spatial::SimulationScene& { return processor.spaceSettings().scene; };

    SECTION ("the top view moves x and y")
    {
        view.setView (RoomView::top);
        const auto start = scene().source.positionM;
        const auto from = fixture.screenOf (start);
        REQUIRE (view.objectAt (from) == spatial::MovedObject::source);
        // Grabbed 4 px off its centre: it does not jump to the pointer.
        const auto grab = from + juce::Point<float> (4.0f, 0.0f);
        const auto pixel = 1.0 / view.geometry().pixelsPerMetre();
        view.mouseDown (mouseEvent (view, grab, grab));
        CHECK (processor.isDraggingSpace());
        view.mouseDrag (mouseEvent (view, grab + juce::Point<float> (40.0f, -20.0f), grab));
        CHECK (scene().source.positionM.x == Approx (start.x + 40.0 * pixel).margin (1e-9));
        CHECK (scene().source.positionM.y == Approx (start.y + 20.0 * pixel).margin (1e-9));
        CHECK (same (scene().source.positionM.z, start.z));
        CHECK (processor.simulation().latestRequestIsDrag());

        // Far past the left wall: it stops 0.1 m from it.
        view.mouseDrag (mouseEvent (view, { static_cast<float> (view.drawingArea().getX()) - 300.0f, grab.y }, grab));
        CHECK (scene().source.positionM.x == Approx (spatial::minDistanceFromFaceM));
        view.mouseUp (mouseEvent (view, { static_cast<float> (view.drawingArea().getX()) - 300.0f, grab.y }, grab, {}));
        CHECK_FALSE (processor.isDraggingSpace());
        CHECK_FALSE (processor.simulation().latestRequestIsDrag());
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        CHECK (samePoint (processor.simulation().settings()->scene.source.positionM, scene().source.positionM));
    }
    SECTION ("a press whose move's release never came ends that move first")
    {
        view.setView (RoomView::top);
        auto menus = 0;
        view.menuPresenter = [&] (Face, const juce::PopupMenu&, std::function<void (int)>) { ++menus; };
        const auto from = fixture.screenOf (scene().source.positionM);
        view.mouseDown (mouseEvent (view, from, from));
        view.mouseDrag (mouseEvent (view, from + juce::Point<float> (30.0f, 0.0f), from));
        REQUIRE (processor.isDraggingSpace());
        REQUIRE (processor.simulation().latestRequestIsDrag());

        // No mouse-up (the host took the pointer away), then a press on the
        // floor.
        const auto floor = fixture.screenOf ({ 0.5, 0.5, 0.0 });
        REQUIRE_FALSE (view.objectAt (floor).has_value());
        view.mouseDown (mouseEvent (view, floor, floor));
        CHECK_FALSE (processor.isDraggingSpace());
        CHECK_FALSE (processor.simulation().latestRequestIsDrag());
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        CHECK (samePoint (processor.simulation().settings()->scene.source.positionM, scene().source.positionM));
        view.mouseUp (mouseEvent (view, floor, floor, {}));
        CHECK (menus == 1);
    }
    SECTION ("it never jumps past the other object")
    {
        view.setView (RoomView::top);
        const auto source = scene().source.positionM;
        const auto listener = scene().listener.positionM;
        // Through the listener to the other side of it.
        const auto beyond = listener + 1.0 * (listener - source);
        dragAlong (view, fixture.screenOf (source), { fixture.screenOf (beyond) });
        CHECK (metresBetween (scene().source.positionM, listener) == Approx (spatial::minSourceListenerDistanceM));
        CHECK (metresBetween (scene().source.positionM, source) < metresBetween (listener, source));
    }
    SECTION ("the perspective view moves on the floor's plane, with Shift up and down")
    {
        view.setView (RoomView::perspective);
        const auto start = scene().listener.positionM;
        const auto from = fixture.screenOf (start);
        REQUIRE (view.objectAt (from) == spatial::MovedObject::listener);
        dragAlong (view, from, { from + juce::Point<float> (30.0f, 15.0f) });
        CHECK (same (scene().listener.positionM.z, start.z));
        CHECK (metresBetween (scene().listener.positionM, start) > 0.1);

        const auto level = scene().listener.positionM;
        const auto shifted = juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::shiftModifier);
        const auto here = fixture.screenOf (level);
        dragAlong (view, here, { here + juce::Point<float> (0.0f, -25.0f) }, shifted);
        CHECK (same (scene().listener.positionM.x, level.x));
        CHECK (same (scene().listener.positionM.y, level.y));
        CHECK (scene().listener.positionM.z > level.z + 0.1);
    }
}

TEST_CASE ("Room view: a click on a face opens its material menu, with the space panel's items", "[plugin][roomview][editor]")
{
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto* window = dynamic_cast<SpatialReverbEditor*> (editor.get());
    REQUIRE (window != nullptr);
    auto& view = window->room();
    REQUIRE (view.getWidth() > 300);
    REQUIRE (view.getHeight() > 300);

    std::optional<Face> shownFace;
    std::vector<std::pair<int, juce::String>> items;
    int ticked = 0;
    std::function<void (int)> answer;
    view.menuPresenter = [&] (Face face, const juce::PopupMenu& menu, std::function<void (int)> choose) {
        shownFace = face;
        items.clear();
        for (juce::PopupMenu::MenuItemIterator item (menu); item.next();)
        {
            const auto& entry = item.getItem();
            if (entry.isSectionHeader)
                continue;
            items.emplace_back (entry.itemID, entry.text);
            if (entry.isTicked)
                ticked = entry.itemID;
        }
        answer = std::move (choose);
    };

    view.setView (RoomView::top);
    const auto geometry = view.geometry();
    const auto floorPoint = toPoint (geometry.project ({ 1.0, 5.0, 0.0 }));
    REQUIRE_FALSE (view.objectAt (floorPoint).has_value());
    click (view, floorPoint);
    REQUIRE (shownFace == Face::floor);
    // The panel's box: the 9 presets and the custom material.
    auto* box = window->space().materialBox (Face::floor);
    REQUIRE (box != nullptr);
    REQUIRE (static_cast<int> (items.size()) == box->getNumItems());
    CHECK (items.size() == spatial::presetMaterials().size() + 1);
    for (auto index = 0; index < box->getNumItems(); ++index)
    {
        CHECK (items[static_cast<std::size_t> (index)].first == box->getItemId (index));
        CHECK (items[static_cast<std::size_t> (index)].second == box->getItemText (index));
    }
    CHECK (ticked == box->getSelectedId());

    // Choosing carpet changes the floor, shows in the panel, and is
    // requested like the panel's edits (250 ms later).
    const auto carpet = std::find_if (items.begin(), items.end(), [] (const auto& item) { return item.second == "Carpet"; });
    REQUIRE (carpet != items.end());
    answer (carpet->first);
    CHECK (processor.spaceSettings().scene.room.material (Face::floor).id == "carpet");
    CHECK (box->getSelectedId() == carpet->first);
    CHECK (processor.hasPendingSpaceRequest());
    REQUIRE (runMessageLoopUntil ([&] { return ! processor.hasPendingSpaceRequest(); }, 10s));
    CHECK (processor.simulation().settings()->scene.room.material (Face::floor).id == "carpet");

    // At the frame's left edge: the left wall.
    shownFace.reset();
    click (view, toPoint (geometry.project ({ 0.0, 3.0, 0.0 })) + juce::Point<float> (2.0f, 0.0f));
    CHECK (shownFace == Face::left);
    // The custom material opens the panel's editor.
    answer (spatial::plugin::SpacePanel::customMaterialItemId);
    CHECK (window->space().customEditorVisible());

    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

TEST_CASE ("Room view: a drag shows in the space panel at once; closing the editor during a drag ends it", "[plugin][roomview][editor][drag][lifecycle]")
{
    SpatialReverbProcessor processor;
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto* window = dynamic_cast<SpatialReverbEditor*> (editor.get());
    REQUIRE (window != nullptr);
    auto& view = window->room();
    view.setView (RoomView::front);

    const auto start = processor.spaceSettings().scene.listener.positionM;
    const auto from = toPoint (view.geometry().project (start));
    REQUIRE (view.objectAt (from) == spatial::MovedObject::listener);
    view.mouseDown (mouseEvent (view, from, from));
    view.mouseDrag (mouseEvent (view, from + juce::Point<float> (-30.0f, -30.0f), from));
    const auto moved = processor.spaceSettings().scene.listener.positionM;
    CHECK (moved.x < start.x);
    CHECK (moved.z > start.z);
    CHECK (same (moved.y, start.y));
    // The panel shows it without waiting for the timer.
    CHECK (window->space().row ("listener_x")->value() == Approx (moved.x).margin (0.005));
    CHECK (window->space().row ("listener_z")->value() == Approx (moved.z).margin (0.005));
    CHECK (processor.isDraggingSpace());

    // The host closes the editor before the pointer goes up: the drag ends,
    // and the last position is requested with the chosen quality.
    processor.editorBeingDeleted (editor.get());
    editor.reset();
    CHECK_FALSE (processor.isDraggingSpace());
    CHECK_FALSE (processor.simulation().latestRequestIsDrag());
    CHECK_FALSE (processor.hasPendingSpaceRequest());
    CHECK (samePoint (processor.simulation().settings()->scene.listener.positionM, moved));
}
