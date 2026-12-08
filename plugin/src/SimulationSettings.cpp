#include "SimulationSettings.h"

#include "DisplayPaths.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/IrTimeFrame.h>

#include <array>
#include <cmath>
#include <numbers>

namespace spatial::plugin
{

QualityPreset effectiveRayCounts (const SimulationSettings& settings) noexcept
{
    auto counts = qualityPreset (settings.quality);
    if (settings.customRayCount)
        counts.rayCount = *settings.customRayCount;
    if (settings.customMaxReflections)
        counts.maxReflections = *settings.customMaxReflections;
    return counts;
}

bool hasCustomQuality (const SimulationSettings& settings) noexcept
{
    const auto preset = qualityPreset (settings.quality);
    const auto counts = effectiveRayCounts (settings);
    return counts.rayCount != preset.rayCount || counts.maxReflections != preset.maxReflections;
}

RayTracingSettings makeRayTracingSettings (const SimulationSettings& settings)
{
    RayTracingSettings result;
    const auto counts = effectiveRayCounts (settings);
    result.rayCount = counts.rayCount;
    result.maxReflections = counts.maxReflections;
    result.receiverRadiusM = settings.receiverRadiusM;
    result.energyThreshold = settings.energyThreshold;
    result.imageSourceOrder = settings.imageSourceOrder;
    result.stereoSeparation = settings.stereoSeparation;
    result.seed = settings.seed;
    result.timeFrame = wetTimeFrame (settings.scene, settings.irLengthSeconds);
    // The sample rays of the room view (DisplayPaths.h). They change no
    // other result.
    result.sampleRayCount = drawnRayCount;
    result.sampleReflectionCount = drawnRayReflectionCount;
    return result;
}

namespace
{
bool sameCoefficients (const AcousticMaterial& a, const AcousticMaterial& b) noexcept
{
    // Exact comparison on purpose: any change of a coefficient changes the IR.
    for (std::size_t band = 0; band < a.absorption.size(); ++band)
        if (std::abs (a.absorption[band] - b.absorption[band]) > 0.0)
            return false;
    return ! (std::abs (a.scattering - b.scattering) > 0.0);
}

bool sameValue (double a, double b) noexcept
{
    return ! (std::abs (a - b) > 0.0);
}

// The core types' defaulted operator== compares doubles, which Clang's
// -Wfloat-equal reports where it is instantiated; compare the members here.
bool samePoint (const Vec3& a, const Vec3& b) noexcept
{
    return sameValue (a.x, b.x) && sameValue (a.y, b.y) && sameValue (a.z, b.z);
}
} // namespace

bool sameScene (const SimulationScene& sceneA, const SimulationScene& sceneB) noexcept
{
    const auto dimensionsA = sceneA.room.dimensions();
    const auto dimensionsB = sceneB.room.dimensions();
    if (! sameValue (dimensionsA.widthM, dimensionsB.widthM) || ! sameValue (dimensionsA.depthM, dimensionsB.depthM)
        || ! sameValue (dimensionsA.heightM, dimensionsB.heightM))
        return false;
    for (const auto face : allFaces)
        if (! sameCoefficients (sceneA.room.material (face), sceneB.room.material (face)))
            return false;

    return samePoint (sceneA.source.positionM, sceneB.source.positionM)
        && samePoint (sceneA.listener.positionM, sceneB.listener.positionM)
        && sameValue (sceneA.listener.orientation.yawDegrees, sceneB.listener.orientation.yawDegrees)
        && sameValue (sceneA.listener.orientation.pitchDegrees, sceneB.listener.orientation.pitchDegrees)
        && sameValue (sceneA.medium.temperatureC(), sceneB.medium.temperatureC())
        && sameValue (sceneA.medium.relativeHumidityPercent(), sceneB.medium.relativeHumidityPercent());
}

bool sameRayTracingInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept
{
    return sameScene (a.scene, b.scene)
        && effectiveRayCounts (a).rayCount == effectiveRayCounts (b).rayCount
        && effectiveRayCounts (a).maxReflections == effectiveRayCounts (b).maxReflections
        && sameValue (a.receiverRadiusM, b.receiverRadiusM)
        && sameValue (a.energyThreshold, b.energyThreshold)
        && sameValue (a.irLengthSeconds, b.irLengthSeconds)
        && a.seed == b.seed
        && a.imageSourceOrder == b.imageSourceOrder
        && sameValue (a.stereoSeparation, b.stereoSeparation);
}

bool sameWaveInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept
{
    if (! sameWaveAcousticsEffect (a.waveAcoustics, b.waveAcoustics))
        return false;
    if (! a.waveAcoustics.enabled)
        return true;
    return sameScene (a.scene, b.scene) && sameValue (a.irLengthSeconds, b.irLengthSeconds);
}

bool sameImpulseResponseInputs (const SimulationSettings& a, const SimulationSettings& b) noexcept
{
    return sameRayTracingInputs (a, b) && a.playback == b.playback && sameWaveInputs (a, b)
        && (! a.waveAcoustics.enabled || a.audition == b.audition);
}

SimulationSettings defaultSimulationSettings()
{
    // The options of room 03 in scripts/render-listening-irs.sh:
    // --room 7.0,6.0,3.2 --material wood --left absorber_panel
    // --ceiling absorber_panel --scattering 0.3
    // --source 2.0,2.0,1.5 --listener 5.0,4.2,1.5
    constexpr auto scattering = 0.3;
    const auto custom = [] (const char* id) {
        const auto* preset = findPresetMaterial (id);
        return makeCustomMaterial (preset->name, preset->absorption, scattering);
    };

    std::array<AcousticMaterial, faceCount> materials;
    materials.fill (custom ("wood"));
    materials[faceIndex (Face::left)] = custom ("absorber_panel");
    materials[faceIndex (Face::ceiling)] = custom ("absorber_panel");

    SimulationSettings settings { SimulationScene { RoomModel ({ 7.0, 6.0, 3.2 }, materials), {}, {}, Medium (20.0, 50.0) } };
    settings.scene.source.positionM = { 2.0, 2.0, 1.5 };
    settings.scene.listener.positionM = { 5.0, 4.2, 1.5 };
    settings.scene = applyPositionConstraints (settings.scene);

    // Facing the source horizontally; forward = (-sin yaw, cos yaw), as in
    // the CLI.
    const auto towards = settings.scene.source.positionM - settings.scene.listener.positionM;
    settings.scene.listener.orientation.yawDegrees = std::atan2 (-towards.x, towards.y) * 180.0 / std::numbers::pi;
    settings.scene.listener.orientation.pitchDegrees = 0.0;

    settings.quality = SimulationQuality::normal;
    settings.irLengthSeconds = 2.0;
    settings.playback = PlaybackMode::speakers;
    return settings;
}

} // namespace spatial::plugin
