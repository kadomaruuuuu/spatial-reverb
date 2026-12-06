#include "spatial/CrossoverFrequencyEstimator.h"

#include "spatial/AcousticAnalyzer.h"

#include "detail/Clamp.h"

#include <cmath>
#include <numbers>

namespace spatial
{
namespace
{
// 2^(1/3).
constexpr double cubeRootOfTwo = 1.25992104989487316477;
// The constant of f_S = 2000 sqrt(T60 / V).
constexpr double schroederConstant = 2000.0;
} // namespace

double clampCrossoverFrequency (double frequencyHz) noexcept
{
    return detail::clampOrLow (frequencyHz, CrossoverSettings::minFrequencyHz, CrossoverSettings::maxFrequencyHz);
}

double schroederFrequencyHz (double reverberationTimeSeconds, double volumeM3) noexcept
{
    if (! (std::isfinite (reverberationTimeSeconds) && reverberationTimeSeconds > 0.0 && std::isfinite (volumeM3) && volumeM3 > 0.0))
        return 0.0;
    return schroederConstant * std::sqrt (reverberationTimeSeconds / volumeM3);
}

CrossoverEstimate estimateCrossoverFrequency (const RoomModel& room, const Medium& medium, double multiplier) noexcept
{
    CrossoverEstimate estimate;
    estimate.multiplier = std::isfinite (multiplier) && multiplier > 0.0 ? multiplier : CrossoverSettings::defaultMultiplier;
    estimate.volumeM3 = room.volume();
    const auto eyring = eyringReverberationTimeSeconds (room, medium);
    estimate.reverberationTimeSeconds = 0.5 * (eyring[0] + eyring[1]);
    estimate.schroederFrequencyHz = schroederFrequencyHz (estimate.reverberationTimeSeconds, estimate.volumeM3);
    estimate.crossoverHz = clampCrossoverFrequency (estimate.multiplier * estimate.schroederFrequencyHz);
    return estimate;
}

double crossoverTransitionLowerHz (double crossoverHz) noexcept
{
    return (2.0 - std::numbers::sqrt2) * crossoverHz;
}

double crossoverTransitionUpperHz (double crossoverHz) noexcept
{
    return std::numbers::sqrt2 * crossoverHz;
}

double defaultWaveMaximumFrequency (double crossoverHz) noexcept
{
    return CrossoverSettings::defaultWaveMaximumRatio * crossoverHz;
}

double minimumWaveMaximumFrequency (double crossoverHz) noexcept
{
    return std::numbers::sqrt2 * cubeRootOfTwo * crossoverHz;
}

bool crossoverFitsWaveBand (double crossoverHz, const WaveBand& band) noexcept
{
    return std::isfinite (crossoverHz) && crossoverHz > 0.0 && crossoverTransitionUpperHz (crossoverHz) <= band.flatUpperHz * (1.0 + 1e-12);
}

bool crossoverFitsWaveMaximum (double crossoverHz, double maximumFrequencyHz) noexcept
{
    const WaveBand band { WaveImpulseResponseSettings::defaultLowerEdgeHz, WaveTopWeightShape::flatUpperRatio * maximumFrequencyHz, maximumFrequencyHz };
    return crossoverFitsWaveBand (crossoverHz, band);
}

} // namespace spatial
