// Tests of the barrier of the wave simulation's solver (SpinYieldBarrier;
// owner's decision, 2026-12-07, docs/wave-acoustics-benchmark.md 12). The
// values are plain (not atomic): only the barrier orders the threads, so the
// ThreadSanitizer preset reports a missing order as a data race.

#include <spatial/SpinYieldBarrier.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <thread>
#include <vector>

namespace
{
// threadCount threads, the calling one included, run body (thread index).
template <typename Body>
void runThreads (std::size_t threadCount, Body body)
{
    std::vector<std::thread> others;
    for (std::size_t t = 1; t < threadCount; ++t)
        others.emplace_back ([&body, t] { body (t); });
    body (std::size_t { 0 });
    for (auto& thread : others)
        thread.join();
}
} // namespace

TEST_CASE ("Spin-yield barrier: what each thread writes before a phase every thread reads after it", "[fdtd][barrier]")
{
    constexpr std::size_t rounds = 10000;
    constexpr std::array<std::size_t, 6> threadCounts { 1, 2, 3, 4, 8, 16 };
    for (const auto threads : threadCounts)
    {
        CAPTURE (threads);
        spatial::SpinYieldBarrier barrier (threads);
        std::vector<std::size_t> written (threads, 0);
        std::vector<std::size_t> wrong (threads, 0);
        runThreads (threads, [&] (std::size_t thread) {
            for (std::size_t round = 1; round <= rounds; ++round)
            {
                written[thread] = round;
                barrier.arriveAndWait();
                for (const auto value : written)
                    if (value != round)
                        ++wrong[thread];
                // Nobody writes the next round before everybody has read.
                barrier.arriveAndWait();
            }
        });
        for (const auto count : wrong)
            CHECK (count == 0);
    }
}

TEST_CASE ("Spin-yield barrier: the phases after a drop complete without the thread that dropped", "[fdtd][barrier]")
{
    constexpr std::size_t threads = 4;
    constexpr std::size_t dropRound = 100;
    constexpr std::size_t rounds = 1000;
    spatial::SpinYieldBarrier barrier (threads);
    std::vector<std::size_t> written (threads, 0);
    std::vector<std::size_t> wrong (threads, 0);
    runThreads (threads, [&] (std::size_t thread) {
        const auto dropping = thread == threads - 1;
        for (std::size_t round = 1; round <= rounds; ++round)
        {
            written[thread] = round;
            if (dropping && round == dropRound)
            {
                barrier.arriveAndDrop();
                return;
            }
            barrier.arriveAndWait();
            for (std::size_t other = 0; other < threads; ++other)
            {
                const auto expected = other == threads - 1 ? std::min (round, dropRound) : round;
                if (written[other] != expected)
                    ++wrong[thread];
            }
            barrier.arriveAndWait();
        }
    });
    for (const auto count : wrong)
        CHECK (count == 0);
}

// FdtdParallelSolver's constructor when a worker cannot be started: the
// calling thread drops for the workers that did not start, then arrives;
// the workers that started are released, and later phases need only them
// and the calling thread.
TEST_CASE ("Spin-yield barrier: one thread drops for threads that never started", "[fdtd][barrier]")
{
    constexpr std::size_t planned = 6;
    constexpr std::size_t started = 2;
    constexpr std::size_t rounds = 1000;
    spatial::SpinYieldBarrier barrier (planned);
    std::vector<std::size_t> passed (started + 1, 0);
    std::vector<std::thread> workers;
    for (std::size_t w = 0; w < started; ++w)
        workers.emplace_back ([&barrier, &passed, w] {
            for (std::size_t round = 0; round < rounds; ++round)
            {
                barrier.arriveAndWait();
                ++passed[w + 1];
            }
        });
    for (std::size_t missing = started + 1; missing < planned; ++missing)
        barrier.arriveAndDrop();
    for (std::size_t round = 0; round < rounds; ++round)
    {
        barrier.arriveAndWait();
        ++passed[0];
    }
    for (auto& worker : workers)
        worker.join();
    for (const auto count : passed)
        CHECK (count == rounds);
}
