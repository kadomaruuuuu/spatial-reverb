// Tests of the low-frequency wave simulation in the plug-in (LF-Step 6;
// docs/wave-acoustics-validation.md 8, docs/threading-model.md): the IR with
// the low band off and on against the core, the cancellation and the cache,
// the drag requests, the budget, the turn shared by the instances
// (WaveSimulationGate), shutdown, the offline wait and real-time processing
// during a simulation, the state, and the header's texts.
//
// The simulations run on a small room (3.1 x 2.4 x 2.2 m) with a 0.25 s IR
// at an 80 Hz crossover (f_max 160 Hz), so that each takes a fraction of a
// second in the release build.

#include "AudioThread.h"
#include "PluginProcessor.h"
#include "SimulationManager.h"
#include "SpaceState.h"
#include "StatusDescription.h"
#include "TestTimeLimits.h"
#include "WaveDisplay.h"
#include "WaveSimulationGate.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/HybridIrCombiner.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <system_error>
#include <thread>
#include <vector>

using spatial::CrossoverMode;
using spatial::WaveAcousticsOutcome;
using spatial::plugin::AudioSpec;
using spatial::plugin::ConvolutionEngine;
using spatial::plugin::RayTracingPool;
using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;
using spatial::plugin::WaveAudition;
using spatial::plugin::WaveSimulationGate;
using Stage = SimulationManager::Stage;
using WaitResult = SimulationManager::WaitResult;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace
{

constexpr AudioSpec spec48k { 48000.0, 256, 2 };
constexpr double lowCrossoverHz = 80.0;

// The small room at Draft quality, the speaker playback, the low band off.
SimulationSettings smallRoom()
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("plasterboard"));
    settings.scene = spatial::applyPositionConstraints (
        spatial::SimulationScene { spatial::RoomModel ({ 3.1, 2.4, 2.2 }, materials), settings.scene.source, settings.scene.listener, settings.scene.medium });
    settings.scene.source.positionM = { 0.8, 0.7, 1.2 };
    settings.scene.listener.positionM = { 2.2, 1.5, 1.2 };
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.25;
    settings.playback = spatial::PlaybackMode::speakers;
    return settings;
}

SimulationSettings withLowBand (SimulationSettings settings, double crossoverHz = lowCrossoverHz)
{
    settings.waveAcoustics.enabled = true;
    settings.waveAcoustics.crossoverMode = CrossoverMode::manual;
    settings.waveAcoustics.crossoverHz = crossoverHz;
    return settings;
}

SimulationSettings movedListener (SimulationSettings settings)
{
    settings.scene.listener.positionM.x -= 0.3;
    return settings;
}

std::shared_ptr<RayTracingPool> testPool()
{
    static const auto pool = std::make_shared<RayTracingPool> (4u);
    return pool;
}

SimulationManager::Options testOptions()
{
    SimulationManager::Options options;
    options.timeouts.stage = spatial::test::generousLimit;
    options.timeouts.convolverPreparation = spatial::test::generousLimit;
    options.pool = testPool();
    options.assertOnDesignErrors = false;
    // Each test has its own turns, so that tests that run at once in one
    // process (they do not here, but the gate is process-wide) do not wait
    // for each other.
    options.waveGate = std::make_shared<WaveSimulationGate>();
    options.waveThreadCount = 2;
    return options;
}

// The IRs a manager offered, by generation.
struct Captured
{
    std::mutex mutex;
    std::map<std::uint64_t, spatial::ImpulseResponse> responses;

    std::function<void (const spatial::ImpulseResponse&, std::uint64_t)> hook()
    {
        return [this] (const spatial::ImpulseResponse& response, std::uint64_t generation) {
            const std::scoped_lock lock (mutex);
            responses.insert_or_assign (generation, response);
        };
    }

    std::optional<spatial::ImpulseResponse> of (std::uint64_t generation)
    {
        const std::scoped_lock lock (mutex);
        const auto found = responses.find (generation);
        if (found == responses.end())
            return std::nullopt;
        return found->second;
    }

    std::vector<std::uint64_t> generations()
    {
        const std::scoped_lock lock (mutex);
        std::vector<std::uint64_t> result;
        for (const auto& entry : responses)
            result.push_back (entry.first);
        return result;
    }
};

struct Setup
{
    explicit Setup (SimulationManager::Options options = testOptions())
        : manager (engine, withHook (std::move (options)))
    {
        engine.prepare (spec48k.sampleRateHz, spec48k.maximumBlockSize, spec48k.numChannels);
    }

    SimulationManager::Options withHook (SimulationManager::Options options)
    {
        options.impulseResponseHook = captured.hook();
        return options;
    }

    Captured captured;
    ConvolutionEngine engine;
    SimulationManager manager;
};

double secondsSince (Clock::time_point start)
{
    return std::chrono::duration<double> (Clock::now() - start).count();
}

template <typename Condition>
bool eventually (Condition condition, std::chrono::milliseconds limit = 20'000ms * spatial::test::timeLimitScale)
{
    const auto end = Clock::now() + limit;
    while (! condition())
    {
        if (Clock::now() > end)
            return false;
        std::this_thread::sleep_for (1ms);
    }
    return true;
}

// The geometric IR of the settings on one thread (traceRays, every group in
// order).
spatial::ImpulseResponse geometricOf (const SimulationSettings& settings, double rateHz = spec48k.sampleRateHz)
{
    const auto rayTracing = spatial::plugin::makeRayTracingSettings (settings);
    const auto traced = spatial::traceRays (settings.scene, rayTracing);
    const spatial::RayTracer tracer (settings.scene, rayTracing);
    spatial::ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = rateHz;
    irSettings.playback = settings.playback;
    auto response = spatial::generateImpulseResponse (settings.scene, tracer.settings(), traced.histogram, irSettings);
    REQUIRE (response.accepted);
    return response;
}

// The hybrid IR of the settings from the core's parts, as the CLI makes it
// with --crossover HZ (f_max = 2 f_c, 8 points, the IR's length, one thread).
spatial::ImpulseResponse hybridOf (const SimulationSettings& settings, double crossoverHz, double rateHz = spec48k.sampleRateHz)
{
    const auto geometric = geometricOf (settings, rateHz);
    spatial::WaveImpulseResponseSettings waveSettings;
    waveSettings.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (crossoverHz);
    waveSettings.lengthSeconds = settings.irLengthSeconds;
    waveSettings.sampleRateHz = rateHz;
    const auto wave = spatial::generateWaveImpulseResponse (settings.scene, waveSettings);
    REQUIRE (wave.accepted);
    auto hybrid = spatial::combineHybridImpulseResponse (geometric, wave, crossoverHz);
    REQUIRE (hybrid.accepted());
    return hybrid.response;
}

// Exactly the same value (the warnings forbid == on floating point).
bool same (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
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
        CAPTURE (channel);
        CHECK (sameBits (a.direct[channel], b.direct[channel]));
        CHECK (sameBits (a.early[channel], b.early[channel]));
        CHECK (sameBits (a.late[channel], b.late[channel]));
    }
}

void requireReady (Setup& setup)
{
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (setup.manager.offeredGeneration() == setup.manager.latestRequestedGeneration());
}

} // namespace

TEST_CASE ("Wave plugin: the default thread count is half the cores, from 1 to 8", "[plugin][wave]")
{
    const auto count = SimulationManager::defaultWaveThreadCount();
    CHECK (count >= 1);
    CHECK (count <= 8);
    const auto cores = static_cast<std::size_t> (std::thread::hardware_concurrency());
    CHECK (count == std::clamp<std::size_t> (cores / 2, 1, 8));
    Setup setup;
    CHECK (setup.manager.waveThreadCount() == 2);
}

TEST_CASE ("Wave plugin: with the low band off the IR is the geometric one to the bit", "[plugin][wave]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = smallRoom();
    manager.setSettings (settings);
    requireReady (setup);
    const auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, geometricOf (settings));
    CHECK (manager.waveSimulationCount() == 0);
    CHECK_FALSE (manager.offeredWaveReport().has_value());
    CHECK (same (manager.lastTimings().waveSimulationSeconds, 0.0));
}

TEST_CASE ("Wave plugin: with the low band on the IR is the core's hybrid IR to the bit, and changes that keep it use the cache",
           "[plugin][wave]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);

    const auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (settings, lowCrossoverHz));
    CHECK (manager.waveSimulationCount() == 1);
    auto report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::combined);
    CHECK (same (report->crossoverHz, lowCrossoverHz));
    CHECK (same (report->maximumFrequencyHz, 2.0 * lowCrossoverHz));
    CHECK (report->threadCount == 2);
    CHECK_FALSE (report->fromCache);
    CHECK (report->grid.cellCount > 0);
    const auto timings = manager.lastTimings();
    CHECK (timings.waveSimulationSeconds > 0.0);
    CHECK (timings.waveSimulationSeconds < timings.totalSeconds);
    // The analysis is of the hybrid IR.
    REQUIRE (eventually ([&] {
        const auto analysis = manager.latestAnalysis();
        return analysis != nullptr && analysis->generation == manager.offeredGeneration();
    }));

    SECTION ("the quality")
    {
        auto changed = settings;
        changed.customRayCount = 2048u;
        manager.setSettings (changed);
        requireReady (setup);
        CHECK (manager.rayTracingCount() == 2);
    }
    SECTION ("the playback mode")
    {
        auto changed = settings;
        changed.playback = spatial::PlaybackMode::headphones;
        manager.setSettings (changed);
        requireReady (setup);
        CHECK (manager.rayTracingCount() == 1);
    }
    SECTION ("the sample rate")
    {
        const AudioSpec spec44k { 44100.0, 256, 2 };
        setup.engine.prepare (spec44k.sampleRateHz, spec44k.maximumBlockSize, spec44k.numChannels);
        manager.setAudioSpec (spec44k);
        requireReady (setup);
        const auto atOtherRate = setup.captured.of (manager.offeredGeneration());
        REQUIRE (atOtherRate.has_value());
        checkSameResponse (*atOtherRate, hybridOf (settings, lowCrossoverHz, spec44k.sampleRateHz));
    }
    CHECK (manager.waveSimulationCount() == 1);
    CHECK (manager.builtSlotCount() == 2);
    report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::combined);
    CHECK (report->fromCache);

    // The same settings again: no slot.
    const auto slots = manager.builtSlotCount();
    manager.setSettings (*manager.offeredSettings());
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots);
}

TEST_CASE ("Wave plugin: turning the low band on or off, or another crossover, makes a new IR", "[plugin][wave]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (smallRoom());
    requireReady (setup);
    manager.setSettings (withLowBand (smallRoom()));
    requireReady (setup);
    CHECK (manager.builtSlotCount() == 2);
    CHECK (manager.rayTracingCount() == 1);
    // 85 Hz: the kept result of f_max 160 Hz is high enough for it
    // (minimumWaveMaximumFrequency: 1.78 x 85 = 151 Hz), so the cache gives
    // it; the IR is another one.
    manager.setSettings (withLowBand (smallRoom(), 85.0));
    requireReady (setup);
    CHECK (manager.builtSlotCount() == 3);
    CHECK (manager.waveSimulationCount() == 1);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (same (manager.offeredWaveReport()->crossoverHz, 85.0));
    CHECK (manager.offeredWaveReport()->fromCache);
    manager.setSettings (smallRoom());
    requireReady (setup);
    CHECK (manager.builtSlotCount() == 4);
    CHECK_FALSE (manager.offeredWaveReport().has_value());
    const auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, geometricOf (smallRoom()));
}

TEST_CASE ("Wave plugin: a scene change during the simulation stops it, and the previous IR keeps sounding", "[plugin][wave]")
{
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    std::atomic<SimulationManager*> observed { nullptr };
    std::mutex reportsMutex;
    // The progress reports per simulation (waveSimulationCount when made).
    std::map<int, int> reports;
    auto options = testOptions();
    options.waveProgressHook = [&] (double) {
        {
            const std::scoped_lock lock (reportsMutex);
            ++reports[observed.load()->waveSimulationCount()];
        }
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    observed.store (&manager);
    manager.setAudioSpec (spec48k);
    manager.setSettings (smallRoom());
    requireReady (setup);
    const auto previous = setup.engine.adoptedGeneration();

    const auto first = withLowBand (smallRoom());
    manager.setSettings (first);
    const auto firstGeneration = manager.latestRequestedGeneration();
    REQUIRE (eventually ([&] { return started.load(); }));
    CHECK (manager.stage() == Stage::waveSimulation);
    CHECK (setup.engine.adoptedGeneration() == previous);
    CHECK (setup.engine.runningSlotCount() >= 1);

    const auto second = withLowBand (movedListener (smallRoom()));
    manager.setSettings (second);
    release.store (true);
    requireReady (setup);

    CHECK (manager.waveSimulationCount() == 2);
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
    // The stopped request offered nothing.
    CHECK_FALSE (setup.captured.of (firstGeneration).has_value());
    CHECK (setup.captured.generations().size() == 2);
    REQUIRE (manager.offeredSettings().has_value());
    CHECK (spatial::plugin::sameScene (manager.offeredSettings()->scene, second.scene));
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    CHECK_FALSE (manager.offeredWaveReport()->fromCache);
    // Both bands of the offered IR are the new scene's.
    const auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (second, lowCrossoverHz));

    // The first run stopped before its next step: it reported once.
    {
        const std::scoped_lock lock (reportsMutex);
        CHECK (reports[1] == 1);
        CHECK (reports[2] > 1);
    }

    // The stopped scene is not in the cache: asking for it simulates again.
    manager.setSettings (first);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 3);
}

TEST_CASE ("Wave plugin: a request that keeps the low band lets the simulation finish into the cache", "[plugin][wave]")
{
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    auto options = testOptions();
    options.waveProgressHook = [&] (double) {
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    REQUIRE (eventually ([&] { return started.load(); }));

    // Another quality while the simulation runs.
    auto changed = settings;
    changed.customRayCount = 2048u;
    manager.setSettings (changed);
    release.store (true);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 1);
    CHECK (setup.captured.generations().size() == 1);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    CHECK (manager.offeredWaveReport()->fromCache);
}

TEST_CASE ("Wave plugin: the low band is simulated before the audio settings and waits in the cache", "[plugin][wave]")
{
    Setup setup;
    auto& manager = setup.manager;
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    REQUIRE (eventually ([&] { return manager.waveSimulationCount() == 1 && manager.stage() == Stage::idle; }));
    CHECK (manager.builtSlotCount() == 0);

    manager.setAudioSpec (spec48k);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 1);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->fromCache);
    const auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (settings, lowCrossoverHz));
}

TEST_CASE ("Wave plugin: a drag request computes no low band, and the request after the drag switches once", "[plugin][wave][drag]")
{
    const auto settings = withLowBand (smallRoom());
    const auto drag = SpatialReverbProcessor::dragRequestSettings (settings, spec48k.sampleRateHz);
    CHECK_FALSE (drag.waveAcoustics.enabled);
    CHECK_FALSE (spatial::plugin::sameImpulseResponseInputs (drag, settings));

    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (drag, SimulationManager::RequestKind::drag);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 0);
    CHECK (manager.builtSlotCount() == 1);
    CHECK_FALSE (manager.offeredWaveReport().has_value());

    manager.setSettings (settings);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 1);
    CHECK (manager.builtSlotCount() == 2);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
}

TEST_CASE ("Wave plugin: over the budget Manual plays the geometric IR, and Auto lowers the crossover", "[plugin][wave]")
{
    const auto base = smallRoom();
    SECTION ("Manual")
    {
        auto options = testOptions();
        options.waveBudget.maxCellUpdates = 1;
        Setup setup (std::move (options));
        setup.manager.setAudioSpec (spec48k);
        setup.manager.setSettings (withLowBand (base, 200.0));
        requireReady (setup);
        const auto report = setup.manager.offeredWaveReport();
        REQUIRE (report.has_value());
        CHECK (report->outcome == WaveAcousticsOutcome::overBudget);
        CHECK (same (report->crossoverHz, 200.0));
        REQUIRE (report->estimate.has_value());
        CHECK (report->estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
        CHECK (setup.manager.waveSimulationCount() == 0);
        CHECK (setup.manager.status() == SimulationManager::Status::ready);
        const auto offered = setup.captured.of (setup.manager.offeredGeneration());
        REQUIRE (offered.has_value());
        checkSameResponse (*offered, geometricOf (base));
    }
    SECTION ("Auto within the cost of 80 Hz")
    {
        spatial::WaveImpulseResponseSettings at80;
        at80.maximumFrequencyHz = 160.0;
        at80.lengthSeconds = base.irLengthSeconds;
        const auto request = spatial::makeWaveFieldRequest (base.scene, at80);
        REQUIRE (request.has_value());
        const auto cost = spatial::estimateWaveField (*request);
        REQUIRE (cost.has_value());

        auto options = testOptions();
        options.waveBudget.maxCellUpdates = cost->cellUpdates;
        Setup setup (std::move (options));
        setup.manager.setAudioSpec (spec48k);
        auto settings = base;
        settings.waveAcoustics.enabled = true;
        settings.waveAcoustics.crossoverMode = CrossoverMode::automatic;
        setup.manager.setSettings (settings);
        requireReady (setup);
        const auto report = setup.manager.offeredWaveReport();
        REQUIRE (report.has_value());
        CHECK (report->outcome == WaveAcousticsOutcome::combined);
        CHECK (report->crossoverMode == CrossoverMode::automatic);
        REQUIRE (report->automatic.has_value());
        CHECK (report->loweredSteps > 0);
        CHECK (report->crossoverHz < report->requestedCrossoverHz);
        CHECK (report->crossoverHz >= 80.0);
        CHECK (setup.manager.waveSimulationCount() == 1);
    }
    SECTION ("Auto with no crossover within the budget")
    {
        auto options = testOptions();
        options.waveBudget.maxCellUpdates = 1;
        Setup setup (std::move (options));
        setup.manager.setAudioSpec (spec48k);
        auto settings = base;
        settings.waveAcoustics.enabled = true;
        settings.waveAcoustics.crossoverMode = CrossoverMode::automatic;
        setup.manager.setSettings (settings);
        requireReady (setup);
        const auto report = setup.manager.offeredWaveReport();
        REQUIRE (report.has_value());
        CHECK (report->outcome == WaveAcousticsOutcome::noCrossoverFits);
        CHECK (setup.manager.waveSimulationCount() == 0);
        const auto offered = setup.captured.of (setup.manager.offeredGeneration());
        REQUIRE (offered.has_value());
        checkSameResponse (*offered, geometricOf (base));
    }
}

// The simulation's worker threads cannot be made: the core throws
// std::system_error out of the simulation (FdtdParallelSolver). A stage hook
// that throws it once its turn is given takes the same way out of
// generateCachedWaveImpulseResponse, which no test can make std::thread do.
TEST_CASE ("Wave plugin: without the simulation's threads the IR is geometric, and the same request tries again", "[plugin][wave]")
{
    auto options = testOptions();
    std::atomic<int> refusals { 1 };
    options.stageHook = [&] (SimulationManager::Stage stage, const SimulationManager::StageContext&) {
        if (stage == SimulationManager::Stage::waveSimulation && refusals.fetch_sub (1) > 0)
            throw std::system_error (std::make_error_code (std::errc::resource_unavailable_try_again), "test: no thread");
        return true;
    };
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);
    auto report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::threadsUnavailable);
    CHECK (manager.status() == SimulationManager::Status::ready);
    auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, geometricOf (settings));
    CHECK (manager.waveSimulationCount() == 1);

    // The same settings again: not "the same IR", the low band is tried
    // again and its IR replaces the geometric one (its simulation also shows
    // that the failed one gave its turn back).
    const auto slots = manager.builtSlotCount();
    manager.setSettings (settings);
    requireReady (setup);
    CHECK (manager.builtSlotCount() == slots + 1);
    CHECK (manager.waveSimulationCount() == 2);
    report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::combined);
    offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (settings, lowCrossoverHz));

    // And now it is the same IR: no slot.
    manager.setSettings (settings);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots + 1);
    CHECK (manager.waveSimulationCount() == 2);
}

TEST_CASE ("Wave plugin: Cancel during the simulation offers the geometric IR, and those inputs wait for Recalculate", "[plugin][wave][cancel]")
{
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    auto options = testOptions();
    options.waveProgressHook = [&] (double) {
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    REQUIRE (eventually ([&] { return started.load(); }));
    CHECK (manager.stage() == Stage::waveSimulation);
    const auto generation = manager.latestRequestedGeneration();

    manager.cancelWaveSimulation();
    CHECK (manager.waveCancelledFor (settings));
    release.store (true);
    requireReady (setup);

    // The same request goes on with the geometric IR.
    CHECK (manager.offeredGeneration() == generation);
    auto report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::cancelled);
    CHECK (same (report->crossoverHz, lowCrossoverHz));
    auto offered = setup.captured.of (generation);
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, geometricOf (settings));
    CHECK (manager.waveSimulationCount() == 1);

    // Another scene computes its low band; coming back to the cancelled one
    // does not, nor does a change that keeps its low band (the quality).
    manager.setSettings (withLowBand (movedListener (smallRoom())));
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 2);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    auto otherQuality = settings;
    otherQuality.quality = spatial::SimulationQuality::normal;
    manager.setSettings (otherQuality);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 2);
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::cancelled);
    manager.setSettings (settings);
    requireReady (setup);
    CHECK (manager.waveSimulationCount() == 2);
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::cancelled);

    // Recalculate computes it (the cancelled run left nothing in the cache),
    // although the IR offered last has the same inputs; then it is the same
    // IR again (no slot).
    const auto slots = manager.builtSlotCount();
    manager.recalculateWave();
    requireReady (setup);
    CHECK_FALSE (manager.waveCancelledFor (settings));
    CHECK (manager.waveSimulationCount() == 3);
    CHECK (manager.builtSlotCount() == slots + 1);
    report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::combined);
    offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (settings, lowCrossoverHz));
    manager.setSettings (settings);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots + 1);
    manager.recalculateWave();
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots + 1);
    CHECK (manager.waveSimulationCount() == 3);
}

TEST_CASE ("Wave plugin: Cancel while waiting for the turn leaves the queue, and does nothing without a low band", "[plugin][wave][cancel]")
{
    const auto gate = std::make_shared<WaveSimulationGate>();
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    auto optionsA = testOptions();
    optionsA.waveGate = gate;
    optionsA.waveProgressHook = [&] (double) {
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup a (std::move (optionsA));
    a.manager.setAudioSpec (spec48k);
    a.manager.setSettings (withLowBand (smallRoom()));
    REQUIRE (eventually ([&] { return started.load(); }));

    auto optionsB = testOptions();
    optionsB.waveGate = gate;
    Setup b (std::move (optionsB));
    b.manager.setAudioSpec (spec48k);
    const auto waiting = withLowBand (movedListener (smallRoom()));
    b.manager.setSettings (waiting);
    REQUIRE (eventually ([&] { return b.manager.stage() == Stage::waitingForWaveSimulation && gate->queued() == 2; }));

    b.manager.cancelWaveSimulation();
    requireReady (b);
    CHECK (gate->queued() == 1);
    CHECK (b.manager.waveSimulationCount() == 0);
    REQUIRE (b.manager.offeredWaveReport().has_value());
    CHECK (b.manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::cancelled);
    auto offered = b.captured.of (b.manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, geometricOf (waiting));
    CHECK (a.manager.stage() == Stage::waveSimulation);

    release.store (true);
    requireReady (a);
    CHECK (a.manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);

    // Idle, or computing without a low band: nothing to cancel, nothing
    // marked.
    Setup c;
    c.manager.setAudioSpec (spec48k);
    c.manager.setSettings (smallRoom());
    requireReady (c);
    c.manager.cancelWaveSimulation();
    CHECK_FALSE (c.manager.waveCancelledFor (withLowBand (smallRoom())));
    c.manager.setSettings (withLowBand (smallRoom()));
    requireReady (c);
    CHECK (c.manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
}

TEST_CASE ("Wave plugin: a newer request after Cancel is computed first and finds the cancel", "[plugin][wave][cancel]")
{
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    auto options = testOptions();
    options.waveProgressHook = [&] (double) {
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    REQUIRE (eventually ([&] { return started.load(); }));
    const auto cancelledGeneration = manager.latestRequestedGeneration();
    manager.cancelWaveSimulation();
    // A request that keeps the low band (another quality), before the run
    // sees the cancel.
    auto otherQuality = settings;
    otherQuality.quality = spatial::SimulationQuality::normal;
    manager.setSettings (otherQuality);
    release.store (true);
    requireReady (setup);
    CHECK_FALSE (setup.captured.of (cancelledGeneration).has_value());
    REQUIRE (manager.offeredWaveReport().has_value());
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::cancelled);
    CHECK (manager.waveSimulationCount() == 1);
}

TEST_CASE ("Wave plugin: the low band's display comes with the analysis, from the IRs offered", "[plugin][wave][display]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    CHECK (manager.latestWaveDisplay() == nullptr);

    // Off: no display.
    manager.setSettings (smallRoom());
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.analysisCount() == 1 && manager.stage() == Stage::idle; }));
    CHECK (manager.latestWaveDisplay() == nullptr);
    CHECK (manager.waveDisplayCount() == 0);

    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 1 && manager.stage() == Stage::idle; }));
    const auto display = manager.latestWaveDisplay();
    REQUIRE (display != nullptr);
    CHECK (display->generation == manager.offeredGeneration());
    CHECK (display->report.outcome == WaveAcousticsOutcome::combined);
    CHECK (same (display->sampleRateHz, spec48k.sampleRateHz));
    CHECK (display->numChannels == 2);
    CHECK (same (display->highHz, 2.0 * lowCrossoverHz));
    CHECK (display->frequenciesHz.size() == spatial::plugin::waveSpectrumPointCount);
    CHECK (same (display->frequenciesHz.front(), spatial::plugin::waveDisplayLowHz));
    CHECK (same (display->frequenciesHz.back(), 2.0 * lowCrossoverHz));
    CHECK (display->geometricDb.size() == display->frequenciesHz.size());
    CHECK (display->waveDb.size() == display->frequenciesHz.size());
    CHECK (display->hybridDb.size() == display->frequenciesHz.size());
    CHECK (display->simulationSeconds > 0.0);

    // The spectra are those of the IRs: the hybrid one offered, the
    // geometric and the low-frequency ones it was made from.
    const auto hybrid = setup.captured.of (manager.offeredGeneration());
    REQUIRE (hybrid.has_value());
    const auto levelsOf = [&] (std::span<const float> signal) {
        return spatial::plugin::levelsAtFrequencies (spatial::levelSpectrum (signal, spec48k.sampleRateHz, display->highHz * 1.1),
                                                     display->frequenciesHz);
    };
    CHECK (display->hybridDb == levelsOf (spatial::combineParts (*hybrid, spatial::IrChannel::mono, false)));
    CHECK (display->geometricDb == levelsOf (spatial::combineParts (geometricOf (settings), spatial::IrChannel::mono, false)));
    spatial::WaveImpulseResponseSettings waveSettings;
    waveSettings.maximumFrequencyHz = 2.0 * lowCrossoverHz;
    waveSettings.lengthSeconds = settings.irLengthSeconds;
    waveSettings.sampleRateHz = spec48k.sampleRateHz;
    const auto wave = spatial::generateWaveImpulseResponse (settings.scene, waveSettings);
    REQUIRE (wave.accepted);
    const auto& mono = wave.channels[spatial::channelIndex (spatial::IrChannel::mono)];
    CHECK (display->waveDb == levelsOf (mono));
    // The Wet channels of a stereo output, as the CLI's --wave-ir writes.
    REQUIRE (display->waveChannels.size() == 2);
    CHECK (sameBits (display->waveChannels[0], wave.channels[spatial::channelIndex (spatial::IrChannel::left)]));
    CHECK (sameBits (display->waveChannels[1], wave.channels[spatial::channelIndex (spatial::IrChannel::right)]));
    CHECK (display->hasWave);
    CHECK (same (display->band.lowerHz, wave.band.lowerHz));
    CHECK (same (display->band.flatUpperHz, wave.band.flatUpperHz));
    CHECK (same (display->internalSampleRateHz, wave.internalSampleRateHz));

    // The mode list: the rigid box's modes and the peaks of the low band, up
    // to f_c.
    CHECK (same (display->modeListHighHz, lowCrossoverHz));
    const auto theory = spatial::continuousRoomModes (settings.scene.room.dimensions(), settings.scene.medium.speedOfSound(), lowCrossoverHz,
                                                      spatial::plugin::maxModeRows);
    CHECK (display->theory.totalCount == theory.totalCount);
    REQUIRE (display->theory.modes.size() == theory.modes.size());
    for (std::size_t index = 0; index < theory.modes.size(); ++index)
        CHECK (display->theory.modes[index].order == theory.modes[index].order);
    CHECK (display->hasPeaks);
    const auto peaks = spatial::findProminentPeaks (spatial::levelSpectrum (mono, spec48k.sampleRateHz, 1.1 * lowCrossoverHz),
                                                    spatial::plugin::waveDisplayLowHz, lowCrossoverHz);
    CHECK (display->peakCount == peaks.size());
    REQUIRE (display->peaks.size() == peaks.size());
    for (std::size_t index = 0; index < peaks.size(); ++index)
        CHECK (same (display->peaks[index].frequencyHz, peaks[index].frequencyHz));

    // A mono output: the mono channel. Another sample rate makes another IR
    // and its display (from the cache).
    const AudioSpec mono44k { 44100.0, 256, 1 };
    setup.engine.prepare (mono44k.sampleRateHz, mono44k.maximumBlockSize, mono44k.numChannels);
    manager.setAudioSpec (mono44k);
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 2 && manager.stage() == Stage::idle; }));
    const auto monoDisplay = manager.latestWaveDisplay();
    REQUIRE (monoDisplay != nullptr);
    CHECK (monoDisplay->numChannels == 1);
    CHECK (monoDisplay->report.fromCache);
    REQUIRE (monoDisplay->waveChannels.size() == 1);
    waveSettings.sampleRateHz = 44100.0;
    const auto wave44 = spatial::generateWaveImpulseResponse (settings.scene, waveSettings);
    REQUIRE (wave44.accepted);
    CHECK (sameBits (monoDisplay->waveChannels[0], wave44.channels[spatial::channelIndex (spatial::IrChannel::mono)]));
}

TEST_CASE ("Wave plugin: without a low band the display has the geometric spectrum and the theory only", "[plugin][wave][display]")
{
    auto options = testOptions();
    options.waveBudget.maxCellUpdates = 1000;
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 1 && manager.stage() == Stage::idle; }));
    const auto display = manager.latestWaveDisplay();
    REQUIRE (display != nullptr);
    CHECK (display->report.outcome == WaveAcousticsOutcome::overBudget);
    REQUIRE (display->report.estimate.has_value());
    CHECK (display->report.estimate->sampleRateHz > 0.0);
    CHECK (display->report.budget.maxCellUpdates == 1000);
    CHECK (same (display->highHz, 2.0 * lowCrossoverHz));
    CHECK (display->geometricDb.size() == spatial::plugin::waveSpectrumPointCount);
    CHECK (display->waveDb.empty());
    CHECK (display->hybridDb.empty());
    CHECK_FALSE (display->hasWave);
    CHECK_FALSE (display->hasPeaks);
    CHECK (display->peaks.empty());
    CHECK (display->waveChannels.empty());
    CHECK (display->theory.totalCount > 0);
    CHECK (manager.waveSimulationCount() == 0);
}

// ---- The audition (LF-Step 7b, docs/hybrid-ir-design.md 9) ----

namespace
{
// The low-frequency IR of the settings at f_max = 2 f_c, as hybridOf.
spatial::WaveImpulseResponse waveOf (const SimulationSettings& settings, double crossoverHz, double rateHz = spec48k.sampleRateHz)
{
    spatial::WaveImpulseResponseSettings waveSettings;
    waveSettings.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (crossoverHz);
    waveSettings.lengthSeconds = settings.irLengthSeconds;
    waveSettings.sampleRateHz = rateHz;
    auto wave = spatial::generateWaveImpulseResponse (settings.scene, waveSettings);
    REQUIRE (wave.accepted);
    return wave;
}

SimulationSettings withAudition (SimulationSettings settings, WaveAudition audition)
{
    settings.audition = audition;
    return settings;
}

const char* nameOf (WaveAudition audition)
{
    switch (audition)
    {
        case WaveAudition::hybrid:
            return "hybrid";
        case WaveAudition::geometricOnly:
            return "geometric only";
        case WaveAudition::waveOnly:
            return "wave only";
    }
    return "?";
}
} // namespace

TEST_CASE ("Wave plugin: the audition offers the hybrid, the geometric or the low-frequency IR, from the same ray tracing and simulation",
           "[plugin][wave][audition]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    CHECK (settings.audition == WaveAudition::hybrid);
    manager.setSettings (settings);
    requireReady (setup);
    CHECK (manager.offeredAudition() == WaveAudition::hybrid);

    const auto geometric = geometricOf (settings);
    const auto hybrid = hybridOf (settings, lowCrossoverHz);
    const auto alone = spatial::makeWaveOnlyImpulseResponse (geometric, waveOf (settings, lowCrossoverHz));
    REQUIRE (alone.accepted);
    {
        const auto offered = setup.captured.of (manager.offeredGeneration());
        REQUIRE (offered.has_value());
        checkSameResponse (*offered, hybrid);
    }

    // Each switch is a new IR (a slot, through the engine's cross-fade),
    // with neither a new ray tracing nor a new simulation.
    auto slots = manager.builtSlotCount();
    for (const auto audition : { WaveAudition::geometricOnly, WaveAudition::waveOnly, WaveAudition::hybrid, WaveAudition::waveOnly })
    {
        CAPTURE (nameOf (audition));
        manager.setSettings (withAudition (settings, audition));
        requireReady (setup);
        CHECK (manager.builtSlotCount() == ++slots);
        CHECK (manager.offeredAudition() == audition);
        const auto report = manager.offeredWaveReport();
        REQUIRE (report.has_value());
        CHECK (report->outcome == WaveAcousticsOutcome::combined);
        const auto offered = setup.captured.of (manager.offeredGeneration());
        REQUIRE (offered.has_value());
        // The geometric IR alone is the IR with the low band off.
        checkSameResponse (*offered, audition == WaveAudition::geometricOnly ? geometric : audition == WaveAudition::waveOnly ? alone : hybrid);
    }
    CHECK (manager.rayTracingCount() == 1);
    CHECK (manager.waveSimulationCount() == 1);

    // The same audition again: no slot.
    manager.setSettings (withAudition (settings, WaveAudition::waveOnly));
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots);

    // Another sample rate keeps the audition (the cache gives the low band).
    const AudioSpec spec44k { 44100.0, 256, 2 };
    setup.engine.prepare (spec44k.sampleRateHz, spec44k.maximumBlockSize, spec44k.numChannels);
    manager.setAudioSpec (spec44k);
    requireReady (setup);
    CHECK (manager.offeredAudition() == WaveAudition::waveOnly);
    {
        const auto offered = setup.captured.of (manager.offeredGeneration());
        REQUIRE (offered.has_value());
        const auto geometric44 = geometricOf (settings, spec44k.sampleRateHz);
        checkSameResponse (*offered, spatial::makeWaveOnlyImpulseResponse (geometric44, waveOf (settings, lowCrossoverHz, spec44k.sampleRateHz)));
    }
    CHECK (manager.waveSimulationCount() == 1);

    // With the low band off the audition makes no difference: the same IR,
    // no slot for a switch, and no audition offered.
    auto off = withAudition (settings, WaveAudition::waveOnly);
    off.waveAcoustics.enabled = false;
    manager.setSettings (off);
    requireReady (setup);
    CHECK_FALSE (manager.offeredAudition().has_value());
    {
        const auto offered = setup.captured.of (manager.offeredGeneration());
        REQUIRE (offered.has_value());
        checkSameResponse (*offered, geometricOf (settings, spec44k.sampleRateHz));
    }
    slots = manager.builtSlotCount();
    manager.setSettings (withAudition (off, WaveAudition::geometricOnly));
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.builtSlotCount() == slots);
    CHECK (spatial::plugin::sameImpulseResponseInputs (off, withAudition (off, WaveAudition::hybrid)));
    CHECK_FALSE (spatial::plugin::sameImpulseResponseInputs (settings, withAudition (settings, WaveAudition::waveOnly)));
}

TEST_CASE ("Wave plugin: an audition switch goes through the input cross-fade, without a step in the output", "[plugin][wave][audition]")
{
    // A 1 kHz sine through the engine the manager offers its IRs to (48 kHz,
    // stereo, 256-sample blocks): the hybrid IR, then 低域だけ, which has
    // next to nothing at 1 kHz. Switched without the cross-fade, the output
    // would drop by up to its amplitude from one sample to the next. With
    // it, the largest change between two samples stays within twice the sum
    // of the largest changes of the two steady outputs (validation 8, LF-Step
    // 7: no click when the comparison mode changes). The engine's own tests
    // check the cross-fade's formula.
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);

    constexpr int blockSize = 256;
    constexpr double frequencyHz = 1000.0;
    std::vector<std::vector<float>> output (2);
    std::array<float, blockSize> inputBlock {};
    std::array<std::array<float, blockSize>, 2> outputBlock {};
    long long sample = 0;
    const auto runSeconds = [&] (double seconds) {
        const auto blocks = static_cast<int> (seconds * spec48k.sampleRateHz / blockSize);
        for (int block = 0; block < blocks; ++block)
        {
            for (int n = 0; n < blockSize; ++n, ++sample)
                inputBlock[static_cast<std::size_t> (n)]
                    = static_cast<float> (0.5 * std::sin (2.0 * std::numbers::pi * frequencyHz * static_cast<double> (sample) / spec48k.sampleRateHz));
            const std::array<const float*, 2> in { inputBlock.data(), inputBlock.data() };
            const std::array<float*, 2> out { outputBlock[0].data(), outputBlock[1].data() };
            spatial::test::runAsAudioThread ([&] { setup.engine.process (in.data(), out.data(), blockSize, 1.0f, 1.0f, manager.minValidGeneration()); });
            for (std::size_t channel = 0; channel < 2; ++channel)
                output[channel].insert (output[channel].end(), outputBlock[channel].begin(), outputBlock[channel].end());
        }
    };
    // Past the IR's length (0.25 s), the steady output of the hybrid IR.
    runSeconds (0.6);
    const auto hybridGeneration = setup.engine.adoptedGeneration();
    REQUIRE (hybridGeneration == manager.offeredGeneration());
    const auto switchAt = output[0].size();
    manager.setSettings (withAudition (settings, WaveAudition::waveOnly));
    requireReady (setup);
    REQUIRE (manager.offeredAudition() == WaveAudition::waveOnly);
    runSeconds (0.8);
    CHECK (setup.engine.adoptedGeneration() == manager.offeredGeneration());
    CHECK (setup.engine.adoptedGeneration() != hybridGeneration);

    const auto largestStep = [] (const std::vector<float>& signal, std::size_t first, std::size_t last) {
        double step = 0.0;
        for (std::size_t n = first + 1; n < last; ++n)
            step = std::max (step, std::abs (static_cast<double> (signal[n]) - static_cast<double> (signal[n - 1])));
        return step;
    };
    const auto largestValue = [] (const std::vector<float>& signal, std::size_t first, std::size_t last) {
        double peak = 0.0;
        for (std::size_t n = first; n < last; ++n)
            peak = std::max (peak, std::abs (static_cast<double> (signal[n])));
        return peak;
    };
    const auto steady = static_cast<std::size_t> (0.3 * spec48k.sampleRateHz);
    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        CAPTURE (channel);
        const auto& signal = output[channel];
        const auto before = largestStep (signal, steady, switchAt);
        const auto after = largestStep (signal, signal.size() - steady, signal.size());
        const auto around = largestStep (signal, switchAt, signal.size());
        const auto amplitude = largestValue (signal, steady, switchAt);
        CAPTURE (before, after, around, amplitude);
        // The hybrid IR passes 1 kHz, the low-frequency IR alone does not.
        CHECK (after < 0.01 * before);
        // A step of the amplitude would show.
        CHECK (amplitude > 3.0 * 2.0 * (before + after));
        CHECK (around <= 2.0 * (before + after));
    }
}

TEST_CASE ("Wave plugin: the audition that sounds is that of the IR the audio thread took, not of the IR offered last", "[plugin][wave][audition]")
{
    // A review of LF-Step 7b: the audio thread takes an IR offered at its
    // next block, and while an earlier IR rings out, only after that IR has
    // faded out over 100 ms (ConvolutionEngine::process). The IR before
    // sounds meanwhile.
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    constexpr int blockSize = 256;
    std::array<float, blockSize> inputBlock {};
    std::array<std::array<float, blockSize>, 2> outputBlock {};
    const auto runBlock = [&] {
        const std::array<const float*, 2> in { inputBlock.data(), inputBlock.data() };
        const std::array<float*, 2> out { outputBlock[0].data(), outputBlock[1].data() };
        spatial::test::runAsAudioThread ([&] { setup.engine.process (in.data(), out.data(), blockSize, 1.0f, 1.0f, manager.minValidGeneration()); });
    };
    // Until the IR of the request is offered; no block runs meanwhile.
    const auto offer = [&] (WaveAudition audition) {
        manager.setSettings (withAudition (settings, audition));
        return eventually ([&] { return manager.offeredGeneration() == manager.latestRequestedGeneration() && manager.stage() == Stage::idle; });
    };
    // Blocks until the audio thread has taken the IR offered last.
    const auto runUntilTaken = [&] {
        auto blocks = 0;
        while (manager.soundingGeneration() < manager.offeredGeneration() && blocks < 1000)
        {
            runBlock();
            ++blocks;
        }
        return blocks;
    };

    // Nothing offered, nothing sounds.
    CHECK (manager.soundingGeneration() == 0);
    CHECK_FALSE (manager.soundingAudition().has_value());

    // The first IR: taken at the next block.
    REQUIRE (offer (WaveAudition::hybrid));
    CHECK (manager.offeredAudition() == WaveAudition::hybrid);
    CHECK (manager.soundingGeneration() == 0);
    CHECK_FALSE (manager.soundingAudition().has_value());
    runBlock();
    CHECK (manager.soundingGeneration() == manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::hybrid);
    // Past the IR's length (0.25 s): nothing rings out.
    for (int block = 0; block < 100; ++block)
        runBlock();

    // 低域だけ: offered, the hybrid IR sounds until the next block.
    REQUIRE (offer (WaveAudition::waveOnly));
    CHECK (manager.offeredAudition() == WaveAudition::waveOnly);
    CHECK (manager.soundingGeneration() < manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::hybrid);
    runBlock();
    CHECK (manager.soundingGeneration() == manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::waveOnly);

    // 幾何音響だけ while the hybrid IR still rings out: the offer waits
    // until it has faded out, and 低域だけ sounds meanwhile.
    REQUIRE (offer (WaveAudition::geometricOnly));
    runBlock();
    CHECK (setup.engine.offerWaitsForRoom());
    CHECK (manager.soundingGeneration() < manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::waveOnly);
    const auto blocks = runUntilTaken() + 1;
    CAPTURE (blocks);
    CHECK (static_cast<double> (blocks * blockSize) >= 0.1 * spec48k.sampleRateHz - blockSize);
    CHECK (manager.soundingGeneration() == manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::geometricOnly);

    // No block for six offers (more than the list holds), as while the
    // audio is stopped: the audition of the IR that sounds is kept.
    const auto sounding = manager.soundingGeneration();
    for (const auto audition : { WaveAudition::hybrid, WaveAudition::waveOnly, WaveAudition::hybrid, WaveAudition::waveOnly, WaveAudition::hybrid,
                                 WaveAudition::waveOnly })
    {
        CAPTURE (nameOf (audition));
        REQUIRE (offer (audition));
        CHECK (manager.offeredAudition() == audition);
        CHECK (manager.soundingGeneration() == sounding);
        CHECK (manager.soundingAudition() == WaveAudition::geometricOnly);
    }
    // The last one is taken when blocks run again.
    runUntilTaken();
    CHECK (manager.soundingGeneration() == manager.offeredGeneration());
    CHECK (manager.soundingAudition() == WaveAudition::waveOnly);
}

TEST_CASE ("Wave plugin: without the low band in the IR the audition plays the geometric IR", "[plugin][wave][audition]")
{
    // Over the budget (Manual): the geometric IR, whichever is chosen, and
    // no audition offered.
    auto options = testOptions();
    options.waveBudget.maxCellUpdates = 1000;
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    for (const auto audition : { WaveAudition::waveOnly, WaveAudition::hybrid })
    {
        CAPTURE (nameOf (audition));
        manager.setSettings (withAudition (withLowBand (smallRoom()), audition));
        REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
        const auto report = manager.offeredWaveReport();
        REQUIRE (report.has_value());
        CHECK (report->outcome == WaveAcousticsOutcome::overBudget);
        CHECK_FALSE (manager.offeredAudition().has_value());
        const auto offered = setup.captured.of (manager.offeredGeneration());
        REQUIRE (offered.has_value());
        checkSameResponse (*offered, geometricOf (smallRoom()));
    }
    CHECK (manager.waveSimulationCount() == 0);
}

TEST_CASE ("Wave plugin: the display shows the hybrid spectrum and the low decays whichever IR sounds, and names it", "[plugin][wave][audition][display]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    const auto settings = withAudition (withLowBand (smallRoom()), WaveAudition::geometricOnly);
    manager.setSettings (settings);
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 1 && manager.analysisCount() == 1 && manager.stage() == Stage::idle; }));
    const auto display = manager.latestWaveDisplay();
    REQUIRE (display != nullptr);
    CHECK (display->generation == manager.offeredGeneration());
    CHECK (display->audition == WaveAudition::geometricOnly);
    const auto analysis = manager.latestAnalysis();
    REQUIRE (analysis != nullptr);
    CHECK (analysis->generation == manager.offeredGeneration());
    CHECK (analysis->audition == WaveAudition::geometricOnly);

    // The spectra: still the hybrid one beside the two it is made from.
    const auto geometric = geometricOf (settings);
    const auto hybrid = hybridOf (settings, lowCrossoverHz);
    const auto wave = waveOf (settings, lowCrossoverHz);
    const auto levelsOf = [&] (std::span<const float> signal) {
        return spatial::plugin::levelsAtFrequencies (spatial::levelSpectrum (signal, spec48k.sampleRateHz, display->highHz * 1.1),
                                                     display->frequenciesHz);
    };
    const auto geometricMono = spatial::combineParts (geometric, spatial::IrChannel::mono, false);
    const auto hybridMono = spatial::combineParts (hybrid, spatial::IrChannel::mono, false);
    const auto& waveMono = wave.channels[spatial::channelIndex (spatial::IrChannel::mono)];
    CHECK (display->hybridDb == levelsOf (hybridMono));
    CHECK (display->geometricDb == levelsOf (geometricMono));
    CHECK (display->waveDb == levelsOf (waveMono));

    // The decays of the same mono Wet IRs, in the bands below f_c = 80 Hz
    // (31.5 and 63 Hz).
    CHECK (display->decayBandCount == 2);
    const auto lengthSeconds = geometric.timeFrame.lengthSeconds;
    const auto decayOf = [&] (std::span<const float> signal) {
        auto decay = spatial::analyzeLowDecay (signal, spec48k.sampleRateHz, lengthSeconds, 2);
        REQUIRE (decay.has_value());
        return *decay;
    };
    REQUIRE (display->waveDecay.has_value());
    REQUIRE (display->hybridDecay.has_value());
    const auto checkDecay = [] (const spatial::DecayAnalysis& shown, const spatial::DecayAnalysis& expected) {
        for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        {
            CAPTURE (band);
            CHECK (shown.edcDb[band] == expected.edcDb[band]);
            CHECK (shown.bands[band].t30Seconds == expected.bands[band].t30Seconds);
            CHECK (shown.bands[band].t20Seconds == expected.bands[band].t20Seconds);
            CHECK (shown.bands[band].edtSeconds == expected.bands[band].edtSeconds);
            CHECK (shown.edcDb[band].empty() == (band >= 2));
        }
    };
    checkDecay (display->geometricDecay, decayOf (geometricMono));
    checkDecay (*display->waveDecay, decayOf (waveMono));
    checkDecay (*display->hybridDecay, decayOf (hybridMono));

    // The analysis is of the IR that sounds: the geometric one.
    const auto expected = spatial::plugin::makeDisplayAnalysis (geometric, settings, spec48k.numChannels, analysis->generation);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        CHECK (analysis->acoustic.decay.edcDb[band] == expected.acoustic.decay.edcDb[band]);

    // Back to hybrid: the display is made again, the same but for the
    // audition.
    manager.setSettings (withAudition (settings, WaveAudition::hybrid));
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 2 && manager.analysisCount() == 2 && manager.stage() == Stage::idle; }));
    const auto again = manager.latestWaveDisplay();
    REQUIRE (again != nullptr);
    CHECK (again->audition == WaveAudition::hybrid);
    CHECK (again->hybridDb == display->hybridDb);
    CHECK (manager.latestAnalysis()->audition == WaveAudition::hybrid);
}

TEST_CASE ("Wave plugin: without a low band the decay shows the geometric IR alone", "[plugin][wave][audition][display]")
{
    auto options = testOptions();
    options.waveBudget.maxCellUpdates = 1000;
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    // 200 Hz: the bands 31.5 to 250 Hz.
    manager.setSettings (withLowBand (smallRoom(), 200.0));
    requireReady (setup);
    REQUIRE (eventually ([&] { return manager.waveDisplayCount() == 1 && manager.stage() == Stage::idle; }));
    const auto display = manager.latestWaveDisplay();
    REQUIRE (display != nullptr);
    CHECK_FALSE (display->audition.has_value());
    CHECK (display->decayBandCount == 4);
    CHECK_FALSE (display->waveDecay.has_value());
    CHECK_FALSE (display->hybridDecay.has_value());
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        CHECK (display->geometricDecay.edcDb[band].empty() == (band >= 4));
    const auto analysis = manager.latestAnalysis();
    REQUIRE (analysis != nullptr);
    CHECK_FALSE (analysis->audition.has_value());
}

TEST_CASE ("Wave plugin: the audition is not saved, and settings read play the hybrid IR", "[plugin][wave][audition][state]")
{
    using spatial::plugin::readSettingsJson;
    using spatial::plugin::writeSettingsJson;
    auto settings = withLowBand (smallRoom());
    const auto plain = writeSettingsJson (settings);
    for (const auto audition : { WaveAudition::geometricOnly, WaveAudition::waveOnly })
    {
        CAPTURE (nameOf (audition));
        const auto chosen = withAudition (settings, audition);
        // The same text as with the hybrid IR.
        CHECK (writeSettingsJson (chosen) == plain);
        CHECK_FALSE (plain.containsIgnoreCase ("audition"));
        // Read over settings that have it: the hybrid IR.
        const auto read = readSettingsJson (plain, chosen);
        REQUIRE (read.settings.has_value());
        CHECK (read.settings->audition == WaveAudition::hybrid);
        // Not part of a preset; a preset keeps the space's audition, as it
        // keeps the playback mode.
        CHECK (spatial::plugin::writePresetJson (spatial::plugin::presetOf (chosen, "Room")) == spatial::plugin::writePresetJson (spatial::plugin::presetOf (settings, "Room")));
        CHECK (spatial::plugin::applyPreset (chosen, spatial::plugin::presetOf (settings, "Room")).audition == audition);
    }

    // The processor: a state loaded plays the hybrid IR, and the state
    // saved does not change with the audition.
    SpatialReverbProcessor processor (testOptions());
    processor.setSpaceSettingsNow (withAudition (settings, WaveAudition::waveOnly));
    juce::MemoryBlock withAlone;
    processor.getStateInformation (withAlone);
    processor.setSpaceSettingsNow (withAudition (settings, WaveAudition::hybrid));
    juce::MemoryBlock withHybrid;
    processor.getStateInformation (withHybrid);
    CHECK (withAlone == withHybrid);
    processor.setSpaceSettingsNow (withAudition (settings, WaveAudition::geometricOnly));
    processor.setStateInformation (withAlone.getData(), static_cast<int> (withAlone.getSize()));
    REQUIRE (eventually ([&] {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
        return processor.spaceSettings().audition == WaveAudition::hybrid;
    }));
    CHECK (processor.spaceSettings().waveAcoustics.enabled);
}

TEST_CASE ("Wave plugin: lifting the limit of the cell updates computes Manual over it, never over the memory", "[plugin][wave][budget]")
{
    auto options = testOptions();
    options.waveBudget.maxCellUpdates = 1000;
    Setup setup (std::move (options));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);
    CHECK (manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::overBudget);

    settings.waveAcoustics.allowOverBudget = true;
    manager.setSettings (settings);
    requireReady (setup);
    auto report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::combined);
    CHECK (report->budget.maxCellUpdates == spatial::WaveFieldBudget::unlimited().maxCellUpdates);
    auto offered = setup.captured.of (manager.offeredGeneration());
    REQUIRE (offered.has_value());
    checkSameResponse (*offered, hybridOf (settings, lowCrossoverHz));

    auto memoryOptions = testOptions();
    memoryOptions.waveBudget.maxMemoryBytes = 1;
    Setup memory (std::move (memoryOptions));
    memory.manager.setAudioSpec (spec48k);
    memory.manager.setSettings (settings);
    requireReady (memory);
    report = memory.manager.offeredWaveReport();
    REQUIRE (report.has_value());
    CHECK (report->outcome == WaveAcousticsOutcome::overBudget);
    REQUIRE (report->estimate.has_value());
    CHECK (report->estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);
}

TEST_CASE ("Wave plugin: the speed of the last simulation that ran to the end is kept for the estimates", "[plugin][wave][gate]")
{
    Setup setup;
    auto& manager = setup.manager;
    CHECK_FALSE (manager.lastWaveSpeed().has_value());
    manager.setAudioSpec (spec48k);
    const auto settings = withLowBand (smallRoom());
    manager.setSettings (settings);
    requireReady (setup);
    REQUIRE (manager.lastWaveSpeed().has_value());
    const auto report = manager.offeredWaveReport();
    REQUIRE (report.has_value());
    REQUIRE (report->estimate.has_value());
    const auto seconds = manager.lastTimings().waveSimulationSeconds;
    REQUIRE (seconds > 0.0);
    CHECK (same (*manager.lastWaveSpeed(), static_cast<double> (report->estimate->cellUpdates) / seconds));

    // A result from the cache leaves it.
    const auto speed = *manager.lastWaveSpeed();
    const AudioSpec spec44k { 44100.0, 256, 2 };
    setup.engine.prepare (spec44k.sampleRateHz, spec44k.maximumBlockSize, spec44k.numChannels);
    manager.setAudioSpec (spec44k);
    requireReady (setup);
    REQUIRE (manager.offeredWaveReport()->fromCache);
    CHECK (same (*manager.lastWaveSpeed(), speed));

    WaveSimulationGate gate;
    gate.recordSpeed (0.0);
    gate.recordSpeed (-1.0);
    gate.recordSpeed (std::numeric_limits<double>::infinity());
    CHECK_FALSE (gate.lastSpeed().has_value());
    gate.recordSpeed (2.5e9);
    REQUIRE (gate.lastSpeed().has_value());
    CHECK (same (*gate.lastSpeed(), 2.5e9));
}

TEST_CASE ("Wave plugin: the simulations of two instances never overlap", "[plugin][wave][gate]")
{
    const auto gate = std::make_shared<WaveSimulationGate>();
    std::atomic<bool> sawWaiter { false };
    std::atomic<bool> first { true };
    const auto hook = [&] (double) {
        // The first simulation to run waits until the other one waits for
        // its turn.
        if (first.exchange (false))
            sawWaiter.store (eventually ([&] { return gate->queued() == 2; }));
    };
    auto optionsA = testOptions();
    optionsA.waveGate = gate;
    optionsA.waveProgressHook = hook;
    auto optionsB = optionsA;
    Setup a (std::move (optionsA));
    Setup b (std::move (optionsB));
    a.manager.setAudioSpec (spec48k);
    b.manager.setAudioSpec (spec48k);
    a.manager.setSettings (withLowBand (smallRoom()));
    b.manager.setSettings (withLowBand (movedListener (smallRoom())));
    requireReady (a);
    requireReady (b);
    CHECK (sawWaiter.load());
    CHECK (gate->largestHeld() == 1);
    CHECK (gate->queued() == 0);
    CHECK (a.manager.waveSimulationCount() == 1);
    CHECK (b.manager.waveSimulationCount() == 1);
    CHECK (a.manager.lastTimings().waveWaitingSeconds + b.manager.lastTimings().waveWaitingSeconds > 0.0);
}

TEST_CASE ("Wave plugin: an instance waiting for its turn leaves on a new request or shutdown", "[plugin][wave][gate]")
{
    const auto gate = std::make_shared<WaveSimulationGate>();
    std::atomic<bool> started { false };
    std::atomic<bool> release { false };
    auto optionsA = testOptions();
    optionsA.waveGate = gate;
    optionsA.waveProgressHook = [&] (double) {
        if (! started.exchange (true))
            eventually ([&] { return release.load(); });
    };
    Setup a (std::move (optionsA));
    a.manager.setAudioSpec (spec48k);
    a.manager.setSettings (withLowBand (smallRoom()));
    REQUIRE (eventually ([&] { return started.load(); }));

    auto optionsB = testOptions();
    optionsB.waveGate = gate;
    auto b = std::make_unique<Setup> (std::move (optionsB));
    b->manager.setAudioSpec (spec48k);
    b->manager.setSettings (withLowBand (movedListener (smallRoom())));
    REQUIRE (eventually ([&] { return b->manager.stage() == Stage::waitingForWaveSimulation && gate->queued() == 2; }));

    // A request without the low band: B leaves the queue and plays while A
    // still runs.
    b->manager.setSettings (movedListener (smallRoom()));
    REQUIRE (b->manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (b->manager.waveSimulationCount() == 0);
    CHECK (gate->queued() == 1);
    CHECK (a.manager.stage() == Stage::waveSimulation);

    // Waiting again, then destroyed.
    b->manager.setSettings (withLowBand (movedListener (smallRoom())));
    REQUIRE (eventually ([&] { return b->manager.stage() == Stage::waitingForWaveSimulation && gate->queued() == 2; }));
    const auto start = Clock::now();
    b.reset();
    const auto shutdownSeconds = secondsSince (start);
    CAPTURE (shutdownSeconds);
    CHECK (shutdownSeconds < 1.0 * spatial::test::timeLimitScale);
    CHECK (gate->queued() == 1);

    release.store (true);
    requireReady (a);
    REQUIRE (a.manager.offeredWaveReport().has_value());
    CHECK (a.manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    CHECK (gate->queued() == 0);
}

TEST_CASE ("Wave plugin: shutdown during a simulation ends at its next step", "[plugin][wave]")
{
    auto options = testOptions();
    // A slow simulation.
    options.waveProgressHook = [] (double) { std::this_thread::sleep_for (2ms); };
    const auto gate = options.waveGate;
    auto setup = std::make_unique<Setup> (std::move (options));
    setup->manager.setAudioSpec (spec48k);
    setup->manager.setSettings (withLowBand (smallRoom()));
    REQUIRE (eventually ([&] { return setup->manager.waveSimulationProgress() > 0.0; }));
    const auto start = Clock::now();
    setup.reset();
    const auto shutdownSeconds = secondsSince (start);
    CAPTURE (shutdownSeconds);
    CHECK (shutdownSeconds < 1.0 * spatial::test::timeLimitScale);
    CHECK (gate->queued() == 0);
}

TEST_CASE ("Offline wait: a long low-frequency simulation, and the wait for its turn, are waited for", "[plugin][wave][offline]")
{
    // Both instances have a short stage limit; each simulation's steps go on
    // for twice that limit, beating at every step. The limit is three times
    // the short one: it also holds the stages that do not beat (the low
    // band's IR after the last step, the IR and the combination), which took
    // up to 4.1 s with ThreadSanitizer on a loaded machine (8 copies on 8
    // CPUs), against 0.8 s alone (LF-Step 8).
    const auto gate = std::make_shared<WaveSimulationGate>();
    const auto longerStageLimit = 3 * spatial::test::stageLimit;
    const auto slowFor = 2 * longerStageLimit;
    const auto slow = [slowFor] {
        auto start = std::make_shared<std::optional<Clock::time_point>>();
        return [start, slowFor] (double fraction) {
            if (! *start || fraction < 0.001)
                *start = Clock::now();
            if (Clock::now() - **start < slowFor)
                std::this_thread::sleep_for (10ms);
        };
    };
    const auto options = [&] {
        auto result = testOptions();
        result.timeouts.stage = longerStageLimit;
        result.timeouts.convolverPreparation = spatial::test::convolverLimit;
        result.waveGate = gate;
        result.waveProgressHook = slow();
        return result;
    };
    Setup a (options());
    a.manager.setAudioSpec (spec48k);
    a.manager.setSettings (withLowBand (smallRoom()));
    REQUIRE (eventually ([&] { return a.manager.stage() == Stage::waveSimulation; }));
    Setup b (options());
    b.manager.setAudioSpec (spec48k);
    b.manager.setSettings (withLowBand (movedListener (smallRoom())));

    auto waitA = std::async (std::launch::async, [&] { return a.manager.waitForImpulseResponse(); });
    CHECK (b.manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (waitA.get() == WaitResult::ready);
    CHECK (b.manager.lastTimings().waveWaitingSeconds > 0.0);
    for (auto* setup : { &a, &b })
    {
        REQUIRE (setup->manager.offeredWaveReport().has_value());
        CHECK (setup->manager.offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
    }
}

TEST_CASE ("Wave plugin: processBlock in real time during a simulation neither waits nor allocates", "[plugin][wave][realtime]")
{
    auto options = testOptions();
    // A simulation long enough for a few hundred blocks.
    options.waveProgressHook = [] (double) { std::this_thread::sleep_for (1ms); };
    SpatialReverbProcessor processor (std::move (options));
    processor.simulation().setSettings (withLowBand (smallRoom()));
    constexpr int blockSize = 256;
    processor.setRateAndBufferSizeDetails (spec48k.sampleRateHz, blockSize);
    processor.prepareToPlay (spec48k.sampleRateHz, blockSize);

    juce::AudioBuffer<float> block (2, blockSize);
    juce::MidiBuffer midi;
    auto blocksDuringSimulation = 0;
    auto slowest = 0.0;
    const auto end = Clock::now() + 60s * spatial::test::timeLimitScale;
    while (processor.simulation().offeredGeneration() == 0 || processor.wetProcessor().convolution().adoptedGeneration() != processor.simulation().offeredGeneration())
    {
        REQUIRE (Clock::now() < end);
        block.clear();
        block.setSample (0, 0, 1.0f);
        const auto duringSimulation = processor.simulation().stage() == Stage::waveSimulation;
        const auto start = Clock::now();
        spatial::test::runAsAudioThread ([&] { processor.processBlock (block, midi); });
        slowest = std::max (slowest, secondsSince (start));
        if (duringSimulation)
            ++blocksDuringSimulation;
        std::this_thread::sleep_for (1ms);
    }
    CAPTURE (blocksDuringSimulation, slowest);
    CHECK (blocksDuringSimulation > 10);
    CHECK (processor.lastWaitResult() == std::nullopt);
    REQUIRE (processor.simulation().offeredWaveReport().has_value());
    CHECK (processor.simulation().offeredWaveReport()->outcome == WaveAcousticsOutcome::combined);
}

TEST_CASE ("Wave plugin: the low-frequency settings are saved with the space", "[plugin][wave][state]")
{
    using spatial::plugin::readSettingsJson;
    using spatial::plugin::writeSettingsJson;
    const auto defaults = spatial::plugin::defaultSimulationSettings();
    CHECK_FALSE (defaults.waveAcoustics.enabled);
    CHECK (defaults.waveAcoustics.crossoverMode == CrossoverMode::manual);
    CHECK (same (defaults.waveAcoustics.crossoverHz, 200.0));

    SECTION ("written and read back")
    {
        auto settings = defaults;
        settings.waveAcoustics.enabled = true;
        settings.waveAcoustics.crossoverMode = CrossoverMode::automatic;
        settings.waveAcoustics.crossoverHz = 123.456789;
        const auto text = writeSettingsJson (settings);
        CHECK (text.contains ("\"waveAcoustics\""));
        CHECK (text.contains ("\"crossover\": \"auto\""));
        const auto read = readSettingsJson (text, defaults);
        REQUIRE (read.settings.has_value());
        CHECK (read.settings->waveAcoustics.enabled);
        CHECK (read.settings->waveAcoustics.crossoverMode == CrossoverMode::automatic);
        CHECK (same (read.settings->waveAcoustics.crossoverHz, 123.456789));
        CHECK (spatial::plugin::sameImpulseResponseInputs (*read.settings, settings));

        settings.waveAcoustics.crossoverMode = CrossoverMode::manual;
        const auto manualRead = readSettingsJson (writeSettingsJson (settings), defaults);
        REQUIRE (manualRead.settings.has_value());
        CHECK (manualRead.settings->waveAcoustics.crossoverMode == CrossoverMode::manual);
    }
    SECTION ("a state without them (v1.0.0) has the low band off")
    {
        auto on = defaults;
        on.waveAcoustics.enabled = true;
        auto text = writeSettingsJson (defaults);
        const auto at = text.indexOf (",\n  \"waveAcoustics\"");
        REQUIRE (at > 0);
        text = text.substring (0, at) + "\n}\n";
        CHECK_FALSE (text.contains ("waveAcoustics"));
        // Even over settings that have it on.
        const auto read = readSettingsJson (text, on);
        REQUIRE (read.settings.has_value());
        CHECK_FALSE (read.settings->waveAcoustics.enabled);
        CHECK (same (read.settings->waveAcoustics.crossoverHz, 200.0));
    }
    SECTION ("values out of range and unknown values")
    {
        const auto readWith = [&] (const char* wave) {
            auto text = writeSettingsJson (defaults);
            const auto at = text.indexOf ("\"waveAcoustics\"");
            REQUIRE (at > 0);
            text = text.substring (0, at) + "\"waveAcoustics\": " + juce::String (wave) + "\n}\n";
            const auto read = readSettingsJson (text, defaults);
            REQUIRE (read.settings.has_value());
            return read.settings->waveAcoustics;
        };
        auto wave = readWith (R"({ "enabled": true, "crossover": "manual", "crossoverHz": 20.0 })");
        CHECK (wave.enabled);
        CHECK (same (wave.crossoverHz, 80.0));
        wave = readWith (R"({ "enabled": true, "crossover": "manual", "crossoverHz": 9000 })");
        CHECK (same (wave.crossoverHz, 500.0));
        wave = readWith (R"({ "enabled": "yes", "crossover": "spectral", "crossoverHz": "high" })");
        CHECK_FALSE (wave.enabled);
        CHECK (wave.crossoverMode == CrossoverMode::manual);
        CHECK (same (wave.crossoverHz, 200.0));
        wave = readWith (R"({ "enabled": 1, "future": [1, 2] })");
        CHECK_FALSE (wave.enabled);
        wave = readWith ("true");
        CHECK_FALSE (wave.enabled);
    }
    SECTION ("lifting the limit of the cell updates is saved too, off when missing")
    {
        auto settings = defaults;
        CHECK_FALSE (settings.waveAcoustics.allowOverBudget);
        settings.waveAcoustics.enabled = true;
        settings.waveAcoustics.allowOverBudget = true;
        const auto text = writeSettingsJson (settings);
        CHECK (text.contains ("\"allowOverBudget\": true"));
        const auto read = readSettingsJson (text, defaults);
        REQUIRE (read.settings.has_value());
        CHECK (read.settings->waveAcoustics.allowOverBudget);
        CHECK (spatial::plugin::sameImpulseResponseInputs (*read.settings, settings));
        CHECK_FALSE (spatial::plugin::sameImpulseResponseInputs (defaults, settings));

        const auto readWith = [&] (const char* wave) {
            auto withWave = writeSettingsJson (defaults);
            const auto at = withWave.indexOf ("\"waveAcoustics\"");
            REQUIRE (at > 0);
            withWave = withWave.substring (0, at) + "\"waveAcoustics\": " + juce::String (wave) + "\n}\n";
            auto over = defaults;
            over.waveAcoustics.allowOverBudget = true;
            const auto result = readSettingsJson (withWave, over);
            REQUIRE (result.settings.has_value());
            return result.settings->waveAcoustics.allowOverBudget;
        };
        // A state of LF-Step 6 has no such item.
        CHECK_FALSE (readWith (R"({ "enabled": true, "crossover": "manual", "crossoverHz": 200 })"));
        CHECK_FALSE (readWith (R"({ "enabled": true, "allowOverBudget": "yes" })"));
        CHECK_FALSE (readWith (R"({ "enabled": true, "allowOverBudget": 1 })"));
        CHECK (readWith (R"({ "enabled": true, "allowOverBudget": true })"));
    }
    SECTION ("not part of a preset")
    {
        auto settings = defaults;
        settings.waveAcoustics.enabled = true;
        const auto preset = spatial::plugin::presetOf (settings, "Room");
        CHECK_FALSE (spatial::plugin::writePresetJson (preset).contains ("waveAcoustics"));
        // A preset keeps the low-frequency settings of the space.
        const auto applied = spatial::plugin::applyPreset (settings, preset);
        CHECK (applied.waveAcoustics.enabled);
        auto off = settings;
        off.waveAcoustics.enabled = false;
        CHECK (spatial::plugin::samePresetContents (settings, off));
    }
}

TEST_CASE ("Wave plugin: the header shows the low-frequency stages with progress", "[plugin][wave][status]")
{
    spatial::plugin::StatusInputs inputs;
    inputs.status = SimulationManager::Status::computing;
    inputs.hasAudioSettings = true;
    inputs.stage = Stage::waveSimulation;
    inputs.waveSimulationProgress = 0.42;
    inputs.rayTracingProgress = 0.9;
    auto view = spatial::plugin::describeStatus (inputs);
    CHECK (view.kind == spatial::plugin::StatusKind::computing);
    REQUIRE (view.progress.has_value());
    CHECK (same (*view.progress, 0.42));
    CHECK (view.detail == juce::String::fromUTF8 ("低域の計算 42 %"));

    inputs.stage = Stage::waitingForWaveSimulation;
    view = spatial::plugin::describeStatus (inputs);
    CHECK_FALSE (view.progress.has_value());
    CHECK (view.detail == juce::String::fromUTF8 ("低域の計算の順番を待っています"));

    // Before the audio settings the low band is computed too.
    inputs.hasAudioSettings = false;
    inputs.stage = Stage::waveSimulation;
    view = spatial::plugin::describeStatus (inputs);
    CHECK (view.kind == spatial::plugin::StatusKind::computing);
}

TEST_CASE ("Wave simulation gate: turns are given in the order asked, and a waiter can leave", "[plugin][wave][gate]")
{
    WaveSimulationGate gate;
    auto first = gate.acquire ([] { return false; });
    REQUIRE (first.has_value());
    CHECK (gate.queued() == 1);

    std::mutex orderMutex;
    std::vector<int> order;
    std::atomic<bool> leave { false };
    std::atomic<int> waitingCalls { 0 };
    auto second = std::async (std::launch::async, [&] {
        auto turn = gate.acquire ([] { return false; }, [&] { waitingCalls.fetch_add (1); });
        const std::scoped_lock lock (orderMutex);
        order.push_back (2);
        return turn.has_value();
    });
    REQUIRE (eventually ([&] { return gate.queued() == 2; }));
    auto leaving = std::async (std::launch::async, [&] { return gate.acquire ([&] { return leave.load(); }).has_value(); });
    REQUIRE (eventually ([&] { return gate.queued() == 3; }));
    auto third = std::async (std::launch::async, [&] {
        auto turn = gate.acquire ([] { return false; });
        const std::scoped_lock lock (orderMutex);
        order.push_back (3);
        return turn.has_value();
    });
    REQUIRE (eventually ([&] { return gate.queued() == 4; }));

    leave.store (true);
    CHECK_FALSE (leaving.get());
    CHECK (gate.queued() == 3);
    CHECK (waitingCalls.load() > 0);

    first.reset();
    CHECK (second.get());
    CHECK (third.get());
    CHECK (order == std::vector<int> { 2, 3 });
    CHECK (gate.largestHeld() == 1);
    CHECK (gate.queued() == 0);

    // A turn moved keeps one holder.
    auto moved = gate.acquire ([] { return false; });
    REQUIRE (moved.has_value());
    auto other = std::move (*moved);
    moved.reset();
    CHECK (gate.queued() == 1);
    auto next = std::async (std::launch::async, [&] { return gate.acquire ([] { return false; }).has_value(); });
    REQUIRE (eventually ([&] { return gate.queued() == 2; }));
    {
        [[maybe_unused]] const auto released = std::move (other);
    }
    CHECK (next.get());
    CHECK (gate.queued() == 0);

    // The process-wide gate is one while it is held.
    const auto shared = WaveSimulationGate::shared();
    CHECK (WaveSimulationGate::shared() == shared);
}
