#pragma once

#include "spatial/FrequencyBands.h"

#include <array>
#include <cstddef>
#include <vector>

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

// Pure tones per band for the air absorption of a band (summation method,
// docs/acoustic-model.md 2.2).
inline constexpr std::size_t airSubBandCount = 32;

// The index-th of the airSubBandCount pure tones of a simulation band: the
// midpoints of equal slices of the band on a logarithmic frequency axis,
// between the band edges f_m 10^(-0.15) and f_m 10^(+0.15):
// f_i = f_m 10^(0.3 ((i + 0.5) / N - 0.5)).
[[nodiscard]] double airSubBandFrequencyHz (std::size_t band, std::size_t index) noexcept;

using AirSubBands = std::array<double, airSubBandCount>;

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

    // Pure-tone attenuation coefficient at the exact midband frequency of
    // each band, in dB per metre. The simulation does not use it for the
    // energy of a band (see airEnergyFactors); it is kept for comparison
    // with the ISO 9613-1 table and for formulas such as Eyring's 4 m V.
    [[nodiscard]] const SimulationBands& airAbsorptionDecibelsPerMetre() const noexcept { return airAbsorption; }

    // Energy decay constants kappa_i = alpha(f_i) ln(10) / 10, in 1/m, of
    // the airSubBandCount pure tones of each band (airSubBandFrequencyHz).
    [[nodiscard]] const std::array<AirSubBands, simulationBandCount>& airSubBandDecayPerMetre() const noexcept { return subBandDecay; }

    // Factor on the energy of each band after travelling distanceM metres,
    // for sound whose spectrum is flat within the band on a logarithmic
    // frequency axis (pink noise): the mean of the pure-tone factors
    // exp(-kappa_i d) of the band (summation method). It falls more slowly
    // than any single exponential once the upper part of the band is gone,
    // so the factor of a long path is not the product of the factors of its
    // parts.
    [[nodiscard]] SimulationBands airEnergyFactors (double distanceM) const noexcept;

private:
    double temperature;
    double humidity;
    double soundSpeed;
    SimulationBands airAbsorption;
    std::array<AirSubBands, simulationBandCount> subBandDecay;
};

// Medium::airEnergyFactors tabulated for the ray tracer, where the full sum
// would cost airSubBandCount exponentials per band and contribution. The
// natural logarithm of the factor is stored every stepM metres from 0 to
// maxDistanceM and interpolated linearly; beyond maxDistanceM the last
// interval is extrapolated. For stepM = 1 m the interpolation error is below
// 0.001 dB (docs/acoustic-model.md 2.2). Negative and NaN distances count as
// 0, an infinite one gives 0. A default-constructed table gives the factor 1
// (no air).
class AirAttenuationTable
{
public:
    // Upper limit on the number of intervals; a longer distance gets a
    // proportionally larger step.
    static constexpr std::size_t maxIntervals = 65536;

    AirAttenuationTable() = default;
    AirAttenuationTable (const Medium& medium, double maxDistanceM, double stepM = 1.0);

    [[nodiscard]] SimulationBands energyFactors (double distanceM) const noexcept;

    [[nodiscard]] double stepM() const noexcept { return step; }
    [[nodiscard]] std::size_t intervalCount() const noexcept { return logFactors.empty() ? 0 : logFactors.size() - 1; }

private:
    double step = 1.0;
    std::vector<SimulationBands> logFactors; // ln of the factor at k * step
};

} // namespace spatial
