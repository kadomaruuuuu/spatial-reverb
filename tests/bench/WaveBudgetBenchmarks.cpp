// The budget of the low-frequency wave simulation, LF-Step 5b
// (docs/wave-acoustics-benchmark.md 11). Not run by ctest. Run by hand in the
// release preset, with no other heavy work on the machine:
//   build/release/tests/spatial_core_bench "[report][wave-budget]"

#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/SimulationCache.h>
#include <spatial/SimulationScene.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include "CliOptions.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#if defined(__GLIBC__)
    #include <malloc.h>
#endif

namespace
{
using Clock = std::chrono::steady_clock;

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

// A count such as 2.95e+10.
std::string scientific (double value)
{
    std::ostringstream text;
    text << std::scientific << std::setprecision (2) << value;
    return text.str();
}

struct BudgetRoom
{
    const char* name;
    spatial::RoomDimensions size;
};

// The four rooms of wave-acoustics-benchmark.md 3 and the CLI's default room.
const std::array<BudgetRoom, 5> budgetRooms { { { "Small Room 3 x 3 x 2.5 m", { 3.0, 3.0, 2.5 } },
                                                { "Living Room 5 x 4 x 3 m", { 5.0, 4.0, 3.0 } },
                                                { "Studio 8 x 6 x 3.5 m", { 8.0, 6.0, 3.5 } },
                                                { "CLI room 10 x 8 x 4 m", { 10.0, 8.0, 4.0 } },
                                                { "Large Hall 20 x 15 x 8 m", { 20.0, 15.0, 8.0 } } } };

// The scene of the CLI with its default positions and six faces of one
// material.
spatial::SimulationScene cliScene (const spatial::RoomDimensions& size, const char* material)
{
    spatial::cli::Options options;
    options.room = size;
    options.materials.fill (material);
    const auto built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    return *built.scene;
}

const char* checkText (spatial::WaveFieldBudgetCheck check)
{
    switch (check)
    {
        case spatial::WaveFieldBudgetCheck::withinBudget: return "within";
        case spatial::WaveFieldBudgetCheck::overMemory: return "over memory";
        case spatial::WaveFieldBudgetCheck::overCellUpdates: return "over updates";
    }
    return "?";
}
} // namespace

// The memory estimate against the heap (wave-acoustics-validation.md 7,
// item 4; tolerance 10 %, owner's decision 2026-12-07). The conditions of
// wave-acoustics-benchmark.md 10.2: the four rooms at 200, 400 and 800 Hz,
// a 2 s IR, plasterboard, the CLI's default positions, 8 points per
// wavelength, the free-field reference; 8 threads (the heap did not depend
// on the thread count, 10.2). The heap is read at every progress report
// (each time step) and once after the run; the peak is counted from the
// heap in use before the run. Without the budget, so that the Large Hall at
// 800 Hz runs (about 3 minutes).
TEST_CASE ("Wave field memory estimate report", "[report][wave-budget]")
{
    std::cout << std::fixed << "Memory estimate and the heap, 8 points per wavelength, 2 s IR, plasterboard, CLI default positions, 8 threads\n";
    for (const auto& room : budgetRooms)
    {
        if (room.size.widthM == 10.0)
            continue;
        const auto scene = cliScene (room.size, "plasterboard");
        for (const auto maximumFrequency : { 200.0, 400.0, 800.0 })
        {
            spatial::WaveImpulseResponseSettings settings;
            settings.budget = spatial::WaveFieldBudget::unlimited();
            settings.maximumFrequencyHz = maximumFrequency;
            settings.lengthSeconds = 2.0;
            settings.threadCount = 8;
            const auto request = spatial::makeWaveFieldRequest (scene, settings);
            REQUIRE (request.has_value());
            const auto estimate = spatial::estimateWaveField (*request);
            REQUIRE (estimate.has_value());

            const auto heapBefore = heapInUseBytes();
            double heapPeak = heapBefore;
            std::size_t reports = 0;
            const auto start = Clock::now();
            const auto result = spatial::simulateWaveField (*request, {}, [&] (double) {
                ++reports;
                heapPeak = std::max (heapPeak, heapInUseBytes());
            });
            const auto seconds = std::chrono::duration<double> (Clock::now() - start).count();
            heapPeak = std::max (heapPeak, heapInUseBytes());
            REQUIRE (result.has_value());
            REQUIRE (result->completed);

            const auto measured = heapPeak - heapBefore;
            const auto estimated = static_cast<double> (estimate->memoryBytes);
            const auto roomPressure = static_cast<double> (estimate->grid.memoryBytes);
            const auto referencePressure = static_cast<double> (estimate->referenceGrid.memoryBytes);
            std::cout << "  " << room.name << ", " << std::setprecision (0) << maximumFrequency << " Hz: room " << estimate->grid.cellCount
                      << " cells x " << estimate->steps << " steps (wall cells " << estimate->wallCellCount << ", wall faces " << estimate->wallFaceCount
                      << "), reference " << estimate->referenceGrid.cellCount << " cells x " << estimate->referenceSteps << " steps, "
                      << scientific (static_cast<double> (estimate->cellUpdates)) << " updates\n"
                      << "    estimate " << std::setprecision (2) << mebibytes (estimated) << " MiB (pressure: room " << mebibytes (roomPressure)
                      << ", reference " << mebibytes (referencePressure) << "), heap peak " << mebibytes (measured) << " MiB, difference "
                      << std::setprecision (1) << 100.0 * (estimated - measured) / measured << " %; run " << std::setprecision (1) << seconds
                      << " s, " << reports << " reports\n";
        }
    }
}

// What Auto chooses within the default budget (wave-acoustics-design.md
// 6.2): the five rooms with plasterboard and with marble (the most
// reflective preset), a 2 s IR, the CLI's default positions. The time is
// that of fitCrossoverToBudget (the estimates only; the median of 5 runs).
TEST_CASE ("Crossover budget choice report", "[report][wave-budget]")
{
    std::cout << std::fixed << "Auto within the default budget (3e10 updates, 512 MiB), 2 s IR, CLI default positions\n";
    for (const auto* material : { "plasterboard", "marble" })
    {
        for (const auto& room : budgetRooms)
        {
            const auto scene = cliScene (room.size, material);
            const auto estimate = spatial::estimateCrossoverFrequency (scene.room, scene.medium);
            spatial::WaveImpulseResponseSettings settings;
            settings.lengthSeconds = 2.0;

            std::vector<double> times;
            spatial::CrossoverBudgetChoice choice;
            for (int run = 0; run < 5; ++run)
            {
                const auto start = Clock::now();
                choice = spatial::fitCrossoverToBudget (scene, settings, estimate.crossoverHz);
                times.push_back (std::chrono::duration<double> (Clock::now() - start).count());
            }
            std::sort (times.begin(), times.end());

            settings.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (estimate.crossoverHz);
            const auto request = spatial::makeWaveFieldRequest (scene, settings);
            const auto requested = request ? spatial::estimateWaveField (*request) : std::nullopt;

            std::cout << "  " << material << ", " << room.name << ": T60 " << std::setprecision (2) << estimate.reverberationTimeSeconds
                      << " s, estimate " << std::setprecision (1) << estimate.crossoverHz << " Hz";
            if (requested)
                std::cout << " (" << scientific (static_cast<double> (requested->cellUpdates)) << " updates, " << std::setprecision (1)
                          << mebibytes (static_cast<double> (requested->memoryBytes)) << " MiB, " << checkText (requested->budgetCheck) << ")";
            std::cout << " -> " << (choice.fits ? "" : "geometric only, last ") << std::setprecision (1) << choice.crossoverHz << " Hz after "
                      << choice.loweredSteps << " steps";
            if (choice.estimate)
                std::cout << " (" << scientific (static_cast<double> (choice.estimate->cellUpdates)) << " updates, " << std::setprecision (1)
                          << mebibytes (static_cast<double> (choice.estimate->memoryBytes)) << " MiB)";
            std::cout << "; choice " << std::setprecision (1) << 1e3 * times[2] << " ms\n";
        }
    }
}

// The cost of the candidates near the bottom (wave-acoustics-design.md 6.2,
// known-limitations.md 2.16): the cell updates and the memory of each
// candidate f_c = 80 2^(k/24), k = 0..8, with f_max = 2 f_c, plasterboard,
// the CLI's default positions; in the Living Room with a 0.5 s IR and in the
// CLI's room with a 1 s IR. The estimates only.
TEST_CASE ("Crossover candidate cost report", "[report][wave-budget]")
{
    struct Case
    {
        const char* name;
        spatial::RoomDimensions size;
        double lengthSeconds;
    };
    const std::array<Case, 2> cases { { { "Living Room 5 x 4 x 3 m, 0.5 s", { 5.0, 4.0, 3.0 }, 0.5 }, { "CLI room 10 x 8 x 4 m, 1 s", { 10.0, 8.0, 4.0 }, 1.0 } } };
    std::cout << std::fixed << "Cost of the candidates from 80 Hz up (f_max = 2 f_c), plasterboard, CLI default positions\n";
    for (const auto& entry : cases)
    {
        const auto scene = cliScene (entry.size, "plasterboard");
        std::cout << "  " << entry.name << "\n";
        for (int k = 0; k <= 8; ++k)
        {
            const auto crossoverHz = 80.0 * std::exp2 (static_cast<double> (k) / 24.0);
            spatial::WaveImpulseResponseSettings settings;
            settings.lengthSeconds = entry.lengthSeconds;
            settings.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (crossoverHz);
            const auto request = spatial::makeWaveFieldRequest (scene, settings);
            REQUIRE (request.has_value());
            const auto estimate = spatial::estimateWaveField (*request);
            REQUIRE (estimate.has_value());
            std::cout << "    " << std::setprecision (2) << crossoverHz << " Hz: room " << estimate->grid.cellCount << " cells x " << estimate->steps
                      << " steps, reference " << estimate->referenceGrid.cellCount << " cells x " << estimate->referenceSteps << " steps, "
                      << scientific (static_cast<double> (estimate->cellUpdates)) << " updates, " << std::setprecision (1)
                      << mebibytes (static_cast<double> (estimate->memoryBytes)) << " MiB\n";
        }
    }
}

// A low-frequency IR from the cache (wave-acoustics-design.md 7): the time
// of generateCachedWaveImpulseResponse when the cache holds the simulation
// (the host rate changed from 48 to 44.1 kHz: buildWaveImpulseResponse
// only), against the first call, which simulates. The four rooms of
// wave-acoustics-benchmark.md 3 at 400 Hz, a 2 s IR, plasterboard, the CLI's
// default positions, 8 threads. The cached time is the median of 5 calls.
TEST_CASE ("Wave IR from the cache time report", "[report][wave-budget]")
{
    std::cout << std::fixed << "Low-frequency IR from the cache, 400 Hz, 2 s IR, plasterboard, CLI default positions, 8 threads\n";
    for (const auto& room : budgetRooms)
    {
        if (room.size.widthM == 10.0)
            continue;
        const auto scene = cliScene (room.size, "plasterboard");
        spatial::SimulationCache cache;
        spatial::WaveImpulseResponseSettings settings;
        settings.maximumFrequencyHz = 400.0;
        settings.lengthSeconds = 2.0;
        settings.threadCount = 8;
        const auto nan = std::numeric_limits<double>::quiet_NaN();

        const auto start = Clock::now();
        const auto first = spatial::generateCachedWaveImpulseResponse (scene, settings, cache, nan);
        const auto firstSeconds = std::chrono::duration<double> (Clock::now() - start).count();
        REQUIRE (first.response.accepted);
        REQUIRE_FALSE (first.fromCache);

        settings.sampleRateHz = 44100.0;
        std::vector<double> times;
        for (int run = 0; run < 5; ++run)
        {
            const auto again = Clock::now();
            const auto cached = spatial::generateCachedWaveImpulseResponse (scene, settings, cache, nan);
            times.push_back (std::chrono::duration<double> (Clock::now() - again).count());
            REQUIRE (cached.fromCache);
            REQUIRE (cached.response.accepted);
        }
        std::sort (times.begin(), times.end());
        std::cout << "  " << room.name << ": first (simulated) " << std::setprecision (3) << firstSeconds << " s, from the cache " << times[2]
                  << " s (range " << times.front() << " .. " << times.back() << " s), kept " << std::setprecision (2)
                  << mebibytes (static_cast<double> (cache.bytes())) << " MiB\n";
    }
}
