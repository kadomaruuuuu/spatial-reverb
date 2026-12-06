// Tests of the entry of the low-frequency wave simulation (WaveField.h, the
// fourth extension point of docs/architecture.md 6).

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/WaveField.h>

#include "FdtdReferences.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <limits>
#include <string_view>
#include <utility>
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
    request.maximumFrequencyHz = 200.0;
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
        const auto fit = spatial::fitBoundaryAdmittance (request.materials[face].absorption);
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
        // The four bands 125 Hz .. 1 kHz whatever the maximum frequency
        // (LF-Step 2b; before, 125 and 250 Hz at 200 Hz).
        REQUIRE (wall.fit.bands.size() == spatial::BoundaryFit::bandCount);
        for (std::size_t b = 0; b < spatial::BoundaryFit::bandCount; ++b)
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

// LF-Step 2b, tolerance 1 (wave-acoustics-validation.md 4.3): the walls do
// not depend on the maximum frequency or the grid density. Before, the bands
// and the prewarping followed the grid, and the absorber panel's wall
// changed from a hard to a soft solution between 1 and 2 kHz. Short runs of
// the request of the test above at other maximum frequencies and densities.
TEST_CASE ("Wave field entry: the walls are the same for every grid", "[fdtd]")
{
    auto request = makeMaterialRequest();
    request.durationSeconds = 0.01;
    request.materials[1] = preset ("absorber_panel");
    request.materials[4] = preset ("curtain");
    const auto first = spatial::simulateWaveField (request);
    REQUIRE (first.has_value());
    for (const auto& [maximumHz, points] : { std::pair { 120.0, 8.0 }, std::pair { 250.0, 10.0 }, std::pair { 200.0, 12.0 } })
    {
        INFO ("f_max " << maximumHz << ", " << points << " points");
        auto other = request;
        other.maximumFrequencyHz = maximumHz;
        other.pointsPerWavelength = points;
        const auto result = spatial::simulateWaveField (other);
        REQUIRE (result.has_value());
        REQUIRE (result->sampleRateHz != first->sampleRateHz);
        for (std::size_t face = 0; face < spatial::faceCount; ++face)
        {
            INFO ("face " << face);
            CHECK (result->walls[face].fit.admittance == first->walls[face].fit.admittance);
            CHECK (result->walls[face].fit.maxBandError == first->walls[face].fit.maxBandError);
        }
    }
}

// ---------------------------------------------------------------------------
// The free-field reference (LF-Step 3; docs/hybrid-ir-design.md 4.2, 4.3,
// docs/wave-acoustics-validation.md 5, item 4).

namespace
{
// A grid with a spacing of exactly 0.2 m: c / (f_max N_lambda) with
// c = 343 m/s, f_max = 214.375 Hz and 8 points per wavelength.
constexpr double exactSpacingFrequencyHz = 214.375;

spatial::WaveFieldRequest makeReferenceRequest()
{
    auto request = makeRequest();
    request.freeFieldReference = true;
    request.pointsPerWavelength = 8.0;
    return request;
}

// The box of the design, computed here on its own: the bounding boxes of
// the spheroids with foci source and receiver and major axis c T_ref, plus
// freeFieldMarginCells cells, on the room's cell boundaries.
struct ExpectedBox
{
    std::array<std::int64_t, 3> lower {};
    std::array<std::size_t, 3> counts {};
    std::array<double, 3> lowestM {};
    std::array<double, 3> highestM {};
};

ExpectedBox expectedBox (const spatial::WaveFieldRequest& request, const spatial::FdtdGrid& grid, double referenceSeconds)
{
    ExpectedBox box;
    box.lowestM.fill (1e300);
    box.highestM.fill (-1e300);
    const auto major = request.speedOfSoundMetresPerSecond * referenceSeconds;
    const auto& s = request.sourcePositionM;
    for (const auto& r : request.receiverPositionsM)
    {
        const auto d = spatial::distance (r, s);
        const auto a = 0.5 * major;
        const auto b = std::sqrt (a * a - 0.25 * d * d);
        const std::array<double, 3> u { (r.x - s.x) / d, (r.y - s.y) / d, (r.z - s.z) / d };
        const std::array<double, 3> centre { 0.5 * (r.x + s.x), 0.5 * (r.y + s.y), 0.5 * (r.z + s.z) };
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const auto extent = std::sqrt (a * a * u[axis] * u[axis] + b * b * (1.0 - u[axis] * u[axis]));
            box.lowestM[axis] = std::min (box.lowestM[axis], centre[axis] - extent);
            box.highestM[axis] = std::max (box.highestM[axis], centre[axis] + extent);
        }
    }
    const auto margin = static_cast<double> (spatial::freeFieldMarginCells);
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto h = grid.spacingM (axis);
        const auto lower = std::floor (box.lowestM[axis] / h) - margin;
        const auto upper = std::ceil (box.highestM[axis] / h) + margin;
        box.lower[axis] = static_cast<std::int64_t> (lower);
        box.counts[axis] = static_cast<std::size_t> (upper - lower);
    }
    return box;
}
} // namespace

TEST_CASE ("Wave field entry: without the free-field reference nothing of it is computed", "[fdtd]")
{
    // The default request computes only the room (the tests above compare it
    // with the solver to the bit).
    const auto result = spatial::simulateWaveField (makeRequest());
    REQUIRE (result.has_value());
    CHECK (result->freeFieldSignals.empty());
    CHECK (result->freeFieldReferenceSeconds == 0.0);
    CHECK (result->freeFieldTailSeconds == 0.0);
    CHECK (result->freeFieldGrid.cellCount == 0);
    CHECK (result->freeFieldSamples == 0);
}

TEST_CASE ("Wave field entry: the free-field reference has the length and the box of the design", "[fdtd]")
{
    const auto request = makeReferenceRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->completed);
    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    const auto fs = grid->sampleRateHz();
    const auto c = request.speedOfSoundMetresPerSecond;

    // The top of the excitation: above it the spectrum stays below -80 dB of
    // its largest value up to fs / 2; just below it, it is not.
    const auto& pulse = result->excitation;
    double largest = 0.0;
    for (double f = 1.0; f < 0.5 * fs; f += 0.5)
        largest = std::max (largest, std::abs (spatial::test::dtft (pulse, fs, f)));
    const auto top = result->freeFieldTopFrequencyHz;
    CAPTURE (top, top / request.maximumFrequencyHz);
    double above = 0.0;
    for (double f = top; f < 0.5 * fs; f += 0.5)
        above = std::max (above, std::abs (spatial::test::dtft (pulse, fs, f)));
    CHECK (above < spatial::freeFieldTopLevel * largest);
    double justBelow = 0.0;
    for (double f = top - 2.0; f < top; f += 0.05)
        justBelow = std::max (justBelow, std::abs (spatial::test::dtft (pulse, fs, f)));
    CHECK (justBelow >= spatial::freeFieldTopLevel * largest);
    // About 1.84 f_max for this pulse (Kaiser beta 15; the plan's estimate
    // of 1.63 was for the provisional beta 9: wave-acoustics-validation.md
    // 5.1).
    CHECK (top / request.maximumFrequencyHz > 1.78);
    CHECK (top / request.maximumFrequencyHz < 1.90);

    // T_tail and T_ref.
    const auto velocity = grid->slowestAxialGroupVelocity (top);
    CHECK (result->freeFieldSlowestGroupVelocity == velocity);
    double farthest = 0.0;
    for (const auto& position : request.receiverPositionsM)
        farthest = std::max (farthest, spatial::distance (position, request.sourcePositionM));
    CHECK_THAT (result->freeFieldBaseSeconds, WithinAbs (farthest / c + static_cast<double> (pulse.size()) / fs, 1e-15));
    CHECK_THAT (result->freeFieldTailSeconds, WithinAbs (farthest * (1.0 / velocity - 1.0 / c) + 0.002 + 0.001, 1e-15));
    CHECK (result->freeFieldReferenceSeconds == result->freeFieldBaseSeconds + result->freeFieldTailSeconds);
    CHECK (result->freeFieldSamples == static_cast<std::size_t> (std::ceil (result->freeFieldReferenceSeconds * fs)));
    REQUIRE (result->freeFieldSignals.size() == request.receiverPositionsM.size());
    for (const auto& signal : result->freeFieldSignals)
        CHECK (signal.size() == result->freeFieldSamples);

    // The box: the same spacing, and the cells of the design.
    const auto box = expectedBox (request, *grid, result->freeFieldReferenceSeconds);
    CHECK (result->freeFieldGrid.spacingM == grid->spacingsM());
    CHECK (result->freeFieldGrid.cellCounts == box.counts);
    CHECK (result->freeFieldGrid.cellCount == box.counts[0] * box.counts[1] * box.counts[2]);

    // A larger tail multiple makes the reference longer by whole tails and
    // the box larger; the base and the tail stay.
    auto longer = request;
    longer.freeFieldTailMultiple = 4.0;
    const auto longResult = spatial::simulateWaveField (longer);
    REQUIRE (longResult.has_value());
    CHECK (longResult->freeFieldBaseSeconds == result->freeFieldBaseSeconds);
    CHECK (longResult->freeFieldTailSeconds == result->freeFieldTailSeconds);
    CHECK (longResult->freeFieldReferenceSeconds == result->freeFieldBaseSeconds + 4.0 * result->freeFieldTailSeconds);
    CHECK (longResult->freeFieldGrid.cellCounts == expectedBox (longer, *grid, longResult->freeFieldReferenceSeconds).counts);
    // The shorter reference is the start of the longer one, to the bit: the
    // box is far enough in both.
    for (std::size_t r = 0; r < result->freeFieldSignals.size(); ++r)
    {
        const auto& shortSignal = result->freeFieldSignals[r];
        const auto& longSignal = longResult->freeFieldSignals[r];
        REQUIRE (longSignal.size() > shortSignal.size());
        double largestDifference = 0.0;
        double peak = 0.0;
        for (std::size_t n = 0; n < shortSignal.size(); ++n)
        {
            largestDifference = std::max (largestDifference, std::abs (shortSignal[n] - longSignal[n]));
            peak = std::max (peak, std::abs (longSignal[n]));
        }
        CHECK (largestDifference <= 1e-12 * peak);
    }
}

TEST_CASE ("Wave field entry: the reference is the room's direct sound to rounding, and what is left is the mirror source", "[fdtd]")
{
    // Validation 5, item 4 (hybrid-ir-design.md 4.4). Spacing 0.2 m exactly.
    // A: a rigid room whose walls are beyond the reference's box: up to
    // T_ref nothing is reflected, so the room's signals and the open
    // reference agree to rounding (the positions differ by whole cells; their
    // weights by rounding only). Tolerance 1e-11 of the peak: the weights
    // differ by about 1e-16, the scheme is linear, and the run is about 150
    // steps.
    spatial::WaveFieldRequest free;
    free.room = { 18.0, 18.0, 18.0 };
    free.speedOfSoundMetresPerSecond = 343.0;
    free.maximumFrequencyHz = exactSpacingFrequencyHz;
    free.pointsPerWavelength = 8.0;
    // x = 42.25 cells: the same place in its cell as the mirror source of
    // case B at x = -0.15 m (-0.75 cells).
    free.sourcePositionM = { 8.45, 8.71, 8.69 };
    // An axial receiver, a diagonal one, and one placed like the mirror
    // source of case B below seen from its receiver (the same displacement
    // and the same places inside their cells).
    const spatial::Vec3 mirrorOffset { 1.3, 0.0, 0.0 };
    free.receiverPositionsM = { free.sourcePositionM + spatial::Vec3 { 1.0, 0.0, 0.0 },
                                free.sourcePositionM + spatial::Vec3 { 0.5773, 0.5773, 0.5773 },
                                free.sourcePositionM + mirrorOffset };
    free.durationSeconds = 0.01;
    free.freeFieldReference = true;
    const auto a = spatial::simulateWaveField (free);
    REQUIRE (a.has_value());
    REQUIRE (a->completed);
    const auto grid = spatial::FdtdGrid::create (free.room, 343.0, { exactSpacingFrequencyHz, 8.0 });
    REQUIRE (grid.has_value());
    REQUIRE (grid->spacingsM() == std::array<double, 3> { 0.2, 0.2, 0.2 });
    // The premise: the reference's box, margin included, is inside the
    // room, so the room's walls are at least as far as the box's.
    const auto box = expectedBox (free, *grid, a->freeFieldReferenceSeconds);
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        CHECK (box.lower[axis] >= 0);
        CHECK (box.lower[axis] + static_cast<std::int64_t> (box.counts[axis]) <= 90);
    }
    for (std::size_t r = 0; r < free.receiverPositionsM.size(); ++r)
    {
        const auto& room = a->receiverSignals[r];
        const auto& reference = a->freeFieldSignals[r];
        REQUIRE (room.size() >= reference.size());
        double peak = 0.0;
        double largestDifference = 0.0;
        for (std::size_t n = 0; n < reference.size(); ++n)
        {
            peak = std::max (peak, std::abs (room[n]));
            largestDifference = std::max (largestDifference, std::abs (room[n] - reference[n]));
        }
        CAPTURE (r, peak, largestDifference);
        CHECK (peak > 0.0);
        CHECK (largestDifference <= 1e-11 * peak);
    }

    // B: the source 0.15 m from the rigid wall x = 0, the receiver 1.15 m
    // from it on the same line, the other walls far. The room minus the
    // reference is the reflection; on the grid a rigid wall on a cell face is
    // an exact mirror, so it is the free field of the mirror source at
    // x = -0.15 m: the third receiver of A (1.3 m away, the same places in
    // their cells). Compared up to the end of B's reference, before any
    // other wall's reflection. Tolerance 1e-10 of the direct sound's peak.
    spatial::WaveFieldRequest wall = free;
    wall.sourcePositionM = { 0.15, 8.71, 8.69 };
    wall.receiverPositionsM = { wall.sourcePositionM + spatial::Vec3 { 1.0, 0.0, 0.0 } };
    const auto b = spatial::simulateWaveField (wall);
    REQUIRE (b.has_value());
    REQUIRE (b->completed);
    const auto& room = b->receiverSignals[0];
    const auto closed = spatial::closeFreeFieldReference (b->freeFieldSignals[0], b->sampleRateHz, b->freeFieldReferenceSeconds);
    const auto& mirror = a->receiverSignals[2];
    const auto fadeStart = closed.size() - static_cast<std::size_t> (std::round (spatial::freeFieldFadeSeconds * b->sampleRateHz));
    double peak = 0.0;
    double largestDifference = 0.0;
    double reflectionPeak = 0.0;
    for (std::size_t n = 0; n < fadeStart; ++n)
    {
        peak = std::max (peak, std::abs (closed[n]));
        reflectionPeak = std::max (reflectionPeak, std::abs (room[n] - closed[n]));
        largestDifference = std::max (largestDifference, std::abs ((room[n] - closed[n]) - mirror[n]));
    }
    CAPTURE (peak, reflectionPeak, largestDifference);
    // The reflection overlaps the direct sound (0.87 ms later) and is kept:
    // about 1 / 1.3 of the direct sound's level.
    CHECK (reflectionPeak > 0.5 * peak);
    CHECK (largestDifference <= 1e-10 * peak);
}

TEST_CASE ("Wave field entry: with the reference it can be stopped in either run and reports its progress over both", "[fdtd]")
{
    const auto request = makeReferenceRequest();
    std::vector<double> fractions;
    const auto complete = spatial::simulateWaveField (request, {}, [&] (double f) { fractions.push_back (f); });
    REQUIRE (complete.has_value());
    REQUIRE (complete->completed);
    REQUIRE_FALSE (fractions.empty());
    CHECK (std::is_sorted (fractions.begin(), fractions.end()));
    CHECK_THAT (fractions.back(), WithinAbs (1.0, 1e-12));

    // The share of the room is its updates over all updates.
    const auto roomSamples = complete->receiverSignals[0].size();
    const auto roomUpdates = static_cast<double> (complete->grid.cellCount) * static_cast<double> (roomSamples);
    const auto referenceUpdates = static_cast<double> (complete->freeFieldGrid.cellCount) * static_cast<double> (complete->freeFieldSamples);
    const auto share = roomUpdates / (roomUpdates + referenceUpdates);
    CHECK_THAT (fractions[roomSamples - 1], WithinAbs (share, 1e-12));

    // Stopped in the room's run: no reference.
    std::size_t asked = 0;
    const auto inRoom = spatial::simulateWaveField (request, [&] { return ++asked <= 20; });
    REQUIRE (inRoom.has_value());
    CHECK_FALSE (inRoom->completed);
    CHECK (inRoom->freeFieldSignals.empty());

    // Stopped in the reference's run.
    asked = 0;
    const auto inReference = spatial::simulateWaveField (request, [&] { return ++asked <= roomSamples + 10; });
    REQUIRE (inReference.has_value());
    CHECK_FALSE (inReference->completed);
    REQUIRE (inReference->freeFieldSignals.size() == request.receiverPositionsM.size());
    for (const auto& signal : inReference->freeFieldSignals)
        CHECK (signal.size() == 10);
    for (std::size_t r = 0; r < request.receiverPositionsM.size(); ++r)
        CHECK (inReference->receiverSignals[r] == complete->receiverSignals[r]);
}

TEST_CASE ("Wave field entry: requests whose reference cannot be made give no result", "[fdtd]")
{
    auto request = makeReferenceRequest();
    for (const auto multiple : { 0.5, 16.5, std::numeric_limits<double>::quiet_NaN() })
    {
        CAPTURE (multiple);
        request.freeFieldTailMultiple = multiple;
        CHECK_FALSE (spatial::simulateWaveField (request).has_value());
    }

    // At 4 points per wavelength the top of the excitation (about
    // 1.6 f_max = 0.22 fs) is above the highest frequency that travels
    // along an axis (about 0.18 fs): there is no slowest group velocity, so
    // no tail time. Without the reference the same request is valid. (A room
    // large enough that the lower limit of 8 cells per axis does not make
    // the grid finer.)
    request = makeReferenceRequest();
    request.room = { 10.0, 8.0, 6.0 };
    request.pointsPerWavelength = 4.0;
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());
    request.freeFieldReference = false;
    CHECK (spatial::simulateWaveField (request).has_value());
}

TEST_CASE ("Wave field entry: the reference is closed with a short half cosine", "[fdtd]")
{
    const std::vector<double> open (100, 1.0);
    const auto fs = 4000.0; // the fade is round(0.002 fs) = 8 samples
    const auto closed = spatial::closeFreeFieldReference (open, fs, 0.02);
    REQUIRE (closed.size() == 80);
    for (std::size_t n = 0; n < 72; ++n)
        CHECK (closed[n] == 1.0);
    for (std::size_t i = 0; i < 8; ++i)
        CHECK_THAT (closed[72 + i], WithinAbs (0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (i + 1) / 8.0)), 1e-15));
    CHECK (closed.back() == 0.0);

    // A time past the end keeps everything there is; a short signal is all fade.
    CHECK (spatial::closeFreeFieldReference (open, fs, 1.0).size() == 100);
    CHECK (spatial::closeFreeFieldReference (std::vector<double> (3, 1.0), fs, 1.0).back() == 0.0);
    CHECK (spatial::closeFreeFieldReference (open, 0.0, 0.02).empty());
    CHECK (spatial::closeFreeFieldReference (open, fs, -1.0).empty());
}
