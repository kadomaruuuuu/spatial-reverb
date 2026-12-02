#include "spatial/AcousticMaterial.h"

#include "detail/Clamp.h"

#include <algorithm>
#include <utility>

namespace spatial
{

namespace
{
// The 125 Hz to 4 kHz values are copied from the published tables; the
// 8 kHz value repeats the 4 kHz value (none of the source tables has 8 kHz).
constexpr std::array<ValueBasis, materialBandCount> publishedTo4kHz {
    ValueBasis::published, ValueBasis::published, ValueBasis::published, ValueBasis::published,
    ValueBasis::published, ValueBasis::published, ValueBasis::extrapolated
};

AcousticMaterial makePreset (std::string id, std::string name, const MaterialBands& absorption, std::string absorptionSource, double scattering)
{
    AcousticMaterial material;
    material.id = std::move (id);
    material.name = std::move (name);
    material.absorption = absorption;
    material.absorptionBasis = publishedTo4kHz;
    material.absorptionSource = std::move (absorptionSource);
    material.scattering = scattering;
    material.scatteringBasis = ValueBasis::estimated;
    material.scatteringSource = "ZCR2006-T5";
    return material;
}

// Values and sources: docs/references.md section 2 and
// docs/acoustic-model.md 3.2. Absorption: PTB absorption coefficient
// database, row "PTB-n" (all rows cite C. M. Harris, Handbook of Acoustical
// Measurements and Noise Control, 1991). Scattering: estimated from
// Zeng, Christensen, Rindel, Applied Acoustics 67 (2006), table 5.
//
// A function-local static, so that it is ready even when called during the
// initialisation of another global.
const std::array<AcousticMaterial, 9>& presetTable()
{
    static const std::array<AcousticMaterial, 9> table {
        makePreset ("concrete", "Concrete", { 0.01, 0.01, 0.015, 0.02, 0.02, 0.02, 0.02 }, "PTB-9", 0.02),
        makePreset ("brick", "Brick", { 0.03, 0.03, 0.03, 0.04, 0.05, 0.07, 0.07 }, "PTB-5", 0.10),
        makePreset ("marble", "Marble", { 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02 }, "PTB-10", 0.05),
        makePreset ("wood", "Wood", { 0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07 }, "PTB-352", 0.05),
        makePreset ("plasterboard", "Plasterboard", { 0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.09 }, "PTB-274", 0.05),
        makePreset ("glass", "Glass", { 0.18, 0.06, 0.04, 0.03, 0.02, 0.02, 0.02 }, "PTB-192", 0.05),
        makePreset ("carpet", "Carpet", { 0.02, 0.06, 0.14, 0.37, 0.60, 0.65, 0.65 }, "PTB-116", 0.05),
        makePreset ("curtain", "Curtain", { 0.07, 0.31, 0.49, 0.75, 0.70, 0.60, 0.60 }, "PTB-128", 0.10),
        makePreset ("absorber_panel", "Absorber panel", { 0.17, 0.55, 0.80, 0.90, 0.85, 0.80, 0.80 }, "PTB-222", 0.05),
    };
    return table;
}

} // namespace

AcousticMaterial makeCustomMaterial (std::string name, const MaterialBands& absorption, double scattering)
{
    AcousticMaterial material;
    material.id = std::string (customMaterialId);
    material.name = std::move (name);
    for (std::size_t band = 0; band < materialBandCount; ++band)
        material.absorption[band] = detail::clampOrLow (absorption[band], 0.0, 1.0);
    material.absorptionBasis.fill (ValueBasis::userDefined);
    material.scattering = detail::clampOrLow (scattering, 0.0, 1.0);
    material.scatteringBasis = ValueBasis::userDefined;
    return material;
}

std::span<const AcousticMaterial> presetMaterials() noexcept
{
    return presetTable();
}

const AcousticMaterial* findPresetMaterial (std::string_view id) noexcept
{
    const auto& table = presetTable();
    const auto it = std::ranges::find (table, id, &AcousticMaterial::id);
    return it != table.end() ? &*it : nullptr;
}

} // namespace spatial
