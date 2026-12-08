#include "spatial/WaveField.h"

#include "spatial/ModalAnalyzer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace spatial
{
namespace
{
constexpr std::size_t frameSteps = 127;

// T_k for k = 1 .. 127 (encodeWaveFieldFrame).
const std::array<double, frameSteps>& frameThresholds() noexcept
{
    static const auto table = [] {
        std::array<double, frameSteps> thresholds {};
        for (std::size_t k = 1; k <= frameSteps; ++k)
            thresholds[k - 1] = (std::pow (1.0 + waveFieldFrameMu, (static_cast<double> (k) - 0.5) / static_cast<double> (frameSteps)) - 1.0)
                              / waveFieldFrameMu;
        return thresholds;
    }();
    return table;
}

// The magnitude of each code relative to the peak.
const std::array<double, frameSteps + 1>& frameMagnitudes() noexcept
{
    static const auto table = [] {
        std::array<double, frameSteps + 1> magnitudes {};
        for (std::size_t q = 0; q <= frameSteps; ++q)
            magnitudes[q] = (std::pow (1.0 + waveFieldFrameMu, static_cast<double> (q) / static_cast<double> (frameSteps)) - 1.0) / waveFieldFrameMu;
        return magnitudes;
    }();
    return table;
}

// Two frequencies within this relative distance are one.
constexpr double sameFrequencyTolerance = 1e-9;

bool sameFrequency (double a, double b) noexcept
{
    return std::abs (a - b) <= sameFrequencyTolerance * std::max (a, b);
}
} // namespace

std::size_t WaveFieldSlices::bytes() const noexcept
{
    std::size_t total = frameTimesSeconds.size() * sizeof (double) + framePeaksPa.size() * sizeof (float) + levelPeaksDb.size() * sizeof (float);
    for (const auto& slice : slices)
        total += slice.frames.size() * sizeof (std::int8_t) + slice.levelsDb.size() * sizeof (float);
    return total;
}

namespace
{
// The codes are counted from a table by the bits of x: its binary exponent
// from -14 (T_1 = 8.7e-5 is above 2^-14) to 0 and the top 6 bits of its
// mantissa. Each part of the table spans less than 1.6 % of its lower
// bound and the thresholds are at least 4.4 % apart, so at most one
// threshold lies within a part: the count at its lower bound, then one
// comparison (a loop, so that the count is that of the thresholds whatever
// the table).
constexpr int lowestExponent = -14;
constexpr int mantissaBits = 6;
constexpr std::size_t partCount = static_cast<std::size_t> (1 - lowestExponent) << mantissaBits;

const std::array<std::uint8_t, partCount>& frameParts() noexcept
{
    static const auto table = [] {
        const auto& thresholds = frameThresholds();
        std::array<std::uint8_t, partCount> parts {};
        for (std::size_t part = 0; part < partCount; ++part)
        {
            const auto exponent = lowestExponent + static_cast<int> (part >> mantissaBits);
            const auto lower = std::ldexp (1.0 + static_cast<double> (part & ((1u << mantissaBits) - 1)) / (1u << mantissaBits), exponent);
            parts[part] = static_cast<std::uint8_t> (std::upper_bound (thresholds.begin(), thresholds.end(), lower) - thresholds.begin());
        }
        return parts;
    }();
    return table;
}

// The code of a finite value with a positive, finite peak.
std::int8_t encodeFinite (double valuePa, double peakPa, const std::array<double, frameSteps>& thresholds,
                          const std::array<std::uint8_t, partCount>& parts) noexcept
{
    const auto x = std::min (std::abs (valuePa) / peakPa, 1.0);
    const auto bits = std::bit_cast<std::uint64_t> (x);
    const auto exponent = static_cast<int> ((bits >> 52) & 0x7ff) - 1023;
    std::size_t code = 0;
    if (exponent >= lowestExponent)
    {
        code = parts[(static_cast<std::size_t> (exponent - lowestExponent) << mantissaBits) + static_cast<std::size_t> ((bits >> (52 - mantissaBits)) & 0x3f)];
        while (code < frameSteps && thresholds[code] <= x)
            ++code;
    }
    const auto magnitude = static_cast<int> (code);
    return static_cast<std::int8_t> (valuePa < 0.0 ? -magnitude : magnitude);
}
} // namespace

std::int8_t encodeWaveFieldFrame (double valuePa, double peakPa) noexcept
{
    if (! std::isfinite (valuePa) || ! std::isfinite (peakPa) || ! (peakPa > 0.0))
        return 0;
    return encodeFinite (valuePa, peakPa, frameThresholds(), frameParts());
}

void encodeWaveFieldFrames (std::span<const float> valuesPa, double peakPa, std::span<std::int8_t> codes) noexcept
{
    const auto count = std::min (valuesPa.size(), codes.size());
    if (! std::isfinite (peakPa) || ! (peakPa > 0.0))
    {
        std::fill_n (codes.begin(), count, std::int8_t { 0 });
        return;
    }
    const auto& thresholds = frameThresholds();
    const auto& parts = frameParts();
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto value = static_cast<double> (valuesPa[i]);
        codes[i] = std::isfinite (value) ? encodeFinite (value, peakPa, thresholds, parts) : std::int8_t { 0 };
    }
}

double decodeWaveFieldFrame (std::int8_t code, double peakPa) noexcept
{
    const auto magnitude = static_cast<std::size_t> (std::abs (static_cast<int> (code)));
    const auto value = peakPa * frameMagnitudes()[std::min (magnitude, frameSteps)];
    return code < 0 ? -value : value;
}

std::vector<WaveFieldSliceFrequency> waveFieldSliceFrequencies (const RoomDimensions& room, double speedOfSoundMetresPerSecond, double upperHz)
{
    const auto valid = [] (double value) { return std::isfinite (value) && value > 0.0; };
    if (! valid (room.widthM) || ! valid (room.depthM) || ! valid (room.heightM) || ! valid (speedOfSoundMetresPerSecond) || ! valid (upperHz))
        return {};

    // The modes, lowest first; enough of them for 16 distinct frequencies
    // however many coincide (at most 6 do in a box of equal sides, and a few
    // more by chance).
    constexpr std::size_t modesAsked = 256;
    std::vector<WaveFieldSliceFrequency> frequencies;
    for (const auto& mode : continuousRoomModes (room, speedOfSoundMetresPerSecond, upperHz, modesAsked).modes)
    {
        if (! frequencies.empty() && sameFrequency (frequencies.back().frequencyHz, mode.continuousFrequencyHz))
        {
            frequencies.back().modes.push_back (mode.order);
            continue;
        }
        if (frequencies.size() == waveFieldSliceModeCount)
            break;
        frequencies.push_back ({ mode.continuousFrequencyHz, { mode.order } });
    }

    const auto modeCount = frequencies.size();
    for (std::size_t k = 0;; ++k)
    {
        const auto frequencyHz = waveFieldSliceSeriesStartHz * std::exp2 (static_cast<double> (k) / 6.0);
        if (frequencyHz > upperHz * (1.0 + 1e-12))
            break;
        const auto isMode = std::any_of (frequencies.begin(), frequencies.begin() + static_cast<std::ptrdiff_t> (modeCount),
                                         [frequencyHz] (const WaveFieldSliceFrequency& entry) { return sameFrequency (entry.frequencyHz, frequencyHz); });
        if (! isMode)
            frequencies.push_back ({ frequencyHz, {} });
    }
    std::stable_sort (frequencies.begin(), frequencies.end(),
                      [] (const WaveFieldSliceFrequency& a, const WaveFieldSliceFrequency& b) { return a.frequencyHz < b.frequencyHz; });
    return frequencies;
}

} // namespace spatial
