#pragma once

// The space presets (docs/architecture.md 5.3): the nine factory presets
// built into the plug-in (presets/*.json) and the user's presets, one JSON
// file each in the user's folder. Export and import read and write the same
// JSON. Nothing here touches the processor: the editor loads a preset with
// SpatialReverbProcessor::loadPreset.

#include "SpaceState.h"

#include <juce_core/juce_core.h>

#include <vector>

namespace spatial::plugin
{

class PresetManager
{
public:
    // <the user's application data>/SpatialReverb/presets (Linux:
    // ~/.config/SpatialReverb/presets). It is made by the first save.
    [[nodiscard]] static juce::File defaultUserDirectory();

    explicit PresetManager (juce::File userDirectory = defaultUserDirectory());

    // Tests use a folder of their own.
    void setUserDirectory (juce::File directory) { userFolder = std::move (directory); }
    [[nodiscard]] const juce::File& userDirectory() const noexcept { return userFolder; }

    // The factory presets, in their order (read once from the embedded JSON).
    [[nodiscard]] static const std::vector<SpacePreset>& factoryPresets();

    struct UserPreset
    {
        SpacePreset preset;
        juce::File file;
    };

    // The space presets in the user's folder, by name. Files that are not
    // space presets are left out.
    [[nodiscard]] std::vector<UserPreset> userPresets() const;

    // The file a user preset of this name is kept in: the name without the
    // characters file names cannot hold, at most maxFileNameLength
    // characters, and ".json".
    [[nodiscard]] juce::File fileFor (const juce::String& name) const;
    [[nodiscard]] bool userPresetExists (const juce::String& name) const { return fileFor (name).existsAsFile(); }
    static constexpr int maxFileNameLength = 60;

    // Each returns why it failed (in Japanese), or nothing.
    // Saves (or overwrites) a user preset.
    [[nodiscard]] juce::String save (const SpacePreset& preset) const;
    // Deletes a user preset's file (a file of userPresets(): its name need
    // not be fileFor (its preset's name), when it was put in the folder by
    // hand). Files outside the user's folder are not deleted.
    [[nodiscard]] juce::String remove (const juce::File& file) const;
    [[nodiscard]] static juce::String exportTo (const juce::File& file, const SpacePreset& preset);

    // Reads a preset file from anywhere (import, and the user's folder).
    [[nodiscard]] static PresetReadResult read (const juce::File& file);

private:
    juce::File userFolder;
};

} // namespace spatial::plugin
