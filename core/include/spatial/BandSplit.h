#pragma once

#include "spatial/FrequencyBands.h"

namespace spatial
{

// Weights W_b(f) of the 8 simulation bands at the frequency f
// (docs/acoustic-model.md 5.2 and 5.4). The bands overlap along a cosine
// curve on a logarithmic frequency axis: between two neighbouring exact
// midband frequencies f_b < f < f_(b+1), with
//   x = log(f / f_b) / log(f_(b+1) / f_b),
//   W_b = cos^2(pi x / 2),  W_(b+1) = sin^2(pi x / 2),
// and every other weight 0. Up to the lowest midband frequency (from 0 Hz)
// band 0 has weight 1; from the highest one up, band 7 has weight 1. The
// weights add up to 1 at every frequency. NaN is treated as 0 Hz.
[[nodiscard]] SimulationBands bandSplitWeights (double frequencyHz) noexcept;

} // namespace spatial
