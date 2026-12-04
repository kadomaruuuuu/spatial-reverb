// Tests of the paths the room view draws and of the requests a drag makes
// (Step 8, docs/gui-design.md 3, docs/threading-model.md 2 and 3): the paths
// come from the simulation's own image sources and rays; drag requests let a
// running drag request finish, so that the IR follows a drag
// (development-plan.md 4, risk 20); a drag request's IR is not analysed; the
// processor paces a drag's requests and requests the chosen quality when the
// pointer goes up.
//
// The test thread plays the audio side where an IR has to be adopted.

#include "AudioThread.h"
#include "DisplayPaths.h"
#include "PluginProcessor.h"
#include "SimulationManager.h"
#include "TestTimeLimits.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <juce_events/juce_events.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <thread>
#include <vector>

using Catch::Approx;
using spatial::plugin::AudioSpec;
using spatial::plugin::ConvolutionEngine;
using spatial::plugin::DisplayPaths;
using spatial::plugin::PathsState;
using spatial::plugin::RayTracingPool;
using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;
using RequestKind = SimulationManager::RequestKind;
using Stage = SimulationManager::Stage;
using WaitResult = SimulationManager::WaitResult;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace
{

// Room 03 at Draft quality, a 0.3 s IR, the speaker playback.
SimulationSettings quickSettings()
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.3;
    settings.playback = spatial::PlaybackMode::speakers;
    return settings;
}

// The settings turned by `step` x 3 degrees: another ray tracing.
SimulationSettings turned (int step)
{
    auto settings = quickSettings();
    settings.scene.listener.orientation.yawDegrees += 3.0 * step;
    return settings;
}

constexpr AudioSpec spec48k { 48000.0, 256, 2 };

std::shared_ptr<RayTracingPool> testPool()
{
    static const auto pool = std::make_shared<RayTracingPool> (4u);
    return pool;
}

struct Setup
{
    explicit Setup (SimulationManager::StageHook hook = {}) : manager (engine, options (std::move (hook)))
    {
        engine.prepare (spec48k.sampleRateHz, spec48k.maximumBlockSize, spec48k.numChannels);
    }

    static SimulationManager::Options options (SimulationManager::StageHook hook)
    {
        SimulationManager::Options result;
        result.timeouts.stage = spatial::test::generousLimit;
        result.timeouts.convolverPreparation = spatial::test::generousLimit;
        result.stageHook = std::move (hook);
        result.pool = testPool();
        result.assertOnDesignErrors = false;
        return result;
    }

    // One block of silence, as the audio thread: takes an offered slot.
    void processBlock()
    {
        const float* input[] { silence.data(), silence.data() };
        float* output[] { left.data(), right.data() };
        engine.process (input, output, 256, 1.0f, 1.0f, manager.minValidGeneration());
    }

    ConvolutionEngine engine;
    SimulationManager manager;
    std::vector<float> silence = std::vector<float> (256, 0.0f);
    std::vector<float> left = std::vector<float> (256);
    std::vector<float> right = std::vector<float> (256);
};

// Makes the ray tracing take at least `duration`, ending early when the job
// must stop (as a long ray tracing does).
SimulationManager::StageHook slowRayTracing (std::chrono::milliseconds duration)
{
    return [=] (Stage stage, const SimulationManager::StageContext& context) {
        if (stage != Stage::rayTracing)
            return true;
        const auto end = Clock::now() + duration;
        while (Clock::now() < end && ! context.shouldStop())
        {
            context.heartbeat();
            std::this_thread::sleep_for (2ms);
        }
        return true;
    };
}

// Polls until the condition holds, at most the generous limit (120 s; the
// limits are not what these tests are about).
template <typename Condition>
bool eventually (Condition condition, std::chrono::milliseconds limit = spatial::test::generousLimit)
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

double lengthM (const spatial::Vec3& a, const spatial::Vec3& b)
{
    return std::sqrt ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

// True when the point lies on the plane of the face (within `toleranceM`).
bool onFace (const spatial::Vec3& point, spatial::Face face, const spatial::RoomDimensions& room, double toleranceM)
{
    using spatial::Face;
    switch (face)
    {
        case Face::left:
            return std::abs (point.x) <= toleranceM;
        case Face::right:
            return std::abs (point.x - room.widthM) <= toleranceM;
        case Face::front:
            return std::abs (point.y) <= toleranceM;
        case Face::back:
            return std::abs (point.y - room.depthM) <= toleranceM;
        case Face::floor:
            return std::abs (point.z) <= toleranceM;
        case Face::ceiling:
            return std::abs (point.z - room.heightM) <= toleranceM;
    }
    return false;
}

// Exactly the same value (the warnings forbid == on floating point).
bool same (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

bool samePoint (const spatial::Vec3& a, const spatial::Vec3& b)
{
    return same (a.x, b.x) && same (a.y, b.y) && same (a.z, b.z);
}

void requireSameRays (const std::vector<spatial::RayPath>& actual, const std::vector<spatial::RayPath>& expected)
{
    REQUIRE (actual.size() == expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i)
    {
        CAPTURE (i);
        CHECK (actual[i].ray == expected[i].ray);
        CHECK (actual[i].end == expected[i].end);
        CHECK (actual[i].faces == expected[i].faces);
        CHECK (actual[i].diffuse == expected[i].diffuse);
        REQUIRE (actual[i].pointsM.size() == expected[i].pointsM.size());
        for (std::size_t p = 0; p < actual[i].pointsM.size(); ++p)
            CHECK (samePoint (actual[i].pointsM[p], expected[i].pointsM[p]));
    }
}

// The time frame the ray tracing of the settings uses (after clamping).
spatial::IrTimeFrame tracedTimeFrame (const SimulationSettings& settings)
{
    const spatial::RayTracer tracer (settings.scene, spatial::plugin::makeRayTracingSettings (settings));
    return tracer.settings().timeFrame;
}

} // namespace

TEST_CASE ("Display paths: the direct sound and the strongest early reflections come from the IR's image sources", "[plugin][paths]")
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.irLengthSeconds = GENERATE (2.0, 0.05);
    CAPTURE (settings.irLengthSeconds);
    const auto rayTracing = spatial::plugin::makeRayTracingSettings (settings);
    const auto frame = tracedTimeFrame (settings);
    const auto images = spatial::impulseResponseImageSources (settings.scene, rayTracing);
    REQUIRE (! images.empty());
    const auto paths = spatial::plugin::makeDisplayPaths (settings, images, {}, frame, 42);
    const auto& room = settings.scene.room.dimensions();
    const auto& sourceM = settings.scene.source.positionM;
    const auto& listenerM = settings.scene.listener.positionM;
    const auto speedOfSound = settings.scene.medium.speedOfSound();

    CHECK (paths.generation == 42);
    CHECK (spatial::plugin::pathsState (paths, settings) == PathsState::current);

    // The direct sound: the straight line, at t_wet of its own arrival.
    REQUIRE (paths.direct.has_value());
    CHECK (paths.direct->order == 0);
    REQUIRE (paths.direct->pointsM.size() == 2);
    CHECK (samePoint (paths.direct->pointsM.front(), sourceM));
    CHECK (samePoint (paths.direct->pointsM.back(), listenerM));
    CHECK (paths.direct->pathLengthM == Approx (lengthM (sourceM, listenerM)).epsilon (1e-12));
    CHECK (paths.direct->arrivalSeconds == Approx (paths.direct->pathLengthM / speedOfSound - frame.originSeconds).margin (1e-12));

    // The reflections that sound within T_ir, counted independently.
    std::vector<double> audibleEnergies;
    for (const auto& image : images)
        if (image.order > 0 && spatial::plugin::imageEnergy (image) > 0.0 && image.arrivalTimeSeconds - frame.originSeconds < frame.lengthSeconds)
            audibleEnergies.push_back (spatial::plugin::imageEnergy (image));
    CHECK (paths.audibleReflectionCount == audibleEnergies.size());
    REQUIRE (paths.reflections.size() == std::min (audibleEnergies.size(), spatial::plugin::drawnReflectionCount));
    if (settings.irLengthSeconds > 1.0)
        CHECK (paths.reflections.size() == spatial::plugin::drawnReflectionCount);

    // The strongest of them, strongest first: none left out is stronger
    // than the weakest drawn.
    std::sort (audibleEnergies.begin(), audibleEnergies.end(), std::greater<>());
    for (std::size_t i = 0; i < paths.reflections.size(); ++i)
    {
        CAPTURE (i);
        CHECK (same (paths.reflections[i].energy, audibleEnergies[i]));
    }

    for (const auto& reflection : paths.reflections)
    {
        CAPTURE (reflection.order, reflection.pathLengthM);
        // The image it was drawn from: the same order, length, energy and
        // path (images mirrored the other way round, floor then ceiling and
        // ceiling then floor, can share the length and the energy).
        const auto image = std::find_if (images.begin(), images.end(), [&] (const spatial::ImageSource& candidate) {
            if (candidate.order != reflection.order || ! same (candidate.pathLengthM, reflection.pathLengthM)
                || ! same (spatial::plugin::imageEnergy (candidate), reflection.energy))
                return false;
            const auto points = spatial::reflectionPath (room, candidate, listenerM).pointsM;
            return std::equal (points.begin(), points.end(), reflection.pointsM.begin(), reflection.pointsM.end(), samePoint);
        });
        REQUIRE (image != images.end());
        // It arrives within T_ir, when the IR puts it.
        CHECK (same (reflection.arrivalSeconds, image->arrivalTimeSeconds - frame.originSeconds));
        CHECK (reflection.arrivalSeconds < frame.lengthSeconds);
        CHECK (reflection.arrivalSeconds == Approx (reflection.pathLengthM / speedOfSound - frame.originSeconds).margin (1e-12));

        // The polyline: the source, one point on a face per reflection, the
        // listener; as long as the image's path.
        const auto expected = spatial::reflectionPath (room, *image, listenerM);
        REQUIRE (reflection.pointsM.size() == static_cast<std::size_t> (reflection.order) + 2);
        REQUIRE (expected.faces.size() == static_cast<std::size_t> (reflection.order));
        CHECK (samePoint (reflection.pointsM.front(), sourceM));
        CHECK (samePoint (reflection.pointsM.back(), listenerM));
        auto polylineM = 0.0;
        for (std::size_t p = 1; p < reflection.pointsM.size(); ++p)
            polylineM += lengthM (reflection.pointsM[p - 1], reflection.pointsM[p]);
        CHECK (polylineM == Approx (reflection.pathLengthM).epsilon (1e-9));
        for (std::size_t p = 1; p + 1 < reflection.pointsM.size(); ++p)
        {
            const auto& point = reflection.pointsM[p];
            CHECK (onFace (point, expected.faces[p - 1], room, 1e-9));
            CHECK (point.x >= -1e-9);
            CHECK (point.x <= room.widthM + 1e-9);
            CHECK (point.y >= -1e-9);
            CHECK (point.y <= room.depthM + 1e-9);
            CHECK (point.z >= -1e-9);
            CHECK (point.z <= room.heightM + 1e-9);
        }
    }
}

TEST_CASE ("Display paths: paths of another scene are told from paths of other conditions", "[plugin][paths]")
{
    const auto state = [] (const SimulationSettings& madeWith, const SimulationSettings& requested) {
        const auto paths = spatial::plugin::makeDisplayPaths (madeWith, {}, {}, tracedTimeFrame (madeWith), 1);
        return spatial::plugin::pathsState (paths, requested);
    };
    const auto settings = quickSettings();
    CHECK (state (settings, settings) == PathsState::current);

    // The playback mode moves no path.
    auto other = settings;
    other.playback = spatial::PlaybackMode::headphones;
    CHECK (state (settings, other) == PathsState::current);

    // The same scene, other conditions: the rays (the quality, custom
    // counts), the reflections within the IR (its length), the details.
    for (auto change = 0; change < 5; ++change)
    {
        CAPTURE (change);
        other = settings;
        if (change == 0)
            other.quality = spatial::SimulationQuality::ultra;
        else if (change == 1)
            other.customRayCount = 50'000u;
        else if (change == 2)
            other.irLengthSeconds = 8.0;
        else if (change == 3)
            other.seed += 1;
        else
            other.imageSourceOrder = 2;
        CHECK (state (settings, other) == PathsState::otherConditions);
    }

    // A drag's paths are current while it drags, and not once the pointer
    // is up and the chosen conditions are requested.
    auto chosen = settings;
    chosen.quality = spatial::SimulationQuality::high;
    chosen.irLengthSeconds = 6.0;
    const auto drag = SpatialReverbProcessor::dragRequestSettings (chosen, 48000.0);
    CHECK (state (drag, drag) == PathsState::current);
    CHECK (state (drag, chosen) == PathsState::otherConditions);

    // Another scene, whatever the conditions.
    for (auto change = 0; change < 4; ++change)
    {
        CAPTURE (change);
        other = settings;
        if (change == 0)
            other.scene.source.positionM.x += 0.1;
        else if (change == 1)
            other.scene.listener.positionM.z += 0.1;
        else if (change == 2)
            other.scene.room.setMaterial (spatial::Face::floor, *spatial::findPresetMaterial ("carpet"));
        else
            other.scene.listener.orientation.yawDegrees += 10.0;
        CHECK (state (settings, other) == PathsState::otherScene);
        other.irLengthSeconds = 8.0;
        CHECK (state (settings, other) == PathsState::otherScene);
    }
}

TEST_CASE ("Simulation manager: the paths come from the ray tracing, before the audio settings too", "[plugin][simulation][paths]")
{
    Setup setup;
    auto& manager = setup.manager;
    const auto settings = quickSettings();
    manager.setSettings (settings);
    REQUIRE (eventually ([&] { return manager.pathsCount() == 1 && manager.stage() == Stage::idle; }));
    const auto paths = manager.latestPaths();
    REQUIRE (paths != nullptr);
    CHECK (paths->generation == manager.latestRequestedGeneration());
    CHECK (spatial::plugin::pathsState (*paths, settings) == PathsState::current);

    // The sample rays are the rays the ray tracing followed: the same as
    // tracing the first group again with the same settings.
    const auto rayTracing = spatial::plugin::makeRayTracingSettings (settings);
    CHECK (rayTracing.sampleRayCount == spatial::plugin::drawnRayCount);
    CHECK (rayTracing.sampleReflectionCount == spatial::plugin::drawnRayReflectionCount);
    const spatial::RayTracer tracer (settings.scene, rayTracing);
    auto retraced = tracer.traceGroup (0).samplePaths;
    REQUIRE (retraced.size() == spatial::plugin::drawnRayCount);
    requireSameRays (paths->rays, retraced);
    for (const auto& ray : paths->rays)
        CHECK (ray.diffuse.size() <= static_cast<std::size_t> (spatial::plugin::drawnRayReflectionCount));

    // The reflections are those of the IR's image sources.
    const auto expected = spatial::plugin::makeDisplayPaths (settings, spatial::impulseResponseImageSources (settings.scene, tracer.settings()), {},
                                                             tracer.settings().timeFrame, paths->generation);
    REQUIRE (paths->reflections.size() == expected.reflections.size());
    for (std::size_t i = 0; i < expected.reflections.size(); ++i)
    {
        CHECK (same (paths->reflections[i].pathLengthM, expected.reflections[i].pathLengthM));
        CHECK (same (paths->reflections[i].energy, expected.reflections[i].energy));
    }

    // The audio settings make the IR from the cached ray tracing; its paths
    // are published again under the new request.
    manager.setAudioSpec (spec48k);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle; }));
    CHECK (manager.rayTracingCount() == 1);
    CHECK (manager.pathsCount() == 2);
    CHECK (manager.latestPaths()->generation == manager.offeredGeneration());
    requireSameRays (manager.latestPaths()->rays, retraced);
}

TEST_CASE ("Simulation manager: drag requests let a running drag request finish, so the IR follows a drag (risk 20)", "[plugin][simulation][drag]")
{
    // Every ray tracing takes at least 150 ms; the drag asks for a new
    // position every 10 ms, much faster than that.
    Setup setup (slowRayTracing (150ms));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (quickSettings());
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle && manager.analysisCount() == 1; }));
    const auto builtBefore = manager.builtSlotCount();
    const auto adoptedBefore = setup.engine.adoptedGeneration();

    SECTION ("drag requests")
    {
        std::set<std::uint64_t> adopted;
        auto requests = 0;
        const auto limit = Clock::now() + spatial::test::generousLimit;
        // Until the sound has followed the drag 3 times.
        while (adopted.size() < 3 && Clock::now() < limit)
        {
            manager.setSettings (turned (++requests), RequestKind::drag);
            for (auto block = 0; block < 2; ++block)
            {
                setup.processBlock();
                if (setup.engine.adoptedGeneration() != adoptedBefore)
                    adopted.insert (setup.engine.adoptedGeneration());
            }
            std::this_thread::sleep_for (5ms);
        }
        CAPTURE (requests, adopted.size());
        CHECK (adopted.size() >= 3);
        // Positions in between were skipped: fewer IRs than requests.
        CHECK (manager.builtSlotCount() - builtBefore < requests);
        // No analysis during the drag.
        CHECK (manager.analysisCount() == 1);
        CHECK (manager.latestRequestIsDrag());

        // The pointer goes up: the chosen quality at the last position, with
        // its analysis.
        auto released = turned (requests);
        released.quality = spatial::SimulationQuality::normal;
        manager.setSettings (released);
        CHECK_FALSE (manager.latestRequestIsDrag());
        REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
        // The offer may wait while the last drag IR's switch rings out
        // (switches at least 100 ms apart): about 20 blocks.
        for (auto block = 0; block < 200 && setup.engine.adoptedGeneration() != manager.latestRequestedGeneration(); ++block)
            setup.processBlock();
        CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
        const auto offered = manager.offeredSettings();
        REQUIRE (offered.has_value());
        CHECK (offered->quality == spatial::SimulationQuality::normal);
        REQUIRE (eventually ([&] { return manager.analysisCount() == 2; }));
        CHECK (manager.latestAnalysis()->generation == manager.latestRequestedGeneration());
    }
    SECTION ("the same requests as ordinary requests (before Step 8): nothing reaches the audio until they stop")
    {
        auto requests = 0;
        const auto end = Clock::now() + 1500ms;
        while (Clock::now() < end)
        {
            manager.setSettings (turned (++requests));
            for (auto block = 0; block < 2; ++block)
                setup.processBlock();
            std::this_thread::sleep_for (5ms);
        }
        CAPTURE (requests);
        CHECK (manager.builtSlotCount() == builtBefore);
        CHECK (setup.engine.adoptedGeneration() == adoptedBefore);
        REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
        CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
    }
}

TEST_CASE ("Simulation manager: an ordinary request stops a drag request; a drag request does not", "[plugin][simulation][drag]")
{
    // The first ray tracing waits until the job must stop.
    std::atomic<int> rayTracings { 0 };
    Setup setup ([&] (Stage stage, const SimulationManager::StageContext& context) {
        if (stage == Stage::rayTracing && rayTracings.fetch_add (1) == 0)
            while (! context.shouldStop())
            {
                context.heartbeat();
                std::this_thread::sleep_for (2ms);
            }
        return true;
    });
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (turned (1), RequestKind::drag);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::rayTracing; }));

    // Newer drag requests wait for it.
    manager.setSettings (turned (2), RequestKind::drag);
    manager.setSettings (turned (3), RequestKind::drag);
    std::this_thread::sleep_for (200ms);
    CHECK (manager.stage() == Stage::rayTracing);
    CHECK (rayTracings.load() == 1);

    // The pointer goes up somewhere else: the drag request stops.
    manager.setSettings (turned (4));
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
    CHECK (manager.builtSlotCount() == 1);
    const auto offered = manager.offeredSettings();
    REQUIRE (offered.has_value());
    CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, turned (4)));
    // The first one was stopped, the waiting drag request was replaced by
    // the ordinary one.
    CHECK (rayTracings.load() == 2);
}

TEST_CASE ("Simulation manager: an ordinary request between two drag requests ends the first for good", "[plugin][simulation][drag]")
{
    // Drag request A makes its IR; the pointer goes up (an ordinary request)
    // and a new drag starts (drag request B) before A is done. A must not
    // reach the audio: its position (or playback mode) was replaced by the
    // ordinary request.
    std::atomic<bool> letGo { false };
    std::atomic<int> impulseResponses { 0 };
    std::atomic<int> rayTracings { 0 };
    Setup setup ([&] (Stage stage, const SimulationManager::StageContext& context) {
        // A waits in its IR stage until it must stop (or the test lets it
        // go); later ray tracings take 50 ms, so that the ordinary request is
        // still tracing when B comes.
        const auto first = (stage == Stage::impulseResponse && impulseResponses.fetch_add (1) == 0);
        const auto later = (stage == Stage::rayTracing && rayTracings.fetch_add (1) > 0);
        const auto end = Clock::now() + (first ? spatial::test::generousLimit : 50ms);
        while ((first || later) && ! letGo.load() && ! context.shouldStop() && Clock::now() < end)
        {
            context.heartbeat();
            std::this_thread::sleep_for (2ms);
        }
        return true;
    });
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (turned (1), RequestKind::drag);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::impulseResponse; }));

    // Up somewhere else, then a new drag.
    auto released = turned (2);
    released.playback = spatial::PlaybackMode::headphones;
    manager.setSettings (released);
    manager.setSettings (turned (3), RequestKind::drag);
    CHECK (manager.latestRequestIsDrag());
    // Long enough for A to go on if it were still wanted.
    std::this_thread::sleep_for (300ms);
    letGo.store (true);

    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle && manager.completedGeneration() == manager.latestRequestedGeneration(); }));
    // Only B's IR was built and offered.
    CHECK (manager.builtSlotCount() == 1);
    CHECK (manager.offeredGeneration() == manager.latestRequestedGeneration());
    const auto offered = manager.offeredSettings();
    REQUIRE (offered.has_value());
    CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, turned (3)));
    setup.processBlock();
    CHECK (setup.engine.adoptedGeneration() == manager.latestRequestedGeneration());
}

TEST_CASE ("Simulation manager: a drag request's IR is not analysed; a request for the same IR analyses it", "[plugin][simulation][drag][analysis]")
{
    Setup setup;
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    manager.setSettings (quickSettings(), RequestKind::drag);
    REQUIRE (manager.waitForImpulseResponse() == WaitResult::ready);
    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle; }));
    const auto dragGeneration = manager.offeredGeneration();
    CHECK (dragGeneration == manager.latestRequestedGeneration());
    CHECK (manager.analysisCount() == 0);
    CHECK (manager.latestAnalysis() == nullptr);

    // The pointer goes up at the same place, with the same quality: no new
    // IR, and that IR's analysis now.
    manager.setSettings (quickSettings());
    REQUIRE (eventually ([&] { return manager.analysisCount() == 1 && manager.stage() == Stage::idle; }));
    CHECK (manager.builtSlotCount() == 1);
    CHECK (manager.latestAnalysis()->generation == dragGeneration);
    CHECK (manager.offeredGeneration() == dragGeneration);
}

TEST_CASE ("Simulation manager: a drag's paths follow it while the audio takes no IR", "[plugin][simulation][drag][paths]")
{
    // The audio side never runs: offers replace each other, and the paths
    // still follow every computed position.
    Setup setup (slowRayTracing (40ms));
    auto& manager = setup.manager;
    manager.setAudioSpec (spec48k);
    auto requests = 0;
    std::set<std::uint64_t> generations;
    const auto limit = Clock::now() + spatial::test::generousLimit;
    while (generations.size() < 4 && Clock::now() < limit)
    {
        manager.setSettings (turned (++requests), RequestKind::drag);
        if (const auto paths = manager.latestPaths())
            generations.insert (paths->generation);
        std::this_thread::sleep_for (5ms);
    }
    CHECK (generations.size() >= 4);
    CHECK (setup.engine.adoptedGeneration() == 0);

    // When the drag stops, the paths are for its last position.
    REQUIRE (eventually ([&] { return manager.stage() == Stage::idle && manager.completedGeneration() == manager.latestRequestedGeneration(); }));
    const auto paths = manager.latestPaths();
    REQUIRE (paths != nullptr);
    CHECK (paths->generation == manager.latestRequestedGeneration());
    CHECK (spatial::plugin::pathsState (*paths, turned (requests)) == PathsState::current);
}

TEST_CASE ("Processor: a drag request is Draft, at most 2 s long at 48 kHz, without custom counts", "[plugin][drag]")
{
    auto settings = quickSettings();
    settings.quality = spatial::SimulationQuality::high;
    settings.customRayCount = 100'000u;
    settings.customMaxReflections = 300;
    settings.irLengthSeconds = 10.0;
    settings.playback = spatial::PlaybackMode::headphones;
    const auto drag = SpatialReverbProcessor::dragRequestSettings (settings, 48000.0);
    CHECK (drag.quality == spatial::SimulationQuality::draft);
    CHECK_FALSE (drag.customRayCount.has_value());
    CHECK_FALSE (drag.customMaxReflections.has_value());
    CHECK (same (drag.irLengthSeconds, SpatialReverbProcessor::dragMaxIrLengthSeconds));
    CHECK (drag.playback == spatial::PlaybackMode::headphones);
    CHECK (spatial::plugin::effectiveRayCounts (drag).rayCount == spatial::plugin::effectiveRayCounts (quickSettings()).rayCount);
    // The scene is the same.
    auto expected = drag;
    expected.quality = settings.quality;
    expected.customRayCount = settings.customRayCount;
    expected.customMaxReflections = settings.customMaxReflections;
    expected.irLengthSeconds = settings.irLengthSeconds;
    CHECK (spatial::plugin::sameImpulseResponseInputs (expected, settings));

    // A shorter IR stays as it is.
    settings.irLengthSeconds = 1.25;
    CHECK (same (SpatialReverbProcessor::dragRequestSettings (settings, 48000.0).irLengthSeconds, 1.25));

    // Above 48 kHz, as many samples as 2 s at 48 kHz (Step 10); at and below
    // 48 kHz, and before the sample rate is known, 2 s.
    settings.irLengthSeconds = 10.0;
    const auto limitAt = [&] (double rate) { return SpatialReverbProcessor::dragRequestSettings (settings, rate).irLengthSeconds; };
    CHECK (same (limitAt (96000.0), 1.0));
    CHECK (same (limitAt (192000.0), 0.5));
    CHECK (same (limitAt (88200.0), 2.0 * 48000.0 / 88200.0));
    CHECK (same (limitAt (48000.0), 2.0));
    CHECK (same (limitAt (44100.0), 2.0));
    CHECK (same (limitAt (0.0), 2.0));
    settings.irLengthSeconds = 0.8;
    CHECK (same (limitAt (96000.0), 0.8));
}

namespace
{

void runMessageLoopFor (std::chrono::milliseconds duration, const std::function<void()>& each = {})
{
    const auto end = Clock::now() + duration;
    while (Clock::now() < end)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (2);
        if (each)
            each();
    }
}

// The settings with the source moved by `step` x 2 cm along x.
SimulationSettings movedSource (const SimulationSettings& settings, int step)
{
    auto result = settings;
    auto target = settings.scene.source.positionM;
    target.x += 0.02 * step;
    result.scene = spatial::applyDragConstraints (settings.scene, spatial::MovedObject::source, target);
    return result;
}

} // namespace

TEST_CASE ("Processor: at 96 kHz a drag request's IR is at most 1 s", "[plugin][drag]")
{
    SpatialReverbProcessor processor;
    auto& manager = processor.simulation();
    auto start = processor.spaceSettings();
    start.irLengthSeconds = 6.0;
    processor.setSpaceSettingsNow (start);
    processor.prepareToPlay (96000.0, 256);
    REQUIRE (same (processor.simulationSampleRateHz(), 96000.0));
    const auto before = manager.latestRequestedGeneration();

    processor.beginSpaceDrag();
    processor.dragSpaceSettings (movedSource (start, 5));
    REQUIRE (manager.latestRequestedGeneration() > before);
    CHECK (manager.latestRequestIsDrag());
    const auto requested = manager.settings();
    REQUIRE (requested.has_value());
    CHECK (same (requested->irLengthSeconds, 1.0));
    // The room view compares its paths with the same settings.
    CHECK (same (processor.requestedSpaceSettings().irLengthSeconds, 1.0));

    // The pointer goes up: the chosen length.
    processor.endSpaceDrag();
    CHECK (same (processor.requestedSpaceSettings().irLengthSeconds, 6.0));
    REQUIRE (eventually ([&] { return manager.settings().has_value() && ! manager.latestRequestIsDrag(); }));
    CHECK (same (manager.settings()->irLengthSeconds, 6.0));
    processor.releaseResources();
}

TEST_CASE ("Processor: a drag requests its position every 30 ms at most, and the chosen quality when the pointer goes up", "[plugin][drag]")
{
    SpatialReverbProcessor processor;
    auto& manager = processor.simulation();
    auto start = processor.spaceSettings();
    start.quality = spatial::SimulationQuality::normal;
    start.irLengthSeconds = 6.0;
    processor.setSpaceSettingsNow (start);
    const auto before = manager.latestRequestedGeneration();

    SECTION ("a drag that moves")
    {
        processor.beginSpaceDrag();
        CHECK (processor.isDraggingSpace());
        CHECK (manager.latestRequestedGeneration() == before);

        // A move every 2 ms for 600 ms.
        auto step = 0;
        auto last = start;
        std::vector<std::uint64_t> seen;
        const auto moveStart = Clock::now();
        runMessageLoopFor (600ms, [&] {
            last = movedSource (start, ++step);
            processor.dragSpaceSettings (last);
            // Every request of the drag is a drag request for a position of
            // the drag.
            if (manager.latestRequestedGeneration() != before && (seen.empty() || seen.back() != manager.latestRequestedGeneration()))
            {
                seen.push_back (manager.latestRequestedGeneration());
                CHECK (manager.latestRequestIsDrag());
            }
        });
        const auto movedMilliseconds = std::chrono::duration_cast<std::chrono::milliseconds> (Clock::now() - moveStart).count();
        const auto requests = manager.latestRequestedGeneration() - before;
        CAPTURE (step, requests, movedMilliseconds);
        // The first move is requested at once; then at most one request per
        // 30 ms, and the drag keeps requesting (no 250 ms quiet wait).
        CHECK (requests >= 1);
        CHECK (requests <= static_cast<std::uint64_t> (movedMilliseconds / SpatialReverbProcessor::dragRequestIntervalMilliseconds + 1));
        CHECK (requests >= 5);
        const auto requested = manager.settings();
        REQUIRE (requested.has_value());
        CHECK (requested->quality == spatial::SimulationQuality::draft);
        CHECK (same (requested->irLengthSeconds, SpatialReverbProcessor::dragMaxIrLengthSeconds));
        // The position is kept at once; the edit waits for the chosen
        // quality.
        CHECK (same (processor.spaceSettings().scene.source.positionM.x, last.scene.source.positionM.x));
        CHECK (processor.hasPendingSpaceRequest());

        // The pointer stops: the last position is requested within the
        // interval, still as a drag request.
        runMessageLoopFor (200ms);
        CHECK (manager.latestRequestIsDrag());
        CHECK (same (manager.settings()->scene.source.positionM.x, last.scene.source.positionM.x));
        const auto afterPause = manager.latestRequestedGeneration();
        runMessageLoopFor (100ms);
        CHECK (manager.latestRequestedGeneration() == afterPause);

        // The pointer goes up: the chosen quality and length, at once.
        processor.endSpaceDrag();
        CHECK_FALSE (processor.isDraggingSpace());
        CHECK (manager.latestRequestedGeneration() == afterPause + 1);
        CHECK_FALSE (manager.latestRequestIsDrag());
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        CHECK (manager.settings()->quality == spatial::SimulationQuality::normal);
        CHECK (same (manager.settings()->irLengthSeconds, 6.0));
        CHECK (same (manager.settings()->scene.source.positionM.x, last.scene.source.positionM.x));
        // Nothing more comes after it.
        runMessageLoopFor (350ms);
        CHECK (manager.latestRequestedGeneration() == afterPause + 1);
    }
    SECTION ("a drag that does not move requests nothing")
    {
        processor.beginSpaceDrag();
        runMessageLoopFor (100ms);
        processor.endSpaceDrag();
        runMessageLoopFor (350ms);
        CHECK (manager.latestRequestedGeneration() == before);
        CHECK_FALSE (processor.hasPendingSpaceRequest());
    }
}

TEST_CASE ("Processor: the sound follows a drag before the pointer goes up", "[plugin][drag]")
{
    SpatialReverbProcessor processor;
    auto start = processor.spaceSettings();
    start.quality = spatial::SimulationQuality::normal;
    processor.setSpaceSettingsNow (start);
    processor.prepareToPlay (48000.0, 256);
    auto& manager = processor.simulation();
    REQUIRE (eventually ([&] { return manager.completedGeneration() == manager.latestRequestedGeneration() && manager.stage() == Stage::idle; }));

    juce::AudioBuffer<float> buffer (2, 256);
    juce::MidiBuffer midi;
    const auto audioBlock = [&] {
        buffer.clear();
        spatial::test::runAsAudioThread ([&] { processor.processBlock (buffer, midi); });
    };
    for (auto block = 0; block < 4; ++block)
        audioBlock();
    const auto& engine = processor.wetProcessor().convolution();
    const auto adoptedBefore = engine.adoptedGeneration();

    // A drag back and forth, until the sound has followed it twice.
    processor.beginSpaceDrag();
    std::set<std::uint64_t> adopted;
    auto step = 0;
    const auto limit = Clock::now() + spatial::test::generousLimit;
    while (adopted.size() < 2 && Clock::now() < limit)
    {
        runMessageLoopFor (10ms, [&] {
            ++step;
            processor.dragSpaceSettings (movedSource (start, (step / 50) % 2 == 0 ? step % 50 : 50 - step % 50));
        });
        audioBlock();
        if (engine.adoptedGeneration() != adoptedBefore)
            adopted.insert (engine.adoptedGeneration());
    }
    CHECK (adopted.size() >= 2);
    CHECK (processor.isDraggingSpace());
    const auto offered = manager.offeredSettings();
    REQUIRE (offered.has_value());
    CHECK (offered->quality == spatial::SimulationQuality::draft);

    // Up: the chosen quality reaches the audio.
    processor.endSpaceDrag();
    const auto released = manager.latestRequestedGeneration();
    REQUIRE (eventually ([&] { return manager.completedGeneration() == released; }));
    // Switches are at least 100 ms apart while a slot rings out: about 20
    // blocks.
    for (auto block = 0; block < 200 && engine.adoptedGeneration() != released; ++block)
        audioBlock();
    CHECK (engine.adoptedGeneration() == released);
    CHECK (manager.offeredSettings()->quality == spatial::SimulationQuality::normal);
    processor.releaseResources();
}
