#pragma once

#include "spatial/Orientation.h"
#include "spatial/Vec3.h"

namespace spatial
{

// The listening point. The orientation decides the left/right weights of
// the stereo IR (docs/acoustic-model.md 5.3).
struct AcousticListener
{
    Vec3 positionM;
    Orientation orientation;

    [[nodiscard]] Vec3 forward() const noexcept { return forwardDirection (orientation); }
    [[nodiscard]] Vec3 left() const noexcept { return leftDirection (orientation); }
};

// Energy weights of the left and right channels for sound arriving from
// arrivalDirection (unit vector from the listener towards where the sound
// comes from), acoustic-model.md 5.3:
//   g_L^2 = (1 + k (u . l)) / 2,  g_R^2 = (1 - k (u . l)) / 2
// with the separation k in [0, 1] and the left ear direction l. They are
// never negative and always add up to 1.
struct StereoEnergyWeights
{
    double left = 0.5;
    double right = 0.5;
};

inline constexpr double minStereoSeparation = 0.0;
inline constexpr double maxStereoSeparation = 1.0;
inline constexpr double defaultStereoSeparation = 0.8;

[[nodiscard]] constexpr StereoEnergyWeights stereoEnergyWeights (const Vec3& arrivalDirection, const Vec3& leftEar, double separation) noexcept
{
    const auto left = 0.5 * (1.0 + separation * dot (arrivalDirection, leftEar));
    return { left, 1.0 - left };
}

} // namespace spatial
