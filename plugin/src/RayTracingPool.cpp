#include "RayTracingPool.h"

#include <algorithm>

namespace spatial::plugin
{

namespace
{
std::int64_t nowNanoseconds() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

std::shared_ptr<RayTracingPool> RayTracingPool::shared()
{
    static std::mutex mutex;
    static std::weak_ptr<RayTracingPool> instance;

    const std::scoped_lock lock (mutex);
    auto pool = instance.lock();
    if (pool == nullptr)
    {
        pool = std::make_shared<RayTracingPool> (defaultThreadCount());
        instance = pool;
    }
    return pool;
}

unsigned RayTracingPool::defaultThreadCount() noexcept
{
    const auto cores = std::thread::hardware_concurrency();
    return std::clamp (cores > 2 ? cores - 2 : 1u, 1u, 16u);
}

RayTracingPool::RayTracingPool (unsigned threadCount)
{
    lastBeatNanoseconds.store (nowNanoseconds());
    threads.reserve (std::max (1u, threadCount));
    for (unsigned i = 0; i < std::max (1u, threadCount); ++i)
        threads.emplace_back ([this] { run(); });
}

RayTracingPool::~RayTracingPool()
{
    {
        const std::scoped_lock lock (mutex);
        stopping = true;
    }
    wake.notify_all();
    for (auto& thread : threads)
        thread.join();
}

void RayTracingPool::post (std::function<void()> task)
{
    {
        const std::scoped_lock lock (mutex);
        tasks.push_back (std::move (task));
    }
    wake.notify_one();
}

void RayTracingPool::beat() noexcept
{
    lastBeatNanoseconds.store (nowNanoseconds(), std::memory_order_relaxed);
}

std::chrono::steady_clock::time_point RayTracingPool::lastBeat() const noexcept
{
    return std::chrono::steady_clock::time_point (std::chrono::nanoseconds (lastBeatNanoseconds.load (std::memory_order_relaxed)));
}

std::size_t RayTracingPool::pendingTasks() const
{
    const std::scoped_lock lock (mutex);
    return tasks.size() + running;
}

void RayTracingPool::run()
{
    for (;;)
    {
        std::function<void()> task;
        {
            std::unique_lock lock (mutex);
            wake.wait (lock, [this] { return stopping || ! tasks.empty(); });
            if (tasks.empty())
                return;
            task = std::move (tasks.front());
            tasks.pop_front();
            ++running;
        }

        task();

        const std::scoped_lock lock (mutex);
        --running;
    }
}

} // namespace spatial::plugin
