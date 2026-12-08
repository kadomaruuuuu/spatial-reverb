#include "WaveSimulationGate.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spatial::plugin
{

namespace
{
std::int64_t nowNanoseconds() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

WaveSimulationGate::Turn::Turn (WaveSimulationGate& gate, std::uint64_t ticketIn) noexcept
    : owner (&gate),
      ticket (ticketIn)
{
}

WaveSimulationGate::Turn::Turn (Turn&& other) noexcept
    : owner (std::exchange (other.owner, nullptr)),
      ticket (other.ticket)
{
}

WaveSimulationGate::Turn& WaveSimulationGate::Turn::operator= (Turn&& other) noexcept
{
    if (this != &other)
    {
        release();
        owner = std::exchange (other.owner, nullptr);
        ticket = other.ticket;
    }
    return *this;
}

WaveSimulationGate::Turn::~Turn()
{
    release();
}

void WaveSimulationGate::Turn::release() noexcept
{
    if (owner == nullptr)
        return;
    owner->holders.fetch_sub (1);
    owner->leave (ticket);
    owner = nullptr;
}

std::shared_ptr<WaveSimulationGate> WaveSimulationGate::shared()
{
    static std::mutex mutex;
    static std::weak_ptr<WaveSimulationGate> instance;

    const std::scoped_lock lock (mutex);
    auto gate = instance.lock();
    if (gate == nullptr)
    {
        gate = std::make_shared<WaveSimulationGate>();
        instance = gate;
    }
    return gate;
}

WaveSimulationGate::WaveSimulationGate()
{
    lastBeatNanoseconds.store (nowNanoseconds());
}

std::optional<WaveSimulationGate::Turn> WaveSimulationGate::acquire (const std::function<bool()>& shouldStop, const std::function<void()>& whileWaiting)
{
    std::unique_lock lock (mutex);
    const auto ticket = nextTicket++;
    queue.push_back (ticket);
    for (;;)
    {
        if (! held && queue.front() == ticket)
        {
            held = true;
            const auto now = holders.fetch_add (1) + 1;
            auto most = mostHeld.load();
            while (now > most && ! mostHeld.compare_exchange_weak (most, now))
            {
            }
            return Turn (*this, ticket);
        }

        // Asked without the lock: they may take other locks or be slow.
        lock.unlock();
        const auto stop = shouldStop && shouldStop();
        if (! stop && whileWaiting)
            whileWaiting();
        lock.lock();
        if (stop)
        {
            queue.erase (std::find (queue.begin(), queue.end(), ticket));
            lock.unlock();
            // The next one may be at the front now.
            changed.notify_all();
            return std::nullopt;
        }
        changed.wait_for (lock, std::chrono::milliseconds (5));
    }
}

void WaveSimulationGate::leave (std::uint64_t ticket) noexcept
{
    {
        const std::scoped_lock lock (mutex);
        held = false;
        queue.erase (std::find (queue.begin(), queue.end(), ticket));
    }
    changed.notify_all();
}

void WaveSimulationGate::beat() noexcept
{
    lastBeatNanoseconds.store (nowNanoseconds(), std::memory_order_relaxed);
}

std::chrono::steady_clock::time_point WaveSimulationGate::lastBeat() const noexcept
{
    return std::chrono::steady_clock::time_point (std::chrono::nanoseconds (lastBeatNanoseconds.load (std::memory_order_relaxed)));
}

void WaveSimulationGate::recordSpeed (double cellUpdatesPerSecond) noexcept
{
    if (std::isfinite (cellUpdatesPerSecond) && cellUpdatesPerSecond > 0.0)
        speed.store (cellUpdatesPerSecond);
}

std::optional<double> WaveSimulationGate::lastSpeed() const noexcept
{
    const auto value = speed.load();
    if (! (value > 0.0))
        return std::nullopt;
    return value;
}

std::size_t WaveSimulationGate::queued() const
{
    const std::scoped_lock lock (mutex);
    return queue.size();
}

} // namespace spatial::plugin
