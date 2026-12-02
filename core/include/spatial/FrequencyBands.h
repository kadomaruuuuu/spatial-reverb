#pragma once

#include <array>
#include <cstddef>

namespace spatial
{

// Octave bands (docs/acoustic-model.md 3.1).
//
// Material data has 7 bands, 125 Hz to 8 kHz. The simulation uses 8 bands:
// the same 7 plus 16 kHz, whose absorption coefficient is the 8 kHz value
// (an extrapolation); only the air absorption is computed at 16 kHz.

inline constexpr std::size_t materialBandCount = 7;
inline constexpr std::size_t simulationBandCount = 8;

using MaterialBands = std::array<double, materialBandCount>;
using SimulationBands = std::array<double, simulationBandCount>;

// Nominal centre frequencies, used as names of the bands.
inline constexpr SimulationBands nominalBandFrequenciesHz { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 };

// Exact octave-band midband frequencies f = 1000 * 10^(3k/10) Hz (base-10
// system; ISO 9613-1:1993 6.4 note 5 computes its table at these). The air
// absorption of a band is evaluated here.
inline constexpr SimulationBands exactBandFrequenciesHz {
    125.89254117941672, 251.18864315095797, 501.18723362727229, 1000.0,
    1995.2623149688795, 3981.0717055349722, 7943.2823472428154, 15848.931924611135
};

// Material bands -> simulation bands: the 16 kHz band repeats the 8 kHz value.
[[nodiscard]] constexpr SimulationBands toSimulationBands (const MaterialBands& values) noexcept
{
    SimulationBands result {};
    for (std::size_t band = 0; band < materialBandCount; ++band)
        result[band] = values[band];
    result[simulationBandCount - 1] = values[materialBandCount - 1];
    return result;
}

} // namespace spatial
