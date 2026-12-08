// Tests of the entry from the low-frequency settings to the hybrid IR
// (LF-Step 6; docs/wave-acoustics-design.md 4.2, 6.2, 8;
// docs/wave-acoustics-validation.md 8).

#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/HybridIrCombiner.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/WaveAcousticsEngine.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace
{
using spatial::Vec3;

constexpr double hostRate = 48000.0;
// Short IRs: the simulations of these tests take a fraction of a second.
constexpr double irLengthSeconds = 0.25;

spatial::SimulationScene smallRoom()
{
    const auto* plasterboard = spatial::findPresetMaterial ("plasterboard");
    REQUIRE (plasterboard != nullptr);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*plasterboard);
    spatial::SimulationScene scene { spatial::RoomModel ({ 3.1, 2.4, 2.2 }, materials), {}, {}, spatial::Medium() };
    scene.source.positionM = { 0.8, 0.7, 1.2 };
    scene.listener.positionM = { 2.2, 1.5, 1.2 };
    return scene;
}

spatial::ImpulseResponse geometricIr (const spatial::SimulationScene& scene, double rateHz = hostRate, double lengthSeconds = irLengthSeconds)
{
    spatial::RayTracingSettings rayTracing;
    rayTracing.rayCount = 2048;
    rayTracing.seed = 1;
    rayTracing.timeFrame = spatial::wetTimeFrame (scene, lengthSeconds);
    spatial::ImpulseResponseSettings settings;
    settings.sampleRateHz = rateHz;
    auto response = spatial::simulateImpulseResponse (scene, rayTracing, settings);
    REQUIRE (response.accepted);
    return response;
}

spatial::WaveAcousticsSettings manual (double crossoverHz)
{
    spatial::WaveAcousticsSettings settings;
    settings.enabled = true;
    settings.crossoverMode = spatial::CrossoverMode::manual;
    settings.crossoverHz = crossoverHz;
    return settings;
}

spatial::WaveAcousticsSettings automatic()
{
    spatial::WaveAcousticsSettings settings;
    settings.enabled = true;
    settings.crossoverMode = spatial::CrossoverMode::automatic;
    return settings;
}

bool sameBits (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0);
}

void checkSameResponse (const spatial::ImpulseResponse& a, const spatial::ImpulseResponse& b)
{
    REQUIRE (a.accepted);
    REQUIRE (b.accepted);
    for (std::size_t channel = 0; channel < spatial::irChannelCount; ++channel)
    {
        CHECK (sameBits (a.direct[channel], b.direct[channel]));
        CHECK (sameBits (a.early[channel], b.early[channel]));
        CHECK (sameBits (a.late[channel], b.late[channel]));
    }
}

// The hybrid IR made directly from the parts of LF-Steps 3 and 4, as the
// CLI does with --crossover HZ.
spatial::ImpulseResponse directHybrid (const spatial::SimulationScene& scene, const spatial::ImpulseResponse& geometric, double crossoverHz)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (crossoverHz);
    settings.lengthSeconds = irLengthSeconds;
    settings.sampleRateHz = geometric.sampleRateHz;
    const auto wave = spatial::generateWaveImpulseResponse (scene, settings);
    REQUIRE (wave.accepted);
    auto hybrid = spatial::combineHybridImpulseResponse (geometric, wave, crossoverHz);
    REQUIRE (hybrid.accepted());
    return hybrid.response;
}
} // namespace

TEST_CASE ("Wave acoustics settings compare by their effect on the IR", "[wave-acoustics]")
{
    spatial::WaveAcousticsSettings off;
    auto otherOff = off;
    otherOff.crossoverMode = spatial::CrossoverMode::automatic;
    otherOff.crossoverHz = 321.0;
    CHECK (spatial::sameWaveAcousticsEffect (off, otherOff));
    CHECK_FALSE (spatial::sameWaveAcousticsEffect (off, manual (200.0)));
    CHECK (spatial::sameWaveAcousticsEffect (manual (200.0), manual (200.0)));
    CHECK_FALSE (spatial::sameWaveAcousticsEffect (manual (200.0), manual (201.0)));
    // Clamped values that are equal make the same IR.
    CHECK (spatial::sameWaveAcousticsEffect (manual (20.0), manual (80.0)));
    CHECK (spatial::sameWaveAcousticsEffect (manual (900.0), manual (500.0)));
    CHECK_FALSE (spatial::sameWaveAcousticsEffect (manual (200.0), automatic()));
    auto otherAutomatic = automatic();
    otherAutomatic.crossoverHz = 123.0;
    CHECK (spatial::sameWaveAcousticsEffect (automatic(), otherAutomatic));

    // Lifting the limit of the cell updates may change the IR (LF-Step 7);
    // with the low band off it changes nothing.
    auto lifted = manual (200.0);
    lifted.allowOverBudget = true;
    CHECK_FALSE (spatial::sameWaveAcousticsEffect (manual (200.0), lifted));
    CHECK (spatial::sameWaveAcousticsEffect (lifted, lifted));
    auto liftedOff = off;
    liftedOff.allowOverBudget = true;
    CHECK (spatial::sameWaveAcousticsEffect (off, liftedOff));
}

TEST_CASE ("Wave acoustics engine off computes nothing", "[wave-acoustics]")
{
    spatial::WaveAcousticsEngine engine;
    const auto scene = smallRoom();
    const auto plan = engine.plan (scene, irLengthSeconds, {}, hostRate);
    CHECK_FALSE (plan.proceeds);
    CHECK (plan.report.outcome == spatial::WaveAcousticsOutcome::off);
    auto called = false;
    const auto low = engine.simulate (scene, plan, [&] {
        called = true;
        return true;
    });
    CHECK_FALSE (called);
    const auto result = spatial::WaveAcousticsEngine::combine (plan, geometricIr (scene), low);
    CHECK (result.report.outcome == spatial::WaveAcousticsOutcome::off);
    CHECK_FALSE (result.response.accepted);
    CHECK (engine.cache().size() == 0);
}

TEST_CASE ("Wave acoustics engine Manual gives the hybrid IR of the parts to the bit", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    const auto geometric = geometricIr (scene);
    spatial::WaveAcousticsEngine engine (spatial::WaveFieldBudget {}, 2);

    // 50 Hz is clamped to 80 Hz.
    const auto plan = engine.plan (scene, irLengthSeconds, manual (50.0), hostRate);
    REQUIRE (plan.proceeds);
    CHECK (plan.report.requestedCrossoverHz == 80.0);
    CHECK (plan.report.crossoverHz == 80.0);
    CHECK (plan.report.maximumFrequencyHz == 160.0);
    CHECK (plan.waveSettings.maximumFrequencyHz == 160.0);
    CHECK (plan.waveSettings.threadCount == 2);
    CHECK (plan.waveSettings.pointsPerWavelength == spatial::WaveFieldRequest::defaultPointsPerWavelength);
    CHECK (plan.waveSettings.lengthSeconds == irLengthSeconds);
    REQUIRE (plan.report.estimate.has_value());
    CHECK (plan.report.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);

    auto turns = 0;
    std::vector<double> fractions;
    const auto low = engine.simulate (
        scene, plan,
        [&] {
            ++turns;
            return true;
        },
        {}, [&] (double fraction) { fractions.push_back (fraction); });
    CHECK (turns == 1);
    REQUIRE_FALSE (fractions.empty());
    CHECK (fractions.back() == 1.0);
    const auto result = spatial::WaveAcousticsEngine::combine (plan, geometric, low);
    REQUIRE (result.report.outcome == spatial::WaveAcousticsOutcome::combined);
    CHECK (result.report.hybridStatus == spatial::HybridIrStatus::combined);
    CHECK_FALSE (result.report.fromCache);
    CHECK (result.report.grid.cellCount > 0);
    checkSameResponse (result.response, directHybrid (scene, geometric, 80.0));
    CHECK (engine.cache().size() == 1);
}

TEST_CASE ("Wave acoustics engine uses its cache for another host rate", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    spatial::WaveAcousticsEngine engine;
    const auto first = engine.makeImpulseResponse (scene, geometricIr (scene), irLengthSeconds, manual (100.0));
    REQUIRE (first.report.outcome == spatial::WaveAcousticsOutcome::combined);
    CHECK_FALSE (first.report.fromCache);

    const auto geometric = geometricIr (scene, 44100.0);
    const auto plan = engine.plan (scene, irLengthSeconds, manual (100.0), 44100.0);
    auto turns = 0;
    const auto low = engine.simulate (scene, plan, [&] {
        ++turns;
        return true;
    });
    CHECK (turns == 0);
    const auto second = spatial::WaveAcousticsEngine::combine (plan, geometric, low);
    REQUIRE (second.report.outcome == spatial::WaveAcousticsOutcome::combined);
    CHECK (second.report.fromCache);
    checkSameResponse (second.response, directHybrid (scene, geometric, 100.0));

    // A lower crossover uses the kept result of 200 Hz (f_max 200 Hz is at
    // least 1.782 times 90 Hz) and computes nothing.
    const auto lower = engine.plan (scene, irLengthSeconds, manual (90.0), 44100.0);
    const auto lowerLow = engine.simulate (scene, lower, [&] {
        ++turns;
        return true;
    });
    CHECK (turns == 0);
    CHECK (lowerLow.wave.fromCache);
    CHECK (lowerLow.wave.maximumFrequencyHz == 200.0);
    const auto lowered = spatial::WaveAcousticsEngine::combine (lower, geometric, lowerLow);
    CHECK (lowered.report.outcome == spatial::WaveAcousticsOutcome::combined);
    CHECK (lowered.report.maximumFrequencyHz == 200.0);
}

TEST_CASE ("Wave acoustics engine keeps Manual over the budget and falls back", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    spatial::WaveFieldBudget budget;
    budget.maxCellUpdates = 1000;
    spatial::WaveAcousticsEngine engine (budget);
    const auto plan = engine.plan (scene, irLengthSeconds, manual (200.0), hostRate);
    CHECK_FALSE (plan.proceeds);
    CHECK (plan.report.outcome == spatial::WaveAcousticsOutcome::overBudget);
    CHECK (plan.report.crossoverHz == 200.0);
    REQUIRE (plan.report.estimate.has_value());
    CHECK (plan.report.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
    const auto result = engine.makeImpulseResponse (scene, geometricIr (scene), irLengthSeconds, manual (200.0));
    CHECK (result.report.outcome == spatial::WaveAcousticsOutcome::overBudget);
    CHECK_FALSE (result.response.accepted);
    CHECK (engine.cache().size() == 0);

    budget = {};
    budget.maxMemoryBytes = 1;
    spatial::WaveAcousticsEngine memoryLimited (budget);
    const auto overMemory = memoryLimited.plan (scene, irLengthSeconds, manual (200.0), hostRate);
    CHECK (overMemory.report.outcome == spatial::WaveAcousticsOutcome::overBudget);
    REQUIRE (overMemory.report.estimate.has_value());
    CHECK (overMemory.report.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);
}

TEST_CASE ("Wave acoustics engine lifts the limit of the cell updates only when allowed", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    spatial::WaveFieldBudget budget;
    budget.maxCellUpdates = 1000;
    spatial::WaveAcousticsEngine engine (budget);

    // The report carries the budget it was checked against.
    const auto limited = engine.plan (scene, irLengthSeconds, manual (200.0), hostRate);
    CHECK (limited.report.budget.maxCellUpdates == 1000);
    CHECK (limited.report.budget.maxMemoryBytes == budget.maxMemoryBytes);
    CHECK (limited.report.outcome == spatial::WaveAcousticsOutcome::overBudget);

    // Manual over the cell updates: computed with the limit lifted, the
    // memory limit kept.
    auto lifted = manual (200.0);
    lifted.allowOverBudget = true;
    const auto plan = engine.plan (scene, irLengthSeconds, lifted, hostRate);
    REQUIRE (plan.proceeds);
    CHECK (plan.report.budget.maxCellUpdates == spatial::WaveFieldBudget::unlimited().maxCellUpdates);
    CHECK (plan.report.budget.maxMemoryBytes == budget.maxMemoryBytes);
    CHECK (plan.waveSettings.budget.maxCellUpdates == spatial::WaveFieldBudget::unlimited().maxCellUpdates);
    CHECK (plan.waveSettings.budget.maxMemoryBytes == budget.maxMemoryBytes);
    REQUIRE (plan.report.estimate.has_value());
    CHECK (plan.report.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
    CHECK (plan.report.estimate->cellUpdates > 1000);

    // The memory limit is never lifted.
    budget = {};
    budget.maxMemoryBytes = 1;
    spatial::WaveAcousticsEngine memoryLimited (budget);
    const auto overMemory = memoryLimited.plan (scene, irLengthSeconds, lifted, hostRate);
    CHECK_FALSE (overMemory.proceeds);
    CHECK (overMemory.report.outcome == spatial::WaveAcousticsOutcome::overBudget);
    REQUIRE (overMemory.report.estimate.has_value());
    CHECK (overMemory.report.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);

    // Auto with the limit lifted lowers for the memory only: over the cell
    // updates it keeps its estimate.
    const auto estimate = spatial::estimateCrossoverFrequency (scene.room, scene.medium);
    auto automaticLifted = automatic();
    automaticLifted.allowOverBudget = true;
    budget = {};
    budget.maxCellUpdates = 1;
    spatial::WaveAcousticsEngine noUpdates (budget);
    const auto kept = noUpdates.plan (scene, irLengthSeconds, automaticLifted, hostRate);
    REQUIRE (kept.proceeds);
    CHECK (kept.report.crossoverHz == estimate.crossoverHz);
    CHECK (kept.report.loweredSteps == 0);
}

TEST_CASE ("Wave acoustics engine Auto lowers the crossover within the budget", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    const auto estimate = spatial::estimateCrossoverFrequency (scene.room, scene.medium);

    spatial::WaveAcousticsEngine unlimited;
    const auto plan = unlimited.plan (scene, irLengthSeconds, automatic(), hostRate);
    REQUIRE (plan.proceeds);
    REQUIRE (plan.report.automatic.has_value());
    CHECK (plan.report.requestedCrossoverHz == estimate.crossoverHz);

    // A budget of the cost of 80 Hz lowers it to 80 Hz at most.
    auto at80 = plan.waveSettings;
    at80.maximumFrequencyHz = 160.0;
    const auto request = spatial::makeWaveFieldRequest (scene, at80);
    REQUIRE (request.has_value());
    const auto cost = spatial::estimateWaveField (*request);
    REQUIRE (cost.has_value());
    spatial::WaveFieldBudget budget;
    budget.maxCellUpdates = cost->cellUpdates;
    spatial::WaveAcousticsEngine limited (budget);
    const auto lowered = limited.plan (scene, irLengthSeconds, automatic(), hostRate);
    const auto choice = spatial::fitCrossoverToBudget (scene, lowered.waveSettings, estimate.crossoverHz);
    REQUIRE (lowered.proceeds);
    CHECK (lowered.report.crossoverHz == choice.crossoverHz);
    CHECK (lowered.report.loweredSteps == choice.loweredSteps);
    CHECK (lowered.report.crossoverHz < estimate.crossoverHz);
    CHECK (lowered.waveSettings.maximumFrequencyHz == spatial::defaultWaveMaximumFrequency (choice.crossoverHz));

    budget.maxCellUpdates = 1;
    spatial::WaveAcousticsEngine none (budget);
    const auto nothing = none.plan (scene, irLengthSeconds, automatic(), hostRate);
    CHECK_FALSE (nothing.proceeds);
    CHECK (nothing.report.outcome == spatial::WaveAcousticsOutcome::noCrossoverFits);
    CHECK (nothing.report.crossoverHz == 80.0);
}

TEST_CASE ("Wave acoustics engine reports a scene it cannot compute", "[wave-acoustics]")
{
    auto scene = smallRoom();
    // Outside the room: the position constraints refuse it.
    scene.source.positionM = { 10.0, 0.7, 1.2 };
    spatial::WaveAcousticsEngine engine;
    CHECK (engine.plan (scene, irLengthSeconds, manual (200.0), hostRate).report.outcome == spatial::WaveAcousticsOutcome::notComputable);
    CHECK (engine.plan (scene, irLengthSeconds, automatic(), hostRate).report.outcome == spatial::WaveAcousticsOutcome::notComputable);
}

TEST_CASE ("Wave acoustics engine stops before or during the simulation and keeps nothing", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    const auto geometric = geometricIr (scene);
    spatial::WaveAcousticsEngine engine;
    const auto plan = engine.plan (scene, irLengthSeconds, manual (100.0), hostRate);
    REQUIRE (plan.proceeds);

    auto steps = 0;
    const auto refused = engine.simulate (
        scene, plan, [] { return false; },
        [&] {
            ++steps;
            return true;
        });
    CHECK (refused.stopped);
    CHECK (steps == 0);
    CHECK (spatial::WaveAcousticsEngine::combine (plan, geometric, refused).report.outcome == spatial::WaveAcousticsOutcome::stopped);

    const auto stopped = engine.simulate (scene, plan, {}, [&] { return ++steps < 10; });
    CHECK (stopped.stopped);
    CHECK_FALSE (stopped.wave.response.accepted);
    CHECK (spatial::WaveAcousticsEngine::combine (plan, geometric, stopped).report.outcome == spatial::WaveAcousticsOutcome::stopped);
    CHECK (engine.cache().size() == 0);
}

TEST_CASE ("Wave acoustics engine falls back when the low band is not finite or does not fit", "[wave-acoustics]")
{
    const auto scene = smallRoom();
    const auto geometric = geometricIr (scene);
    spatial::WaveAcousticsEngine engine;
    const auto plan = engine.plan (scene, irLengthSeconds, manual (100.0), hostRate);
    auto low = engine.simulate (scene, plan);
    REQUIRE (low.wave.response.accepted);

    SECTION ("NaN in the low band")
    {
        // The combination makes the low band at the host's rate from the
        // internal signals (makeHybridLowInput).
        auto& signal = low.wave.response.internalSignals[spatial::channelIndex (spatial::IrChannel::mono)];
        REQUIRE (signal.size() > 100);
        signal[signal.size() / 2] = std::numeric_limits<double>::quiet_NaN();
        const auto result = spatial::WaveAcousticsEngine::combine (plan, geometric, low);
        CHECK (result.report.outcome == spatial::WaveAcousticsOutcome::notFinite);
        CHECK_FALSE (result.response.accepted);
    }
    SECTION ("a geometric IR of another length")
    {
        const auto result = spatial::WaveAcousticsEngine::combine (plan, geometricIr (scene, hostRate, 0.3), low);
        CHECK (result.report.outcome == spatial::WaveAcousticsOutcome::hybridFailed);
        CHECK (result.report.hybridStatus == spatial::HybridIrStatus::timeFrameMismatch);
        CHECK_FALSE (result.response.accepted);
    }
    SECTION ("a low band that was not made")
    {
        low.wave.response = {};
        CHECK (spatial::WaveAcousticsEngine::combine (plan, geometric, low).report.outcome == spatial::WaveAcousticsOutcome::waveFailed);
        low.threadsUnavailable = true;
        CHECK (spatial::WaveAcousticsEngine::combine (plan, geometric, low).report.outcome == spatial::WaveAcousticsOutcome::threadsUnavailable);
    }
}
