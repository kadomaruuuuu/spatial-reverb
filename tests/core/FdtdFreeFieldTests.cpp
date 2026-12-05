// Free-field tests of the low-frequency wave simulation
// (docs/wave-acoustics-validation.md 2, items 4 to 8).
//
// A large rigid room stands in for free field: each receiver signal is cut
// before the first reflection that is not part of the expected answer can
// arrive, and the room is chosen so that the whole emitted pulse (and some
// margin) fits before that. Spectra are compared as
//   A(f) = (R(f) / S(f)) / E(f),
// with R and S the spectra of the receiver signal and of the emitted s^n, both
// counted from step 0, and E the analytic answer (sum over the paths of
// exp(-j 2 pi f d / c) / d).

#include "FdtdReferences.h"

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace
{
constexpr double soundSpeed = 343.0;
constexpr double maximumFrequencyHz = 400.0;
constexpr double cutoffRatio = 1.2;          // the low-pass pulse goes a little beyond f_max (fdtd-numerical-scheme.md 6.4)
constexpr std::size_t marginSamples = 10;    // room between the end of the pulse and the first unwanted reflection

std::array<spatial::Vec3, 6> firstOrderImages (const spatial::Vec3& source, const spatial::RoomDimensions& room)
{
    return { spatial::Vec3 { -source.x, source.y, source.z }, spatial::Vec3 { 2.0 * room.widthM - source.x, source.y, source.z },
             spatial::Vec3 { source.x, -source.y, source.z }, spatial::Vec3 { source.x, 2.0 * room.depthM - source.y, source.z },
             spatial::Vec3 { source.x, source.y, -source.z }, spatial::Vec3 { source.x, source.y, 2.0 * room.heightM - source.z } };
}

struct ReceiverCase
{
    spatial::Vec3 positionM;
    std::vector<spatial::Vec3> pathSourcesM; // the source and the images whose sound is part of the expected answer
    std::size_t windowSamples = 0;
};

struct FreeFieldRun
{
    spatial::FdtdGrid grid;
    std::vector<double> pulse;
    std::vector<ReceiverCase> receivers;
    std::vector<std::vector<double>> signals;
};

// Runs the room and sets the window of each receiver. The faces whose
// reflections belong to the expected answer are listed in expectedFaces.
FreeFieldRun runFreeField (const spatial::RoomDimensions& room, double pointsPerWavelength, const spatial::Vec3& sourcePosition,
                           const std::vector<spatial::Vec3>& receiverPositions, const std::vector<spatial::Face>& expectedFaces = {})
{
    const auto grid = spatial::FdtdGrid::create (room, soundSpeed, { maximumFrequencyHz, pointsPerWavelength });
    REQUIRE (grid.has_value());
    const auto fs = grid->sampleRateHz();
    auto pulse = spatial::lowPassPulse (fs, cutoffRatio * maximumFrequencyHz);
    REQUIRE_FALSE (pulse.empty());

    const auto images = firstOrderImages (sourcePosition, room);
    std::vector<ReceiverCase> cases;
    std::vector<spatial::AcousticReceiver> receivers;
    std::size_t longest = 0;
    for (const auto& position : receiverPositions)
    {
        ReceiverCase receiverCase { position, { sourcePosition }, 0 };
        double firstUnwanted = 1e300;
        double lastWanted = spatial::distance (sourcePosition, position);
        for (std::size_t face = 0; face < spatial::faceCount; ++face)
        {
            const auto d = spatial::distance (images[face], position);
            if (std::find (expectedFaces.begin(), expectedFaces.end(), static_cast<spatial::Face> (face)) != expectedFaces.end())
            {
                receiverCase.pathSourcesM.push_back (images[face]);
                lastWanted = std::max (lastWanted, d);
            }
            else
                firstUnwanted = std::min (firstUnwanted, d);
        }
        // The first sample an unwanted reflection can reach, and the samples the wanted sound needs.
        const auto windowEnd = static_cast<std::size_t> (std::floor (firstUnwanted / soundSpeed * fs)) - 1;
        const auto needed = static_cast<std::size_t> (std::ceil (lastWanted / soundSpeed * fs)) + pulse.size() + marginSamples;
        CAPTURE (position.x, position.y, position.z, windowEnd, needed);
        REQUIRE (needed <= windowEnd); // the room is large enough for this receiver
        receiverCase.windowSamples = windowEnd;
        longest = std::max (longest, windowEnd);
        cases.push_back (receiverCase);
        receivers.emplace_back (*grid, position);
    }

    const spatial::AcousticExcitation source (*grid, sourcePosition, pulse);
    auto run = spatial::runFdtd (*grid, source, receivers, longest);
    REQUIRE (run.completed);
    for (std::size_t r = 0; r < cases.size(); ++r)
        run.receiverSignals[r].resize (cases[r].windowSamples);
    return { *grid, std::move (pulse), std::move (cases), std::move (run.receiverSignals) };
}

// A(f) for receiver r of a run.
std::complex<double> relativeResponse (const FreeFieldRun& run, std::size_t r, double frequencyHz)
{
    const auto fs = run.grid.sampleRateHz();
    const auto measured = spatial::test::dtft (run.signals[r], fs, frequencyHz) / spatial::test::dtft (run.pulse, fs, frequencyHz);
    std::complex<double> expected {};
    for (const auto& pathSource : run.receivers[r].pathSourcesM)
    {
        const auto d = spatial::distance (pathSource, run.receivers[r].positionM);
        const auto phase = -2.0 * std::numbers::pi * frequencyHz * d / soundSpeed;
        expected += std::complex<double> { std::cos (phase), std::sin (phase) } / d;
    }
    return measured / expected;
}

double decibels (std::complex<double> ratio)
{
    return 20.0 * std::log10 (std::abs (ratio));
}

// The large room of the free-field tests: 9.2 m cube. The source sits towards
// -x, -y and -z of the centre and the receivers lie towards +x (and +y, +z
// for the diagonal ones), so that every first reflection reaches the 2 m
// receivers only after the whole pulse and the margin.
const spatial::RoomDimensions freeFieldRoom { 9.2, 9.2, 9.2 };
const spatial::Vec3 freeFieldSource { 3.65, 4.3, 4.3 };
} // namespace

TEST_CASE ("FDTD free field: the source strength gives s(t - r/c) / r at low frequencies", "[fdtd]")
{
    // Validation 2, item 5: at frequencies with 40 or more points per
    // wavelength the amplitude is within 0.1 dB of the analytic answer, at
    // two distances and two directions, with receivers on and off the cell
    // centres. 8 points per wavelength at 400 Hz: 40 points at 80 Hz.
    const auto source = freeFieldSource;
    const auto d3 = 2.0 / std::sqrt (3.0);
    const std::vector<spatial::Vec3> receivers { source + spatial::Vec3 { 1.0, 0.0, 0.0 }, source + spatial::Vec3 { 2.0, 0.0, 0.0 },
                                                 source + spatial::Vec3 { 1.013, -0.021, 0.034 }, source + spatial::Vec3 { 2.017, 0.029, -0.041 },
                                                 source + spatial::Vec3 { d3 + 0.011, d3 - 0.007, d3 + 0.013 } };
    const auto run = runFreeField (freeFieldRoom, 8.0, source, receivers);
    REQUIRE (run.grid.pointsPerWavelength (80.0) >= 40.0);

    for (std::size_t r = 0; r < receivers.size(); ++r)
        for (const auto frequency : { 25.0, 50.0, 80.0 })
        {
            CAPTURE (r, frequency);
            CHECK_THAT (decibels (relativeResponse (run, r, frequency)), WithinAbs (0.0, 0.1));
        }
}

TEST_CASE ("FDTD free field: the source strength does not depend on the grid spacing", "[fdtd]")
{
    // Validation 2, item 6: the same scene at 6 and 8 points per wavelength
    // (at 400 Hz); at 25 and 50 Hz both grids have at least 40 points per
    // wavelength, and the amplitudes agree within 0.1 dB.
    const auto source = freeFieldSource;
    const std::vector<spatial::Vec3> receivers { source + spatial::Vec3 { 1.013, -0.021, 0.034 }, source + spatial::Vec3 { 2.017, 0.029, -0.041 } };
    const auto coarse = runFreeField (freeFieldRoom, 6.0, source, receivers);
    const auto fine = runFreeField (freeFieldRoom, 8.0, source, receivers);
    REQUIRE (coarse.grid.pointsPerWavelength (50.0) >= 40.0);

    for (std::size_t r = 0; r < receivers.size(); ++r)
        for (const auto frequency : { 25.0, 50.0 })
        {
            CAPTURE (r, frequency);
            const auto difference = decibels (relativeResponse (coarse, r, frequency)) - decibels (relativeResponse (fine, r, frequency));
            CHECK_THAT (difference, WithinAbs (0.0, 0.1));
        }
}

TEST_CASE ("FDTD free field: the propagation speed follows the dispersion relation", "[fdtd]")
{
    // Validation 2, item 4. Source and receivers sit on cell centres, so the
    // interpolation adds no phase. Tolerances decided before running: along
    // an axis, the measured phase velocity within 15 % of the predicted
    // deviation from c (it is -1.9 % at f_max with 8 points); along the
    // diagonal, where the predicted deviation is under 0.1 %, within 0.1 % of
    // c. Checked at f_max / 2 and f_max.
    //
    // The phase of A is not only -(k_num - k) d: the discrete free field
    // also has a term that falls as 1 / (k d), growing with (k h)^2 (the
    // grid is not isotropic). The first version of this test took the phase
    // difference of two receivers as -(k_num - k) (d2 - d1) and failed at
    // f_max / 2 (measured -0.60 %, predicted -0.45 %). A run in a larger room
    // (docs/wave-acoustics-validation.md 2, item 4) showed the residual times
    // k d constant from 0.5 m to 9 m. So the phase at three distances on the
    // ray is fitted with a d + b / d, and the slope a gives k_num = k - a. The
    // tolerances are unchanged.
    const auto grid = spatial::FdtdGrid::create (freeFieldRoom, soundSpeed, { maximumFrequencyHz, 8.0 });
    REQUIRE (grid.has_value());
    // A cell near freeFieldSource, a little towards -y and -z for the diagonal receivers.
    const std::size_t si = 34;
    const std::size_t sj = 39;
    const std::size_t sk = 39;
    const auto source = grid->cellCentreM (si, sj, sk);
    const std::vector<spatial::Vec3> receivers { grid->cellCentreM (si + 9, sj, sk), grid->cellCentreM (si + 14, sj, sk),
                                                 grid->cellCentreM (si + 19, sj, sk), grid->cellCentreM (si + 6, sj + 6, sk + 6),
                                                 grid->cellCentreM (si + 9, sj + 9, sk + 9), grid->cellCentreM (si + 12, sj + 12, sk + 12) };
    const auto run = runFreeField (freeFieldRoom, 8.0, source, receivers);

    // Least squares of phase = a d + b / d over three receivers.
    const auto measuredVelocity = [&] (std::size_t first, double frequency)
    {
        double sdd = 0.0;
        double sdi = 0.0;
        double sii = 0.0;
        double spd = 0.0;
        double spi = 0.0;
        for (std::size_t r = first; r < first + 3; ++r)
        {
            const auto d = spatial::distance (source, receivers[r]);
            const auto phase = std::arg (relativeResponse (run, r, frequency));
            sdd += d * d;
            sdi += 1.0;
            sii += 1.0 / (d * d);
            spd += phase * d;
            spi += phase / d;
        }
        const auto slope = (spd * sii - spi * sdi) / (sdd * sii - sdi * sdi);
        const auto k = 2.0 * std::numbers::pi * frequency / soundSpeed;
        return 2.0 * std::numbers::pi * frequency / (k - slope);
    };

    for (const auto frequency : { 0.5 * maximumFrequencyHz, maximumFrequencyHz })
    {
        CAPTURE (frequency);
        const auto axialPredicted = grid->phaseVelocity (frequency, receivers[2] - source);
        const auto axialMeasured = measuredVelocity (0, frequency);
        CAPTURE (axialPredicted / soundSpeed - 1.0, axialMeasured / soundSpeed - 1.0);
        CHECK (std::abs (axialMeasured - axialPredicted) <= 0.15 * std::abs (axialPredicted - soundSpeed));

        const auto diagonalPredicted = grid->phaseVelocity (frequency, receivers[5] - source);
        const auto diagonalMeasured = measuredVelocity (3, frequency);
        CAPTURE (diagonalPredicted / soundSpeed - 1.0, diagonalMeasured / soundSpeed - 1.0);
        CHECK (std::abs (diagonalMeasured - diagonalPredicted) <= 0.001 * soundSpeed);
    }
    // At f_max the axial wave is clearly slower than c (the dispersion is seen at all).
    CHECK (measuredVelocity (0, maximumFrequencyHz) < 0.99 * soundSpeed);
}

TEST_CASE ("FDTD free field: the position of the receiver inside a cell changes amplitude and arrival time only a little", "[fdtd]")
{
    // Validation 2, item 7. The plan there is to measure the spread first and
    // then set a bound; the measurement is the report "FDTD interpolation
    // spread report" (docs/wave-acoustics-validation.md 2, the results of
    // item 7). Bound, set after that measurement: with 8 points per
    // wavelength at f_max, up to the crossover f_max / 2, the spread (largest
    // minus smallest over the positions in a cell) of |A| within 0.25 dB and
    // that of the extra delay -arg(A) / (2 pi f) within 0.1 dt. Basis: linear
    // interpolation half-way between two cell centres reduces a plane wave by
    // cos(k h / 2), 0.17 dB at f_max / 2 with 8 points; 0.25 dB is 1.5 times
    // that. The measured spread was 0.16 dB and 0.03 dt. The source is not
    // moved: the system is reciprocal (the solver test of the same name).
    const auto grid = spatial::FdtdGrid::create (freeFieldRoom, soundSpeed, { maximumFrequencyHz, 8.0 });
    REQUIRE (grid.has_value());
    const auto base = grid->cellCentreM (static_cast<std::size_t> (4.9 / grid->spacingM (0)), static_cast<std::size_t> (4.9 / grid->spacingM (1)),
                                         static_cast<std::size_t> (4.9 / grid->spacingM (2)));
    std::vector<spatial::Vec3> receivers;
    for (int a = 0; a < 4; ++a)
        for (int b = 0; b < 4; ++b)
            for (int c = 0; c < 4; ++c)
                receivers.push_back ({ base.x + 0.25 * a * grid->spacingM (0), base.y + 0.25 * b * grid->spacingM (1), base.z + 0.25 * c * grid->spacingM (2) });
    const auto run = runFreeField (freeFieldRoom, 8.0, freeFieldSource, receivers);

    for (const auto frequency : { 0.25 * maximumFrequencyHz, 0.5 * maximumFrequencyHz })
    {
        CAPTURE (frequency);
        double lowDb = 1e300, highDb = -1e300, lowDelay = 1e300, highDelay = -1e300;
        for (std::size_t r = 0; r < receivers.size(); ++r)
        {
            const auto a = relativeResponse (run, r, frequency);
            const auto delaySeconds = -std::arg (a) / (2.0 * std::numbers::pi * frequency);
            lowDb = std::min (lowDb, decibels (a));
            highDb = std::max (highDb, decibels (a));
            lowDelay = std::min (lowDelay, delaySeconds);
            highDelay = std::max (highDelay, delaySeconds);
        }
        CAPTURE (lowDb, highDb, lowDelay, highDelay);
        CHECK (highDb - lowDb <= 0.25);
        CHECK ((highDelay - lowDelay) * run.grid.sampleRateHz() <= 0.1);
    }
}

TEST_CASE ("FDTD free field: a rigid wall reflects like a mirror source", "[fdtd]")
{
    // Validation 2, item 8: source and receivers in front of the wall x = 0.
    // The expected answer is the direct sound plus the mirror source behind
    // the wall (reflection factor 1); 0.1 dB at 40 or more points per
    // wavelength, as for item 5. One receiver is 0.1 m from the wall, the
    // smallest distance the plug-in allows.
    const spatial::RoomDimensions room { 4.9, 9.2, 9.2 };
    const spatial::Vec3 source { 0.8, 4.6, 4.6 };
    const std::vector<spatial::Vec3> receivers { spatial::Vec3 { 0.4, 5.4, 4.6 }, spatial::Vec3 { 0.1, 3.9, 4.9 } };
    const auto run = runFreeField (room, 8.0, source, receivers, { spatial::Face::left });

    for (std::size_t r = 0; r < receivers.size(); ++r)
        for (const auto frequency : { 25.0, 50.0, 80.0 })
        {
            CAPTURE (r, frequency);
            CHECK_THAT (decibels (relativeResponse (run, r, frequency)), WithinAbs (0.0, 0.1));
        }
}
