#pragma once

#include "spatial/FrequencyBands.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace spatial
{

// Where a material value comes from (docs/acoustic-model.md 3.2).
enum class ValueBasis
{
    published,    // copied from a published table (the source is named)
    extrapolated, // the table has no value for this band; a neighbouring band's value is used
    estimated,    // not a measurement: chosen within a published guideline range
    userDefined   // typed in by the user (custom material)
};

// A surface material: random-incidence absorption coefficients in 7 octave
// bands (125 Hz to 8 kHz) and one scattering coefficient for all bands.
// Both are energy ratios between 0 and 1.
struct AcousticMaterial
{
    // Fixed identifier, lower case with underscores. It is saved in states
    // and presets and must never change once published.
    std::string id;
    std::string name;

    MaterialBands absorption {};
    std::array<ValueBasis, materialBandCount> absorptionBasis {};
    std::string absorptionSource; // a source id from docs/references.md section 2

    double scattering = 0.0;
    ValueBasis scatteringBasis = ValueBasis::userDefined;
    std::string scatteringSource;

    // Absorption per simulation band: the 16 kHz band uses the 8 kHz value.
    [[nodiscard]] SimulationBands simulationAbsorption() const noexcept { return toSimulationBands (absorption); }
};

// The identifier of a custom material in saved states.
inline constexpr std::string_view customMaterialId = "custom";

// A material typed in by the user. Every value is clamped to [0, 1] (NaN
// becomes 0).
[[nodiscard]] AcousticMaterial makeCustomMaterial (std::string name, const MaterialBands& absorption, double scattering);

// The 9 preset materials, in a fixed order (docs/acoustic-model.md 3.2).
[[nodiscard]] std::span<const AcousticMaterial> presetMaterials() noexcept;

// The preset with this id, or nullptr.
[[nodiscard]] const AcousticMaterial* findPresetMaterial (std::string_view id) noexcept;

} // namespace spatial
