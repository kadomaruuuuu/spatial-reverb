#pragma once

// Small real-time safe helpers of the plug-in's audio code. No JUCE types, no
// allocation after construction.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace spatial::plugin
{

// A fixed-capacity queue of pointers for exactly one producer thread and one
// consumer thread, without locks (docs/threading-model.md 4: the return queue
// from the audio thread to the management thread). push and pop never block
// and never allocate.
template <typename T, std::size_t capacity>
class SpscPointerQueue
{
    static_assert (capacity >= 1);

public:
    // Producer: false when the queue is full (nothing is stored).
    bool push (T* item) noexcept
    {
        const auto tail = tailIndex.load (std::memory_order_relaxed);
        const auto head = headIndex.load (std::memory_order_acquire);
        if (tail - head == capacity)
            return false;
        items[tail % capacity] = item;
        tailIndex.store (tail + 1, std::memory_order_release);
        return true;
    }

    // Consumer: the oldest item, or nullptr when the queue is empty.
    T* pop() noexcept
    {
        const auto head = headIndex.load (std::memory_order_relaxed);
        const auto tail = tailIndex.load (std::memory_order_acquire);
        if (head == tail)
            return nullptr;
        auto* item = items[head % capacity];
        headIndex.store (head + 1, std::memory_order_release);
        return item;
    }

    [[nodiscard]] std::size_t size() const noexcept
    {
        return tailIndex.load (std::memory_order_acquire) - headIndex.load (std::memory_order_acquire);
    }

private:
    std::array<T*, capacity> items {};
    std::atomic<std::size_t> headIndex { 0 };
    std::atomic<std::size_t> tailIndex { 0 };
};

// A value that moves in a straight line to its target over a fixed number of
// samples, then stays there (the 20 ms smoothing of docs/dsp-design.md 5).
class LinearRamp
{
public:
    // Sets the ramp length and jumps to the value.
    void reset (int lengthSamples, float value) noexcept
    {
        length = std::max (1, lengthSamples);
        current = target = value;
        step = 0.0f;
        remaining = 0;
    }

    void setTarget (float value) noexcept
    {
        if (! (std::abs (value - target) > 0.0f))
            return;
        target = value;
        remaining = length;
        step = (target - current) / static_cast<float> (length);
    }

    float next() noexcept
    {
        if (remaining > 0)
        {
            --remaining;
            current = remaining == 0 ? target : current + step;
        }
        return current;
    }

    [[nodiscard]] bool isRamping() const noexcept { return remaining > 0; }
    [[nodiscard]] int rampLength() const noexcept { return length; }
    [[nodiscard]] float value() const noexcept { return current; }
    [[nodiscard]] float targetValue() const noexcept { return target; }

private:
    int length = 1;
    int remaining = 0;
    float current = 0.0f;
    float target = 0.0f;
    float step = 0.0f;
};

} // namespace spatial::plugin
