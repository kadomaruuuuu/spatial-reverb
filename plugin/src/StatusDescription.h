#pragma once

// What the header shows about the simulation (docs/gui-design.md 6). A pure
// function of a snapshot, so that the mapping can be tested without threads.

#include "SimulationManager.h"

#include <juce_core/juce_core.h>

#include <optional>

namespace spatial::plugin
{

class SpatialReverbProcessor;

struct StatusInputs
{
    SimulationManager::Stage stage = SimulationManager::Stage::idle;
    SimulationManager::Status status = SimulationManager::Status::computing;
    SimulationManager::ErrorReason errorReason = SimulationManager::ErrorReason::none;
    double rayTracingProgress = 0.0;
    // The share of the low-frequency simulation done (LF-Step 6).
    double waveSimulationProgress = 0.0;
    bool hasAudioSettings = false;
    // An edit of the space waits for its request (250 ms after the last edit).
    bool editPending = false;
    // A drag in the room view is moving the source or the listener: its
    // positions are requested as drag requests (Draft), so the state is the
    // simulation's, marked as during the drag.
    bool dragging = false;
    // A slot waits in the hand-over, or the engine switches (ConvolutionEngine::isSwitching).
    bool offerPending = false;
    bool switching = false;
    // The Wet is silent after a failed offline wait (docs/threading-model.md 5).
    bool wetMutedAfterFailedWait = false;
    std::optional<SimulationManager::WaitResult> lastWait;
    // The settings and times of the last slot offered.
    std::optional<SimulationSettings> offered;
    SimulationManager::Timings timings;
};

enum class StatusKind
{
    // No audio settings yet (before prepareToPlay): the IR cannot be made.
    waitingForAudio,
    computing,
    // The new IR has been made; the audio thread is switching to it.
    updating,
    ready,
    error
};

struct StatusView
{
    StatusKind kind = StatusKind::computing;
    // The state's name and its details, shown side by side.
    juce::String title;
    juce::String detail;
    // 0 to 1 while the ray tracing or the low-frequency simulation runs.
    std::optional<double> progress;
};

[[nodiscard]] StatusView describeStatus (const StatusInputs& inputs);

// The current state of a processor (the message thread).
[[nodiscard]] StatusInputs readStatus (SpatialReverbProcessor& processor);

// "Draft", "Normal", "High", "Ultra", or "Custom" (hasCustomQuality).
[[nodiscard]] juce::String qualityName (const SimulationSettings& settings);

// A whole number with thousands separators: 16384 -> "16,384".
[[nodiscard]] juce::String groupedNumber (std::uint64_t value);

// The text of an error reason.
[[nodiscard]] juce::String errorText (SimulationManager::ErrorReason reason);

} // namespace spatial::plugin
