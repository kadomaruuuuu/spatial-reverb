// The time of one step of the wave simulation's solver per thread count, and
// of the barrier alone (docs/wave-acoustics-benchmark.md 12). Written for the
// macOS runners, where the tests that run the solver on several threads were
// very slow (docs/known-limitations.md 2.15): the owner decided on
// 2026-12-07 to measure this before choosing between a longer ctest limit and
// another way for the threads to wait (docs/development-plan.md 6.7). Not run
// by ctest. Run by hand in the release or core-only preset, with no other
// heavy work on the machine:
//   build/release/tests/spatial_core_bench "[report][wave-threads]"
// The macOS runner runs it through .github/workflows/macos-measure.yml.
//
// The two other barriers below exist only here, to compare with std::barrier;
// the solver keeps std::barrier.

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdParallelSolver.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

constexpr double soundSpeed = 343.21;
// The thread counts of the test that timed out on macOS (1, 2, 3, 4, 7, 8)
// and 16.
constexpr std::array<std::size_t, 7> threadCounts { 1, 2, 3, 4, 7, 8, 16 };

double secondsBetween (Clock::time_point from, Clock::time_point to)
{
    return std::chrono::duration<double> (to - from).count();
}

std::string microseconds (double seconds)
{
    std::ostringstream text;
    text << std::fixed << std::setprecision (seconds < 1e-3 ? 2 : 0) << seconds * 1e6 << " us";
    return text.str();
}

// The value below which a fraction of the sorted values lie.
double quantile (std::vector<double> values, double fraction)
{
    std::sort (values.begin(), values.end());
    const auto index = static_cast<std::size_t> (fraction * static_cast<double> (values.size() - 1) + 0.5);
    return values[index];
}

spatial::BoundaryAdmittance fittedWall (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    const auto fit = spatial::fitBoundaryAdmittance (material->absorption);
    REQUIRE (fit.has_value());
    return fit->admittance;
}

// A grid with the given cell counts and the stable time step of create()
// (as in the solver's tests).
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
    const auto timeStep = sum > 0.0 ? 0.95 / (soundSpeed * std::sqrt (sum)) : 1e-4;
    const auto grid = spatial::FdtdGrid::withTimeStep (room, counts, soundSpeed, timeStep);
    REQUIRE (grid.has_value());
    return *grid;
}

// A barrier of a mutex and a condition variable: the waiting threads sleep.
class SleepingBarrier
{
public:
    explicit SleepingBarrier (std::size_t threadCount) : total (threadCount) {}

    void arriveAndWait()
    {
        std::unique_lock lock (mutex);
        const auto generation = currentGeneration;
        if (++arrived == total)
        {
            arrived = 0;
            ++currentGeneration;
            lock.unlock();
            released.notify_all();
            return;
        }
        released.wait (lock, [this, generation] { return currentGeneration != generation; });
    }

private:
    std::mutex mutex;
    std::condition_variable released;
    std::size_t total;
    std::size_t arrived = 0;
    std::size_t currentGeneration = 0;
};

// A barrier that spins on an atomic, then yields the processor between
// tries: the waiting threads stay runnable.
class SpinYieldBarrier
{
public:
    static constexpr int spinsBeforeYield = 1000;

    explicit SpinYieldBarrier (std::size_t threadCount) : total (threadCount) {}

    void arriveAndWait()
    {
        const auto generation = currentGeneration.load (std::memory_order_acquire);
        if (arrived.fetch_add (1, std::memory_order_acq_rel) + 1 == total)
        {
            arrived.store (0, std::memory_order_relaxed);
            currentGeneration.fetch_add (1, std::memory_order_release);
            return;
        }
        int spins = 0;
        while (currentGeneration.load (std::memory_order_acquire) == generation)
        {
            if (spins < spinsBeforeYield)
                ++spins;
            else
                std::this_thread::yield();
        }
    }

private:
    std::size_t total;
    std::atomic<std::size_t> arrived { 0 };
    std::atomic<std::size_t> currentGeneration { 0 };
};

class StdBarrier
{
public:
    explicit StdBarrier (std::size_t threadCount) : barrier (static_cast<std::ptrdiff_t> (threadCount)) {}
    void arriveAndWait() { barrier.arrive_and_wait(); }

private:
    std::barrier<> barrier;
};

struct BarrierTime
{
    std::size_t rounds = 0;
    double secondsPerRound = 0.0;
};

// threadCount threads (the calling one and threadCount - 1 started here) pass
// the barrier together with no work between, for limitSeconds or
// maxRounds, whichever comes first. The calling thread decides which round
// is the last and publishes its number before it arrives at that round; the
// others read it after each round. A thread may read the number one round
// early (it is published after the round before), so each one leaves after
// the round with that number, not on seeing a flag: all leave after the same
// round.
template <typename Barrier>
BarrierTime timeBarrier (std::size_t threadCount, double limitSeconds, std::size_t maxRounds)
{
    Barrier barrier (threadCount);
    std::atomic<std::size_t> lastRound { std::numeric_limits<std::size_t>::max() };
    std::vector<std::thread> others;
    for (std::size_t t = 1; t < threadCount; ++t)
        others.emplace_back ([&barrier, &lastRound] {
            for (std::size_t round = 0;; ++round)
            {
                barrier.arriveAndWait();
                if (round >= lastRound.load (std::memory_order_acquire))
                    break;
            }
        });

    BarrierTime time;
    const auto start = Clock::now();
    for (std::size_t round = 0;; ++round)
    {
        const auto last = round + 1 >= maxRounds || secondsBetween (start, Clock::now()) >= limitSeconds;
        if (last)
            lastRound.store (round, std::memory_order_release);
        barrier.arriveAndWait();
        if (last)
        {
            time.rounds = round + 1;
            break;
        }
    }
    time.secondsPerRound = secondsBetween (start, Clock::now()) / static_cast<double> (time.rounds);
    for (auto& thread : others)
        thread.join();
    return time;
}
} // namespace

// The steps of FdtdParallelSolver (three barriers each, LF-Step 5) per thread
// count: two grids of the test that timed out on macOS (the room of
// 2.1 x 1.7 x 1.3 m at 400 Hz and a single cell, where the work is a few
// microseconds and the barriers are most of the time) and a room of about
// 150,000 cells, plasterboard on the six faces. Up to 200 steps per thread
// count, stopped after 5 s; the first 20 are left out of the times. The time
// to make the solver (start its threads) and to destroy it (stop them) is
// given too.
TEST_CASE ("FDTD thread step time report", "[report][wave-threads]")
{
    std::cout << std::fixed << "Hardware threads (std::thread::hardware_concurrency): " << std::thread::hardware_concurrency() << "\n";
    const auto smallRoom = spatial::FdtdGrid::create ({ 2.1, 1.7, 1.3 }, soundSpeed, { 400.0, 8.0 });
    const auto largerRoom = spatial::FdtdGrid::create ({ 3.0, 3.0, 2.5 }, soundSpeed, { 800.0, 8.0 });
    REQUIRE (smallRoom.has_value());
    REQUIRE (largerRoom.has_value());
    struct GridCase
    {
        std::string name;
        spatial::FdtdGrid grid;
    };
    const std::array<GridCase, 3> grids { { { "2.1 x 1.7 x 1.3 m at 400 Hz", *smallRoom },
                                            { "a single cell", gridWithCounts ({ 0.1, 0.1, 0.1 }, { 1, 1, 1 }) },
                                            { "3 x 3 x 2.5 m at 800 Hz", *largerRoom } } };
    spatial::FdtdWalls walls {};
    walls.fill (fittedWall ("plasterboard"));

    constexpr std::size_t maxSteps = 200;
    constexpr std::size_t skippedSteps = 20;
    constexpr double limitSeconds = 5.0;
    std::cout << "FDTD step time per thread count, plasterboard on 6 faces, up to " << maxSteps << " steps or " << std::setprecision (0)
              << limitSeconds << " s, the first " << skippedSteps << " left out\n";
    for (const auto& gridCase : grids)
    {
        const auto& grid = gridCase.grid;
        const auto counts = grid.cellCounts();
        const auto& room = grid.dimensions();
        const spatial::AcousticExcitation source (grid, { 0.31 * room.widthM, 0.37 * room.depthM, 0.41 * room.heightM },
                                                  spatial::differencedLowPassPulse (grid.sampleRateHz(), 0.2 * grid.sampleRateHz()));
        std::cout << "  " << gridCase.name << ": " << counts[0] << " x " << counts[1] << " x " << counts[2] << " = " << grid.cellCount()
                  << " cells\n";
        for (const auto threads : threadCounts)
        {
            std::vector<double> stepSeconds;
            std::optional<spatial::FdtdParallelSolver> solver;
            const auto makeStart = Clock::now();
            solver.emplace (grid, walls, threads);
            const auto makeSeconds = secondsBetween (makeStart, Clock::now());
            const auto runStart = Clock::now();
            for (std::size_t n = 0; n < maxSteps && secondsBetween (runStart, Clock::now()) < limitSeconds; ++n)
            {
                const auto stepStart = Clock::now();
                solver->advance (source.weights(), source.gain() * source.value (n));
                stepSeconds.push_back (secondsBetween (stepStart, Clock::now()));
            }
            REQUIRE (std::isfinite (solver->current()[0]));
            REQUIRE (solver->threadCount() == threads);
            const auto destroyStart = Clock::now();
            solver.reset();
            const auto destroySeconds = secondsBetween (destroyStart, Clock::now());
            const auto steps = stepSeconds.size();
            std::cout << "    " << std::setw (2) << threads << " threads: " << steps << " steps";
            if (steps > skippedSteps)
            {
                const std::vector<double> kept (stepSeconds.begin() + static_cast<std::ptrdiff_t> (skippedSteps), stepSeconds.end());
                std::cout << ", step median " << microseconds (quantile (kept, 0.5)) << ", 90 % " << microseconds (quantile (kept, 0.9))
                          << ", max " << microseconds (*std::max_element (kept.begin(), kept.end()));
            }
            else
            {
                std::cout << " (stopped by the time limit before step " << skippedSteps << "), step median "
                          << microseconds (quantile (stepSeconds, 0.5));
            }
            std::cout << "; make " << microseconds (makeSeconds) << ", destroy " << microseconds (destroySeconds) << "\n";
        }
    }
}

// The barrier alone: threadCount threads passing it together with no work
// between, for std::barrier (the solver's), a mutex and a condition variable
// (the threads sleep), and spinning then yielding (the threads stay
// runnable). Up to 200,000 rounds or 2 s per case; the time per round is
// the mean. A step of the solver waits three times.
TEST_CASE ("Barrier wait time report", "[report][wave-threads]")
{
    std::cout << std::fixed << "Hardware threads (std::thread::hardware_concurrency): " << std::thread::hardware_concurrency() << "\n";
    constexpr double limitSeconds = 2.0;
    constexpr std::size_t maxRounds = 200000;
    std::cout << "Barrier time per round, no work between, up to " << maxRounds << " rounds or " << std::setprecision (0) << limitSeconds
              << " s\n";
    for (const auto threads : threadCounts)
    {
        const auto standard = timeBarrier<StdBarrier> (threads, limitSeconds, maxRounds);
        const auto sleeping = timeBarrier<SleepingBarrier> (threads, limitSeconds, maxRounds);
        const auto spinning = timeBarrier<SpinYieldBarrier> (threads, limitSeconds, maxRounds);
        std::cout << "  " << std::setw (2) << threads << " threads: std::barrier " << microseconds (standard.secondsPerRound) << " ("
                  << standard.rounds << " rounds), mutex and condition variable " << microseconds (sleeping.secondsPerRound) << " ("
                  << sleeping.rounds << "), spin then yield " << microseconds (spinning.secondsPerRound) << " (" << spinning.rounds << ")\n";
        CHECK (standard.rounds > 0);
    }
}
