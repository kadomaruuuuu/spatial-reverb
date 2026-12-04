#pragma once

// The plug-in's state (docs/architecture.md 5.2): the XML that
// getStateInformation writes and setStateInformation reads.
//
//   SpatialReverbState version="1"
//   ├── Parameters   (the parameter tree of the 11 DSP parameters)
//   ├── Space        (all of the space settings, as JSON: SpaceState.h)
//   ├── Preset       (the last preset loaded: its name, a user preset's file
//   │                 name, and whether the space changed since)
//   └── RoomView     (the room view's view, layers and camera)
//
// Up to Step 8 the state was the parameter tree alone; it is still read.

#include "RoomViewGeometry.h"
#include "SimulationSettings.h"

#include <juce_data_structures/juce_data_structures.h>

#include <memory>
#include <optional>

namespace spatial::plugin
{

// The state besides the parameter tree.
struct SavedState
{
    SimulationSettings settings;
    juce::String presetName;
    // A user preset's file name in the user's folder (empty: a factory
    // preset, or none).
    juce::String presetFileName;
    bool presetModified = false;
    RoomViewState roomView;
};

// A new instance's: the default room (factory preset "Studio Live Room"),
// not modified, the room view's first view.
[[nodiscard]] SavedState defaultSavedState();

inline constexpr const char* stateTag = "SpatialReverbState";
inline constexpr int stateVersion = 1;

[[nodiscard]] std::unique_ptr<juce::XmlElement> makeStateXml (const juce::ValueTree& parameters, const SavedState& state);

struct LoadedState
{
    // Empty when the data holds no parameter tree.
    std::optional<juce::ValueTree> parameters;
    SavedState state;
};

// Reads a state of this version, an older one (Step 6-8: the parameter tree
// alone; the space is then the default room) or a newer one (as far as its
// items are known). A space that cannot be read leaves the whole saved state
// at its default. Empty when the data is neither (another plug-in's).
[[nodiscard]] std::optional<LoadedState> readStateXml (const juce::XmlElement& xml, const juce::Identifier& parametersType);

} // namespace spatial::plugin
