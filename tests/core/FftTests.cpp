#include <spatial/Fft.h>
#include <spatial/RandomStream.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
std::vector<std::complex<double>> randomSignal (std::size_t size, std::uint64_t seed)
{
    spatial::RandomStream random (seed, 0);
    std::vector<std::complex<double>> signal (size);
    for (auto& value : signal)
        value = { 2.0 * random.nextDouble() - 1.0, 2.0 * random.nextDouble() - 1.0 };
    return signal;
}

// The definition, summed directly: X[k] = sum_n x[n] exp(-j 2 pi k n / N).
std::vector<std::complex<double>> naiveDft (const std::vector<std::complex<double>>& signal)
{
    const auto size = signal.size();
    std::vector<std::complex<double>> spectrum (size);
    for (std::size_t k = 0; k < size; ++k)
        for (std::size_t n = 0; n < size; ++n)
        {
            const auto angle = -2.0 * std::numbers::pi * static_cast<double> ((k * n) % size) / static_cast<double> (size);
            spectrum[k] += signal[n] * std::complex<double> { std::cos (angle), std::sin (angle) };
        }
    return spectrum;
}

// The plain iterative radix-2 loop that Fft used until Step 10, kept here to
// check that the cache-friendly order of Fft gives the same bits.
void plainRadix2 (std::vector<std::complex<double>>& data, bool inverse)
{
    const auto n = data.size();
    const auto order = static_cast<unsigned> (std::countr_zero (n));
    std::vector<std::complex<double>> twiddles (n / 2);
    for (std::size_t k = 0; k < twiddles.size(); ++k)
    {
        const auto angle = -2.0 * std::numbers::pi * static_cast<double> (k) / static_cast<double> (n);
        twiddles[k] = { std::cos (angle), std::sin (angle) };
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        std::size_t reversed = 0;
        for (unsigned bit = 0; bit < order; ++bit)
            reversed |= ((i >> bit) & 1U) << (order - 1U - bit);
        if (i < reversed)
            std::swap (data[i], data[reversed]);
    }
    const auto sign = inverse ? -1.0 : 1.0;
    for (std::size_t half = 1; half < n; half <<= 1)
    {
        const auto stride = n / (2 * half);
        for (std::size_t start = 0; start < n; start += 2 * half)
            for (std::size_t j = 0; j < half; ++j)
            {
                const auto wr = twiddles[j * stride].real();
                const auto wi = sign * twiddles[j * stride].imag();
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
    if (inverse)
    {
        const auto scale = 1.0 / static_cast<double> (n);
        for (auto& value : data)
            value = { value.real() * scale, value.imag() * scale };
    }
}

double maxDifference (const std::vector<std::complex<double>>& a, const std::vector<std::complex<double>>& b)
{
    auto result = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i)
        result = std::max (result, std::abs (a[i] - b[i]));
    return result;
}
} // namespace

TEST_CASE ("nextPowerOfTwo rounds up to a power of two", "[core][fft]")
{
    CHECK (spatial::nextPowerOfTwo (0) == 1);
    CHECK (spatial::nextPowerOfTwo (1) == 1);
    CHECK (spatial::nextPowerOfTwo (2) == 2);
    CHECK (spatial::nextPowerOfTwo (3) == 4);
    CHECK (spatial::nextPowerOfTwo (1000) == 1024);
    CHECK (spatial::nextPowerOfTwo (1024) == 1024);
    CHECK (spatial::nextPowerOfTwo (1025) == 2048);
}

TEST_CASE ("The FFT matches the directly summed DFT", "[core][fft]")
{
    for (unsigned order = 0; order <= 10; ++order)
    {
        const spatial::Fft fft (order);
        REQUIRE (fft.size() == (std::size_t { 1 } << order));

        const auto signal = randomSignal (fft.size(), 7 + order);
        auto transformed = signal;
        fft.forward (transformed);

        CAPTURE (order);
        CHECK (maxDifference (transformed, naiveDft (signal)) < 1e-12 * static_cast<double> (fft.size()));
    }
}

TEST_CASE ("The FFT gives the same bits as the plain radix-2 loop at every size", "[core][fft]")
{
    // Up to 2^21 points: blocks of 2^14 points, then a group of 6 stages and
    // a group of 1 (core/src/Fft.cpp).
    for (unsigned order = 0; order <= 21; ++order)
    {
        const spatial::Fft fft (order);
        const auto signal = randomSignal (fft.size(), 100 + order);

        auto fast = signal;
        auto plain = signal;
        fft.forward (fast);
        plainRadix2 (plain, false);
        CAPTURE (order);
        CHECK (std::memcmp (fast.data(), plain.data(), fast.size() * sizeof (fast[0])) == 0);

        fft.inverse (fast);
        plainRadix2 (plain, true);
        CHECK (std::memcmp (fast.data(), plain.data(), fast.size() * sizeof (fast[0])) == 0);
    }
}

TEST_CASE ("The inverse FFT undoes the forward one and keeps the energy", "[core][fft]")
{
    const spatial::Fft fft (12);
    const auto signal = randomSignal (fft.size(), 3);

    auto spectrum = signal;
    fft.forward (spectrum);

    // Parseval: sum |x|^2 = (1 / N) sum |X|^2.
    auto timeEnergy = 0.0;
    auto frequencyEnergy = 0.0;
    for (std::size_t i = 0; i < signal.size(); ++i)
    {
        timeEnergy += std::norm (signal[i]);
        frequencyEnergy += std::norm (spectrum[i]);
    }
    CHECK_THAT (frequencyEnergy / static_cast<double> (fft.size()), WithinAbs (timeEnergy, 1e-9 * timeEnergy));

    fft.inverse (spectrum);
    CHECK (maxDifference (spectrum, signal) < 1e-13);
}

TEST_CASE ("The FFT of a delayed impulse is a pure phase", "[core][fft]")
{
    const spatial::Fft fft (8);
    REQUIRE (fft.size() == 256);
    std::vector<std::complex<double>> data (256);
    data[5] = 1.0;
    fft.forward (data);

    for (std::size_t k = 0; k < data.size(); ++k)
    {
        const auto angle = -2.0 * std::numbers::pi * static_cast<double> (5 * k) / static_cast<double> (fft.size());
        CHECK_THAT (data[k].real(), WithinAbs (std::cos (angle), 1e-14));
        CHECK_THAT (data[k].imag(), WithinAbs (std::sin (angle), 1e-14));
    }

    // The same at 2^20 points, where the stages run in blocks and groups.
    const spatial::Fft large (20);
    std::vector<std::complex<double>> impulse (large.size());
    impulse.at (12345) = 1.0;
    large.forward (impulse);
    auto worst = 0.0;
    for (std::size_t k = 0; k < impulse.size(); ++k)
    {
        const auto angle = -2.0 * std::numbers::pi * static_cast<double> ((12345 * k) % large.size()) / static_cast<double> (large.size());
        worst = std::max (worst, std::abs (impulse[k] - std::complex<double> { std::cos (angle), std::sin (angle) }));
    }
    CHECK (worst < 1e-9);
}

TEST_CASE ("The FFT leaves data of the wrong size unchanged", "[core][fft]")
{
    const spatial::Fft fft (4);
    std::vector<std::complex<double>> data (10, { 1.0, 2.0 });
    fft.forward (data);
    fft.inverse (data);
    for (const auto& value : data)
        CHECK (value == std::complex<double> { 1.0, 2.0 });

}
