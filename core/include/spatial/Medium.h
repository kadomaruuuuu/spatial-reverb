#pragma once

#include "spatial/FrequencyBands.h"

namespace spatial
{

// Speed of sound in dry air, in m/s, for an air temperature in degrees
// Celsius: c = 331.3 * sqrt(1 + T / 273.15) (docs/acoustic-model.md 2.1).
[[nodiscard]] double speedOfSoundMetresPerSecond (double temperatureC) noexcept;

// Pure-tone attenuation coefficient of air, in dB per metre, after
// ISO 9613-1:1993 equations (3) to (5) at the reference pressure
// 101.325 kPa, with the relative humidity converted to the molar
// concentration of water vapour as in annex B (docs/acoustic-model.md 2.2).
[[nodiscard]] double airAbsorptionDecibelsPerMetre (double frequencyHz, double temperatureC, double relativeHumidityPercent) noexcept;

// The air of the room: temperature and relative humidity, and what follows
// from them. Values outside the supported range are clamped into it (NaN
// becomes the lower limit).
class Medium
{
public:
    // ISO 9613-1 tabulates the absorption for -20 to +50 degrees Celsius.
    static constexpr double minTemperatureC = -20.0;
    static constexpr double maxTemperatureC = 50.0;
    static constexpr double minRelativeHumidityPercent = 0.0;
    static constexpr double maxRelativeHumidityPercent = 100.0;

    static constexpr double defaultTemperatureC = 20.0;
    static constexpr double defaultRelativeHumidityPercent = 50.0;

    Medium() noexcept;
    Medium (double temperatureC, double relativeHumidityPercent) noexcept;

    [[nodiscard]] double temperatureC() const noexcept { return temperature; }
    [[nodiscard]] double relativeHumidityPercent() const noexcept { return humidity; }

    [[nodiscard]] double speedOfSound() const noexcept { return soundSpeed; }

    // Attenuation coefficient per simulation band, in dB per metre,
    // evaluated at the exact midband frequency of the band.
    [[nodiscard]] const SimulationBands& airAbsorptionDecibelsPerMetre() const noexcept { return airAbsorption; }

    // Factor on the energy of each band after travelling distanceM metres:
    // 10^(-alpha * d / 10).
    [[nodiscard]] SimulationBands airEnergyFactors (double distanceM) const noexcept;

private:
    double temperature;
    double humidity;
    double soundSpeed;
    SimulationBands airAbsorption;
};

} // namespace spatial
