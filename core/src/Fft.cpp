#include "spatial/Fft.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace spatial
{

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

    bitReversedIndex.resize (n);
    for (std::size_t i = 0; i < n; ++i)
    {
        std::size_t reversed = 0;
        for (unsigned bit = 0; bit < clampedOrder; ++bit)
            reversed |= ((i >> bit) & 1U) << (clampedOrder - 1U - bit);
        bitReversedIndex[i] = reversed;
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

    // The butterflies are written out in real arithmetic so that the
    // compiler does not insert the NaN handling of complex multiplication.
    const auto sign = inverseDirection ? -1.0 : 1.0;
    for (std::size_t half = 1; half < n; half <<= 1)
    {
        const auto stride = n / (2 * half);
        for (std::size_t start = 0; start < n; start += 2 * half)
        {
            for (std::size_t j = 0; j < half; ++j)
            {
                const auto& w = twiddles[j * stride];
                const auto wr = w.real();
                const auto wi = sign * w.imag();

                auto& a = data[start + j];
                auto& b = data[start + j + half];
                const auto br = b.real() * wr - b.imag() * wi;
                const auto bi = b.real() * wi + b.imag() * wr;
                const auto ar = a.real();
                const auto ai = a.imag();
                a = { ar + br, ai + bi };
                b = { ar - br, ai - bi };
            }
        }
    }
}

} // namespace spatial
