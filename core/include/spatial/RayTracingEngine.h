#pragma once

#include "spatial/AcousticListener.h"
#include "spatial/FrequencyBands.h"
#include "spatial/ImageSourceEngine.h"
#include "spatial/IrChannel.h"
#include "spatial/IrTimeFrame.h"
#include "spatial/SimulationScene.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace spatial
{

// Stochastic ray tracing for every path the image sources do not count
// (docs/acoustic-model.md 4.3 to 4.5): paths with at least one diffuse
// reflection, and mirror-only paths with more than N_ism reflections.

// The histogram has the same three channels as the IR (IrChannel.h).
using HistogramChannel = IrChannel;
inline constexpr std::size_t histogramChannelCount = irChannelCount;

// E_b[k] (acoustic-model.md 4.5, 5.4): the p^2-equivalent (relative to the
// free field 1 m from the source) that arrives in time bin k and band b.
// Bin k covers t_wet in [k dt, (k + 1) dt).
class EnergyHistogram
{
public:
    EnergyHistogram() = default;
    EnergyHistogram (std::size_t binCount, double binWidthSeconds);

    [[nodiscard]] std::size_t binCount() const noexcept { return bins; }
    [[nodiscard]] double binWidthSeconds() const noexcept { return binWidth; }

    [[nodiscard]] const SimulationBands& at (HistogramChannel channel, std::size_t bin) const noexcept
    {
        return values[index (channel, bin)];
    }

    // Adds energy to one bin of one channel.
    void add (HistogramChannel channel, std::size_t bin, const SimulationBands& energy) noexcept;

    // Adds another histogram of the same shape, value by value.
    void add (const EnergyHistogram& other) noexcept;

    friend bool operator== (const EnergyHistogram&, const EnergyHistogram&) = default;

private:
    [[nodiscard]] std::size_t index (HistogramChannel channel, std::size_t bin) const noexcept
    {
        return static_cast<std::size_t> (channel) * bins + bin;
    }

    std::size_t bins = 0;
    double binWidth = 0.0;
    std::vector<SimulationBands> values;
};

struct RayTracingSettings
{
    // Rays are split into this many fixed groups; group results are added
    // in group order, so the result does not depend on the number of
    // threads (acoustic-model.md 4.5).
    static constexpr std::size_t groupCount = 32;

    static constexpr std::uint64_t minRayCount = 1;
    static constexpr std::uint64_t maxRayCount = std::uint64_t { 1 } << 24;
    static constexpr int minMaxReflections = 0;
    static constexpr int maxMaxReflections = 65536;
    static constexpr double minReceiverRadiusM = 0.1;
    static constexpr double maxReceiverRadiusM = 1.0;
    static constexpr double defaultReceiverRadiusM = 0.3;
    static constexpr double minBinWidthSeconds = 1e-4;
    static constexpr double maxBinWidthSeconds = 0.01;
    static constexpr double defaultEnergyThreshold = 1e-7;

    // N_ray. Clamped into minRayCount..maxRayCount.
    std::uint64_t rayCount = 16384;

    // The most reflections a counted path can have: a ray ends when it
    // reaches a face for the (maxReflections + 1)-th time, before that
    // reflection. Clamped into minMaxReflections..maxMaxReflections.
    int maxReflections = 2048;

    // A ray ends after a reflection when the largest band of its weight
    // (without air absorption) is below this fraction of its starting
    // weight. Clamped into 0..1 (NaN becomes 0, no threshold).
    double energyThreshold = defaultEnergyThreshold;

    // N_ism: mirror-only paths with at most this many reflections are left
    // to the image sources (acoustic-model.md 4.4, counting rules).
    // Clamped like ImageSourceSettings::maxOrder.
    int imageSourceOrder = ImageSourceSettings::defaultOrder;

    // r_set, before the limits of acoustic-model.md 4.4. Clamped into
    // minReceiverRadiusM..maxReceiverRadiusM.
    double receiverRadiusM = defaultReceiverRadiusM;

    // Width of a histogram bin. Clamped into the limits above.
    double binWidthSeconds = 0.001;

    // k of the left/right weights (acoustic-model.md 5.3). Clamped into
    // 0..1.
    double stereoSeparation = defaultStereoSeparation;

    std::uint64_t seed = 0;

    // Origin and length of the IR. L_max = c (origin + T_ir); the
    // histogram covers T_ir. The length is clamped like the IR length,
    // a negative or NaN origin becomes 0.
    IrTimeFrame timeFrame;

    // For tests and diagnosis (acoustic-model.md 4.7, conditions 3 and 5):
    // which contributions to add, and whether to record the largest single
    // diffuse contribution of each bin.
    bool addDiffuseRain = true;
    bool addReceiverSphere = true;
    bool recordLargestDiffuseRain = false;

    // For drawing (docs/gui-design.md 3, "レイの見本"): the paths of the rays
    // 0 .. sampleRayCount - 1, each up to its sampleReflectionCount-th
    // reflection (RayPath). Recording changes no other result. Clamped
    // into 0..maxSampleRayCount and 0..maxSampleReflectionCount.
    static constexpr std::uint64_t maxSampleRayCount = 1024;
    static constexpr int maxSampleReflectionCount = 64;
    std::uint64_t sampleRayCount = 0;
    int sampleReflectionCount = 4;
};

// How the recorded part of a ray's path ends.
enum class RayPathEnd
{
    recorded,        // the ray went on after its last recorded reflection
    maxPath,         // L_max ended the ray on its last segment
    energyThreshold, // the ray ended after its last reflection
    maxReflections,  // the ray ended at its last point, before reflecting there
    lost             // no face was found (should not happen)
};

// The path of one traced ray, as the tracer followed it (for drawing).
struct RayPath
{
    std::uint64_t ray = 0;
    // The source, then one point per segment: where the ray met a face, or,
    // for an L_max end, where the path reached L_max.
    std::vector<Vec3> pointsM;
    // For each point after the source: the face it is on (none for an
    // L_max end).
    std::vector<std::optional<Face>> faces;
    // For each reflection the ray left again: whether it left diffusely.
    std::vector<bool> diffuse;
    RayPathEnd end = RayPathEnd::recorded;
};

// Ray counts and reflection limits of the quality presets
// (acoustic-model.md 4.6): Draft 4096 rays / 1024 reflections, Normal
// 16384 / 2048, High 65536 / 2048, Ultra 262144 / 2048. The reflection
// limit is a safety valve: with the preset materials the energy threshold
// ends the rays first (at most about 1600 reflections).
enum class SimulationQuality
{
    draft,
    normal,
    high,
    ultra
};

struct QualityPreset
{
    std::uint64_t rayCount = 0;
    int maxReflections = 0;
};

[[nodiscard]] QualityPreset qualityPreset (SimulationQuality quality) noexcept;

// g(k) of acoustic-model.md 4.4: the mean of 1 / rho^2 over a ball of
// radius r whose centre is d from a point, times d^2, with k = r / d:
//   g(k) = 3 / (2 k^3) (k - (1 - k^2) artanh k) = 1 + k^2 / 5 + 3 k^4 / 35 + ...
// The receiver sphere divides the energy of rays from a point source by
// g(k) to get the value at its centre. k is clamped into 0..1 (g(1) = 1.5).
[[nodiscard]] double receiverSphereMeanFactor (double radiusOverDistance) noexcept;

// Counts for the energy balance (acoustic-model.md 4.7, condition 7).
// Weights are sums over rays, without air absorption; every ray starts
// with 1 / N_ray in each band, so for every band
//   absorbed + endedAtMaxPath + endedBelowThreshold
//   + endedAtMaxReflections + lost = (rays traced) / N_ray.
struct RayTracingStatistics
{
    std::uint64_t rays = 0;
    std::uint64_t reflections = 0;
    std::uint64_t raysLost = 0; // no face found (should not happen)

    SimulationBands absorbed {};
    SimulationBands endedAtMaxPath {};
    SimulationBands endedBelowThreshold {};
    SimulationBands endedAtMaxReflections {};
    SimulationBands lost {};

    void add (const RayTracingStatistics& other) noexcept;
};

struct RayGroupResult
{
    EnergyHistogram histogram;
    RayTracingStatistics statistics;
    // Largest single diffuse contribution per bin (mono), only with
    // recordLargestDiffuseRain.
    std::vector<SimulationBands> largestDiffuseRain;
    // The paths of the group's rays below sampleRayCount, in ray order.
    std::vector<RayPath> samplePaths;
    // False when keepGoing stopped the group early.
    bool completed = false;
};

// One scene and one set of settings, ready to trace. Holds copies; safe to
// use from several threads at once (traceGroup is const and shares
// nothing).
class RayTracer
{
public:
    RayTracer (const SimulationScene& scene, const RayTracingSettings& settings);

    // False when the scene does not satisfy the position constraints
    // (acoustic-model.md 1.1): then nothing is traced and every group
    // result is empty.
    [[nodiscard]] bool accepted() const noexcept { return isAccepted; }

    // The settings after clamping.
    [[nodiscard]] const RayTracingSettings& settings() const noexcept { return config; }

    // r_eff = min(r_set, distance from the listener to the nearest face,
    // half the source-listener distance) (acoustic-model.md 4.4).
    [[nodiscard]] double receiverRadiusM() const noexcept { return radius; }

    [[nodiscard]] double maxPathLengthM() const noexcept { return maxPathM; }
    [[nodiscard]] std::size_t binCount() const noexcept { return bins; }

    // The rays [first, end) of a group.
    [[nodiscard]] std::pair<std::uint64_t, std::uint64_t> groupRays (std::size_t group) const noexcept;

    // Traces the rays of one group (0 <= group < groupCount). keepGoing,
    // if given, is called before every 256 rays; when it returns false the
    // group stops and the result is not completed.
    [[nodiscard]] RayGroupResult traceGroup (std::size_t group, const std::function<bool()>& keepGoing = {}) const;

private:
    void traceRay (std::uint64_t ray, RayGroupResult& result) const;
    void addReceiverSphere (const Vec3& start, const Vec3& direction, double segmentM, double pathM, double virtualSourcePathM, bool fromPointSource,
                            const SimulationBands& weight, RayGroupResult& result) const;
    void addDiffuseRain (const Vec3& point, const Vec3& normal, double pathM, const SimulationBands& weight, double scattering, RayGroupResult& result) const;
    void addToHistogram (double pathM, const SimulationBands& energy, const Vec3& arrivalDirection, RayGroupResult& result) const;

    SimulationScene scene;
    RayTracingSettings config;
    bool isAccepted = false;
    double radius = 0.0;
    double maxPathM = 0.0;
    std::size_t bins = 0;
    double speedOfSound = 0.0;
    AirAttenuationTable air; // Medium::airEnergyFactors, tabulated up to maxPathM
    Vec3 leftEar;
    std::array<SimulationBands, faceCount> faceEnergyFactors {};
    std::array<double, faceCount> faceScattering {};
};

struct RayTracingResult
{
    bool accepted = false;
    bool completed = false;
    double receiverRadiusM = 0.0;
    EnergyHistogram histogram;
    RayTracingStatistics statistics;
    std::vector<SimulationBands> largestDiffuseRain;
    // The paths of the rays below sampleRayCount, in ray order.
    std::vector<RayPath> samplePaths;
};

// Adds group results in group order whatever order they arrive in, so that
// the floating-point sums do not depend on the threads. Holds a result
// until every group before it has arrived. Not thread-safe: the caller
// serialises calls to add.
class RayGroupAccumulator
{
public:
    explicit RayGroupAccumulator (const RayTracer& tracer);

    void add (std::size_t group, RayGroupResult result);

    [[nodiscard]] bool complete() const noexcept { return nextGroup == RayTracingSettings::groupCount; }

    // The sum so far (complete or not). Empty histogram if the tracer did
    // not accept the scene.
    [[nodiscard]] RayTracingResult take();

private:
    void fold (RayGroupResult& result);

    RayTracingResult sum;
    std::size_t nextGroup = 0;
    std::map<std::size_t, RayGroupResult> waiting;
};

// Traces every group on the calling thread, in group order. progress, if
// given, receives the fraction of groups done after each group.
[[nodiscard]] RayTracingResult traceRays (const SimulationScene& scene, const RayTracingSettings& settings,
                                          const std::function<bool()>& keepGoing = {},
                                          const std::function<void (double)>& progress = {});

} // namespace spatial
