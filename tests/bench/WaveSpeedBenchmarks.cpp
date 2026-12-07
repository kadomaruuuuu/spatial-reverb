// The speed of the low-frequency wave simulation, LF-Step 5
// (docs/wave-acoustics-benchmark.md 10). Not run by ctest. Run by hand in the
// release preset, with no other heavy work on the machine:
//   build/release/tests/spatial_core_bench "[report][wave-speed]"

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

#include "CliOptions.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__GLIBC__)
    #include <malloc.h>
#endif

namespace
{
using Clock = std::chrono::steady_clock;

double secondsBetween (Clock::time_point from, Clock::time_point to)
{
    return std::chrono::duration<double> (to - from).count();
}

// The heap in use (glibc's mallinfo2: small blocks and mmap'd ones); 0
// where it cannot be read.
double heapInUseBytes()
{
#if defined(__GLIBC__)
    const auto info = mallinfo2();
    return static_cast<double> (info.uordblks + info.hblkhd);
#else
    return 0.0;
#endif
}

double mebibytes (double bytes)
{
    return bytes / 1048576.0;
}

// The thread counts to measure: SPATIAL_BENCH_THREADS (comma separated),
// or 1, 2, 4, 8 and 16.
std::vector<std::size_t> benchThreadCounts()
{
    std::vector<std::size_t> counts;
#if defined(_MSC_VER)
    // C4996 suggests _dupenv_s; the value is only read here, once.
    #pragma warning(push)
    #pragma warning(disable : 4996)
#endif
    const auto* text = std::getenv ("SPATIAL_BENCH_THREADS");
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif
    if (text != nullptr)
    {
        std::stringstream stream (text);
        std::string item;
        while (std::getline (stream, item, ','))
            if (! item.empty())
                counts.push_back (static_cast<std::size_t> (std::stoul (item)));
    }
    if (counts.empty())
        counts = { 1, 2, 4, 8, 16 };
    return counts;
}

struct SpeedRoom
{
    const char* name;
    spatial::RoomDimensions size;
};

// The four rooms of wave-acoustics-benchmark.md 3.
const std::array<SpeedRoom, 4> speedRooms { { { "Small Room 3 x 3 x 2.5 m", { 3.0, 3.0, 2.5 } },
                                              { "Living Room 5 x 4 x 3 m", { 5.0, 4.0, 3.0 } },
                                              { "Studio 8 x 6 x 3.5 m", { 8.0, 6.0, 3.5 } },
                                              { "Large Hall 20 x 15 x 8 m", { 20.0, 15.0, 8.0 } } } };

// The scene of the CLI with its default positions (relative to the room) and
// six faces of plasterboard.
spatial::SimulationScene plasterboardScene (const spatial::RoomDimensions& size)
{
    spatial::cli::Options options;
    options.room = size;
    options.materials.fill ("plasterboard");
    const auto built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    return *built.scene;
}

// One run of the low-frequency IR, timed by stage: the set-up (the request
// checked, the walls fitted, the arrays allocated, up to the first progress
// report), the room's run, the free-field reference's run, and the rest
// (buildWaveImpulseResponse: the subtraction, the removal of the
// excitation, the interpolation, the fade). The heap is sampled every 64
// progress reports.
struct StageTimes
{
    double setupSeconds = 0.0;
    double roomSeconds = 0.0;
    double referenceSeconds = 0.0;
    double restSeconds = 0.0;
    double heapPeakBytes = 0.0; // above the heap in use before the run
    std::size_t roomCells = 0;
    std::size_t roomSamples = 0;
    std::size_t referenceCells = 0;
    std::size_t referenceSamples = 0;
    std::array<std::size_t, 3> roomCounts {};
    std::array<std::size_t, 3> referenceCounts {};
    double sampleRateHz = 0.0;
    std::size_t receivers = 0;
};

StageTimes timeStages (const spatial::SimulationScene& scene, double maximumFrequencyHz, std::size_t threadCount)
{
    spatial::WaveImpulseResponseSettings settings;
    // Measurements run without the budget (LF-Step 5b).
    settings.budget = spatial::WaveFieldBudget::unlimited();
    settings.maximumFrequencyHz = maximumFrequencyHz;
    settings.lengthSeconds = 2.0;
    settings.threadCount = threadCount;
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());

    std::vector<Clock::time_point> reports;
    reports.reserve (1u << 20);
    const auto heapBefore = heapInUseBytes();
    double heapPeak = heapBefore;
    const auto start = Clock::now();
    const auto result = spatial::simulateWaveField (*request, {}, [&] (double) {
        reports.push_back (Clock::now());
        if (reports.size() % 64 == 1)
            heapPeak = std::max (heapPeak, heapInUseBytes());
    });
    const auto end = Clock::now();
    REQUIRE (result.has_value());
    REQUIRE (result->completed);

    const auto buildStart = Clock::now();
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
    const auto buildEnd = Clock::now();
    REQUIRE (response.accepted);

    StageTimes times;
    times.roomSamples = result->receiverSignals[0].size();
    times.referenceSamples = result->freeFieldSamples;
    REQUIRE (reports.size() == times.roomSamples + times.referenceSamples);
    const auto roomEnd = reports[times.roomSamples - 1];
    times.setupSeconds = secondsBetween (start, reports.front());
    times.roomSeconds = secondsBetween (reports.front(), roomEnd);
    times.referenceSeconds = secondsBetween (roomEnd, end);
    times.restSeconds = secondsBetween (buildStart, buildEnd);
    times.heapPeakBytes = heapPeak - heapBefore;
    times.roomCells = result->grid.cellCount;
    times.referenceCells = result->freeFieldGrid.cellCount;
    times.roomCounts = result->grid.cellCounts;
    times.referenceCounts = result->freeFieldGrid.cellCounts;
    times.sampleRateHz = result->sampleRateHz;
    times.receivers = result->receiverSignals.size();
    return times;
}

std::string countsText (const std::array<std::size_t, 3>& counts)
{
    return std::to_string (counts[0]) + " x " + std::to_string (counts[1]) + " x " + std::to_string (counts[2]);
}
} // namespace

// Time and memory of one low-frequency IR by stage (wave-acoustics-
// benchmark.md 10): the four rooms of section 3 at 200 and 400 Hz, the three
// smaller ones also at 800 Hz and the Large Hall at 800 Hz with 8 and 16
// threads only, a 2 s IR, plasterboard on the six faces, the CLI's default
// positions, 8 points per wavelength, for each thread count of
// benchThreadCounts. One run per condition. The memory formula is that of
// wave-acoustics-design.md 6.1: two pressure arrays of doubles per grid. The
// room's solver is gone before the reference's is made; the receiver
// signals of both are kept.
TEST_CASE ("Wave IR stage time report", "[report][wave-speed]")
{
    std::cout << std::fixed << "Wave IR time by stage, double, 8 points per wavelength, 2 s IR, plasterboard, CLI default positions\n";
    for (const auto& room : speedRooms)
    {
        const auto scene = plasterboardScene (room.size);
        for (const auto maximumFrequency : { 200.0, 400.0, 800.0 })
        {
            const auto largeHall = room.size.widthM > 10.0;
            for (const auto threads : benchThreadCounts())
            {
                if (maximumFrequency == 800.0 && largeHall && threads != 8 && threads != 16)
                    continue;
                const auto times = timeStages (scene, maximumFrequency, threads);
                const auto roomUpdates = static_cast<double> (times.roomCells) * static_cast<double> (times.roomSamples);
                const auto referenceUpdates = static_cast<double> (times.referenceCells) * static_cast<double> (times.referenceSamples);
                const auto roomPressure = 2.0 * static_cast<double> (times.roomCells) * sizeof (double);
                const auto referencePressure = 2.0 * static_cast<double> (times.referenceCells) * sizeof (double);
                const auto signals = static_cast<double> (times.receivers) * static_cast<double> (times.roomSamples + times.referenceSamples) * sizeof (double);
                std::cout << "  " << room.name << ", " << std::setprecision (0) << maximumFrequency << " Hz, " << threads << " threads: room "
                          << countsText (times.roomCounts) << " = " << times.roomCells << " cells, " << times.roomSamples << " steps, fs "
                          << times.sampleRateHz << " Hz; reference " << countsText (times.referenceCounts) << " = " << times.referenceCells << " cells, "
                          << times.referenceSamples << " steps\n"
                          << "    set-up " << std::setprecision (3) << times.setupSeconds << " s, room " << times.roomSeconds << " s ("
                          << std::setprecision (2) << roomUpdates / times.roomSeconds / 1e9 << " x 1e9 updates/s), reference " << std::setprecision (3)
                          << times.referenceSeconds << " s (" << std::setprecision (2) << referenceUpdates / times.referenceSeconds / 1e9
                          << " x 1e9 updates/s), rest " << std::setprecision (3) << times.restSeconds << " s, total "
                          << times.setupSeconds + times.roomSeconds + times.referenceSeconds + times.restSeconds << " s\n"
                          << "    heap peak during the run " << std::setprecision (1) << mebibytes (times.heapPeakBytes) << " MiB; formula: room pressure "
                          << mebibytes (roomPressure) << " MiB, reference pressure " << mebibytes (referencePressure) << " MiB, receiver signals "
                          << mebibytes (signals) << " MiB\n";
            }
        }
    }
}

// Independent runs at once (wave-acoustics-benchmark.md 10): the time of
// one low-frequency IR's wave simulation alone, and of four identical ones
// started together, each on 1 thread and each on 4 threads, in the Living
// Room and the CLI's default room (10 x 8 x 4 m) at 400 Hz.
TEST_CASE ("Wave IR independent runs report", "[report][wave-speed]")
{
    std::cout << std::fixed << "Independent wave simulations at once, double, 8 points per wavelength, 2 s IR, plasterboard\n";
    for (const auto& size : { spatial::RoomDimensions { 5.0, 4.0, 3.0 }, spatial::RoomDimensions { 10.0, 8.0, 4.0 } })
        for (const std::size_t threads : { std::size_t { 1 }, std::size_t { 4 } })
        {
            const auto scene = plasterboardScene (size);
            spatial::WaveImpulseResponseSettings settings;
            // Measurements run without the budget (LF-Step 5b).
            settings.budget = spatial::WaveFieldBudget::unlimited();
            settings.maximumFrequencyHz = 400.0;
            settings.lengthSeconds = 2.0;
            settings.threadCount = threads;
            const auto request = spatial::makeWaveFieldRequest (scene, settings);
            REQUIRE (request.has_value());

            auto start = Clock::now();
            const auto alone = spatial::simulateWaveField (*request);
            const auto aloneSeconds = secondsBetween (start, Clock::now());
            REQUIRE (alone.has_value());
            REQUIRE (alone->completed);

            constexpr std::size_t together = 4;
            std::array<double, together> each {};
            std::array<bool, together> completed {};
            std::vector<std::thread> runners;
            start = Clock::now();
            for (std::size_t t = 0; t < together; ++t)
                runners.emplace_back ([&, t] {
                    const auto result = spatial::simulateWaveField (*request);
                    completed[t] = result.has_value() && result->completed;
                    each[t] = secondsBetween (start, Clock::now());
                });
            for (auto& runner : runners)
                runner.join();
            const auto allSeconds = secondsBetween (start, Clock::now());
            for (const auto done : completed)
                REQUIRE (done);
            std::cout << "  " << std::setprecision (0) << size.widthM << " x " << size.depthM << " x " << size.heightM << " m, 400 Hz, " << threads
                      << " threads per run: alone " << std::setprecision (2) << aloneSeconds << " s; 4 at once: all done after " << allSeconds << " s (each "
                      << *std::min_element (each.begin(), each.end()) << " .. " << *std::max_element (each.begin(), each.end()) << " s, "
                      << allSeconds / aloneSeconds << " times one alone)\n";
        }
}

// The response to a stop (wave-acoustics-benchmark.md 10): the time from
// the moment keepGoing is made to return false (from another thread) to the
// return of simulateWaveField, in the Large Hall at 400 Hz, 10 stops at
// 0.3 s into the room's run, with 1, 8 and 16 threads. The stop is set by an
// atomic flag that keepGoing reads. The workers are stopped (joined) before
// simulateWaveField returns.
TEST_CASE ("Wave IR stop response report", "[report][wave-speed]")
{
    const auto scene = plasterboardScene ({ 20.0, 15.0, 8.0 });
    std::cout << std::fixed << "Stop response, Large Hall 20 x 15 x 8 m, 400 Hz, plasterboard\n";
    for (const std::size_t threads : { std::size_t { 1 }, std::size_t { 8 }, std::size_t { 16 } })
    {
        spatial::WaveImpulseResponseSettings settings;
        // Measurements run without the budget (LF-Step 5b).
        settings.budget = spatial::WaveFieldBudget::unlimited();
        settings.maximumFrequencyHz = 400.0;
        settings.lengthSeconds = 2.0;
        settings.threadCount = threads;
        const auto request = spatial::makeWaveFieldRequest (scene, settings);
        REQUIRE (request.has_value());

        std::vector<double> responses;
        for (int attempt = 0; attempt < 10; ++attempt)
        {
            std::atomic<bool> stop { false };
            std::atomic<bool> started { false };
            Clock::time_point returned;
            bool stopped = false; // Catch2's assertions are not used on the other thread
            std::thread runner ([&] {
                const auto result = spatial::simulateWaveField (*request, [&] {
                    started.store (true);
                    return ! stop.load();
                });
                returned = Clock::now();
                stopped = result.has_value() && ! result->completed;
            });
            while (! started.load())
                std::this_thread::yield();
            std::this_thread::sleep_for (std::chrono::milliseconds (300));
            const auto asked = Clock::now();
            stop.store (true);
            runner.join();
            REQUIRE (stopped);
            REQUIRE (spatial::FdtdParallelSolver::runningWorkers() == 0);
            responses.push_back (1e3 * secondsBetween (asked, returned));
        }
        std::sort (responses.begin(), responses.end());
        std::cout << "  " << threads << " threads: from the stop to the return: median " << std::setprecision (2) << responses[responses.size() / 2]
                  << " ms, range " << responses.front() << " .. " << responses.back() << " ms (10 stops)\n";
    }
}

namespace
{
spatial::BoundaryAdmittance resistiveWall (double alpha)
{
    // The flat wall of the LF-Step 2 reports: g0 = (1 - sqrt(1 - alpha)) / (1 + sqrt(1 - alpha)) at normal incidence.
    const auto r = std::sqrt (1.0 - alpha);
    spatial::BoundaryAdmittance wall;
    wall.conductance = (1.0 - r) / (1.0 + r);
    return wall;
}

spatial::BoundaryAdmittance fittedWall (const char* id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    const auto fit = spatial::fitBoundaryAdmittance (material->absorption);
    REQUIRE (fit.has_value());
    return fit->admittance;
}

double medianOf (std::array<double, 5> values)
{
    std::sort (values.begin(), values.end());
    return values[2];
}
} // namespace

// The speed of one step (wave-acoustics-benchmark.md 10): the grids and the
// four walls of section 7.1 (10 points per wavelength, c = 343.21 m/s),
// FdtdSolver::advance (the reference) against FdtdParallelSolver::advance on
// each thread count of benchThreadCounts, with the source. About 2e8 cell
// updates per run, median of 5 runs. The rate is over all cells.
TEST_CASE ("FDTD solver step speed report", "[report][wave-speed]")
{
    constexpr double c = 343.21;
    struct Grid
    {
        const char* name;
        spatial::RoomDimensions room;
        double maximumFrequencyHz;
    };
    const std::array<Grid, 3> grids { { { "Living Room 5 x 4 x 3 m, 200 Hz", { 5.0, 4.0, 3.0 }, 200.0 },
                                        { "Living Room 5 x 4 x 3 m, 800 Hz", { 5.0, 4.0, 3.0 }, 800.0 },
                                        { "Large Hall 20 x 15 x 8 m, 400 Hz", { 20.0, 15.0, 8.0 }, 400.0 } } };
    spatial::FdtdWalls resistive {};
    resistive.fill (resistiveWall (0.29));
    spatial::FdtdWalls plasterboard {};
    plasterboard.fill (fittedWall ("plasterboard"));
    const spatial::FdtdWalls materials { fittedWall ("concrete"), fittedWall ("wood"), fittedWall ("plasterboard"),
                                         fittedWall ("carpet"), fittedWall ("curtain"), fittedWall ("absorber_panel") };
    const std::array<std::pair<const char*, spatial::FdtdWalls>, 4> wallSets { { { "rigid", {} },
                                                                                  { "resistive (alpha 0.29)", resistive },
                                                                                  { "plasterboard", plasterboard },
                                                                                  { "6 materials", materials } } };
    std::cout << std::fixed << "FDTD step speed, double, 10 points per wavelength, c = " << c << " m/s, with the source\n";
    for (const auto& entry : grids)
    {
        const auto grid = spatial::FdtdGrid::create (entry.room, c, { entry.maximumFrequencyHz, 10.0 });
        REQUIRE (grid.has_value());
        const auto steps = std::max<std::size_t> (20, static_cast<std::size_t> (2e8 / static_cast<double> (grid->cellCount())));
        const auto updates = static_cast<double> (steps) * static_cast<double> (grid->cellCount());
        const spatial::AcousticExcitation source (*grid, { 0.31 * entry.room.widthM, 0.37 * entry.room.depthM, 0.41 * entry.room.heightM },
                                                  spatial::differencedLowPassPulse (grid->sampleRateHz(), 1.2 * entry.maximumFrequencyHz));
        std::cout << "  " << entry.name << ": " << countsText (grid->cellCounts()) << " = " << grid->cellCount() << " cells, " << steps << " steps\n";
        for (const auto& [wallName, walls] : wallSets)
        {
            std::array<double, 5> referenceRates {};
            for (auto& runRate : referenceRates)
            {
                spatial::FdtdSolver solver (*grid, walls);
                const auto start = Clock::now();
                for (std::size_t n = 0; n < steps; ++n)
                    solver.advance (source.weights(), source.gain() * source.value (n));
                runRate = updates / secondsBetween (start, Clock::now());
                REQUIRE (std::isfinite (solver.current()[0]));
            }
            const auto referenceRate = medianOf (referenceRates);
            std::cout << "    " << wallName << ": reference " << std::setprecision (2) << referenceRate / 1e9 << " x 1e9 updates/s ("
                      << std::setprecision (3) << 1e9 / referenceRate << " ns)";
            for (const auto threads : benchThreadCounts())
            {
                std::array<double, 5> rates {};
                for (auto& runRate : rates)
                {
                    spatial::FdtdParallelSolver solver (*grid, walls, threads);
                    const auto start = Clock::now();
                    for (std::size_t n = 0; n < steps; ++n)
                        solver.advance (source.weights(), source.gain() * source.value (n));
                    runRate = updates / secondsBetween (start, Clock::now());
                    REQUIRE (std::isfinite (solver.current()[0]));
                }
                const auto rate = medianOf (rates);
                std::cout << "; " << threads << " t " << std::setprecision (2) << rate / 1e9 << " (" << rate / referenceRate << " x)";
            }
            std::cout << "\n";
        }
    }
}

// Whether the room's run and the reference's should run at once
// (wave-acoustics-benchmark.md 10): for the conditions of the stage report
// at 400 Hz, the two runs one after the other on T threads each (as
// simulateWaveField), against the two at once on T_room + T_ref = T threads
// (T_ref = max(1, round(T x share of the reference's updates))). The
// reference here has the source and the receivers at the centre of its box
// (its run time does not depend on where they are). One run per condition.
TEST_CASE ("Wave IR room and reference at once report", "[report][wave-speed]")
{
    std::cout << std::fixed << "Room and reference one after the other or at once, 400 Hz, 2 s IR, plasterboard\n";
    for (const auto& room : speedRooms)
    {
        const auto scene = plasterboardScene (room.size);
        spatial::WaveImpulseResponseSettings settings;
        // Measurements run without the budget (LF-Step 5b).
        settings.budget = spatial::WaveFieldBudget::unlimited();
        settings.maximumFrequencyHz = 400.0;
        settings.lengthSeconds = 2.0;
        const auto request = spatial::makeWaveFieldRequest (scene, settings);
        REQUIRE (request.has_value());
        auto roomOnly = *request;
        roomOnly.freeFieldReference = false;
        const auto sizes = spatial::simulateWaveField (*request, [] { return true; });
        REQUIRE (sizes.has_value());

        const auto grid = spatial::FdtdGrid::create (request->room, request->speedOfSoundMetresPerSecond, { request->maximumFrequencyHz, request->pointsPerWavelength });
        REQUIRE (grid.has_value());
        const auto referenceGrid = grid->withCellCounts (sizes->freeFieldGrid.cellCounts);
        REQUIRE (referenceGrid.has_value());
        spatial::FdtdWalls walls;
        for (std::size_t face = 0; face < spatial::faceCount; ++face)
            walls[face] = sizes->walls[face].fit.admittance;
        const spatial::AcousticExcitation source (*grid, request->sourcePositionM, sizes->excitation);
        std::vector<spatial::AcousticReceiver> receivers;
        for (const auto& position : request->receiverPositionsM)
            receivers.emplace_back (*grid, position);
        const auto& box = referenceGrid->dimensions();
        const spatial::Vec3 centre { 0.5 * box.widthM, 0.5 * box.depthM, 0.5 * box.heightM };
        const spatial::AcousticExcitation referenceSource (*referenceGrid, centre, sizes->excitation);
        const std::vector<spatial::AcousticReceiver> referenceReceivers (receivers.size(), spatial::AcousticReceiver (*referenceGrid, centre));
        const auto roomSamples = sizes->receiverSignals[0].size();
        const auto referenceSamples = sizes->freeFieldSamples;
        const auto roomUpdates = static_cast<double> (grid->cellCount()) * static_cast<double> (roomSamples);
        const auto referenceUpdates = static_cast<double> (referenceGrid->cellCount()) * static_cast<double> (referenceSamples);

        for (const auto threads : benchThreadCounts())
        {
            auto start = Clock::now();
            const auto roomRun = spatial::runFdtdParallel (*grid, walls, source, receivers, roomSamples, threads);
            const auto roomSeconds = secondsBetween (start, Clock::now());
            start = Clock::now();
            const auto referenceRun = spatial::runFdtdParallel (*referenceGrid, {}, referenceSource, referenceReceivers, referenceSamples, threads);
            const auto referenceSeconds = secondsBetween (start, Clock::now());
            REQUIRE (roomRun.completed);
            REQUIRE (referenceRun.completed);

            const auto referenceThreads = threads == 1 ? std::size_t { 1 }
                                                       : std::max<std::size_t> (1, static_cast<std::size_t> (std::round (static_cast<double> (threads) * referenceUpdates
                                                                                                                         / (roomUpdates + referenceUpdates))));
            const auto roomThreads = threads == 1 ? std::size_t { 1 } : std::max<std::size_t> (1, threads - referenceThreads);
            bool bothCompleted = false;
            start = Clock::now();
            std::thread referenceRunner ([&] {
                bothCompleted = spatial::runFdtdParallel (*referenceGrid, {}, referenceSource, referenceReceivers, referenceSamples, referenceThreads).completed;
            });
            const auto roomAtOnce = spatial::runFdtdParallel (*grid, walls, source, receivers, roomSamples, roomThreads);
            referenceRunner.join();
            const auto atOnceSeconds = secondsBetween (start, Clock::now());
            REQUIRE (roomAtOnce.completed);
            REQUIRE (bothCompleted);
            std::cout << "  " << room.name << ", " << threads << " threads: one after the other " << std::setprecision (3) << roomSeconds + referenceSeconds
                      << " s (room " << roomSeconds << " s, reference " << referenceSeconds << " s); at once (" << roomThreads << " + " << referenceThreads
                      << " threads) " << atOnceSeconds << " s\n";
        }
    }
}
