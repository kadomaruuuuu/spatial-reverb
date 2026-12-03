#pragma once

#include "spatial/ImageSourceEngine.h"
#include "spatial/IrChannel.h"
#include "spatial/IrTimeFrame.h"
#include "spatial/LateReverb.h"
#include "spatial/RayTracingEngine.h"
#include "spatial/SimulationScene.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// The hybrid IR of a scene (docs/acoustic-model.md 5.5): the direct sound
// and the early reflections from the image sources (5.2, 5.3), the late
// reverberation from the ray tracing histogram (5.4). All three share one
// time axis: sample n is at t_wet = n / fs, and the direct sound arrives at
// sample 0 (5.1).
struct ImpulseResponseSettings
{
    // Clamped like clampSampleRate.
    double sampleRateHz = 48000.0;
    // Options of the late reverberation. Its sample rate, time frame, room
    // volume, speed of sound and seed are set from the scene and the ray
    // tracing settings; the rest is used as given.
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
};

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
