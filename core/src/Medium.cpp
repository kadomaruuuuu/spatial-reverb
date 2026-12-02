#include "spatial/Medium.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <cmath>
#include <numbers>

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

double airSubBandFrequencyHz (std::size_t band, std::size_t index) noexcept
{
    const auto midband = exactBandFrequenciesHz[std::min (band, simulationBandCount - 1)];
    const auto position = (static_cast<double> (std::min (index, airSubBandCount - 1)) + 0.5) / static_cast<double> (airSubBandCount) - 0.5;
    return midband * std::pow (10.0, 0.3 * position);
}

Medium::Medium() noexcept
    : Medium (defaultTemperatureC, defaultRelativeHumidityPercent)
{
}

Medium::Medium (double temperatureC, double relativeHumidityPercent) noexcept
    : temperature (detail::clampOrLow (temperatureC, minTemperatureC, maxTemperatureC)),
      humidity (detail::clampOrLow (relativeHumidityPercent, minRelativeHumidityPercent, maxRelativeHumidityPercent)),
      soundSpeed (speedOfSoundMetresPerSecond (temperature)),
      airAbsorption {},
      subBandDecay {}
{
    // 10^(-alpha d / 10) = exp(-kappa d), kappa = alpha ln(10) / 10.
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        airAbsorption[band] = spatial::airAbsorptionDecibelsPerMetre (exactBandFrequenciesHz[band], temperature, humidity);
        for (std::size_t i = 0; i < airSubBandCount; ++i)
            subBandDecay[band][i] = spatial::airAbsorptionDecibelsPerMetre (airSubBandFrequencyHz (band, i), temperature, humidity) * std::numbers::ln10 / 10.0;
    }
}

SimulationBands Medium::airEnergyFactors (double distanceM) const noexcept
{
    SimulationBands factors {};
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        auto sum = 0.0;
        for (const auto kappa : subBandDecay[band])
            sum += std::exp (-kappa * distanceM);
        factors[band] = sum / static_cast<double> (airSubBandCount);
    }
    return factors;
}

AirAttenuationTable::AirAttenuationTable (const Medium& medium, double maxDistanceM, double stepM)
{
    step = std::isfinite (stepM) && stepM > 0.0 ? stepM : 1.0;
    const auto limit = std::isfinite (maxDistanceM) ? std::max (maxDistanceM, step) : step;
    step = std::max (step, limit / static_cast<double> (maxIntervals));
    const auto intervals = std::clamp<std::size_t> (static_cast<std::size_t> (std::ceil (limit / step - 1e-9)), 1, maxIntervals);
    logFactors.assign (intervals + 1, SimulationBands {});

    // ln mean_i exp(-kappa_i d) = -kappa_min d + ln mean_i exp(-(kappa_i - kappa_min) d).
    // The terms of the second sum are stepped by multiplication; they stay
    // in [0, 1] and the kappa_min term stays 1, so the logarithm is finite.
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto& kappa = medium.airSubBandDecayPerMetre()[band];
        const auto smallest = *std::min_element (kappa.begin(), kappa.end());
        AirSubBands ratio {};
        AirSubBands term {};
        for (std::size_t i = 0; i < airSubBandCount; ++i)
        {
            ratio[i] = std::exp (-(kappa[i] - smallest) * step);
            term[i] = 1.0;
        }
        for (std::size_t k = 0; k <= intervals; ++k)
        {
            auto sum = 0.0;
            for (std::size_t i = 0; i < airSubBandCount; ++i)
            {
                sum += term[i];
                term[i] *= ratio[i];
            }
            logFactors[k][band] = -smallest * static_cast<double> (k) * step + std::log (sum / static_cast<double> (airSubBandCount));
        }
    }
}

SimulationBands AirAttenuationTable::energyFactors (double distanceM) const noexcept
{
    SimulationBands factors {};
    if (logFactors.size() < 2)
    {
        factors.fill (1.0);
        return factors;
    }

    // NaN and negative distances count as 0; an infinite one loses everything.
    if (std::isinf (distanceM) && distanceM > 0.0)
        return factors;
    const auto position = distanceM > 0.0 ? distanceM / step : 0.0;
    const auto last = logFactors.size() - 2;
    const auto k = position < static_cast<double> (last) ? static_cast<std::size_t> (position) : last;
    const auto fraction = position - static_cast<double> (k);
    const auto& below = logFactors[k];
    const auto& above = logFactors[k + 1];
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        factors[band] = std::exp (below[band] + (above[band] - below[band]) * fraction);
    return factors;
}

} // namespace spatial
