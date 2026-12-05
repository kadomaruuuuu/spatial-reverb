// Tests of the wall impedances made from absorption coefficients
// (docs/wave-acoustics-validation.md 4.1: the conversion, the fit and item 7).

#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/FdtdGrid.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double soundSpeed = 343.0;
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

// 2 * integral over 0..pi/2 of (1 - |R(theta)|^2) sin(theta) cos(theta),
// R = (zeta cos(theta) - 1) / (zeta cos(theta) + 1) (R35 eq. (3), (4)),
// written in u = cos(theta) and integrated with Simpson's rule.
double diffuseAbsorptionByIntegral (std::complex<double> zeta)
{
    constexpr int intervals = 20000;
    const auto integrand = [&] (double u)
    {
        const auto reflection = (zeta * u - 1.0) / (zeta * u + 1.0);
        return (1.0 - std::norm (reflection)) * u;
    };
    const auto step = 1.0 / intervals;
    double sum = integrand (0.0) + integrand (1.0);
    for (int i = 1; i < intervals; ++i)
        sum += (i % 2 == 1 ? 4.0 : 2.0) * integrand (i * step);
    return 2.0 * sum * step / 3.0;
}

spatial::MaterialBands flat (double alpha)
{
    spatial::MaterialBands bands {};
    bands.fill (alpha);
    return bands;
}

double timeStepFor (double maximumFrequencyHz)
{
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { maximumFrequencyHz, 8.0 });
    REQUIRE (grid.has_value());
    return grid->timeStepSeconds();
}

void requireSameFit (const spatial::BoundaryFit& a, const spatial::BoundaryFit& b)
{
    REQUIRE (a.admittance == b.admittance);
    REQUIRE (a.bands.size() == b.bands.size());
    for (std::size_t i = 0; i < a.bands.size(); ++i)
    {
        REQUIRE (a.bands[i].centreHz == b.bands[i].centreHz);
        REQUIRE (a.bands[i].targetAbsorption == b.bands[i].targetAbsorption);
        REQUIRE (a.bands[i].fittedAbsorption == b.bands[i].fittedAbsorption);
        REQUIRE (a.bands[i].clamped == b.bands[i].clamped);
    }
    REQUIRE (a.pointFrequenciesHz == b.pointFrequenciesHz);
    REQUIRE (a.maxBandError == b.maxBandError);
    REQUIRE (a.maxPointError == b.maxPointError);
    REQUIRE (a.withinTolerance == b.withinTolerance);
}
} // namespace

TEST_CASE ("Wall impedance: the closed form of the diffuse absorption matches the angle integral", "[fdtd]")
{
    const std::array<std::complex<double>, 8> impedances { {
        { 1.5, 0.5 },
        { 8.0, -3.0 },
        { 40.0, 20.0 },
        { 0.3, 2.0 },
        { 3.0, 10.0 },
        { 0.8, -0.4 },
        { 100.0, 300.0 },
        { 2.0, 1e-9 },
    } };
    for (const auto zeta : impedances)
    {
        INFO ("zeta " << zeta);
        REQUIRE_THAT (spatial::diffuseAbsorption (zeta), WithinAbs (diffuseAbsorptionByIntegral (zeta), 1e-9));
        REQUIRE_THAT (spatial::diffuseAbsorptionOfAdmittance (1.0 / zeta), WithinAbs (diffuseAbsorptionByIntegral (zeta), 1e-9));
    }
    for (const auto xi : { 1.567, 2.0, 20.6, 71.5, 787.5 })
        REQUIRE_THAT (spatial::diffuseAbsorption (xi), WithinAbs (diffuseAbsorptionByIntegral (xi), 1e-9));
}

TEST_CASE ("Wall impedance: the diffuse absorption matches the values of R35 table I", "[fdtd]")
{
    REQUIRE_THAT (spatial::diffuseAbsorption (40.0), WithinAbs (0.17, 0.005));
    REQUIRE_THAT (spatial::diffuseAbsorption (20.0), WithinAbs (0.30, 0.005));
    REQUIRE_THAT (spatial::diffuseAbsorption (10.0), WithinAbs (0.49, 0.005));
    REQUIRE_THAT (spatial::diffuseAbsorption (4.0), WithinAbs (0.79, 0.005));
}

TEST_CASE ("Wall impedance: the inversion matches table D of the design and goes back and forth", "[fdtd]")
{
    struct Row
    {
        double alpha;
        double xi;
        double tolerance; // half the last digit of the table
    };
    // docs/acoustic-boundary-conditions.md 5.3
    for (const auto& row : { Row { 0.01, 787.5, 0.05 }, Row { 0.05, 150.4, 0.05 }, Row { 0.10, 71.5, 0.05 }, Row { 0.17, 39.4, 0.05 },
                             Row { 0.29, 20.6, 0.05 }, Row { 0.55, 8.29, 0.005 }, Row { 0.80, 3.88, 0.005 }, Row { 0.90, 2.60, 0.005 },
                             Row { 0.95, 1.69, 0.005 } })
    {
        INFO ("alpha " << row.alpha);
        REQUIRE_THAT (spatial::realImpedanceForDiffuseAbsorption (row.alpha), WithinAbs (row.xi, row.tolerance));
    }

    for (const auto alpha : { 1e-6, 0.001, 0.01, 0.1, 0.29, 0.55, 0.9, 0.95, spatial::absorptionLimit })
    {
        INFO ("alpha " << alpha);
        const auto xi = spatial::realImpedanceForDiffuseAbsorption (alpha);
        REQUIRE (xi >= 1.567);
        REQUIRE_THAT (spatial::diffuseAbsorption (xi), WithinAbs (alpha, 1e-12));
    }

    REQUIRE (spatial::realImpedanceForDiffuseAbsorption (0.0) == infinity);
    for (const auto alpha : { -0.1, 0.9511, 1.0, notANumber, infinity })
        REQUIRE (std::isnan (spatial::realImpedanceForDiffuseAbsorption (alpha)));
}

TEST_CASE ("Wall impedance: a locally reacting wall absorbs at most about 0.9512 of a diffuse field", "[fdtd]")
{
    double peak = 0.0;
    double peakImpedance = 0.0;
    for (double xi = 1.0; xi <= 3.0; xi += 1e-4)
        if (const auto alpha = spatial::diffuseAbsorption (xi); alpha > peak)
        {
            peak = alpha;
            peakImpedance = xi;
        }
    REQUIRE_THAT (peak, WithinAbs (0.9512, 5e-5));
    REQUIRE_THAT (peakImpedance, WithinAbs (1.567, 1e-3));
    REQUIRE (spatial::absorptionLimit < peak);

    // A reactive part only lowers it.
    for (const auto zi : { -2.0, -0.5, 0.5, 2.0 })
        REQUIRE (spatial::diffuseAbsorption ({ peakImpedance, zi }) < peak);
}

TEST_CASE ("Wall impedance: the limiting values of the diffuse absorption", "[fdtd]")
{
    REQUIRE (spatial::diffuseAbsorption (infinity) == 0.0);
    REQUIRE (spatial::diffuseAbsorption ({ 0.0, 3.0 }) == 0.0);
    REQUIRE (std::isnan (spatial::diffuseAbsorption ({ -1.0, 0.0 })));
    REQUIRE (std::isnan (spatial::diffuseAbsorption ({ notANumber, 0.0 })));
    REQUIRE (spatial::diffuseAbsorptionOfAdmittance (0.0) == 0.0);
    REQUIRE (std::isnan (spatial::diffuseAbsorptionOfAdmittance ({ -0.1, 0.0 })));
    // For a nearly rigid wall the absorption is about 8 Re(gamma).
    REQUIRE_THAT (spatial::diffuseAbsorptionOfAdmittance (1e-8), WithinRel (8e-8, 1e-6));
    REQUIRE_THAT (spatial::diffuseAbsorption (1e120), WithinRel (8e-120, 1e-12));
}

TEST_CASE ("Wall impedance: the admittance of the branches and its checks", "[fdtd]")
{
    spatial::BoundaryAdmittance admittance;
    REQUIRE (admittance.rigid());
    REQUIRE (admittance.valid());
    REQUIRE (admittance.at (100.0) == std::complex<double> { 0.0, 0.0 });

    admittance.conductance = 0.02;
    admittance.branches.push_back ({ 1e-3, 0.5, 900.0 });
    admittance.branches.push_back ({ 0.0, 2.0, 50.0 });
    REQUIRE_FALSE (admittance.rigid());
    REQUIRE (admittance.valid());
    const std::complex<double> s { 0.0, 300.0 };
    const auto expected = 0.02 + s / (1e-3 * s * s + 0.5 * s + 900.0) + s / (2.0 * s + 50.0);
    REQUIRE_THAT (std::abs (admittance.at (300.0) - expected), WithinAbs (0.0, 1e-15));

    auto bad = admittance;
    bad.conductance = -1e-9;
    REQUIRE_FALSE (bad.valid());
    bad = admittance;
    bad.branches[0].resistance = notANumber;
    REQUIRE_FALSE (bad.valid());
    bad = admittance;
    bad.branches[1].stiffnessPerSecond = infinity;
    REQUIRE_FALSE (bad.valid());
    bad = admittance;
    bad.branches.push_back ({ 0.0, 0.0, 0.0 });
    REQUIRE_FALSE (bad.valid());
}

TEST_CASE ("Wall impedance: the prewarped frequency of the trapezoidal rule", "[fdtd]")
{
    const auto dt = 1.0 / 5000.0;
    REQUIRE_THAT (spatial::prewarpedAngularFrequency (100.0, dt), WithinRel (2.0 * std::tan (std::numbers::pi * 100.0 * dt) / dt, 1e-15));
    REQUIRE (spatial::prewarpedAngularFrequency (0.0, dt) == 0.0);
    // About 2.5 % above 2 pi f at 500 Hz on the 400 Hz grid (fs about 5835 Hz).
    const auto ratio = spatial::prewarpedAngularFrequency (500.0, 1.0 / 5835.0) / (2.0 * std::numbers::pi * 500.0);
    REQUIRE (ratio > 1.024);
    REQUIRE (ratio < 1.026);
    REQUIRE (std::isnan (spatial::prewarpedAngularFrequency (2500.0, dt)));
    REQUIRE (std::isnan (spatial::prewarpedAngularFrequency (-1.0, dt)));
    REQUIRE (std::isnan (spatial::prewarpedAngularFrequency (100.0, 0.0)));
    REQUIRE (std::isnan (spatial::prewarpedAngularFrequency (notANumber, dt)));
}

TEST_CASE ("Wall impedance fit: a flat material gives an exact conductance and zero a rigid wall", "[fdtd]")
{
    const auto dt = timeStepFor (400.0);
    const auto fit = spatial::fitBoundaryAdmittance (flat (0.29), 400.0, dt);
    REQUIRE (fit.has_value());
    REQUIRE (fit->admittance.branches.empty());
    REQUIRE (fit->admittance.conductance == 1.0 / spatial::realImpedanceForDiffuseAbsorption (0.29));
    REQUIRE (fit->pointFrequenciesHz.empty());
    REQUIRE (fit->bands.size() == 3);
    for (const auto& band : fit->bands)
    {
        REQUIRE_THAT (band.fittedAbsorption, WithinAbs (0.29, 1e-12));
        REQUIRE_FALSE (band.clamped);
    }
    REQUIRE (fit->maxBandError <= 1e-12);
    REQUIRE (fit->withinTolerance);

    const auto rigid = spatial::fitBoundaryAdmittance (flat (0.0), 400.0, dt);
    REQUIRE (rigid.has_value());
    REQUIRE (rigid->admittance.rigid());
    for (const auto& band : rigid->bands)
        REQUIRE (band.fittedAbsorption == 0.0);
    REQUIRE (rigid->maxBandError == 0.0);
}

TEST_CASE ("Wall impedance fit: coefficients above the limit are clamped and marked", "[fdtd]")
{
    const auto dt = timeStepFor (400.0);
    const auto fit = spatial::fitBoundaryAdmittance (flat (0.99), 400.0, dt);
    REQUIRE (fit.has_value());
    REQUIRE (fit->admittance.conductance == 1.0 / spatial::realImpedanceForDiffuseAbsorption (spatial::absorptionLimit));
    for (const auto& band : fit->bands)
    {
        REQUIRE (band.clamped);
        REQUIRE (band.materialAbsorption == 0.99);
        REQUIRE (band.targetAbsorption == spatial::absorptionLimit);
    }

    const auto mixed = spatial::fitBoundaryAdmittance ({ 0.5, 0.99, 0.6, 0.7, 0.7, 0.7, 0.7 }, 400.0, dt);
    REQUIRE (mixed.has_value());
    REQUIRE (mixed->bands.size() == 3);
    REQUIRE_FALSE (mixed->bands[0].clamped);
    REQUIRE (mixed->bands[1].clamped);
    REQUIRE (mixed->bands[1].targetAbsorption == spatial::absorptionLimit);
    REQUIRE_FALSE (mixed->bands[2].clamped);
    REQUIRE (mixed->admittance.valid());
}

TEST_CASE ("Wall impedance fit: the bands and points used follow the grid", "[fdtd]")
{
    const auto plaster = spatial::findPresetMaterial ("plasterboard");
    REQUIRE (plaster != nullptr);
    for (const auto& [maximumHz, bandCount] : { std::pair { 200.0, std::size_t { 2 } }, std::pair { 400.0, std::size_t { 3 } },
                                                std::pair { 800.0, std::size_t { 4 } } })
    {
        INFO ("f_max " << maximumHz);
        const auto fit = spatial::fitBoundaryAdmittance (plaster->absorption, maximumHz, timeStepFor (maximumHz));
        REQUIRE (fit.has_value());
        REQUIRE (fit->bands.size() == bandCount);
        for (std::size_t b = 0; b < bandCount; ++b)
        {
            REQUIRE (fit->bands[b].centreHz == spatial::nominalBandFrequenciesHz[b]);
            REQUIRE (fit->bands[b].materialAbsorption == plaster->absorption[b]);
        }
        REQUIRE (fit->pointFrequenciesHz.front() == spatial::BoundaryFit::lowestPointHz);
        REQUIRE (fit->pointFrequenciesHz.back() == fit->bands.back().centreHz);
        for (std::size_t p = 1; p < fit->pointFrequenciesHz.size(); ++p)
            REQUIRE_THAT (fit->pointFrequenciesHz[p] / fit->pointFrequenciesHz[p - 1], WithinRel (std::exp2 (1.0 / 3.0), 1e-12));
    }

    // A band centre at or above a quarter of the sample rate is not used:
    // fs = 3000 Hz keeps 125 to 500 Hz even for f_max 800 Hz.
    const auto coarse = spatial::fitBoundaryAdmittance (plaster->absorption, 800.0, 1.0 / 3000.0);
    REQUIRE (coarse.has_value());
    REQUIRE (coarse->bands.size() == 3);
}

TEST_CASE ("Wall impedance fit: the same input gives the same fit and invalid input none", "[fdtd]")
{
    const auto dt = timeStepFor (400.0);
    const auto carpet = spatial::findPresetMaterial ("carpet");
    REQUIRE (carpet != nullptr);
    const auto first = spatial::fitBoundaryAdmittance (carpet->absorption, 400.0, dt);
    const auto second = spatial::fitBoundaryAdmittance (carpet->absorption, 400.0, dt);
    REQUIRE (first.has_value());
    REQUIRE (second.has_value());
    requireSameFit (*first, *second);

    auto bands = carpet->absorption;
    bands[3] = notANumber;
    REQUIRE_FALSE (spatial::fitBoundaryAdmittance (bands, 400.0, dt).has_value());
    bands[3] = -0.01;
    REQUIRE_FALSE (spatial::fitBoundaryAdmittance (bands, 400.0, dt).has_value());
    bands[3] = infinity;
    REQUIRE_FALSE (spatial::fitBoundaryAdmittance (bands, 400.0, dt).has_value());
    for (const auto maximumHz : { 0.0, -1.0, notANumber, infinity })
        REQUIRE_FALSE (spatial::fitBoundaryAdmittance (carpet->absorption, maximumHz, dt).has_value());
    for (const auto step : { 0.0, -1e-4, notANumber, infinity })
        REQUIRE_FALSE (spatial::fitBoundaryAdmittance (carpet->absorption, 400.0, step).has_value());
}

TEST_CASE ("Wall impedance fit: every shipped material gives a passive wall with its errors recorded", "[fdtd]")
{
    for (const auto maximumHz : { 200.0, 400.0, 800.0 })
    {
        const auto dt = timeStepFor (maximumHz);
        for (const auto& material : spatial::presetMaterials())
        {
            INFO ("f_max " << maximumHz << ", " << material.id);
            const auto fit = spatial::fitBoundaryAdmittance (material.absorption, maximumHz, dt);
            REQUIRE (fit.has_value());
            REQUIRE (fit->conversion == spatial::WallImpedanceConversion::diffuseIncidenceLocallyReacting);
            REQUIRE (fit->admittance.valid());
            REQUIRE (fit->admittance.branches.size() <= spatial::BoundaryFit::maxBranches);
            REQUIRE (fit->bands.size() == (maximumHz == 200.0 ? 2u : maximumHz == 400.0 ? 3u : 4u));

            double worst = 0.0;
            for (const auto& band : fit->bands)
            {
                const auto omega = spatial::prewarpedAngularFrequency (band.centreHz, dt);
                const auto alpha = spatial::diffuseAbsorptionOfAdmittance (fit->admittance.at (omega));
                REQUIRE_THAT (band.fittedAbsorption, WithinRel (alpha, 1e-12));
                REQUIRE_FALSE (band.clamped);
                worst = std::max (worst, std::abs (band.fittedAbsorption - band.targetAbsorption)
                                             / std::max (band.targetAbsorption, spatial::BoundaryFit::errorFloor));
            }
            REQUIRE_THAT (fit->maxBandError, WithinRel (worst, 1e-12));
            REQUIRE (fit->withinTolerance == (fit->maxBandError <= spatial::BoundaryFit::tolerance));
            REQUIRE (fit->maxPointError >= fit->maxBandError);
        }
    }
}
