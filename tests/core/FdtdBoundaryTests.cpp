// Tests of the absorbing walls of the low-frequency wave simulation
// (docs/wave-acoustics-validation.md 4.1, items 1 to 6, 8 and 9).

#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdBoundaryCondition.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/WaveField.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
using Complex = std::complex<double>;
constexpr double soundSpeed = 343.0;
constexpr double pi = std::numbers::pi;
constexpr double cubicCourant = 0.95 / std::numbers::sqrt3; // lambda of a cubic 3-D grid

// The reflection of the discrete wall at frequency f (docs/acoustic-model.md
// 8.9): R_d = (S - Q e^{j kx h / 2}) / (S + Q e^{-j kx h / 2}) with
// S = lambda_x sin(kx h / 2) and Q = (Gamma / 2) sin(w dt), where kx comes
// from sin^2(w dt / 2) = lambda_x^2 sin^2(kx h / 2) + lambda_y^2 sin^2(ky h / 2)
// and Gamma is the wall's admittance at the prewarped frequency. R_d is
// referred to the wall's face.
struct DiscreteReflection
{
    Complex reflection;
    double kxh = 0.0;
};

DiscreteReflection discreteReflection (double frequencyHz, double dt, double lambdaX, Complex gamma, double lambdaY = 0.0, double kyh = 0.0)
{
    const auto w = 2.0 * pi * frequencyHz;
    const auto sx = std::sqrt (std::pow (std::sin (0.5 * w * dt), 2) - std::pow (lambdaY * std::sin (0.5 * kyh), 2)) / lambdaX;
    const auto kxh = 2.0 * std::asin (sx);
    const auto s = lambdaX * std::sin (0.5 * kxh);
    const auto q = 0.5 * gamma * std::sin (w * dt);
    const auto half = Complex { 0.0, 0.5 * kxh };
    return { (s - q * std::exp (half)) / (s + q * std::exp (-half)), kxh };
}

Complex discreteAdmittance (const spatial::BoundaryAdmittance& admittance, double frequencyHz, double dt)
{
    return admittance.at (spatial::prewarpedAngularFrequency (frequencyHz, dt));
}

// sum_n x[n] e^{-j 2 pi f n dt}
Complex spectrumAt (std::span<const double> x, double frequencyHz, double dt)
{
    Complex sum {};
    for (std::size_t n = 0; n < x.size(); ++n)
        sum += x[n] * std::polar (1.0, -2.0 * pi * frequencyHz * static_cast<double> (n) * dt);
    return sum;
}

double maxAbs (std::span<const double> x)
{
    double m = 0.0;
    for (const auto v : x)
        m = std::max (m, std::abs (v));
    return m;
}

// The largest magnitude in the last 5 % of a window.
double tail (std::span<const double> x)
{
    return maxAbs (x.subspan (x.size() - x.size() / 20));
}

// s^n = g^n - g^{n-1} for a Gaussian g of width sigma centred at 8 sigma:
// in a tube it makes a Gaussian pressure pulse.
std::vector<double> gaussianDifference (double sigmaSeconds, double dt)
{
    const auto centre = 8.0 * sigmaSeconds;
    const auto count = static_cast<std::size_t> (2.0 * centre / dt) + 2;
    std::vector<double> signal (count);
    double before = 0.0;
    for (std::size_t n = 0; n < count; ++n)
    {
        const auto t = static_cast<double> (n) * dt - centre;
        const auto g = std::exp (-t * t / (2.0 * sigmaSeconds * sigmaSeconds));
        signal[n] = g - before;
        before = g;
    }
    return signal;
}

// The same for a Gaussian-modulated cosine at f0 with spectral width sigmaF.
std::vector<double> modulatedGaussianDifference (double f0, double sigmaHz, double dt)
{
    const auto sigmaSeconds = 1.0 / (2.0 * pi * sigmaHz);
    const auto centre = 8.0 * sigmaSeconds;
    const auto count = static_cast<std::size_t> (2.0 * centre / dt) + 1;
    std::vector<double> signal (count);
    double before = 0.0;
    for (std::size_t n = 0; n < count; ++n)
    {
        const auto t = static_cast<double> (n) * dt - centre;
        const auto g = std::exp (-t * t / (2.0 * sigmaSeconds * sigmaSeconds)) * std::cos (2.0 * pi * f0 * t);
        signal[n] = g - before;
        before = g;
    }
    return signal;
}

spatial::FdtdWalls wallsWith (std::initializer_list<spatial::Face> faces, const spatial::BoundaryAdmittance& admittance)
{
    spatial::FdtdWalls walls {};
    for (const auto face : faces)
        walls[spatial::faceIndex (face)] = admittance;
    return walls;
}

spatial::BoundaryAdmittance conductance (double g)
{
    spatial::BoundaryAdmittance admittance;
    admittance.conductance = g;
    return admittance;
}

// The pressure at one cell of a tube of one cell's cross section, with the
// signal added to one cell and the given wall at x = L.
std::vector<double> runTube (std::size_t cells, double spacingM, double dt, const spatial::BoundaryAdmittance& rightWall, std::size_t sourceCell,
                             std::size_t receiverCell, const std::vector<double>& signal, std::size_t steps)
{
    const auto grid = spatial::FdtdGrid::withTimeStep ({ static_cast<double> (cells) * spacingM, spacingM, spacingM }, { cells, 1, 1 }, soundSpeed, dt);
    REQUIRE (grid.has_value());
    spatial::FdtdSolver solver (*grid, wallsWith ({ spatial::Face::right }, rightWall));
    const std::array<spatial::FdtdCellWeight, 1> injection { { { sourceCell, 1.0 } } };
    std::vector<double> out (steps);
    for (std::size_t n = 0; n < steps; ++n)
    {
        out[n] = solver.current()[receiverCell];
        solver.advance (injection, n < signal.size() ? signal[n] : 0.0);
    }
    return out;
}

// The normal-incidence tube of items 1 and 6: h of the 400 Hz, 10-point
// grid, the cubic grid's Courant number, the wall 29.5 cells from the
// receiver. The window (0.41 s) leaves about 0.2 s after the reflection for
// the slowest wall here to ring out: the reflection of the plasterboard
// circuit has a pole at about -97 /s. The wave reflected from the left wall comes back to the
// receiver about 800 steps after the window ends.
struct NormalTube
{
    static constexpr double spacingM = 0.08575;
    static constexpr std::size_t cellsWithWall = 730;
    static constexpr std::size_t cellsLong = 1500;
    static constexpr std::size_t sourceCell = 40;
    static constexpr std::size_t receiverCell = 700;
    static constexpr std::size_t steps = 3000;
    double dt = cubicCourant * spacingM / soundSpeed;
    // Spectrum below 10^-12 of its peak at 1 kHz.
    std::vector<double> signal = gaussianDifference (std::sqrt (2.0 * std::log (1e12)) / (2.0 * pi * 1000.0), dt);
    std::vector<double> incident = runTube (cellsLong, spacingM, dt, {}, sourceCell, receiverCell, signal, steps);

    // The measured reflection at f, and the discrete one for the same
    // admittance.
    struct Measured
    {
        Complex measured;
        DiscreteReflection expected;
    };

    std::vector<Measured> measure (const spatial::BoundaryAdmittance& wall, std::span<const double> frequenciesHz) const
    {
        const auto withWall = runTube (cellsWithWall, spacingM, dt, wall, sourceCell, receiverCell, signal, steps);
        std::vector<double> reflected (steps);
        for (std::size_t n = 0; n < steps; ++n)
            reflected[n] = withWall[n] - incident[n];
        const auto peak = maxAbs (incident);
        REQUIRE (tail (incident) <= 1e-9 * peak);
        REQUIRE (tail (reflected) <= 1e-9 * peak);

        const auto distanceCells = static_cast<double> (cellsWithWall - receiverCell) - 0.5;
        std::vector<Measured> result;
        for (const auto f : frequenciesHz)
        {
            const auto expected = discreteReflection (f, dt, cubicCourant, discreteAdmittance (wall, f, dt));
            const auto ratio = spectrumAt (reflected, f, dt) / spectrumAt (incident, f, dt);
            result.push_back ({ ratio * std::exp (Complex { 0.0, 2.0 * expected.kxh * distanceCells }), expected });
        }
        return result;
    }
};

std::vector<double> frequenciesTo400Hz()
{
    std::vector<double> result;
    for (int f = 20; f <= 400; f += 10)
        result.push_back (f);
    return result;
}

// The x-chain that a y-mode of a tube obeys (validation 4.1, item 2):
//   X^{n+1} = 2 X^n - X^{n-1} + lambda^2 (X_{i+1} - 2 X_i + X_{i-1}) - mu X_i
// with mu = 4 lambda^2 sin^2(ky h / 2), a rigid wall at x = 0 and a wall of
// conductance g at x = L.
class ModeChain
{
public:
    ModeChain (std::size_t cells, double kyh, double g)
        : current (cells, 0.0), previous (cells, 0.0), mu (4.0 * cubicCourant * cubicCourant * std::pow (std::sin (0.5 * kyh), 2)),
          wallTerm (0.5 * cubicCourant * g)
    {
    }

    [[nodiscard]] const std::vector<double>& field() const noexcept { return current; }

    void advance (std::size_t sourceCell, double amount)
    {
        const auto l2 = cubicCourant * cubicCourant;
        const auto n = current.size();
        next.resize (n);
        for (std::size_t i = 0; i < n; ++i)
        {
            const auto p = current[i];
            const auto left = i > 0 ? current[i - 1] - p : 0.0;
            const auto right = i + 1 < n ? current[i + 1] - p : 0.0;
            next[i] = 2.0 * p - previous[i] + l2 * (right + left) - mu * p;
        }
        next[sourceCell] += amount;
        next[n - 1] = (next[n - 1] + wallTerm * previous[n - 1]) / (1.0 + wallTerm);
        std::swap (previous, current);
        std::swap (current, next);
    }

private:
    std::vector<double> current;
    std::vector<double> previous;
    std::vector<double> next;
    double mu;
    double wallTerm;
};

// An oblique case of item 2.
struct ObliqueCase
{
    double angleDegrees;
    std::size_t yCells;
    std::size_t mode;
    std::size_t cellsWithWall;
    std::size_t cellsLong;
    std::size_t receiverCell;
    std::size_t steps;
};

constexpr double obliqueSpacingM = 0.1;
constexpr std::size_t obliqueSourceCell = 20;

double obliqueDt()
{
    return cubicCourant * obliqueSpacingM / soundSpeed;
}

double kyhOf (const ObliqueCase& c)
{
    return pi * static_cast<double> (c.mode) / static_cast<double> (c.yCells);
}

double frequencyOf (double kxh, double kyh)
{
    const auto s = cubicCourant * std::sqrt (std::pow (std::sin (0.5 * kxh), 2) + std::pow (std::sin (0.5 * kyh), 2));
    return 2.0 * std::asin (s) / (2.0 * pi * obliqueDt());
}

// f0 and the signal of a case: the wave vector at angleDegrees from the
// normal (0 deg: kx h = 0.45), the spectrum e^{-32} of its peak at cut-on.
struct ObliqueSignal
{
    double f0 = 0.0;
    std::vector<double> signal;
};

ObliqueSignal obliqueSignal (const ObliqueCase& c)
{
    const auto kyh = kyhOf (c);
    const auto kxh = c.mode == 0 ? 0.45 : kyh / std::tan (c.angleDegrees * pi / 180.0);
    const auto f0 = frequencyOf (kxh, kyh);
    const auto cutOn = c.mode == 0 ? 0.0 : frequencyOf (0.0, kyh);
    return { f0, modulatedGaussianDifference (f0, (f0 - cutOn) / 8.0, obliqueDt()) };
}

std::vector<double> runChain (std::size_t cells, double kyh, double g, std::size_t receiverCell, const std::vector<double>& signal, std::size_t steps)
{
    ModeChain chain (cells, kyh, g);
    std::vector<double> out (steps);
    for (std::size_t n = 0; n < steps; ++n)
    {
        out[n] = chain.field()[receiverCell];
        chain.advance (obliqueSourceCell, n < signal.size() ? signal[n] : 0.0);
    }
    return out;
}

constexpr std::array<ObliqueCase, 3> obliqueCases { {
    { 0.0, 8, 0, 440, 1200, 400, 2000 },
    { 30.0, 8, 1, 640, 1600, 600, 3300 },
    { 60.0, 4, 1, 1440, 3600, 1400, 12000 },
} };

// The energy decay time: the least-squares line through 10 log10(E / E0)
// between -5 and -35 dB, RT = -60 / slope.
double decayTime (std::span<const double> energies, double dt)
{
    double st = 0.0, sl = 0.0, stt = 0.0, stl = 0.0;
    double count = 0.0;
    for (std::size_t n = 0; n < energies.size(); ++n)
    {
        const auto level = 10.0 * std::log10 (energies[n] / energies.front());
        if (level > -5.0 || level < -35.0)
            continue;
        const auto t = static_cast<double> (n) * dt;
        st += t;
        sl += level;
        stt += t * t;
        stl += t * level;
        count += 1.0;
    }
    REQUIRE (count >= 10.0);
    const auto slope = (count * stl - st * sl) / (count * stt - st * st);
    return -60.0 / slope;
}

// Item 5: the n = 1 axial mode along one axis of a room whose two faces
// normal to that axis absorb.
struct AxialDecay
{
    double measured = 0.0;
    double continuous = 0.0;
    double discrete = 0.0;
};

AxialDecay axialDecay (std::size_t axis, double pointsPerWavelength, double alpha)
{
    constexpr std::array<std::array<double, 3>, 3> sizes { { { 6.0, 1.2, 1.0 }, { 1.2, 6.0, 1.0 }, { 1.2, 1.0, 6.0 } } };
    const auto& size = sizes[axis];
    const auto grid = spatial::FdtdGrid::create ({ size[0], size[1], size[2] }, soundSpeed, { 200.0, pointsPerWavelength });
    REQUIRE (grid.has_value());

    const auto xi = spatial::realImpedanceForDiffuseAbsorption (alpha);
    const auto g = 1.0 / xi;
    constexpr std::array<std::array<spatial::Face, 2>, 3> faces { { { spatial::Face::left, spatial::Face::right },
                                                                    { spatial::Face::front, spatial::Face::back },
                                                                    { spatial::Face::floor, spatial::Face::ceiling } } };
    spatial::FdtdSolver solver (*grid, wallsWith ({ faces[axis][0], faces[axis][1] }, conductance (g)));

    const auto n = grid->cellCount (axis);
    std::vector<double> field (grid->cellCount());
    for (std::size_t k = 0; k < grid->cellCount (2); ++k)
        for (std::size_t j = 0; j < grid->cellCount (1); ++j)
            for (std::size_t i = 0; i < grid->cellCount (0); ++i)
            {
                const std::array<std::size_t, 3> index { i, j, k };
                field[grid->cellIndex (i, j, k)] = std::cos (pi * (static_cast<double> (index[axis]) + 0.5) / static_cast<double> (n));
            }
    REQUIRE (solver.setState (field, field));

    const auto lengthM = size[axis];
    const auto reflection = (xi - 1.0) / (xi + 1.0);
    AxialDecay result;
    result.continuous = 3.0 * lengthM * std::log (10.0) / (soundSpeed * std::log (1.0 / reflection));

    // The discrete prediction at the mode's frequency: |R_d| and the group
    // velocity c cos(k h / 2) / cos(w dt / 2) of the axis.
    const auto dt = grid->timeStepSeconds();
    const auto h = grid->spacingM (axis);
    const auto lambda = soundSpeed * dt / h;
    const auto kh = pi / static_cast<double> (n);
    const auto wdt = 2.0 * std::asin (lambda * std::sin (0.5 * kh));
    const auto frequency = wdt / (2.0 * pi * dt);
    const auto rd = std::abs (discreteReflection (frequency, dt, lambda, g).reflection);
    const auto groupVelocity = soundSpeed * std::cos (0.5 * kh) / std::cos (0.5 * wdt);
    result.discrete = 3.0 * lengthM * std::log (10.0) / (groupVelocity * std::log (1.0 / rd));

    const auto steps = static_cast<std::size_t> (0.75 * result.continuous / dt) + 100;
    std::vector<double> energies;
    energies.reserve (steps);
    for (std::size_t step = 0; step < steps; ++step)
    {
        energies.push_back (solver.energy());
        solver.advance();
    }
    REQUIRE (10.0 * std::log10 (energies.back() / energies.front()) < -35.0);
    result.measured = decayTime (energies, dt);
    return result;
}

// Items 3 and 4: the room of 5 x 4 x 3 m with six equal walls.
double roomDecayTime (double alpha)
{
    const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, soundSpeed, { 200.0, 8.0 });
    REQUIRE (grid.has_value());
    const auto g = 1.0 / spatial::realImpedanceForDiffuseAbsorption (alpha);
    spatial::FdtdWalls walls {};
    walls.fill (conductance (g));
    spatial::FdtdSolver solver (*grid, walls);
    const spatial::AcousticExcitation source (*grid, { 1.1, 0.9, 1.3 }, spatial::differencedLowPassPulse (grid->sampleRateHz(), 240.0));
    const auto length = source.signal().size();
    for (std::size_t n = 0; n < length; ++n)
        solver.advance (source.weights(), source.gain() * source.value (n));

    std::vector<double> energies { solver.energy() };
    const auto limit = static_cast<std::size_t> (3.0 / grid->timeStepSeconds());
    while (10.0 * std::log10 (energies.back() / energies.front()) > -36.0)
    {
        REQUIRE (energies.size() < limit);
        solver.advance();
        energies.push_back (solver.energy());
    }
    return decayTime (energies, grid->timeStepSeconds());
}

// Energy after the source has stopped never grows: by more than 10^-10 of
// the largest energy, and by more than 10^-10 of itself while it is at least
// 10^-20 of the largest. Below that lies the rounding of a uniform static
// pressure: it is a stationary solution of the pressure-only scheme even
// with absorbing walls, the energy does not count it, and its rounding
// leaves an energy below 10^-32 of the start (seen with a random start).
void requireEnergyNeverGrows (std::span<const double> energies)
{
    const auto largest = *std::ranges::max_element (energies);
    for (std::size_t n = 1; n < energies.size(); ++n)
    {
        INFO ("step " << n);
        REQUIRE (std::isfinite (energies[n]));
        REQUIRE (energies[n] - energies[n - 1] <= 1e-10 * largest);
        if (energies[n - 1] >= 1e-20 * largest)
            REQUIRE (energies[n] <= energies[n - 1] * (1.0 + 1e-10));
    }
}

const spatial::AcousticMaterial& preset (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

// Item 8: the small room of 8 x 8 x 8 cells.
spatial::FdtdGrid smallRoom()
{
    auto grid = spatial::FdtdGrid::create ({ 1.0, 1.1, 1.2 }, soundSpeed, { 200.0, 8.0 });
    REQUIRE (grid.has_value());
    REQUIRE (grid->cellCount() == 512);
    return *grid;
}

spatial::FdtdWalls mixedWalls()
{
    constexpr std::array<std::string_view, 6> ids { "concrete", "wood", "plasterboard", "carpet", "curtain", "absorber_panel" };
    spatial::FdtdWalls walls {};
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
    {
        const auto fit = spatial::fitBoundaryAdmittance (preset (ids[face]).absorption);
        REQUIRE (fit.has_value());
        walls[face] = fit->admittance;
    }
    return walls;
}

std::vector<double> randomField (std::size_t count)
{
    std::mt19937 engine (20261205u);
    std::uniform_real_distribution<double> distribution (-1.0, 1.0);
    std::vector<double> field (count);
    for (auto& value : field)
        value = distribution (engine);
    return field;
}

// Runs from a random field and returns the energies from the first step
// on. The walls start at rest, which does not fit an arbitrary p^{n-1} and
// p^n: the branch equation of the step before (R25 eq. (29)) does not hold
// for them, and the energy balance holds from the energy after the first
// step on (docs/acoustic-model.md 8.9).
std::vector<double> energiesFromRandomField (const spatial::FdtdGrid& grid, const spatial::FdtdWalls& walls, std::size_t steps)
{
    spatial::FdtdSolver solver (grid, walls);
    const auto field = randomField (grid.cellCount());
    auto before = field;
    for (auto& value : before)
        value *= 0.5;
    REQUIRE (solver.setState (field, before));
    solver.advance();
    std::vector<double> energies;
    energies.reserve (steps);
    for (std::size_t n = 0; n < steps; ++n)
    {
        energies.push_back (solver.energy());
        solver.advance();
    }
    return energies;
}
} // namespace

TEST_CASE ("FDTD walls: normal incidence on a resistive wall matches the discrete reflection", "[fdtd]")
{
    const NormalTube tube;
    const auto frequencies = frequenciesTo400Hz();
    for (const auto xi : { 1.6, 2.0, 5.0, 20.0, 100.0, 800.0 })
    {
        const auto g = 1.0 / xi;
        const auto results = tube.measure (conductance (g), frequencies);
        for (std::size_t i = 0; i < frequencies.size(); ++i)
        {
            INFO ("xi " << xi << ", " << frequencies[i] << " Hz");
            const auto& r = results[i];
            REQUIRE (std::abs (r.measured - r.expected.reflection) <= 1e-4);
            if (frequencies[i] <= 100.0) // at least 40 points per wavelength
            {
                const auto kh = 2.0 * pi * frequencies[i] / soundSpeed * NormalTube::spacingM;
                const auto bound = 2.0 * g * g * kh / ((1.0 + g) * (1.0 + g)) + 1e-4;
                REQUIRE (std::abs (r.measured - (xi - 1.0) / (xi + 1.0)) <= bound);
            }
        }
    }
}

TEST_CASE ("FDTD walls: a y-mode in the solver follows the one-dimensional chain", "[fdtd]")
{
    constexpr std::size_t cells = 300;
    constexpr std::size_t steps = 1500;
    constexpr double g = 0.5;
    const auto dt = obliqueDt();
    for (const auto& c : obliqueCases)
    {
        INFO ("angle " << c.angleDegrees);
        const auto grid = spatial::FdtdGrid::withTimeStep ({ cells * obliqueSpacingM, static_cast<double> (c.yCells) * obliqueSpacingM, obliqueSpacingM },
                                                           { cells, c.yCells, 1 }, soundSpeed, dt);
        REQUIRE (grid.has_value());
        spatial::FdtdSolver solver (*grid, wallsWith ({ spatial::Face::right }, conductance (g)));
        std::vector<double> shape (c.yCells);
        std::vector<spatial::FdtdCellWeight> injection;
        for (std::size_t j = 0; j < c.yCells; ++j)
        {
            shape[j] = std::cos (kyhOf (c) * (static_cast<double> (j) + 0.5));
            injection.push_back ({ grid->cellIndex (obliqueSourceCell, j, 0), shape[j] });
        }
        const auto signal = obliqueSignal (c).signal;
        ModeChain chain (cells, kyhOf (c), g);
        double largest = 0.0;
        double worst = 0.0;
        for (std::size_t n = 0; n < steps; ++n)
        {
            const auto amount = n < signal.size() ? signal[n] : 0.0;
            solver.advance (injection, amount);
            chain.advance (obliqueSourceCell, amount);
            const auto field = solver.current();
            for (std::size_t j = 0; j < c.yCells; ++j)
                for (std::size_t i = 0; i < cells; ++i)
                {
                    const auto expected = chain.field()[i] * shape[j];
                    largest = std::max (largest, std::abs (expected));
                    worst = std::max (worst, std::abs (field[grid->cellIndex (i, j, 0)] - expected));
                }
        }
        REQUIRE (largest > 0.0);
        REQUIRE (worst <= 1e-9 * largest);
    }
}

TEST_CASE ("FDTD walls: oblique incidence on a resistive wall matches the discrete reflection", "[fdtd]")
{
    const auto dt = obliqueDt();
    for (const auto& c : obliqueCases)
    {
        const auto [f0, signal] = obliqueSignal (c);
        const auto kyh = kyhOf (c);
        const auto incident = runChain (c.cellsLong, kyh, 0.0, c.receiverCell, signal, c.steps);
        const auto peak = maxAbs (incident);
        REQUIRE (tail (incident) <= 1e-9 * peak);
        for (const auto xi : { 2.0, 10.0, 50.0 })
        {
            const auto withWall = runChain (c.cellsWithWall, kyh, 1.0 / xi, c.receiverCell, signal, c.steps);
            std::vector<double> reflected (c.steps);
            for (std::size_t n = 0; n < c.steps; ++n)
                reflected[n] = withWall[n] - incident[n];
            REQUIRE (tail (reflected) <= 1e-9 * peak);
            const auto distanceCells = static_cast<double> (c.cellsWithWall - c.receiverCell) - 0.5;
            for (const auto f : { 0.97 * f0, f0, 1.03 * f0 })
            {
                INFO ("angle " << c.angleDegrees << ", xi " << xi << ", " << f << " Hz");
                const auto expected = discreteReflection (f, dt, cubicCourant, 1.0 / xi, cubicCourant, kyh);
                const auto measured = spectrumAt (reflected, f, dt) / spectrumAt (incident, f, dt)
                                    * std::exp (Complex { 0.0, 2.0 * expected.kxh * distanceCells });
                REQUIRE (std::abs (measured - expected.reflection) <= 1e-4);
            }
        }
    }
}

TEST_CASE ("FDTD walls: the discrete oblique reflection tends to the continuous one", "[fdtd]")
{
    for (const auto xi : { 2.0, 10.0, 50.0 })
        for (const auto angle : { 0.0, 30.0, 60.0 })
        {
            const auto theta = angle * pi / 180.0;
            const auto g = 1.0 / xi;
            const auto gPrime = g / std::cos (theta);
            const auto continuous = (xi * std::cos (theta) - 1.0) / (xi * std::cos (theta) + 1.0);
            std::array<double, 3> differences {};
            for (std::size_t p = 0; p < 3; ++p)
            {
                const auto points = 40.0 * static_cast<double> (1 << p);
                const auto kh = 2.0 * pi / points;
                const auto kxh = kh * std::cos (theta);
                const auto kyh = kh * std::sin (theta);
                const auto wdt = 2.0 * std::asin (cubicCourant * std::sqrt (std::pow (std::sin (0.5 * kxh), 2) + std::pow (std::sin (0.5 * kyh), 2)));
                const auto dt = 1e-4;
                const auto discrete = discreteReflection (wdt / (2.0 * pi * dt), dt, cubicCourant, g, cubicCourant, kyh);
                differences[p] = std::abs (discrete.reflection - continuous);
                INFO ("xi " << xi << ", " << angle << " deg, " << points << " points");
                REQUIRE (differences[p] <= 2.0 * gPrime * gPrime * kxh / ((1.0 + gPrime) * (1.0 + gPrime)) + 1e-4);
            }
            INFO ("xi " << xi << ", " << angle << " deg");
            for (std::size_t p = 1; p < 3; ++p)
            {
                const auto ratio = differences[p] / differences[p - 1];
                REQUIRE (ratio >= 0.25);
                REQUIRE (ratio <= 0.6);
            }
        }
}

TEST_CASE ("FDTD walls: frequency-dependent walls match the discrete reflection", "[fdtd]")
{
    const NormalTube tube;
    const auto frequencies = frequenciesTo400Hz();
    const auto plaster = spatial::fitBoundaryAdmittance (preset ("plasterboard").absorption);
    REQUIRE (plaster.has_value());
    REQUIRE_FALSE (plaster->admittance.branches.empty());

    const auto lossless = [] (double massSeconds, double resonanceHz)
    {
        spatial::BoundaryAdmittance a;
        const auto w = 2.0 * pi * resonanceHz;
        a.branches.push_back ({ massSeconds, 0.0, w * w * massSeconds });
        return a;
    };
    spatial::BoundaryAdmittance noMass;
    noMass.branches.push_back ({ 0.0, 0.5, 2000.0 });
    spatial::BoundaryAdmittance noSpring;
    noSpring.branches.push_back ({ 2e-3, 0.3, 0.0 });
    spatial::BoundaryAdmittance combined;
    combined.conductance = 0.05;
    combined.branches.push_back ({ 5e-4, 1.0, 1e3 });
    combined.branches.push_back ({ 0.0, 2.0, 1e4 });

    const std::array<std::pair<const char*, spatial::BoundaryAdmittance>, 5> walls { {
        { "plasterboard", plaster->admittance },
        { "lossless", lossless (1e-3, 150.0) },
        { "no mass", noMass },
        { "no spring", noSpring },
        { "conductance and branches", combined },
    } };
    for (const auto& [name, wall] : walls)
    {
        const auto results = tube.measure (wall, frequencies);
        for (std::size_t i = 0; i < frequencies.size(); ++i)
        {
            INFO (name << ", " << frequencies[i] << " Hz");
            REQUIRE (std::abs (results[i].measured - results[i].expected.reflection) <= 1e-4);
            if (std::string_view { name } == "lossless")
                REQUIRE_THAT (std::abs (results[i].expected.reflection), WithinAbs (1.0, 1e-12));
        }
    }
}

TEST_CASE ("FDTD walls: an axial mode decays at the rate its reflection gives", "[fdtd]")
{
    struct Case
    {
        std::size_t axis;
        double points;
        double alpha;
    };
    for (const auto& c : { Case { 0, 8.0, 0.10 }, Case { 0, 8.0, 0.29 }, Case { 0, 8.0, 0.55 }, Case { 0, 16.0, 0.29 }, Case { 0, 16.0, 0.55 },
                           Case { 1, 8.0, 0.29 }, Case { 2, 8.0, 0.29 } })
    {
        INFO ("axis " << c.axis << ", " << c.points << " points, alpha " << c.alpha);
        const auto decay = axialDecay (c.axis, c.points, c.alpha);
        INFO ("measured " << decay.measured << " s, continuous " << decay.continuous << " s, discrete " << decay.discrete << " s");
        REQUIRE (std::abs (decay.measured / decay.continuous - 1.0) <= 0.02);
        REQUIRE (std::abs (decay.measured / decay.discrete - 1.0) <= 0.02);
    }
}

TEST_CASE ("FDTD walls: a room decays faster with more absorption and within the modal bounds", "[fdtd]")
{
    constexpr double volume = 5.0 * 4.0 * 3.0;
    constexpr double surface = 2.0 * (5.0 * 4.0 + 4.0 * 3.0 + 5.0 * 3.0);
    constexpr double inverseLengths = 1.0 / 5.0 + 1.0 / 4.0 + 1.0 / 3.0;
    double previous = 1e9;
    for (const auto alpha : { 0.10, 0.29, 0.55 })
    {
        const auto g = 1.0 / spatial::realImpedanceForDiffuseAbsorption (alpha);
        const auto fastest = 3.0 * std::log (10.0) * volume / (soundSpeed * g * surface);
        const auto slowest = 3.0 * std::log (10.0) / (soundSpeed * g * (inverseLengths + 1.0 / 5.0));
        const auto measured = roomDecayTime (alpha);
        INFO ("alpha " << alpha << ": " << measured << " s, bounds " << 0.95 * fastest << " to " << 1.15 * slowest << " s");
        REQUIRE (measured >= 0.95 * fastest);
        REQUIRE (measured <= 1.15 * slowest);
        REQUIRE (measured < previous);
        previous = measured;
    }
}

TEST_CASE ("FDTD walls: plasterboard makes the 125 Hz band decay faster than the 250 Hz band", "[fdtd]")
{
    spatial::WaveFieldRequest request;
    request.room = { 3.0, 2.5, 2.0 };
    request.materials.fill (preset ("plasterboard"));
    request.speedOfSoundMetresPerSecond = soundSpeed;
    request.sourcePositionM = { 0.7, 0.6, 0.5 };
    request.receiverPositionsM = { { 2.3, 1.9, 1.4 }, { 1.6, 0.8, 1.2 } };
    request.maximumFrequencyHz = 400.0;
    request.durationSeconds = 1.0;
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->completed);
    for (const auto& signal : result->receiverSignals)
    {
        // Each value converted on purpose (MSVC warns of the implicit
        // conversion in the range constructor, C4244).
        std::vector<float> waveform (signal.size());
        std::transform (signal.begin(), signal.end(), waveform.begin(), [] (double value) { return static_cast<float> (value); });
        const auto lengthSeconds = static_cast<double> (waveform.size()) / result->sampleRateHz;
        const auto analysis = spatial::analyzeDecay (waveform, result->sampleRateHz, lengthSeconds);
        const auto low = spatial::reverberationTimeSeconds (analysis.bands[0]);
        const auto high = spatial::reverberationTimeSeconds (analysis.bands[1]);
        REQUIRE (low.has_value());
        REQUIRE (high.has_value());
        INFO ("125 Hz band " << *low << " s, 250 Hz band " << *high << " s");
        REQUIRE (*high > 1.5 * *low);
    }
}

TEST_CASE ("FDTD walls: walls of different materials stay stable for longer than the longest IR", "[fdtd]")
{
    const auto grid = smallRoom();
    spatial::FdtdSolver solver (grid, mixedWalls());
    REQUIRE (solver.wallStateSize() > 0);
    const spatial::AcousticExcitation source (grid, { 0.3, 0.4, 0.5 }, spatial::differencedLowPassPulse (grid.sampleRateHz(), 240.0));
    const auto steps = static_cast<std::size_t> (10.5 * grid.sampleRateHz());
    const auto second = static_cast<std::size_t> (grid.sampleRateHz());

    // The corner and edge cells: two or three indices on a wall.
    std::vector<std::size_t> cornersAndEdges;
    for (std::size_t k = 0; k < 8; ++k)
        for (std::size_t j = 0; j < 8; ++j)
            for (std::size_t i = 0; i < 8; ++i)
                if ((i == 0 || i == 7) + (j == 0 || j == 7) + (k == 0 || k == 7) >= 2)
                    cornersAndEdges.push_back (grid.cellIndex (i, j, k));

    std::vector<double> energies;
    double firstSecond = 0.0;
    double lastSecond = 0.0;
    for (std::size_t n = 0; n < steps; ++n)
    {
        solver.advance (source.weights(), source.gain() * source.value (n));
        if (n >= source.signal().size())
            energies.push_back (solver.energy());
        double cornerPeak = 0.0;
        for (const auto cell : cornersAndEdges)
            cornerPeak = std::max (cornerPeak, std::abs (solver.current()[cell]));
        if (n < second)
            firstSecond = std::max (firstSecond, cornerPeak);
        if (n + second >= steps)
            lastSecond = std::max (lastSecond, cornerPeak);
    }
    requireEnergyNeverGrows (energies);
    REQUIRE (std::ranges::all_of (solver.current(), [] (double p) { return std::isfinite (p); }));
    REQUIRE (firstSecond > 0.0);
    REQUIRE (lastSecond < firstSecond);
}

TEST_CASE ("FDTD walls: without excitation the field and the walls stay exactly at rest", "[fdtd]")
{
    const auto grid = smallRoom();
    spatial::FdtdSolver solver (grid, mixedWalls());
    for (std::size_t n = 0; n < 10000; ++n)
        solver.advance();
    REQUIRE (std::ranges::all_of (solver.current(), [] (double p) { return p == 0.0; }));
    REQUIRE (std::ranges::all_of (solver.previous(), [] (double p) { return p == 0.0; }));
    REQUIRE (solver.wallEnergy() == 0.0);
    REQUIRE (solver.energy() == 0.0);
}

TEST_CASE ("FDTD walls: a random field loses energy at every step", "[fdtd]")
{
    const auto grid = smallRoom();
    requireEnergyNeverGrows (energiesFromRandomField (grid, mixedWalls(), 20000));
}

TEST_CASE ("FDTD walls: lossless branches keep the total energy", "[fdtd]")
{
    const auto grid = smallRoom();
    spatial::BoundaryAdmittance lossless;
    lossless.branches.push_back ({ 1e-3, 0.0, 900.0 });
    lossless.branches.push_back ({ 2e-4, 0.0, 3e3 });
    spatial::FdtdWalls walls {};
    walls.fill (lossless);
    const auto energies = energiesFromRandomField (grid, walls, 20000);
    for (std::size_t n = 0; n < energies.size(); ++n)
    {
        INFO ("step " << n);
        REQUIRE (std::abs (energies[n] - energies.front()) <= 1e-10 * energies.front());
    }
}

TEST_CASE ("FDTD walls: extreme absorption and degenerate branches stay stable", "[fdtd]")
{
    const auto grid = smallRoom();
    std::vector<std::pair<std::string, spatial::BoundaryAdmittance>> walls;
    for (const auto alpha : { 0.0, 0.01, 0.951, 0.99 })
    {
        spatial::MaterialBands bands {};
        bands.fill (alpha);
        const auto fit = spatial::fitBoundaryAdmittance (bands);
        REQUIRE (fit.has_value());
        REQUIRE (fit->bands.front().clamped == (alpha > spatial::absorptionLimit));
        walls.emplace_back ("alpha " + std::to_string (alpha), fit->admittance);
    }
    const auto branch = [] (double l, double r, double k)
    {
        spatial::BoundaryAdmittance a;
        a.branches.push_back ({ l, r, k });
        return a;
    };
    walls.emplace_back ("no mass", branch (0.0, 0.5, 2000.0));
    walls.emplace_back ("no resistance", branch (1e-3, 0.0, 900.0));
    walls.emplace_back ("no spring", branch (2e-3, 0.3, 0.0));
    walls.emplace_back ("resistance only", branch (0.0, 0.7, 0.0));
    walls.emplace_back ("spring only", branch (0.0, 0.0, 500.0));
    walls.emplace_back ("mass only", branch (1e-3, 0.0, 0.0));
    walls.emplace_back ("conductance 100", conductance (100.0));
    for (const auto& [name, admittance] : walls)
    {
        INFO (name);
        REQUIRE (admittance.valid());
        spatial::FdtdWalls six {};
        six.fill (admittance);
        const auto energies = energiesFromRandomField (grid, six, 20000);
        requireEnergyNeverGrows (energies);
    }
}

TEST_CASE ("FDTD walls: swapping the source and the receiver near absorbing walls gives the same signal", "[fdtd]")
{
    // validation 4.2: with absorbing walls the update is still symmetric (the
    // wall terms belong to single cells) and the source and the receiver use
    // the same weights (mirrored within half a cell of every wall), so the
    // response from A to B equals the one from B to A to rounding. The
    // receiver measurements near a wall then hold for a source there. Both
    // points are within half a cell of three walls; tolerance as the rigid
    // test of the solver: 1e-9 of the peak.
    const auto grid = spatial::FdtdGrid::create ({ 2.3, 1.9, 1.7 }, soundSpeed, { 200.0, 8.0 });
    REQUIRE (grid.has_value());
    auto walls = mixedWalls();
    walls[static_cast<std::size_t> (spatial::Face::left)] = conductance (1.0 / spatial::realImpedanceForDiffuseAbsorption (0.951));
    walls[static_cast<std::size_t> (spatial::Face::back)] = {}; // one rigid wall
    REQUIRE_FALSE (walls[static_cast<std::size_t> (spatial::Face::left)].rigid());

    const spatial::Vec3 a { 0.05, 1.85, 0.04 }; // near the left wall, the back wall (rigid) and the floor
    const spatial::Vec3 b { 2.27, 0.03, 1.62 }; // near the right wall, the front wall and the ceiling
    const auto half = 0.5 * grid->spacingM (0);
    REQUIRE (a.x < half);
    REQUIRE (2.3 - b.x < half);
    REQUIRE (a.z < 0.5 * grid->spacingM (2));
    REQUIRE (b.y < 0.5 * grid->spacingM (1));
    const auto signal = spatial::differencedLowPassPulse (grid->sampleRateHz(), 240.0);
    const spatial::AcousticExcitation fromA (*grid, a, signal);
    const spatial::AcousticExcitation fromB (*grid, b, signal);
    const std::vector<spatial::AcousticReceiver> atB { spatial::AcousticReceiver (*grid, b) };
    const std::vector<spatial::AcousticReceiver> atA { spatial::AcousticReceiver (*grid, a) };
    const auto ab = spatial::runFdtd (*grid, walls, fromA, atB, 1500);
    const auto ba = spatial::runFdtd (*grid, walls, fromB, atA, 1500);
    REQUIRE (ab.completed);
    REQUIRE (ba.completed);
    const auto peak = maxAbs (ab.receiverSignals.front());
    REQUIRE (peak > 0.0);
    double largest = 0.0;
    for (std::size_t n = 0; n < ab.receiverSignals.front().size(); ++n)
        largest = std::max (largest, std::abs (ab.receiverSignals.front()[n] - ba.receiverSignals.front()[n]));
    CHECK (largest <= 1e-9 * peak);
}

TEST_CASE ("FDTD walls: rigid walls, given or fitted, give the rigid solver to the bit", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 2.3, 1.9, 1.7 }, soundSpeed, { 250.0, 10.0 });
    REQUIRE (grid.has_value());
    const spatial::AcousticExcitation source (*grid, { 0.61, 0.43, 0.37 }, spatial::differencedLowPassPulse (grid->sampleRateHz(), 300.0));

    spatial::MaterialBands zero {};
    const auto fit = spatial::fitBoundaryAdmittance (zero);
    REQUIRE (fit.has_value());
    REQUIRE (fit->admittance.rigid());
    spatial::FdtdWalls fitted {};
    fitted.fill (fit->admittance);
    spatial::FdtdWalls invalid {};
    invalid.fill (conductance (std::numeric_limits<double>::quiet_NaN()));

    spatial::FdtdSolver reference (*grid);
    spatial::FdtdSolver withFitted (*grid, fitted);
    spatial::FdtdSolver withInvalid (*grid, invalid);
    REQUIRE (withFitted.wallStateSize() == 0);
    REQUIRE (withInvalid.wallStateSize() == 0);
    for (std::size_t n = 0; n < 2000; ++n)
    {
        const auto amount = source.gain() * source.value (n);
        reference.advance (source.weights(), amount);
        withFitted.advance (source.weights(), amount);
        withInvalid.advance (source.weights(), amount);
    }
    const auto bytes = grid->cellCount() * sizeof (double);
    REQUIRE (std::memcmp (reference.current().data(), withFitted.current().data(), bytes) == 0);
    REQUIRE (std::memcmp (reference.current().data(), withInvalid.current().data(), bytes) == 0);
    REQUIRE (std::memcmp (reference.previous().data(), withFitted.previous().data(), bytes) == 0);
}
