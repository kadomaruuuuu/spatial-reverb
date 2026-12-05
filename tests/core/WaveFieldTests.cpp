// Tests of the entry of the low-frequency wave simulation (WaveField.h, the
// fourth extension point of docs/architecture.md 6).

#include <spatial/AcousticExcitation.h>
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

    const auto samples = static_cast<std::size_t> (std::ceil (request.durationSeconds * grid->sampleRateHz()));
    REQUIRE (result->receiverSignals.size() == request.receiverPositionsM.size());
    for (const auto& signal : result->receiverSignals)
        CHECK (signal.size() == samples);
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

    // Points on the walls are inside the room.
    request = makeRequest();
    request.sourcePositionM = { 0.0, 0.0, 0.0 };
    request.receiverPositionsM = { { 3.1, 2.4, 2.2 } };
    request.durationSeconds = 0.01;
    CHECK_FALSE (refused (request));
}
