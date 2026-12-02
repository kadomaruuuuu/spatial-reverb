#pragma once

#include "spatial/FrequencyBands.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace spatial::detail
{

// Zero-phase band filters H_b(f) on the grid of an FFT of size fftSize:
// bin k is at the frequency min(k, fftSize - k) fs / fftSize, so H is real
// and even and a filtered real signal stays real. At most two neighbouring
// bands may be non-zero at any frequency (true of bandSplitWeights and of
// the analysis bands), so the table keeps the lower one with its weight and
// the weight of the next band.
class BandFilterTable
{
public:
    // weights (frequencyHz) returns the 8 band weights at a frequency.
    template <typename Weights>
    BandFilterTable (std::size_t fftSize, double sampleRateHz, Weights&& weights)
        : lowerBand (fftSize / 2 + 1), lowerWeight (fftSize / 2 + 1), upperWeight (fftSize / 2 + 1), size (fftSize)
    {
        for (std::size_t bin = 0; bin <= fftSize / 2; ++bin)
        {
            const SimulationBands values = weights (static_cast<double> (bin) * sampleRateHz / static_cast<double> (fftSize));
            std::size_t band = 0;
            while (band + 1 < simulationBandCount && values[band] == 0.0)
                ++band;
            lowerBand[bin] = static_cast<std::uint8_t> (band);
            lowerWeight[bin] = values[band];
            upperWeight[bin] = band + 1 < simulationBandCount ? values[band + 1] : 0.0;
        }
    }

    // H_b at FFT bin k (0 <= k < fftSize).
    [[nodiscard]] double at (std::size_t band, std::size_t bin) const noexcept
    {
        const auto folded = std::min (bin, size - bin);
        const auto lower = static_cast<std::size_t> (lowerBand[folded]);
        if (band == lower)
            return lowerWeight[folded];
        if (band == lower + 1)
            return upperWeight[folded];
        return 0.0;
    }

private:
    std::vector<std::uint8_t> lowerBand;
    std::vector<double> lowerWeight;
    std::vector<double> upperWeight;
    std::size_t size = 0;
};

} // namespace spatial::detail
