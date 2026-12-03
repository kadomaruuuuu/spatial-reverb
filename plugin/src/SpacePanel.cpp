#include "SpacePanel.h"

#include "EditorTheme.h"
#include "PluginProcessor.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/IrTimeFrame.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace spatial::plugin
{

namespace
{
constexpr int rowHeight = 24;
constexpr int rowGap = 2;
constexpr int headingHeight = 24;
constexpr int sidePadding = 10;
constexpr int nameWidth = 92;
constexpr int valueBoxWidth = 76;

// The largest seed the panel offers (the seed is a 64-bit number; the
// panel's slider works in doubles, which hold whole numbers exactly only up
// to 2^53).
constexpr double maxSeed = 2147483647.0;

constexpr std::array<const char*, materialBandCount> bandNames { "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz", "8 kHz" };

std::array<AcousticMaterial, faceCount> materialsOf (const RoomModel& room)
{
    std::array<AcousticMaterial, faceCount> result;
    for (const auto face : allFaces)
        result[faceIndex (face)] = room.material (face);
    return result;
}

int presetItemId (std::size_t index)
{
    return static_cast<int> (index) + 1;
}

bool isCustom (const AcousticMaterial& material)
{
    return material.id == customMaterialId;
}
} // namespace

juce::String faceName (Face face)
{
    switch (face)
    {
        case Face::left:
            return ui ("左の壁");
        case Face::right:
            return ui ("右の壁");
        case Face::front:
            return ui ("前の壁");
        case Face::back:
            return ui ("後ろの壁");
        case Face::floor:
            return ui ("床");
        case Face::ceiling:
            return ui ("天井");
    }
    return {};
}

// ---- NumberRow ----

NumberRow::NumberRow (const juce::String& name, const juce::String& unit, const juce::String& componentId, int decimals)
{
    setComponentID (componentId);
    label.setText (name, juce::dontSendNotification);
    label.setFont (uiFont (theme::bodyFontHeight));
    label.setColour (juce::Label::textColourId, theme::secondaryText);
    label.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (label);

    slider.setComponentID (componentId);
    slider.setSliderStyle (juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle (juce::Slider::TextBoxRight, false, valueBoxWidth, rowHeight - 4);
    slider.setNumDecimalPlacesToDisplay (decimals);
    if (unit.isNotEmpty())
        slider.setTextValueSuffix (" " + unit);
    slider.onValueChange = [this] {
        if (onEdit)
            onEdit (slider.getValue());
    };
    addAndMakeVisible (slider);
}

void NumberRow::setValueQuietly (double newValue)
{
    slider.setValue (newValue, juce::dontSendNotification);
}

void NumberRow::resized()
{
    auto area = getLocalBounds();
    label.setBounds (area.removeFromLeft (nameWidth));
    slider.setBounds (area);
}

// ---- AbsorptionBars ----

void AbsorptionBars::setMaterial (const AcousticMaterial& material)
{
    absorption = material.absorption;
    repaint();
}

void AbsorptionBars::paint (juce::Graphics& g)
{
    // One bar per band, height = the absorption coefficient (0 to 1).
    const auto area = getLocalBounds().toFloat().reduced (1.0f, 3.0f);
    g.setColour (theme::field);
    g.fillRect (area);
    const auto barWidth = area.getWidth() / static_cast<float> (materialBandCount);
    g.setColour (theme::accent.withAlpha (0.8f));
    for (std::size_t band = 0; band < materialBandCount; ++band)
    {
        const auto value = static_cast<float> (juce::jlimit (0.0, 1.0, absorption[band]));
        const auto barHeight = value * area.getHeight();
        g.fillRect (area.getX() + barWidth * static_cast<float> (band) + 0.5f, area.getBottom() - barHeight, barWidth - 1.0f, barHeight);
    }
}

// ---- SpacePanel ----

SpacePanel::SpacePanel (SpatialReverbProcessor& processorIn)
    : processor (processorIn)
{
    using Dimensions = RoomModel;
    const auto metres = ui ("m");

    width = &addRow (ui ("幅 (x)"), metres, "room_width", 2, [] (SimulationSettings& s, double v) {
        auto size = s.scene.room.dimensions();
        size.widthM = v;
        s.scene.room = RoomModel (size, materialsOf (s.scene.room));
    });
    depth = &addRow (ui ("奥行き (y)"), metres, "room_depth", 2, [] (SimulationSettings& s, double v) {
        auto size = s.scene.room.dimensions();
        size.depthM = v;
        s.scene.room = RoomModel (size, materialsOf (s.scene.room));
    });
    height = &addRow (ui ("高さ (z)"), metres, "room_height", 2, [] (SimulationSettings& s, double v) {
        auto size = s.scene.room.dimensions();
        size.heightM = v;
        s.scene.room = RoomModel (size, materialsOf (s.scene.room));
    });
    for (auto* row : { width, depth })
    {
        row->slider.setRange (Dimensions::minWidthM, Dimensions::maxWidthM, 0.01);
        row->slider.setSkewFactorFromMidPoint (10.0);
    }
    height->slider.setRange (Dimensions::minHeightM, Dimensions::maxHeightM, 0.01);
    height->slider.setSkewFactorFromMidPoint (6.0);

    const std::array<const char*, 3> axes { "x", "y", "z" };
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto setter = [axis] (Vec3& point, double v) {
            (axis == 0 ? point.x : axis == 1 ? point.y : point.z) = v;
        };
        source[axis] = &addRow (juce::String (axes[axis]), metres, juce::String ("source_") + axes[axis], 2,
                                [setter] (SimulationSettings& s, double v) { setter (s.scene.source.positionM, v); }, MovedObject::source);
        listener[axis] = &addRow (juce::String (axes[axis]), metres, juce::String ("listener_") + axes[axis], 2,
                                  [setter] (SimulationSettings& s, double v) { setter (s.scene.listener.positionM, v); }, MovedObject::listener);
    }
    yaw = &addRow (ui ("向き（方位）"), ui ("°"), "listener_yaw", 1,
                   [] (SimulationSettings& s, double v) { s.scene.listener.orientation.yawDegrees = v; }, MovedObject::listener);
    yaw->slider.setRange (-180.0, 180.0, 0.1);
    pitch = &addRow (ui ("向き（仰角）"), ui ("°"), "listener_pitch", 1,
                     [] (SimulationSettings& s, double v) { s.scene.listener.orientation.pitchDegrees = v; }, MovedObject::listener);
    pitch->slider.setRange (-90.0, 90.0, 0.1);

    for (const auto face : allFaces)
    {
        auto entry = std::make_unique<MaterialRow>();
        entry->face = face;
        entry->label.setText (faceName (face), juce::dontSendNotification);
        entry->label.setFont (uiFont (theme::bodyFontHeight));
        entry->label.setColour (juce::Label::textColourId, theme::secondaryText);
        addAndMakeVisible (entry->label);

        auto& box = entry->box;
        box.setComponentID ("material_" + juce::String (static_cast<int> (faceIndex (face))));
        const auto presets = presetMaterials();
        for (std::size_t index = 0; index < presets.size(); ++index)
            box.addItem (juce::String (presets[index].name), presetItemId (index));
        box.addSeparator();
        box.addItem (ui ("カスタム"), customMaterialItemId);
        box.onChange = [this, face, &box] { chooseMaterial (face, box.getSelectedId()); };
        addAndMakeVisible (box);

        entry->bars.setTooltip (ui ("吸音係数（125 Hz〜8 kHz）"));
        addAndMakeVisible (entry->bars);

        entry->edit.setButtonText (ui ("編集"));
        entry->edit.setComponentID ("material_edit_" + juce::String (static_cast<int> (faceIndex (face))));
        entry->edit.setClickingTogglesState (false);
        entry->edit.setTooltip (ui ("この面の吸音係数と散乱係数を数値で編集します（カスタムの材質になります）"));
        entry->edit.onClick = [this, face] { toggleCustomEditor (face); };
        addAndMakeVisible (entry->edit);

        materials[faceIndex (face)] = std::move (entry);
    }

    for (std::size_t band = 0; band < materialBandCount; ++band)
    {
        absorption[band] = &addRow (ui ("吸音 ") + bandNames[band], {}, "absorption_" + juce::String (static_cast<int> (band)), 2,
                                    [this, band] (SimulationSettings& s, double v) {
                                        if (! editedFace)
                                            return;
                                        const auto& current = s.scene.room.material (*editedFace);
                                        auto values = current.absorption;
                                        values[band] = v;
                                        s.scene.room.setMaterial (*editedFace, makeCustomMaterial (current.name, values, current.scattering));
                                    });
        absorption[band]->slider.setRange (0.0, 1.0, 0.01);
    }
    scattering = &addRow (ui ("散乱係数"), {}, "scattering", 2, [this] (SimulationSettings& s, double v) {
        if (! editedFace)
            return;
        const auto& current = s.scene.room.material (*editedFace);
        s.scene.room.setMaterial (*editedFace, makeCustomMaterial (current.name, current.absorption, v));
    });
    scattering->slider.setRange (0.0, 1.0, 0.01);

    temperature = &addRow (ui ("気温"), ui ("℃"), "temperature", 1, [] (SimulationSettings& s, double v) {
        s.scene.medium = Medium (v, s.scene.medium.relativeHumidityPercent());
    });
    temperature->slider.setRange (Medium::minTemperatureC, Medium::maxTemperatureC, 0.1);
    humidity = &addRow (ui ("相対湿度"), "%", "humidity", 0, [] (SimulationSettings& s, double v) {
        s.scene.medium = Medium (s.scene.medium.temperatureC(), v);
    });
    humidity->slider.setRange (Medium::minRelativeHumidityPercent, Medium::maxRelativeHumidityPercent, 1.0);

    rayCount = &addRow (ui ("レイ数"), ui ("本"), "ray_count", 0, [] (SimulationSettings& s, double v) {
        s.customRayCount = static_cast<std::uint64_t> (std::llround (v));
    });
    rayCount->slider.setRange (static_cast<double> (RayTracingSettings::minRayCount), static_cast<double> (RayTracingSettings::maxRayCount), 1.0);
    rayCount->slider.setSkewFactorFromMidPoint (16384.0);
    maxReflections = &addRow (ui ("最大反射回数"), ui ("回"), "max_reflections", 0, [] (SimulationSettings& s, double v) {
        s.customMaxReflections = static_cast<int> (std::lround (v));
    });
    maxReflections->slider.setRange (RayTracingSettings::minMaxReflections, RayTracingSettings::maxMaxReflections, 1.0);
    maxReflections->slider.setSkewFactorFromMidPoint (2048.0);
    receiverRadius = &addRow (ui ("受音球の半径"), metres, "receiver_radius", 2,
                              [] (SimulationSettings& s, double v) { s.receiverRadiusM = v; });
    receiverRadius->slider.setRange (RayTracingSettings::minReceiverRadiusM, RayTracingSettings::maxReceiverRadiusM, 0.01);

    // The slider works on log10 of the threshold.
    energyThreshold = &addRow (ui ("エネルギー閾値"), {}, "energy_threshold", 1,
                               [] (SimulationSettings& s, double v) { s.energyThreshold = std::pow (10.0, v); });
    energyThreshold->slider.setRange (-12.0, 0.0, 0.1);
    energyThreshold->slider.textFromValueFunction = [] (double exponent) { return juce::String (std::pow (10.0, exponent), 1, true); };
    energyThreshold->slider.valueFromTextFunction = [] (const juce::String& text) {
        const auto value = text.getDoubleValue();
        return value > 0.0 ? juce::jlimit (-12.0, 0.0, std::log10 (value)) : -12.0;
    };

    seed = &addRow (ui ("乱数シード"), {}, "seed", 0, [] (SimulationSettings& s, double v) {
        s.seed = static_cast<std::uint64_t> (std::llround (v));
    });
    seed->slider.setSliderStyle (juce::Slider::IncDecButtons);
    seed->slider.setRange (0.0, maxSeed, 1.0);
    imageSourceOrder = &addRow (ui ("ISM の次数"), {}, "ism_order", 0, [] (SimulationSettings& s, double v) {
        s.imageSourceOrder = static_cast<int> (std::lround (v));
    });
    imageSourceOrder->slider.setSliderStyle (juce::Slider::IncDecButtons);
    imageSourceOrder->slider.setRange (ImageSourceSettings::minOrder, ImageSourceSettings::maxOrderLimit, 1.0);
    irLength = &addRow (ui ("IR の長さ"), ui ("秒"), "ir_length", 2, [] (SimulationSettings& s, double v) { s.irLengthSeconds = v; });
    irLength->slider.setRange (IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds, 0.01);
    irLength->slider.setSkewFactorFromMidPoint (2.0);
    separation = &addRow (ui ("分離度 k"), {}, "stereo_separation", 2, [] (SimulationSettings& s, double v) { s.stereoSeparation = v; });
    separation->slider.setRange (0.0, 1.0, 0.01);
    separation->slider.setTooltip (ui ("スピーカー用の左右の分け方 k。0 で左右が同じになり、1 で真横から来る音が片側だけになります"));
    separationNote.setText (ui ("分離度はスピーカーのときだけ使います"), juce::dontSendNotification);
    separationNote.setFont (uiFont (theme::smallFontHeight));
    separationNote.setColour (juce::Label::textColourId, theme::secondaryText);
    addAndMakeVisible (separationNote);

    refresh();
}

SpacePanel::~SpacePanel() = default;

NumberRow& SpacePanel::addRow (const juce::String& name, const juce::String& unit, const juce::String& componentId, int decimals,
                               std::function<void (SimulationSettings&, double)> apply, MovedObject moved)
{
    auto row = std::make_unique<NumberRow> (name, unit, componentId, decimals);
    row->onEdit = [this, change = std::move (apply), moved] (double value) {
        edit ([&] (SimulationSettings& settings) { change (settings, value); }, moved);
    };
    addAndMakeVisible (*row);
    rows.push_back (std::move (row));
    return *rows.back();
}

void SpacePanel::edit (const std::function<void (SimulationSettings&)>& change, MovedObject moved)
{
    auto settings = processor.spaceSettings();
    change (settings);
    // A number typed in or set by a slider has no path: the edited object
    // goes to the nearest allowed place (acoustic-model.md 1.1).
    settings.scene = applyPositionConstraints (settings.scene, moved);
    processor.editSpaceSettings (settings);
    refresh();
}

void SpacePanel::chooseMaterial (Face face, int itemId)
{
    const auto current = processor.spaceSettings().scene.room.material (face);
    if (itemId == customMaterialItemId)
    {
        if (! isCustom (current))
            edit ([&] (SimulationSettings& s) { s.scene.room.setMaterial (face, makeCustomMaterial (current.name, current.absorption, current.scattering)); },
                  MovedObject::source);
        editedFace = face;
        resized();
        if (onHeightChanged)
            onHeightChanged();
        refresh();
        return;
    }

    const auto presets = presetMaterials();
    const auto index = static_cast<std::size_t> (itemId - 1);
    if (itemId < 1 || index >= presets.size())
        return;
    if (! isCustom (current) && current.id == presets[index].id)
        return;
    edit ([&] (SimulationSettings& s) { s.scene.room.setMaterial (face, presets[index]); }, MovedObject::source);
}

void SpacePanel::toggleCustomEditor (Face face)
{
    editedFace = editedFace == face ? std::nullopt : std::optional<Face> (face);
    resized();
    if (onHeightChanged)
        onHeightChanged();
    refresh();
}

void SpacePanel::refresh()
{
    const auto& settings = processor.spaceSettings();
    const auto& scene = settings.scene;
    const auto size = scene.room.dimensions();

    width->setValueQuietly (size.widthM);
    depth->setValueQuietly (size.depthM);
    height->setValueQuietly (size.heightM);

    // The positions can go from 0.1 m to 0.1 m short of each face.
    const std::array<double, 3> extent { size.widthM, size.depthM, size.heightM };
    const std::array<double, 3> sourcePoint { scene.source.positionM.x, scene.source.positionM.y, scene.source.positionM.z };
    const std::array<double, 3> listenerPoint { scene.listener.positionM.x, scene.listener.positionM.y, scene.listener.positionM.z };
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        for (auto* row : { source[axis], listener[axis] })
            row->slider.setRange (minDistanceFromFaceM, extent[axis] - minDistanceFromFaceM, 0.01);
        source[axis]->setValueQuietly (sourcePoint[axis]);
        listener[axis]->setValueQuietly (listenerPoint[axis]);
    }
    yaw->setValueQuietly (scene.listener.orientation.yawDegrees);
    pitch->setValueQuietly (scene.listener.orientation.pitchDegrees);

    const auto presets = presetMaterials();
    for (const auto face : allFaces)
    {
        auto& entry = *materials[faceIndex (face)];
        const auto& material = scene.room.material (face);
        auto itemId = customMaterialItemId;
        if (! isCustom (material))
            for (std::size_t index = 0; index < presets.size(); ++index)
                if (presets[index].id == material.id)
                    itemId = presetItemId (index);
        const auto customText = isCustom (material) && ! material.name.empty() ? ui ("カスタム（") + juce::String (material.name) + ui ("）")
                                                                               : ui ("カスタム");
        entry.box.changeItemText (customMaterialItemId, customText);
        entry.box.setSelectedId (itemId, juce::dontSendNotification);
        if (itemId == customMaterialItemId)
            entry.box.setText (customText, juce::dontSendNotification);
        entry.bars.setMaterial (material);
        entry.edit.setToggleState (editedFace == face, juce::dontSendNotification);
    }

    for (auto* row : absorption)
        row->setVisible (editedFace.has_value());
    scattering->setVisible (editedFace.has_value());
    if (editedFace)
    {
        const auto& material = scene.room.material (*editedFace);
        for (std::size_t band = 0; band < materialBandCount; ++band)
            absorption[band]->setValueQuietly (material.absorption[band]);
        scattering->setValueQuietly (material.scattering);
    }

    temperature->setValueQuietly (scene.medium.temperatureC());
    humidity->setValueQuietly (scene.medium.relativeHumidityPercent());

    const auto counts = effectiveRayCounts (settings);
    rayCount->setValueQuietly (static_cast<double> (counts.rayCount));
    maxReflections->setValueQuietly (counts.maxReflections);
    receiverRadius->setValueQuietly (settings.receiverRadiusM);
    energyThreshold->setValueQuietly (settings.energyThreshold > 0.0 ? std::log10 (settings.energyThreshold) : -12.0);
    seed->setValueQuietly (static_cast<double> (std::min<std::uint64_t> (settings.seed, static_cast<std::uint64_t> (maxSeed))));
    imageSourceOrder->setValueQuietly (settings.imageSourceOrder);
    irLength->setValueQuietly (settings.irLengthSeconds);
    separation->setValueQuietly (settings.stereoSeparation);
    const auto speakers = settings.playback == PlaybackMode::speakers;
    separation->setEnabled (speakers);
    separationNote.setVisible (! speakers);
}

NumberRow* SpacePanel::row (const juce::String& componentId) const
{
    for (const auto& entry : rows)
        if (entry->getComponentID() == componentId)
            return entry.get();
    return nullptr;
}

juce::ComboBox* SpacePanel::materialBox (Face face) const
{
    return &materials[faceIndex (face)]->box;
}

juce::Button* SpacePanel::customEditButton (Face face) const
{
    return &materials[faceIndex (face)]->edit;
}

int SpacePanel::preferredHeight() const
{
    int total = 0;
    const_cast<SpacePanel*> (this)->layoutRows (false, total);
    return total;
}

void SpacePanel::layoutRows (bool apply, int& total) const
{
    auto* self = const_cast<SpacePanel*> (this);
    const auto rowWidth = std::max (100, getWidth() - 2 * sidePadding);
    auto y = 4;
    std::vector<Heading> newHeadings;

    const auto heading = [&] (const juce::String& text) {
        newHeadings.push_back ({ text, y });
        y += headingHeight;
    };
    const auto place = [&] (juce::Component& component) {
        if (apply)
            component.setBounds (sidePadding, y, rowWidth, rowHeight);
        y += rowHeight + rowGap;
    };

    heading (ui ("部屋"));
    place (*width);
    place (*depth);
    place (*height);
    heading (ui ("音源の位置"));
    for (auto* row : source)
        place (*row);
    heading (ui ("聴取者の位置と向き"));
    for (auto* row : listener)
        place (*row);
    place (*yaw);
    place (*pitch);

    heading (ui ("材質"));
    for (const auto face : allFaces)
    {
        auto& entry = *materials[faceIndex (face)];
        if (apply)
        {
            auto area = juce::Rectangle<int> (sidePadding, y, rowWidth, rowHeight);
            entry.label.setBounds (area.removeFromLeft (64));
            entry.edit.setBounds (area.removeFromRight (44).reduced (0, 1));
            area.removeFromRight (4);
            entry.bars.setBounds (area.removeFromRight (40));
            area.removeFromRight (4);
            entry.box.setBounds (area);
        }
        y += rowHeight + rowGap;
    }
    if (editedFace)
    {
        heading (ui ("材質の編集: ") + faceName (*editedFace));
        for (auto* row : absorption)
            place (*row);
        place (*scattering);
    }

    heading (ui ("空気"));
    place (*temperature);
    place (*humidity);

    heading (ui ("計算の詳細"));
    for (auto* row : { rayCount, maxReflections, receiverRadius, energyThreshold, seed, imageSourceOrder, irLength, separation })
        place (*row);
    if (apply)
        self->separationNote.setBounds (sidePadding + nameWidth, y - rowGap, rowWidth - nameWidth, 16);
    y += 18;

    total = y + 4;
    if (apply)
        headings = std::move (newHeadings);
}

void SpacePanel::paint (juce::Graphics& g)
{
    g.setFont (uiFont (theme::headingFontHeight, juce::Font::bold));
    for (const auto& entry : headings)
    {
        g.setColour (theme::primaryText.withAlpha (0.85f));
        g.drawText (entry.text, sidePadding, entry.y + 4, getWidth() - 2 * sidePadding, headingHeight - 6, juce::Justification::bottomLeft);
        g.setColour (theme::panelBorder);
        g.drawHorizontalLine (entry.y + headingHeight - 1, static_cast<float> (sidePadding), static_cast<float> (getWidth() - sidePadding));
    }
}

void SpacePanel::resized()
{
    int total = 0;
    layoutRows (true, total);
    repaint();
}

} // namespace spatial::plugin
