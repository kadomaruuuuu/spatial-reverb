#include <spatial/RandomStream.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <vector>

using spatial::RandomStream;

// The expected numbers come from the public-domain reference code of
// SplitMix64 and xoshiro256++ (https://prng.di.unimi.it/), transcribed to
// Python and run separately (docs/references.md, R11).

TEST_CASE ("SplitMix64 matches the reference code", "[core][random]")
{
    std::uint64_t state = 0;
    CHECK (spatial::splitMix64 (state) == 0xe220a8397b1dcdafULL);
    CHECK (spatial::splitMix64 (state) == 0x6e789e6aa1b965f4ULL);
    CHECK (spatial::splitMix64 (state) == 0x06c45d188009454fULL);
}

TEST_CASE ("xoshiro256++ matches the reference code", "[core][random]")
{
    auto random = RandomStream::fromState ({ 1, 2, 3, 4 });
    CHECK (random.nextUint64() == 0x0000000002800001ULL);
    CHECK (random.nextUint64() == 0x0000000003800067ULL);
    CHECK (random.nextUint64() == 0x000cc00003800067ULL);
    CHECK (random.nextUint64() == 0x000cc201994400b2ULL);
}

TEST_CASE ("A stream depends only on the seed and the stream index", "[core][random]")
{
    struct Expected
    {
        std::uint64_t seed;
        std::uint64_t index;
        std::uint64_t first[3];
    };

    const Expected expected[] = {
        { 0, 0, { 0x84f09bf307c1073aULL, 0xc82ffb597ceee51bULL, 0xadf96905c5df4417ULL } },
        { 0, 1, { 0x4887886c7244e091ULL, 0x4cfafb3b6cc3ea99ULL, 0xfbce21167403a2c1ULL } },
        { 0, 2, { 0x2337bf6b08692a91ULL, 0xd4d75d893211f742ULL, 0xb859e6d552229e64ULL } },
        { 12345, 0, { 0xdc6e8c9c5d1c107fULL, 0xf70510cd2ae7a196ULL, 0x66123026deee507fULL } },
        { 12345, 1, { 0x6cee925b45f51371ULL, 0x0626d8d4f50e9d8cULL, 0xb4c7df6b15712f05ULL } },
        { 12345, 2, { 0x75557c7c7a01bf44ULL, 0x79282ccfe71139b1ULL, 0x06fb68c0500acae1ULL } },
    };

    // Created in reverse order: the order must not matter.
    for (auto i = std::size (expected); i-- > 0;)
    {
        RandomStream random (expected[i].seed, expected[i].index);
        CAPTURE (expected[i].seed, expected[i].index);
        for (const auto value : expected[i].first)
            CHECK (random.nextUint64() == value);
    }
}

TEST_CASE ("Doubles are uniform in [0, 1)", "[core][random]")
{
    RandomStream first (12345, 0);
    CHECK (first.nextDouble() == 0.8610618478534067);

    RandomStream random (99, 3);
    constexpr int count = 200000;
    auto sum = 0.0;
    auto minimum = 1.0;
    auto maximum = 0.0;
    for (int i = 0; i < count; ++i)
    {
        const auto u = random.nextDouble();
        REQUIRE (u >= 0.0);
        REQUIRE (u < 1.0);
        sum += u;
        minimum = std::min (minimum, u);
        maximum = std::max (maximum, u);
    }

    // The mean of n uniform numbers has the standard deviation sqrt(1/12/n).
    const auto mean = sum / count;
    CHECK (std::abs (mean - 0.5) < 5.0 * std::sqrt (1.0 / 12.0 / count));
    CHECK (minimum < 1e-3);
    CHECK (maximum > 1.0 - 1e-3);
}

TEST_CASE ("Neighbouring streams are not correlated", "[core][random]")
{
    // The first numbers of streams n and n + 1 behave like independent
    // uniform numbers: E[u v] = 1/4, with standard deviation sqrt(7/144/n).
    constexpr int count = 100000;
    auto sum = 0.0;
    for (std::uint64_t index = 0; index < count; ++index)
    {
        RandomStream a (5, index);
        RandomStream b (5, index + 1);
        sum += a.nextDouble() * b.nextDouble();
    }
    CHECK (std::abs (sum / count - 0.25) < 5.0 * std::sqrt (7.0 / 144.0 / count));
}

TEST_CASE ("Different seeds give different streams", "[core][random]")
{
    std::vector<std::uint64_t> firsts;
    for (std::uint64_t seed = 0; seed < 64; ++seed)
        for (std::uint64_t index = 0; index < 64; ++index)
            firsts.push_back (RandomStream (seed, index).nextUint64());

    std::ranges::sort (firsts);
    CHECK (std::ranges::adjacent_find (firsts) == firsts.end());
}
