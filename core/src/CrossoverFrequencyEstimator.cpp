#include "spatial/CrossoverFrequencyEstimator.h"

#include "spatial/AcousticAnalyzer.h"

#include "detail/Clamp.h"

#include <cmath>
#include <numbers>
#include <utility>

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

CrossoverBudgetChoice fitCrossoverToBudget (const SimulationScene& scene, const WaveImpulseResponseSettings& settings, double crossoverHz)
{
    CrossoverBudgetChoice choice;
    choice.requestedHz = clampCrossoverFrequency (crossoverHz);

    const auto check = [&scene, &settings] (double frequencyHz) -> std::optional<WaveFieldEstimate> {
        auto candidate = settings;
        candidate.maximumFrequencyHz = defaultWaveMaximumFrequency (frequencyHz);
        const auto request = makeWaveFieldRequest (scene, candidate);
        if (! request)
            return std::nullopt;
        return estimateWaveField (*request);
    };

    for (std::size_t step = 0;; ++step)
    {
        // f_c 2^(-k/24), computed from f_c each time (no accumulated
        // rounding); 80 Hz once it is reached or passed.
        const auto stepped = choice.requestedHz * std::exp2 (-static_cast<double> (step) / CrossoverBudgetChoice::stepsPerOctave);
        const auto last = ! (stepped > CrossoverSettings::minFrequencyHz);
        const auto frequencyHz = last ? CrossoverSettings::minFrequencyHz : stepped;
        auto estimate = check (frequencyHz);
        if (step == 0 && estimate)
            choice.requestedCheck = estimate->budgetCheck;
        const auto fits = estimate && estimate->budgetCheck == WaveFieldBudgetCheck::withinBudget;
        if (fits || last)
        {
            choice.fits = fits;
            choice.crossoverHz = frequencyHz;
            choice.loweredSteps = step;
            choice.estimate = std::move (estimate);
            return choice;
        }
    }
}

} // namespace spatial
