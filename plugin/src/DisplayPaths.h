#pragma once

// The paths the room view draws (docs/gui-design.md 3): the direct sound, the
// early reflections and the sample rays, all taken from the simulation's own
// results. Made on the management thread after the ray tracing and handed to
// the editor as a shared, read-only object (docs/threading-model.md 2). No
// JUCE types.

#include "SimulationSettings.h"

#include <spatial/ImageSourceEngine.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/Vec3.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace spatial::plugin
{

// The early reflections drawn: the strongest ones, at most this many
// (docs/gui-design.md 3, "上位 50 本").
inline constexpr std::size_t drawnReflectionCount = 50;

// The sample rays: the first rays of the ray tracing, up to their 4th
// reflection (docs/gui-design.md 3). Recorded in every ray tracing of the
// plug-in (makeRayTracingSettings).
inline constexpr std::uint64_t drawnRayCount = 32;
inline constexpr int drawnRayReflectionCount = 4;

// One image source's path for drawing.
struct DrawnReflection
{
    // The number of reflections (0: the direct sound).
    int order = 0;
    // The image's energy: the mean over the simulation bands of a_b^2
    // (ImageSource::amplitude, relative to the free field 1 m from the
    // source). Ranks the reflections.
    double energy = 0.0;
    double pathLengthM = 0.0;
    // t_wet of the arrival (acoustic-model.md 5.1).
    double arrivalSeconds = 0.0;
    // The source, each reflection point, the listener (reflectionPath).
    std::vector<Vec3> pointsM;
};

struct DisplayPaths
{
    explicit DisplayPaths (SimulationSettings settingsIn) : settings (std::move (settingsIn)) {}

    // The request whose ray tracing this is.
    std::uint64_t generation = 0;
    // The settings the paths were computed for (a drag request's: Draft,
    // shorter IR).
    SimulationSettings settings;

    // The image of order 0.
    std::optional<DrawnReflection> direct;
    // The strongest early reflections that reach the listener within T_ir,
    // strongest first (at most drawnReflectionCount).
    std::vector<DrawnReflection> reflections;
    // How many early reflections reach the listener within T_ir with some
    // sound (the drawn ones are the strongest of these).
    std::size_t audibleReflectionCount = 0;

    // The sample rays as the ray tracing followed them (RayPath), in ray
    // order.
    std::vector<RayPath> rays;
};

// The drawing data of one simulation. images are the image sources the IR is
// made from (impulseResponseImageSources), rays the ray tracing's sample
// paths; timeFrame is the ray tracing's (after clamping).
[[nodiscard]] DisplayPaths makeDisplayPaths (const SimulationSettings& settings, std::span<const ImageSource> images, std::vector<RayPath> rays,
                                             const IrTimeFrame& timeFrame, std::uint64_t generation);

// The energy that ranks the reflections (DrawnReflection::energy).
[[nodiscard]] double imageEnergy (const ImageSource& image) noexcept;

// How paths compare with the settings the simulation is asked for now
// (SpatialReverbProcessor::requestedSpaceSettings: during a drag, the drag
// request's). The room view draws paths that are not current faintly, and
// says which of the two they are (docs/gui-design.md 10.2).
enum class PathsState
{
    // Made with these settings (the playback mode does not count: it moves
    // no path).
    current,
    // Made for another scene: another room, material, position, orientation
    // or air.
    otherScene,
    // The same scene, other conditions: the quality (the rays), the IR length
    // (which reflections sound) or another computation detail.
    otherConditions
};
[[nodiscard]] PathsState pathsState (const DisplayPaths& paths, const SimulationSettings& requested) noexcept;

} // namespace spatial::plugin
