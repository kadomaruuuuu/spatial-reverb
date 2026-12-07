// Tests of SimulationManager (docs/threading-model.md 3 to 5): requests and
// generations, the cached ray tracing, the slot limit, the offline wait with
// its conditions a to e (tests 1 to 8 of section 5) and shutting down during
// a computation. The time limits are scaled down (TestTimeLimits.h), and
// stage hooks add artificial delays.
//
// The test thread plays the audio side: it calls waitForImpulseResponse and
// the engine's adoption itself.

#include "SimulationManager.h"
#include "TestTimeLimits.h"

#include <spatial/AcousticMaterial.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

using spatial::plugin::AudioSpec;
using spatial::plugin::ConvolutionEngine;
using spatial::plugin::RayTracingPool;
using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using Stage = SimulationManager::Stage;
using WaitResult = SimulationManager::WaitResult;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace
{

using spatial::test::convolverLimit;
using spatial::test::stageLimit;

// A quick simulation: room 03 at Draft quality, a 0.3 s IR, the speaker
// playback (no HRTF to prepare).
SimulationSettings quickSettings()
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.3;
    settings.playback = spatial::PlaybackMode::speakers;
    return settings;
}

SimulationSettings otherRoom()
{
    auto settings = quickSettings();
    settings.scene = spatial::applyPositionConstraints (spatial::SimulationScene { spatial::RoomModel ({ 5.0, 4.0, 3.0 }, [] {
                                                                                       std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
                                                                                       materials.fill (*spatial::findPresetMaterial ("plasterboard"));
                                                                                       return materials;
                                                                                   }()),
                                                                                   settings.scene.source,
                                                                                   settings.scene.listener,
                                                                                   settings.scene.medium });
    return settings;
}

constexpr AudioSpec spec48k { 48000.0, 256, 2 };

std::shared_ptr<RayTracingPool> testPool()
{
    static const auto pool = std::make_shared<RayTracingPool> (4u);
    return pool;
}

enum class Limits
{
    generous,
    // For the tests of the limits themselves.
    short_
};

SimulationManager::Options testOptions (SimulationManager::StageHook hook = {}, Limits limits = Limits::generous)
{
    SimulationManager::Options options;
    const auto shortLimits = limits == Limits::short_;
    options.timeouts.stage = shortLimits ? stageLimit : spatial::test::generousLimit;
    options.timeouts.convolverPreparation = shortLimits ? convolverLimit : spatial::test::generousLimit;
    options.stageHook = std::move (hook);
    options.pool = testPool();
    options.assertOnDesignErrors = false;
    return options;
}

// Delays one stage. With beats the hook reports progress every 10 ms and
// ends early when the job must stop; without, it sleeps through.
SimulationManager::StageHook delay (Stage which, std::chrono::milliseconds duration, bool beats)
{
    return [=] (Stage stage, const SimulationManager::StageContext& context) {
        if (stage != which)
            return true;
        const auto end = Clock::now() + duration;
        while (Clock::now() < end)
        {
            if (beats)
            {
                context.heartbeat();
                if (context.shouldStop())
                    break;
            }
            std::this_thread::sleep_for (10ms);
        }
        return true;
    };
}

// A stage whose heartbeat stops until the job must stop.
SimulationManager::StageHook hang (Stage which)
{
    return [=] (Stage stage, const SimulationManager::StageContext& context) {
        if (stage == which)
            while (! context.shouldStop())
                std::this_thread::sleep_for (5ms);
        return true;
    };
}

double secondsSince (Clock::time_point start)
{
    return std::chrono::duration<double> (Clock::now() - start).count();
}

// Polls until the condition holds, at most `limit`.
template <typename Condition>
bool eventually (Condition condition, std::chrono::milliseconds limit = 5000ms * spatial::test::timeLimitScale)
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

// The threads of this process, or -1 where it cannot be counted.
int threadCount()
{
#if defined(__linux__)
    std::error_code error;
    auto count = 0;
    for (std::filesystem::directory_iterator entry ("/proc/self/task", error), end; ! error && entry != end; entry.increment (error))
        ++count;
    return error ? -1 : count;
#else
    return -1;
#endif
}

struct Setup
{
    explicit Setup (SimulationManager::StageHook hook = {}, Limits limits = Limits::generous)
        : manager (engine, testOptions (std::move (hook), limits))
    {
        engine.prepare (spec48k.sampleRateHz, spec48k.maximumBlockSize, spec48k.numChannels);
    }

    ConvolutionEngine engine;
    SimulationManager manager;
};

} // namespace

TEST_CASE ("Simulation manager: a request produces a slot that the audio side adopts", "[plugin][simulation]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setSettings (quickSettings());
    manager.setAudioSpec (spec48k);

    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
    CHECK (manager.completedGeneration() == manager.latestRequestedGeneration());
    CHECK (manager.status() == SimulationManager::Status::ready);
    CHECK (manager.builtSlotCount() == 1);
    CHECK (manager.rayTracingCount() == 1);
    CHECK (manager.existingSlotCount() == 1);
    CHECK (manager.impulseResponseIsCurrent());

    const auto timings = manager.lastTimings();
    std::printf ("first request (Draft, 0.3 s IR, speakers): ray tracing %.1f ms, IR %.1f ms, convolver %.1f ms, total %.1f ms\n",
                 timings.rayTracingSeconds * 1000.0, timings.impulseResponseSeconds * 1000.0, timings.convolverPreparationSeconds * 1000.0,
                 timings.totalSeconds * 1000.0);
    CHECK (timings.totalSeconds > 0.0);
    CHECK (timings.convolverPreparationSeconds > 0.0);
}

TEST_CASE ("Simulation manager: new audio settings or playback mode make the IR again without tracing again", "[plugin][simulation]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setSettings (quickSettings());
    manager.setAudioSpec (spec48k);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (manager.rayTracingCount() == 1);

    // A new sample rate: the engine returns the old slot, minValid moves.
    const AudioSpec spec96k { 96000.0, 512, 2 };
    setup.engine.prepare (spec96k.sampleRateHz, spec96k.maximumBlockSize, spec96k.numChannels);
    manager.setAudioSpec (spec96k);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (manager.minValidGeneration() == manager.latestRequestedGeneration());
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());

    // Headphones instead of speakers.
    auto headphones = quickSettings();
    headphones.playback = spatial::PlaybackMode::headphones;
    manager.setSettings (headphones);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);

    CHECK (manager.rayTracingCount() == 1);
    CHECK (manager.builtSlotCount() == 3);
    // The old slots come back and are destroyed by the manager: one current
    // slot, and at most one still ringing out.
    CHECK (manager.existingSlotCount() <= 2);
}

TEST_CASE ("Simulation manager: a request with the same content makes no slot (offline test 11)", "[plugin][simulation]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setSettings (quickSettings());
    manager.setAudioSpec (spec48k);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);

    const auto before = manager.latestRequestedGeneration();
    manager.setSettings (quickSettings());
    const auto start = Clock::now();
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (secondsSince (start) < 1.0);
    CHECK (manager.latestRequestedGeneration() == before + 1);
    CHECK (manager.completedGeneration() == before + 1);
    CHECK (manager.builtSlotCount() == 1);
    // The slot that plays is still the first one.
    CHECK (setup.engine.adoptedGeneration() == before);
}

TEST_CASE ("Simulation manager: a slot left behind by new audio settings is not adopted and is destroyed by the manager", "[plugin][simulation]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setSettings (quickSettings());
    manager.setAudioSpec (spec48k);
    // The slot is offered but not taken.
    REQUIRE (eventually ([&] { return manager.completedGeneration() == manager.latestRequestedGeneration() && setup.engine.hasOffer(); }));
    const auto stale = manager.completedGeneration();

    // minValid moves past it (another block size, the same rate).
    const AudioSpec other { 48000.0, 512, 2 };
    setup.engine.prepare (other.sampleRateHz, other.maximumBlockSize, other.numChannels);
    manager.setAudioSpec (other);
    REQUIRE (manager.minValidGeneration() > stale);

    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
    CHECK (setup.engine.adoptedGeneration() != stale);
    CHECK (manager.builtSlotCount() == 2);
    // Exchanged or returned, the stale slot is destroyed by the manager.
    CHECK (eventually ([&] { return manager.existingSlotCount() == 1; }));
}

TEST_CASE ("Simulation manager: the slot limit and the ray tracing cancellation hold during continuous requests", "[plugin][simulation]")
{
    Setup setup;
    auto& manager = setup.manager;
    // The management thread and the pool exist; each slot adds 2 JUCE
    // background threads (docs/threading-model.md 4), at most 8.
    const auto threadsBefore = threadCount();
    auto mostThreads = threadsBefore;
    manager.setAudioSpec (spec48k);
    auto settings = quickSettings();
    std::vector<float> silenceLeft (256, 0.0f), silenceRight (256, 0.0f), outLeft (256), outRight (256);
    const float* input[] { silenceLeft.data(), silenceRight.data() };
    float* output[] { outLeft.data(), outRight.data() };

    auto largest = 0;
    for (int i = 0; i < 40; ++i)
    {
        settings.scene.listener.orientation.yawDegrees += 3.0;
        manager.setSettings (settings);
        for (int block = 0; block < 4; ++block)
        {
            setup.engine.process (input, output, 256, 1.0f, 1.0f, manager.minValidGeneration());
            largest = std::max (largest, manager.existingSlotCount());
            mostThreads = std::max (mostThreads, threadCount());
            CHECK (setup.engine.runningSlotCount() <= 2);
            std::this_thread::sleep_for (1ms);
        }
    }
    CHECK (largest <= SimulationManager::maxExistingSlots);
    if (threadsBefore > 0)
    {
        CAPTURE (threadsBefore, mostThreads);
        CHECK (mostThreads - threadsBefore <= 2 * SimulationManager::maxExistingSlots);
    }
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    // The wait also ends while the latest IR waits for a ringing slot to fade
    // out (docs/threading-model.md 5): the fade-out and the adoption run in
    // the blocks that follow, as in an offline render (about 20 blocks). On a
    // slow machine (the macOS runner) IRs complete during the requests above,
    // so a slot still rings out when the wait starts.
    for (auto block = 0; block < 200 && setup.engine.adoptedGeneration() != manager.latestRequestedGeneration(); ++block)
    {
        setup.engine.process (input, output, 256, 1.0f, 1.0f, manager.minValidGeneration());
        CHECK (setup.engine.runningSlotCount() <= 2);
        std::this_thread::sleep_for (1ms);
    }
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
}

TEST_CASE ("Offline wait 1 and 2: a long ray tracing or IR generation with heartbeats is waited for", "[plugin][simulation][offline]")
{
    const auto which = GENERATE (Stage::rayTracing, Stage::impulseResponse);
    CAPTURE (static_cast<int> (which));
    Setup setup (delay (which, 2 * stageLimit, true), Limits::short_);
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);

    const auto start = Clock::now();
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (secondsSince (start) >= spatial::test::seconds (2 * stageLimit));
    CHECK (setup.engine.adoptedGeneration() == setup.manager.latestRequestedGeneration());
}

TEST_CASE ("Offline wait 3: a convolver preparation without heartbeat is waited for within its own limit", "[plugin][simulation][offline]")
{
    Setup setup (delay (Stage::convolverPreparation, 2 * stageLimit, false), Limits::short_);
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (setup.engine.adoptedGeneration() == setup.manager.latestRequestedGeneration());
}

TEST_CASE ("Offline wait 4: a heartbeat that stops ends the wait after the stage's limit", "[plugin][simulation][offline]")
{
    Setup setup (hang (Stage::rayTracing), Limits::short_);
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);

    const auto start = Clock::now();
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::stalled);
    const auto waited = secondsSince (start);
    CHECK (waited >= spatial::test::seconds (stageLimit));
    CHECK (waited < spatial::test::seconds (stageLimit) + 1.0);
    CHECK (setup.manager.status() == SimulationManager::Status::error);
    CHECK (setup.engine.adoptedGeneration() == 0);
}

TEST_CASE ("Offline wait 5: a request that fails ends the wait at once", "[plugin][simulation][offline]")
{
    Setup setup ([] (Stage stage, const SimulationManager::StageContext&) { return stage != Stage::impulseResponse; });
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::failed);
    CHECK (setup.manager.status() == SimulationManager::Status::error);
    CHECK (setup.manager.failedGeneration() == setup.manager.latestRequestedGeneration());
}

TEST_CASE ("Offline wait 6: waiting without any request ends at once", "[plugin][simulation][offline]")
{
    Setup setup;
    SECTION ("nothing at all")
    {
        const auto start = Clock::now();
        CHECK (setup.manager.waitForImpulseResponse() == WaitResult::noRequest);
        CHECK (secondsSince (start) < 0.5);
    }
    SECTION ("audio settings but no space")
    {
        setup.manager.setAudioSpec (spec48k);
        CHECK (setup.manager.waitForImpulseResponse() == WaitResult::noRequest);
    }
    SECTION ("a space but no audio settings: only the ray tracing runs")
    {
        setup.manager.setSettings (quickSettings());
        REQUIRE (eventually ([&] { return setup.manager.rayTracingCount() == 1 && setup.manager.stage() == Stage::idle; }));
        CHECK (setup.manager.waitForImpulseResponse() == WaitResult::noRequest);
        CHECK (setup.manager.builtSlotCount() == 0);
    }
}

TEST_CASE ("Offline wait 7a: shutting down during the ray tracing ends the wait and the thread quickly", "[plugin][simulation][offline]")
{
    auto setup = std::make_unique<Setup> (delay (Stage::rayTracing, 60'000ms, true));
    setup->manager.setSettings (quickSettings());
    setup->manager.setAudioSpec (spec48k);

    auto waiting = std::async (std::launch::async, [&] { return setup->manager.waitForImpulseResponse(); });
    std::this_thread::sleep_for (100ms);
    const auto start = Clock::now();
    auto shutdown = std::async (std::launch::async, [&] { setup->manager.shutdown(); });
    CHECK (waiting.get() == WaitResult::shuttingDown);
    const auto waitReturned = secondsSince (start);
    shutdown.get();
    const auto shutdownTook = secondsSince (start);
    std::printf ("offline wait 7a: wait returned after %.1f ms, shutdown took %.1f ms\n", waitReturned * 1000.0, shutdownTook * 1000.0);
    CHECK (waitReturned < 0.1);
    CHECK (shutdownTook < 1.0);
    setup.reset();
}

TEST_CASE ("Offline wait 7b: shutting down during a convolver preparation waits for it to return", "[plugin][simulation][offline]")
{
    auto setup = std::make_unique<Setup> (delay (Stage::convolverPreparation, 1000ms, false));
    setup->manager.setSettings (quickSettings());
    setup->manager.setAudioSpec (spec48k);
    REQUIRE (eventually ([&] { return setup->manager.stage() == Stage::convolverPreparation; }));

    auto waiting = std::async (std::launch::async, [&] { return setup->manager.waitForImpulseResponse(); });
    std::this_thread::sleep_for (100ms);
    const auto start = Clock::now();
    auto shutdown = std::async (std::launch::async, [&] { setup->manager.shutdown(); });
    CHECK (waiting.get() == WaitResult::shuttingDown);
    const auto waitReturned = secondsSince (start);
    shutdown.get();
    const auto shutdownTook = secondsSince (start);
    std::printf ("offline wait 7b: wait returned after %.1f ms, shutdown took %.1f ms\n", waitReturned * 1000.0, shutdownTook * 1000.0);
    CHECK (waitReturned < 0.1);
    // The preparation had about 0.9 s left.
    CHECK (shutdownTook > 0.6);
    // The slot it made is destroyed, not leaked (AddressSanitizer checks the
    // memory).
    CHECK (setup->manager.existingSlotCount() == 0);
    setup.reset();
}

TEST_CASE ("Offline wait 8: a request that arrives during the wait is waited for", "[plugin][simulation][offline]")
{
    Setup setup (delay (Stage::rayTracing, 400ms, true));
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);

    auto change = std::async (std::launch::async, [&] {
        std::this_thread::sleep_for (100ms);
        setup.manager.setSettings (otherRoom());
    });
    REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
    change.get();
    const auto latest = setup.manager.latestRequestedGeneration();
    CHECK (setup.manager.completedGeneration() == latest);
    CHECK (setup.engine.adoptedGeneration() == latest);
}

TEST_CASE ("Offline wait: releaseResources interrupts a wait", "[plugin][simulation][offline]")
{
    Setup setup (delay (Stage::rayTracing, 60'000ms, true));
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);
    auto waiting = std::async (std::launch::async, [&] { return setup.manager.waitForImpulseResponse(); });
    std::this_thread::sleep_for (50ms);
    setup.manager.interruptWaits();
    CHECK (waiting.get() == WaitResult::interrupted);
    setup.manager.resumeWaits();
}

TEST_CASE ("The ray tracing pool has (cores - 2) threads, at least 1 and at most 16, and is shared", "[plugin][simulation]")
{
    const auto count = RayTracingPool::defaultThreadCount();
    CHECK (count >= 1u);
    CHECK (count <= 16u);
    const auto cores = std::thread::hardware_concurrency();
    if (cores > 2 && cores - 2 <= 16)
        CHECK (count == cores - 2);

    const auto a = RayTracingPool::shared();
    const auto b = RayTracingPool::shared();
    CHECK (a == b);
    CHECK (a->threadCount() == count);
}

// ---- Step 7: the analysis for the editor, the error reasons, the progress ----

TEST_CASE ("Simulation manager: the analysis of the offered IR is published after the hand-over", "[plugin][simulation][analysis]")
{
    Setup setup;
    auto& manager = setup.manager;
    CHECK (manager.latestAnalysis() == nullptr);
    CHECK_FALSE (manager.offeredSettings().has_value());

    const auto settings = quickSettings();
    manager.setSettings (settings);
    manager.setAudioSpec (spec48k);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (eventually ([&] { return manager.analysisCount() == 1 && manager.stage() == Stage::idle; }));

    const auto analysis = manager.latestAnalysis();
    REQUIRE (analysis != nullptr);
    CHECK (analysis->generation == manager.completedGeneration());
    CHECK (spatial::plugin::sameImpulseResponseInputs (analysis->settings, settings));
    CHECK (analysis->sampleRateHz > 47999.0);
    CHECK (analysis->sampleRateHz < 48001.0);
    CHECK (analysis->numChannels == 2);
    CHECK (analysis->early.size() == 2);
    CHECK (analysis->late.size() == 2);
    CHECK (analysis->lengthSamples > 0);
    CHECK (analysis->early[0].columnCount() == spatial::plugin::displayColumnCount);
    CHECK (analysis->rayCounts.rayCount == spatial::qualityPreset (spatial::SimulationQuality::draft).rayCount);
    CHECK (analysis->analysisSeconds > 0.0);
    // The 1/3-octave spectrum and the EDC of every band are there.
    CHECK_FALSE (analysis->acoustic.thirdOctaveLevelsDb.empty());
    for (const auto& edc : analysis->acoustic.decay.edcDb)
        CHECK_FALSE (edc.empty());

    const auto offered = manager.offeredSettings();
    REQUIRE (offered.has_value());
    CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, settings));
    CHECK (manager.offeredGeneration() == analysis->generation);
    CHECK (manager.rayTracingProgress() >= 1.0);
    CHECK (manager.errorReason() == SimulationManager::ErrorReason::none);
    CHECK (manager.failedAnalysisCount() == 0);

    // A request with the same content offers nothing and keeps the analysis.
    manager.setSettings (settings);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle; }));
    CHECK (manager.analysisCount() == 1);
    CHECK (manager.latestAnalysis() == analysis);
}

TEST_CASE ("Simulation manager: the analysis is skipped when a newer request waits, and a failed one keeps the older analysis", "[plugin][simulation][analysis]")
{
    SECTION ("a newer request")
    {
        std::atomic<SimulationManager*> manager { nullptr };
        std::atomic<int> analysisStages { 0 };
        Setup setup ([&] (Stage stage, const SimulationManager::StageContext&) {
            // The first analysis stage asks for another room, so the
            // analysis of the first IR is stale before it starts.
            if (stage == Stage::analysis && analysisStages.fetch_add (1) == 0)
                manager.load()->setSettings (otherRoom());
            return true;
        });
        manager = &setup.manager;
        setup.manager.setSettings (quickSettings());
        setup.manager.setAudioSpec (spec48k);
        REQUIRE (eventually ([&] { return setup.manager.analysisCount() == 1 && setup.manager.stage() == Stage::idle; }));
        const auto analysis = setup.manager.latestAnalysis();
        REQUIRE (analysis != nullptr);
        // Only the newer room's analysis was published.
        CHECK (spatial::plugin::sameImpulseResponseInputs (analysis->settings, otherRoom()));
        CHECK (analysis->generation == setup.manager.latestRequestedGeneration());
        CHECK (analysisStages.load() == 2);
    }
    SECTION ("a failing analysis")
    {
        std::atomic<bool> failAnalysis { false };
        Setup setup ([&] (Stage stage, const SimulationManager::StageContext&) { return ! (stage == Stage::analysis && failAnalysis.load()); });
        setup.manager.setSettings (quickSettings());
        setup.manager.setAudioSpec (spec48k);
        REQUIRE (eventually ([&] { return setup.manager.analysisCount() == 1 && setup.manager.stage() == Stage::idle; }));
        const auto first = setup.manager.latestAnalysis();

        failAnalysis = true;
        setup.manager.setSettings (otherRoom());
        REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
        REQUIRE (eventually ([&] { return setup.manager.stage() == Stage::idle; }));
        // The IR plays; the editor keeps the older analysis.
        CHECK (setup.manager.status() == SimulationManager::Status::ready);
        CHECK (setup.manager.analysisCount() == 1);
        CHECK (setup.manager.latestAnalysis() == first);
        const auto offered = setup.manager.offeredSettings();
        REQUIRE (offered.has_value());
        CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, otherRoom()));
    }
}

TEST_CASE ("Simulation manager: a newer request stops the analysis part way", "[plugin][simulation][analysis]")
{
    // The third point where the first analysis may stop makes a request: for
    // another room, or for the same IR again.
    const auto setupWith = [] (std::function<SimulationSettings()> next, std::atomic<SimulationManager*>& target, std::atomic<int>& points) {
        auto options = testOptions();
        options.analysisStopPointHook = [&target, &points, next] {
            if (points.fetch_add (1) == 2)
                target.load()->setSettings (next());
        };
        return options;
    };

    SECTION ("another room: its analysis is published, the first is not")
    {
        std::atomic<SimulationManager*> target { nullptr };
        std::atomic<int> points { 0 };
        ConvolutionEngine engine;
        engine.prepare (spec48k.sampleRateHz, spec48k.maximumBlockSize, spec48k.numChannels);
        SimulationManager manager (engine, setupWith (otherRoom, target, points));
        target = &manager;
        manager.setSettings (quickSettings());
        manager.setAudioSpec (spec48k);
        REQUIRE (eventually ([&] { return manager.analysisCount() == 1 && manager.stage() == Stage::idle; }));
        CHECK (manager.stoppedAnalysisCount() == 1);
        CHECK (manager.builtSlotCount() == 2);
        const auto analysis = manager.latestAnalysis();
        REQUIRE (analysis != nullptr);
        CHECK (spatial::plugin::sameImpulseResponseInputs (analysis->settings, otherRoom()));
        CHECK (analysis->generation == manager.latestRequestedGeneration());
        // The first analysis stopped at its third point; the second ran
        // through all of them (more than three).
        CHECK (points.load() > 6);
    }
    SECTION ("the same IR: the stopped analysis is made again for it")
    {
        std::atomic<SimulationManager*> target { nullptr };
        std::atomic<int> points { 0 };
        ConvolutionEngine engine;
        engine.prepare (spec48k.sampleRateHz, spec48k.maximumBlockSize, spec48k.numChannels);
        SimulationManager manager (engine, setupWith (quickSettings, target, points));
        target = &manager;
        manager.setSettings (quickSettings());
        manager.setAudioSpec (spec48k);
        REQUIRE (eventually ([&] {
            return manager.analysisCount() == 1 && manager.stage() == Stage::idle && manager.completedGeneration() == manager.latestRequestedGeneration();
        }));
        CHECK (manager.stoppedAnalysisCount() == 1);
        CHECK (manager.builtSlotCount() == 1);
        const auto analysis = manager.latestAnalysis();
        REQUIRE (analysis != nullptr);
        CHECK (analysis->generation == manager.offeredGeneration());
        CHECK (manager.offeredGeneration() < manager.latestRequestedGeneration());
    }
}

TEST_CASE ("Simulation manager: an analysis skipped for a request with the same IR is made for that request", "[plugin][simulation][analysis]")
{
    std::atomic<SimulationManager*> manager { nullptr };
    std::atomic<int> analysisStages { 0 };
    Setup setup ([&] (Stage stage, const SimulationManager::StageContext&) {
        // The first analysis stage asks for the same settings again (an edit
        // and its undo, say), so the first analysis is skipped.
        if (stage == Stage::analysis && analysisStages.fetch_add (1) == 0)
            manager.load()->setSettings (quickSettings());
        return true;
    });
    manager = &setup.manager;
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);
    REQUIRE (eventually ([&] {
        return setup.manager.completedGeneration() == setup.manager.latestRequestedGeneration() && setup.manager.stage() == Stage::idle
            && analysisStages.load() >= 2;
    }));

    // One slot, and its analysis, though the first IR's analysis was skipped
    // and the second request made no IR.
    CHECK (setup.manager.builtSlotCount() == 1);
    CHECK (setup.manager.analysisCount() == 1);
    const auto analysis = setup.manager.latestAnalysis();
    REQUIRE (analysis != nullptr);
    CHECK (analysis->generation == setup.manager.offeredGeneration());
    CHECK (setup.manager.offeredGeneration() < setup.manager.latestRequestedGeneration());
    CHECK (spatial::plugin::sameImpulseResponseInputs (analysis->settings, quickSettings()));

    // A third request with the same IR keeps that analysis.
    setup.manager.setSettings (quickSettings());
    REQUIRE (eventually ([&] { return setup.manager.completedGeneration() == setup.manager.latestRequestedGeneration() && setup.manager.stage() == Stage::idle; }));
    CHECK (setup.manager.analysisCount() == 1);
    CHECK (setup.manager.latestAnalysis() == analysis);
}

TEST_CASE ("Simulation manager: errors carry their reason, and a later success clears it", "[plugin][simulation]")
{
    using Reason = SimulationManager::ErrorReason;
    SECTION ("a stage that fails")
    {
        std::atomic<bool> fail { true };
        Setup setup ([&] (Stage stage, const SimulationManager::StageContext&) { return ! (stage == Stage::impulseResponse && fail.load()); });
        setup.manager.setSettings (quickSettings());
        setup.manager.setAudioSpec (spec48k);
        REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::failed);
        CHECK (setup.manager.status() == SimulationManager::Status::error);
        CHECK (setup.manager.errorReason() == Reason::stageFailed);

        fail = false;
        setup.manager.setSettings (otherRoom());
        REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::ready);
        CHECK (setup.manager.errorReason() == Reason::none);
    }
    SECTION ("a scene that breaks the position constraints")
    {
        Setup setup;
        auto settings = quickSettings();
        // The listener on the source: not allowed (acoustic-model.md 1.1),
        // and the manager does not move it.
        settings.scene.listener.positionM = settings.scene.source.positionM;
        setup.manager.setSettings (settings);
        setup.manager.setAudioSpec (spec48k);
        REQUIRE (setup.manager.waitForImpulseResponse() == WaitResult::failed);
        CHECK (setup.manager.errorReason() == Reason::sceneRejected);
    }
    SECTION ("waiting without a request")
    {
        Setup setup;
        CHECK (setup.manager.waitForImpulseResponse() == WaitResult::noRequest);
        CHECK (setup.manager.errorReason() == Reason::noRequest);
    }
    SECTION ("a stalled stage")
    {
        Setup setup (hang (Stage::impulseResponse), Limits::short_);
        setup.manager.setSettings (quickSettings());
        setup.manager.setAudioSpec (spec48k);
        CHECK (setup.manager.waitForImpulseResponse() == WaitResult::stalled);
        CHECK (setup.manager.errorReason() == Reason::stalled);
    }
}

TEST_CASE ("Simulation manager: the ray tracing progress goes from 0 to 1", "[plugin][simulation]")
{
    std::vector<double> seen;
    std::mutex seenMutex;
    std::atomic<SimulationManager*> manager { nullptr };
    // The hook of the ray tracing stage runs before the tracing starts.
    Setup setup ([&] (Stage stage, const SimulationManager::StageContext&) {
        if (stage == Stage::impulseResponse)
        {
            const std::scoped_lock lock (seenMutex);
            seen.push_back (manager.load()->rayTracingProgress());
        }
        return true;
    });
    manager = &setup.manager;
    setup.manager.setSettings (quickSettings());
    setup.manager.setAudioSpec (spec48k);

    std::vector<double> during;
    while (setup.manager.completedGeneration() < setup.manager.latestRequestedGeneration() || setup.manager.latestRequestedGeneration() == 0)
    {
        const auto progress = setup.manager.rayTracingProgress();
        CHECK (progress >= 0.0);
        CHECK (progress <= 1.0);
        during.push_back (progress);
        std::this_thread::sleep_for (1ms);
    }
    CHECK (std::is_sorted (during.begin(), during.end()));
    const std::scoped_lock lock (seenMutex);
    REQUIRE_FALSE (seen.empty());
    // After the ray tracing, the progress is complete.
    CHECK (seen.front() >= 1.0);
}

// Run in the tsan build: the editor reads the analysis on the message thread
// while the management thread replaces it.
TEST_CASE ("Simulation manager: reading the analysis while the manager replaces it is safe", "[plugin][simulation][analysis]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);

    std::atomic<bool> done { false };
    std::atomic<std::size_t> reads { 0 };
    std::atomic<float> sink { 0.0f };
    std::thread reader ([&] {
        while (! done.load())
        {
            if (const auto analysis = manager.latestAnalysis())
            {
                // Touch the data the editor draws.
                auto sum = 0.0f;
                for (const auto& envelope : analysis->late)
                    for (const auto value : envelope.maximum)
                        sum += value;
                for (const auto& edc : analysis->acoustic.decay.edcDb)
                    if (! edc.empty())
                        sum += edc.back();
                sink.store (sum, std::memory_order_relaxed);
                reads.fetch_add (1u);
            }
            std::this_thread::yield();
        }
    });

    for (auto round = 0; round < 4; ++round)
    {
        const auto before = manager.analysisCount();
        manager.setSettings (round % 2 == 0 ? quickSettings() : otherRoom());
        REQUIRE (eventually ([&] { return manager.analysisCount() > before; }));
    }
    done = true;
    reader.join();
    CHECK (reads.load() > 0u);
    CHECK (manager.analysisCount() == 4);
}
