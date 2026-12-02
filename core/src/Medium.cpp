#include "spatial/Medium.h"

#include "detail/Clamp.h"

#include <cmath>

namespace spatial
{

namespace
{
constexpr double celsiusToKelvin = 273.15;

// ISO 9613-1:1993 4.2: reference temperature T0.
constexpr double referenceTemperatureK = 293.15;

// ISO 9613-1:1993 annex B: triple-point isotherm temperature T01.
constexpr double triplePointTemperatureK = 273.16;
} // namespace

double speedOfSoundMetresPerSecond (double temperatureC) noexcept
{
    return 331.3 * std::sqrt (1.0 + temperatureC / celsiusToKelvin);
}

double airAbsorptionDecibelsPerMetre (double frequencyHz, double temperatureC, double relativeHumidityPercent) noexcept
{
    // The pressure is fixed at the reference pressure, so pa / pr = 1.
    const auto temperatureK = temperatureC + celsiusToKelvin;
    const auto relativeTemperature = temperatureK / referenceTemperatureK;

    // Annex B: saturation vapour pressure relative to the reference pressure,
    // and the molar concentration of water vapour h in percent.
    const auto exponent = -6.8346 * std::pow (triplePointTemperatureK / temperatureK, 1.261) + 4.6151;
    const auto saturationPressureRatio = std::pow (10.0, exponent);
    const auto h = relativeHumidityPercent * saturationPressureRatio;

    // Equations (3) and (4): relaxation frequencies of oxygen and nitrogen, in Hz.
    const auto oxygenRelaxationHz = 24.0 + 4.04e4 * h * (0.02 + h) / (0.391 + h);
    const auto nitrogenRelaxationHz = std::pow (relativeTemperature, -0.5)
                                    * (9.0 + 280.0 * h * std::exp (-4.170 * (std::pow (relativeTemperature, -1.0 / 3.0) - 1.0)));

    // Equation (5): attenuation coefficient in dB/m.
    const auto f2 = frequencyHz * frequencyHz;
    const auto classical = 1.84e-11 * std::sqrt (relativeTemperature);
    const auto oxygen = 0.01275 * std::exp (-2239.1 / temperatureK) / (oxygenRelaxationHz + f2 / oxygenRelaxationHz);
    const auto nitrogen = 0.1068 * std::exp (-3352.0 / temperatureK) / (nitrogenRelaxationHz + f2 / nitrogenRelaxationHz);

    return 8.686 * f2 * (classical + std::pow (relativeTemperature, -2.5) * (oxygen + nitrogen));
}

Medium::Medium() noexcept
    : Medium (defaultTemperatureC, defaultRelativeHumidityPercent)
{
}

Medium::Medium (double temperatureC, double relativeHumidityPercent) noexcept
    : temperature (detail::clampOrLow (temperatureC, minTemperatureC, maxTemperatureC)),
      humidity (detail::clampOrLow (relativeHumidityPercent, minRelativeHumidityPercent, maxRelativeHumidityPercent)),
      soundSpeed (speedOfSoundMetresPerSecond (temperature)),
      airAbsorption {}
{
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        airAbsorption[band] = spatial::airAbsorptionDecibelsPerMetre (exactBandFrequenciesHz[band], temperature, humidity);
}

SimulationBands Medium::airEnergyFactors (double distanceM) const noexcept
{
    SimulationBands factors {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        factors[band] = std::pow (10.0, -airAbsorption[band] * distanceM / 10.0);
    return factors;
}

} // namespace spatial
