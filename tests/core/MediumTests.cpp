#include <spatial/FrequencyBands.h>
#include <spatial/Medium.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::Medium;
using spatial::SimulationBands;

namespace
{
// ISO 9613-1:1993 table 1: attenuation coefficient in dB/km at 101.325 kPa
// for the exact midband frequencies, relative humidity 10, 15, 20, 30, ...,
// 100 %. Read from the iTeh sample of the French edition (docs/references.md
// R5): the 0 and 10 degree tables on the page images, the -20 and 15 degree
// rows from the sample's text layer (OCR; plain misreadings such as "ll"
// for "11" corrected, rows with unreadable entries left out). The sample
// has no table above 15 degrees.
constexpr std::array<double, 11> tableHumiditiesPercent { 10, 15, 20, 30, 40, 50, 60, 70, 80, 90, 100 };

struct TableRow
{
    double temperatureC;
    std::size_t band; // index into exactBandFrequenciesHz
    std::array<double, 11> decibelsPerKilometre;
};

constexpr TableRow isoTable[] = {
    { -20.0, 0, { 1.20, 1.43, 1.49, 1.28, 0.998, 0.776, 0.622, 0.514, 0.439, 0.384, 0.344 } },
    { -20.0, 3, { 1.65, 2.34, 3.16, 5.11, 7.21, 9.14, 10.6, 11.5, 11.7, 11.6, 11.1 } },
    { -20.0, 5, { 3.86, 4.56, 5.42, 7.54, 10.2, 13.2, 16.6, 20.2, 24.0, 27.8, 31.4 } },
    { -20.0, 6, { 10.9, 11.6, 12.4, 14.6, 17.2, 20.3, 23.9, 27.8, 32.0, 36.5, 41.1 } },

    { 0.0, 0, { 1.30, 0.818, 0.614, 0.469, 0.427, 0.411, 0.401, 0.390, 0.379, 0.367, 0.354 } },
    { 0.0, 1, { 4.00, 2.63, 1.85, 1.17, 0.922, 0.821, 0.779, 0.763, 0.759, 0.760, 0.761 } },
    { 0.0, 2, { 9.25, 8.14, 6.16, 3.73, 2.63, 2.08, 1.78, 1.61, 1.51, 1.45, 1.42 } },
    { 0.0, 3, { 14.0, 18.3, 17.7, 12.7, 9.00, 6.83, 5.50, 4.64, 4.06, 3.66, 3.37 } },
    { 0.0, 4, { 16.6, 27.2, 34.6, 36.0, 29.8, 23.8, 19.3, 16.1, 13.8, 12.1, 10.8 } },
    { 0.0, 5, { 19.0, 32.6, 47.0, 69.0, 75.2, 71.0, 63.3, 55.5, 48.8, 43.2, 38.6 } },
    { 0.0, 6, { 26.4, 40.9, 58.1, 95.2, 127.0, 147.0, 154.0, 153.0, 147.0, 138.0, 129.0 } },

    { 10.0, 0, { 0.788, 0.623, 0.579, 0.551, 0.522, 0.486, 0.447, 0.411, 0.378, 0.348, 0.322 } },
    { 10.0, 1, { 2.29, 1.48, 1.20, 1.05, 1.04, 1.05, 1.05, 1.04, 1.02, 0.996, 0.963 } },
    { 10.0, 2, { 7.52, 4.59, 3.27, 2.28, 1.98, 1.90, 1.90, 1.93, 1.97, 2.00, 2.03 } },
    { 10.0, 3, { 21.6, 15.4, 11.0, 6.77, 5.07, 4.26, 3.86, 3.66, 3.57, 3.54, 3.55 } },
    { 10.0, 4, { 42.3, 43.8, 36.2, 23.5, 16.8, 13.2, 11.0, 9.66, 8.76, 8.14, 7.71 } },
    { 10.0, 5, { 57.3, 84.0, 91.5, 76.6, 59.0, 46.7, 38.4, 32.8, 28.7, 25.7, 23.5 } },
    { 10.0, 6, { 69.4, 115.0, 154.0, 187.0, 177.0, 155.0, 134.0, 117.0, 103.0, 92.4, 83.7 } },

    { 15.0, 0, { 0.735, 0.667, 0.647, 0.601, 0.539, 0.479, 0.426, 0.381, 0.343, 0.312, 0.285 } },
    { 15.0, 2, { 5.58, 3.49, 2.70, 2.23, 2.18, 2.24, 2.31, 2.36, 2.40, 2.41, 2.41 } },
    { 15.0, 5, { 87.3, 99.9, 88.8, 62.0, 45.7, 36.2, 30.3, 26.4, 23.7, 21.7, 20.3 } },
    { 15.0, 6, { 114.0, 174.0, 202.0, 190.0, 156.0, 129.0, 108.0, 93.7, 82.8, 74.6, 68.1 } },
};

// The table prints 3 significant digits: allow half a unit of the last
// digit, plus 2 % of that for the rounding of the printed value itself.
double halfLastDigit (double tableValue)
{
    const auto lastDigit = std::pow (10.0, std::floor (std::log10 (tableValue)) - 2.0);
    return 0.51 * lastDigit;
}
} // namespace

TEST_CASE ("Speed of sound follows c = 331.3 sqrt(1 + T / 273.15)", "[core][medium]")
{
    CHECK (spatial::speedOfSoundMetresPerSecond (0.0) == 331.3);
    CHECK_THAT (spatial::speedOfSoundMetresPerSecond (20.0), WithinAbs (343.2146, 1e-4));
    CHECK_THAT (spatial::speedOfSoundMetresPerSecond (50.0), WithinAbs (360.3487, 1e-4));
    CHECK_THAT (spatial::speedOfSoundMetresPerSecond (-20.0), WithinAbs (318.9406, 1e-4));
}

TEST_CASE ("The exact band frequencies are 1000 * 10^(3k/10) Hz", "[core][medium][bands]")
{
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        const auto k = static_cast<double> (band) - 3.0;
        CHECK_THAT (spatial::exactBandFrequenciesHz[band], WithinRel (1000.0 * std::pow (10.0, 3.0 * k / 10.0), 1e-14));
        // Within 1 % of the nominal frequency.
        CHECK_THAT (spatial::exactBandFrequenciesHz[band], WithinRel (spatial::nominalBandFrequenciesHz[band], 0.01));
    }
}

TEST_CASE ("Air absorption matches ISO 9613-1 table 1", "[core][medium][iso9613]")
{
    for (const auto& row : isoTable)
    {
        for (std::size_t column = 0; column < tableHumiditiesPercent.size(); ++column)
        {
            const auto frequencyHz = spatial::exactBandFrequenciesHz[row.band];
            const auto humidityPercent = tableHumiditiesPercent[column];
            const auto expected = row.decibelsPerKilometre[column];
            const auto computed = 1000.0 * spatial::airAbsorptionDecibelsPerMetre (frequencyHz, row.temperatureC, humidityPercent);

            CAPTURE (row.temperatureC, spatial::nominalBandFrequenciesHz[row.band], humidityPercent);
            CHECK_THAT (computed, WithinAbs (expected, halfLastDigit (expected)));
        }
    }
}

TEST_CASE ("Air absorption stays finite and positive over the whole range", "[core][medium]")
{
    for (auto temperatureC = Medium::minTemperatureC; temperatureC <= Medium::maxTemperatureC; temperatureC += 5.0)
    {
        for (auto humidityPercent = 0.0; humidityPercent <= 100.0; humidityPercent += 10.0)
        {
            for (const auto frequencyHz : spatial::exactBandFrequenciesHz)
            {
                const auto alpha = spatial::airAbsorptionDecibelsPerMetre (frequencyHz, temperatureC, humidityPercent);
                CAPTURE (temperatureC, humidityPercent, frequencyHz);
                REQUIRE (std::isfinite (alpha));
                REQUIRE (alpha > 0.0);
            }
        }
    }
}

TEST_CASE ("A medium keeps its values and computes its bands", "[core][medium]")
{
    const Medium standard;
    CHECK (standard.temperatureC() == 20.0);
    CHECK (standard.relativeHumidityPercent() == 50.0);
    CHECK (standard.speedOfSound() == spatial::speedOfSoundMetresPerSecond (20.0));

    const Medium medium (10.0, 70.0);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        CHECK (medium.airAbsorptionDecibelsPerMetre()[band]
               == spatial::airAbsorptionDecibelsPerMetre (spatial::exactBandFrequenciesHz[band], 10.0, 70.0));

    // Higher bands are absorbed more strongly in ordinary room air.
    for (std::size_t band = 1; band < spatial::simulationBandCount; ++band)
        CHECK (standard.airAbsorptionDecibelsPerMetre()[band] > standard.airAbsorptionDecibelsPerMetre()[band - 1]);
}

TEST_CASE ("Temperature and humidity are clamped to the supported range", "[core][medium]")
{
    CHECK (Medium (-30.0, 50.0).temperatureC() == -20.0);
    CHECK (Medium (60.0, 50.0).temperatureC() == 50.0);
    CHECK (Medium (20.0, -5.0).relativeHumidityPercent() == 0.0);
    CHECK (Medium (20.0, 120.0).relativeHumidityPercent() == 100.0);

    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const Medium broken (nan, nan);
    CHECK (broken.temperatureC() == -20.0);
    CHECK (broken.relativeHumidityPercent() == 0.0);
    CHECK (std::isfinite (broken.speedOfSound()));
    for (const auto alpha : broken.airAbsorptionDecibelsPerMetre())
        CHECK (std::isfinite (alpha));
}

namespace
{
// 10 log10(a / b): the level difference in dB.
double levelDifference (double a, double b)
{
    return 10.0 * std::log10 (a / b);
}

// The band factor by the definition: the mean of 10^(-alpha(f_i) d / 10)
// over the pure tones of the band, from the free function.
double bandFactorByDefinition (std::size_t band, double distanceM, double temperatureC, double humidityPercent)
{
    auto sum = 0.0;
    for (std::size_t i = 0; i < spatial::airSubBandCount; ++i)
    {
        const auto alpha = spatial::airAbsorptionDecibelsPerMetre (spatial::airSubBandFrequencyHz (band, i), temperatureC, humidityPercent);
        sum += std::pow (10.0, -alpha * distanceM / 10.0);
    }
    return sum / static_cast<double> (spatial::airSubBandCount);
}
} // namespace

TEST_CASE ("The pure tones of a band split it into equal logarithmic slices", "[core][medium]")
{
    constexpr auto count = static_cast<double> (spatial::airSubBandCount);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CAPTURE (band);
        const auto midbandHz = spatial::exactBandFrequenciesHz[band];
        const auto lowerEdgeHz = midbandHz * std::pow (10.0, -0.15);
        const auto upperEdgeHz = midbandHz * std::pow (10.0, 0.15);
        auto logSum = 0.0;
        for (std::size_t i = 0; i < spatial::airSubBandCount; ++i)
        {
            CAPTURE (i);
            const auto frequencyHz = spatial::airSubBandFrequencyHz (band, i);
            CHECK (frequencyHz > lowerEdgeHz);
            CHECK (frequencyHz < upperEdgeHz);
            // Tone i sits in the middle of slice i of the band.
            CHECK_THAT (std::log10 (frequencyHz / lowerEdgeHz), WithinAbs (0.3 * (static_cast<double> (i) + 0.5) / count, 1e-12));
            logSum += std::log10 (frequencyHz / midbandHz);
        }
        // Symmetric about the midband frequency.
        CHECK_THAT (logSum, WithinAbs (0.0, 1e-12));
    }
}

TEST_CASE ("The air factor of a band is the mean of its pure-tone factors", "[core][medium]")
{
    struct Air
    {
        double temperatureC;
        double humidityPercent;
    };
    for (const auto air : { Air { 20.0, 50.0 }, Air { 10.0, 70.0 }, Air { -20.0, 0.0 }, Air { 50.0, 100.0 } })
    {
        CAPTURE (air.temperatureC, air.humidityPercent);
        const Medium medium (air.temperatureC, air.humidityPercent);

        for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
            for (std::size_t i = 0; i < spatial::airSubBandCount; ++i)
            {
                const auto alpha = spatial::airAbsorptionDecibelsPerMetre (spatial::airSubBandFrequencyHz (band, i), air.temperatureC, air.humidityPercent);
                CHECK_THAT (medium.airSubBandDecayPerMetre()[band][i], WithinRel (alpha * std::numbers::ln10 / 10.0, 1e-15));
            }

        for (const auto factor : medium.airEnergyFactors (0.0))
            CHECK (factor == 1.0);

        for (const auto distanceM : { 1.0, 30.0, 100.0, 343.0, 686.0, 2000.0 })
        {
            CAPTURE (distanceM);
            const auto factors = medium.airEnergyFactors (distanceM);
            for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
            {
                CAPTURE (band);
                CHECK_THAT (factors[band], WithinRel (bandFactorByDefinition (band, distanceM, air.temperatureC, air.humidityPercent), 1e-12));
            }
        }
    }
}

TEST_CASE ("32 pure tones per band follow a fine integral over the band within 0.05 dB", "[core][medium]")
{
    // 4096 tones, equally spaced on a logarithmic axis over the band, as the
    // integral of a flat (pink) band spectrum. Down to 60 dB of attenuation,
    // from 1 m in steps of 25 %.
    constexpr std::size_t fineCount = 4096;
    auto largestDb = 0.0;
    for (const auto temperatureC : { -20.0, 0.0, 20.0, 35.0, 50.0 })
        for (const auto humidityPercent : { 0.0, 10.0, 30.0, 60.0, 100.0 })
        {
            const Medium medium (temperatureC, humidityPercent);
            for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
            {
                std::vector<double> decayPerMetre (fineCount);
                for (std::size_t i = 0; i < fineCount; ++i)
                {
                    const auto position = (static_cast<double> (i) + 0.5) / static_cast<double> (fineCount) - 0.5;
                    const auto frequencyHz = spatial::exactBandFrequenciesHz[band] * std::pow (10.0, 0.3 * position);
                    decayPerMetre[i] = spatial::airAbsorptionDecibelsPerMetre (frequencyHz, temperatureC, humidityPercent) * std::numbers::ln10 / 10.0;
                }
                for (auto distanceM = 1.0;; distanceM *= 1.25)
                {
                    auto fine = 0.0;
                    for (const auto kappa : decayPerMetre)
                        fine += std::exp (-kappa * distanceM);
                    fine /= static_cast<double> (fineCount);
                    if (fine < 1e-6)
                        break;
                    const auto errorDb = std::abs (levelDifference (medium.airEnergyFactors (distanceM)[band], fine));
                    if (errorDb > largestDb)
                    {
                        largestDb = errorDb;
                        UNSCOPED_INFO ("largest so far: " << errorDb << " dB at " << temperatureC << " C, " << humidityPercent << " %, band " << band << ", "
                                                          << distanceM << " m");
                    }
                }
            }
        }
    CHECK (largestDb < 0.05);
}

TEST_CASE ("Air band factors agree with an independent implementation", "[core][medium]")
{
    // 20 degrees Celsius, 60 %. Expected values from a separate Python
    // implementation of ISO 9613-1 with the same 32 tones per band
    // (docs/acoustic-model.md 2.2); in brackets the pure tone at the
    // midband frequency, which the simulation used before.
    const Medium medium (20.0, 60.0);
    struct Row
    {
        std::size_t band;
        double distanceM;
        double attenuationDb;
    };
    for (const auto row : { Row { 5, 686.0, 15.3984 },   // 4 kHz, 2 s (17.45 dB)
                            Row { 6, 343.0, 23.5217 },   // 8 kHz, 1 s (30.11 dB)
                            Row { 6, 686.0, 42.1018 },   // 8 kHz, 2 s (60.21 dB)
                            Row { 7, 343.0, 69.7951 },   // 16 kHz, 1 s (107.22 dB)
                            Row { 3, 686.0, 3.3214 } })  // 1 kHz, 2 s (3.29 dB)
    {
        CAPTURE (row.band, row.distanceM);
        CHECK_THAT (-10.0 * std::log10 (medium.airEnergyFactors (row.distanceM)[row.band]), WithinAbs (row.attenuationDb, 1e-3));
    }
}

TEST_CASE ("A long path loses less than its parts, and the loss per metre falls", "[core][medium]")
{
    // The upper part of a band is gone first; what is left decays more
    // slowly. The factor of 100 m is larger than that of 30 m times that of
    // 70 m (unlike a single exponential, where they are equal).
    const Medium medium (20.0, 50.0);
    const auto at30 = medium.airEnergyFactors (30.0);
    const auto at70 = medium.airEnergyFactors (70.0);
    const auto at100 = medium.airEnergyFactors (100.0);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK (at100[band] > at30[band] * at70[band]);

        // Between the slowest pure tone and the mean of the pure tones:
        // kappa_min d <= -ln A(d) <= mean(kappa) d (Jensen's inequality).
        const auto& kappa = medium.airSubBandDecayPerMetre()[band];
        const auto smallest = *std::min_element (kappa.begin(), kappa.end());
        auto mean = 0.0;
        for (const auto value : kappa)
            mean += value / static_cast<double> (spatial::airSubBandCount);

        auto previousPerMetre = std::numeric_limits<double>::infinity();
        for (auto distanceM = 1.0; distanceM < 3000.0; distanceM *= 1.5)
        {
            CAPTURE (distanceM);
            const auto loss = -std::log (medium.airEnergyFactors (distanceM)[band]);
            CHECK (loss >= smallest * distanceM * (1.0 - 1e-12));
            CHECK (loss <= mean * distanceM * (1.0 + 1e-12));
            CHECK (loss / distanceM <= previousPerMetre * (1.0 + 1e-12));
            previousPerMetre = loss / distanceM;
        }

        // A very short path loses mean(kappa) per metre.
        CHECK_THAT (-std::log (medium.airEnergyFactors (1e-3)[band]) / 1e-3, WithinRel (mean, 1e-4));
    }
}

TEST_CASE ("The air table follows the band factors within 0.001 dB", "[core][medium]")
{
    struct Air
    {
        double temperatureC;
        double humidityPercent;
    };
    for (const auto air : { Air { 20.0, 50.0 }, Air { -20.0, 0.0 }, Air { 0.0, 10.0 }, Air { 50.0, 100.0 } })
    {
        CAPTURE (air.temperatureC, air.humidityPercent);
        const Medium medium (air.temperatureC, air.humidityPercent);
        const spatial::AirAttenuationTable table (medium, 4000.0);
        CHECK (table.stepM() == 1.0);
        CHECK (table.intervalCount() == 4000);

        SimulationBands largestDb {};
        SimulationBands largestOnGridDb {};
        for (auto distanceM = 0.0; distanceM <= 4000.0; distanceM += 0.37)
        {
            const auto exact = medium.airEnergyFactors (distanceM);
            const auto tabulated = table.energyFactors (distanceM);
            for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
            {
                REQUIRE (std::isfinite (tabulated[band]));
                REQUIRE (tabulated[band] >= 0.0);
                if (exact[band] > 1e-280)
                    largestDb[band] = std::max (largestDb[band], std::abs (levelDifference (tabulated[band], exact[band])));
            }
        }
        for (auto distanceM = 0.0; distanceM <= 4000.0; distanceM += 1.0)
        {
            const auto exact = medium.airEnergyFactors (distanceM);
            const auto tabulated = table.energyFactors (distanceM);
            for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
                if (exact[band] > 1e-280)
                    largestOnGridDb[band] = std::max (largestOnGridDb[band], std::abs (levelDifference (tabulated[band], exact[band])));
        }
        for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        {
            CAPTURE (band);
            CHECK (largestDb[band] < 0.001);
            CHECK (largestOnGridDb[band] < 1e-9);
        }
    }
}

TEST_CASE ("The air table handles no air, odd distances and very long ranges", "[core][medium]")
{
    // A default table is no air.
    const spatial::AirAttenuationTable none;
    for (const auto factor : none.energyFactors (100.0))
        CHECK (factor == 1.0);

    const Medium medium;
    const spatial::AirAttenuationTable table (medium, 50.0);
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto infinity = std::numeric_limits<double>::infinity();
    for (const auto distanceM : { 0.0, -1.0, nan, -infinity })
        for (const auto factor : table.energyFactors (distanceM))
            CHECK (factor == 1.0);
    for (const auto factor : table.energyFactors (infinity))
        CHECK (factor == 0.0);

    // Beyond the end, the loss per metre of the last interval goes on. (The
    // ray tracer never asks there: its table reaches L_max.)
    const auto beforeEnd = table.energyFactors (49.0);
    const auto atEnd = table.energyFactors (50.0);
    const auto beyond = table.energyFactors (60.0);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK (beyond[band] < atEnd[band]);
        CHECK_THAT (std::log (beyond[band] / atEnd[band]), WithinRel (10.0 * std::log (atEnd[band] / beforeEnd[band]), 1e-9));
    }

    // A longer range takes a larger step, with at most maxIntervals intervals.
    const spatial::AirAttenuationTable longRange (medium, 1e7);
    CHECK (longRange.intervalCount() == spatial::AirAttenuationTable::maxIntervals);
    CHECK_THAT (longRange.stepM(), WithinRel (1e7 / static_cast<double> (spatial::AirAttenuationTable::maxIntervals), 1e-12));
    for (const auto factor : longRange.energyFactors (1e7))
    {
        CHECK (std::isfinite (factor));
        CHECK (factor >= 0.0);
    }

    // A broken range or step falls back to one interval of 1 m.
    const spatial::AirAttenuationTable broken (medium, nan, nan);
    CHECK (broken.stepM() == 1.0);
    CHECK (broken.intervalCount() == 1);

    // A finer step on request.
    const spatial::AirAttenuationTable fine (medium, 10.0, 0.25);
    CHECK (fine.stepM() == 0.25);
    CHECK (fine.intervalCount() == 40);
}
