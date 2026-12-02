#include "spatial/IrTimeFrame.h"

#include "detail/Clamp.h"

namespace spatial
{

IrTimeFrame wetTimeFrame (const SimulationScene& scene, double irLengthSeconds) noexcept
{
    const auto directDistanceM = distance (scene.source.positionM, scene.listener.positionM);
    return { directDistanceM / scene.medium.speedOfSound(),
             detail::clampOrLow (irLengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds) };
}

} // namespace spatial
