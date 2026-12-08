#pragma once

#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/SimulationScene.h>
#include <spatial/WaveAcousticsEngine.h>

#include <cstdint>
#include <optional>

namespace spatial::plugin
{

// What the Wet IR is made of while the low band is in it: the audition of
// LF-Step 7b (owner's decision 2026-12-08; docs/hybrid-ir-design.md 9,
// docs/gui-design.md 13). Only for listening and comparing: not a parameter,
// not saved in the state or the presets (a plug-in opened, or a state
// loaded, plays hybrid). It changes neither the ray tracing nor the low band,
// only which of the IRs made from them is offered, and only when the low
// band is in the IR (with the low band off, or the geometric IR for a
// reason, it makes no difference).
enum class WaveAudition : int
{
    // The hybrid IR (the default).
    hybrid,
    // The geometric IR alone, as with the low band off.
    geometricOnly,
    // The low-frequency IR alone (makeWaveOnlyImpulseResponse).
    waveOnly
};

// Everything that decides the IR, apart from the audio settings: the space
// and the simulation settings (docs/architecture.md 5.1, "空間の状態"), and the
// playback mode (Step 5b). Not automatable (docs/requirements.md 6.3).
struct SimulationSettings
{
    SimulationScene scene;
    SimulationQuality quality = SimulationQuality::normal;
    // The detail panel (docs/gui-design.md 6): a ray count or reflection
    // limit of its own replaces the quality preset's ("Custom"). Choosing a
    // preset clears both.
    std::optional<std::uint64_t> customRayCount {};
    std::optional<int> customMaxReflections {};
    double receiverRadiusM = RayTracingSettings::defaultReceiverRadiusM;
    double energyThreshold = RayTracingSettings::defaultEnergyThreshold;
    double irLengthSeconds = 2.0;
    std::uint64_t seed = 0;
    int imageSourceOrder = ImageSourceSettings::defaultOrder;
    // The playback mode only changes how the IR is made from the ray
    // tracing result: switching it never traces again (docs/architecture.md
    // 5.1). The plug-in's default is the speakers (the owner's decision in
    // Step 7, 2026-12-03); the CLI's default stays the headphones.
    PlaybackMode playback = PlaybackMode::speakers;
    double stereoSeparation = defaultStereoSeparation;
    // The low-frequency wave simulation (LF-Step 6; off by default, owner's
    // decision 2026-12-07). Saved with the space, not in the presets. It
    // changes neither the ray tracing nor the IR's geometric part.
    WaveAcousticsSettings waveAcoustics {};
    // The audition (LF-Step 7b). Never saved: see WaveAudition.
    WaveAudition audition = WaveAudition::hybrid;
};

// Limits of the detail panel that the core does not set
// (docs/gui-design.md 6, known-limitations.md 2.7), also applied to a loaded
// state: the largest seed (the seed is a 64-bit number; the panel's slider
// works in doubles, which hold whole numbers exactly only up to 2^53), and
// the energy threshold (its slider works on log10, from -12 to 0).
inline constexpr std::uint64_t maxSeed = 2147483647;
inline constexpr double minEnergyThreshold = 1e-12;
inline constexpr double maxEnergyThreshold = 1.0;

// The ray count and the reflection limit the settings trace with: the
// custom values where set, else the quality preset's.
[[nodiscard]] QualityPreset effectiveRayCounts (const SimulationSettings& settings) noexcept;

// True when a custom value differs from the quality preset's (the header
// then shows "Custom").
[[nodiscard]] bool hasCustomQuality (const SimulationSettings& settings) noexcept;

// The audio settings an IR and its convolution slot are made for.
struct AudioSpec
{
    double sampleRateHz = 48000.0;
    int maximumBlockSize = 512;
    // 1 (mono out) or 2 (stereo out).
    int numChannels = 2;

    // Exact: another sample rate needs another IR. Written out because a
    // defaulted comparison of a double warns under -Wfloat-equal (Clang).
    friend bool operator== (const AudioSpec& a, const AudioSpec& b) noexcept
    {
        return ! (a.sampleRateHz < b.sampleRateHz) && ! (b.sampleRateHz < a.sampleRateHz)
            && a.maximumBlockSize == b.maximumBlockSize && a.numChannels == b.numChannels;
    }
};

// The ray tracing settings of the settings (as the CLI makes them:
// cli/src/CliOptions.cpp): the quality preset's rays and reflection limit,
// and the Wet time frame of the scene. They also record the room view's
// sample rays (DisplayPaths.h), which changes no other result.
[[nodiscard]] RayTracingSettings makeRayTracingSettings (const SimulationSettings& settings);

// True when the two scenes are the same: the room, the materials'
// coefficients, the positions, the orientation and the air.
[[nodiscard]] bool sameScene (const SimulationScene& a, const SimulationScene& b) noexcept;

// True when the two settings give the same ray tracing result: the same
// scene (sameScene) and the same ray tracing settings. The playback mode does
// not count.
[[nodiscard]] bool sameRayTracingInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept;

// True when the two settings give the same low-frequency band: both with it
// off, or the same scene, IR length and low-frequency settings
// (sameWaveAcousticsEffect). The ray tracing settings and the playback mode
// do not count.
[[nodiscard]] bool sameWaveInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept;

// True when the two settings give the same IR at the same audio settings:
// the same ray tracing inputs, playback mode and low-frequency band, and,
// with the low band on, the same audition.
[[nodiscard]] bool sameImpulseResponseInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept;

// The space the plug-in plays until it has a space editor and presets
// (Steps 7 to 9): room 03 of the listening set ("studio live room",
// scripts/render-listening-irs.sh), chosen by the owner for Step 6
// (2026-12-03). 7 x 6 x 3.2 m, wood with absorber panels on the left wall
// and the ceiling, scattering 0.3 on every face, source (2.0, 2.0, 1.5) m,
// listener (5.0, 4.2, 1.5) m facing the source, 20 C, 50 % RH. Normal
// quality, a 2 s IR, the speaker playback (headphones until Step 7).
[[nodiscard]] SimulationSettings defaultSimulationSettings();

} // namespace spatial::plugin
