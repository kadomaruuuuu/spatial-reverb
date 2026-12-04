#include "spatial/RayTracingEngine.h"

#include "spatial/AcousticListener.h"
#include "spatial/Geometry.h"
#include "spatial/RandomStream.h"
#include "spatial/Reflection.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

namespace spatial
{

EnergyHistogram::EnergyHistogram (std::size_t binCount, double binWidthSeconds)
    : bins (binCount), binWidth (binWidthSeconds), values (histogramChannelCount * binCount, SimulationBands {})
{
}

void EnergyHistogram::add (HistogramChannel channel, std::size_t bin, const SimulationBands& energy) noexcept
{
    auto& target = values[index (channel, bin)];
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        target[band] += energy[band];
}

void EnergyHistogram::add (const EnergyHistogram& other) noexcept
{
    for (std::size_t i = 0; i < values.size() && i < other.values.size(); ++i)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            values[i][band] += other.values[i][band];
}

QualityPreset qualityPreset (SimulationQuality quality) noexcept
{
    switch (quality)
    {
        case SimulationQuality::draft:
            return { 4096, 1024 };
        case SimulationQuality::normal:
            return { 16384, 2048 };
        case SimulationQuality::high:
            return { 65536, 2048 };
        case SimulationQuality::ultra:
            return { 262144, 2048 };
    }
    return { 16384, 2048 };
}

double receiverSphereMeanFactor (double radiusOverDistance) noexcept
{
    if (! (radiusOverDistance > 0.0))
        return 1.0;
    if (radiusOverDistance >= 1.0)
        return 1.5;

    const auto k = radiusOverDistance;
    if (k < 0.25)
    {
        // g = 3 sum_{n >= 1} k^(2n - 2) / (4 n^2 - 1); the closed form loses
        // digits to cancellation here. 12 terms leave less than 1e-15.
        const auto k2 = k * k;
        auto power = 1.0;
        auto sum = 0.0;
        for (auto n = 1; n <= 12; ++n)
        {
            sum += power / (4.0 * n * n - 1.0);
            power *= k2;
        }
        return 3.0 * sum;
    }
    return 1.5 / (k * k * k) * (k - (1.0 - k * k) * std::atanh (k));
}

void RayTracingStatistics::add (const RayTracingStatistics& other) noexcept
{
    rays += other.rays;
    reflections += other.reflections;
    raysLost += other.raysLost;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        absorbed[band] += other.absorbed[band];
        endedAtMaxPath[band] += other.endedAtMaxPath[band];
        endedBelowThreshold[band] += other.endedBelowThreshold[band];
        endedAtMaxReflections[band] += other.endedAtMaxReflections[band];
        lost[band] += other.lost[band];
    }
}

namespace
{
RayTracingSettings clampSettings (RayTracingSettings settings) noexcept
{
    settings.rayCount = std::clamp (settings.rayCount, RayTracingSettings::minRayCount, RayTracingSettings::maxRayCount);
    settings.maxReflections = std::clamp (settings.maxReflections, RayTracingSettings::minMaxReflections, RayTracingSettings::maxMaxReflections);
    settings.energyThreshold = detail::clampOrLow (settings.energyThreshold, 0.0, 1.0);
    settings.imageSourceOrder = std::clamp (settings.imageSourceOrder, ImageSourceSettings::minOrder, ImageSourceSettings::maxOrderLimit);
    settings.receiverRadiusM = detail::clampOrLow (settings.receiverRadiusM, RayTracingSettings::minReceiverRadiusM, RayTracingSettings::maxReceiverRadiusM);
    settings.binWidthSeconds = detail::clampOrLow (settings.binWidthSeconds, RayTracingSettings::minBinWidthSeconds, RayTracingSettings::maxBinWidthSeconds);
    settings.stereoSeparation = detail::clampOrLow (settings.stereoSeparation, minStereoSeparation, maxStereoSeparation);
    settings.timeFrame.lengthSeconds = detail::clampOrLow (settings.timeFrame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);
    if (! (settings.timeFrame.originSeconds >= 0.0))
        settings.timeFrame.originSeconds = 0.0;
    settings.sampleRayCount = std::min (settings.sampleRayCount, RayTracingSettings::maxSampleRayCount);
    settings.sampleReflectionCount = std::clamp (settings.sampleReflectionCount, 0, RayTracingSettings::maxSampleReflectionCount);
    return settings;
}

double largest (const SimulationBands& values) noexcept
{
    return *std::max_element (values.begin(), values.end());
}

// Rays between two keepGoing calls (threading-model.md, liveness).
constexpr std::uint64_t raysPerCheck = 256;
} // namespace

RayTracer::RayTracer (const SimulationScene& sceneToTrace, const RayTracingSettings& settings)
    : scene (sceneToTrace), config (clampSettings (settings))
{
    isAccepted = satisfiesPositionConstraints (scene);

    speedOfSound = scene.medium.speedOfSound();
    maxPathM = config.timeFrame.maxPathLengthM (speedOfSound);
    bins = std::max<std::size_t> (1, static_cast<std::size_t> (std::ceil (config.timeFrame.lengthSeconds / config.binWidthSeconds - 1e-9)));

    // Every contribution is counted at a path length of at most L_max.
    air = AirAttenuationTable (scene.medium, maxPathM);

    leftEar = scene.listener.left();
    for (const auto face : allFaces)
    {
        faceEnergyFactors[faceIndex (face)] = reflectionEnergyFactors (scene.room.material (face));
        faceScattering[faceIndex (face)] = scene.room.material (face).scattering;
    }

    const auto& size = scene.room.dimensions();
    const auto& listener = scene.listener.positionM;
    const auto nearestFace = std::min ({ listener.x, size.widthM - listener.x, listener.y, size.depthM - listener.y, listener.z, size.heightM - listener.z });
    radius = std::min ({ config.receiverRadiusM, nearestFace, 0.5 * distance (scene.source.positionM, listener) });
}

std::pair<std::uint64_t, std::uint64_t> RayTracer::groupRays (std::size_t group) const noexcept
{
    const auto count = config.rayCount;
    const auto groups = static_cast<std::uint64_t> (RayTracingSettings::groupCount);
    const auto g = static_cast<std::uint64_t> (std::min (group, RayTracingSettings::groupCount));
    return { count * g / groups, count * std::min (g + 1, groups) / groups };
}

RayGroupResult RayTracer::traceGroup (std::size_t group, const std::function<bool()>& keepGoing) const
{
    RayGroupResult result;
    if (! isAccepted || group >= RayTracingSettings::groupCount)
        return result;

    result.histogram = EnergyHistogram (bins, config.binWidthSeconds);
    if (config.recordLargestDiffuseRain)
        result.largestDiffuseRain.assign (bins, SimulationBands {});

    const auto [first, end] = groupRays (group);
    for (auto ray = first; ray < end; ++ray)
    {
        if ((ray - first) % raysPerCheck == 0 && keepGoing && ! keepGoing())
            return result;
        traceRay (ray, result);
    }
    result.completed = true;
    return result;
}

void RayTracer::traceRay (std::uint64_t ray, RayGroupResult& result) const
{
    auto& statistics = result.statistics;
    ++statistics.rays;

    RandomStream random (config.seed, ray);
    const auto u1 = random.nextDouble();
    const auto u2 = random.nextDouble();
    Ray segment { scene.source.positionM, uniformSphereDirection (u1, u2) };

    SimulationBands weight;
    weight.fill (1.0 / static_cast<double> (config.rayCount));
    const auto thresholdWeight = config.energyThreshold * weight[0];

    auto pathM = 0.0;
    auto reflections = 0;
    auto mirrorOnly = true;  // every reflection so far was specular
    auto afterDiffuse = false; // the last reflection was diffuse
    // Path length to the virtual source of acoustic-model.md 4.4: the
    // source (0) while mirrorOnly, otherwise the last diffuse reflection.
    auto virtualSourcePathM = 0.0;

    // The path for drawing (RayPath): written from the same values the
    // tracing uses, and never read by it. The pointer stays valid: nothing
    // else is added to samplePaths during this ray.
    RayPath* path = nullptr;
    if (ray < config.sampleRayCount)
    {
        auto& added = result.samplePaths.emplace_back();
        added.ray = ray;
        added.pointsM.push_back (segment.origin);
        if (config.sampleReflectionCount > 0)
            path = &added;
    }

    for (;;)
    {
        const auto hit = scene.room.intersect (segment);
        if (! hit)
        {
            ++statistics.raysLost;
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                statistics.lost[band] += weight[band];
            if (path != nullptr)
                path->end = RayPathEnd::lost;
            return;
        }

        // Contribution 2, with the counting rules of acoustic-model.md 4.4.
        if (config.addReceiverSphere && ! afterDiffuse && ! (mirrorOnly && reflections <= config.imageSourceOrder))
            addReceiverSphere (segment.origin, segment.direction, hit->distanceM, pathM, virtualSourcePathM, mirrorOnly, weight, result);

        if (pathM + hit->distanceM > maxPathM)
        {
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                statistics.endedAtMaxPath[band] += weight[band];
            if (path != nullptr)
            {
                path->pointsM.push_back (segment.origin + std::max (0.0, maxPathM - pathM) * segment.direction);
                path->faces.emplace_back();
                path->end = RayPathEnd::maxPath;
            }
            return;
        }
        if (reflections == config.maxReflections)
        {
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                statistics.endedAtMaxReflections[band] += weight[band];
            if (path != nullptr)
            {
                path->pointsM.push_back (hit->pointM);
                path->faces.emplace_back (hit->face);
                path->end = RayPathEnd::maxReflections;
            }
            return;
        }

        pathM += hit->distanceM;
        ++reflections;
        ++statistics.reflections;
        if (path != nullptr)
        {
            path->pointsM.push_back (hit->pointM);
            path->faces.emplace_back (hit->face);
        }

        const auto face = faceIndex (hit->face);
        const auto& factors = faceEnergyFactors[face];
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto kept = weight[band] * factors[band];
            statistics.absorbed[band] += weight[band] - kept;
            weight[band] = kept;
        }

        // Contribution 1.
        const auto scattering = faceScattering[face];
        if (config.addDiffuseRain && scattering > 0.0)
            addDiffuseRain (hit->pointM, hit->normal, pathM, weight, scattering, result);

        if (largest (weight) < thresholdWeight)
        {
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                statistics.endedBelowThreshold[band] += weight[band];
            if (path != nullptr)
                path->end = RayPathEnd::energyThreshold;
            return;
        }

        segment.origin = hit->pointM;
        if (random.nextDouble() < scattering)
        {
            const auto v1 = random.nextDouble();
            const auto v2 = random.nextDouble();
            segment.direction = lambertDirection (hit->normal, v1, v2);
            mirrorOnly = false;
            afterDiffuse = true;
            virtualSourcePathM = pathM;
        }
        else
        {
            segment.direction = reflectDirection (segment.direction, hit->normal);
            afterDiffuse = false;
        }

        if (path != nullptr)
        {
            path->diffuse.push_back (afterDiffuse);
            // Enough reflections recorded: the ray goes on unrecorded.
            if (std::cmp_greater_equal (path->diffuse.size(), config.sampleReflectionCount))
                path = nullptr;
        }
    }
}

void RayTracer::addReceiverSphere (const Vec3& start, const Vec3& direction, double segmentM, double pathM, double virtualSourcePathM, bool fromPointSource,
                                   const SimulationBands& weight, RayGroupResult& result) const
{
    // |start + t d - L|^2 = r^2 with |d| = 1: t = -b +- sqrt(r^2 - p^2),
    // b = (start - L) . d and p the distance from L to the line.
    const auto offset = start - scene.listener.positionM;
    const auto along = dot (offset, direction);
    const auto across = lengthSquared (offset - along * direction);
    const auto squared = radius * radius - across;
    if (! (squared > 0.0))
        return;

    const auto halfChord = std::sqrt (squared);
    const auto enter = std::max (0.0, -along - halfChord);
    const auto leave = std::min (segmentM, -along + halfChord);
    if (! (leave > enter))
        return;

    // The virtual source (acoustic-model.md 4.4) lies on the unfolded ray,
    // pathM - L_v behind the start of the segment. Every ray through the
    // sphere from it is counted at the centre: path L_v + d, direction of
    // the virtual source.
    const auto virtualSource = start - (pathM - virtualSourcePathM) * direction;
    const auto toVirtual = virtualSource - scene.listener.positionM;
    const auto distanceM = length (toVirtual);
    const auto arrivalM = virtualSourcePathM + distanceM;
    if (arrivalM > maxPathM)
        return;

    // w_b 3 l / r^3 / g A_b(L_v + d), with g = 1 for a virtual source that
    // is a diffuse reflection (its field is harmonic) and A_b the air factor
    // of the band (acoustic-model.md 2.2).
    const auto correction = fromPointSource ? 1.0 / receiverSphereMeanFactor (radius / distanceM) : 1.0;
    const auto scale = 3.0 * (leave - enter) / (radius * radius * radius) * correction;
    const auto airFactors = air.energyFactors (arrivalM);
    SimulationBands energy;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        energy[band] = weight[band] * scale * airFactors[band];
    addToHistogram (arrivalM, energy, toVirtual / distanceM, result);
}

void RayTracer::addDiffuseRain (const Vec3& point, const Vec3& normal, double pathM, const SimulationBands& weight, double scattering, RayGroupResult& result) const
{
    const auto toListener = scene.listener.positionM - point;
    const auto squared = lengthSquared (toListener);
    const auto distanceM = std::sqrt (squared);
    const auto cosine = dot (normal, toListener) / distanceM;
    if (! (cosine > 0.0))
        return;

    const auto totalM = pathM + distanceM;
    if (totalM > maxPathM)
        return;

    // 4 w_b s cos(theta) / R^2 A_b(L + R).
    const auto scale = 4.0 * scattering * cosine / squared;
    const auto airFactors = air.energyFactors (totalM);
    SimulationBands energy;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        energy[band] = weight[band] * scale * airFactors[band];

    if (config.recordLargestDiffuseRain)
    {
        // Same bin as addToHistogram.
        const auto wetSeconds = totalM / speedOfSound - config.timeFrame.originSeconds;
        const auto bin = std::min (bins - 1, wetSeconds > 0.0 ? static_cast<std::size_t> (wetSeconds / config.binWidthSeconds) : std::size_t { 0 });
        auto& record = result.largestDiffuseRain[bin];
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            record[band] = std::max (record[band], energy[band]);
    }
    addToHistogram (totalM, energy, (point - scene.listener.positionM) / distanceM, result);
}

void RayTracer::addToHistogram (double pathM, const SimulationBands& energy, const Vec3& arrivalDirection, RayGroupResult& result) const
{
    // t_wet = path / c - origin (acoustic-model.md 5.1). No path is shorter
    // than the direct sound; an arrival before 0 by rounding goes to bin 0,
    // a path of exactly L_max to the last bin.
    const auto wetSeconds = pathM / speedOfSound - config.timeFrame.originSeconds;
    const auto bin = std::min (bins - 1, wetSeconds > 0.0 ? static_cast<std::size_t> (wetSeconds / config.binWidthSeconds) : std::size_t { 0 });

    const auto weights = stereoEnergyWeights (arrivalDirection, leftEar, config.stereoSeparation);
    SimulationBands left;
    SimulationBands right;
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        left[band] = weights.left * energy[band];
        right[band] = weights.right * energy[band];
    }
    result.histogram.add (HistogramChannel::mono, bin, energy);
    result.histogram.add (HistogramChannel::left, bin, left);
    result.histogram.add (HistogramChannel::right, bin, right);
}

RayGroupAccumulator::RayGroupAccumulator (const RayTracer& tracer)
{
    sum.accepted = tracer.accepted();
    sum.completed = true;
    sum.receiverRadiusM = tracer.receiverRadiusM();
    if (sum.accepted)
    {
        sum.histogram = EnergyHistogram (tracer.binCount(), tracer.settings().binWidthSeconds);
        if (tracer.settings().recordLargestDiffuseRain)
            sum.largestDiffuseRain.assign (tracer.binCount(), SimulationBands {});
    }
}

void RayGroupAccumulator::add (std::size_t group, RayGroupResult result)
{
    if (group < nextGroup || group >= RayTracingSettings::groupCount)
        return;
    if (group > nextGroup)
    {
        waiting.insert_or_assign (group, std::move (result));
        return;
    }

    fold (result);
    ++nextGroup;
    for (auto next = waiting.find (nextGroup); next != waiting.end(); next = waiting.find (nextGroup))
    {
        fold (next->second);
        waiting.erase (next);
        ++nextGroup;
    }
}

void RayGroupAccumulator::fold (RayGroupResult& result)
{
    sum.completed = sum.completed && result.completed;
    sum.histogram.add (result.histogram);
    sum.statistics.add (result.statistics);
    for (std::size_t bin = 0; bin < sum.largestDiffuseRain.size() && bin < result.largestDiffuseRain.size(); ++bin)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            sum.largestDiffuseRain[bin][band] = std::max (sum.largestDiffuseRain[bin][band], result.largestDiffuseRain[bin][band]);
    // In group order, so in ray order.
    sum.samplePaths.insert (sum.samplePaths.end(), std::make_move_iterator (result.samplePaths.begin()),
                            std::make_move_iterator (result.samplePaths.end()));
}

RayTracingResult RayGroupAccumulator::take()
{
    auto result = std::move (sum);
    result.completed = result.completed && complete();
    return result;
}

RayTracingResult traceRays (const SimulationScene& scene, const RayTracingSettings& settings,
                            const std::function<bool()>& keepGoing, const std::function<void (double)>& progress)
{
    const RayTracer tracer (scene, settings);
    RayGroupAccumulator accumulator (tracer);
    if (! tracer.accepted())
        return accumulator.take();

    for (std::size_t group = 0; group < RayTracingSettings::groupCount; ++group)
    {
        auto result = tracer.traceGroup (group, keepGoing);
        const auto completed = result.completed;
        accumulator.add (group, std::move (result));
        if (! completed)
            break;
        if (progress)
            progress (static_cast<double> (group + 1) / static_cast<double> (RayTracingSettings::groupCount));
    }
    return accumulator.take();
}

} // namespace spatial
