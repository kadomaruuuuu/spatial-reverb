#include "spatial/ImpulseResponseGenerator.h"

#include "spatial/ReflectionRenderer.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace spatial
{

ImpulseResponse generateImpulseResponse (const SimulationScene& scene, const RayTracingSettings& rayTracing,
                                         const EnergyHistogram& histogram, const ImpulseResponseSettings& settings)
{
    ImpulseResponse result;
    result.sampleRateHz = clampSampleRate (settings.sampleRateHz);
    result.timeFrame.originSeconds = rayTracing.timeFrame.originSeconds >= 0.0 && std::isfinite (rayTracing.timeFrame.originSeconds)
                                       ? rayTracing.timeFrame.originSeconds
                                       : 0.0;
    result.timeFrame.lengthSeconds = detail::clampOrLow (rayTracing.timeFrame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);

    if (! satisfiesPositionConstraints (scene))
        return result;
    result.accepted = true;

    const auto speedOfSound = scene.medium.speedOfSound();
    ImageSourceSettings imageSettings;
    imageSettings.maxOrder = rayTracing.imageSourceOrder;
    imageSettings.maxPathLengthM = result.timeFrame.maxPathLengthM (speedOfSound);
    const auto images = computeImageSources (scene, imageSettings);

    const auto leftEar = scene.listener.left();
    ReflectionRenderSettings render;
    render.sampleRateHz = result.sampleRateHz;
    render.timeFrame = result.timeFrame;
    render.minOrder = 0;
    render.maxOrder = 0;
    result.direct = renderReflectionChannels (images, render, leftEar, rayTracing.stereoSeparation);

    render.minOrder = 1;
    render.maxOrder = ImageSourceSettings::maxOrderLimit;
    result.early = renderReflectionChannels (images, render, leftEar, rayTracing.stereoSeparation);

    // The first reflection: the earliest image of order 1 or more that
    // carries sound in at least one band. A face that absorbs or scatters
    // everything leaves its images silent; they do not count.
    for (const auto& image : images)
    {
        if (image.order < 1 || std::none_of (image.amplitude.begin(), image.amplitude.end(), [] (double a) { return a > 0.0; }))
            continue;
        const auto arrival = image.arrivalTimeSeconds - result.timeFrame.originSeconds;
        if (arrival < result.timeFrame.lengthSeconds && (! result.firstReflectionSeconds || arrival < *result.firstReflectionSeconds))
            result.firstReflectionSeconds = arrival;
    }

    auto late = settings.late;
    late.sampleRateHz = result.sampleRateHz;
    late.timeFrame = result.timeFrame;
    late.roomVolumeM3 = scene.room.volume();
    late.speedOfSoundMetresPerSecond = speedOfSound;
    late.seed = rayTracing.seed;
    auto lateReverb = renderLateReverb (histogram, late);
    result.late = std::move (lateReverb.channels);
    result.lateStatistics = lateReverb.statistics;
    return result;
}

ImpulseResponse simulateImpulseResponse (const SimulationScene& scene, const RayTracingSettings& rayTracing,
                                         const ImpulseResponseSettings& settings,
                                         const std::function<bool()>& keepGoing,
                                         const std::function<void (double)>& progress)
{
    const RayTracer tracer (scene, rayTracing);
    const auto traced = traceRays (scene, rayTracing, keepGoing, progress);
    if (! traced.accepted || ! traced.completed)
    {
        ImpulseResponse rejected;
        rejected.sampleRateHz = clampSampleRate (settings.sampleRateHz);
        rejected.timeFrame = tracer.settings().timeFrame;
        return rejected;
    }
    return generateImpulseResponse (scene, tracer.settings(), traced.histogram, settings);
}

std::vector<float> mixWaveforms (std::span<const std::span<const float>> parts)
{
    std::size_t length = 0;
    for (const auto& part : parts)
        length = std::max (length, part.size());

    std::vector<float> sum (length, 0.0f);
    for (const auto& part : parts)
        for (std::size_t n = 0; n < part.size(); ++n)
            sum[n] += part[n];
    return sum;
}

std::vector<float> combineParts (const ImpulseResponse& response, IrChannel channel, bool withDirect, bool withEarly, bool withLate)
{
    const auto index = channelIndex (channel);
    std::array<std::span<const float>, 3> parts;
    std::size_t count = 0;
    if (withDirect)
        parts[count++] = response.direct[index];
    if (withEarly)
        parts[count++] = response.early[index];
    if (withLate)
        parts[count++] = response.late[index];
    return mixWaveforms (std::span<const std::span<const float>> (parts.data(), count));
}

} // namespace spatial
