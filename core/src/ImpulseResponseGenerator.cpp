#include "spatial/ImpulseResponseGenerator.h"

#include "spatial/ReflectionRenderer.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace spatial
{

namespace
{
IrTimeFrame clampedTimeFrame (const IrTimeFrame& frame) noexcept
{
    IrTimeFrame result;
    result.originSeconds = frame.originSeconds >= 0.0 && std::isfinite (frame.originSeconds) ? frame.originSeconds : 0.0;
    result.lengthSeconds = detail::clampOrLow (frame.lengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);
    return result;
}
} // namespace

std::vector<ImageSource> impulseResponseImageSources (const SimulationScene& scene, const RayTracingSettings& rayTracing)
{
    ImageSourceSettings imageSettings;
    imageSettings.maxOrder = rayTracing.imageSourceOrder;
    imageSettings.maxPathLengthM = clampedTimeFrame (rayTracing.timeFrame).maxPathLengthM (scene.medium.speedOfSound());
    return computeImageSources (scene, imageSettings);
}

ImpulseResponse generateImpulseResponse (const SimulationScene& scene, const RayTracingSettings& rayTracing,
                                         const EnergyHistogram& histogram, const ImpulseResponseSettings& settings)
{
    ImpulseResponse result;
    result.sampleRateHz = clampSampleRate (settings.sampleRateHz);
    result.timeFrame = clampedTimeFrame (rayTracing.timeFrame);

    if (! satisfiesPositionConstraints (scene))
        return result;
    result.accepted = true;

    const auto speedOfSound = scene.medium.speedOfSound();
    auto images = impulseResponseImageSources (scene, rayTracing);

    const auto headphones = settings.playback == PlaybackMode::headphones;
    // The headphone playback needs the HRTF at the IR's sample rate.
    const auto binaural = headphones && settings.hrtf != nullptr && settings.hrtf->sampleRateHz() == result.sampleRateHz;

    ReflectionRenderSettings render;
    render.sampleRateHz = result.sampleRateHz;
    render.timeFrame = result.timeFrame;
    const auto renderOrders = [&] (int minOrder, int maxOrder) {
        render.minOrder = minOrder;
        render.maxOrder = maxOrder;
        if (! headphones)
            return renderReflectionChannels (images, render, scene.listener.left(), rayTracing.stereoSeparation);

        IrChannels channels;
        channels[channelIndex (IrChannel::mono)] = renderReflections (images, render);
        if (binaural)
        {
            auto ears = renderBinauralReflections (images, render, scene.listener.orientation, *settings.hrtf);
            channels[channelIndex (IrChannel::left)] = std::move (ears[0]);
            channels[channelIndex (IrChannel::right)] = std::move (ears[1]);
        }
        return channels;
    };
    result.direct = renderOrders (0, 0);
    result.early = renderOrders (1, ImageSourceSettings::maxOrderLimit);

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
    if (headphones)
    {
        late.sideEnergy = LateSideEnergy::halfMono;
        if (binaural)
            late.sideCorrelation = settings.hrtf->interauralCoherence();
    }
    else
    {
        late.sideEnergy = LateSideEnergy::sideHistograms;
        late.sideCorrelation.reset();
    }
    auto lateReverb = renderLateReverb (histogram, late);
    if (headphones && ! binaural)
    {
        lateReverb.channels[channelIndex (IrChannel::left)].clear();
        lateReverb.channels[channelIndex (IrChannel::right)].clear();
    }
    result.late = std::move (lateReverb.channels);
    result.lateStatistics = lateReverb.statistics;
    result.imageSources = std::move (images);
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
