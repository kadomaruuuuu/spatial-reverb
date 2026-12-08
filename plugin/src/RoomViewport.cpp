#include "RoomViewport.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"
#include "SpacePanel.h"
#include "StatusDescription.h"

#include <spatial/AcousticMaterial.h>

#include <algorithm>
#include <cmath>

namespace spatial::plugin
{

const juce::Colour RoomViewport::sourceColour { 0xfff2a33a };
const juce::Colour RoomViewport::listenerColour { 0xff4fa3ff };
const juce::Colour RoomViewport::directColour { 0xffe6e8ec };
const juce::Colour RoomViewport::rayColour { 0xff9fb4c8 };

namespace
{
constexpr int buttonBarHeight = 26;
constexpr int buttonGap = 4;
// Between the view buttons and the layer buttons, on one row.
constexpr int groupGap = 14;
constexpr int legendLineHeight = 15;

// The note on faint paths of another scene.
juce::String otherSceneNote()
{
    return ui ("薄い線は変更前の空間の経路（計算中）");
}

// True when drawFittedText draws the whole text in `lines` lines of the
// width: nothing cut off with an ellipsis (glyphs are never squeezed: the
// minimum horizontal scale is 1).
bool fitsInLines (const juce::Font& font, const juce::String& text, float width, int lines)
{
    juce::GlyphArrangement glyphs;
    glyphs.addFittedText (font, text, 0.0f, 0.0f, width, static_cast<float> (lines * legendLineHeight), juce::Justification::topLeft, lines, 1.0f);
    juce::String drawn;
    for (auto i = 0; i < glyphs.getNumGlyphs(); ++i)
        if (! glyphs.getGlyph (i).isWhitespace())
            drawn << juce::String::charToString (glyphs.getGlyph (i).getCharacter());
    return drawn == text.removeCharacters (" ");
}

const juce::Colour edgeColour { 0xff6a7280 };
const juce::Colour customColour { 0xffb0b6c0 };

juce::Point<float> toPoint (const ScreenPoint& point) noexcept
{
    return { static_cast<float> (point.x), static_cast<float> (point.y) };
}

ScreenPoint toScreen (juce::Point<float> point) noexcept
{
    return { static_cast<double> (point.x), static_cast<double> (point.y) };
}

ScreenArea toArea (juce::Rectangle<int> area) noexcept
{
    return { static_cast<double> (area.getX()), static_cast<double> (area.getY()), static_cast<double> (area.getWidth()),
             static_cast<double> (area.getHeight()) };
}

juce::Path polygon (const RoomViewGeometry& view, const std::array<Vec3, 4>& corners)
{
    juce::Path path;
    path.startNewSubPath (toPoint (view.project (corners[0])));
    for (std::size_t i = 1; i < corners.size(); ++i)
        path.lineTo (toPoint (view.project (corners[i])));
    path.closeSubPath();
    return path;
}

juce::Path polyline (const std::vector<ScreenPoint>& points)
{
    juce::Path path;
    if (points.empty())
        return path;
    path.startNewSubPath (toPoint (points.front()));
    for (std::size_t i = 1; i < points.size(); ++i)
        path.lineTo (toPoint (points[i]));
    return path;
}

void styleToggle (juce::TextButton& button, const juce::String& text, const juce::String& id)
{
    button.setButtonText (text);
    button.setComponentID (id);
    button.setClickingTogglesState (false);
    button.setColour (juce::TextButton::buttonColourId, theme::field);
    button.setColour (juce::TextButton::buttonOnColourId, theme::accent.withAlpha (0.55f));
    button.setColour (juce::TextButton::textColourOffId, theme::secondaryText);
    button.setColour (juce::TextButton::textColourOnId, theme::primaryText);
}

std::size_t layerIndex (RoomViewport::Layer layer) noexcept
{
    return static_cast<std::size_t> (layer);
}
} // namespace

RoomViewport::RoomViewport (SpatialReverbProcessor& owner) : processor (owner)
{
    setComponentID ("room_view");
    setOpaque (true);

    const std::array<std::pair<juce::TextButton*, RoomView>, 4> views { { { &perspectiveButton, RoomView::perspective },
                                                                          { &topButton, RoomView::top },
                                                                          { &frontButton, RoomView::front },
                                                                          { &sideButton, RoomView::side } } };
    styleToggle (perspectiveButton, ui ("疑似 3D"), "room_view_perspective");
    styleToggle (topButton, ui ("上面"), "room_view_top");
    styleToggle (frontButton, ui ("正面"), "room_view_front");
    styleToggle (sideButton, ui ("側面"), "room_view_side");
    perspectiveButton.setTooltip (ui ("透視図。何もない所をドラッグすると回転、ホイールで拡大"));
    topButton.setTooltip (ui ("上から見た図（x が右、y が上）"));
    frontButton.setTooltip (ui ("前から見た図（x が右、z が上）"));
    sideButton.setTooltip (ui ("右から見た図（y が右、z が上）"));
    for (const auto& [button, view] : views)
    {
        button->onClick = [this, chosen = view] { setView (chosen); };
        addAndMakeVisible (*button);
    }

    const std::array<std::pair<juce::TextButton*, Layer>, roomViewLayerCount> layerButtons { { { &directButton, Layer::direct },
                                                                                               { &earlyButton, Layer::early },
                                                                                               { &raysButton, Layer::rays },
                                                                                               { &fieldButton, Layer::field } } };
    styleToggle (directButton, ui ("直接音"), "room_layer_direct");
    styleToggle (earlyButton, ui ("初期反射"), "room_layer_early");
    styleToggle (raysButton, ui ("レイ"), "room_layer_rays");
    styleToggle (fieldButton, ui ("音場"), "room_layer_field");
    directButton.setTooltip (ui ("音源から聴取者への直線"));
    earlyButton.setTooltip (ui ("IR を作った鏡像音源のうち、エネルギーの大きい 50 本。色は反射の次数"));
    raysButton.setTooltip (ui ("レイトレーシングで追った最初の 32 本のレイ（4 回目の反射まで）"));
    fieldButton.setTooltip (ui ("低域の音場。聴取者を通る断面を、上面・正面・側面の図に出します（疑似 3D には出しません）。"
                                "周波数ごとのレベルか、時間の動きかを、音響分析の「低域」のタブで選びます"));
    for (const auto& [button, layer] : layerButtons)
    {
        button->onClick = [this, toggled = layer] { setLayerVisible (toggled, ! isLayerVisible (toggled)); };
        addAndMakeVisible (*button);
    }
    // What the processor kept (a reopened editor, a loaded state).
    showState (processor.roomViewState());
    update();
}

RoomViewport::~RoomViewport()
{
    if (gesture == Gesture::moving)
        processor.endSpaceDrag();
}

// ---- State ----

void RoomViewport::update()
{
    auto latest = processor.simulation().latestPaths();
    // The room, its materials, the positions and the orientation, and the
    // conditions the paths are compared with (a drag's end changes only
    // those).
    auto requested = processor.requestedSpaceSettings();
    const auto spaceChanged = ! drawnSpace || ! sameRayTracingInputs (*drawnSpace, requested);
    // The field (LF-Step 7c): its display, the choices, and why it is not
    // drawn (the low-frequency settings, the drag).
    auto display = processor.simulation().latestWaveDisplay();
    const auto fieldView = processor.waveFieldView();
    const auto absence = waveFieldAbsence (display.get(), requested, processor.isDraggingSpace(), currentView);
    const auto fieldChanged = display != fieldShown || fieldView != drawnFieldView || absence != drawnFieldAbsence;
    const auto pathsChanged = latest != paths || spaceChanged;
    if (! pathsChanged && ! fieldChanged)
        return;
    paths = std::move (latest);
    drawnSpace = std::move (requested);
    fieldShown = std::move (display);
    drawnFieldView = fieldView;
    drawnFieldAbsence = absence;
    if (pathsChanged || isLayerVisible (Layer::field))
        repaint();
}

void RoomViewport::setView (RoomView view)
{
    currentView = view;
    hoveredFace.reset();
    updateButtons();
    keepState();
    repaint();
}

void RoomViewport::setCamera (const ViewCamera& camera)
{
    currentCamera = camera.limited();
    keepState();
    repaint();
}

void RoomViewport::setLayerVisible (Layer layer, bool visible)
{
    layers[layerIndex (layer)] = visible;
    updateButtons();
    keepState();
    // The field's line of the legend comes and goes with its layer.
    if (layer == Layer::field)
        resized();
    repaint();
}

RoomViewState RoomViewport::state() const
{
    return { currentView, layers, currentCamera };
}

void RoomViewport::showState (const RoomViewState& state)
{
    const auto fieldLine = layers[layerIndex (Layer::field)] != state.layers[layerIndex (Layer::field)];
    currentView = state.view;
    layers = state.layers;
    currentCamera = state.camera.limited();
    hoveredFace.reset();
    updateButtons();
    if (fieldLine)
        resized();
    repaint();
}

void RoomViewport::keepState()
{
    processor.setRoomViewState (state());
}

bool RoomViewport::isLayerVisible (Layer layer) const noexcept
{
    return layers[layerIndex (layer)];
}

void RoomViewport::updateButtons()
{
    perspectiveButton.setToggleState (currentView == RoomView::perspective, juce::dontSendNotification);
    topButton.setToggleState (currentView == RoomView::top, juce::dontSendNotification);
    frontButton.setToggleState (currentView == RoomView::front, juce::dontSendNotification);
    sideButton.setToggleState (currentView == RoomView::side, juce::dontSendNotification);
    directButton.setToggleState (isLayerVisible (Layer::direct), juce::dontSendNotification);
    earlyButton.setToggleState (isLayerVisible (Layer::early), juce::dontSendNotification);
    raysButton.setToggleState (isLayerVisible (Layer::rays), juce::dontSendNotification);
    fieldButton.setToggleState (isLayerVisible (Layer::field), juce::dontSendNotification);
}

juce::Button& RoomViewport::viewButton (RoomView view) noexcept
{
    switch (view)
    {
        case RoomView::top:
            return topButton;
        case RoomView::front:
            return frontButton;
        case RoomView::side:
            return sideButton;
        case RoomView::perspective:
            break;
    }
    return perspectiveButton;
}

juce::Button& RoomViewport::layerButton (Layer layer) noexcept
{
    switch (layer)
    {
        case Layer::early:
            return earlyButton;
        case Layer::rays:
            return raysButton;
        case Layer::field:
            return fieldButton;
        case Layer::direct:
            break;
    }
    return directButton;
}

RoomViewGeometry RoomViewport::geometry() const
{
    return RoomViewGeometry (currentView, processor.spaceSettings().scene.room.dimensions(), toArea (drawing), currentCamera);
}

PathsState RoomViewport::pathsState() const
{
    return paths == nullptr ? PathsState::current : plugin::pathsState (*paths, processor.requestedSpaceSettings());
}

bool RoomViewport::pathsAreOld() const
{
    return pathsState() != PathsState::current;
}

juce::String RoomViewport::oldPathsNote() const
{
    switch (pathsState())
    {
        case PathsState::otherScene:
            return otherSceneNote();
        case PathsState::otherConditions:
            return otherConditionsNote (paths->settings);
        case PathsState::current:
            break;
    }
    return {};
}

juce::String RoomViewport::otherConditionsNote (const SimulationSettings& madeWith)
{
    // The quality and the length the paths were computed with (2, 0.3,
    // 1.25 s).
    auto seconds = juce::String (madeWith.irLengthSeconds, 2);
    while (seconds.endsWithChar ('0'))
        seconds = seconds.dropLastCharacters (1);
    if (seconds.endsWithChar ('.'))
        seconds = seconds.dropLastCharacters (1);
    return ui ("薄い線は ") + qualityName (madeWith) + ui ("、IR ") + seconds + ui (" 秒で計算した経路（いまの条件で計算中）");
}

juce::String RoomViewport::hintText()
{
    return ui ("ドラッグで音源・聴取者を移動（疑似 3D では Shift で高さ）。面をクリックで材質");
}

juce::Font RoomViewport::legendFont()
{
    return juce::Font (uiFont (theme::smallFontHeight));
}

juce::Rectangle<int> RoomViewport::legendTextArea() const noexcept
{
    return legendArea.withTrimmedTop ((2 + fieldLines) * legendLineHeight);
}

juce::Rectangle<int> RoomViewport::fieldLegendArea() const noexcept
{
    if (fieldLines == 0)
        return {};
    return legendArea.withTrimmedTop (2 * legendLineHeight).withHeight (fieldLines * legendLineHeight);
}

juce::Rectangle<int> RoomViewport::fieldLegendTextArea() const noexcept
{
    return fieldLegendArea().withTrimmedLeft (fieldColourBarWidth + 6);
}

// ---- The field ----

WaveFieldAbsence RoomViewport::fieldAbsence() const
{
    return waveFieldAbsence (fieldShown.get(), processor.requestedSpaceSettings(), processor.isDraggingSpace(), currentView);
}

std::optional<std::size_t> RoomViewport::fieldIndex() const
{
    if (fieldAbsence() != WaveFieldAbsence::none)
        return std::nullopt;
    const auto& choice = processor.waveFieldView();
    return choice.kind == WaveFieldKind::level ? waveFieldFrequencyIndex (*fieldShown, choice.frequencyHz) : waveFieldFrameIndex (*fieldShown, choice);
}

juce::String RoomViewport::fieldLegendText() const
{
    const auto absence = fieldAbsence();
    if (absence != WaveFieldAbsence::none)
        return waveFieldAbsenceText (absence, fieldShown.get());
    const auto index = fieldIndex();
    if (! index)
        return ui ("音場はありません");
    const auto& slices = *fieldShown->slices;
    const auto& slice = slices.slices[*waveFieldSliceIndex (currentView)];
    const auto kind = processor.waveFieldView().kind;
    const auto what = kind == WaveFieldKind::level ? waveFieldFrequencyText (slices.request.frequencies[*index])
                                                   : ui ("t = ") + waveFieldTimeText (slices.frameTimesSeconds[*index]);
    return waveFieldScaleText (slices, kind, *index) + "   " + waveFieldPositionText (slice) + "   " + what;
}

std::array<juce::Point<float>, 4> RoomViewport::fieldCorners (const RoomViewGeometry& view, const WaveFieldSlice& slice) const
{
    const auto dimensions = processor.spaceSettings().scene.room.dimensions();
    const std::array<double, 3> lengths { dimensions.widthM, dimensions.depthM, dimensions.heightM };
    const auto at = [&] (double alongA, double alongB) {
        std::array<double, 3> coordinates {};
        coordinates[slice.axes[0]] = alongA;
        coordinates[slice.axes[1]] = alongB;
        coordinates[slice.normalAxis] = slice.positionM;
        return toPoint (view.project ({ coordinates[0], coordinates[1], coordinates[2] }));
    };
    const auto lengthA = lengths[slice.axes[0]];
    const auto lengthB = lengths[slice.axes[1]];
    return { at (0.0, 0.0), at (lengthA, 0.0), at (lengthA, lengthB), at (0.0, lengthB) };
}

juce::Rectangle<float> RoomViewport::fieldArea() const
{
    if (! isLayerVisible (Layer::field) || ! fieldIndex())
        return {};
    const auto corners = fieldCorners (geometry(), fieldShown->slices->slices[*waveFieldSliceIndex (currentView)]);
    return juce::Rectangle<float>::findAreaContainingPoints (corners.data(), static_cast<int> (corners.size()));
}

float RoomViewport::pathAlpha() const
{
    return pathsAreOld() ? 0.3f : 1.0f;
}

Vec3 RoomViewport::objectPosition (MovedObject object) const
{
    const auto& scene = processor.spaceSettings().scene;
    return object == MovedObject::source ? scene.source.positionM : scene.listener.positionM;
}

// ---- Colours ----

juce::Colour RoomViewport::materialColour (const AcousticMaterial& material)
{
    // A preset's colour; a custom material named after a preset (the
    // default room's materials) takes that preset's colour.
    static const std::array<std::pair<const char*, juce::uint32>, 9> colours { { { "concrete", 0xff9aa0a6 },
                                                                                  { "brick", 0xffc0634a },
                                                                                  { "marble", 0xffe0dccf },
                                                                                  { "wood", 0xffc8914f },
                                                                                  { "plasterboard", 0xffa9b7c9 },
                                                                                  { "glass", 0xff7fd3e6 },
                                                                                  { "carpet", 0xffa45fc4 },
                                                                                  { "curtain", 0xffd0507a },
                                                                                  { "absorber_panel", 0xff6dbf73 } } };
    for (const auto& [id, colour] : colours)
    {
        const auto* preset = findPresetMaterial (id);
        if (preset != nullptr && (material.id == preset->id || material.name == preset->name))
            return juce::Colour (colour);
    }
    return customColour;
}

juce::Colour RoomViewport::orderColour (int order)
{
    static const std::array<juce::uint32, 6> colours { 0xfff2a33a, 0xffe8d84a, 0xff5cc98a, 0xff4fc3d9, 0xff4fa3ff, 0xff9c8cd9 };
    const auto index = static_cast<std::size_t> (std::clamp (order, 1, static_cast<int> (colours.size())) - 1);
    return juce::Colour (colours[index]);
}

// ---- Lines ----

std::vector<RoomViewport::DrawnLine> RoomViewport::layerLines (Layer layer) const
{
    std::vector<DrawnLine> lines;
    if (paths == nullptr)
        return lines;
    const auto view = geometry();
    const auto project = [&view] (const std::vector<Vec3>& points) {
        std::vector<ScreenPoint> result;
        result.reserve (points.size());
        for (const auto& point : points)
            result.push_back (view.project (point));
        return result;
    };
    const auto alpha = pathAlpha();

    switch (layer)
    {
        case Layer::direct:
            if (paths->direct)
                lines.push_back ({ project (paths->direct->pointsM), directColour.withMultipliedAlpha (alpha), 1.8f });
            break;
        case Layer::early:
        {
            // The weakest first, so that the strongest is on top; the
            // weaker ones fainter.
            const auto strongest = paths->reflections.empty() ? 0.0 : paths->reflections.front().energy;
            for (auto reflection = paths->reflections.rbegin(); reflection != paths->reflections.rend(); ++reflection)
            {
                const auto share = strongest > 0.0 ? std::sqrt (reflection->energy / strongest) : 1.0;
                const auto lineAlpha = static_cast<float> (0.3 + 0.7 * share) * alpha;
                lines.push_back ({ project (reflection->pointsM), orderColour (reflection->order).withMultipliedAlpha (lineAlpha), 1.2f });
            }
            break;
        }
        case Layer::rays:
            for (const auto& ray : paths->rays)
                lines.push_back ({ project (ray.pointsM), rayColour.withMultipliedAlpha (0.55f * alpha), 1.0f });
            break;
        case Layer::field:
            // Not lines (paintField).
            break;
    }
    return lines;
}

// ---- Painting ----

void RoomViewport::paint (juce::Graphics& g)
{
    g.fillAll (theme::panel);
    const auto view = geometry();

    g.saveState();
    g.reduceClipRegion (drawing);
    paintFaces (g, view);
    // The field over the faces, under the edges, the paths and the objects.
    if (isLayerVisible (Layer::field))
        paintField (g, view);
    paintEdges (g, view);
    paintPaths (g);
    paintObjects (g, view);
    g.restoreState();

    paintAxes (g, view);
    paintLegend (g);
}

void RoomViewport::paintFaces (juce::Graphics& g, const RoomViewGeometry& view) const
{
    const auto& room = processor.spaceSettings().scene.room;
    const auto order = view.facesFarToNear();
    const auto gridFace = view.gridFace();
    for (const auto face : order)
    {
        const auto colour = materialColour (room.material (face));
        const auto hovered = hoveredFace == face;
        if (view.isEdgeOn (face))
            continue;
        const auto outline = polygon (view, view.faceCorners (face));
        const auto behind = view.isBehind (face);
        g.setColour (colour.withAlpha (hovered ? 0.32f : (behind ? 0.16f : 0.07f)));
        g.fillPath (outline);
        if (face == gridFace)
            paintGrid (g, view);
    }
}

void RoomViewport::paintEdges (juce::Graphics& g, const RoomViewGeometry& view) const
{
    // In a 2D view the walls seen edge-on are the frame's sides, drawn in
    // their material's colour.
    const auto& room = processor.spaceSettings().scene.room;
    for (const auto face : view.facesFarToNear())
    {
        const auto outline = polygon (view, view.faceCorners (face));
        if (view.isEdgeOn (face))
        {
            const auto colour = materialColour (room.material (face));
            g.setColour (hoveredFace == face ? colour : colour.withAlpha (0.75f));
            g.strokePath (outline, juce::PathStrokeType (hoveredFace == face ? 5.0f : 3.0f));
        }
        else
        {
            g.setColour (edgeColour.withAlpha (view.isBehind (face) ? 0.55f : 0.9f));
            g.strokePath (outline, juce::PathStrokeType (1.0f));
        }
    }
}

void RoomViewport::paintField (juce::Graphics& g, const RoomViewGeometry& view) const
{
    const auto index = fieldIndex();
    if (! index)
        return;
    const auto& slices = *fieldShown->slices;
    const auto sliceIndex = *waveFieldSliceIndex (currentView);
    const auto kind = processor.waveFieldView().kind;
    const FieldImageKey key { &slices, sliceIndex, kind, *index };
    if (fieldImageKey != key)
    {
        fieldImage = waveFieldImage (slices, sliceIndex, kind, *index);
        fieldImageKey = key;
    }
    if (! fieldImage.isValid())
        return;

    // Pixel (a, b) is block (a, b): the image's corners go to the plane's
    // points (0, 0), (A n d_A, 0) and (0, B n d_B), and the room's section
    // clips the blocks that reach past it.
    const auto& slice = slices.slices[sliceIndex];
    const auto extent = waveFieldImageExtentM (slices, sliceIndex, kind);
    const auto corners = fieldCorners (view, slice);
    const auto dimensions = processor.spaceSettings().scene.room.dimensions();
    const std::array<double, 3> lengths { dimensions.widthM, dimensions.depthM, dimensions.heightM };
    const auto fraction = [&] (std::size_t side) { return lengths[slice.axes[side]] > 0.0 ? extent[side] / lengths[slice.axes[side]] : 1.0; };
    const auto alongA = corners[1] - corners[0];
    const auto alongB = corners[3] - corners[0];
    const auto endA = corners[0] + alongA * static_cast<float> (fraction (0));
    const auto endB = corners[0] + alongB * static_cast<float> (fraction (1));
    const auto width = static_cast<float> (fieldImage.getWidth());
    const auto height = static_cast<float> (fieldImage.getHeight());
    const auto transform = juce::AffineTransform::fromTargetPoints (0.0f, 0.0f, corners[0].x, corners[0].y, width, 0.0f, endA.x, endA.y, 0.0f, height,
                                                                    endB.x, endB.y);
    juce::Path section;
    section.startNewSubPath (corners[0]);
    for (std::size_t i = 1; i < corners.size(); ++i)
        section.lineTo (corners[i]);
    section.closeSubPath();
    g.saveState();
    g.reduceClipRegion (section);
    // Opaque: an image is drawn with the opacity of the colour set last
    // (the faces' fills, 7 to 32 %).
    g.setOpacity (1.0f);
    g.setImageResamplingQuality (juce::Graphics::mediumResamplingQuality);
    g.drawImageTransformed (fieldImage, transform);
    g.restoreState();
}

void RoomViewport::paintGrid (juce::Graphics& g, const RoomViewGeometry& view) const
{
    const auto spacingM = view.gridSpacingM();
    const auto corners = view.faceCorners (view.gridFace());
    // The face's corners go round it: corners[1] - corners[0] and
    // corners[3] - corners[0] are its two sides.
    const auto alongA = corners[1] - corners[0];
    const auto alongB = corners[3] - corners[0];
    g.setColour (theme::secondaryText.withAlpha (0.22f));
    for (const auto& [side, other] : { std::pair { alongA, alongB }, std::pair { alongB, alongA } })
    {
        const auto lengthM = length (side);
        for (auto offsetM = spacingM; offsetM < lengthM - 1e-6; offsetM += spacingM)
        {
            const auto start = corners[0] + (offsetM / lengthM) * side;
            const auto from = toPoint (view.project (start));
            const auto to = toPoint (view.project (start + other));
            g.drawLine ({ from, to }, 1.0f);
        }
    }
}

void RoomViewport::paintPaths (juce::Graphics& g) const
{
    for (const auto layer : { Layer::rays, Layer::early, Layer::direct })
    {
        if (! isLayerVisible (layer))
            continue;
        for (const auto& line : layerLines (layer))
        {
            g.setColour (line.colour);
            g.strokePath (polyline (line.points), juce::PathStrokeType (line.thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }
    if (paths != nullptr && isLayerVisible (Layer::rays))
    {
        // The reflection points of the rays.
        const auto view = geometry();
        g.setColour (rayColour.withMultipliedAlpha (0.8f * pathAlpha()));
        for (const auto& ray : paths->rays)
            for (std::size_t i = 1; i < ray.pointsM.size(); ++i)
                if (i - 1 < ray.faces.size() && ray.faces[i - 1].has_value())
                {
                    const auto point = toPoint (view.project (ray.pointsM[i]));
                    g.fillEllipse (point.x - 1.5f, point.y - 1.5f, 3.0f, 3.0f);
                }
    }
}

void RoomViewport::paintObjects (juce::Graphics& g, const RoomViewGeometry& view) const
{
    const auto& scene = processor.spaceSettings().scene;
    const auto drawObject = [&] (const Vec3& positionM, juce::Colour colour, bool highlighted) {
        const auto centre = toPoint (view.project (positionM));
        if (view.view() == RoomView::perspective)
        {
            // A line down to the floor and a shadow there, for the height.
            const auto floor = toPoint (view.project ({ positionM.x, positionM.y, 0.0 }));
            g.setColour (colour.withAlpha (0.45f));
            g.drawLine ({ centre, floor }, 1.0f);
            g.fillEllipse (floor.x - 3.0f, floor.y - 1.5f, 6.0f, 3.0f);
        }
        const auto radius = highlighted ? iconRadius + 2.0f : iconRadius;
        g.setColour (colour);
        g.fillEllipse (centre.x - radius, centre.y - radius, 2.0f * radius, 2.0f * radius);
        g.setColour (theme::background);
        g.drawEllipse (centre.x - radius, centre.y - radius, 2.0f * radius, 2.0f * radius, 1.5f);
        return centre;
    };

    const auto source = drawObject (scene.source.positionM, sourceColour, hoveredObject == MovedObject::source || (gesture == Gesture::moving && moved == MovedObject::source));
    const auto listener = drawObject (scene.listener.positionM, listenerColour,
                                      hoveredObject == MovedObject::listener || (gesture == Gesture::moving && moved == MovedObject::listener));

    // The listener's orientation: an arrow 28 px long along the projected
    // forward direction (display only; edited in the space panel).
    const auto ahead = toPoint (view.project (scene.listener.positionM + 0.25 * scene.listener.forward()));
    auto direction = ahead - listener;
    if (direction.getDistanceFromOrigin() > 0.5f)
    {
        direction = direction / direction.getDistanceFromOrigin();
        juce::Path arrow;
        const auto tip = listener + direction * 28.0f;
        arrow.addArrow ({ listener + direction * (iconRadius + 1.0f), tip }, 2.0f, 9.0f, 9.0f);
        g.setColour (listenerColour);
        g.fillPath (arrow);
    }

    // The names on a dark plate, so that they stay readable over the lines:
    // above right of each icon, the source's on the left when the two would
    // overlap.
    const juce::Font font (uiFont (theme::smallFontHeight));
    g.setFont (font);
    const auto plateAt = [&] (const juce::String& name, juce::Point<float> at, bool left) {
        const auto width = juce::GlyphArrangement::getStringWidth (font, name) + 6.0f;
        return juce::Rectangle<float> (left ? at.x - 9.0f - width : at.x + 9.0f, at.y - 19.0f, width, 15.0f);
    };
    const auto listenerPlate = plateAt (ui ("聴取者"), listener, false);
    auto sourcePlate = plateAt (ui ("音源"), source, false);
    if (sourcePlate.intersects (listenerPlate))
        sourcePlate = plateAt (ui ("音源"), source, true);
    for (const auto& [name, plate] : { std::pair { ui ("音源"), sourcePlate }, std::pair { ui ("聴取者"), listenerPlate } })
    {
        g.setColour (theme::background.withAlpha (0.75f));
        g.fillRoundedRectangle (plate, 3.0f);
        g.setColour (theme::primaryText);
        g.drawText (name, plate, juce::Justification::centred);
    }
}

void RoomViewport::paintAxes (juce::Graphics& g, const RoomViewGeometry& view) const
{
    const auto origin = juce::Point<float> (static_cast<float> (drawing.getX()) + 26.0f, static_cast<float> (drawing.getBottom()) - 26.0f);
    const auto directions = view.axisDirections();
    const std::array<juce::Colour, 3> colours { juce::Colour (0xffe5534b), juce::Colour (0xff5cc98a), juce::Colour (0xff4fa3ff) };
    const std::array<const char*, 3> names { "x", "y", "z" };
    g.setFont (uiFont (theme::smallFontHeight));
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto direction = toPoint (directions[axis]);
        if (direction.getDistanceFromOrigin() < 0.5f)
            continue;
        const auto tip = origin + direction * 18.0f;
        g.setColour (colours[axis]);
        g.drawArrow ({ origin, tip }, 1.5f, 6.0f, 6.0f);
        const auto label = origin + direction * 26.0f;
        g.drawText (names[axis], juce::Rectangle<float> (label.x - 6.0f, label.y - 7.0f, 12.0f, 14.0f), juce::Justification::centred);
    }
}

void RoomViewport::paintLegend (juce::Graphics& g) const
{
    const juce::Font font (uiFont (theme::smallFontHeight));
    g.setFont (font);
    auto area = legendArea;
    const auto textWidth = [&] (const juce::String& text) { return juce::GlyphArrangement::getStringWidth (font, text); };

    // The materials of the faces, as many as fit (then an ellipsis).
    auto first = area.removeFromTop (legendLineHeight).toFloat();
    const auto& room = processor.spaceSettings().scene.room;
    std::vector<std::pair<juce::String, juce::Colour>> shown;
    for (const auto face : allFaces)
    {
        const auto& material = room.material (face);
        auto name = juce::String (material.name.empty() ? std::string ("Custom") : material.name);
        if (std::none_of (shown.begin(), shown.end(), [&] (const auto& entry) { return entry.first == name; }))
            shown.emplace_back (name, materialColour (material));
    }
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        const auto& [name, colour] = shown[i];
        const auto width = 14.0f + textWidth (name) + 10.0f;
        const auto space = first.getWidth() - (i + 1 < shown.size() ? textWidth ("...") + 4.0f : 0.0f);
        if (width > space)
        {
            g.setColour (theme::secondaryText);
            g.drawText ("...", first, juce::Justification::centredLeft);
            break;
        }
        g.setColour (colour);
        g.fillRect (first.removeFromLeft (10.0f).withSizeKeepingCentre (9.0f, 9.0f));
        first.removeFromLeft (4.0f);
        g.setColour (theme::secondaryText);
        g.drawText (name, first.removeFromLeft (width - 14.0f), juce::Justification::centredLeft);
    }

    // The reflection orders and how many reflections are drawn.
    auto second = area.removeFromTop (legendLineHeight).toFloat();
    if (paths != nullptr && isLayerVisible (Layer::early))
    {
        g.setColour (theme::secondaryText);
        const auto label = ui ("次数");
        g.drawText (label, second.removeFromLeft (textWidth (label) + 6.0f), juce::Justification::centredLeft);
        const auto highest = std::max (1, paths->settings.imageSourceOrder);
        for (auto order = 1; order <= highest; ++order)
        {
            g.setColour (orderColour (order));
            g.fillRect (second.removeFromLeft (10.0f).withSizeKeepingCentre (9.0f, 3.0f));
            g.setColour (theme::secondaryText);
            g.drawText (juce::String (order), second.removeFromLeft (14.0f), juce::Justification::centredLeft);
        }
        second.removeFromLeft (6.0f);
        g.drawText (ui ("初期反射の上位 ") + juce::String (static_cast<int> (paths->reflections.size())) + ui (" 本（全 ")
                        + juce::String (static_cast<int> (paths->audibleReflectionCount)) + ui (" 本）"),
                    second, juce::Justification::centredLeft, true);
    }

    // The field's lines (LF-Step 7c): a colour bar, the scale, the plane's
    // position and the frequency or the time; or why it is not drawn. The
    // text wraps onto the lines resized reserved for it.
    if (fieldLines > 0)
    {
        area.removeFromTop (fieldLines * legendLineHeight);
        const auto text = fieldLegendText();
        if (fieldIndex())
        {
            const auto bar = fieldLegendArea().removeFromTop (legendLineHeight).removeFromLeft (fieldColourBarWidth).toFloat().withSizeKeepingCentre (
                static_cast<float> (fieldColourBarWidth), 8.0f);
            const auto timeKind = processor.waveFieldView().kind == WaveFieldKind::time;
            constexpr int steps = 32;
            const auto stepWidth = bar.getWidth() / static_cast<float> (steps);
            for (auto step = 0; step < steps; ++step)
            {
                const auto t = (static_cast<double> (step) + 0.5) / steps;
                g.setColour (timeKind ? waveFieldSignedColour (2.0 * t - 1.0) : waveFieldLevelColour (t));
                g.fillRect (bar.getX() + stepWidth * static_cast<float> (step), bar.getY(), stepWidth + 0.5f, bar.getHeight());
            }
            g.setColour (theme::secondaryText);
            g.drawFittedText (text, fieldLegendTextArea(), juce::Justification::topLeft, fieldLines, 1.0f);
        }
        else
        {
            g.setColour (theme::warning);
            g.drawFittedText (text, fieldLegendArea(), juce::Justification::topLeft, fieldLines, 1.0f);
        }
    }

    // While the lines are faint, what they mean; else how to use the view.
    // Both wrap onto the lines resized reserved for them.
    const auto note = oldPathsNote();
    g.setColour (note.isNotEmpty() ? theme::warning : theme::secondaryText);
    g.drawFittedText (note.isNotEmpty() ? note : hintText(), area, juce::Justification::topLeft, textLines, 1.0f);
}

void RoomViewport::resized()
{
    auto area = getLocalBounds().reduced (8, 6);
    // The buttons' font (EditorLookAndFeel::getTextButtonFont).
    const juce::Font font (uiFont (theme::bodyFontHeight));
    const auto naturalWidth = [&] (const juce::TextButton& button) {
        return static_cast<int> (std::ceil (juce::GlyphArrangement::getStringWidth (font, button.getButtonText()))) + 20;
    };
    const std::array<juce::TextButton*, 4> viewButtons { &perspectiveButton, &topButton, &frontButton, &sideButton };
    const std::array<juce::TextButton*, roomViewLayerCount> layerButtons { &directButton, &earlyButton, &raysButton, &fieldButton };
    auto viewsWidth = 0;
    for (const auto* button : viewButtons)
        viewsWidth += naturalWidth (*button) + buttonGap;
    auto layersWidth = 0;
    for (const auto* button : layerButtons)
        layersWidth += naturalWidth (*button) + buttonGap;

    // The buttons at their natural widths, spread over the row's width.
    const auto placeRow = [&] (juce::Rectangle<int> row, auto buttons, int naturalTotal) {
        const auto extra = std::max (0, row.getWidth() - naturalTotal) / static_cast<int> (buttons.size());
        for (auto* button : buttons)
        {
            button->setBounds (row.removeFromLeft (naturalWidth (*button) + extra));
            row.removeFromLeft (buttonGap);
        }
    };
    if (viewsWidth + groupGap + layersWidth <= area.getWidth())
    {
        // One row: the views on the left, the layers on the right.
        auto bar = area.removeFromTop (buttonBarHeight);
        placeRow (bar.removeFromLeft (viewsWidth), viewButtons, viewsWidth);
        placeRow (bar.removeFromRight (layersWidth), layerButtons, layersWidth);
    }
    else
    {
        // Two rows, each over the whole width.
        placeRow (area.removeFromTop (buttonBarHeight).withTrimmedRight (-buttonGap), viewButtons, viewsWidth);
        area.removeFromTop (buttonGap);
        placeRow (area.removeFromTop (buttonBarHeight).withTrimmedRight (-buttonGap), layerButtons, layersWidth);
    }
    area.removeFromTop (6);

    // The legend: the materials, the reflections, and the hint or the note
    // on faint paths, on as many lines (up to 3) as the longest of them needs
    // at this width, so that the drawing does not move when a note shows.
    // The longest notes: every quality name (and Custom), with the longest
    // length as written (four characters, such as 9.99 s; the most is 10 s).
    std::vector<juce::String> texts { hintText(), otherSceneNote() };
    auto settings = processor.spaceSettings();
    settings.irLengthSeconds = 9.99;
    for (const auto quality : { SimulationQuality::draft, SimulationQuality::normal, SimulationQuality::high, SimulationQuality::ultra })
    {
        settings.quality = quality;
        settings.customRayCount.reset();
        settings.customMaxReflections.reset();
        texts.push_back (otherConditionsNote (settings));
        settings.customRayCount = 1u;
        texts.push_back (otherConditionsNote (settings));
    }
    const auto textFont = legendFont();
    const auto width = static_cast<float> (area.getWidth());
    textLines = maxLegendTextLines;
    for (auto lines = 1; lines < maxLegendTextLines; ++lines)
        if (std::all_of (texts.begin(), texts.end(), [&] (const juce::String& text) { return fitsInLines (textFont, text, width, lines); }))
        {
            textLines = lines;
            break;
        }
    // The field's lines while its layer is on: enough for its longest text
    // (every reason, and a frequency or a time with the widest numbers)
    // right of the colour bar, or across the line for a reason.
    fieldLines = 0;
    if (isLayerVisible (Layer::field))
    {
        std::vector<std::pair<juce::String, float>> fieldTexts;
        for (const auto absence : { WaveFieldAbsence::perspective, WaveFieldAbsence::dragging, WaveFieldAbsence::lowBandOff,
                                    WaveFieldAbsence::otherSettings, WaveFieldAbsence::waiting, WaveFieldAbsence::noField })
            fieldTexts.emplace_back (waveFieldAbsenceText (absence, nullptr), width);
        WaveDisplay leftOut (processor.spaceSettings());
        leftOut.report.outcome = WaveAcousticsOutcome::hybridFailed;
        WaveDisplay notComputed (processor.spaceSettings());
        notComputed.report.outcome = WaveAcousticsOutcome::overBudget;
        for (const auto* display : { &leftOut, &notComputed })
            fieldTexts.emplace_back (waveFieldAbsenceText (WaveFieldAbsence::noField, display), width);
        const auto barred = width - static_cast<float> (fieldColourBarWidth + 6);
        const WaveFieldSliceFrequency widest { 999.9, { { 99, 99, 99 }, { 99, 99, 99 } } };
        fieldTexts.emplace_back ("-400" + ui ("〜") + "-370 dB   z = 99.99 m   " + waveFieldFrequencyText (widest), barred);
        fieldTexts.emplace_back (waveFieldScaleText (WaveFieldSlices {}, WaveFieldKind::time, 0) + "   z = 99.99 m   t = " + waveFieldTimeText (0.2), barred);
        fieldLines = maxLegendTextLines;
        for (auto lines = 1; lines < maxLegendTextLines; ++lines)
            if (std::all_of (fieldTexts.begin(), fieldTexts.end(), [&] (const auto& entry) { return fitsInLines (textFont, entry.first, entry.second, lines); }))
            {
                fieldLines = lines;
                break;
            }
    }
    legendArea = area.removeFromBottom (legendLineHeight * (2 + fieldLines + textLines));
    area.removeFromBottom (4);
    drawing = area;
}

// ---- The pointer ----

std::optional<MovedObject> RoomViewport::objectAt (juce::Point<float> point) const
{
    const auto view = geometry();
    std::optional<MovedObject> nearest;
    auto nearestPixels = grabRadius;
    for (const auto object : { MovedObject::listener, MovedObject::source })
    {
        const auto pixels = toPoint (view.project (objectPosition (object))).getDistanceFrom (point);
        if (pixels <= nearestPixels)
        {
            nearestPixels = pixels;
            nearest = object;
        }
    }
    return nearest;
}

void RoomViewport::mouseMove (const juce::MouseEvent& event)
{
    const auto object = drawing.contains (event.getPosition()) ? objectAt (event.position) : std::nullopt;
    const auto face = object || ! drawing.contains (event.getPosition()) ? std::nullopt : geometry().pickFace (toScreen (event.position));
    if (object != hoveredObject || face != hoveredFace)
    {
        hoveredObject = object;
        hoveredFace = face;
        setMouseCursor (object ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void RoomViewport::mouseExit (const juce::MouseEvent&)
{
    if (hoveredObject || hoveredFace)
    {
        hoveredObject.reset();
        hoveredFace.reset();
        repaint();
    }
}

void RoomViewport::mouseDown (const juce::MouseEvent& event)
{
    // A move whose mouse-up never came ends here, so that the processor
    // does not stay in a drag.
    if (gesture == Gesture::moving)
        endMove();
    gesture = Gesture::none;
    if (! drawing.contains (event.getPosition()))
        return;
    if (event.mods.isPopupMenu())
    {
        if (const auto face = geometry().pickFace (toScreen (event.position)))
            openMaterialMenu (*face, event.getPosition());
        return;
    }
    if (const auto object = objectAt (event.position))
    {
        gesture = Gesture::moving;
        moved = *object;
        heightMode = currentView == RoomView::perspective && event.mods.isShiftDown();
        const auto anchor = objectPosition (moved);
        const auto grabbed = geometry().dragPoint (toScreen (event.position), anchor, heightMode);
        grabOffsetM = grabbed ? anchor - *grabbed : Vec3 {};
        processor.beginSpaceDrag();
        repaint();
        return;
    }
    gesture = Gesture::pressing;
    cameraAtPress = currentCamera;
}

void RoomViewport::moveObjectTo (juce::Point<float> point, bool height)
{
    const auto view = geometry();
    const auto anchor = objectPosition (moved);
    if (height != heightMode)
    {
        // Shift pressed or released: grab again on the other plane, where
        // the object is now.
        heightMode = height;
        const auto grabbed = view.dragPoint (toScreen (point), anchor, heightMode);
        grabOffsetM = grabbed ? anchor - *grabbed : Vec3 {};
        return;
    }
    const auto hit = view.dragPoint (toScreen (point), anchor, heightMode);
    if (! hit)
        return;
    auto settings = processor.spaceSettings();
    settings.scene = applyDragConstraints (settings.scene, moved, *hit + grabOffsetM);
    processor.dragSpaceSettings (settings);
    if (onSpaceChanged)
        onSpaceChanged();
    repaint();
}

void RoomViewport::mouseDrag (const juce::MouseEvent& event)
{
    switch (gesture)
    {
        case Gesture::moving:
            moveObjectTo (event.position, currentView == RoomView::perspective && event.mods.isShiftDown());
            return;
        case Gesture::pressing:
            if (event.getDistanceFromDragStart() <= static_cast<int> (clickSlop))
                return;
            gesture = Gesture::rotating;
            [[fallthrough]];
        case Gesture::rotating:
            if (currentView == RoomView::perspective)
            {
                auto camera = cameraAtPress;
                camera.azimuthDegrees -= degreesPerPixel * event.getDistanceFromDragStartX();
                camera.elevationDegrees += degreesPerPixel * event.getDistanceFromDragStartY();
                setCamera (camera);
            }
            return;
        case Gesture::none:
            return;
    }
}

void RoomViewport::endMove()
{
    gesture = Gesture::none;
    processor.endSpaceDrag();
    if (onSpaceChanged)
        onSpaceChanged();
    repaint();
}

void RoomViewport::mouseUp (const juce::MouseEvent& event)
{
    switch (gesture)
    {
        case Gesture::moving:
            endMove();
            return;
        case Gesture::pressing:
            gesture = Gesture::none;
            if (const auto face = geometry().pickFace (toScreen (event.position)))
                openMaterialMenu (*face, event.getPosition());
            return;
        case Gesture::rotating:
        case Gesture::none:
            gesture = Gesture::none;
            return;
    }
}

void RoomViewport::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    auto camera = currentCamera;
    camera.zoom *= std::pow (2.0, static_cast<double> (wheel.deltaY) * (wheel.isReversed ? -2.0 : 2.0));
    setCamera (camera);
}

void RoomViewport::openMaterialMenu (Face face, juce::Point<int> where)
{
    juce::PopupMenu menu;
    menu.addSectionHeader (faceName (face) + ui ("の材質"));
    if (materialItems)
        for (const auto& item : materialItems (face))
            menu.addItem (item.itemId, item.text, true, item.ticked);

    auto choose = [safe = juce::Component::SafePointer<RoomViewport> (this), face] (int itemId) {
        if (safe == nullptr || itemId == 0)
            return;
        if (safe->onMaterialChosen)
            safe->onMaterialChosen (face, itemId);
        safe->update();
    };
    if (menuPresenter)
    {
        menuPresenter (face, menu, std::move (choose));
        return;
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withTargetScreenArea (
                            juce::Rectangle<int> (1, 1).withPosition (localPointToGlobal (where))),
                        std::move (choose));
}

} // namespace spatial::plugin
