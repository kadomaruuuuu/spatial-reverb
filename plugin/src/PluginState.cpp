#include "PluginState.h"

#include "SpaceState.h"

#include <array>
#include <charconv>
#include <cmath>

namespace spatial::plugin
{

namespace
{
constexpr const char* spaceTag = "Space";
constexpr const char* presetTag = "Preset";
constexpr const char* roomViewTag = "RoomView";

constexpr std::array<const char*, 4> viewNames { "perspective", "top", "front", "side" };
// "field": the low band's field (LF-Step 7c); a state saved before it has
// no attribute and keeps the layer off.
constexpr std::array<const char*, roomViewLayerCount> layerNames { "direct", "early", "rays", "field" };

// The shortest text that reads back to the same double (XmlElement's own
// double attributes keep fewer digits).
juce::String exactText (double value)
{
    std::array<char, 32> buffer {};
    const auto result = std::to_chars (buffer.data(), buffer.data() + buffer.size(), value);
    return juce::String (buffer.data(), static_cast<std::size_t> (result.ptr - buffer.data()));
}

double finiteAttribute (const juce::XmlElement& element, const char* name, double fallback)
{
    const auto value = element.getDoubleAttribute (name, fallback);
    return std::isfinite (value) ? value : fallback;
}

RoomViewState readRoomView (const juce::XmlElement* element)
{
    RoomViewState state;
    if (element == nullptr)
        return state;
    const auto view = element->getStringAttribute ("view");
    for (std::size_t index = 0; index < viewNames.size(); ++index)
        if (view == viewNames[index])
            state.view = static_cast<RoomView> (index);
    for (std::size_t index = 0; index < layerNames.size(); ++index)
        state.layers[index] = element->getBoolAttribute (layerNames[index], state.layers[index]);
    state.camera.azimuthDegrees = finiteAttribute (*element, "azimuthDegrees", state.camera.azimuthDegrees);
    state.camera.elevationDegrees = finiteAttribute (*element, "elevationDegrees", state.camera.elevationDegrees);
    state.camera.zoom = finiteAttribute (*element, "zoom", state.camera.zoom);
    state.camera = state.camera.limited();
    return state;
}
} // namespace

SavedState defaultSavedState()
{
    return { defaultSimulationSettings(), defaultSpacePresetName, {}, false, {} };
}

std::unique_ptr<juce::XmlElement> makeStateXml (const juce::ValueTree& parameters, const SavedState& state)
{
    auto root = std::make_unique<juce::XmlElement> (stateTag);
    root->setAttribute ("version", stateVersion);

    if (auto parametersXml = parameters.createXml())
        root->addChildElement (parametersXml.release());

    root->createNewChildElement (spaceTag)->addTextElement (writeSettingsJson (state.settings));

    auto* preset = root->createNewChildElement (presetTag);
    preset->setAttribute ("name", state.presetName);
    preset->setAttribute ("file", state.presetFileName);
    preset->setAttribute ("modified", state.presetModified);

    auto* roomView = root->createNewChildElement (roomViewTag);
    roomView->setAttribute ("view", viewNames[static_cast<std::size_t> (state.roomView.view)]);
    for (std::size_t index = 0; index < layerNames.size(); ++index)
        roomView->setAttribute (layerNames[index], state.roomView.layers[index]);
    roomView->setAttribute ("azimuthDegrees", exactText (state.roomView.camera.azimuthDegrees));
    roomView->setAttribute ("elevationDegrees", exactText (state.roomView.camera.elevationDegrees));
    roomView->setAttribute ("zoom", exactText (state.roomView.camera.zoom));
    return root;
}

std::optional<LoadedState> readStateXml (const juce::XmlElement& xml, const juce::Identifier& parametersType)
{
    // Step 6-8: the parameter tree alone. Those versions always played the
    // default room.
    if (xml.hasTagName (parametersType.toString()))
        return LoadedState { juce::ValueTree::fromXml (xml), defaultSavedState() };

    if (! xml.hasTagName (stateTag))
        return std::nullopt;

    LoadedState loaded { std::nullopt, defaultSavedState() };
    if (const auto* parameters = xml.getChildByName (parametersType.toString()))
        loaded.parameters = juce::ValueTree::fromXml (*parameters);

    const auto* space = xml.getChildByName (spaceTag);
    const auto settings = space != nullptr ? readSettingsJson (space->getAllSubText(), loaded.state.settings) : SettingsReadResult {};
    if (! settings.settings)
        return loaded;
    loaded.state.settings = *settings.settings;

    if (const auto* preset = xml.getChildByName (presetTag))
    {
        loaded.state.presetName = preset->getStringAttribute ("name");
        // A file name only (it is compared with the listed files, never
        // opened); anything with a path in it is dropped.
        const auto file = preset->getStringAttribute ("file");
        if (! file.containsAnyOf ("/\\") && file != "." && file != "..")
            loaded.state.presetFileName = file;
        loaded.state.presetModified = preset->getBoolAttribute ("modified");
    }
    else
    {
        loaded.state.presetName = {};
        loaded.state.presetFileName = {};
    }
    loaded.state.roomView = readRoomView (xml.getChildByName (roomViewTag));
    return loaded;
}

} // namespace spatial::plugin
