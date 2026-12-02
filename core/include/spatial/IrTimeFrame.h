#pragma once

#include "spatial/SimulationScene.h"

namespace spatial
{

// The time axis of an impulse response (docs/acoustic-model.md 5.1).
// Sample n of the IR is at the emission time originSeconds + n / fs.
struct IrTimeFrame
{
    // Allowed IR lengths (acoustic-model.md 5.5).
    static constexpr double minLengthSeconds = 0.1;
    static constexpr double maxLengthSeconds = 10.0;

    // Emission time at t = 0 of the IR: d_direct / c for the Wet IR, so
    // that t = 0 is when the direct sound reaches the listener (t_wet).
    double originSeconds = 0.0;

    // T_ir, measured from the origin.
    double lengthSeconds = 1.0;

    // L_max = c (origin + T_ir): the longest path that still arrives
    // within the IR.
    [[nodiscard]] double maxPathLengthM (double speedOfSoundMetresPerSecond) const noexcept
    {
        return speedOfSoundMetresPerSecond * (originSeconds + lengthSeconds);
    }
};

// The frame of the Wet IR of a scene: origin d_direct / c, length clamped
// into the allowed range (NaN becomes the minimum).
[[nodiscard]] IrTimeFrame wetTimeFrame (const SimulationScene& scene, double irLengthSeconds) noexcept;

} // namespace spatial
