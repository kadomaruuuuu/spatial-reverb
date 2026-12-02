#pragma once

#include "spatial/Orientation.h"
#include "spatial/Vec3.h"

namespace spatial
{

// An omnidirectional point source. The orientation is kept for a future
// directivity model and has no effect yet (docs/architecture.md 3.1).
struct AcousticSource
{
    Vec3 positionM;
    Orientation orientation;
};

} // namespace spatial
