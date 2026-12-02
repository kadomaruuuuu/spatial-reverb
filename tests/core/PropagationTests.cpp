#include <spatial/Medium.h>
#include <spatial/Propagation.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

using Catch::Matchers::WithinRel;

TEST_CASE ("Delay is distance over the speed of sound", "[core][propagation]")
{
    CHECK (spatial::propagationDelaySeconds (343.0, 343.0) == 1.0);
    CHECK (spatial::propagationDelaySeconds (0.0, 343.0) == 0.0);

    // 10 m at 20 degrees Celsius: 10 / 343.2146 s = 29.1363 ms.
    const spatial::Medium air (20.0, 50.0);
    CHECK_THAT (spatial::propagationDelaySeconds (10.0, air.speedOfSound()), WithinRel (0.0291363, 1e-5));
}

TEST_CASE ("Doubling the distance halves the pressure and quarters the energy", "[core][propagation]")
{
    CHECK (spatial::distanceAmplitudeFactor (1.0) == 1.0);
    CHECK (spatial::distanceEnergyFactor (1.0) == 1.0);
    CHECK (spatial::distanceAmplitudeFactor (2.0) == 0.5);
    CHECK (spatial::distanceEnergyFactor (2.0) == 0.25);

    for (const auto distanceM : { 0.2, 0.7, 3.0, 17.5, 173.0 })
    {
        CAPTURE (distanceM);
        CHECK_THAT (spatial::distanceAmplitudeFactor (2.0 * distanceM), WithinRel (0.5 * spatial::distanceAmplitudeFactor (distanceM), 1e-15));
        CHECK_THAT (spatial::distanceEnergyFactor (2.0 * distanceM), WithinRel (0.25 * spatial::distanceEnergyFactor (distanceM), 1e-15));

        // Energy is the squared pressure.
        const auto amplitude = spatial::distanceAmplitudeFactor (distanceM);
        CHECK_THAT (spatial::distanceEnergyFactor (distanceM), WithinRel (amplitude * amplitude, 1e-15));
    }

    // -6.02 dB per doubling of the distance.
    static_assert (spatial::distanceEnergyFactor (4.0) == 1.0 / 16.0);
}
