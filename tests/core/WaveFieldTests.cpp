// Tests of the entry of the low-frequency wave simulation (WaveField.h, the
// fourth extension point of docs/architecture.md 6).

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/WaveField.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
spatial::WaveFieldRequest makeRequest()
{
    spatial::WaveFieldRequest request;
    request.room = { 3.1, 2.4, 2.2 };
    request.speedOfSoundMetresPerSecond = 343.0;
    request.sourcePositionM = { 0.47, 0.33, 0.29 };
    request.receiverPositionsM = { { 2.61, 1.93, 1.71 }, { 1.5, 0.1, 2.1 } };
    request.maximumFrequencyHz = 150.0;
    request.pointsPerWavelength = 10.0;
    request.durationSeconds = 0.25;
    return request;
}

// The length of the run (WaveFieldRequest::durationSeconds,
// docs/wave-acoustics-design.md 6.1): the whole excitation, the direct path
// to the farthest receiver, then the requested duration.
std::size_t expectedSamples (const spatial::WaveFieldRequest& request, double sampleRateHz, std::size_t excitationSamples)
{
    double farthestM = 0.0;
    for (const auto& position : request.receiverPositionsM)
        farthestM = std::max (farthestM, spatial::distance (position, request.sourcePositionM));
    const auto afterExcitation = std::ceil ((request.durationSeconds + farthestM / request.speedOfSoundMetresPerSecond) * sampleRateHz);
    return excitationSamples + static_cast<std::size_t> (afterExcitation);
}
} // namespace

TEST_CASE ("Wave field entry: the result describes the grid, the excitation and the time frame", "[fdtd]")
{
    const auto request = makeRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    CHECK (result->completed);

    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    CHECK (result->sampleRateHz == grid->sampleRateHz());
    CHECK (result->validBandUpperHz == request.maximumFrequencyHz);
    CHECK (result->timeOriginSeconds == 0.0);
    CHECK (result->grid.cellCounts == grid->cellCounts());
    CHECK (result->grid.spacingM == grid->spacingsM());
    CHECK (result->grid.cellCount == grid->cellCount());
    CHECK (result->grid.memoryBytes == grid->pressureMemoryBytes());

    // The provisional excitation of LF-Step 1: the differenced low-pass pulse
    // with its cutoff at 1.2 f_max. No DC: its sum is 0.
    CHECK (result->excitation == spatial::differencedLowPassPulse (grid->sampleRateHz(), 1.2 * request.maximumFrequencyHz));
    double sum = 0.0;
    for (const auto value : result->excitation)
        sum += value;
    CHECK_THAT (sum, WithinAbs (0.0, 1e-15));

    const auto samples = expectedSamples (request, grid->sampleRateHz(), result->excitation.size());
    REQUIRE (result->receiverSignals.size() == request.receiverPositionsM.size());
    for (const auto& signal : result->receiverSignals)
        CHECK (signal.size() == samples);
}

TEST_CASE ("Wave field entry: a duration shorter than the excitation still runs the whole excitation", "[fdtd]")
{
    // Review of LF-Step 1 (P1): 1 ms is far shorter than the excitation
    // (131 samples, about 46 ms here). The run must still take in the whole
    // excitation and its direct path, so that the receiver signals and the
    // returned excitation describe the same input.
    auto shortRequest = makeRequest();
    shortRequest.durationSeconds = 0.001;
    const auto shortResult = spatial::simulateWaveField (shortRequest);
    REQUIRE (shortResult.has_value());
    CHECK (shortResult->completed);

    const auto fs = shortResult->sampleRateHz;
    const auto excitationSamples = shortResult->excitation.size();
    REQUIRE (excitationSamples > static_cast<std::size_t> (std::ceil (shortRequest.durationSeconds * fs)));
    const auto samples = expectedSamples (shortRequest, fs, excitationSamples);
    // At least the excitation plus the travel time to the farther receiver
    // (3.03 m, about 25 samples).
    CHECK (samples >= excitationSamples + 25);
    for (const auto& signal : shortResult->receiverSignals)
        CHECK (signal.size() == samples);

    // The short run is the start of a longer one, to the bit: nothing in it
    // depends on where the run ends.
    const auto longResult = spatial::simulateWaveField (makeRequest());
    REQUIRE (longResult.has_value());
    CHECK (longResult->excitation == shortResult->excitation);
    for (std::size_t r = 0; r < shortResult->receiverSignals.size(); ++r)
    {
        const auto& shortSignal = shortResult->receiverSignals[r];
        const auto& longSignal = longResult->receiverSignals[r];
        REQUIRE (longSignal.size() > shortSignal.size());
        CHECK (std::memcmp (shortSignal.data(), longSignal.data(), shortSignal.size() * sizeof (double)) == 0);
    }
}

TEST_CASE ("Wave field entry: the receiver signals are those of the solver, to the bit", "[fdtd]")
{
    const auto request = makeRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());

    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    const spatial::AcousticExcitation source (*grid, request.sourcePositionM, result->excitation);
    std::vector<spatial::AcousticReceiver> receivers;
    for (const auto& position : request.receiverPositionsM)
        receivers.emplace_back (*grid, position);
    const auto direct = spatial::runFdtd (*grid, source, receivers, result->receiverSignals[0].size());
    REQUIRE (direct.completed);
    for (std::size_t r = 0; r < receivers.size(); ++r)
        CHECK (std::memcmp (direct.receiverSignals[r].data(), result->receiverSignals[r].data(), direct.receiverSignals[r].size() * sizeof (double)) == 0);

    // The same request twice gives the same result (validation 2, item 14).
    const auto again = spatial::simulateWaveField (request);
    REQUIRE (again.has_value());
    CHECK (again->receiverSignals == result->receiverSignals);
}

TEST_CASE ("Wave field entry: it can be stopped and reports its progress", "[fdtd]")
{
    const auto request = makeRequest();
    std::vector<double> fractions;
    const auto complete = spatial::simulateWaveField (request, {}, [&] (double f) { fractions.push_back (f); });
    REQUIRE (complete.has_value());
    REQUIRE_FALSE (fractions.empty());
    CHECK (std::is_sorted (fractions.begin(), fractions.end()));
    CHECK_THAT (fractions.back(), WithinAbs (1.0, 1e-15));

    std::size_t asked = 0;
    const auto stopped = spatial::simulateWaveField (request, [&] { return ++asked <= 50; });
    REQUIRE (stopped.has_value());
    CHECK_FALSE (stopped->completed);
    for (const auto& signal : stopped->receiverSignals)
        CHECK (signal.size() == 50);
    CHECK (asked == 51);
}

TEST_CASE ("Wave field entry: invalid requests give no result", "[fdtd]")
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto refused = [] (const spatial::WaveFieldRequest& request) { return ! spatial::simulateWaveField (request).has_value(); };

    auto request = makeRequest();
    request.receiverPositionsM.clear();
    CHECK (refused (request));

    request = makeRequest();
    request.sourcePositionM = { 3.2, 1.0, 1.0 }; // outside the room
    CHECK (refused (request));

    request = makeRequest();
    request.receiverPositionsM[1] = { 1.0, nan, 1.0 };
    CHECK (refused (request));

    request = makeRequest();
    request.receiverPositionsM[0] = { 1.0, 1.0, -0.01 };
    CHECK (refused (request));

    request = makeRequest();
    request.durationSeconds = 0.0;
    CHECK (refused (request));

    request = makeRequest();
    request.materials[3].absorption[1] = nan;
    CHECK (refused (request));

    request = makeRequest();
    request.materials[5].absorption[0] = -0.01;
    CHECK (refused (request));

    request = makeRequest();
    request.durationSeconds = spatial::WaveFieldRequest::maxDurationSeconds * 1.01;
    CHECK (refused (request));

    request = makeRequest();
    request.durationSeconds = nan;
    CHECK (refused (request));

    request = makeRequest();
    request.maximumFrequencyHz = 0.0;
    CHECK (refused (request));

    request = makeRequest();
    request.pointsPerWavelength = 1.5;
    CHECK (refused (request));

    request = makeRequest();
    request.speedOfSoundMetresPerSecond = nan;
    CHECK (refused (request));

    // Review of LF-Step 1 (P2): a tiny positive maximum frequency. The grid
    // keeps its 8 cells per axis, so fs / fc is about 10^303 and the length
    // of the excitation cannot be an integer; with 10^-4 Hz it is about
    // 6.7 * 10^7 samples, above the limit of the pulse.
    request = makeRequest();
    request.maximumFrequencyHz = 1e-300;
    CHECK (refused (request));
    request.maximumFrequencyHz = 1e-4;
    CHECK (refused (request));

    // A room of 1 mm has a sample rate of about 5 MHz: 60 s would be
    // 3 * 10^8 samples, above maxSampleCount.
    request = makeRequest();
    request.room = { 1e-3, 1e-3, 1e-3 };
    request.sourcePositionM = { 0.2e-3, 0.3e-3, 0.4e-3 };
    request.receiverPositionsM = { { 0.7e-3, 0.6e-3, 0.5e-3 } };
    request.durationSeconds = spatial::WaveFieldRequest::maxDurationSeconds;
    CHECK (refused (request));

    // A room so small that 1 / d^2 overflows has no grid.
    request = makeRequest();
    request.room = { 1e-200, 1e-200, 1e-200 };
    request.sourcePositionM = { 0.0, 0.0, 0.0 };
    request.receiverPositionsM = { { 0.0, 0.0, 0.0 } };
    CHECK (refused (request));

    // Points on the walls are inside the room.
    request = makeRequest();
    request.sourcePositionM = { 0.0, 0.0, 0.0 };
    request.receiverPositionsM = { { 3.1, 2.4, 2.2 } };
    request.durationSeconds = 0.01;
    CHECK_FALSE (refused (request));
}

namespace
{
const spatial::AcousticMaterial& preset (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

// Six walls: four presets (one of them twice) and a custom material whose
// 250 Hz coefficient is above the limit.
spatial::WaveFieldRequest makeMaterialRequest()
{
    auto request = makeRequest();
    request.maximumFrequencyHz = 200.0; // bands 125 and 250 Hz
    spatial::AcousticMaterial custom;
    custom.id = "custom_test";
    custom.absorption = { 0.6, 0.99, 0.9, 0.9, 0.9, 0.9, 0.9 };
    request.materials = { preset ("plasterboard"), preset ("carpet"), custom, preset ("concrete"), preset ("wood"), preset ("plasterboard") };
    // The second receiver within half a cell (about 0.085 m) of the front wall
    // and the ceiling, both absorbing (validation 4.2).
    request.receiverPositionsM[1] = { 1.5, 0.05, 2.15 };
    return request;
}
} // namespace

TEST_CASE ("Wave field entry: materials that absorb nothing give the rigid result to the bit", "[fdtd]")
{
    const auto request = makeRequest();
    auto zero = request;
    spatial::AcousticMaterial silent;
    silent.id = "absorbs_nothing";
    silent.absorption = {};
    silent.scattering = 0.5; // not used by the wave simulation
    zero.materials.fill (silent);

    const auto rigid = spatial::simulateWaveField (request);
    const auto fitted = spatial::simulateWaveField (zero);
    REQUIRE (rigid.has_value());
    REQUIRE (fitted.has_value());
    REQUIRE (rigid->receiverSignals.size() == fitted->receiverSignals.size());
    for (std::size_t r = 0; r < rigid->receiverSignals.size(); ++r)
    {
        REQUIRE (rigid->receiverSignals[r].size() == fitted->receiverSignals[r].size());
        CHECK (std::memcmp (rigid->receiverSignals[r].data(), fitted->receiverSignals[r].data(), rigid->receiverSignals[r].size() * sizeof (double)) == 0);
    }
    for (const auto& wall : fitted->walls)
    {
        CHECK (wall.materialId == "absorbs_nothing");
        CHECK (wall.fit.admittance.rigid());
    }
}

TEST_CASE ("Wave field entry: absorbing walls give the solver's signals to the bit", "[fdtd]")
{
    const auto request = makeMaterialRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());

    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    spatial::FdtdWalls walls {};
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
    {
        const auto fit = spatial::fitBoundaryAdmittance (request.materials[face].absorption, request.maximumFrequencyHz, grid->timeStepSeconds());
        REQUIRE (fit.has_value());
        CHECK (fit->admittance == result->walls[face].fit.admittance);
        walls[face] = fit->admittance;
    }
    // The second receiver is within half a cell of two absorbing walls
    // (validation 4.2): the entry uses the same mirrored weights there.
    REQUIRE (request.receiverPositionsM[1].y < 0.5 * grid->spacingM (1));
    REQUIRE (request.room.heightM - request.receiverPositionsM[1].z < 0.5 * grid->spacingM (2));
    const spatial::AcousticExcitation source (*grid, request.sourcePositionM, result->excitation);
    std::vector<spatial::AcousticReceiver> receivers;
    for (const auto& position : request.receiverPositionsM)
        receivers.emplace_back (*grid, position);
    const auto direct = spatial::runFdtd (*grid, walls, source, receivers, result->receiverSignals[0].size());
    REQUIRE (direct.completed);
    for (std::size_t r = 0; r < receivers.size(); ++r)
        CHECK (std::memcmp (direct.receiverSignals[r].data(), result->receiverSignals[r].data(), direct.receiverSignals[r].size() * sizeof (double)) == 0);
}

TEST_CASE ("Wave field entry: the result records how each material became a wall", "[fdtd]")
{
    const auto request = makeMaterialRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
    {
        INFO ("face " << face);
        const auto& wall = result->walls[face];
        CHECK (wall.materialId == request.materials[face].id);
        CHECK (wall.fit.conversion == spatial::WallImpedanceConversion::diffuseIncidenceLocallyReacting);
        CHECK (wall.fit.extrapolatedBelowHz == 125.0);
        CHECK (wall.fit.admittance.valid());
        REQUIRE (wall.fit.bands.size() == 2);
        for (std::size_t b = 0; b < 2; ++b)
        {
            CHECK (wall.fit.bands[b].centreHz == spatial::nominalBandFrequenciesHz[b]);
            CHECK (wall.fit.bands[b].materialAbsorption == request.materials[face].absorption[b]);
            CHECK (wall.fit.bands[b].targetAbsorption == std::min (request.materials[face].absorption[b], spatial::absorptionLimit));
            CHECK (wall.fit.bands[b].clamped == (request.materials[face].absorption[b] > spatial::absorptionLimit));
            CHECK (wall.fit.bands[b].fittedAbsorption > 0.0);
        }
        CHECK (wall.fit.withinTolerance == (wall.fit.maxBandError <= spatial::BoundaryFit::tolerance));
    }
    // The custom material is clamped at 250 Hz and fitted between its bands
    // from 31.25 Hz up.
    CHECK (result->walls[2].fit.bands[1].clamped);
    REQUIRE_FALSE (result->walls[2].fit.pointFrequenciesHz.empty());
    CHECK (result->walls[2].fit.pointFrequenciesHz.front() == spatial::BoundaryFit::lowestPointHz);
    // The same material on two faces gives the same wall.
    CHECK (result->walls[0].fit.admittance == result->walls[5].fit.admittance);
    CHECK (result->walls[0].fit.maxBandError == result->walls[5].fit.maxBandError);
}
