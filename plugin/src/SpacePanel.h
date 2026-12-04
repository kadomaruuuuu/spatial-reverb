#pragma once

// The space settings panel and the detail settings (docs/gui-design.md 4 and
// 6): numbers by slider or typed in, with their units, the materials of the
// six faces, and the simulation details. Every edit goes to the processor,
// which requests it 250 ms after the last edit (docs/threading-model.md 2).
// The panel then shows the settings as the processor keeps them, so a
// position moved by the constraints (acoustic-model.md 1.1) shows where it
// went.

#include "SimulationSettings.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace spatial::plugin
{

class SpatialReverbProcessor;

// A name, a slider and its value box with the unit.
class NumberRow final : public juce::Component
{
public:
    NumberRow (const juce::String& name, const juce::String& unit, const juce::String& componentId, int decimals);

    // Called when the user changes the value (not by setValueQuietly).
    std::function<void (double)> onEdit;

    void setValueQuietly (double value);
    [[nodiscard]] double value() const { return slider.getValue(); }

    void resized() override;

    juce::Label label;
    juce::Slider slider;
};

// The absorption coefficients of a material as 7 small bars.
class AbsorptionBars final : public juce::Component,
                             public juce::SettableTooltipClient
{
public:
    void setMaterial (const AcousticMaterial& material);
    void paint (juce::Graphics& g) override;

private:
    MaterialBands absorption {};
};

class SpacePanel final : public juce::Component
{
public:
    explicit SpacePanel (SpatialReverbProcessor& processor);
    ~SpacePanel() override;

    // Shows the processor's current settings.
    void refresh();

    // Called when preferredHeight changed (the material editor opened or
    // closed).
    std::function<void()> onHeightChanged;

    // The height the panel needs at its width.
    [[nodiscard]] int preferredHeight() const;

    void paint (juce::Graphics& g) override;
    void resized() override;

    // For tests: the rows and boxes by component ID.
    [[nodiscard]] NumberRow* row (const juce::String& componentId) const;
    [[nodiscard]] juce::ComboBox* materialBox (Face face) const;
    [[nodiscard]] juce::Button* customEditButton (Face face) const;
    [[nodiscard]] bool customEditorVisible() const noexcept { return editedFace.has_value(); }

    // The ID of the "custom" item of the material boxes.
    static constexpr int customMaterialItemId = 100;

    // Chooses an item of a face's material box (also from the room view's
    // menu): a preset, or the custom material, whose editor then opens.
    void chooseMaterial (Face face, int itemId);

private:
    struct MaterialRow
    {
        Face face = Face::left;
        juce::Label label;
        juce::ComboBox box;
        AbsorptionBars bars;
        juce::TextButton edit;
    };

    struct Heading
    {
        juce::String text;
        int y = 0;
    };

    NumberRow& addRow (const juce::String& name, const juce::String& unit, const juce::String& componentId, int decimals,
                       std::function<void (SimulationSettings&, double)> apply, MovedObject moved = MovedObject::source);
    void edit (const std::function<void (SimulationSettings&)>& change, MovedObject moved);
    void toggleCustomEditor (Face face);
    void layoutRows (bool apply, int& height) const;

    SpatialReverbProcessor& processor;

    std::vector<std::unique_ptr<NumberRow>> rows;
    NumberRow* width = nullptr;
    NumberRow* depth = nullptr;
    NumberRow* height = nullptr;
    std::array<NumberRow*, 3> source {};
    std::array<NumberRow*, 3> listener {};
    NumberRow* yaw = nullptr;
    NumberRow* pitch = nullptr;
    NumberRow* temperature = nullptr;
    NumberRow* humidity = nullptr;
    std::array<std::unique_ptr<MaterialRow>, faceCount> materials;
    std::array<NumberRow*, materialBandCount> absorption {};
    NumberRow* scattering = nullptr;
    NumberRow* rayCount = nullptr;
    NumberRow* maxReflections = nullptr;
    NumberRow* receiverRadius = nullptr;
    NumberRow* energyThreshold = nullptr;
    NumberRow* seed = nullptr;
    NumberRow* imageSourceOrder = nullptr;
    NumberRow* irLength = nullptr;
    NumberRow* separation = nullptr;
    juce::Label separationNote;

    // The face whose material is open for editing.
    std::optional<Face> editedFace;
    mutable std::vector<Heading> headings;
};

// The Japanese name of a face ("左の壁", "床", ...).
[[nodiscard]] juce::String faceName (Face face);

} // namespace spatial::plugin
