#pragma once

#include <spatial/Hrtf.h>
#include <spatial/RandomStream.h>

#include <cmath>
#include <cstddef>
#include <numbers>
#include <utility>
#include <vector>

// A synthetic HRIR measurement whose answers are known, for the tests of the
// HRTF preparation and the headphone playback (docs/test-strategy.md).

namespace spatial::test
{

inline constexpr double measuredSampleRateHz = 48000.0;
inline constexpr std::size_t measuredTaps = 64;

// Elevation and number of directions of each ring of the synthetic grid:
// the whole sphere, with one direction at each pole.
inline const std::vector<std::pair<double, int>> fullSphere { { -90.0, 1 }, { -45.0, 8 }, { 0.0, 8 }, { 45.0, 8 }, { 90.0, 1 } };

// s = sin(az) cos(el): 1 straight to the left, -1 straight to the right.
inline double lateral (const HrirDirection& direction)
{
    return std::sin (direction.azimuthDegrees * (std::numbers::pi / 180.0)) * std::cos (direction.elevationDegrees * (std::numbers::pi / 180.0));
}

// The left ear's arrival tap and amplitude of a direction: the left ear is
// nearer and louder for sources on the left (itdTaps and ildFactor 0 give the
// same IR in every direction).
inline std::size_t leftArrivalTap (const HrirDirection& direction, double itdTaps)
{
    return static_cast<std::size_t> (20.0 - std::round (itdTaps * lateral (direction)));
}

inline double leftAmplitude (const HrirDirection& direction, double ildFactor)
{
    return 1.0 + ildFactor * lateral (direction);
}

// A synthetic measurement: the left ear of every direction is an impulse at
// leftArrivalTap with leftAmplitude, plus an echo of half its size 3 taps
// later (a colouring that the diffuse-field equalisation must remove). The
// measured right ear is noise: equaliseHrtf must not use it.
inline HrirMeasurement makeMeasurement (const std::vector<std::pair<double, int>>& rings = fullSphere, double itdTaps = 4.0, double ildFactor = 0.5)
{
    HrirMeasurement measurement;
    measurement.sampleRateHz = measuredSampleRateHz;
    measurement.taps = measuredTaps;
    for (const auto& [elevation, count] : rings)
        for (int i = 0; i < count; ++i)
            measurement.directions.push_back ({ 360.0 * i / count, elevation, 1.5 });

    spatial::RandomStream noise (7, 0);
    measurement.samples.assign (measurement.directions.size() * 2 * measuredTaps, 0.0);
    for (std::size_t d = 0; d < measurement.directions.size(); ++d)
    {
        const auto& direction = measurement.directions[d];
        auto* left = measurement.samples.data() + (d * 2) * measuredTaps;
        auto* right = measurement.samples.data() + (d * 2 + 1) * measuredTaps;
        const auto tap = leftArrivalTap (direction, itdTaps);
        left[tap] = leftAmplitude (direction, ildFactor);
        left[tap + 3] = 0.5 * leftAmplitude (direction, ildFactor);
        for (std::size_t t = 0; t < measuredTaps; ++t)
            right[t] = noise.nextDouble() - 0.5;
    }
    return measurement;
}

} // namespace spatial::test
