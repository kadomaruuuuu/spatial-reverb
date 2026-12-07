#pragma once

// The space as text (docs/architecture.md 5.2, 5.3): the JSON of a space
// preset and the JSON of the space settings in the plug-in's state. One
// writer and one reader serve both. Numbers are written so that they read
// back to the same double (the state must give the same IR), and every
// value read is put inside the ranges the editor allows.

#include "SimulationSettings.h"

#include <juce_core/juce_core.h>

#include <optional>

namespace spatial::plugin
{

// A space preset (the owner's decision in Step 9, development-plan.md 3.10):
// the room, the six materials, the positions, the listener's orientation,
// the air and the IR length. The quality, the playback mode, the stereo
// separation, the detail settings and the low-frequency settings
// (LF-Step 6) are not part of it.
struct SpacePreset
{
    juce::String name;
    SimulationScene scene;
    double irLengthSeconds = 2.0;
};

// The "format" of the two kinds of JSON, and their version.
inline constexpr const char* spacePresetFormat = "spatial-reverb-space-preset";
inline constexpr const char* spaceSettingsFormat = "spatial-reverb-space-settings";
inline constexpr int spaceFormatVersion = 1;

// The factory preset a new instance starts with: room 03 of the listening
// set, which is defaultSimulationSettings().
inline constexpr const char* defaultSpacePresetName = "Studio Live Room";

// Added to the name of a preset material whose saved coefficients differ
// from the material table (the table was revised after saving): the saved
// numbers are kept as a custom material (the owner's decision in Step 9).
inline constexpr const char* savedValuesSuffix = "（保存時の値）";

[[nodiscard]] SpacePreset presetOf (const SimulationSettings& settings, const juce::String& name);
// The settings with the preset's part replaced; the rest stays.
[[nodiscard]] SimulationSettings applyPreset (const SimulationSettings& settings, const SpacePreset& preset);
// True when the preset's part of the two settings is the same (sameScene and
// the IR length).
[[nodiscard]] bool samePresetContents (const SimulationSettings& a, const SimulationSettings& b) noexcept;

[[nodiscard]] juce::String writePresetJson (const SpacePreset& preset);

struct PresetReadResult
{
    std::optional<SpacePreset> preset;
    // Empty on success: why the text is not a space preset (in Japanese,
    // for the user).
    juce::String error;
};

// Reads a space preset. An item that is missing or not a number keeps the
// value of the default room (defaultSimulationSettings); a newer version is
// read as far as its items are known.
[[nodiscard]] PresetReadResult readPresetJson (const juce::String& text);

// All of the space settings (the plug-in's state).
[[nodiscard]] juce::String writeSettingsJson (const SimulationSettings& settings);

struct SettingsReadResult
{
    std::optional<SimulationSettings> settings;
    juce::String error;
};

// Reads the space settings. An item that is missing or not valid keeps
// `fallback`'s value, except the low-frequency settings ("waveAcoustics"):
// without them the low band is off, as in the states of v1.0.0.
[[nodiscard]] SettingsReadResult readSettingsJson (const juce::String& text, const SimulationSettings& fallback);

} // namespace spatial::plugin
