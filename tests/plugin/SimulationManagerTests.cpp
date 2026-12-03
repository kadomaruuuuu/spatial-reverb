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
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <memory>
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
