#include "spatial/AcousticImpedanceModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <numeric>
#include <utility>

namespace spatial
{
namespace
{
constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

// atan(x) / x without the division near 0.
double atanOverX (double x) noexcept
{
    if (std::abs (x) < 1e-8)
        return 1.0 - x * x / 3.0;
    return std::atan (x) / x;
}

// The real specific impedance at which the diffuse absorption peaks (about
// 1.567), found once by golden-section search.
double peakImpedance()
{
    static const double value = []
    {
        constexpr double invPhi = 0.6180339887498949;
        double low = 1.0;
        double high = 3.0;
        double a = high - invPhi * (high - low);
        double b = low + invPhi * (high - low);
        double fa = diffuseAbsorption (a);
        double fb = diffuseAbsorption (b);
        for (int iteration = 0; iteration < 200 && high - low > 1e-15; ++iteration)
        {
            if (fa < fb)
            {
                low = a;
                a = b;
                fa = fb;
                b = low + invPhi * (high - low);
                fb = diffuseAbsorption (b);
            }
            else
            {
                high = b;
                b = a;
                fb = fa;
                a = high - invPhi * (high - low);
                fa = diffuseAbsorption (a);
            }
        }
        return 0.5 * (low + high);
    }();
    return value;
}

// 1000 * 2^(i/3) Hz, exact at the octave centres (i a multiple of 3).
double thirdOctaveHz (int index) noexcept
{
    const auto octave = index >= 0 ? index / 3 : -((-index + 2) / 3);
    const auto remainder = index - 3 * octave; // 0, 1 or 2
    return std::ldexp (1000.0 * std::exp2 (static_cast<double> (remainder) / 3.0), octave);
}

// The admittance described by the search parameters
//   x = [ln g0, (ln f0, ln Q, ln G) per branch],
// where a branch resonates at f0 with quality factor Q and peak conductance
// G: r = 1 / G, l = Q r / (2 pi f0), k = Q r (2 pi f0).
BoundaryAdmittance toAdmittance (const std::vector<double>& x)
{
    BoundaryAdmittance admittance;
    admittance.conductance = std::exp (x[0]);
    for (std::size_t first = 1; first + 3 <= x.size(); first += 3)
    {
        const auto omega = 2.0 * std::numbers::pi * std::exp (x[first]);
        const auto quality = std::exp (x[first + 1]);
        const auto resistance = 1.0 / std::exp (x[first + 2]);
        admittance.branches.push_back ({ quality * resistance / omega, resistance, quality * resistance * omega });
    }
    return admittance;
}

// Bounds of the search (outside them the cost is infinite). The quality
// factor is at most 3: a resonance is then at least f0 / 3 wide (about half
// an octave), wider than the 1/3-octave spacing of the points, so no peak can
// hide between two points.
constexpr double lowestLogConductance = -27.631021115928547; // ln 1e-12
constexpr double highestLogConductance = 4.605170185988092;  // ln 1e2
constexpr double lowestLogResonance = 0.0;                   // ln 1 Hz
constexpr double highestLogResonance = 11.512925464970229;   // ln 1e5 Hz
constexpr double lowestLogQuality = -6.907755278982137;      // ln 1e-3
constexpr double highestLogQuality = 1.0986122886681098;     // ln 3

bool inBounds (const std::vector<double>& x) noexcept
{
    const auto within = [] (double value, double low, double high) noexcept { return value >= low && value <= high; };
    if (! within (x[0], lowestLogConductance, highestLogConductance))
        return false;
    for (std::size_t first = 1; first + 3 <= x.size(); first += 3)
        if (! within (x[first], lowestLogResonance, highestLogResonance) || ! within (x[first + 1], lowestLogQuality, highestLogQuality)
            || ! within (x[first + 2], lowestLogConductance, highestLogConductance))
            return false;
    return true;
}

struct FitProblem
{
    std::vector<double> omegas;  // prewarped angular frequencies of the points
    std::vector<double> targets; // target absorption at the points
    std::vector<double> targetConductances; // 1 / (real impedance of the target), for starting guesses

    [[nodiscard]] double cost (const std::vector<double>& x) const
    {
        if (! inBounds (x))
            return infinity;
        const auto admittance = toAdmittance (x);
        double sum = 0.0;
        for (std::size_t point = 0; point < omegas.size(); ++point)
        {
            const auto alpha = diffuseAbsorptionOfAdmittance (admittance.at (omegas[point]));
            if (! std::isfinite (alpha))
                return infinity;
            const auto error = std::log ((alpha + BoundaryFit::errorFloor) / (targets[point] + BoundaryFit::errorFloor));
            sum += error * error;
        }
        return sum;
    }
};

struct SearchResult
{
    std::vector<double> x;
    double value = infinity;
};

// The Nelder-Mead simplex method (reflection 1, expansion 2, contraction
// 1/2, shrink 1/2), from x0 with a simplex of the given step along each
// axis. Deterministic: ties keep the order of the vertices.
SearchResult nelderMead (const FitProblem& problem, const std::vector<double>& x0, double step, std::size_t maxEvaluations)
{
    const auto n = x0.size();
    std::vector<std::vector<double>> vertices (n + 1, x0);
    for (std::size_t axis = 0; axis < n; ++axis)
        vertices[axis + 1][axis] += step;
    std::vector<double> values (n + 1);
    std::size_t evaluations = 0;
    const auto evaluate = [&] (const std::vector<double>& x)
    {
        ++evaluations;
        return problem.cost (x);
    };
    for (std::size_t vertex = 0; vertex <= n; ++vertex)
        values[vertex] = evaluate (vertices[vertex]);

    std::vector<std::size_t> order (n + 1);
    std::vector<double> centroid (n);
    std::vector<double> trial (n);
    std::vector<double> second (n);
    while (evaluations < maxEvaluations)
    {
        std::iota (order.begin(), order.end(), std::size_t { 0 });
        std::stable_sort (order.begin(), order.end(), [&] (std::size_t a, std::size_t b) { return values[a] < values[b]; });
        const auto best = order.front();
        const auto worst = order.back();
        const auto secondWorst = order[n - 1];

        double diameter = 0.0;
        for (std::size_t vertex = 0; vertex <= n; ++vertex)
            for (std::size_t axis = 0; axis < n; ++axis)
                diameter = std::max (diameter, std::abs (vertices[vertex][axis] - vertices[best][axis]));
        if (std::isfinite (values[worst]) && values[worst] - values[best] <= 1e-12 + 1e-8 * values[best] && diameter < 1e-6)
            break;

        std::fill (centroid.begin(), centroid.end(), 0.0);
        for (std::size_t vertex = 0; vertex <= n; ++vertex)
            if (vertex != worst)
                for (std::size_t axis = 0; axis < n; ++axis)
                    centroid[axis] += vertices[vertex][axis];
        for (auto& value : centroid)
            value /= static_cast<double> (n);

        const auto pointAt = [&] (double coefficient, std::vector<double>& out)
        {
            for (std::size_t axis = 0; axis < n; ++axis)
                out[axis] = centroid[axis] + coefficient * (vertices[worst][axis] - centroid[axis]);
        };

        pointAt (-1.0, trial); // reflection
        const auto reflected = evaluate (trial);
        if (reflected < values[best])
        {
            pointAt (-2.0, second); // expansion
            const auto expanded = evaluate (second);
            if (expanded < reflected)
            {
                vertices[worst] = second;
                values[worst] = expanded;
            }
            else
            {
                vertices[worst] = trial;
                values[worst] = reflected;
            }
            continue;
        }
        if (reflected < values[secondWorst])
        {
            vertices[worst] = trial;
            values[worst] = reflected;
            continue;
        }

        const bool outside = reflected < values[worst];
        pointAt (outside ? -0.5 : 0.5, second); // contraction
        const auto contracted = evaluate (second);
        if (outside ? contracted <= reflected : contracted < values[worst])
        {
            vertices[worst] = second;
            values[worst] = contracted;
            continue;
        }

        for (std::size_t vertex = 0; vertex <= n; ++vertex) // shrink towards the best
        {
            if (vertex == best)
                continue;
            for (std::size_t axis = 0; axis < n; ++axis)
                vertices[vertex][axis] = vertices[best][axis] + 0.5 * (vertices[vertex][axis] - vertices[best][axis]);
            values[vertex] = evaluate (vertices[vertex]);
        }
    }

    const auto best = static_cast<std::size_t> (std::distance (values.begin(), std::min_element (values.begin(), values.end())));
    return { vertices[best], values[best] };
}

// A search from x0, then one restart from the best point (a fresh simplex
// gets Nelder-Mead out of a collapsed one). The limits were set on the nine
// shipped materials at 200, 400 and 800 Hz: against 300 (n + 1) evaluations,
// two restarts and a stop at a simplex 1e-9 wide, they halve the time and
// change each band error by at most 0.11 percentage points
// (docs/acoustic-boundary-conditions.md 6.1).
SearchResult search (const FitProblem& problem, const std::vector<double>& x0)
{
    const auto evaluations = 150 * (x0.size() + 1);
    auto result = nelderMead (problem, x0, 0.5, evaluations);
    if (std::isfinite (result.value))
    {
        auto again = nelderMead (problem, result.x, 0.1, evaluations);
        if (again.value < result.value)
            result = std::move (again);
    }
    return result;
}

double relativeError (double fitted, double target) noexcept
{
    return std::abs (fitted - target) / std::max (target, BoundaryFit::errorFloor);
}

// The target absorption at f: the 125 Hz value up to 125 Hz, then the
// straight line between two octave centres in log(alpha) against log(f)
// (in alpha against log(f) when either end is 0).
double targetAt (double frequencyHz, const std::vector<BoundaryFitBand>& bands) noexcept
{
    if (frequencyHz <= bands.front().centreHz)
        return bands.front().targetAbsorption;
    for (const auto& band : bands) // exactly the band's value at its centre
        if (frequencyHz == band.centreHz)
            return band.targetAbsorption;
    for (std::size_t band = 0; band + 1 < bands.size(); ++band)
    {
        const auto& low = bands[band];
        const auto& high = bands[band + 1];
        if (frequencyHz > high.centreHz)
            continue;
        const auto u = std::log2 (frequencyHz / low.centreHz) / std::log2 (high.centreHz / low.centreHz);
        if (low.targetAbsorption > 0.0 && high.targetAbsorption > 0.0)
            return std::exp (std::log (low.targetAbsorption) + u * (std::log (high.targetAbsorption) - std::log (low.targetAbsorption)));
        return low.targetAbsorption + u * (high.targetAbsorption - low.targetAbsorption);
    }
    return bands.back().targetAbsorption;
}

double conductanceFor (double alpha) noexcept
{
    return alpha > 0.0 ? 1.0 / realImpedanceForDiffuseAbsorption (alpha) : 0.0;
}

} // namespace

double diffuseAbsorption (std::complex<double> specificImpedance) noexcept
{
    const auto zr = specificImpedance.real();
    const auto zi = specificImpedance.imag();
    if (std::isnan (zr) || std::isnan (zi))
        return notANumber;
    if (std::isinf (zr) || std::isinf (zi))
        return 0.0; // an infinite impedance: a rigid wall
    if (zr < 0.0)
        return notANumber;
    if (zr == 0.0)
        return 0.0;

    const auto magnitude = std::hypot (zr, zi);
    if (magnitude > 1e100) // 8 Re(1 / zeta), the first term for a nearly rigid wall
        return 8.0 * (zr / magnitude) / magnitude;

    const auto m2 = zr * zr + zi * zi;
    const auto a = zr / m2;
    const auto logTerm = a * std::log1p (2.0 * zr + m2);
    const auto arcTerm = ((zr - zi) * (zr + zi) / m2) * atanOverX (zi / (1.0 + zr)) / (1.0 + zr);
    return 8.0 * a * (1.0 - logTerm + arcTerm);
}

double diffuseAbsorptionOfAdmittance (std::complex<double> specificAdmittance) noexcept
{
    const auto gr = specificAdmittance.real();
    const auto gi = specificAdmittance.imag();
    if (std::isnan (gr) || std::isnan (gi))
        return notANumber;
    if (std::isinf (gr) || std::isinf (gi))
        return 0.0; // an impedance of 0: a pressure-release wall reflects everything
    if (gr < 0.0)
        return notANumber;
    if (gr == 0.0 && gi == 0.0)
        return 0.0;
    if (std::hypot (gr, gi) < 1e-100)
        return 8.0 * gr;
    return diffuseAbsorption (1.0 / specificAdmittance);
}

double realImpedanceForDiffuseAbsorption (double alpha) noexcept
{
    if (! std::isfinite (alpha) || alpha < 0.0 || alpha > absorptionLimit)
        return notANumber;
    if (alpha == 0.0)
        return infinity;

    // diffuseAbsorption falls from its peak towards 0 as zeta grows (about
    // 8 / zeta): bisect on ln(zeta) between the peak and a value below alpha.
    double low = peakImpedance();
    double high = std::max (2.0 * low, 16.0 / alpha);
    while (diffuseAbsorption (high) > alpha)
        high *= 2.0;
    for (int iteration = 0; iteration < 200; ++iteration)
    {
        const auto middle = std::sqrt (low * high);
        if (middle <= low || middle >= high)
            break;
        if (diffuseAbsorption (middle) > alpha)
            low = middle;
        else
            high = middle;
    }
    return std::sqrt (low * high);
}

bool BoundaryAdmittance::rigid() const noexcept
{
    return conductance == 0.0 && branches.empty();
}

bool BoundaryAdmittance::valid() const noexcept
{
    const auto ok = [] (double value) noexcept { return std::isfinite (value) && value >= 0.0; };
    if (! ok (conductance))
        return false;
    return std::ranges::all_of (branches,
                                [&] (const BoundaryBranch& branch)
                                {
                                    return ok (branch.massSeconds) && ok (branch.resistance) && ok (branch.stiffnessPerSecond)
                                        && (branch.massSeconds > 0.0 || branch.resistance > 0.0 || branch.stiffnessPerSecond > 0.0);
                                });
}

std::complex<double> BoundaryAdmittance::at (double angularFrequency) const noexcept
{
    std::complex<double> sum { conductance, 0.0 };
    const std::complex<double> s { 0.0, angularFrequency };
    for (const auto& branch : branches)
        sum += s / (branch.massSeconds * s * s + branch.resistance * s + branch.stiffnessPerSecond);
    return sum;
}

double prewarpedAngularFrequency (double frequencyHz, double timeStepSeconds) noexcept
{
    const auto x = std::numbers::pi * frequencyHz * timeStepSeconds;
    if (! (x >= 0.0 && x < 0.5 * std::numbers::pi) || ! (timeStepSeconds > 0.0))
        return notANumber;
    return 2.0 * std::tan (x) / timeStepSeconds;
}

std::optional<BoundaryFit> fitBoundaryAdmittance (const MaterialBands& absorption, double maximumFrequencyHz, double timeStepSeconds)
{
    if (! std::isfinite (maximumFrequencyHz) || maximumFrequencyHz <= 0.0 || ! std::isfinite (timeStepSeconds) || timeStepSeconds <= 0.0)
        return std::nullopt;
    if (! std::ranges::all_of (absorption, [] (double value) { return std::isfinite (value) && value >= 0.0; }))
        return std::nullopt;

    const auto quarterRateHz = 0.25 / timeStepSeconds;
    BoundaryFit fit;
    for (std::size_t band = 0; band < materialBandCount; ++band)
    {
        const auto centre = nominalBandFrequenciesHz[band];
        if (band > 0 && (centre / std::numbers::sqrt2 >= maximumFrequencyHz || centre >= quarterRateHz))
            break;
        BoundaryFitBand entry;
        entry.centreHz = centre;
        entry.materialAbsorption = absorption[band];
        entry.clamped = absorption[band] > absorptionLimit;
        entry.targetAbsorption = std::min (absorption[band], absorptionLimit);
        fit.bands.push_back (entry);
    }

    const auto flat = std::ranges::all_of (fit.bands, [&] (const BoundaryFitBand& band)
                                           { return band.targetAbsorption == fit.bands.front().targetAbsorption; });
    if (flat)
    {
        fit.admittance.conductance = conductanceFor (fit.bands.front().targetAbsorption);
        const auto alpha = diffuseAbsorptionOfAdmittance (fit.admittance.conductance);
        for (auto& band : fit.bands)
        {
            band.fittedAbsorption = alpha;
            fit.maxBandError = std::max (fit.maxBandError, relativeError (alpha, band.targetAbsorption));
        }
        fit.maxPointError = fit.maxBandError;
        fit.withinTolerance = fit.maxBandError <= BoundaryFit::tolerance;
        return fit;
    }

    FitProblem problem;
    for (int index = -15;; ++index)
    {
        const auto frequency = thirdOctaveHz (index);
        if (frequency > fit.bands.back().centreHz)
            break;
        fit.pointFrequenciesHz.push_back (frequency);
        problem.omegas.push_back (prewarpedAngularFrequency (frequency, timeStepSeconds));
        problem.targets.push_back (targetAt (frequency, fit.bands));
        problem.targetConductances.push_back (conductanceFor (problem.targets.back()));
    }

    const auto positive = [] (double value) { return value > 0.0; };
    std::vector<double> conductances;
    std::ranges::copy_if (problem.targetConductances, std::back_inserter (conductances), positive);
    const auto lowest = conductances.empty() ? 1e-6 : std::ranges::min (conductances);
    const auto highest = conductances.empty() ? 1e-6 : std::ranges::max (conductances);
    double logMean = 0.0;
    for (const auto value : conductances)
        logMean += std::log (value);
    logMean = conductances.empty() ? std::log (1e-6) : logMean / static_cast<double> (conductances.size());

    const auto clampLog = [] (double value) { return std::clamp (value, lowestLogConductance, highestLogConductance); };
    const auto bandErrorOf = [&] (const BoundaryAdmittance& admittance)
    {
        double worst = 0.0;
        for (const auto& band : fit.bands)
        {
            const auto alpha = diffuseAbsorptionOfAdmittance (admittance.at (prewarpedAngularFrequency (band.centreHz, timeStepSeconds)));
            worst = std::max (worst, std::isfinite (alpha) ? relativeError (alpha, band.targetAbsorption) : infinity);
        }
        return worst;
    };

    // Branch counts 0 .. maxBranches; each count starts from the best fit
    // of the count before, with one more branch at a set of resonances.
    std::vector<double> resonances;
    for (auto f = 0.5 * fit.pointFrequenciesHz.front(); f <= 2.0 * fit.bands.back().centreHz * (1.0 + 1e-12); f *= 2.0)
        resonances.push_back (f);

    SearchResult previous = search (problem, { clampLog (logMean) });
    BoundaryAdmittance chosen = toAdmittance (previous.x);
    double chosenError = bandErrorOf (chosen);
    for (std::size_t branchCount = 1; branchCount <= BoundaryFit::maxBranches && chosenError > BoundaryFit::tolerance; ++branchCount)
    {
        SearchResult best;
        const auto tryStart = [&] (std::vector<double> x0)
        {
            auto result = search (problem, x0);
            if (result.value < best.value)
                best = std::move (result);
        };
        for (const auto resonance : resonances)
            for (const auto quality : { 0.3, 1.5 })
            {
                const auto nearest = std::ranges::min_element (fit.pointFrequenciesHz, {}, [&] (double f) { return std::abs (std::log (f / resonance)); });
                const auto index = static_cast<std::size_t> (std::distance (fit.pointFrequenciesHz.begin(), nearest));
                const auto peak = std::max (problem.targetConductances[index], lowest);
                auto x0 = previous.x;
                x0.insert (x0.end(), { std::log (resonance), std::log (quality), clampLog (std::log (peak)) });
                tryStart (x0);
                if (branchCount == 1)
                {
                    x0[0] = clampLog (std::log (0.1 * lowest));
                    x0[3] = clampLog (std::log (highest));
                    tryStart (x0);
                }
            }
        if (! std::isfinite (best.value))
            break;
        previous = best;
        const auto candidate = toAdmittance (best.x);
        const auto error = bandErrorOf (candidate);
        if (error < chosenError)
        {
            chosen = candidate;
            chosenError = error;
        }
    }

    fit.admittance = chosen;
    for (auto& band : fit.bands)
        band.fittedAbsorption = diffuseAbsorptionOfAdmittance (chosen.at (prewarpedAngularFrequency (band.centreHz, timeStepSeconds)));
    fit.maxBandError = chosenError;
    for (std::size_t point = 0; point < problem.omegas.size(); ++point)
        fit.maxPointError = std::max (fit.maxPointError,
                                      relativeError (diffuseAbsorptionOfAdmittance (chosen.at (problem.omegas[point])), problem.targets[point]));
    fit.withinTolerance = chosenError <= BoundaryFit::tolerance;
    return fit;
}

} // namespace spatial
