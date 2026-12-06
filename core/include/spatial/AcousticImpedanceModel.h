#pragma once

#include "spatial/FrequencyBands.h"

#include <complex>
#include <cstddef>
#include <optional>
#include <vector>

namespace spatial
{

// Wall impedances of the low-frequency wave simulation, made from the
// absorption coefficients of the materials (docs/acoustic-model.md 8.10,
// docs/acoustic-boundary-conditions.md 5 and 6).
//
// A material only gives energy absorption coefficients in octave bands;
// they do not determine an impedance. The conversion rests on assumptions
// that the owner chose on 2026-12-05 (docs/development-plan.md 6.3) and that
// every BoundaryFit records:
//   - the wall is locally reacting;
//   - the material's coefficients are diffuse-incidence (random-incidence)
//     values, and the wall's admittance is fitted so that its
//     diffuse-incidence absorption matches them;
//   - below the 125 Hz band the 125 Hz value holds (an extrapolation: there
//     is no data);
//   - a coefficient above absorptionLimit is treated as absorptionLimit.

// The highest diffuse-incidence absorption used. A locally reacting wall
// cannot absorb more than about 0.9512 of a diffuse field (reached at a real
// specific impedance of about 1.567; computed in this design from R36 eq.
// (2) and (9), not found in the literature); 0.951 keeps the inversion
// below that peak.
inline constexpr double absorptionLimit = 0.951;

// The diffuse-incidence absorption coefficient of a locally reacting wall of
// specific impedance zeta = Z / (rho c) (R36 eq. (9); eq. (2) when zeta is
// real):
//   alpha = (8 zr / |z|^2) [1 - (zr / |z|^2) ln(1 + 2 zr + |z|^2)
//           + ((zr^2 - zi^2) / (zi |z|^2)) atan(zi / (1 + zr))].
// It equals 2 * integral over 0..pi/2 of (1 - |R(theta)|^2) sin(theta)
// cos(theta) with R(theta) = (zeta cos(theta) - 1) / (zeta cos(theta) + 1)
// (R35 eq. (3), (4)). 0 for an infinite impedance (a rigid wall) or a real
// part of 0; NaN for a negative real part (an active wall) or a value that
// is not finite.
[[nodiscard]] double diffuseAbsorption (std::complex<double> specificImpedance) noexcept;

// The same for a specific admittance gamma = rho c / Z (0 is a rigid wall).
[[nodiscard]] double diffuseAbsorptionOfAdmittance (std::complex<double> specificAdmittance) noexcept;

// The real specific impedance zeta >= 1.567 (the hard side of the peak)
// whose diffuse-incidence absorption is alpha. Infinity for alpha = 0; NaN
// when alpha is not finite, is negative or is above absorptionLimit.
[[nodiscard]] double realImpedanceForDiffuseAbsorption (double alpha) noexcept;

// The real specific impedance xi_max at which the diffuse-incidence
// absorption peaks (about 1.567; found once by golden-section search). No
// complex impedance absorbs more (checked numerically in LF-Step 2b,
// acoustic-boundary-conditions.md 6.3).
[[nodiscard]] double peakAbsorptionImpedance() noexcept;

// One series R-L-C branch of a wall admittance, divided by rho c (R25 eq.
// (10) and (11); docs/acoustic-model.md 8.9):
//   gamma_m(s) = s / (massSeconds s^2 + resistance s + stiffnessPerSecond),
// with l = L / (rho c), r = R / (rho c) and k = 1 / (C rho c). The branch
// current u = rho c v is in Pa.
struct BoundaryBranch
{
    double massSeconds = 0.0;        // l, s
    double resistance = 0.0;         // r, no unit
    double stiffnessPerSecond = 0.0; // k, 1/s

    friend bool operator== (const BoundaryBranch&, const BoundaryBranch&) = default;
};

// The specific admittance of a locally reacting wall:
//   gamma(s) = conductance + sum over the branches of gamma_m(s).
// Every coefficient is 0 or more, so the wall is passive (R25 V). The
// default is a rigid wall.
struct BoundaryAdmittance
{
    double conductance = 0.0; // the frequency-independent part (a branch of resistance only)
    std::vector<BoundaryBranch> branches;

    // No conductance and no branch.
    [[nodiscard]] bool rigid() const noexcept;

    // Every value finite and 0 or more, and each branch with at least one
    // positive coefficient.
    [[nodiscard]] bool valid() const noexcept;

    // gamma(j w) for an angular frequency w (rad/s).
    [[nodiscard]] std::complex<double> at (double angularFrequency) const noexcept;

    friend bool operator== (const BoundaryAdmittance&, const BoundaryAdmittance&) = default;
};

// The angular frequency at which the continuous admittance must be evaluated
// so that the trapezoidal (bilinear) discretisation of the wall (R25 eq.
// (29)) has that value at frequencyHz: (2 / dt) tan(pi f dt). The wall of a
// grid with time step dt has, at f, the continuous admittance at this
// frequency. NaN when pi f dt is not in [0, pi/2).
[[nodiscard]] double prewarpedAngularFrequency (double frequencyHz, double timeStepSeconds) noexcept;

// How the impedances were made. One method so far; recorded so that a
// result says which assumptions it rests on.
enum class WallImpedanceConversion
{
    // Locally reacting, diffuse-incidence absorption matched by a passive
    // R-L-C circuit, 125 Hz value held below 125 Hz, clamp at absorptionLimit.
    diffuseIncidenceLocallyReacting
};

// One octave band of a fit.
struct BoundaryFitBand
{
    double centreHz = 0.0;           // nominal octave centre (125, 250, 500, ...)
    double materialAbsorption = 0.0; // the material's coefficient
    double targetAbsorption = 0.0;   // after the clamp at absorptionLimit
    bool clamped = false;            // materialAbsorption > absorptionLimit
    double fittedAbsorption = 0.0;   // diffuse absorption of the (continuous) fitted wall at centreHz
};

// The wall admittance fitted to a material, with what it rests on.
struct BoundaryFit
{
    // Highest number of R-L-C branches (owner's decision, 2026-12-05).
    static constexpr std::size_t maxBranches = 3;
    // The relative difference allowed at the octave centres (owner's
    // decision, 2026-12-05). A fit beyond it is kept (the best one found)
    // and marked.
    static constexpr double tolerance = 0.10;
    // The bands fitted: 125 Hz to 1 kHz, for every grid (owner's decision,
    // 2026-12-06, LF-Step 2b: the low-frequency IR is used up to
    // sqrt(2) f_c, at most 707 Hz).
    static constexpr std::size_t bandCount = 4;
    // Below this frequency the 125 Hz coefficient is used.
    static constexpr double extrapolatedBelowHz = 125.0;
    // The lowest fit point (1/3 octave, base 2: 1000 * 2^(-15/3); the
    // nominal 31.5 Hz).
    static constexpr double lowestPointHz = 31.25;
    // Errors are relative to max(target, this): a target of 0 then counts an
    // absorption of up to 10^-5 as within the tolerance.
    static constexpr double errorFloor = 1e-4;

    WallImpedanceConversion conversion = WallImpedanceConversion::diffuseIncidenceLocallyReacting;
    BoundaryAdmittance admittance;
    // The octave bands used: the bandCount bands from 125 Hz.
    std::vector<BoundaryFitBand> bands;
    // The 1/3-octave points the circuit was fitted at (empty when the
    // targets are all the same and the conductance is exact).
    std::vector<double> pointFrequenciesHz;
    // max |fitted - target| / max(target, errorFloor) over the bands, and
    // over all the fit points.
    double maxBandError = 0.0;
    double maxPointError = 0.0;
    bool withinTolerance = true;
};

// Fits a continuous wall admittance to a material's absorption
// coefficients (docs/acoustic-model.md 8.10). It depends on the
// coefficients only, not on the grid: every maximum frequency and time step
// gets the same wall (owner's decision, 2026-12-06, LF-Step 2b). The
// trapezoidal rule then shifts it in frequency by tan(pi f dt) / (pi f dt)
// (prewarpedAngularFrequency; at most about 1 % up to the flat band of the
// low-frequency IR with 8 points per wavelength).
//   - the bands used are the bandCount bands from 125 Hz (125 Hz to 1 kHz);
//   - the targets are the coefficients clamped at absorptionLimit, at the
//     1/3-octave points 1000 * 2^(i/3) Hz from 31.25 Hz to 1 kHz: the
//     125 Hz value up to 125 Hz, and between two octave centres the
//     straight line between them in log(absorption) against log(frequency)
//     (in absorption against log(frequency) when either end is 0);
//   - equal targets give a conductance only, exact (0 gives a rigid wall);
//     otherwise a conductance with 0 to maxBranches R-L-C branches is
//     fitted, minimising sum over the points of
//     ln((alpha + 10^-4) / (target + 10^-4))^2 with alpha evaluated at
//     2 pi f; the first branch count within the tolerance at the octave
//     centres is taken, or the fit with the smallest error at the centres;
//   - the conductance plus the peak conductances 1 / r of the branches is
//     at most 1 / peakAbsorptionImpedance() (about 0.638), so that
//     |gamma(j w)| <= 1 / xi_max at every frequency: the wall is never
//     softer than the impedance of the highest diffuse absorption (owner's
//     decision, 2026-12-06; it keeps the fit off the soft solutions, which
//     absorb a diffuse field about as much).
// The fit is deterministic. Empty when a coefficient is not finite or is
// negative.
[[nodiscard]] std::optional<BoundaryFit> fitBoundaryAdmittance (const MaterialBands& absorption);

} // namespace spatial
