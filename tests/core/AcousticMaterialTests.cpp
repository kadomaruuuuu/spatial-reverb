#include <spatial/AcousticMaterial.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <limits>
#include <set>
#include <string>
#include <string_view>

using spatial::AcousticMaterial;
using spatial::ValueBasis;

namespace
{
// The expected presets, copied from docs/references.md section 2. A change
// to a published material must change the documentation and this table.
struct ExpectedPreset
{
    std::string_view id;
    spatial::MaterialBands absorption;
    std::string_view absorptionSource;
    double scattering;
};

constexpr std::array<ExpectedPreset, 9> expectedPresets { {
    { "concrete", { 0.01, 0.01, 0.015, 0.02, 0.02, 0.02, 0.02 }, "PTB-9", 0.02 },
    { "brick", { 0.03, 0.03, 0.03, 0.04, 0.05, 0.07, 0.07 }, "PTB-5", 0.10 },
    { "marble", { 0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02 }, "PTB-10", 0.05 },
    { "wood", { 0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07 }, "PTB-352", 0.05 },
    { "plasterboard", { 0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.09 }, "PTB-274", 0.05 },
    { "glass", { 0.18, 0.06, 0.04, 0.03, 0.02, 0.02, 0.02 }, "PTB-192", 0.05 },
    { "carpet", { 0.02, 0.06, 0.14, 0.37, 0.60, 0.65, 0.65 }, "PTB-116", 0.05 },
    { "curtain", { 0.07, 0.31, 0.49, 0.75, 0.70, 0.60, 0.60 }, "PTB-128", 0.10 },
    { "absorber_panel", { 0.17, 0.55, 0.80, 0.90, 0.85, 0.80, 0.80 }, "PTB-222", 0.05 },
} };
} // namespace

TEST_CASE ("The presets have the documented values and sources", "[core][material]")
{
    const auto presets = spatial::presetMaterials();
    REQUIRE (presets.size() == expectedPresets.size());

    for (std::size_t i = 0; i < presets.size(); ++i)
    {
        const auto& material = presets[i];
        const auto& expected = expectedPresets[i];
        CAPTURE (expected.id);

        CHECK (material.id == expected.id);
        CHECK_FALSE (material.name.empty());
        CHECK (material.absorption == expected.absorption);
        CHECK (material.absorptionSource == expected.absorptionSource);
        CHECK (material.scattering == expected.scattering);
    }
}

TEST_CASE ("Every preset value says where it comes from", "[core][material]")
{
    for (const auto& material : spatial::presetMaterials())
    {
        CAPTURE (material.id);

        // 125 Hz to 4 kHz are published values; the table has no 8 kHz
        // column, so 8 kHz repeats 4 kHz and is marked as extrapolated.
        for (std::size_t band = 0; band + 1 < spatial::materialBandCount; ++band)
            CHECK (material.absorptionBasis[band] == ValueBasis::published);
        CHECK (material.absorptionBasis[spatial::materialBandCount - 1] == ValueBasis::extrapolated);
        CHECK (material.absorption[6] == material.absorption[5]);

        CHECK (material.scatteringBasis == ValueBasis::estimated);
        CHECK (material.scatteringSource == "ZCR2006-T5");
        CHECK (material.absorptionSource.starts_with ("PTB-"));
    }
}

TEST_CASE ("Preset values are energy ratios", "[core][material]")
{
    for (const auto& material : spatial::presetMaterials())
    {
        CAPTURE (material.id);
        for (const auto alpha : material.absorption)
        {
            CHECK (alpha >= 0.0);
            CHECK (alpha <= 1.0);
        }
        CHECK (material.scattering >= 0.0);
        CHECK (material.scattering <= 1.0);
    }
}

TEST_CASE ("Preset ids are unique, lower case, and not the custom id", "[core][material]")
{
    std::set<std::string> ids;
    for (const auto& material : spatial::presetMaterials())
    {
        CAPTURE (material.id);
        CHECK (ids.insert (material.id).second);
        CHECK (material.id != spatial::customMaterialId);
        for (const auto c : material.id)
            CHECK (((c >= 'a' && c <= 'z') || c == '_'));
    }
}

TEST_CASE ("Presets are found by id", "[core][material]")
{
    const auto* glass = spatial::findPresetMaterial ("glass");
    REQUIRE (glass != nullptr);
    CHECK (glass->id == "glass");
    CHECK (glass == &spatial::presetMaterials()[5]);

    CHECK (spatial::findPresetMaterial ("custom") == nullptr);
    CHECK (spatial::findPresetMaterial ("Glass") == nullptr);
    CHECK (spatial::findPresetMaterial ("") == nullptr);
}

TEST_CASE ("The 16 kHz band uses the 8 kHz absorption", "[core][material][bands]")
{
    const auto* carpet = spatial::findPresetMaterial ("carpet");
    REQUIRE (carpet != nullptr);
    const auto bands = carpet->simulationAbsorption();
    for (std::size_t band = 0; band < spatial::materialBandCount; ++band)
        CHECK (bands[band] == carpet->absorption[band]);
    CHECK (bands[7] == carpet->absorption[6]);
}

TEST_CASE ("A custom material is clamped to [0, 1]", "[core][material]")
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto material = spatial::makeCustomMaterial ("My wall", { -0.1, 0.0, 0.25, 1.0, 1.5, nan, 0.5 }, 2.0);

    CHECK (material.id == spatial::customMaterialId);
    CHECK (material.name == "My wall");
    CHECK (material.absorption == spatial::MaterialBands { 0.0, 0.0, 0.25, 1.0, 1.0, 0.0, 0.5 });
    CHECK (material.scattering == 1.0);
    for (const auto basis : material.absorptionBasis)
        CHECK (basis == ValueBasis::userDefined);
    CHECK (material.scatteringBasis == ValueBasis::userDefined);

    CHECK (spatial::makeCustomMaterial ("", {}, -1.0).scattering == 0.0);
    CHECK (spatial::makeCustomMaterial ("", {}, nan).scattering == 0.0);
}
