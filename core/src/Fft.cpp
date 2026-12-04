#include "spatial/Fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace spatial
{

namespace
{
// Points in a block that the first stages finish before moving on (256 KiB
// of data, which stays in the level-2 cache), the stages per group after
// that, and the columns copied together (docs/performance.md 15 節).
constexpr std::size_t blockPoints = std::size_t { 1 } << 14;
constexpr unsigned groupStages = 6;
constexpr std::size_t columns = 8;

// a, b <- a + w b, a - w b, written out in real arithmetic so that the
// compiler does not insert the NaN handling of complex multiplication.
inline void butterfly (std::complex<double>& a, std::complex<double>& b, double wr, double wi) noexcept
{
    const auto br = b.real() * wr - b.imag() * wi;
    const auto bi = b.real() * wi + b.imag() * wr;
    const auto ar = a.real();
    const auto ai = a.imag();
    a = { ar + br, ai + bi };
    b = { ar - br, ai - bi };
}
} // namespace

std::size_t nextPowerOfTwo (std::size_t value) noexcept
{
    constexpr std::size_t largest = std::size_t { 1 } << 62;
    std::size_t power = 1;
    while (power < value && power < largest)
        power <<= 1;
    return power;
}

Fft::Fft (unsigned order)
{
    const auto clampedOrder = std::min (order, maxOrder);
    n = std::size_t { 1 } << clampedOrder;

    twiddles.resize (n / 2);
    for (std::size_t k = 0; k < twiddles.size(); ++k)
    {
        const auto angle = -2.0 * std::numbers::pi * static_cast<double> (k) / static_cast<double> (n);
        twiddles[k] = { std::cos (angle), std::sin (angle) };
    }

    // Counting up in reversed bit order: add 1 at the top bit and carry
    // downwards.
    bitReversedIndex.resize (n);
    std::size_t reversed = 0;
    for (std::size_t i = 0; i < n; ++i)
    {
        bitReversedIndex[i] = reversed;
        auto bit = n >> 1;
        while (bit != 0 && (reversed & bit) != 0)
        {
            reversed ^= bit;
            bit >>= 1;
        }
        reversed |= bit;
    }
}

void Fft::forward (std::span<std::complex<double>> data) const noexcept
{
    transform (data, false);
}

void Fft::inverse (std::span<std::complex<double>> data) const noexcept
{
    transform (data, true);

    if (data.size() == n)
    {
        const auto scale = 1.0 / static_cast<double> (n);
        for (auto& value : data)
            value *= scale;
    }
}

void Fft::transform (std::span<std::complex<double>> data, bool inverseDirection) const noexcept
{
    if (data.size() != n)
        return;

    for (std::size_t i = 0; i < n; ++i)
        if (i < bitReversedIndex[i])
            std::swap (data[i], data[bitReversedIndex[i]]);

    // The same butterflies as the textbook loop over the stages (half = 1, 2,
    // 4, ..., n / 2), with the same twiddle factors and the same arithmetic,
    // so the result is the same to the bit. Only the order of independent
    // butterflies changes, so that large transforms stay in the cache:
    //
    // 1. The stages with half < blockPoints only combine points inside blocks
    //    of blockPoints contiguous points: all of them run on one block before
    //    the next.
    // 2. The remaining stages run in groups of up to groupStages. A group
    //    whose first stage has half = first only combines points first apart
    //    within spans of first * 2^stages, so for every span and every column
    //    offset it is a small transform on 2^stages rows. columns offsets at a
    //    time are copied to a buffer on the stack, transformed there two
    //    stages at a time, and copied back.
    const auto sign = inverseDirection ? -1.0 : 1.0;
    const auto block = std::min (n, blockPoints);
    for (std::size_t base = 0; base < n; base += block)
    {
        auto* points = data.data() + base;
        for (std::size_t half = 1; half < block; half <<= 1)
        {
            const auto stride = n / (2 * half);
            for (std::size_t start = 0; start < block; start += 2 * half)
                for (std::size_t j = 0; j < half; ++j)
                {
                    const auto& w = twiddles[j * stride];
                    butterfly (points[start + j], points[start + j + half], w.real(), sign * w.imag());
                }
        }
    }

    std::array<std::complex<double>, (std::size_t { 1 } << groupStages) * columns> rows {};
    const auto at = [&rows] (std::size_t row, std::size_t column) -> std::complex<double>& { return rows[row * columns + column]; };
    for (std::size_t first = block; first < n; first <<= groupStages)
    {
        unsigned stages = 0;
        while (stages < groupStages && (first << stages) < n)
            ++stages;
        const auto rowCount = std::size_t { 1 } << stages;
        const auto span = first * rowCount;

        for (std::size_t spanStart = 0; spanStart < n; spanStart += span)
            for (std::size_t offset = 0; offset < first; offset += columns)
            {
                auto* points = data.data() + spanStart + offset;
                for (std::size_t row = 0; row < rowCount; ++row)
                    for (std::size_t column = 0; column < columns; ++column)
                        at (row, column) = points[row * first + column];

                // Point j of a stage with half h uses the twiddle factor
                // j * n / (2 h); in this group, j = offset + column + r * first.
                const auto twiddle = [&] (std::size_t j, std::size_t half, double& real, double& imag) {
                    const auto& w = twiddles[j * (n / (2 * half))];
                    real = w.real();
                    imag = sign * w.imag();
                };
                unsigned stage = 0;
                for (; stage + 2 <= stages; stage += 2)
                {
                    const auto rowHalf = std::size_t { 1 } << stage;
                    const auto half = first << stage;
                    for (std::size_t start = 0; start < rowCount; start += 4 * rowHalf)
                        for (std::size_t r = 0; r < rowHalf; ++r)
                            for (std::size_t column = 0; column < columns; ++column)
                            {
                                const auto j = offset + column + r * first;
                                double r1 = 0.0, i1 = 0.0, r2 = 0.0, i2 = 0.0, r3 = 0.0, i3 = 0.0;
                                twiddle (j, half, r1, i1);
                                twiddle (j, 2 * half, r2, i2);
                                twiddle (j + half, 2 * half, r3, i3);
                                auto& x0 = at (start + r, column);
                                auto& x1 = at (start + r + rowHalf, column);
                                auto& x2 = at (start + r + 2 * rowHalf, column);
                                auto& x3 = at (start + r + 3 * rowHalf, column);
                                butterfly (x0, x1, r1, i1);
                                butterfly (x2, x3, r1, i1);
                                butterfly (x0, x2, r2, i2);
                                butterfly (x1, x3, r3, i3);
                            }
                }
                for (; stage < stages; ++stage)
                {
                    const auto rowHalf = std::size_t { 1 } << stage;
                    const auto half = first << stage;
                    for (std::size_t start = 0; start < rowCount; start += 2 * rowHalf)
                        for (std::size_t r = 0; r < rowHalf; ++r)
                            for (std::size_t column = 0; column < columns; ++column)
                            {
                                double real = 0.0, imag = 0.0;
                                twiddle (offset + column + r * first, half, real, imag);
                                butterfly (at (start + r, column), at (start + r + rowHalf, column), real, imag);
                            }
                }

                for (std::size_t row = 0; row < rowCount; ++row)
                    for (std::size_t column = 0; column < columns; ++column)
                        points[row * first + column] = at (row, column);
            }
    }
}

} // namespace spatial
