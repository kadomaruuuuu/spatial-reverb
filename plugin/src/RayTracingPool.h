#pragma once

// The ray tracing thread pool, shared by every instance of the plug-in in the
// process (docs/threading-model.md 1). Tasks run in the order they were
// posted. No JUCE types.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace spatial::plugin
{

class RayTracingPool
{
public:
    // The pool every instance uses: made when the first instance asks for it
    // and destroyed with the last one that holds it.
    [[nodiscard]] static std::shared_ptr<RayTracingPool> shared();

    // (logical cores - 2), at least 1 and at most 16
    // (docs/threading-model.md 1).
    [[nodiscard]] static unsigned defaultThreadCount() noexcept;

    explicit RayTracingPool (unsigned threadCount);
    // Runs the tasks already posted, then joins the threads.
    ~RayTracingPool();

    RayTracingPool (const RayTracingPool&) = delete;
    RayTracingPool& operator= (const RayTracingPool&) = delete;

    [[nodiscard]] unsigned threadCount() const noexcept { return static_cast<unsigned> (threads.size()); }

    void post (std::function<void()> task);

    // Called by the tasks while they make progress. The time of the last
    // call is the pool's heartbeat (docs/threading-model.md 5): an instance
    // whose job waits behind others' jobs is still alive while the pool
    // works.
    void beat() noexcept;
    [[nodiscard]] std::chrono::steady_clock::time_point lastBeat() const noexcept;

    // The number of tasks waiting or running.
    [[nodiscard]] std::size_t pendingTasks() const;

private:
    void run();

    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::function<void()>> tasks;
    std::size_t running = 0;
    bool stopping = false;
    std::atomic<std::int64_t> lastBeatNanoseconds { 0 };
    std::vector<std::thread> threads;
};

} // namespace spatial::plugin
