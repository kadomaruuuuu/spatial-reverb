// Room modes of the rigid box (docs/wave-acoustics-validation.md 3).
//
// Tolerances of the spectral peaks, decided before running: each simulation
// runs 6 s, so the Hann window's main lobe is 2 / 6 s = 0.33 Hz wide on each
// side. Only modes with no other visible mode within 1 Hz (6 bins of 1 / T)
// are compared. There, the Hann side lobes of a neighbour are about -54 dB
// and shift the peak by about 8e-5 Hz per unit of the neighbour's relative
// amplitude, so 0.005 Hz leaves room for neighbours up to about 50 times
// stronger. The peak finder itself is checked to 0.001 Hz on synthetic
// signals of the same length.

#include "FdtdReferences.h"

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/WaveField.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
constexpr double soundSpeed = 343.0;
constexpr double simulatedSeconds = 6.0;
constexpr double peakToleranceHz = 0.005;
constexpr double isolationHz = 1.0;
constexpr double searchHalfWidthHz = 0.4;

// The simulation of the mode tests: rigid room, provisional excitation,
// 120 Hz and 10 points per wavelength (about 3,000 cells, 3.7e7 cell updates).
struct ModeRun
{
    spatial::FdtdGrid grid;
    spatial::AcousticExcitation source;
    std::vector<spatial::AcousticReceiver> receivers;
    std::vector<std::vector<double>> signals;
};

ModeRun runModes (const spatial::RoomDimensions& room, const spatial::Vec3& sourcePosition, const std::vector<spatial::Vec3>& receiverPositions)
{
    const auto grid = spatial::FdtdGrid::create (room, soundSpeed, { 120.0, 10.0 });
    REQUIRE (grid.has_value());
    spatial::AcousticExcitation source (*grid, sourcePosition, spatial::differencedLowPassPulse (grid->sampleRateHz(), 144.0));
    std::vector<spatial::AcousticReceiver> receivers;
    for (const auto& position : receiverPositions)
        receivers.emplace_back (*grid, position);
    const auto samples = static_cast<std::size_t> (std::ceil (simulatedSeconds * grid->sampleRateHz()));
    auto run = spatial::runFdtd (*grid, source, receivers, samples);
    REQUIRE (run.completed);
    return { *grid, std::move (source), std::move (receivers), std::move (run.receiverSignals) };
}

// |w . phi_m| / max|phi_m| for a point's weights: 1 at an antinode of the
// mode, 0 on a node.
double modeShapeAt (const spatial::FdtdGrid& grid, const spatial::FdtdPointWeights& weights, const spatial::ModeOrder& order)
{
    const auto nx = grid.cellCount (0);
    const auto ny = grid.cellCount (1);
    double sum = 0.0;
    for (const auto& [cell, weight] : weights)
    {
        const std::array<std::size_t, 3> position { cell % nx, (cell / nx) % ny, cell / (nx * ny) };
        double value = 1.0;
        for (std::size_t axis = 0; axis < 3; ++axis)
            value *= std::cos (std::numbers::pi * static_cast<double> (order[axis]) * (static_cast<double> (position[axis]) + 0.5)
                               / static_cast<double> (grid.cellCount (axis)));
        sum += weight * value;
    }
    return std::abs (sum);
}

// Checks every visible, isolated mode up to highestHz: the spectral peak is
// at the discrete eigenfrequency (item 1) and that is within 2 % of the
// continuous one (item 2). Returns the number of modes checked.
std::size_t checkModePeaks (const ModeRun& run, std::size_t receiver, double highestHz)
{
    const auto modes = spatial::rigidRoomModes (run.grid, highestHz + 2.0);
    // A mode is visible when both points are well away from its nodes, and
    // present at all when neither is on a node.
    std::vector<double> strength (modes.size());
    for (std::size_t m = 0; m < modes.size(); ++m)
        strength[m] = modeShapeAt (run.grid, run.source.weights(), modes[m].order)
                    * modeShapeAt (run.grid, run.receivers[receiver].weights(), modes[m].order);

    std::size_t checked = 0;
    for (std::size_t m = 0; m < modes.size(); ++m)
    {
        const auto& mode = modes[m];
        if (mode.discreteFrequencyHz > highestHz || strength[m] < 0.25)
            continue;
        bool isolated = true;
        for (std::size_t other = 0; other < modes.size(); ++other)
            if (other != m && strength[other] > 1e-6 && std::abs (modes[other].discreteFrequencyHz - mode.discreteFrequencyHz) < isolationHz)
                isolated = false;
        if (! isolated)
            continue;

        CAPTURE (mode.order[0], mode.order[1], mode.order[2], mode.continuousFrequencyHz, mode.discreteFrequencyHz);
        const auto peak = spatial::findSpectralPeakHz (run.signals[receiver], run.grid.sampleRateHz(),
                                                       mode.discreteFrequencyHz - searchHalfWidthHz, mode.discreteFrequencyHz + searchHalfWidthHz);
        CHECK_THAT (peak, WithinAbs (mode.discreteFrequencyHz, peakToleranceHz));
        CHECK (std::abs (mode.discreteFrequencyHz / mode.continuousFrequencyHz - 1.0) <= 0.02);
        ++checked;
    }
    return checked;
}

const spatial::RoomDimensions validationRoom { 5.0, 4.0, 3.0 }; // validation 3
const spatial::Vec3 nearCorner { 0.31, 0.27, 0.23 };
const spatial::Vec3 nearOppositeCorner { 4.63, 3.71, 2.79 };
} // namespace

TEST_CASE ("Room modes: continuous frequencies of the validation room", "[fdtd]")
{
    // Validation 3: axial modes 34.3, 42.875 and 57.167 Hz at c = 343 m/s.
    CHECK_THAT (spatial::continuousModeFrequencyHz (validationRoom, soundSpeed, { 1, 0, 0 }), WithinRel (34.3, 1e-14));
    CHECK_THAT (spatial::continuousModeFrequencyHz (validationRoom, soundSpeed, { 0, 1, 0 }), WithinRel (42.875, 1e-14));
    CHECK_THAT (spatial::continuousModeFrequencyHz (validationRoom, soundSpeed, { 0, 0, 1 }), WithinRel (343.0 / 6.0, 1e-14));
    CHECK_THAT (spatial::continuousModeFrequencyHz (validationRoom, soundSpeed, { 1, 1, 0 }), WithinRel (0.5 * 343.0 * std::sqrt (0.04 + 0.0625), 1e-14));
    CHECK_THAT (spatial::continuousModeFrequencyHz ({ 6.0, 4.0, 3.0 }, soundSpeed, { 1, 0, 0 }), WithinRel (343.0 / 12.0, 1e-14));
}

TEST_CASE ("Room modes: discrete frequencies on the grid of the design", "[fdtd]")
{
    // fdtd-numerical-scheme.md 11.2 and wave-acoustics-design.md 12, item 11
    // (values given to 0.001 Hz): 200 Hz, 10 points per wavelength.
    const auto grid = spatial::FdtdGrid::create (validationRoom, soundSpeed, { 200.0, 10.0 });
    REQUIRE (grid.has_value());
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 1, 0, 0 }), WithinAbs (34.289, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 0, 1, 0 }), WithinAbs (42.854, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 1, 1, 0 }), WithinAbs (54.892, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 0, 0, 1 }), WithinAbs (57.116, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 2, 0, 0 }), WithinAbs (68.512, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 0, 2, 0 }), WithinAbs (85.579, 0.0005));
    CHECK_THAT (spatial::discreteModeFrequencyHz (*grid, { 0, 0, 2 }), WithinAbs (113.926, 0.0005));
    CHECK (spatial::discreteModeFrequencyHz (*grid, { 0, 0, 0 }) == 0.0);
    // Mode numbers beyond the grid have no discrete frequency.
    CHECK (std::isnan (spatial::discreteModeFrequencyHz (*grid, { 30, 0, 0 })));

    // 76 modes up to 200 Hz; the largest discrete-to-continuous difference
    // is 0.80 % (fdtd-numerical-scheme.md 11.2).
    const auto modes = spatial::rigidRoomModes (*grid, 200.0);
    CHECK (modes.size() == 76);
    double largest = 0.0;
    for (const auto& mode : modes)
    {
        CHECK (mode.discreteFrequencyHz < mode.continuousFrequencyHz); // the grid's modes lie lower
        largest = std::max (largest, std::abs (mode.discreteFrequencyHz / mode.continuousFrequencyHz - 1.0));
    }
    CHECK_THAT (largest, WithinAbs (0.0080, 0.00005));
    CHECK (std::is_sorted (modes.begin(), modes.end(), [] (const auto& a, const auto& b) { return a.continuousFrequencyHz < b.continuousFrequencyHz; }));
}

TEST_CASE ("Room modes: the discrete modes stay within 2 percent of the continuous ones up to the crossover", "[fdtd]")
{
    // Validation 3, item 2: every mode up to the crossover (taken as half the
    // maximum frequency) within 2 % at 10 points per wavelength, for the
    // validation room and two other rooms, at several maximum frequencies.
    for (const auto& room : { validationRoom, spatial::RoomDimensions { 6.0, 4.0, 3.0 }, spatial::RoomDimensions { 12.3, 7.9, 4.1 } })
        for (const auto maximum : { 120.0, 200.0, 400.0 })
        {
            CAPTURE (room.widthM, room.depthM, room.heightM, maximum);
            const auto grid = spatial::FdtdGrid::create (room, soundSpeed, { maximum, 10.0 });
            REQUIRE (grid.has_value());
            for (const auto& mode : spatial::rigidRoomModes (*grid, 0.5 * maximum))
                CHECK (std::abs (mode.discreteFrequencyHz / mode.continuousFrequencyHz - 1.0) <= 0.02);
        }
}

TEST_CASE ("Room modes: the default grid keeps every mode up to the maximum frequency within 2 percent", "[fdtd]")
{
    // The criterion that set the default points per wavelength (owner's
    // decision 2026-12-05, fdtd-numerical-scheme.md 5.4): every mode up to
    // the maximum frequency within 2 % of the continuous one, on the rooms
    // and maximum frequencies of the convergence report (14.2).
    CHECK (spatial::FdtdGridSettings {}.pointsPerWavelength == 8.0);
    CHECK (spatial::WaveFieldRequest {}.pointsPerWavelength == 8.0);

    const spatial::RoomDimensions rooms[] = { { 3.0, 3.0, 2.5 }, { 5.0, 4.0, 3.0 }, { 6.0, 4.0, 3.0 },
                                              { 8.0, 6.0, 3.5 }, { 12.3, 7.9, 4.1 }, { 20.0, 15.0, 8.0 } };
    double largest = 0.0;
    for (const auto& room : rooms)
        for (const auto maximum : { 200.0, 400.0, 800.0 })
        {
            if (room.widthM == 20.0 && maximum == 800.0)
                continue; // left out of the report as well
            CAPTURE (room.widthM, room.depthM, room.heightM, maximum);
            spatial::FdtdGridSettings settings;
            settings.maximumFrequencyHz = maximum;
            const auto grid = spatial::FdtdGrid::create (room, soundSpeed, settings);
            REQUIRE (grid.has_value());
            for (const auto& mode : spatial::rigidRoomModes (*grid, maximum))
                largest = std::max (largest, std::abs (mode.discreteFrequencyHz / mode.continuousFrequencyHz - 1.0));
        }
    CHECK (largest <= 0.02);
    // The 8-point column of the report: 1.77 % with c = 343.21 m/s; 1.79 %
    // here with 343 m/s, which gives very slightly different grids.
    CHECK (largest > 0.017);
}

TEST_CASE ("Room modes: the peak finder locates synthetic modes to 0.001 Hz", "[fdtd]")
{
    // Sums of undamped sinusoids at the discrete frequencies of the mode
    // tests, 6 s long, with neighbours up to 10 times stronger.
    const auto grid = spatial::FdtdGrid::create (validationRoom, soundSpeed, { 120.0, 10.0 });
    REQUIRE (grid.has_value());
    const auto fs = grid->sampleRateHz();
    const auto samples = static_cast<std::size_t> (std::ceil (simulatedSeconds * fs));
    const auto modes = spatial::rigidRoomModes (*grid, 100.0);
    std::vector<double> signal (samples, 0.0);
    for (std::size_t m = 0; m < modes.size(); ++m)
    {
        const auto amplitude = 1.0 + 9.0 * static_cast<double> ((m * 7) % 5) / 4.0;
        const auto phase = 0.37 * static_cast<double> (m);
        for (std::size_t n = 0; n < samples; ++n)
            signal[n] += amplitude * std::sin (2.0 * std::numbers::pi * modes[m].discreteFrequencyHz * static_cast<double> (n) / fs + phase);
    }

    std::size_t checked = 0;
    for (std::size_t m = 0; m < modes.size(); ++m)
    {
        bool isolated = true;
        for (std::size_t other = 0; other < modes.size(); ++other)
            if (other != m && std::abs (modes[other].discreteFrequencyHz - modes[m].discreteFrequencyHz) < isolationHz)
                isolated = false;
        if (! isolated)
            continue;
        const auto f = modes[m].discreteFrequencyHz;
        CAPTURE (f);
        CHECK_THAT (spatial::findSpectralPeakHz (signal, fs, f - searchHalfWidthHz, f + searchHalfWidthHz), WithinAbs (f, 0.001));
        ++checked;
    }
    CHECK (checked >= 10);

    // A single tone between FFT bins.
    std::vector<double> tone (4096);
    for (std::size_t n = 0; n < tone.size(); ++n)
        tone[n] = std::cos (2.0 * std::numbers::pi * 123.4567 * static_cast<double> (n) / 1000.0);
    CHECK_THAT (spatial::findSpectralPeakHz (tone, 1000.0, 100.0, 150.0), WithinAbs (123.4567, 1e-6));

    // Invalid inputs.
    CHECK (std::isnan (spatial::findSpectralPeakHz (std::vector<double> { 1.0 }, 1000.0, 10.0, 20.0)));
    CHECK (std::isnan (spatial::findSpectralPeakHz (tone, 1000.0, 20.0, 10.0)));
    CHECK (std::isnan (spatial::findSpectralPeakHz (tone, 1000.0, 400.0, 600.0)));
}

TEST_CASE ("Room modes: the spectral peaks of the simulation sit at the discrete eigenfrequencies", "[fdtd]")
{
    // Validation 3, items 1 and 2: source and receiver near opposite corners,
    // where every mode is excited.
    const auto run = runModes (validationRoom, nearCorner, { nearOppositeCorner });
    CHECK (checkModePeaks (run, 0, 100.0) >= 10);
}

TEST_CASE ("Room modes: the peaks hold for a source on a face centre and receivers elsewhere", "[fdtd]")
{
    // Validation 3, item 3 (with the next two test cases): corners, face
    // centres and the room centre. Only the modes both points see are checked.
    const auto run = runModes (validationRoom, { 2.5, 2.0, 0.1 }, { nearOppositeCorner, { 4.9, 2.0, 1.5 } });
    CHECK (checkModePeaks (run, 0, 100.0) >= 3);
    CHECK (checkModePeaks (run, 1, 100.0) >= 2);
}

TEST_CASE ("Room modes: the peaks hold for a source at the room centre", "[fdtd]")
{
    // Only modes with even numbers on every axis are seen from the centre.
    const auto run = runModes (validationRoom, { 2.5, 2.0, 1.5 }, { nearCorner });
    CHECK (checkModePeaks (run, 0, 100.0) >= 2);
}

TEST_CASE ("Room modes: a receiver on a nodal plane does not pick up that mode", "[fdtd]")
{
    // Validation 3, item 4: the plane x = 2.5 m is the node of (1, 0, 0). A
    // receiver on it gets no peak at that mode's frequency; one near the
    // wall x = 0 (an antinode) does. Decided before running: the power at the
    // node at least 40 dB below the antinode (the leakage of the nearest
    // other mode, 8.6 Hz away, is about -110 dB with the 6 s Hann window).
    const auto run = runModes (validationRoom, nearCorner, { { 2.5, 3.71, 2.79 }, { 0.2, 3.71, 2.79 } });
    const auto f100 = spatial::discreteModeFrequencyHz (run.grid, { 1, 0, 0 });
    const auto fs = run.grid.sampleRateHz();
    const auto atNode = spatial::windowedSpectrumPower (run.signals[0], fs, f100);
    const auto atAntinode = spatial::windowedSpectrumPower (run.signals[1], fs, f100);
    REQUIRE (atAntinode > 0.0);
    CHECK (atNode <= 1e-4 * atAntinode);

    // The (0, 1, 0) mode has no node there: both receivers see it.
    const auto f010 = spatial::discreteModeFrequencyHz (run.grid, { 0, 1, 0 });
    CHECK (spatial::windowedSpectrumPower (run.signals[0], fs, f010) > 0.1 * spatial::windowedSpectrumPower (run.signals[1], fs, f010));
}

TEST_CASE ("Room modes: a source on a nodal plane does not excite that mode", "[fdtd]")
{
    const auto onNode = runModes (validationRoom, { 2.5, 0.27, 0.23 }, { nearOppositeCorner });
    const auto offNode = runModes (validationRoom, nearCorner, { nearOppositeCorner });
    const auto f100 = spatial::discreteModeFrequencyHz (onNode.grid, { 1, 0, 0 });
    const auto fs = onNode.grid.sampleRateHz();
    const auto excited = spatial::windowedSpectrumPower (offNode.signals[0], fs, f100);
    REQUIRE (excited > 0.0);
    CHECK (spatial::windowedSpectrumPower (onNode.signals[0], fs, f100) <= 1e-4 * excited);
}

TEST_CASE ("Room modes: a wider room moves the first axial mode down", "[fdtd]")
{
    // Validation 3, item 5: 6 m instead of 5 m moves (1, 0, 0) from 34.3 Hz to 28.58 Hz.
    const spatial::RoomDimensions wider { 6.0, 4.0, 3.0 };
    const auto run = runModes (wider, nearCorner, { { 5.63, 3.71, 2.79 } });
    const auto discrete = spatial::discreteModeFrequencyHz (run.grid, { 1, 0, 0 });
    const auto continuous = spatial::continuousModeFrequencyHz (wider, soundSpeed, { 1, 0, 0 });
    CHECK_THAT (continuous, WithinAbs (28.583, 0.0005));
    const auto peak = spatial::findSpectralPeakHz (run.signals[0], run.grid.sampleRateHz(), discrete - searchHalfWidthHz, discrete + searchHalfWidthHz);
    CHECK_THAT (peak, WithinAbs (discrete, peakToleranceHz));
    CHECK (std::abs (peak / continuous - 1.0) <= 0.02);
    CHECK (checkModePeaks (run, 0, 100.0) >= 5);
}
