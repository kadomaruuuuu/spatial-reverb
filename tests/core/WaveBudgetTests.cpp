// Tests of the budget and the cache of the wave simulation (LF-Step 5b;
// docs/wave-acoustics-design.md 6, 7; docs/wave-acoustics-validation.md 7,
// items 4 and 5).

#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdParallelSolver.h>
#include <spatial/SimulationCache.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace
{
using spatial::Vec3;

spatial::AcousticMaterial preset (const char* id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

std::array<spatial::AcousticMaterial, spatial::faceCount> uniformMaterials (const spatial::AcousticMaterial& material)
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (material);
    return materials;
}

spatial::SimulationScene makeScene (const spatial::RoomDimensions& size, const spatial::AcousticMaterial& material, const Vec3& source,
                                    const Vec3& listener)
{
    spatial::SimulationScene scene { spatial::RoomModel (size, uniformMaterials (material)), {}, {}, spatial::Medium() };
    scene.source.positionM = source;
    scene.listener.positionM = listener;
    return scene;
}

spatial::WaveImpulseResponseSettings makeSettings (double maximumFrequencyHz, double lengthSeconds)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = maximumFrequencyHz;
    settings.lengthSeconds = lengthSeconds;
    return settings;
}

// A small request: two receivers, plasterboard on every face.
spatial::WaveFieldRequest makeRequest()
{
    spatial::WaveFieldRequest request;
    request.room = { 3.1, 2.4, 2.2 };
    request.materials = uniformMaterials (preset ("plasterboard"));
    request.speedOfSoundMetresPerSecond = 343.0;
    request.sourcePositionM = { 0.47, 0.33, 0.29 };
    request.receiverPositionsM = { { 2.61, 1.93, 1.71 }, { 1.5, 0.1, 2.1 } };
    request.maximumFrequencyHz = 150.0;
    request.pointsPerWavelength = 8.0;
    request.durationSeconds = 0.1;
    return request;
}

// A completed result of this code's version with the given number of
// samples in each of its signals (for the cache's own checks).
spatial::WaveFieldResult fakeResult (std::size_t samples, double value = 1.0)
{
    spatial::WaveFieldResult result;
    result.receiverSignals = { std::vector<double> (samples, value) };
    result.completed = true;
    result.solverVersion = spatial::waveFieldSolverVersion;
    return result;
}

void checkSameResponse (const spatial::WaveImpulseResponse& a, const spatial::WaveImpulseResponse& b)
{
    REQUIRE (a.accepted);
    REQUIRE (b.accepted);
    CHECK (a.sampleRateHz == b.sampleRateHz);
    CHECK (a.band.lowerHz == b.band.lowerHz);
    CHECK (a.band.flatUpperHz == b.band.flatUpperHz);
    CHECK (a.band.upperHz == b.band.upperHz);
    CHECK (a.internalSampleRateHz == b.internalSampleRateHz);
    CHECK (a.internalSignals == b.internalSignals);
    CHECK (a.channels == b.channels);
}
} // namespace

// Validation 7, item 4: the grids and the steps of the estimate are those
// of the run, to the cell and the step.
TEST_CASE ("Wave field estimate counts the cells and steps of the run", "[fdtd][budget]")
{
    struct Case
    {
        const char* name;
        spatial::WaveFieldRequest request;
    };
    std::vector<Case> cases;
    cases.push_back ({ "plasterboard", makeRequest() });
    {
        auto request = makeRequest();
        request.freeFieldReference = true;
        cases.push_back ({ "with the reference", request });
    }
    {
        // Rigid floor and ceiling: their cells are not wall cells.
        auto request = makeRequest();
        request.materials[spatial::faceIndex (spatial::Face::floor)] = {};
        request.materials[spatial::faceIndex (spatial::Face::ceiling)] = {};
        request.materials[spatial::faceIndex (spatial::Face::left)] = preset ("carpet");
        request.maximumFrequencyHz = 220.0;
        cases.push_back ({ "two rigid faces", request });
    }
    {
        // Rigid everywhere: no wall cell.
        auto request = makeRequest();
        request.materials = {};
        cases.push_back ({ "rigid", request });
    }
    {
        // One cell high: both faces of the z axis are on the same cell.
        auto request = makeRequest();
        request.room = { 3.1, 2.4, 0.2 };
        request.sourcePositionM.z = 0.1;
        request.receiverPositionsM = { { 2.61, 1.93, 0.1 } };
        request.materials[spatial::faceIndex (spatial::Face::ceiling)] = {};
        cases.push_back ({ "one cell high", request });
    }

    for (const auto& [name, request] : cases)
    {
        INFO (name);
        const auto estimate = spatial::estimateWaveField (request);
        REQUIRE (estimate.has_value());
        CHECK (estimate->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);

        std::size_t progressCalls = 0;
        const auto result = spatial::simulateWaveField (request, {}, [&progressCalls] (double) { ++progressCalls; });
        REQUIRE (result.has_value());
        REQUIRE (result->completed);
        CHECK (progressCalls > 0);

        CHECK (estimate->grid.cellCounts == result->grid.cellCounts);
        CHECK (estimate->grid.cellCount == result->grid.cellCount);
        CHECK (estimate->grid.memoryBytes == result->grid.memoryBytes);
        CHECK (estimate->steps == result->receiverSignals[0].size());
        // The simulation's own rate, shown before a run (LF-Step 7).
        CHECK (estimate->sampleRateHz == result->sampleRateHz);
        CHECK (estimate->referenceGrid.cellCounts == result->freeFieldGrid.cellCounts);
        CHECK (estimate->referenceGrid.cellCount == result->freeFieldGrid.cellCount);
        CHECK (estimate->referenceSteps == result->freeFieldSamples);
        if (request.freeFieldReference)
            CHECK (estimate->referenceSteps == result->freeFieldSignals[0].size());
        const auto updates = static_cast<std::uint64_t> (result->grid.cellCount) * result->receiverSignals[0].size()
                             + static_cast<std::uint64_t> (result->freeFieldGrid.cellCount) * result->freeFieldSamples;
        CHECK (estimate->cellUpdates == updates);

        // The wall cells and faces: the solver's wall state is 3 doubles per
        // branch, wall face by wall face.
        const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond,
                                                     { request.maximumFrequencyHz, request.pointsPerWavelength });
        REQUIRE (grid.has_value());
        spatial::FdtdWalls walls;
        std::size_t expectedState = 0;
        for (std::size_t face = 0; face < spatial::faceCount; ++face)
        {
            walls[face] = result->walls[face].fit.admittance;
            const auto axis = face / 2;
            const auto across = grid->cellCount ((axis + 1) % 3) * grid->cellCount ((axis + 2) % 3);
            if (! walls[face].rigid())
                expectedState += 3 * walls[face].branches.size() * across;
        }
        const spatial::FdtdParallelSolver solver (*grid, walls, 1);
        CHECK (solver.wallStateSize() == expectedState);
        const auto branchesAtMost = estimate->wallFaceCount * spatial::BoundaryFit::maxBranches * 3;
        CHECK (solver.wallStateSize() <= branchesAtMost);
    }
}

TEST_CASE ("Wave field estimate counts wall cells and faces", "[fdtd][budget]")
{
    auto request = makeRequest();
    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    const auto nx = grid->cellCount (0);
    const auto ny = grid->cellCount (1);
    const auto nz = grid->cellCount (2);

    // Every face absorbing: the shell of the box.
    auto estimate = spatial::estimateWaveField (request);
    REQUIRE (estimate.has_value());
    CHECK (estimate->wallCellCount == nx * ny * nz - (nx - 2) * (ny - 2) * (nz - 2));
    CHECK (estimate->wallFaceCount == 2 * (ny * nz + nx * nz + nx * ny));

    // Only the left face absorbing.
    request.materials = {};
    request.materials[spatial::faceIndex (spatial::Face::left)] = preset ("carpet");
    estimate = spatial::estimateWaveField (request);
    REQUIRE (estimate.has_value());
    CHECK (estimate->wallCellCount == ny * nz);
    CHECK (estimate->wallFaceCount == ny * nz);

    // Nothing absorbing.
    request.materials = {};
    estimate = spatial::estimateWaveField (request);
    REQUIRE (estimate.has_value());
    CHECK (estimate->wallCellCount == 0);
    CHECK (estimate->wallFaceCount == 0);
}

TEST_CASE ("Wave field estimate refuses what the simulation refuses", "[fdtd][budget]")
{
    auto request = makeRequest();
    request.receiverPositionsM.clear();
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());

    request = makeRequest();
    request.sourcePositionM.x = -0.1;
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());

    request = makeRequest();
    request.durationSeconds = 0.0;
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());

    request = makeRequest();
    request.threadCount = 0;
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());

    request = makeRequest();
    request.materials[2].absorption[1] = -0.1;
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());
    request.materials[2].absorption[1] = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());

    request = makeRequest();
    request.freeFieldReference = true;
    request.freeFieldTailMultiple = 0.5;
    CHECK_FALSE (spatial::estimateWaveField (request).has_value());
}

// Validation 7, item 4: a request over its budget is refused before it
// starts: no progress, no keepGoing, and the reason in the estimate.
TEST_CASE ("Wave field budget refuses a request over it before it starts", "[fdtd][budget]")
{
    auto request = makeRequest();
    request.freeFieldReference = true;
    const auto estimate = spatial::estimateWaveField (request);
    REQUIRE (estimate.has_value());
    REQUIRE (estimate->cellUpdates > 1);
    REQUIRE (estimate->memoryBytes > 1);

    std::size_t calls = 0;
    const auto keepGoing = [&calls] {
        ++calls;
        return true;
    };
    const auto progress = [&calls] (double) { ++calls; };

    SECTION ("cell updates")
    {
        request.budget.maxCellUpdates = estimate->cellUpdates - 1;
        const auto over = spatial::estimateWaveField (request);
        REQUIRE (over.has_value());
        CHECK (over->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
        CHECK (over->cellUpdates == estimate->cellUpdates);
        CHECK_FALSE (spatial::simulateWaveField (request, keepGoing, progress).has_value());
        CHECK (calls == 0);

        // At the limit it runs.
        request.budget.maxCellUpdates = estimate->cellUpdates;
        CHECK (spatial::estimateWaveField (request)->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
        const auto result = spatial::simulateWaveField (request, keepGoing, progress);
        REQUIRE (result.has_value());
        CHECK (result->completed);
        CHECK (calls > 0);
    }
    SECTION ("memory, which comes first")
    {
        request.budget.maxMemoryBytes = estimate->memoryBytes - 1;
        request.budget.maxCellUpdates = estimate->cellUpdates - 1;
        CHECK (spatial::estimateWaveField (request)->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);
        request.budget.maxCellUpdates = spatial::WaveFieldBudget::unlimited().maxCellUpdates;
        CHECK (spatial::estimateWaveField (request)->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);
        CHECK_FALSE (spatial::simulateWaveField (request, keepGoing, progress).has_value());
        CHECK (calls == 0);

        request.budget.maxMemoryBytes = estimate->memoryBytes;
        CHECK (spatial::estimateWaveField (request)->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
    }
    SECTION ("through the low-frequency IR")
    {
        const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
        auto settings = makeSettings (150.0, 0.2);
        const auto waveRequest = spatial::makeWaveFieldRequest (scene, settings);
        REQUIRE (waveRequest.has_value());
        const auto waveEstimate = spatial::estimateWaveField (*waveRequest);
        REQUIRE (waveEstimate.has_value());
        settings.budget.maxCellUpdates = waveEstimate->cellUpdates - 1;
        CHECK_FALSE (spatial::generateWaveImpulseResponse (scene, settings, keepGoing, progress).accepted);
        CHECK (calls == 0);
    }
}

// The default budget (owner's decision, 2026-12-07): 20 x 15 x 8 m at
// 800 Hz is over it by its cell updates (3.9e11 measured in LF-Step 5,
// wave-acoustics-benchmark.md 10.2), and the default of Manual (200 Hz, so
// f_max 400 Hz) fits in that room.
TEST_CASE ("Wave field default budget detects the large hall at 800 Hz", "[fdtd][budget]")
{
    const auto scene = makeScene ({ 20.0, 15.0, 8.0 }, preset ("plasterboard"), { 6.0, 5.25, 1.5 }, { 13.0, 9.0, 1.5 });

    auto request = spatial::makeWaveFieldRequest (scene, makeSettings (800.0, 2.0));
    REQUIRE (request.has_value());
    auto estimate = spatial::estimateWaveField (*request);
    REQUIRE (estimate.has_value());
    CHECK (estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
    CHECK (estimate->cellUpdates > 10 * spatial::WaveFieldBudget::defaultMaxCellUpdates);
    CHECK (estimate->memoryBytes < spatial::WaveFieldBudget::defaultMaxMemoryBytes);

    request = spatial::makeWaveFieldRequest (scene, makeSettings (400.0, 2.0));
    REQUIRE (request.has_value());
    estimate = spatial::estimateWaveField (*request);
    REQUIRE (estimate.has_value());
    CHECK (estimate->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
}

// Validation 7, item 4: Auto lowers f_c to the first candidate within the
// budget, and to the geometric IR alone when 80 Hz does not fit either.
TEST_CASE ("Crossover is lowered to the first candidate within the budget", "[fdtd][budget][hybrid]")
{
    // A room whose cost falls with every candidate (the room's grid
    // dominates). Not in every room: in small rooms with short IRs the
    // reference's box, which grows with the excitation as f_c falls,
    // dominates, and a lower candidate may cost more than a higher one
    // (known-limitations.md 2.16). The search does not rely on it.
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, preset ("plasterboard"), { 3.0, 2.8, 1.5 }, { 6.5, 4.8, 1.5 });
    const auto settings = makeSettings (400.0, 1.0);
    constexpr double requestedHz = 300.0;

    // The cell updates of candidate k, each estimated on its own.
    const auto updatesAt = [&] (double crossoverHz) {
        auto candidate = settings;
        candidate.maximumFrequencyHz = spatial::defaultWaveMaximumFrequency (crossoverHz);
        const auto request = spatial::makeWaveFieldRequest (scene, candidate);
        REQUIRE (request.has_value());
        const auto estimate = spatial::estimateWaveField (*request);
        REQUIRE (estimate.has_value());
        return estimate->cellUpdates;
    };
    const auto candidate = [] (std::size_t k) { return requestedHz * std::exp2 (-static_cast<double> (k) / 24.0); };

    SECTION ("the estimate fits")
    {
        const auto choice = spatial::fitCrossoverToBudget (scene, settings, requestedHz);
        CHECK (choice.fits);
        CHECK (choice.crossoverHz == requestedHz);
        CHECK (choice.requestedHz == requestedHz);
        CHECK (choice.loweredSteps == 0);
        REQUIRE (choice.requestedCheck.has_value());
        CHECK (*choice.requestedCheck == spatial::WaveFieldBudgetCheck::withinBudget);
        REQUIRE (choice.estimate.has_value());
        CHECK (choice.estimate->cellUpdates == updatesAt (requestedHz));
    }
    SECTION ("lowered by three steps")
    {
        auto limited = settings;
        limited.budget.maxCellUpdates = updatesAt (candidate (3));
        for (std::size_t k = 0; k < 3; ++k)
            REQUIRE (updatesAt (candidate (k)) > limited.budget.maxCellUpdates);
        const auto choice = spatial::fitCrossoverToBudget (scene, limited, requestedHz);
        CHECK (choice.fits);
        CHECK (choice.crossoverHz == candidate (3));
        CHECK (choice.loweredSteps == 3);
        REQUIRE (choice.requestedCheck.has_value());
        CHECK (*choice.requestedCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
        REQUIRE (choice.estimate.has_value());
        CHECK (choice.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
        CHECK (choice.estimate->cellUpdates == limited.budget.maxCellUpdates);
    }
    SECTION ("80 Hz is the last candidate")
    {
        auto limited = settings;
        limited.budget.maxCellUpdates = updatesAt (80.0);
        for (std::size_t k = 0; k <= 45; ++k)
            REQUIRE (updatesAt (candidate (k)) > limited.budget.maxCellUpdates);
        auto choice = spatial::fitCrossoverToBudget (scene, limited, requestedHz);
        CHECK (choice.fits);
        CHECK (choice.crossoverHz == 80.0);
        // 300 2^(-k/24) > 80 for k up to 45.
        CHECK (choice.loweredSteps == 46);

        limited.budget.maxCellUpdates = updatesAt (80.0) - 1;
        choice = spatial::fitCrossoverToBudget (scene, limited, requestedHz);
        CHECK_FALSE (choice.fits);
        CHECK (choice.crossoverHz == 80.0);
        CHECK (choice.loweredSteps == 46);
        REQUIRE (choice.estimate.has_value());
        CHECK (choice.estimate->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
    }
    SECTION ("the memory limit lowers it too")
    {
        auto limited = settings;
        limited.budget.maxMemoryBytes = 1;
        const auto choice = spatial::fitCrossoverToBudget (scene, limited, requestedHz);
        CHECK_FALSE (choice.fits);
        REQUIRE (choice.requestedCheck.has_value());
        CHECK (*choice.requestedCheck == spatial::WaveFieldBudgetCheck::overMemory);
    }
    SECTION ("a request of 80 Hz has one candidate, and values are clamped")
    {
        auto limited = settings;
        limited.budget.maxCellUpdates = 1;
        auto choice = spatial::fitCrossoverToBudget (scene, limited, 80.0);
        CHECK_FALSE (choice.fits);
        CHECK (choice.loweredSteps == 0);
        auto unlimited = settings;
        unlimited.budget = spatial::WaveFieldBudget::unlimited();
        choice = spatial::fitCrossoverToBudget (scene, unlimited, 900.0);
        CHECK (choice.requestedHz == 500.0);
        CHECK (choice.crossoverHz == 500.0);
        // Under the default budget 500 Hz (f_max 1 kHz) is over it in this
        // room and is lowered.
        choice = spatial::fitCrossoverToBudget (scene, settings, 900.0);
        CHECK (choice.fits);
        CHECK (choice.crossoverHz < 500.0);
        REQUIRE (choice.requestedCheck.has_value());
        CHECK (*choice.requestedCheck == spatial::WaveFieldBudgetCheck::overCellUpdates);
        choice = spatial::fitCrossoverToBudget (scene, settings, std::numeric_limits<double>::quiet_NaN());
        CHECK (choice.requestedHz == 80.0);
    }
}

// Validation 7, item 5: the cache.
TEST_CASE ("Simulation cache finds an equal request only", "[fdtd][cache]")
{
    spatial::SimulationCache cache;
    const auto request = makeRequest();
    REQUIRE (cache.store (request, fakeResult (100)));
    CHECK (cache.size() == 1);
    CHECK (cache.bytes() == 100 * sizeof (double));

    // The thread count and the budget do not change the result.
    auto same = request;
    same.threadCount = 3;
    same.budget = spatial::WaveFieldBudget::unlimited();
    CHECK (cache.find (same) != nullptr);
    CHECK (cache.find (request) != nullptr);

    // Every other field does.
    std::vector<spatial::WaveFieldRequest> others;
    const auto change = [&] (auto edit) {
        auto other = request;
        edit (other);
        others.push_back (other);
    };
    change ([] (auto& r) { r.room.widthM += 0.01; });
    change ([] (auto& r) { r.room.heightM -= 0.01; });
    change ([] (auto& r) { r.materials[3].id = "other"; });
    change ([] (auto& r) { r.materials[5].absorption[0] += 0.01; });
    change ([] (auto& r) { r.speedOfSoundMetresPerSecond += 0.1; });
    change ([] (auto& r) { r.sourcePositionM.z += 0.001; });
    change ([] (auto& r) { r.receiverPositionsM[1].y += 0.001; });
    change ([] (auto& r) { r.receiverPositionsM.pop_back(); });
    change ([] (auto& r) { r.maximumFrequencyHz += 1.0; });
    change ([] (auto& r) { r.pointsPerWavelength += 0.5; });
    change ([] (auto& r) { r.durationSeconds += 0.001; });
    change ([] (auto& r) { r.freeFieldReference = true; });
    change ([] (auto& r) { r.freeFieldTailMultiple = 2.0; });
    for (std::size_t i = 0; i < others.size(); ++i)
    {
        INFO ("change " << i);
        CHECK (cache.find (others[i]) == nullptr);
    }

    // The maximum frequencies kept for the same scene.
    auto higher = request;
    higher.maximumFrequencyHz = 200.0;
    higher.durationSeconds = 0.09;
    REQUIRE (cache.store (higher, fakeResult (10)));
    auto elsewhere = request;
    elsewhere.sourcePositionM.x += 0.1;
    elsewhere.maximumFrequencyHz = 120.0;
    REQUIRE (cache.store (elsewhere, fakeResult (10)));
    CHECK (cache.maximumFrequenciesHz (request) == std::vector<double> { 150.0, 200.0 });
    CHECK (cache.maximumFrequenciesHz (elsewhere) == std::vector<double> { 120.0 });
}

TEST_CASE ("Simulation cache keeps complete results of this version only", "[fdtd][cache]")
{
    spatial::SimulationCache cache;
    const auto request = makeRequest();

    auto other = fakeResult (10);
    other.solverVersion = spatial::waveFieldSolverVersion + 1;
    CHECK_FALSE (cache.store (request, other));
    other.solverVersion = 0;
    CHECK_FALSE (cache.store (request, other));
    auto stopped = fakeResult (10);
    stopped.completed = false;
    CHECK_FALSE (cache.store (request, stopped));
    CHECK (cache.size() == 0);
    CHECK (cache.find (request) == nullptr);

    // A real result carries the version.
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    CHECK (result->solverVersion == spatial::waveFieldSolverVersion);
    CHECK (cache.store (request, *result));
}

// SimulationCache.h: a pointer find gives stays valid, and points to its own
// result, until the next store or clear, whatever is found in between.
TEST_CASE ("Simulation cache keeps found results in place until a store", "[fdtd][cache]")
{
    const auto requestAt = [] (double maximumFrequencyHz) {
        auto request = makeRequest();
        request.maximumFrequencyHz = maximumFrequencyHz;
        return request;
    };
    spatial::SimulationCache cache;
    for (const auto f : { 100.0, 110.0, 120.0 })
        REQUIRE (cache.store (requestAt (f), fakeResult (10, f)));

    const auto* at100 = cache.find (requestAt (100.0));
    const auto* at110 = cache.find (requestAt (110.0));
    REQUIRE (at100 != nullptr);
    REQUIRE (at110 != nullptr);
    // Finding them again, in another order, and the third, moves no result.
    CHECK (cache.find (requestAt (100.0)) == at100);
    const auto* at120 = cache.find (requestAt (120.0));
    REQUIRE (at120 != nullptr);
    CHECK (cache.find (requestAt (110.0)) == at110);
    CHECK (cache.maximumFrequenciesHz (requestAt (100.0)).size() == 3);
    CHECK (at100->receiverSignals[0] == std::vector<double> (10, 100.0));
    CHECK (at110->receiverSignals[0] == std::vector<double> (10, 110.0));
    CHECK (at120->receiverSignals[0] == std::vector<double> (10, 120.0));
}

TEST_CASE ("Simulation cache drops the least recently used beyond its limits", "[fdtd][cache]")
{
    const auto requestAt = [] (double maximumFrequencyHz) {
        auto request = makeRequest();
        request.maximumFrequencyHz = maximumFrequencyHz;
        return request;
    };

    SECTION ("the number of results")
    {
        spatial::SimulationCache cache (3, 1u << 20);
        for (const auto f : { 100.0, 110.0, 120.0 })
            REQUIRE (cache.store (requestAt (f), fakeResult (10, f)));
        // 100 Hz becomes the most recently used; 110 Hz goes first.
        REQUIRE (cache.find (requestAt (100.0)) != nullptr);
        REQUIRE (cache.store (requestAt (130.0), fakeResult (10)));
        CHECK (cache.size() == 3);
        CHECK (cache.find (requestAt (110.0)) == nullptr);
        CHECK (cache.find (requestAt (100.0)) != nullptr);
        CHECK (cache.find (requestAt (120.0)) != nullptr);
        CHECK (cache.find (requestAt (130.0)) != nullptr);
        // An equal request replaces its result.
        REQUIRE (cache.store (requestAt (120.0), fakeResult (20, 7.0)));
        CHECK (cache.size() == 3);
        CHECK (cache.find (requestAt (120.0))->receiverSignals[0] == std::vector<double> (20, 7.0));
    }
    SECTION ("the bytes")
    {
        spatial::SimulationCache cache (10, 100 * sizeof (double));
        REQUIRE (cache.store (requestAt (100.0), fakeResult (40)));
        REQUIRE (cache.store (requestAt (110.0), fakeResult (40)));
        CHECK (cache.bytes() == 80 * sizeof (double));
        // 40 more would make 120: the oldest goes.
        REQUIRE (cache.store (requestAt (120.0), fakeResult (40)));
        CHECK (cache.size() == 2);
        CHECK (cache.bytes() == 80 * sizeof (double));
        CHECK (cache.find (requestAt (100.0)) == nullptr);
        // Larger than the limit alone: nothing changes.
        CHECK_FALSE (cache.store (requestAt (130.0), fakeResult (101)));
        CHECK (cache.size() == 2);
        CHECK (cache.find (requestAt (110.0)) != nullptr);
        CHECK (cache.find (requestAt (120.0)) != nullptr);
        cache.clear();
        CHECK (cache.size() == 0);
        CHECK (cache.bytes() == 0);
    }
    SECTION ("the bytes of a result")
    {
        auto result = fakeResult (7);
        result.receiverSignals.push_back (std::vector<double> (5));
        result.freeFieldSignals = { std::vector<double> (3), std::vector<double> (2) };
        result.excitation = std::vector<double> (4);
        CHECK (spatial::SimulationCache::resultBytes (result) == 21 * sizeof (double));
    }
}

// Validation 7, item 5: the IR made from a kept result is the IR made anew,
// to the bit, when only the host rate, f_low or the thread count change.
TEST_CASE ("Simulation cache gives the same IR as a new simulation", "[fdtd][cache]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    spatial::SimulationCache cache;

    const auto first = spatial::generateCachedWaveImpulseResponse (scene, makeSettings (150.0, 0.3), cache, nan);
    REQUIRE (first.response.accepted);
    CHECK_FALSE (first.fromCache);
    CHECK (first.maximumFrequencyHz == 150.0);
    CHECK (cache.size() == 1);
    checkSameResponse (first.response, spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 0.3)));

    auto changed = makeSettings (150.0, 0.3);
    changed.sampleRateHz = 44100.0;
    changed.lowerEdgeHz = 30.0;
    changed.threadCount = 2;
    std::size_t progressCalls = 0;
    const auto again = spatial::generateCachedWaveImpulseResponse (scene, changed, cache, nan, {}, [&progressCalls] (double) { ++progressCalls; });
    CHECK (again.fromCache);
    CHECK (progressCalls == 0);
    CHECK (again.maximumFrequencyHz == 150.0);
    CHECK (again.response.sampleRateHz == 44100.0);
    // Compared with a new simulation on one thread: the thread count does
    // not change the result (FDTD parallel solver tests), and threads are
    // slow on the macOS runners (known-limitations.md 2.15).
    auto fresh = changed;
    fresh.threadCount = 1;
    checkSameResponse (again.response, spatial::generateWaveImpulseResponse (scene, fresh));
    CHECK (cache.size() == 1);

    // Another length is another simulation.
    const auto longer = spatial::generateCachedWaveImpulseResponse (scene, makeSettings (150.0, 0.35), cache, nan);
    CHECK_FALSE (longer.fromCache);
    CHECK (cache.size() == 2);
}

// Design 7: lowering the crossover uses a kept result of a higher f_max;
// raising it beyond what is kept computes again.
TEST_CASE ("Simulation cache is used when the crossover is lowered", "[fdtd][cache][hybrid]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    spatial::SimulationCache cache;
    const auto settingsFor = [] (double crossoverHz) { return makeSettings (spatial::defaultWaveMaximumFrequency (crossoverHz), 0.3); };

    const auto at100 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (100.0), cache, spatial::minimumWaveMaximumFrequency (100.0));
    REQUIRE (at100.response.accepted);
    CHECK_FALSE (at100.fromCache);

    // 90 Hz needs f_max from 160.4 Hz: the 200 Hz result is used, and its
    // IR is that of a new simulation at 200 Hz.
    const auto at90 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (90.0), cache, spatial::minimumWaveMaximumFrequency (90.0));
    CHECK (at90.fromCache);
    CHECK (at90.maximumFrequencyHz == 200.0);
    CHECK (at90.response.band.upperHz == 200.0);
    checkSameResponse (at90.response, at100.response);
    CHECK (cache.size() == 1);

    // Without the allowance (NaN), 90 Hz is computed at 180 Hz.
    const auto exact = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (90.0), cache, std::numeric_limits<double>::quiet_NaN());
    CHECK_FALSE (exact.fromCache);
    CHECK (exact.response.band.upperHz == 180.0);
    CHECK (cache.size() == 2);

    // 115 Hz needs f_max from 204.9 Hz: nothing kept is enough.
    const auto at115 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (115.0), cache, spatial::minimumWaveMaximumFrequency (115.0));
    CHECK_FALSE (at115.fromCache);
    CHECK (at115.maximumFrequencyHz == 230.0);
    CHECK (cache.size() == 3);

    // With 180 and 200 Hz kept, 95 Hz (from 169.3 Hz) takes the lower, 180 Hz.
    const auto at95 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (95.0), cache, spatial::minimumWaveMaximumFrequency (95.0));
    CHECK (at95.fromCache);
    CHECK (at95.maximumFrequencyHz == 180.0);
    checkSameResponse (at95.response, exact.response);
}

// Design 7: a kept result whose IR cannot be made with the settings (here
// f_low above its band) is passed over for the next one, or for the
// simulation of the request, as without the cache.
TEST_CASE ("Simulation cache passes over a kept result its IR cannot be made from", "[fdtd][cache]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    auto settings = makeSettings (200.0, 0.3);
    settings.lowerEdgeHz = 170.0;
    auto at160 = settings;
    at160.maximumFrequencyHz = 160.0;
    auto at180 = settings;
    at180.maximumFrequencyHz = 180.0;

    spatial::SimulationCache cache;
    REQUIRE (spatial::generateCachedWaveImpulseResponse (scene, makeSettings (160.0, 0.3), cache, nan).response.accepted);
    REQUIRE (cache.size() == 1);
    // The premise: f_low of 170 Hz is above the band of the 160 Hz result,
    // and buildWaveImpulseResponse refuses it.
    const auto request160 = spatial::makeWaveFieldRequest (scene, at160);
    REQUIRE (request160.has_value());
    const auto* kept160 = cache.find (*request160);
    REQUIRE (kept160 != nullptr);
    REQUIRE_FALSE (spatial::buildWaveImpulseResponse (scene, at160, *request160, *kept160).accepted);

    // Only that result kept: 200 Hz is simulated, and its IR is that of
    // generateWaveImpulseResponse.
    const auto computed = spatial::generateCachedWaveImpulseResponse (scene, settings, cache, 150.0);
    CHECK_FALSE (computed.fromCache);
    CHECK (computed.maximumFrequencyHz == 200.0);
    checkSameResponse (computed.response, spatial::generateWaveImpulseResponse (scene, settings));
    CHECK (cache.size() == 2);

    // With 160 and 180 Hz kept, the next one, 180 Hz, is used.
    spatial::SimulationCache both;
    REQUIRE (spatial::generateCachedWaveImpulseResponse (scene, makeSettings (160.0, 0.3), both, nan).response.accepted);
    REQUIRE (spatial::generateCachedWaveImpulseResponse (scene, makeSettings (180.0, 0.3), both, nan).response.accepted);
    const auto next = spatial::generateCachedWaveImpulseResponse (scene, settings, both, 150.0);
    CHECK (next.fromCache);
    CHECK (next.maximumFrequencyHz == 180.0);
    checkSameResponse (next.response, spatial::generateWaveImpulseResponse (scene, at180));
    CHECK (both.size() == 2);
}

TEST_CASE ("Simulation cache keeps no stopped or refused run", "[fdtd][cache]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    spatial::SimulationCache cache;

    const auto stopped = spatial::generateCachedWaveImpulseResponse (scene, makeSettings (150.0, 0.3), cache, nan, [] { return false; });
    CHECK_FALSE (stopped.response.accepted);
    CHECK_FALSE (stopped.fromCache);
    CHECK (cache.size() == 0);

    auto settings = makeSettings (150.0, 0.3);
    settings.budget.maxCellUpdates = 1;
    std::size_t calls = 0;
    const auto refused = spatial::generateCachedWaveImpulseResponse (scene, settings, cache, nan, [&calls] {
        ++calls;
        return true;
    });
    CHECK_FALSE (refused.response.accepted);
    CHECK (calls == 0);
    CHECK (cache.size() == 0);

    // A kept result is used whatever the budget: the budget limits what is
    // computed.
    REQUIRE (spatial::generateCachedWaveImpulseResponse (scene, makeSettings (150.0, 0.3), cache, nan).response.accepted);
    const auto kept = spatial::generateCachedWaveImpulseResponse (scene, settings, cache, nan);
    CHECK (kept.fromCache);
    CHECK (kept.response.accepted);
}
