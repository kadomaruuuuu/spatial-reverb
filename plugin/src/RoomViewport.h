#pragma once

// The room view in the middle of the editor (docs/gui-design.md 3): the room
// in a perspective view or from the top, the front or the side, its faces
// tinted by material, the source, the listener and its orientation, and the
// paths the simulation computed (the direct sound, the strongest early
// reflections, sample rays). Dragging the source or the listener moves it
// within the constraints and asks for the IR as the drag goes
// (docs/threading-model.md 2); clicking a face chooses its material. From
// LF-Step 7c it also draws the low band's field (docs/gui-design.md 14): the
// slice through the listener in the top, front and side views. It only
// reads the simulation's results (SimulationManager::latestPaths,
// latestWaveDisplay).

#include "DisplayPaths.h"
#include "RoomViewGeometry.h"
#include "SimulationSettings.h"
#include "WaveFieldView.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

class RoomViewport final : public juce::Component
{
public:
    explicit RoomViewport (SpatialReverbProcessor& processor);
    // Ends a drag that is still going on (the editor closed during it), so
    // that its last position is requested with the chosen quality.
    ~RoomViewport() override;

    // ---- Wiring (set by the editor) ----

    // The space settings changed by a drag: the space panel shows them at
    // once.
    std::function<void()> onSpaceChanged;
    // One item of the material menu.
    struct MaterialItem
    {
        int itemId = 0;
        juce::String text;
        bool ticked = false;
    };
    // The material menu's items for a face: the same as the space panel's
    // material box.
    std::function<std::vector<MaterialItem> (Face)> materialItems;
    // An item of the material menu was chosen for the face.
    std::function<void (Face, int)> onMaterialChosen;
    // Shows the menu instead of juce::PopupMenu::showMenuAsync (for tests):
    // gets the face, the menu, and the function to call with the item
    // chosen (0: none).
    std::function<void (Face, const juce::PopupMenu&, std::function<void (int)>)> menuPresenter;

    // Reads the settings and the latest paths, and repaints when they
    // changed (the editor's 30 Hz timer).
    void update();

    // ---- The view ----

    void setView (RoomView view);
    [[nodiscard]] RoomView view() const noexcept { return currentView; }
    void setCamera (const ViewCamera& camera);
    [[nodiscard]] const ViewCamera& camera() const noexcept { return currentCamera; }

    enum class Layer : int
    {
        direct,
        early,
        rays,
        // The low band's field (LF-Step 7c).
        field
    };
    void setLayerVisible (Layer layer, bool visible);
    [[nodiscard]] bool isLayerVisible (Layer layer) const noexcept;

    // The view, the layers and the camera. Every change is kept by the
    // processor (saved in the state, Step 9); showState shows a kept one
    // (the editor calls it after a state was loaded).
    [[nodiscard]] RoomViewState state() const;
    void showState (const RoomViewState& state);

    // The geometry of the room as drawn now.
    [[nodiscard]] RoomViewGeometry geometry() const;
    // Where the room is drawn (below the buttons, above the legend).
    [[nodiscard]] juce::Rectangle<int> drawingArea() const noexcept { return drawing; }

    // The paths drawn, and whether they are drawn faintly: they were not
    // made with the settings the space is computed with now
    // (SpatialReverbProcessor::requestedSpaceSettings): another scene (a drag
    // request still being computed, an edit waiting for its request) or
    // other conditions (the drag's Draft paths after the pointer went up,
    // until the chosen quality's arrive).
    [[nodiscard]] std::shared_ptr<const DisplayPaths> shownPaths() const noexcept { return paths; }
    [[nodiscard]] PathsState pathsState() const;
    [[nodiscard]] bool pathsAreOld() const;
    // The legend's note on faint paths: which of the two they are (empty
    // when the paths are current).
    [[nodiscard]] juce::String oldPathsNote() const;
    // The note for paths of other conditions, made with these settings.
    [[nodiscard]] static juce::String otherConditionsNote (const SimulationSettings& madeWith);
    // How to use the view (the legend's last item while the paths are
    // current).
    [[nodiscard]] static juce::String hintText();

    // The legend's last item (the hint, or the note on faint paths): its
    // area, its font and the lines it may wrap onto (enough for the longest
    // hint or note at the view's width, up to maxLegendTextLines).
    [[nodiscard]] juce::Rectangle<int> legendTextArea() const noexcept;
    [[nodiscard]] static juce::Font legendFont();
    [[nodiscard]] int legendTextLines() const noexcept { return textLines; }
    static constexpr int maxLegendTextLines = 3;

    // A path as drawn: its screen points and colour.
    struct DrawnLine
    {
        std::vector<ScreenPoint> points;
        juce::Colour colour;
        float thickness = 1.0f;
    };
    // The lines of a layer, in drawing order (the strongest reflection
    // last), each point the projection of the path's point.
    [[nodiscard]] std::vector<DrawnLine> layerLines (Layer layer) const;

    // ---- The field (LF-Step 7c; docs/gui-design.md 14) ----

    // The display the field is drawn from (the latest), and why it is not
    // drawn now (none: drawn while the layer is on).
    [[nodiscard]] std::shared_ptr<const WaveDisplay> fieldDisplay() const noexcept { return fieldShown; }
    [[nodiscard]] WaveFieldAbsence fieldAbsence() const;
    // The frequency's or the frame's index drawn (the choices of
    // SpatialReverbProcessor::waveFieldView within the display's); empty
    // when nothing is drawn.
    [[nodiscard]] std::optional<std::size_t> fieldIndex() const;
    // The legend's lines of the field (shown while the layer is on): their
    // area (a colour bar on the left of the first while the field is
    // drawn), their number (enough for the longest text at the view's
    // width, up to maxLegendTextLines), and the text (the scale, the plane's
    // position and the frequency or the time; or why the field is not
    // drawn).
    [[nodiscard]] juce::Rectangle<int> fieldLegendArea() const noexcept;
    [[nodiscard]] int fieldLegendLines() const noexcept { return fieldLines; }
    [[nodiscard]] juce::String fieldLegendText() const;
    // Where the text goes in the field's legend: right of the colour bar.
    [[nodiscard]] juce::Rectangle<int> fieldLegendTextArea() const noexcept;
    static constexpr int fieldColourBarWidth = 64;
    // The room's section in the plane, on the screen: where the field is
    // drawn (empty when it is not).
    [[nodiscard]] juce::Rectangle<float> fieldArea() const;

    // The colour of a material's faces, and of an early reflection by order.
    [[nodiscard]] static juce::Colour materialColour (const AcousticMaterial& material);
    [[nodiscard]] static juce::Colour orderColour (int order);
    static const juce::Colour sourceColour;
    static const juce::Colour listenerColour;
    static const juce::Colour directColour;
    static const juce::Colour rayColour;

    // For tests: the buttons.
    [[nodiscard]] juce::Button& viewButton (RoomView view) noexcept;
    [[nodiscard]] juce::Button& layerButton (Layer layer) noexcept;
    // The object under a point, if any (within the icons' radius).
    [[nodiscard]] std::optional<MovedObject> objectAt (juce::Point<float> point) const;
    // Opens the material menu of a face.
    void openMaterialMenu (Face face, juce::Point<int> where);

    // juce::Component
    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent& event) override;
    void mouseExit (const juce::MouseEvent& event) override;
    void mouseDown (const juce::MouseEvent& event) override;
    void mouseDrag (const juce::MouseEvent& event) override;
    void mouseUp (const juce::MouseEvent& event) override;
    void mouseWheelMove (const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

    // The icons' radius, and how far from an icon a press still grabs it.
    static constexpr float iconRadius = 7.0f;
    static constexpr float grabRadius = 12.0f;
    // Pixels the pointer moves before a press on empty space turns into a
    // rotation (the perspective view) and stops being a click.
    static constexpr float clickSlop = 3.0f;
    // Degrees the perspective view turns per pixel of a drag.
    static constexpr double degreesPerPixel = 0.4;

private:
    enum class Gesture
    {
        none,
        moving,
        pressing,
        rotating
    };

    void paintFaces (juce::Graphics& g, const RoomViewGeometry& view) const;
    void paintEdges (juce::Graphics& g, const RoomViewGeometry& view) const;
    void paintField (juce::Graphics& g, const RoomViewGeometry& view) const;
    // The corners of the room's section in the slice's plane, on the screen.
    [[nodiscard]] std::array<juce::Point<float>, 4> fieldCorners (const RoomViewGeometry& view, const WaveFieldSlice& slice) const;
    void paintGrid (juce::Graphics& g, const RoomViewGeometry& view) const;
    void paintPaths (juce::Graphics& g) const;
    void paintObjects (juce::Graphics& g, const RoomViewGeometry& view) const;
    void paintAxes (juce::Graphics& g, const RoomViewGeometry& view) const;
    void paintLegend (juce::Graphics& g) const;
    void moveObjectTo (juce::Point<float> point, bool height);
    void endMove();
    void updateButtons();
    [[nodiscard]] Vec3 objectPosition (MovedObject object) const;
    [[nodiscard]] float pathAlpha() const;

    SpatialReverbProcessor& processor;

    void keepState();

    RoomView currentView = RoomView::perspective;
    ViewCamera currentCamera;
    std::array<bool, roomViewLayerCount> layers { true, true, false, false };

    juce::TextButton perspectiveButton;
    juce::TextButton topButton;
    juce::TextButton frontButton;
    juce::TextButton sideButton;
    juce::TextButton directButton;
    juce::TextButton earlyButton;
    juce::TextButton raysButton;
    juce::TextButton fieldButton;

    juce::Rectangle<int> drawing;
    juce::Rectangle<int> legendArea;
    // Lines of the hint or note at the bottom of the legend, and of the
    // field's text (0 while its layer is off).
    int textLines = 1;
    int fieldLines = 0;

    // What was drawn last (update compares).
    std::shared_ptr<const DisplayPaths> paths;
    std::optional<SimulationSettings> drawnSpace;
    std::shared_ptr<const WaveDisplay> fieldShown;
    WaveFieldViewState drawnFieldView;
    WaveFieldAbsence drawnFieldAbsence = WaveFieldAbsence::none;
    // The image of the field drawn last, and what it was made from.
    struct FieldImageKey
    {
        const WaveFieldSlices* slices = nullptr;
        std::size_t slice = 0;
        WaveFieldKind kind = WaveFieldKind::level;
        std::size_t index = 0;
        bool operator== (const FieldImageKey&) const = default;
    };
    mutable juce::Image fieldImage;
    mutable std::optional<FieldImageKey> fieldImageKey;

    // The pointer.
    Gesture gesture = Gesture::none;
    MovedObject moved = MovedObject::source;
    bool heightMode = false;
    // The object's position minus the point the pointer grabbed (on the
    // drag plane), so that the object does not jump to the pointer.
    Vec3 grabOffsetM;
    ViewCamera cameraAtPress;
    std::optional<Face> hoveredFace;
    std::optional<MovedObject> hoveredObject;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RoomViewport)
};

} // namespace spatial::plugin
