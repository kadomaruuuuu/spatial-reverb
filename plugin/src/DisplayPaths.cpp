#include "DisplayPaths.h"

#include <spatial/FrequencyBands.h>

#include <algorithm>

namespace spatial::plugin
{

double imageEnergy (const ImageSource& image) noexcept
{
    auto sum = 0.0;
    for (const auto amplitude : image.amplitude)
        sum += amplitude * amplitude;
    return sum / static_cast<double> (simulationBandCount);
}

namespace
{
DrawnReflection drawn (const SimulationScene& scene, const ImageSource& image, const IrTimeFrame& timeFrame)
{
    DrawnReflection result;
    result.order = image.order;
    result.energy = imageEnergy (image);
    result.pathLengthM = image.pathLengthM;
    result.arrivalSeconds = image.arrivalTimeSeconds - timeFrame.originSeconds;
    result.pointsM = reflectionPath (scene.room.dimensions(), image, scene.listener.positionM).pointsM;
    return result;
}
} // namespace

DisplayPaths makeDisplayPaths (const SimulationSettings& settings, std::span<const ImageSource> images, std::vector<RayPath> rays,
                               const IrTimeFrame& timeFrame, std::uint64_t generation)
{
    DisplayPaths result (settings);
    result.generation = generation;
    result.rays = std::move (rays);

    const auto& scene = settings.scene;
    std::vector<const ImageSource*> audible;
    for (const auto& image : images)
    {
        if (image.order == 0)
        {
            result.direct = drawn (scene, image, timeFrame);
            continue;
        }
        // As the IR's first reflection counts them: some sound in some band,
        // arriving within T_ir.
        if (imageEnergy (image) > 0.0 && image.arrivalTimeSeconds - timeFrame.originSeconds < timeFrame.lengthSeconds)
            audible.push_back (&image);
    }
    result.audibleReflectionCount = audible.size();

    // Strongest first; equal energies by the shorter path, then in the
    // image list's order (stable).
    std::stable_sort (audible.begin(), audible.end(), [] (const ImageSource* a, const ImageSource* b) {
        const auto energyA = imageEnergy (*a);
        const auto energyB = imageEnergy (*b);
        if (energyA > energyB || energyB > energyA)
            return energyA > energyB;
        return a->pathLengthM < b->pathLengthM;
    });
    const auto count = std::min (audible.size(), drawnReflectionCount);
    result.reflections.reserve (count);
    for (std::size_t i = 0; i < count; ++i)
        result.reflections.push_back (drawn (scene, *audible[i], timeFrame));
    return result;
}

bool pathsMatch (const DisplayPaths& paths, const SimulationSettings& settings) noexcept
{
    // What a drag request changes (PluginProcessor::dragRequestSettings) and
    // the playback mode do not move a path.
    auto drawnFor = paths.settings;
    drawnFor.quality = settings.quality;
    drawnFor.customRayCount = settings.customRayCount;
    drawnFor.customMaxReflections = settings.customMaxReflections;
    drawnFor.irLengthSeconds = settings.irLengthSeconds;
    drawnFor.playback = settings.playback;
    return sameRayTracingInputs (drawnFor, settings);
}

} // namespace spatial::plugin
