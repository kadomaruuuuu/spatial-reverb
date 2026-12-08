#include "spatial/WaveAcousticsEngine.h"

#include <algorithm>
#include <cmath>
#include <system_error>
#include <utility>

namespace spatial
{

namespace
{
// The slices' frequencies reach the crossover (WaveImpulseResponseSettings::
// sliceUpperRatio).
static_assert (WaveImpulseResponseSettings::sliceUpperRatio * CrossoverSettings::defaultWaveMaximumRatio == 1.0);
bool sameValue (double a, double b) noexcept
{
    return ! (a < b) && ! (b < a);
}

bool finite (const IrChannels& channels) noexcept
{
    for (const auto& channel : channels)
        for (const auto value : channel)
            if (! std::isfinite (value))
                return false;
    return true;
}
} // namespace

bool sameWaveAcousticsEffect (const WaveAcousticsSettings& a, const WaveAcousticsSettings& b) noexcept
{
    if (a.enabled != b.enabled)
        return false;
    if (! a.enabled)
        return true;
    if (a.crossoverMode != b.crossoverMode || a.allowOverBudget != b.allowOverBudget)
        return false;
    return a.crossoverMode == CrossoverMode::automatic || sameValue (clampCrossoverFrequency (a.crossoverHz), clampCrossoverFrequency (b.crossoverHz));
}

WaveAcousticsEngine::WaveAcousticsEngine (WaveFieldBudget budget, std::size_t threadCount)
    : limits (budget),
      threads (std::max<std::size_t> (threadCount, 1))
{
}

WaveAcousticsPlan WaveAcousticsEngine::plan (const SimulationScene& scene, double irLengthSeconds, const WaveAcousticsSettings& settings,
                                             double sampleRateHz) const
{
    WaveAcousticsPlan result;
    auto& report = result.report;
    report.crossoverMode = settings.crossoverMode;
    report.threadCount = threads;
    if (! settings.enabled)
        return result;

    auto& wave = result.waveSettings;
    // The slices are always recorded with the low band (owner's decision,
    // 2026-12-08: showing them computes nothing again).
    wave.recordSlices = true;
    wave.sampleRateHz = sampleRateHz;
    wave.lengthSeconds = irLengthSeconds;
    wave.threadCount = threads;
    wave.budget = limits;
    // The memory limit is never lifted (wave-acoustics-design.md 6.2).
    if (settings.allowOverBudget)
        wave.budget.maxCellUpdates = WaveFieldBudget::unlimited().maxCellUpdates;
    report.budget = wave.budget;

    if (settings.crossoverMode == CrossoverMode::automatic)
    {
        const auto automatic = estimateCrossoverFrequency (scene.room, scene.medium);
        report.automatic = automatic;
        report.requestedCrossoverHz = automatic.crossoverHz;
        auto choice = fitCrossoverToBudget (scene, wave, automatic.crossoverHz);
        report.crossoverHz = choice.crossoverHz;
        report.loweredSteps = choice.loweredSteps;
        report.estimate = choice.estimate;
        if (! choice.fits)
        {
            // Over the budget even at 80 Hz, or no request at all.
            report.outcome = choice.estimate ? WaveAcousticsOutcome::noCrossoverFits : WaveAcousticsOutcome::notComputable;
            return result;
        }
        wave.maximumFrequencyHz = defaultWaveMaximumFrequency (choice.crossoverHz);
    }
    else
    {
        report.requestedCrossoverHz = clampCrossoverFrequency (settings.crossoverHz);
        report.crossoverHz = report.requestedCrossoverHz;
        wave.maximumFrequencyHz = defaultWaveMaximumFrequency (report.crossoverHz);
        const auto request = makeWaveFieldRequest (scene, wave);
        if (request)
            report.estimate = estimateWaveField (*request);
        if (! report.estimate)
        {
            report.outcome = WaveAcousticsOutcome::notComputable;
            return result;
        }
        if (report.estimate->budgetCheck != WaveFieldBudgetCheck::withinBudget)
        {
            // The user's value stays (wave-acoustics-design.md 6.2).
            report.outcome = WaveAcousticsOutcome::overBudget;
            return result;
        }
    }

    report.maximumFrequencyHz = wave.maximumFrequencyHz;
    result.proceeds = true;
    return result;
}

WaveAcousticsLowBand WaveAcousticsEngine::simulate (const SimulationScene& scene, const WaveAcousticsPlan& plan,
                                                    const std::function<bool()>& beforeSimulation, const std::function<bool()>& keepGoing,
                                                    const std::function<void (double)>& progress)
{
    WaveAcousticsLowBand low;
    if (! plan.proceeds)
        return low;

    // Records why a run that is not accepted ended.
    const auto turn = [&] {
        if (beforeSimulation && ! beforeSimulation())
        {
            low.stopped = true;
            return false;
        }
        return true;
    };
    const auto going = [&] {
        if (keepGoing && ! keepGoing())
        {
            low.stopped = true;
            return false;
        }
        return true;
    };

    try
    {
        low.wave = generateCachedWaveImpulseResponse (scene, plan.waveSettings, results, minimumWaveMaximumFrequency (plan.report.crossoverHz), going,
                                                      progress, turn);
    }
    catch (const std::system_error&)
    {
        // A worker could not be started; the solver stopped the others
        // (FdtdParallelSolver). Nothing was kept.
        low.wave = {};
        low.threadsUnavailable = true;
    }
    return low;
}

WaveAcousticsResult WaveAcousticsEngine::combine (const WaveAcousticsPlan& plan, const ImpulseResponse& geometric, const WaveAcousticsLowBand& low)
{
    WaveAcousticsResult result;
    result.report = plan.report;
    auto& report = result.report;
    if (! plan.proceeds)
        return result;

    report.fromCache = low.wave.fromCache;
    if (low.wave.maximumFrequencyHz > 0.0)
        report.maximumFrequencyHz = low.wave.maximumFrequencyHz;
    report.grid = low.wave.response.grid;

    if (low.stopped)
    {
        report.outcome = WaveAcousticsOutcome::stopped;
        return result;
    }
    if (low.threadsUnavailable)
    {
        report.outcome = WaveAcousticsOutcome::threadsUnavailable;
        return result;
    }
    if (! low.wave.response.accepted)
    {
        report.outcome = WaveAcousticsOutcome::waveFailed;
        return result;
    }

    auto hybrid = combineHybridImpulseResponse (geometric, low.wave.response, report.crossoverHz, defaultHybridLateWeight);
    report.hybridStatus = hybrid.status;
    if (! hybrid.accepted())
    {
        report.outcome = WaveAcousticsOutcome::hybridFailed;
        return result;
    }
    if (! finite (hybrid.response.direct) || ! finite (hybrid.response.early) || ! finite (hybrid.response.late))
    {
        report.outcome = WaveAcousticsOutcome::notFinite;
        return result;
    }

    report.outcome = WaveAcousticsOutcome::combined;
    result.response = std::move (hybrid.response);
    return result;
}

WaveAcousticsResult WaveAcousticsEngine::makeImpulseResponse (const SimulationScene& scene, const ImpulseResponse& geometric, double irLengthSeconds,
                                                              const WaveAcousticsSettings& settings, const std::function<bool()>& keepGoing,
                                                              const std::function<void (double)>& progress)
{
    const auto decided = plan (scene, irLengthSeconds, settings, geometric.sampleRateHz);
    const auto low = simulate (scene, decided, {}, keepGoing, progress);
    return combine (decided, geometric, low);
}

} // namespace spatial
