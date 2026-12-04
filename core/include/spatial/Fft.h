#pragma once

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

namespace spatial
{

// The smallest power of two that is >= value (1 for 0). Values above 2^62
// give 2^62.
[[nodiscard]] std::size_t nextPowerOfTwo (std::size_t value) noexcept;

// Complex discrete Fourier transform of a fixed power-of-two size:
// iterative radix-2 Cooley-Tukey, in place (docs/acoustic-model.md 5.2).
//
//   forward: X[k] = sum_n x[n] exp(-j 2 pi k n / N)
//   inverse: x[n] = (1 / N) sum_k X[k] exp(+j 2 pi k n / N)
//
// The twiddle factors are computed once, with std::cos and std::sin. Large
// transforms run the butterflies in an order that stays in the cache; the
// result is the same to the bit as the plain loop over the stages.
class Fft
{
public:
    // 2^24 points (16,777,216) cover a 10 s IR at 384 kHz with room for
    // zero padding. Its tables take about 270 MB.
    static constexpr unsigned maxOrder = 24;

    // Size 2^order. Orders above maxOrder are clamped.
    explicit Fft (unsigned order);

    [[nodiscard]] std::size_t size() const noexcept { return n; }

    // Transform data in place. Does nothing if data.size() != size().
    void forward (std::span<std::complex<double>> data) const noexcept;
    void inverse (std::span<std::complex<double>> data) const noexcept;

private:
    void transform (std::span<std::complex<double>> data, bool inverseDirection) const noexcept;

    std::size_t n = 1;
    std::vector<std::complex<double>> twiddles;   // exp(-j 2 pi k / N), k < N / 2
    std::vector<std::size_t> bitReversedIndex;
};

} // namespace spatial
