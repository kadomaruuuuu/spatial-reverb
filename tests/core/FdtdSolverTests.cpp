// Tests of the reference solver of the low-frequency wave simulation
// (docs/wave-acoustics-validation.md 2, items 3, 9, 10, 12 to 15, and 3,
// item 6).

#include "FdtdReferences.h"

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double soundSpeed = 343.0;

// A smooth bump of the given half width (cells) centred on 0.
double bump (double offset, double halfWidth)
{
    if (std::abs (offset) >= halfWidth)
        return 0.0;
    const auto c = std::cos (0.5 * std::numbers::pi * offset / halfWidth);
    return c * c * c * c;
}

// A small non-cubic room with positions off the cell centres and close to
// the walls: the general case for the comparisons with the references.
struct SmallScene
{
    spatial::FdtdGrid grid;
    spatial::AcousticExcitation source;
    std::vector<spatial::AcousticReceiver> receivers;
};

SmallScene makeSmallScene()
{
    auto grid = spatial::FdtdGrid::create ({ 2.3, 1.9, 1.7 }, soundSpeed, { 250.0, 10.0 });
    REQUIRE (grid.has_value());
    spatial::AcousticExcitation source (*grid, { 0.61, 0.43, 0.37 }, spatial::differencedLowPassPulse (grid->sampleRateHz(), 300.0));
    std::vector<spatial::AcousticReceiver> receivers;
    receivers.emplace_back (*grid, spatial::Vec3 { 1.83, 1.21, 1.13 });
    receivers.emplace_back (*grid, spatial::Vec3 { 2.25, 0.1, 1.65 }); // within half a cell of two walls: mirrored weights
    receivers.emplace_back (*grid, spatial::Vec3 { 0.0, 1.9, 0.0 });   // on an edge
    return { *grid, std::move (source), std::move (receivers) };
}
} // namespace

TEST_CASE ("FDTD solver: at a Courant number of 1 a pulse in a tube moves one cell per step without changing shape", "[fdtd]")
{
    // Validation 2, item 3: in one dimension with lambda = 1 the scheme is
    // exact (R26 5.3.1). A tube of one cell's cross section between rigid
    // walls is one-dimensional.
    constexpr std::size_t cells = 200;
    const spatial::RoomDimensions tube { 2.0, 0.01, 0.01 };
    const auto grid = spatial::FdtdGrid::withTimeStep (tube, { cells, 1, 1 }, soundSpeed, 0.01 / soundSpeed);
    REQUIRE (grid.has_value());
    REQUIRE_THAT (grid->courantSquared (0), WithinRel (1.0, 1e-14));

    constexpr double halfWidth = 12.0;
    constexpr double start = 100.0;
    // A wave moving towards +x: p^n_i = f(i - start - n), so p^{-1}_i = f(i - start + 1).
    const auto rightMoving = [&] (double i, double n) { return bump (i - start - n, halfWidth); };

    std::vector<double> current (cells);
    std::vector<double> previous (cells);
    for (std::size_t i = 0; i < cells; ++i)
    {
        current[i] = rightMoving (static_cast<double> (i), 0.0);
        previous[i] = rightMoving (static_cast<double> (i), -1.0);
    }
    spatial::FdtdSolver solver (*grid);
    REQUIRE (solver.setState (current, previous));

    // The wall at x = L is the face between cell N - 1 and the mirror cell N:
    // the reflected wave is f(2N - 1 - i - start - n), with the same sign.
    const auto exact = [&] (double i, double n)
    {
        return rightMoving (i, n) + rightMoving (2.0 * static_cast<double> (cells) - 1.0 - i, n);
    };

    double largestError = 0.0;
    for (std::size_t n = 1; n <= 150; ++n) // the pulse reaches the wall after about 88 steps and comes back
    {
        solver.advance();
        for (std::size_t i = 0; i < cells; ++i)
            largestError = std::max (largestError, std::abs (solver.current()[i] - exact (static_cast<double> (i), static_cast<double> (n))));
    }
    // Rounding only (validation 2, item 3: sample-exact). The bump's maximum is 1.
    CHECK (largestError <= 1e-12);

    // After 150 steps the reflected pulse is back near cell 199 - 50 - 12 .. 199 - 50 + 12 and positive.
    const auto peak = std::max_element (solver.current().begin(), solver.current().end());
    CHECK_THAT (*peak, WithinAbs (1.0, 1e-12));
    CHECK (static_cast<std::size_t> (peak - solver.current().begin()) == 2 * cells - 1 - 100 - 150);
}

TEST_CASE ("FDTD solver: the rigid wall at x = 0 reflects a pulse in a tube with the same sign", "[fdtd]")
{
    constexpr std::size_t cells = 120;
    const auto grid = spatial::FdtdGrid::withTimeStep ({ 1.2, 0.01, 0.01 }, { cells, 1, 1 }, soundSpeed, 0.01 / soundSpeed);
    REQUIRE (grid.has_value());

    constexpr double halfWidth = 9.0;
    constexpr double start = 40.0;
    // Moving towards -x: p^n_i = f(i - start + n). The mirror of cell i in the face at -1/2 is -1 - i.
    const auto leftMoving = [&] (double i, double n) { return bump (i - start + n, halfWidth); };
    const auto exact = [&] (double i, double n) { return leftMoving (i, n) + leftMoving (-1.0 - i, n); };

    std::vector<double> current (cells);
    std::vector<double> previous (cells);
    for (std::size_t i = 0; i < cells; ++i)
    {
        current[i] = leftMoving (static_cast<double> (i), 0.0);
        previous[i] = leftMoving (static_cast<double> (i), -1.0);
    }
    spatial::FdtdSolver solver (*grid);
    REQUIRE (solver.setState (current, previous));

    double largestError = 0.0;
    for (std::size_t n = 1; n <= 90; ++n)
    {
        solver.advance();
        for (std::size_t i = 0; i < cells; ++i)
            largestError = std::max (largestError, std::abs (solver.current()[i] - exact (static_cast<double> (i), static_cast<double> (n))));
    }
    CHECK (largestError <= 1e-12);
}

TEST_CASE ("FDTD solver: setState refuses fields of the wrong size", "[fdtd]")
{
    const auto grid = spatial::FdtdGrid::create ({ 2.0, 2.0, 2.0 }, soundSpeed, { 100.0, 10.0 });
    REQUIRE (grid.has_value());
    spatial::FdtdSolver solver (*grid);
    std::vector<double> wrong (grid->cellCount() + 1, 1.0);
    std::vector<double> right (grid->cellCount(), 1.0);
    CHECK_FALSE (solver.setState (wrong, right));
    CHECK_FALSE (solver.setState (right, wrong));
    CHECK (std::all_of (solver.current().begin(), solver.current().end(), [] (double p) { return p == 0.0; }));
    CHECK (solver.step() == 0);
}

TEST_CASE ("FDTD solver: matches the staggered pressure-velocity grid to rounding", "[fdtd]")
{
    // Validation 2, item 15 (the owner's decision of 2026-12-05: a test-only
    // implementation). Tolerance decided before running: double rounding
    // (about 1e-16) times the number of steps (at most 1e4) times 10^3 of
    // room gives 1e-9 of the largest pressure.
    const auto scene = makeSmallScene();
    constexpr std::size_t samples = 1500;
    const auto solver = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples);
    REQUIRE (solver.completed);
    const auto staggered = spatial::test::runStaggered (scene.grid, scene.source, scene.receivers, samples);

    const auto peak = spatial::test::peakMagnitude (solver.receiverSignals);
    REQUIRE (peak > 0.0);
    CHECK (spatial::test::largestDifference (solver.receiverSignals, staggered) <= 1e-9 * peak);
}

TEST_CASE ("FDTD solver: matches the exact modal solution of the discrete system", "[fdtd]")
{
    // Validation 3, item 6, as decided for LF-Step 1 (the owner's decision of
    // 2026-12-05): the receiver signals agree with the sum of the DCT modes of
    // the discrete system, which fixes every peak and valley of the transfer
    // function. Same tolerance as the staggered grid.
    const auto scene = makeSmallScene();
    constexpr std::size_t samples = 1500;
    const auto solver = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples);
    REQUIRE (solver.completed);
    const auto modal = spatial::test::runModalSum (scene.grid, scene.source, scene.receivers, samples);

    const auto peak = spatial::test::peakMagnitude (solver.receiverSignals);
    REQUIRE (peak > 0.0);
    CHECK (spatial::test::largestDifference (solver.receiverSignals, modal) <= 1e-9 * peak);
}

TEST_CASE ("FDTD solver: swapping the source and the receiver gives the same signal", "[fdtd]")
{
    // The update is symmetric (all cells have the same volume) and the source
    // and the receiver use the same weights, so the discrete system is
    // reciprocal: the response from A to B equals the one from B to A, to
    // rounding (the two runs add in a different order). This is why validation
    // 2, item 7 needs to move only the receiver inside a cell in the tests.
    // Tolerance as for the references: 1e-9 of the peak.
    const auto scene = makeSmallScene();
    const spatial::Vec3 a { 0.61, 0.43, 0.37 };
    const spatial::Vec3 b { 2.25, 0.1, 1.65 }; // within half a cell of two walls
    const auto& signal = scene.source.signal();
    const spatial::AcousticExcitation fromA (scene.grid, a, signal);
    const spatial::AcousticExcitation fromB (scene.grid, b, signal);
    const std::vector<spatial::AcousticReceiver> atB { spatial::AcousticReceiver (scene.grid, b) };
    const std::vector<spatial::AcousticReceiver> atA { spatial::AcousticReceiver (scene.grid, a) };
    const auto ab = spatial::runFdtd (scene.grid, fromA, atB, 1500);
    const auto ba = spatial::runFdtd (scene.grid, fromB, atA, 1500);
    const auto peak = spatial::test::peakMagnitude (ab.receiverSignals);
    REQUIRE (peak > 0.0);
    CHECK (spatial::test::largestDifference (ab.receiverSignals, ba.receiverSignals) <= 1e-9 * peak);
}

TEST_CASE ("FDTD solver: the discrete energy stays constant after the source stops", "[fdtd]")
{
    // Validation 2, item 9: relative 1e-10.
    const auto scene = makeSmallScene();
    spatial::FdtdSolver solver (scene.grid);
    const auto& signal = scene.source.signal();
    for (std::size_t n = 0; n < signal.size(); ++n)
        solver.advance (scene.source.weights(), scene.source.gain() * signal[n]);

    // From here on p^{n+1} gets no source term.
    solver.advance();
    const auto reference = solver.energy();
    REQUIRE (reference > 0.0);
    double smallest = reference;
    double largest = reference;
    for (std::size_t n = 0; n < 3000; ++n)
    {
        solver.advance();
        const auto energy = solver.energy();
        smallest = std::min (smallest, energy);
        largest = std::max (largest, energy);
    }
    CHECK ((largest - smallest) / reference <= 1e-10);
}

TEST_CASE ("FDTD solver: stays finite and keeps its energy over more steps than the longest IR", "[fdtd]")
{
    // Validation 2, item 10: the smallest room (8 cells per axis) for more
    // than 10 s of steps. A unit impulse excites every mode of the grid, up to
    // the highest one, which would grow first if the scheme were unstable. It
    // also puts in a net volume, so the mean pressure grows linearly; that is
    // the m = 0 mode, whose energy term stays constant.
    const auto grid = spatial::FdtdGrid::create ({ 1.0, 1.1, 1.2 }, soundSpeed, { 100.0, 10.0 });
    REQUIRE (grid.has_value());
    REQUIRE (grid->cellCounts() == std::array<std::size_t, 3> { 8, 8, 8 });
    const auto steps = static_cast<std::size_t> (std::ceil (10.5 * grid->sampleRateHz()));

    spatial::FdtdSolver solver (*grid);
    const auto weights = grid->pointWeights ({ 0.23, 0.71, 0.37 });
    solver.advance (weights, spatial::pointSourceGain (*grid));
    solver.advance();
    const auto reference = solver.energy();
    REQUIRE (reference > 0.0);

    double largestEnergy = reference;
    bool finite = true;
    for (std::size_t n = 0; n < steps; ++n)
    {
        solver.advance();
        if (n % 64 == 0)
        {
            largestEnergy = std::max (largestEnergy, solver.energy());
            finite = finite && std::all_of (solver.current().begin(), solver.current().end(), [] (double p) { return std::isfinite (p); });
        }
    }
    CHECK (finite);
    CHECK ((largestEnergy - reference) / reference <= 1e-10);
    CHECK (std::isfinite (solver.energy()));
}

TEST_CASE ("FDTD solver: an excitation without DC does not raise the mean pressure of a closed rigid room", "[fdtd]")
{
    // Validation 2, item 12. The room's mean pressure is exactly the m = 0
    // mode, so it is used instead of a time average at one receiver (which
    // would swing with the partial periods of the modes). The differenced
    // pulse has a zero sum and a zero sum of running sums: the mean stays at
    // rounding level. Bound decided before running: steps^1.5 x 1e-16 is
    // about 1e-10 here, so 1e-8 of the largest pressure. A pulse with a unit
    // sum (DC) fills the room and is caught by the same measure.
    const auto grid = spatial::FdtdGrid::create ({ 3.1, 2.4, 2.2 }, soundSpeed, { 150.0, 10.0 });
    REQUIRE (grid.has_value());
    const auto steps = static_cast<std::size_t> (std::ceil (2.0 * grid->sampleRateHz()));
    const spatial::Vec3 position { 0.47, 0.33, 0.29 };

    const auto run = [&] (const std::vector<double>& signal, double& largestMean, double& largestPressure)
    {
        spatial::FdtdSolver solver (*grid);
        const auto gain = spatial::pointSourceGain (*grid);
        const auto weights = grid->pointWeights (position);
        largestMean = 0.0;
        largestPressure = 0.0;
        for (std::size_t n = 0; n < steps; ++n)
        {
            solver.advance (weights, gain * (n < signal.size() ? signal[n] : 0.0));
            double sum = 0.0;
            for (const auto p : solver.current())
            {
                sum += p;
                largestPressure = std::max (largestPressure, std::abs (p));
            }
            if (n >= signal.size())
                largestMean = std::max (largestMean, std::abs (sum / static_cast<double> (grid->cellCount())));
        }
    };

    double mean = 0.0;
    double peak = 0.0;
    run (spatial::differencedLowPassPulse (grid->sampleRateHz(), 180.0), mean, peak);
    REQUIRE (peak > 0.0);
    CHECK (mean <= 1e-8 * peak);

    double meanWithDc = 0.0;
    double peakWithDc = 0.0;
    run (spatial::lowPassPulse (grid->sampleRateHz(), 180.0), meanWithDc, peakWithDc);
    CHECK (meanWithDc > 1e-3 * peakWithDc);
}

TEST_CASE ("FDTD excitation: a pulse that cannot be made is empty for any finite inputs", "[fdtd]")
{
    // Review of LF-Step 1 (P2): the half length ceil(4 fs / fc) is checked
    // as a double before it becomes an integer.
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto largest = std::numeric_limits<double>::max();
    const auto limit = static_cast<double> (spatial::LowPassPulseShape::maxHalfWidthSamples);

    // fs / fc of about 10^303, and a ratio that overflows to infinity.
    CHECK (spatial::lowPassPulse (1000.0, 1e-300).empty());
    CHECK (spatial::differencedLowPassPulse (1000.0, 1e-300).empty());
    CHECK (spatial::lowPassPulse (largest, 1.0).empty());
    CHECK (spatial::differencedLowPassPulse (largest, 1.0).empty());

    // Just above the limit of the half length.
    const auto fs = 1000.0;
    const auto overLimit = spatial::LowPassPulseShape::halfWidthPeriods * fs / (limit + 0.5);
    CHECK (spatial::lowPassPulse (fs, overLimit).empty());

    // Not finite, not positive, or not below the Nyquist frequency.
    CHECK (spatial::lowPassPulse (nan, 100.0).empty());
    CHECK (spatial::lowPassPulse (1000.0, nan).empty());
    CHECK (spatial::lowPassPulse (1000.0, 0.0).empty());
    CHECK (spatial::lowPassPulse (-1000.0, 100.0).empty());
    CHECK (spatial::lowPassPulse (1000.0, 500.0).empty());

    // A pulse within the limit has 2 ceil(4 fs / fc) + 1 samples, and the
    // differenced one 2 more.
    CHECK (spatial::lowPassPulse (1000.0, 4.0).size() == 2001);
    CHECK (spatial::differencedLowPassPulse (1000.0, 4.0).size() == 2003);
}

TEST_CASE ("FDTD solver: a run stops at the next step when asked and reports its progress", "[fdtd]")
{
    // Validation 2, item 13.
    const auto scene = makeSmallScene();
    constexpr std::size_t samples = 400;

    std::vector<double> fractions;
    const auto complete = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples, {}, [&] (double f) { fractions.push_back (f); });
    REQUIRE (complete.completed);
    CHECK (complete.samples == samples);
    REQUIRE (fractions.size() == samples);
    CHECK (std::is_sorted (fractions.begin(), fractions.end()));
    CHECK (std::adjacent_find (fractions.begin(), fractions.end()) == fractions.end()); // strictly increasing
    CHECK_THAT (fractions.back(), WithinAbs (1.0, 1e-15));

    for (const std::size_t stopAfter : { std::size_t { 0 }, std::size_t { 1 }, std::size_t { 137 } })
    {
        CAPTURE (stopAfter);
        std::size_t asked = 0;
        fractions.clear();
        const auto stopped = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples,
                                               [&] { return asked++ < stopAfter; },
                                               [&] (double f) { fractions.push_back (f); });
        CHECK_FALSE (stopped.completed);
        CHECK (stopped.samples == stopAfter);
        CHECK (asked == stopAfter + 1); // not asked again after the refusal
        CHECK (fractions.size() == stopAfter);
        for (std::size_t r = 0; r < scene.receivers.size(); ++r)
        {
            REQUIRE (stopped.receiverSignals[r].size() == stopAfter);
            // The samples recorded before the stop are those of the complete run.
            CHECK (std::equal (stopped.receiverSignals[r].begin(), stopped.receiverSignals[r].end(), complete.receiverSignals[r].begin()));
        }
    }
}

TEST_CASE ("FDTD solver: the same input gives the same output to the bit", "[fdtd]")
{
    // Validation 2, item 14.
    const auto scene = makeSmallScene();
    constexpr std::size_t samples = 600;
    const auto first = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples);
    const auto second = spatial::runFdtd (scene.grid, scene.source, scene.receivers, samples);
    REQUIRE (first.receiverSignals.size() == second.receiverSignals.size());
    for (std::size_t r = 0; r < first.receiverSignals.size(); ++r)
    {
        REQUIRE (first.receiverSignals[r].size() == samples);
        CHECK (std::memcmp (first.receiverSignals[r].data(), second.receiverSignals[r].data(), samples * sizeof (double)) == 0);
    }
}

TEST_CASE ("FDTD solver: the first sample is p^0 = 0 and the source reaches its own cell one step later", "[fdtd]")
{
    // The time convention of docs/acoustic-model.md 8.2: sample n is p^n, and
    // s^n enters p^{n+1}.
    const auto grid = spatial::FdtdGrid::create ({ 2.0, 2.0, 2.0 }, soundSpeed, { 100.0, 10.0 });
    REQUIRE (grid.has_value());
    const auto centre = grid->cellCentreM (4, 4, 4);
    const spatial::AcousticExcitation source (*grid, centre, { 1.0 });
    const std::vector<spatial::AcousticReceiver> receivers { spatial::AcousticReceiver (*grid, centre) };
    const auto run = spatial::runFdtd (*grid, source, receivers, 3);
    REQUIRE (run.completed);
    CHECK (run.receiverSignals[0][0] == 0.0);
    CHECK_THAT (run.receiverSignals[0][1], WithinRel (spatial::pointSourceGain (*grid), 1e-12));
    CHECK_THAT (spatial::pointSourceGain (*grid),
                WithinRel (4.0 * std::numbers::pi * soundSpeed * soundSpeed * grid->timeStepSeconds() * grid->timeStepSeconds() / grid->cellVolumeM3(), 1e-15));
}
