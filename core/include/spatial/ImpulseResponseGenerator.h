#pragma once

#include "spatial/Hrtf.h"
#include "spatial/ImageSourceEngine.h"
#include "spatial/IrChannel.h"
#include "spatial/IrTimeFrame.h"
#include "spatial/LateReverb.h"
#include "spatial/RayTracingEngine.h"
#include "spatial/SimulationScene.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// How the left and right channels of the IR are made (docs/acoustic-model.md
// 5.3). The mono channel is the same in both modes.
enum class PlaybackMode
{
    // Energy-preserving panning without time differences (the separation k
    // of the ray tracing settings), and the correlation of two points d_ear
    // apart in the late part. Needs no data.
    speakers,
    // Binaural: the HRTF on the direct sound and on every early reflection,
    // half of the mono histogram in each ear and the HRTF's diffuse-field
    // coherence in the late part. Needs the prepared HRTF.
    headphones
};

// The hybrid IR of a scene (docs/acoustic-model.md 5.5): the direct sound
// and the early reflections from the image sources (5.2, 5.3), the late
// reverberation from the ray tracing histogram (5.4). All three share one
// time axis: sample n is at t_wet = n / fs, and the direct sound arrives at
// sample 0 (5.1).
struct ImpulseResponseSettings
{
    // Clamped like clampSampleRate.
    double sampleRateHz = 48000.0;
    // The default needs no HRTF data.
    PlaybackMode playback = PlaybackMode::speakers;
    // The HRTF of the headphone playback, prepared at sampleRateHz (after
    // clamping). Without it, or at another sample rate, the headphone
    // playback leaves the left and right channels empty: the IR is then mono.
    std::shared_ptr<const BinauralHrtf> hrtf;
    // Options of the late reverberation. Its sample rate, time frame, room
    // volume, speed of sound and seed are set from the scene and the ray
    // tracing settings, and its side correlation and side energy from the
    // playback mode; the rest is used as given.
    LateReverbSettings late;
};

struct ImpulseResponse
{
    // False when the scene does not satisfy the position constraints
    // (acoustic-model.md 1.1): then every IR is empty.
    bool accepted = false;
    double sampleRateHz = 0.0;
    IrTimeFrame timeFrame;
    IrChannels direct;
    IrChannels early;
    IrChannels late;
    LateReverbStatistics lateStatistics;
    // t_wet of the first reflection within the IR: the earliest image source
    // of order 1 or more whose amplitude is above 0 in at least one band (the
    // initial time delay gap). Images that a fully absorbing or scattering
    // face has silenced do not count. Empty if no such reflection arrives
    // within T_ir.
    std::optional<double> firstReflectionSeconds;
    // The image sources the direct sound and the early reflections were made
    // from (impulseResponseImageSources). Empty when the scene was not
    // accepted.
    std::vector<ImageSource> imageSources;
};

// The image sources the IR of the scene is made from: every image up to N_ism
// and L_max of rayTracing's time frame (the length clamped like the IR
// length, a negative or NaN origin taken as 0). generateImpulseResponse uses
// this list; the plug-in draws the reflection paths from it
// (docs/gui-design.md 3). Empty when the scene does not satisfy the position
// constraints.
[[nodiscard]] std::vector<ImageSource> impulseResponseImageSources (const SimulationScene& scene, const RayTracingSettings& rayTracing);

// The IR of the scene from a finished ray tracing. rayTracing are the
// settings the histogram was traced with, after clamping
// (RayTracer::settings()): their time frame, N_ism, separation and seed are
// used here. The image sources up to N_ism and L_max are computed here.
[[nodiscard]] ImpulseResponse generateImpulseResponse (const SimulationScene& scene, const RayTracingSettings& rayTracing,
                                                       const EnergyHistogram& histogram, const ImpulseResponseSettings& settings);

// The whole pipeline on the calling thread: the ray tracing (traceRays,
// every group in order) and generateImpulseResponse. The scene must satisfy
// the position constraints (use applyPositionConstraints first). keepGoing
// and progress are passed to traceRays; when keepGoing stops it, the result
// is not accepted.
[[nodiscard]] ImpulseResponse simulateImpulseResponse (const SimulationScene& scene, const RayTracingSettings& rayTracing,
                                                       const ImpulseResponseSettings& settings,
                                                       const std::function<bool()>& keepGoing = {},
                                                       const std::function<void (double)>& progress = {});

// Adds waveforms of different lengths sample by sample (for example
// early + late, the Wet IR, or direct + early + late). The result is as long
// as the longest input.
[[nodiscard]] std::vector<float> mixWaveforms (std::span<const std::span<const float>> parts);

// One channel of the IR: the sum of the selected parts.
[[nodiscard]] std::vector<float> combineParts (const ImpulseResponse& response, IrChannel channel, bool withDirect, bool withEarly = true, bool withLate = true);

} // namespace spatial
