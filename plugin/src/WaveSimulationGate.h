#pragma once

// The turn of the low-frequency wave simulation, shared by every instance of
// the plug-in in the process (docs/threading-model.md 1; LF-Step 6, owner's
// decision 2026-12-07): one simulation runs at a time, the others wait in
// the order they asked. One run may use up to the budget's memory (512 MiB)
// and runs on several threads; runs side by side slow each other down
// (docs/wave-acoustics-benchmark.md 10.3). No JUCE types.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace spatial::plugin
{

class WaveSimulationGate
{
public:
    // Held while a simulation runs; gives the turn to the next waiter when
    // destroyed.
    class Turn
    {
    public:
        Turn (Turn&& other) noexcept;
        Turn& operator= (Turn&& other) noexcept;
        Turn (const Turn&) = delete;
        Turn& operator= (const Turn&) = delete;
        ~Turn();

    private:
        friend class WaveSimulationGate;
        Turn (WaveSimulationGate& gate, std::uint64_t ticket) noexcept;
        void release() noexcept;

        WaveSimulationGate* owner = nullptr;
        std::uint64_t ticket = 0;
    };

    // The gate every instance uses: made when the first instance asks for it
    // and destroyed with the last one that holds it (like RayTracingPool).
    [[nodiscard]] static std::shared_ptr<WaveSimulationGate> shared();

    WaveSimulationGate();
    WaveSimulationGate (const WaveSimulationGate&) = delete;
    WaveSimulationGate& operator= (const WaveSimulationGate&) = delete;

    // Waits for the turn, first come first served. shouldStop is asked and
    // whileWaiting called at least every 5 ms while it waits; when shouldStop
    // returns true the caller leaves the queue and nothing is returned.
    [[nodiscard]] std::optional<Turn> acquire (const std::function<bool()>& shouldStop, const std::function<void()>& whileWaiting = {});

    // Called by the running simulation while it makes progress. The time of
    // the last call is the gate's heartbeat (docs/threading-model.md 5): an
    // instance waiting for its turn is alive while the running one works.
    void beat() noexcept;
    [[nodiscard]] std::chrono::steady_clock::time_point lastBeat() const noexcept;

    // The speed of the last simulation that ran to the end in the process,
    // in cell updates per second (its estimate's updates over the time from
    // its turn to its IR; LF-Step 7: the screen estimates the time of a
    // request over the budget from it, and says so). Empty before the
    // first.
    void recordSpeed (double cellUpdatesPerSecond) noexcept;
    [[nodiscard]] std::optional<double> lastSpeed() const noexcept;

    // The callers holding or waiting for a turn (tests).
    [[nodiscard]] std::size_t queued() const;
    // The most callers that held a turn at once (tests: never above 1).
    [[nodiscard]] int largestHeld() const noexcept { return mostHeld.load(); }

private:
    void leave (std::uint64_t ticket) noexcept;

    mutable std::mutex mutex;
    std::condition_variable changed;
    // The tickets in the order they asked; the front one holds the turn once
    // it has been given (held).
    std::deque<std::uint64_t> queue;
    std::uint64_t nextTicket = 1;
    bool held = false;
    std::atomic<int> holders { 0 };
    std::atomic<int> mostHeld { 0 };
    std::atomic<std::int64_t> lastBeatNanoseconds { 0 };
    // 0: none yet.
    std::atomic<double> speed { 0.0 };
};

} // namespace spatial::plugin
