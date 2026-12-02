#include <spatial/Fft.h>
#include <spatial/RandomStream.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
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
