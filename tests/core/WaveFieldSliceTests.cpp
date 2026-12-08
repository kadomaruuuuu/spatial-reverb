// Tests of the slices of the wave simulation (LF-Step 7c; WaveField.h,
// FdtdSliceRecorder.h, docs/wave-acoustics-design.md 9.1,
// docs/acoustic-model.md 8.15).

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdParallelSolver.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/SimulationCache.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <span>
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

// A small rigid room; the slices through a point near its middle at
// frequencies up to 120 Hz (the maps' blocks are single cells: 1/8 of the
// wavelength at 120 Hz is 0.357 m, more than one cell of 0.229 m but less
// than two).
spatial::WaveFieldRequest makeRequest()
{
    spatial::WaveFieldRequest request;
    request.room = { 3.1, 2.4, 2.2 };
    request.speedOfSoundMetresPerSecond = 343.0;
    request.sourcePositionM = { 0.47, 0.33, 0.29 };
    request.receiverPositionsM = { { 2.61, 1.93, 1.71 }, { 1.5, 0.1, 2.1 } };
    request.maximumFrequencyHz = 150.0;
    request.pointsPerWavelength = 10.0;
    request.durationSeconds = 0.3;
    spatial::WaveFieldSliceRequest slices;
    slices.throughM = { 1.6, 1.3, 1.0 };
    slices.frequencies = { { 31.5, {} }, { 55.3, {} }, { 120.0, {} } };
    request.slices = slices;
    return request;
}

spatial::SimulationScene makeScene (const spatial::RoomDimensions& size, const spatial::AcousticMaterial& material, const Vec3& source,
                                    const Vec3& listener)
{
    spatial::SimulationScene scene { spatial::RoomModel (size, uniformMaterials (material)), {}, {}, spatial::Medium() };
    scene.source.positionM = source;
    scene.listener.positionM = listener;
    return scene;
}

spatial::WaveImpulseResponseSettings makeSettings (double maximumFrequencyHz, double lengthSeconds, bool recordSlices)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = maximumFrequencyHz;
    settings.lengthSeconds = lengthSeconds;
    settings.recordSlices = recordSlices;
    return settings;
}

void checkSameSlices (const spatial::WaveFieldSlices& a, const spatial::WaveFieldSlices& b)
{
    CHECK (a.request == b.request);
    CHECK (a.frameBlock == b.frameBlock);
    CHECK (a.levelBlock == b.levelBlock);
    CHECK (a.sumInterval == b.sumInterval);
    CHECK (a.frameTimesSeconds == b.frameTimesSeconds);
    CHECK (a.framePeaksPa == b.framePeaksPa);
    CHECK (a.frameDisplayPeakPa == b.frameDisplayPeakPa);
    CHECK (a.levelPeaksDb == b.levelPeaksDb);
    for (std::size_t s = 0; s < spatial::waveFieldSliceCount; ++s)
    {
        CHECK (a.slices[s].frames == b.slices[s].frames);
        CHECK (a.slices[s].levelsDb == b.slices[s].levelsDb);
    }
}

// The cell of block (a, b) of a slice (block size 1).
std::size_t cellOf (const spatial::FdtdGrid& grid, const spatial::WaveFieldSlice& slice, std::size_t a, std::size_t b)
{
    std::array<std::size_t, 3> cell {};
    cell[slice.normalAxis] = slice.layer;
    cell[slice.axes[0]] = a;
    cell[slice.axes[1]] = b;
    return grid.cellIndex (cell[0], cell[1], cell[2]);
}

// The mean of the cells of block (a, b) of size n, summed in the
// recorder's order (along axes[0] within each line along axes[1]).
double blockMean (const spatial::FdtdGrid& grid, const spatial::WaveFieldSlice& slice, std::size_t n, std::size_t a, std::size_t b,
                  std::span<const double> field)
{
    const auto countA = std::min (n, grid.cellCount (slice.axes[0]) - a * n);
    const auto countB = std::min (n, grid.cellCount (slice.axes[1]) - b * n);
    if (countA == 1 && countB == 1)
        return field[cellOf (grid, slice, a * n, b * n)];
    double sum = 0.0;
    for (std::size_t v = 0; v < countB; ++v)
        for (std::size_t u = 0; u < countA; ++u)
            sum += field[cellOf (grid, slice, a * n + u, b * n + v)];
    return sum / static_cast<double> (countA * countB);
}

// e^{-i 2 pi f n dt}, the angle reduced to one turn (as the recorder).
std::complex<double> turn (double frequencyHz, std::size_t step, double timeStepSeconds)
{
    const auto cycles = frequencyHz * static_cast<double> (step) * timeStepSeconds;
    return std::polar (1.0, -2.0 * std::numbers::pi * (cycles - std::floor (cycles)));
}

// Runs the request's room again step by step (with the result's walls) and
// calls visit(n, p^n) for each step.
template <typename Visit>
void replay (const spatial::WaveFieldRequest& request, const spatial::WaveFieldResult& result, Visit&& visit)
{
    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    spatial::FdtdWalls walls;
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
        walls[face] = result.walls[face].fit.admittance;
    const spatial::AcousticExcitation source (*grid, request.sourcePositionM, result.excitation);
    spatial::FdtdParallelSolver solver (*grid, walls);
    const auto steps = result.receiverSignals.front().size();
    for (std::size_t n = 0; n < steps; ++n)
    {
        if (n > 0)
            solver.advance (source.weights(), source.gain() * source.value (n - 1));
        visit (n, solver.current());
    }
}

// The bound of decodeWaveFieldFrame (WaveField.h) and of the frame's float.
double codeAllowance (double valuePa, double peakPa)
{
    return 0.0224 * (std::abs (valuePa) + peakPa / spatial::waveFieldFrameMu) + 1e-7 * std::abs (valuePa);
}
} // namespace

// The codes of the frames (WaveField.h): mu-law with mu = 255 on 127 steps,
// the code rounding 127 ln(1 + mu x) / ln(1 + mu); decoding stays within the
// bound given there.
TEST_CASE ("Wave field slice codes round the mu-law curve to the nearest step", "[fdtd][slices]")
{
    const auto peak = 2.5;
    CHECK (spatial::encodeWaveFieldFrame (0.0, peak) == 0);
    CHECK (spatial::encodeWaveFieldFrame (peak, peak) == 127);
    CHECK (spatial::encodeWaveFieldFrame (-peak, peak) == -127);
    CHECK (spatial::encodeWaveFieldFrame (3.0 * peak, peak) == 127);
    CHECK (spatial::decodeWaveFieldFrame (127, peak) == peak);
    CHECK (spatial::decodeWaveFieldFrame (0, peak) == 0.0);
    CHECK (spatial::encodeWaveFieldFrame (1.0, 0.0) == 0);
    CHECK (spatial::encodeWaveFieldFrame (std::numeric_limits<double>::quiet_NaN(), peak) == 0);
    CHECK (spatial::encodeWaveFieldFrame (1.0, std::numeric_limits<double>::infinity()) == 0);

    const auto mu = spatial::waveFieldFrameMu;
    int previous = -128;
    for (int i = -4000; i <= 4000; ++i)
    {
        // Values from -peak to peak, denser near 0.
        const auto x = static_cast<double> (i) / 4000.0;
        const auto value = peak * x * x * x;
        const auto code = static_cast<int> (spatial::encodeWaveFieldFrame (value, peak));
        CHECK (code >= previous);
        previous = code;
        CHECK (spatial::encodeWaveFieldFrame (-value, peak) == -code);
        const auto curve = 127.0 * std::log1p (mu * std::abs (value) / peak) / std::log1p (mu);
        // Away from the middle between two steps, the nearest step.
        if (std::abs (curve - std::floor (curve) - 0.5) > 1e-9)
            CHECK (std::abs (code) == static_cast<int> (std::lround (curve)));
        const auto decoded = spatial::decodeWaveFieldFrame (static_cast<std::int8_t> (code), peak);
        CHECK (std::abs (decoded - value) <= codeAllowance (value, peak));
    }

    // The code is the number of thresholds at or below x: k at T_k, k - 1
    // just below it (peak 1, so that x is the value).
    for (int k = 1; k <= 127; ++k)
    {
        CAPTURE (k);
        const auto threshold = (std::pow (1.0 + mu, (static_cast<double> (k) - 0.5) / 127.0) - 1.0) / mu;
        CHECK (spatial::encodeWaveFieldFrame (threshold, 1.0) == k);
        CHECK (spatial::encodeWaveFieldFrame (std::nextafter (threshold, 0.0), 1.0) == k - 1);
        CHECK (spatial::encodeWaveFieldFrame (-threshold, 1.0) == -k);
    }

    // A frame at once gives the codes of its values one by one, the values
    // that are not finite 0.
    std::mt19937 random (7);
    std::uniform_real_distribution<double> uniform (-1.0, 1.0);
    std::vector<float> values;
    for (auto i = 0; i < 20000; ++i)
    {
        const auto x = uniform (random);
        values.push_back (static_cast<float> (peak * x * x * x * x * x));
    }
    values.push_back (std::numeric_limits<float>::quiet_NaN());
    values.push_back (std::numeric_limits<float>::infinity());
    values.push_back (static_cast<float> (-4.0 * peak));
    std::vector<std::int8_t> codes (values.size(), 99);
    spatial::encodeWaveFieldFrames (values, peak, codes);
    for (std::size_t i = 0; i < values.size(); ++i)
        if (codes[i] != spatial::encodeWaveFieldFrame (static_cast<double> (values[i]), peak))
            FAIL_CHECK ("value " << values[i] << " code " << static_cast<int> (codes[i]));
    CHECK (codes[values.size() - 3] == 0);
    CHECK (codes[values.size() - 2] == 0);
    CHECK (codes[values.size() - 1] == -127);
    std::vector<std::int8_t> zeros (3, 99);
    spatial::encodeWaveFieldFrames (std::span<const float> (values.data(), 3), 0.0, zeros);
    CHECK (zeros == std::vector<std::int8_t> (3, 0));
}

// The frequencies of the plug-in's maps (owner's decision, 2026-12-08).
TEST_CASE ("Wave field slice frequencies are the lowest modes and the sixth-octave series", "[fdtd][slices]")
{
    const spatial::RoomDimensions room { 5.3, 4.1, 2.9 };
    const auto c = 343.0;
    const auto upper = 263.0;
    const auto frequencies = spatial::waveFieldSliceFrequencies (room, c, upper);

    std::size_t modes = 0;
    std::size_t series = 0;
    for (std::size_t i = 0; i < frequencies.size(); ++i)
    {
        const auto& entry = frequencies[i];
        CHECK (entry.frequencyHz <= upper);
        if (i > 0)
            CHECK (frequencies[i - 1].frequencyHz < entry.frequencyHz);
        if (entry.modes.empty())
        {
            const auto k = 6.0 * std::log2 (entry.frequencyHz / 20.0);
            CHECK (std::abs (k - std::round (k)) < 1e-9);
            ++series;
        }
        else
        {
            for (const auto& order : entry.modes)
                CHECK (std::abs (spatial::continuousModeFrequencyHz (room, c, order) - entry.frequencyHz) <= 1e-9 * entry.frequencyHz);
            ++modes;
        }
    }
    // 16 modes; 20 Hz to 263 Hz is 3.72 octaves, 23 points.
    CHECK (modes == 16);
    CHECK (series == 23);
    // The 16 lowest: those of the rigid box's list, in its order.
    const auto list = spatial::continuousRoomModes (room, c, upper, 16);
    std::vector<double> listed;
    for (const auto& entry : frequencies)
        if (! entry.modes.empty())
            listed.push_back (entry.frequencyHz);
    REQUIRE (list.modes.size() == 16);
    for (std::size_t i = 0; i < 16; ++i)
        CHECK (listed[i] == list.modes[i].continuousFrequencyHz);

    // In a cube the three axial modes are one frequency.
    const auto cube = spatial::waveFieldSliceFrequencies ({ 3.0, 3.0, 3.0 }, c, 100.0);
    const auto first = std::find_if (cube.begin(), cube.end(), [] (const spatial::WaveFieldSliceFrequency& entry) { return ! entry.modes.empty(); });
    REQUIRE (first != cube.end());
    CHECK (first->modes.size() == 3);
    CHECK (first->frequencyHz == c / 6.0);

    // A low upper edge: fewer modes, the series from 20 Hz.
    const auto few = spatial::waveFieldSliceFrequencies (room, c, 45.0);
    CHECK (std::count_if (few.begin(), few.end(), [] (const spatial::WaveFieldSliceFrequency& entry) { return ! entry.modes.empty(); }) == 2);
    CHECK (few.front().frequencyHz == 20.0);

    CHECK (spatial::waveFieldSliceFrequencies (room, c, std::numeric_limits<double>::quiet_NaN()).empty());
    CHECK (spatial::waveFieldSliceFrequencies (room, 0.0, 100.0).empty());
    CHECK (spatial::waveFieldSliceFrequencies ({ 0.0, 4.1, 2.9 }, c, 100.0).empty());
}

// Design 9.1: recording only reads the field. The signals of the room and
// of the reference are the same to the bit with and without the slices, for
// every thread count and with absorbing walls; the slices are the same for
// every thread count.
TEST_CASE ("Wave field slices change no signal of the run", "[fdtd][slices]")
{
    auto request = makeRequest();
    request.materials = uniformMaterials (preset ("plasterboard"));
    request.materials[spatial::faceIndex (spatial::Face::floor)] = preset ("carpet");
    request.freeFieldReference = true;
    auto plain = request;
    plain.slices.reset();

    const auto without = spatial::simulateWaveField (plain);
    REQUIRE (without.has_value());
    CHECK (without->slices == nullptr);
    std::shared_ptr<const spatial::WaveFieldSlices> firstSlices;
    for (const std::size_t threads : { std::size_t { 1 }, std::size_t { 3 }, std::size_t { 8 } })
    {
        CAPTURE (threads);
        request.threadCount = threads;
        const auto with = spatial::simulateWaveField (request);
        REQUIRE (with.has_value());
        REQUIRE (with->completed);
        CHECK (with->receiverSignals == without->receiverSignals);
        CHECK (with->freeFieldSignals == without->freeFieldSignals);
        CHECK (with->excitation == without->excitation);
        REQUIRE (with->slices != nullptr);
        if (firstSlices == nullptr)
            firstSlices = with->slices;
        else
            checkSameSlices (*with->slices, *firstSlices);
    }
}

// The frames are the field at their steps (to the codes' bound), and their
// peaks are the largest magnitudes of the three planes.
TEST_CASE ("Wave field slice frames are the field at their steps", "[fdtd][slices]")
{
    for (const std::size_t limit : { spatial::WaveFieldSliceRequest::defaultMaxFrameBytes, std::size_t { 40000 } })
    {
        CAPTURE (limit);
        auto request = makeRequest();
        request.slices->maxFrameBytes = limit;
        request.threadCount = 3;
        const auto result = spatial::simulateWaveField (request);
        REQUIRE (result.has_value());
        REQUIRE (result->slices != nullptr);
        const auto& slices = *result->slices;
        const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
        REQUIRE (grid.has_value());

        // The planes through the point's cell, their blocks and the limit.
        CHECK (slices.cellCounts == grid->cellCounts());
        const auto cellAt = [&] (double positionM, std::size_t axis) { return static_cast<std::size_t> (std::floor (positionM / grid->spacingM (axis))); };
        const auto& through = request.slices->throughM;
        CHECK (slices.throughCell == std::array<std::size_t, 3> { cellAt (through.x, 0), cellAt (through.y, 1), cellAt (through.z, 2) });
        CHECK (slices.throughCell == std::array<std::size_t, 3> { 7, 5, 4 });
        CHECK (slices.sourceCell == std::array<std::size_t, 3> { 2, 1, 1 });
        CHECK (slices.slices[0].plane == spatial::WaveFieldSlicePlane::xy);
        CHECK (slices.slices[1].plane == spatial::WaveFieldSlicePlane::xz);
        CHECK (slices.slices[2].plane == spatial::WaveFieldSlicePlane::yz);
        CHECK (slices.slices[0].layer == 4);
        CHECK (slices.slices[1].layer == 5);
        CHECK (slices.slices[2].layer == 7);
        CHECK (slices.slices[2].positionM == 7.5 * grid->spacingM (0));
        const auto frameCount = slices.frameTimesSeconds.size();
        CHECK (frameCount == 200);
        const auto blocksOf = [&] (std::size_t n) {
            std::size_t total = 0;
            for (const auto& slice : slices.slices)
                total += ((grid->cellCount (slice.axes[0]) + n - 1) / n) * ((grid->cellCount (slice.axes[1]) + n - 1) / n);
            return total;
        };
        const auto n = slices.frameBlock;
        CHECK (frameCount * blocksOf (n) <= limit);
        if (n > 1)
            CHECK (frameCount * blocksOf (n - 1) > limit);
        CHECK (n == (limit == spatial::WaveFieldSliceRequest::defaultMaxFrameBytes ? 1 : 2));
        for (const auto& slice : slices.slices)
        {
            CHECK (slice.frameCounts[0] == (grid->cellCount (slice.axes[0]) + n - 1) / n);
            CHECK (slice.frames.size() == frameCount * slice.frameCounts[0] * slice.frameCounts[1]);
        }

        const auto fs = result->sampleRateHz;
        const auto centre = (result->excitation.size() - 1) / 2;
        std::size_t compared = 0;
        replay (request, *result, [&] (std::size_t step, std::span<const double> field) {
            for (std::size_t f = 0; f < frameCount; ++f)
            {
                if (centre + static_cast<std::size_t> (std::llround (slices.frameTimesSeconds[f] * fs)) != step)
                    continue;
                CHECK (std::abs (slices.frameTimesSeconds[f] - 0.001 * static_cast<double> (f)) <= 0.5 / fs + 1e-12);
                double peak = 0.0;
                for (const auto& slice : slices.slices)
                    for (std::size_t b = 0; b < slice.frameCounts[1]; ++b)
                        for (std::size_t a = 0; a < slice.frameCounts[0]; ++a)
                        {
                            const auto value = blockMean (*grid, slice, n, a, b, field);
                            peak = std::max (peak, std::abs (static_cast<double> (static_cast<float> (value))));
                            const auto code = slice.frames[f * slice.frameCounts[0] * slice.frameCounts[1] + b * slice.frameCounts[0] + a];
                            const auto framePeakPa = static_cast<double> (slices.framePeaksPa[f]);
                            const auto decoded = spatial::decodeWaveFieldFrame (code, framePeakPa);
                            CHECK (std::abs (decoded - value) <= codeAllowance (value, framePeakPa));
                            ++compared;
                        }
                CHECK (static_cast<double> (slices.framePeaksPa[f]) == peak);
            }
        });
        CHECK (compared == frameCount * blocksOf (n));
        // The source is not near any plane's layer here: the display peak is
        // the largest of the frames' peaks.
        CHECK (slices.frameDisplayPeakPa == static_cast<double> (*std::max_element (slices.framePeaksPa.begin(), slices.framePeaksPa.end())));
    }
}

// Acoustic model 8.15: the level of a block is that of the field's transform
// at its cell (the last tenth of the run faded by a half cosine) over the
// excitation's, summed every step; summing every sumInterval steps changes it
// by less than 0.01 dB where it is within 40 dB of the maximum, in a room
// that absorbs.
TEST_CASE ("Wave field slice levels are the transform of the field at their cells", "[fdtd][slices]")
{
    auto request = makeRequest();
    request.materials = uniformMaterials (preset ("plasterboard"));
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->slices != nullptr);
    const auto& slices = *result->slices;
    const auto grid = spatial::FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    REQUIRE (grid.has_value());
    CHECK (slices.levelBlock == 1);
    // D = floor(fs / (2.2 f_max + 120)).
    CHECK (slices.sumInterval == static_cast<std::size_t> (std::floor (result->sampleRateHz / (2.2 * 150.0 + 120.0))));
    CHECK (slices.sumInterval >= 4);

    const auto& frequencies = request.slices->frequencies;
    const auto dt = 1.0 / result->sampleRateHz;
    std::vector<std::complex<double>> excitation (frequencies.size());
    for (std::size_t q = 0; q < frequencies.size(); ++q)
        for (std::size_t n = 0; n < result->excitation.size(); ++n)
            excitation[q] += result->excitation[n] * turn (frequencies[q].frequencyHz, n, dt);

    // Every block of the xz plane, summed at every step.
    const auto& slice = slices.slices[1];
    const auto blocks = slice.levelCounts[0] * slice.levelCounts[1];
    std::vector<std::complex<double>> sums (blocks * frequencies.size());
    const auto steps = result->receiverSignals.front().size();
    const auto fade = std::max<std::size_t> (1, steps / 10);
    replay (request, *result, [&] (std::size_t step, std::span<const double> field) {
        const auto left = steps - 1 - step;
        const auto weight = left >= fade ? 1.0 : 0.5 * (1.0 - std::cos (std::numbers::pi * static_cast<double> (left) / static_cast<double> (fade)));
        for (std::size_t o = 0; o < blocks; ++o)
        {
            const auto value = weight * field[cellOf (*grid, slice, o % slice.levelCounts[0], o / slice.levelCounts[0])];
            for (std::size_t q = 0; q < frequencies.size(); ++q)
                sums[o * frequencies.size() + q] += value * turn (frequencies[q].frequencyHz, step, dt);
        }
    });
    double largestDifference = 0.0;
    for (std::size_t q = 0; q < frequencies.size(); ++q)
    {
        CAPTURE (frequencies[q].frequencyHz);
        double highest = -1e300;
        for (std::size_t o = 0; o < blocks; ++o)
            highest = std::max (highest, 20.0 * std::log10 (std::abs (sums[o * frequencies.size() + q]) / std::abs (excitation[q])));
        for (std::size_t o = 0; o < blocks; ++o)
        {
            const auto expected = 20.0 * std::log10 (std::abs (sums[o * frequencies.size() + q]) / std::abs (excitation[q]));
            const auto recorded = static_cast<double> (slice.levelsDb[q * blocks + o]);
            if (expected > highest - 40.0)
            {
                largestDifference = std::max (largestDifference, std::abs (recorded - expected));
                CHECK (std::abs (recorded - expected) < 0.01);
            }
        }
        // No block is near the source: the peak is the largest of the three planes.
        float peak = spatial::lowestWaveFieldLevelDb;
        for (const auto& plane : slices.slices)
        {
            const auto cells = plane.levelCounts[0] * plane.levelCounts[1];
            for (std::size_t o = 0; o < cells; ++o)
                peak = std::max (peak, plane.levelsDb[q * cells + o]);
        }
        CHECK (slices.levelPeaksDb[q] == peak);
    }
    CAPTURE (largestDifference);
    CHECK (largestDifference > 0.0);
}

// The (1, 0, 0) mode of a rigid room has its node in the middle of the
// room along x: at its frequency the level there is far below the level at
// the two end walls.
TEST_CASE ("Wave field slice map shows the node of the first axial mode", "[fdtd][slices]")
{
    spatial::WaveFieldRequest request;
    request.room = { 4.0, 3.0, 2.5 };
    request.speedOfSoundMetresPerSecond = 343.0;
    request.sourcePositionM = { 0.5, 0.4, 0.4 };
    request.receiverPositionsM = { { 3.1, 2.2, 1.9 } };
    request.maximumFrequencyHz = 150.0;
    request.durationSeconds = 1.0;
    spatial::WaveFieldSliceRequest slices;
    slices.throughM = { 2.0, 1.5, 1.25 };
    slices.frequencies = spatial::waveFieldSliceFrequencies (request.room, request.speedOfSoundMetresPerSecond, 75.0);
    request.slices = slices;
    const auto axial = std::find_if (slices.frequencies.begin(), slices.frequencies.end(), [] (const spatial::WaveFieldSliceFrequency& entry) {
        return entry.modes == std::vector<spatial::ModeOrder> { { 1, 0, 0 } };
    });
    REQUIRE (axial != slices.frequencies.end());
    CHECK (axial->frequencyHz == 343.0 / 8.0);
    const auto q = static_cast<std::size_t> (axial - slices.frequencies.begin());

    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->slices != nullptr);
    // 14 cells along x in blocks of 2: the middle block holds the two cells
    // on either side of x = 2 m.
    const auto& plane = result->slices->slices[0];
    CHECK (result->slices->levelBlock == 2);
    REQUIRE (plane.levelCounts[0] == 7);
    const auto blocks = plane.levelCounts[0] * plane.levelCounts[1];
    for (std::size_t b = 0; b < plane.levelCounts[1]; ++b)
    {
        CAPTURE (b);
        const auto level = [&] (std::size_t a) { return plane.levelsDb[q * blocks + b * plane.levelCounts[0] + a]; };
        CHECK (level (3) < level (0) - 20.0f);
        CHECK (level (3) < level (6) - 20.0f);
        for (std::size_t a = 0; a < plane.levelCounts[0]; ++a)
            CHECK (level (3) <= level (a));
    }
}

// The estimate counts the slices' memory (recording and result) in the
// room's phase and their result in the reference's, and not their reading
// in the updates.
TEST_CASE ("Wave field estimate counts the slices' memory", "[fdtd][slices][budget]")
{
    auto request = makeRequest();
    auto plain = request;
    plain.slices.reset();
    const auto with = spatial::estimateWaveField (request);
    const auto without = spatial::estimateWaveField (plain);
    REQUIRE (with.has_value());
    REQUIRE (without.has_value());
    CHECK (without->sliceRecordingBytes == 0);
    CHECK (without->sliceResultBytes == 0);
    CHECK (with->cellUpdates == without->cellUpdates);
    CHECK (with->steps == without->steps);

    // 200 frames of every cell of the three planes, the maps of single
    // cells at 3 frequencies (and the 8 pending means of each).
    const auto& counts = with->grid.cellCounts;
    const auto cells = counts[0] * counts[1] + counts[0] * counts[2] + counts[1] * counts[2];
    CHECK (with->sliceRecordingBytes == 200 * cells * 4 + cells * 3 * 16 + 8 * cells * 8);
    CHECK (with->sliceResultBytes == 200 * cells + cells * 3 * 4 + 200 * 12 + 3 * 4);
    CHECK (with->memoryBytes == without->memoryBytes + with->sliceRecordingBytes + with->sliceResultBytes);

    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->slices != nullptr);
    CHECK (result->slices->bytes() == with->sliceResultBytes);

    // With the reference: its phase holds the slices' result.
    request.freeFieldReference = true;
    plain.freeFieldReference = true;
    const auto referenceWith = spatial::estimateWaveField (request);
    const auto referenceWithout = spatial::estimateWaveField (plain);
    REQUIRE (referenceWith.has_value());
    REQUIRE (referenceWithout.has_value());
    CHECK (referenceWith->memoryBytes >= referenceWithout->memoryBytes + referenceWith->sliceResultBytes);
    CHECK (referenceWith->cellUpdates == referenceWithout->cellUpdates);

    // A budget that the slices push over.
    request.budget.maxMemoryBytes = referenceWith->memoryBytes - 1;
    CHECK (spatial::estimateWaveField (request)->budgetCheck == spatial::WaveFieldBudgetCheck::overMemory);
    CHECK_FALSE (spatial::simulateWaveField (request).has_value());
    plain.budget.maxMemoryBytes = referenceWith->memoryBytes - 1;
    CHECK (spatial::estimateWaveField (plain)->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);
}

// Over the limit of the maps, their cells are averaged in larger blocks;
// the maps' blocks are at least those that keep 1/8 of the shortest
// wavelength.
TEST_CASE ("Wave field slice maps are averaged in blocks within their limit", "[fdtd][slices]")
{
    auto request = makeRequest();
    const auto counts = spatial::estimateWaveField (request)->grid.cellCounts;
    const auto blocksOf = [&] (std::size_t n) {
        const auto along = [&] (std::size_t axis) { return (counts[axis] + n - 1) / n; };
        return along (0) * along (1) + along (0) * along (2) + along (1) * along (2);
    };
    request.slices->maxLevelBytes = blocksOf (3) * 3 * 4;
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->slices != nullptr);
    CHECK (result->slices->levelBlock == 3);
    for (const auto& slice : result->slices->slices)
        CHECK (slice.levelsDb.size() == 3 * ((counts[slice.axes[0]] + 2) / 3) * ((counts[slice.axes[1]] + 2) / 3));

    // Up to 60 Hz the blocks reach 1/8 of 5.7 m, 3 cells of 0.229 m.
    auto low = makeRequest();
    low.slices->frequencies = { { 40.0, {} }, { 60.0, {} } };
    const auto lowResult = spatial::simulateWaveField (low);
    REQUIRE (lowResult.has_value());
    CHECK (lowResult->slices->levelBlock == static_cast<std::size_t> (std::floor (343.0 / (8.0 * 60.0 * lowResult->grid.spacingM[0]))));
    CHECK (lowResult->slices->levelBlock == 3);
}

// The slices' settings that simulateWaveField refuses (WaveField.h).
TEST_CASE ("Wave field slices refuse what cannot be recorded", "[fdtd][slices]")
{
    const auto refused = [] (const std::function<void (spatial::WaveFieldSliceRequest&)>& change) {
        auto request = makeRequest();
        change (*request.slices);
        return ! spatial::estimateWaveField (request).has_value() && ! spatial::simulateWaveField (request).has_value();
    };
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    CHECK (refused ([] (auto& s) { s.throughM = { 3.2, 1.0, 1.0 }; }));
    CHECK (refused ([nan] (auto& s) { s.throughM = { nan, 1.0, 1.0 }; }));
    CHECK (refused ([] (auto& s) { s.frequencies.push_back ({ 150.1, {} }); }));
    CHECK (refused ([] (auto& s) { s.frequencies.push_back ({ 0.0, {} }); }));
    CHECK (refused ([nan] (auto& s) { s.frequencies.push_back ({ nan, {} }); }));
    CHECK (refused ([] (auto& s) { s.frequencies.assign (spatial::WaveFieldSliceRequest::maxFrequencyCount + 1, { 50.0, {} }); }));
    CHECK (refused ([] (auto& s) { s.frameIntervalSeconds = 0.0; }));
    CHECK (refused ([nan] (auto& s) { s.frameIntervalSeconds = nan; }));
    CHECK (refused ([] (auto& s) { s.frameEndSeconds = -0.1; }));
    CHECK (refused ([] (auto& s) { s.frameEndSeconds = 61.0; }));
    CHECK (refused ([] (auto& s) { s.frameIntervalSeconds = 1e-5; }));
    CHECK (refused ([] (auto& s) { s.maxFrameBytes = 599; }));
    CHECK (refused ([] (auto& s) { s.maxLevelBytes = 35; }));

    // At the limits themselves: blocks as large as the grid.
    auto request = makeRequest();
    request.slices->maxFrameBytes = 600;
    request.slices->maxLevelBytes = 36;
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    for (const auto& slice : result->slices->slices)
    {
        CHECK (slice.frameCounts == std::array<std::size_t, 2> { 1, 1 });
        CHECK (slice.levelCounts == std::array<std::size_t, 2> { 1, 1 });
    }
    // No frames and no frequencies record nothing but the planes.
    request = makeRequest();
    request.slices->frameEndSeconds = 0.0;
    request.slices->frequencies.clear();
    const auto empty = spatial::simulateWaveField (request);
    REQUIRE (empty.has_value());
    REQUIRE (empty->slices != nullptr);
    CHECK (empty->slices->frameTimesSeconds.empty());
    CHECK (empty->slices->bytes() == 0);
    // A stopped run keeps none.
    std::size_t asked = 0;
    const auto stopped = spatial::simulateWaveField (makeRequest(), [&asked] { return ++asked < 10; });
    REQUIRE (stopped.has_value());
    CHECK_FALSE (stopped->completed);
    CHECK (stopped->slices == nullptr);
}

// The cache tells requests with slices apart, counts their bytes and lists
// the kept maximum frequencies whatever their slices' frequencies.
TEST_CASE ("Simulation cache compares and counts the slices", "[fdtd][slices][cache]")
{
    CHECK (spatial::SimulationCache::defaultMaxBytes == std::size_t { 48 } * 1024 * 1024);
    CHECK (spatial::SimulationCache::defaultMaxEntries == 4);

    spatial::SimulationCache cache;
    auto request = makeRequest();
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    const auto expectedBytes = spatial::SimulationCache::resultBytes (*result);
    std::size_t samples = result->excitation.size();
    for (const auto& signal : result->receiverSignals)
        samples += signal.size();
    CHECK (expectedBytes == samples * sizeof (double) + result->slices->bytes());
    REQUIRE (cache.store (request, *result));
    CHECK (cache.bytes() == expectedBytes);
    CHECK (cache.find (request) != nullptr);

    auto plain = request;
    plain.slices.reset();
    CHECK (cache.find (plain) == nullptr);
    auto moved = request;
    moved.slices->throughM.x += 0.01;
    CHECK (cache.find (moved) == nullptr);
    auto shorter = request;
    shorter.slices->frameEndSeconds = 0.1;
    CHECK (cache.find (shorter) == nullptr);
    auto smaller = request;
    smaller.slices->maxLevelBytes /= 2;
    CHECK (cache.find (smaller) == nullptr);
    auto other = request;
    other.slices->frequencies.pop_back();
    CHECK (cache.find (other) == nullptr);
    // The frequencies follow the maximum frequency: another f_max with other
    // frequencies is listed for the reuse.
    other.maximumFrequencyHz = 120.0;
    CHECK (cache.maximumFrequenciesHz (other) == std::vector<double> { 150.0 });
    CHECK (cache.maximumFrequenciesHz (plain).empty());
    CHECK (cache.maximumFrequenciesHz (moved).empty());
}

// The low-frequency IR records the slices on request through the listener
// at the frequencies up to f_max / 2, and is the same to the bit with or
// without them.
TEST_CASE ("Low-frequency IR with slices is the IR without them", "[fdtd][slices]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    const auto with = spatial::generateWaveImpulseResponse (scene, makeSettings (180.0, 0.3, true));
    const auto without = spatial::generateWaveImpulseResponse (scene, makeSettings (180.0, 0.3, false));
    REQUIRE (with.accepted);
    REQUIRE (without.accepted);
    CHECK (with.channels == without.channels);
    CHECK (with.internalSignals == without.internalSignals);
    CHECK (without.slices == nullptr);
    REQUIRE (with.slices != nullptr);
    CHECK (with.slices->request.throughM == scene.listener.positionM);
    CHECK (with.slices->request.frequencies == spatial::waveFieldSliceFrequencies (scene.room.dimensions(), scene.medium.speedOfSound(), 90.0));
    CHECK (with.slices->request.frameIntervalSeconds == spatial::WaveFieldSliceRequest::defaultFrameIntervalSeconds);

    const auto request = spatial::makeWaveFieldRequest (scene, makeSettings (180.0, 0.3, true));
    REQUIRE (request.has_value());
    REQUIRE (request->slices.has_value());
    CHECK (request->slices->frequencies == with.slices->request.frequencies);
    CHECK_FALSE (spatial::makeWaveFieldRequest (scene, makeSettings (180.0, 0.3, false))->slices.has_value());
}

// Design 7 with the slices: lowering the crossover uses the result kept for
// a higher f_max, slices included; filtered to the new crossover, its
// frequencies are those the new crossover asks for.
TEST_CASE ("Simulation cache gives the slices of a higher maximum frequency", "[fdtd][slices][cache]")
{
    const auto scene = makeScene ({ 3.1, 2.4, 2.2 }, preset ("plasterboard"), { 0.8, 0.7, 1.1 }, { 2.2, 1.6, 1.2 });
    spatial::SimulationCache cache;
    const auto settingsFor = [] (double crossoverHz) { return makeSettings (spatial::defaultWaveMaximumFrequency (crossoverHz), 0.3, true); };

    const auto at100 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (100.0), cache, spatial::minimumWaveMaximumFrequency (100.0));
    REQUIRE (at100.response.accepted);
    REQUIRE (at100.response.slices != nullptr);
    const auto at90 = spatial::generateCachedWaveImpulseResponse (scene, settingsFor (90.0), cache, spatial::minimumWaveMaximumFrequency (90.0));
    CHECK (at90.fromCache);
    CHECK (at90.response.slices == at100.response.slices);

    std::vector<spatial::WaveFieldSliceFrequency> filtered;
    for (const auto& entry : at90.response.slices->request.frequencies)
        if (entry.frequencyHz <= 90.0)
            filtered.push_back (entry);
    CHECK (filtered == spatial::waveFieldSliceFrequencies (scene.room.dimensions(), scene.medium.speedOfSound(), 90.0));
}
