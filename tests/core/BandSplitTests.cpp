#include <spatial/BandSplit.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>

using Catch::Matchers::WithinAbs;
using spatial::exactBandFrequenciesHz;
using spatial::simulationBandCount;

TEST_CASE ("Band weights add up to 1 at every frequency", "[core][bands]")
{
    for (auto f = 0.0; f <= 30000.0; f += 7.3)
    {
        const auto weights = spatial::bandSplitWeights (f);
        auto sum = 0.0;
        auto nonZero = 0;
        for (const auto weight : weights)
        {
            CHECK (weight >= 0.0);
            CHECK (weight <= 1.0);
            sum += weight;
            nonZero += weight > 0.0 ? 1 : 0;
        }
        CAPTURE (f);
        CHECK_THAT (sum, WithinAbs (1.0, 1e-15));
        CHECK (nonZero <= 2); // only neighbouring bands overlap
    }
}

TEST_CASE ("Each band has weight 1 at its midband frequency and 1/2 halfway to the next", "[core][bands]")
{
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK_THAT (spatial::bandSplitWeights (exactBandFrequenciesHz[band])[band], WithinAbs (1.0, 1e-15));

        if (band + 1 < simulationBandCount)
        {
            // The geometric mean is halfway on the logarithmic axis.
            const auto between = std::sqrt (exactBandFrequenciesHz[band] * exactBandFrequenciesHz[band + 1]);
            const auto weights = spatial::bandSplitWeights (between);
            CHECK_THAT (weights[band], WithinAbs (0.5, 1e-12));
            CHECK_THAT (weights[band + 1], WithinAbs (0.5, 1e-12));
        }
    }
}

TEST_CASE ("The lowest and highest bands reach 0 Hz and beyond 16 kHz", "[core][bands]")
{
    CHECK (spatial::bandSplitWeights (0.0)[0] == 1.0);
    CHECK (spatial::bandSplitWeights (50.0)[0] == 1.0);
    CHECK (spatial::bandSplitWeights (-10.0)[0] == 1.0);
    CHECK (spatial::bandSplitWeights (std::numeric_limits<double>::quiet_NaN())[0] == 1.0);
    CHECK (spatial::bandSplitWeights (20000.0)[simulationBandCount - 1] == 1.0);
    CHECK (spatial::bandSplitWeights (std::numeric_limits<double>::infinity())[simulationBandCount - 1] == 1.0);
}

TEST_CASE ("A band weight falls steadily from its midband frequency", "[core][bands]")
{
    // Between 1 kHz and 2 kHz the 1 kHz weight decreases and the 2 kHz
    // weight increases, without jumps.
    auto previous = spatial::bandSplitWeights (exactBandFrequenciesHz[3]);
    for (auto f = exactBandFrequenciesHz[3] + 1.0; f < exactBandFrequenciesHz[4]; f += 1.0)
    {
        const auto weights = spatial::bandSplitWeights (f);
        CHECK (weights[3] <= previous[3]);
        CHECK (weights[4] >= previous[4]);
        CHECK (previous[3] - weights[3] < 0.003);
        previous = weights;
    }
}
