#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace spatial
{

// One step of SplitMix64 (S. Vigna, public-domain reference code,
// https://prng.di.unimi.it/splitmix64.c): advances the state and returns the
// next output.
[[nodiscard]] constexpr std::uint64_t splitMix64 (std::uint64_t& state) noexcept
{
    state += 0x9e3779b97f4a7c15ULL;
    auto z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

// A sequence of random numbers that depends only on (seed, streamIndex).
//
// The ray tracer gives every ray its own stream (streamIndex = ray number),
// so the result does not depend on how many threads run or in which order
// (docs/acoustic-model.md 4.3).
//
// Generator: xoshiro256++ 1.0 (D. Blackman, S. Vigna, "Scrambled linear
// pseudorandom number generators", ACM TOMS 47(4), 2021; public-domain
// reference code https://prng.di.unimi.it/xoshiro256plusplus.c).
// Seeding: SplitMix64, as the authors recommend. Its state is the first
// SplitMix64 output for the seed, XOR the stream index; the next four
// outputs fill the 256-bit state. Each stream starts at a pseudo-random
// point of the 2^256 - 1 long period.
class RandomStream
{
public:
    constexpr RandomStream (std::uint64_t seed, std::uint64_t streamIndex) noexcept
    {
        auto seedState = seed;
        auto mixerState = splitMix64 (seedState) ^ streamIndex;
        for (auto& word : state)
            word = splitMix64 (mixerState);
    }

    // Creates a stream with this exact 256-bit state (for tests against the
    // reference code). The state must not be all zero.
    [[nodiscard]] static constexpr RandomStream fromState (const std::array<std::uint64_t, 4>& words) noexcept
    {
        RandomStream stream;
        stream.state = words;
        return stream;
    }

    [[nodiscard]] constexpr std::uint64_t nextUint64() noexcept
    {
        auto& s = state;
        const auto result = std::rotl (s[0] + s[3], 23) + s[0];
        const auto t = s[1] << 17;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = std::rotl (s[3], 45);
        return result;
    }

    // Uniform in [0, 1): the top 53 bits as a double.
    [[nodiscard]] constexpr double nextDouble() noexcept
    {
        return static_cast<double> (nextUint64() >> 11) * 0x1.0p-53;
    }

private:
    constexpr RandomStream() noexcept = default;

    std::array<std::uint64_t, 4> state {};
};

} // namespace spatial
