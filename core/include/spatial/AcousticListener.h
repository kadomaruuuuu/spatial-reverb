#pragma once

#include "spatial/Orientation.h"
#include "spatial/Vec3.h"

namespace spatial
{

// The listening point. The orientation decides the left/right weights of
// the stereo IR (docs/acoustic-model.md 5.3, from Step 5 on).
struct AcousticListener
{
    Vec3 positionM;
    Orientation orientation;

    [[nodiscard]] Vec3 forward() const noexcept { return forwardDirection (orientation); }
};

} // namespace spatial
