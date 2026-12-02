#include <spatial/FrequencyBands.h>
#include <spatial/Medium.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::Medium;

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

TEST_CASE ("Air energy factors follow 10^(-alpha d / 10)", "[core][medium]")
{
    const Medium medium (20.0, 50.0);
    const auto& alpha = medium.airAbsorptionDecibelsPerMetre();

    for (const auto factor : medium.airEnergyFactors (0.0))
        CHECK (factor == 1.0);

    const auto at100 = medium.airEnergyFactors (100.0);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CHECK_THAT (at100[band], WithinRel (std::pow (10.0, -alpha[band] * 100.0 / 10.0), 1e-12));
        // A level drop of alpha * d dB.
        CHECK_THAT (-10.0 * std::log10 (at100[band]), WithinRel (alpha[band] * 100.0, 1e-12));
    }

    // Travelling 30 m and then 70 m attenuates as much as 100 m at once.
    const auto at30 = medium.airEnergyFactors (30.0);
    const auto at70 = medium.airEnergyFactors (70.0);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        CHECK_THAT (at30[band] * at70[band], WithinRel (at100[band], 1e-12));
}
