#pragma once

#include <atomic>
#include <cstddef>

namespace spatial
{

// The barrier of the threads of one computation (FdtdParallelSolver). A
// phase completes when every participating thread has arrived, and what a
// thread wrote before it arrived is visible to every thread once the phase
// has completed. A waiting thread checks the phase spinsBeforeYield times,
// then yields the processor between checks: it stays runnable and uses a
// processor while it waits, but a thread that has not arrived yet gets the
// processor when there are more threads than processors.
//
// It replaces std::barrier (owner's decision, 2026-12-07): on the macOS
// runners (3 processors) a wait of std::barrier took 17 to 43 us with 4 to 8
// threads and 42.6 ms with 16, while this way of waiting took at most 37 us
// (docs/wave-acoustics-benchmark.md 12.2). Not for the audio thread.
class SpinYieldBarrier
{
public:
    // The checks before the first yield (the number measured in
    // docs/wave-acoustics-benchmark.md 12).
    static constexpr int spinsBeforeYield = 1000;

    // participantCount must be at least 1.
    explicit SpinYieldBarrier (std::size_t participantCount) noexcept;
    SpinYieldBarrier (const SpinYieldBarrier&) = delete;
    SpinYieldBarrier& operator= (const SpinYieldBarrier&) = delete;

    // Arrives at the current phase and returns when it has completed.
    void arriveAndWait() noexcept;

    // Arrives at the current phase without waiting and leaves: the later
    // phases complete without one participant. A thread may call it on
    // behalf of threads that never started (FdtdParallelSolver's
    // constructor), as long as one participant that has not arrived yet
    // remains in the phase.
    void arriveAndDrop() noexcept;

private:
    // True when this arrival completed the phase.
    bool arrive() noexcept;

    std::atomic<std::size_t> participants;
    // Arrivals still missing in the current phase.
    std::atomic<std::size_t> pending;
    std::atomic<std::size_t> phase { 0 };
};

} // namespace spatial
