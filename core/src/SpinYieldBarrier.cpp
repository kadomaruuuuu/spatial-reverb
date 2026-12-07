#include "spatial/SpinYieldBarrier.h"

#include <thread>

namespace spatial
{

SpinYieldBarrier::SpinYieldBarrier (std::size_t participantCount) noexcept
    : participants (participantCount), pending (participantCount)
{
}

bool SpinYieldBarrier::arrive() noexcept
{
    // The arrivals of a phase are one chain of read-modify-writes (acquire
    // and release): the thread whose arrival completes the phase has seen
    // what every other thread wrote before it arrived, and the participants
    // a drop removed.
    if (pending.fetch_sub (1, std::memory_order_acq_rel) != 1)
        return false;
    // The next phase's count, before the phase is published: a thread that
    // sees the new phase sees this count.
    pending.store (participants.load (std::memory_order_relaxed), std::memory_order_relaxed);
    phase.fetch_add (1, std::memory_order_release);
    return true;
}

void SpinYieldBarrier::arriveAndWait() noexcept
{
    // Read before arriving: the phase cannot complete before this arrival.
    const auto current = phase.load (std::memory_order_acquire);
    if (arrive())
        return;
    // The checks read the phase relaxed and one acquiring read follows the
    // change: the same order, and under ThreadSanitizer a relaxed read takes
    // no lock, where acquiring reads in the loop made a wait of 16 to 26
    // threads take 1 to 6 ms (docs/wave-acoustics-benchmark.md 12.3).
    int spins = 0;
    while (phase.load (std::memory_order_relaxed) == current)
    {
        if (spins < spinsBeforeYield)
            ++spins;
        else
            std::this_thread::yield();
    }
    // Reads the completion (or a later one) and synchronizes with it.
    static_cast<void> (phase.load (std::memory_order_acquire));
}

void SpinYieldBarrier::arriveAndDrop() noexcept
{
    // Seen by the thread that completes this phase (through the chain of
    // arrivals), which sets the next phase's count from it.
    participants.fetch_sub (1, std::memory_order_relaxed);
    arrive();
}

} // namespace spatial
