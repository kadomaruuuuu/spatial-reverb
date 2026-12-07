// Tests of the solver of the wave simulation (FdtdParallelSolver, LF-Step 5;
// docs/wave-acoustics-validation.md 7, items 1 and 2, and 7.1). The
// tolerances were decided before the tests were written (owner's decision,
// 2026-12-07): the fields are those of the reference solver FdtdSolver bit
// for bit, for the thread counts 1, 2, 3, 4, 7, 8 and more than the z
// planes; a stopped run takes no further step and leaves no thread running.

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdParallelSolver.h>
#include <spatial/FdtdSolver.h>
#include <spatial/SimulationScene.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
constexpr double soundSpeed = 343.21;

// The data of an empty span may be null, which memcmp must not get even for
// 0 bytes (UndefinedBehaviorSanitizer reports it): two empty spans are equal.
bool sameBits (std::span<const double> a, std::span<const double> b)
{
    if (a.size() != b.size())
        return false;
    if (a.empty())
        return true;
    return std::memcmp (a.data(), b.data(), a.size() * sizeof (double)) == 0;
}

const spatial::AcousticMaterial& preset (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

spatial::BoundaryAdmittance fitted (std::string_view id)
{
    const auto fit = spatial::fitBoundaryAdmittance (preset (id).absorption);
    REQUIRE (fit.has_value());
    return fit->admittance;
}

struct WallCase
{
    std::string name;
    spatial::FdtdWalls walls;
};

// The four wall cases of wave-acoustics-benchmark.md 7.1 and one with a
// single absorbing face (the others rigid).
std::vector<WallCase> wallCases()
{
    spatial::BoundaryAdmittance resistive;
    resistive.conductance = 0.08;
    spatial::FdtdWalls oneFace {};
    oneFace[spatial::faceIndex (spatial::Face::back)] = fitted ("carpet");
    spatial::FdtdWalls plasterboard {};
    plasterboard.fill (fitted ("plasterboard"));
    spatial::FdtdWalls resistiveWalls {};
    resistiveWalls.fill (resistive);
    return { { "rigid", {} },
             { "resistive on 6 faces", resistiveWalls },
             { "plasterboard on 6 faces", plasterboard },
             { "6 materials",
               { fitted ("concrete"), fitted ("wood"), fitted ("plasterboard"), fitted ("carpet"), fitted ("curtain"), fitted ("absorber_panel") } },
             { "carpet on the back wall only", oneFace } };
}

// A grid with the given cell counts and the stable time step of create()
// (0.95 of the limit over the axes of two cells or more).
spatial::FdtdGrid gridWithCounts (const spatial::RoomDimensions& room, std::array<std::size_t, 3> counts)
{
    const std::array<double, 3> lengths { room.widthM, room.depthM, room.heightM };
    double sum = 0.0;
    for (std::size_t axis = 0; axis < 3; ++axis)
        if (counts[axis] > 1)
        {
            const auto spacing = lengths[axis] / static_cast<double> (counts[axis]);
            sum += 1.0 / (spacing * spacing);
        }
    // A single cell has no difference to keep stable: any step will do.
    const auto timeStep = sum > 0.0 ? 0.95 / (soundSpeed * std::sqrt (sum)) : 1e-4;
    const auto grid = spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, timeStep);
    REQUIRE (grid.has_value());
    return *grid;
}

struct GridCase
{
    std::string name;
    spatial::FdtdGrid grid;
};

std::vector<GridCase> gridCases()
{
    const auto room = spatial::FdtdGrid::create ({ 2.1, 1.7, 1.3 }, soundSpeed, { 400.0, 8.0 });
    REQUIRE (room.has_value());
    return { { "2.1 x 1.7 x 1.3 m at 400 Hz", *room },
             { "a column of 1 x 1 x 23 cells", gridWithCounts ({ 0.1, 0.1, 2.3 }, { 1, 1, 23 }) },
             { "a plane of 9 x 1 x 7 cells", gridWithCounts ({ 0.9, 0.1, 0.7 }, { 9, 1, 7 }) },
             { "a slab of 11 x 10 x 2 cells", gridWithCounts ({ 1.1, 1.0, 0.2 }, { 11, 10, 2 }) },
             { "a single cell", gridWithCounts ({ 0.1, 0.1, 0.1 }, { 1, 1, 1 }) } };
}

// A source within half a cell of the floor and the left wall, so that its
// weights fall on wall cells and some cells appear twice (mirror cells).
spatial::AcousticExcitation nearWallSource (const spatial::FdtdGrid& grid)
{
    const auto& room = grid.dimensions();
    const spatial::Vec3 position { 0.2 * grid.spacingM (0), 0.37 * room.depthM, 0.3 * grid.spacingM (2) };
    auto pulse = spatial::differencedLowPassPulse (grid.sampleRateHz(), 0.2 * grid.sampleRateHz());
    REQUIRE_FALSE (pulse.empty());
    return { grid, position, std::move (pulse) };
}

std::vector<std::size_t> threadCounts (const spatial::FdtdGrid& grid)
{
    return { 1, 2, 3, 4, 7, 8, grid.cellCount (2) + 3 };
}
} // namespace

TEST_CASE ("FDTD parallel solver: the fields are those of the reference solver to the bit for every thread count", "[fdtd]")
{
    constexpr std::size_t steps = 120;
    for (const auto& gridCase : gridCases())
        for (const auto& wallCase : wallCases())
        {
            const auto& grid = gridCase.grid;
            const auto source = nearWallSource (grid);
            std::vector<std::vector<double>> currents;
            std::vector<std::vector<double>> previous;
            spatial::FdtdSolver reference (grid, wallCase.walls);
            for (std::size_t n = 0; n < steps; ++n)
            {
                reference.advance (source.weights(), source.gain() * source.value (n));
                currents.emplace_back (reference.current().begin(), reference.current().end());
                previous.emplace_back (reference.previous().begin(), reference.previous().end());
            }

            for (const auto threads : threadCounts (grid))
            {
                CAPTURE (gridCase.name, wallCase.name, threads);
                spatial::FdtdParallelSolver solver (grid, wallCase.walls, threads);
                CHECK (solver.threadCount() == threads);
                CHECK (solver.wallStateSize() == reference.wallStateSize());
                bool same = true;
                std::size_t firstDifferent = steps;
                for (std::size_t n = 0; n < steps; ++n)
                {
                    solver.advance (source.weights(), source.gain() * source.value (n));
                    if (same && ! (sameBits (solver.current(), currents[n]) && sameBits (solver.previous(), previous[n])))
                    {
                        same = false;
                        firstDifferent = n;
                    }
                }
                CAPTURE (firstDifferent);
                CHECK (same);
                CHECK (solver.step() == steps);
            }
        }
}

TEST_CASE ("FDTD parallel solver: setState gives the reference solver's steps to the bit", "[fdtd]")
{
    const auto grid = gridCases().front().grid;
    const auto walls = wallCases()[3].walls; // 6 materials
    std::mt19937_64 random (7);
    std::uniform_real_distribution<double> value (-1.0, 1.0);
    std::vector<double> current (grid.cellCount());
    std::vector<double> previous (grid.cellCount());

    spatial::FdtdSolver reference (grid, walls);
    spatial::FdtdParallelSolver one (grid, walls, 1);
    spatial::FdtdParallelSolver four (grid, walls, 4);
    // Some steps first, so that the walls hold a state, then a new field.
    for (int n = 0; n < 30; ++n)
    {
        reference.advance();
        one.advance();
        four.advance();
    }
    for (std::size_t c = 0; c < grid.cellCount(); ++c)
    {
        current[c] = value (random);
        previous[c] = value (random);
    }
    REQUIRE (reference.setState (current, previous));
    REQUIRE (one.setState (current, previous));
    REQUIRE (four.setState (current, previous));
    for (int n = 0; n < 40; ++n)
    {
        reference.advance();
        one.advance();
        four.advance();
    }
    CHECK (sameBits (one.current(), reference.current()));
    CHECK (sameBits (one.previous(), reference.previous()));
    CHECK (sameBits (four.current(), reference.current()));
    CHECK (sameBits (four.previous(), reference.previous()));

    // A field of the wrong size changes nothing.
    const std::vector<double> wrong (grid.cellCount() + 1, 1.0);
    const std::vector<double> before (four.current().begin(), four.current().end());
    CHECK_FALSE (four.setState (wrong, previous));
    CHECK_FALSE (four.setState (current, wrong));
    CHECK (sameBits (four.current(), before));
}

TEST_CASE ("FDTD parallel solver: the thread count is clamped and the workers run only while the solver exists", "[fdtd]")
{
    const auto grid = gridCases().front().grid;
    REQUIRE (spatial::FdtdParallelSolver::runningWorkers() == 0);
    {
        spatial::FdtdParallelSolver none (grid, {}, 0);
        CHECK (none.threadCount() == 1);
        none.advance();
        CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
    }
    {
        spatial::FdtdParallelSolver many (grid, {}, spatial::FdtdParallelSolver::maxThreadCount + 5);
        CHECK (many.threadCount() == spatial::FdtdParallelSolver::maxThreadCount);
    }
    CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
    {
        spatial::FdtdParallelSolver five (grid, {}, 5);
        five.advance(); // every worker has passed the first barrier
        CHECK (spatial::FdtdParallelSolver::runningWorkers() == 4);
    }
    CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
    {
        // Made and destroyed without a step.
        spatial::FdtdParallelSolver idle (grid, wallCases()[2].walls, 3);
    }
    CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
}

TEST_CASE ("FDTD parallel run: the signals, the progress and the stops are those of runFdtd", "[fdtd]")
{
    const auto grid = gridCases().front().grid;
    const auto walls = wallCases()[3].walls; // 6 materials
    const auto source = nearWallSource (grid);
    const auto& room = grid.dimensions();
    // One receiver in the room, one within half a cell of two absorbing walls.
    const std::vector<spatial::AcousticReceiver> receivers { spatial::AcousticReceiver (grid, { 0.7 * room.widthM, 0.6 * room.depthM, 0.5 * room.heightM }),
                                                             spatial::AcousticReceiver (grid, { room.widthM - 0.3 * grid.spacingM (0), 0.5 * room.depthM,
                                                                                                room.heightM - 0.2 * grid.spacingM (2) }) };
    constexpr std::size_t samples = 300;
    std::vector<double> referenceFractions;
    const auto reference = spatial::runFdtd (grid, walls, source, receivers, samples, {}, [&] (double f) { referenceFractions.push_back (f); });
    REQUIRE (reference.completed);

    for (const std::size_t threads : { std::size_t { 1 }, std::size_t { 3 }, std::size_t { 8 } })
    {
        CAPTURE (threads);
        std::vector<double> fractions;
        std::size_t workersDuringRun = 0;
        const auto run = spatial::runFdtdParallel (grid, walls, source, receivers, samples, threads, {}, [&] (double f) {
            fractions.push_back (f);
            if (fractions.size() == 10)
                workersDuringRun = spatial::FdtdParallelSolver::runningWorkers();
        });
        CHECK (run.completed);
        CHECK (run.samples == samples);
        CHECK (workersDuringRun == threads - 1);
        CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
        CHECK (sameBits (fractions, referenceFractions));
        REQUIRE (run.receiverSignals.size() == receivers.size());
        for (std::size_t r = 0; r < receivers.size(); ++r)
            CHECK (sameBits (run.receiverSignals[r], reference.receiverSignals[r]));

        // Stopped: no step after the refusal, not asked again, and no worker
        // left running.
        for (const std::size_t stopAfter : { std::size_t { 0 }, std::size_t { 1 }, std::size_t { 137 } })
        {
            CAPTURE (stopAfter);
            std::size_t asked = 0;
            std::size_t referenceAsked = 0;
            std::vector<double> stoppedFractions;
            std::vector<double> referenceStoppedFractions;
            const auto stopped = spatial::runFdtdParallel (
                grid, walls, source, receivers, samples, threads, [&] { return asked++ < stopAfter; },
                [&] (double f) { stoppedFractions.push_back (f); });
            const auto referenceStopped = spatial::runFdtd (
                grid, walls, source, receivers, samples, [&] { return referenceAsked++ < stopAfter; },
                [&] (double f) { referenceStoppedFractions.push_back (f); });
            CHECK_FALSE (stopped.completed);
            CHECK (stopped.samples == stopAfter);
            CHECK (stopped.samples == referenceStopped.samples);
            CHECK (asked == stopAfter + 1);
            CHECK (asked == referenceAsked);
            CHECK (sameBits (stoppedFractions, referenceStoppedFractions));
            CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
            for (std::size_t r = 0; r < receivers.size(); ++r)
                CHECK (sameBits (stopped.receiverSignals[r], referenceStopped.receiverSignals[r]));
        }
    }
}

TEST_CASE ("Wave field entry: the result does not depend on the thread count, to the bit", "[fdtd]")
{
    spatial::WaveFieldRequest request;
    request.room = { 3.0, 2.5, 2.2 };
    request.speedOfSoundMetresPerSecond = soundSpeed;
    request.materials = { preset ("plasterboard"), preset ("carpet"), preset ("concrete"), preset ("wood"), preset ("plasterboard"), preset ("curtain") };
    request.sourcePositionM = { 0.9, 0.8, 1.1 };
    request.receiverPositionsM = { { 2.1, 1.7, 1.2 }, { 2.9, 0.05, 2.15 } };
    request.maximumFrequencyHz = 200.0;
    request.durationSeconds = 0.3;
    request.freeFieldReference = true;

    const auto one = spatial::simulateWaveField (request);
    REQUIRE (one.has_value());
    REQUIRE (one->completed);
    for (const std::size_t threads : { std::size_t { 2 }, std::size_t { 4 }, std::size_t { 9 } })
    {
        CAPTURE (threads);
        request.threadCount = threads;
        const auto many = spatial::simulateWaveField (request);
        REQUIRE (many.has_value());
        CHECK (many->completed);
        REQUIRE (many->receiverSignals.size() == one->receiverSignals.size());
        REQUIRE (many->freeFieldSignals.size() == one->freeFieldSignals.size());
        for (std::size_t r = 0; r < one->receiverSignals.size(); ++r)
        {
            CHECK (sameBits (many->receiverSignals[r], one->receiverSignals[r]));
            CHECK (sameBits (many->freeFieldSignals[r], one->freeFieldSignals[r]));
        }
        CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
    }

    // Stopped in the reference's run on several threads: no worker left.
    request.threadCount = 4;
    std::size_t asked = 0;
    const auto roomSamples = one->receiverSignals[0].size();
    const auto stopped = spatial::simulateWaveField (request, [&] { return ++asked <= roomSamples + 5; });
    REQUIRE (stopped.has_value());
    CHECK_FALSE (stopped->completed);
    for (const auto& signal : stopped->freeFieldSignals)
        CHECK (signal.size() == 5);
    CHECK (spatial::FdtdParallelSolver::runningWorkers() == 0);
}

TEST_CASE ("Wave field entry: a thread count of 0 or above the limit gives no result", "[fdtd]")
{
    spatial::WaveFieldRequest request;
    request.room = { 3.0, 2.5, 2.2 };
    request.speedOfSoundMetresPerSecond = soundSpeed;
    request.sourcePositionM = { 0.9, 0.8, 1.1 };
    request.receiverPositionsM = { { 2.1, 1.7, 1.2 } };
    request.maximumFrequencyHz = 150.0;
    request.durationSeconds = 0.05;
    CHECK (request.threadCount == 1);
    CHECK (spatial::simulateWaveField (request).has_value());
    request.threadCount = 16;
    CHECK (spatial::simulateWaveField (request).has_value());
    request.threadCount = 0;
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());
    request.threadCount = spatial::FdtdParallelSolver::maxThreadCount + 1;
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());
}

TEST_CASE ("Wave IR settings: the thread count goes to the wave simulation's request", "[fdtd]")
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (preset ("plasterboard"));
    spatial::SimulationScene scene { spatial::RoomModel ({ 5.0, 4.0, 3.0 }, materials), {}, {}, spatial::Medium (20.0, 50.0) };
    scene.source.positionM = { 1.5, 1.4, 1.5 };
    scene.listener.positionM = { 3.25, 2.4, 1.5 };
    spatial::WaveImpulseResponseSettings settings;
    CHECK (settings.threadCount == 1);
    const auto defaultRequest = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (defaultRequest.has_value());
    CHECK (defaultRequest->threadCount == 1);
    settings.threadCount = 6;
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    CHECK (request->threadCount == 6);
}
