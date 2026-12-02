#include "spatial/BandSplit.h"

#include <cmath>
#include <cstddef>
#include <numbers>

namespace spatial
{

SimulationBands bandSplitWeights (double frequencyHz) noexcept
{
    SimulationBands weights {};
    constexpr auto last = simulationBandCount - 1;

    if (! (frequencyHz > exactBandFrequenciesHz[0]))
    {
        weights[0] = 1.0;
        return weights;
    }

    if (frequencyHz >= exactBandFrequenciesHz[last])
    {
        weights[last] = 1.0;
        return weights;
    }

    std::size_t band = 0;
    while (frequencyHz >= exactBandFrequenciesHz[band + 1])
        ++band;

    const auto x = std::log (frequencyHz / exactBandFrequenciesHz[band])
                 / std::log (exactBandFrequenciesHz[band + 1] / exactBandFrequenciesHz[band]);
    const auto c = std::cos (0.5 * std::numbers::pi * x);
    weights[band] = c * c;
    weights[band + 1] = 1.0 - c * c;
    return weights;
}

} // namespace spatial
