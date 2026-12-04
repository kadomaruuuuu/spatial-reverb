#include <spatial/AcousticListener.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/RandomStream.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/Reflection.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <numbers>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::EnergyHistogram;
using spatial::HistogramChannel;
using spatial::RayTracer;
using spatial::RayTracingResult;
using spatial::RayTracingSettings;
using spatial::RoomDimensions;
using spatial::SimulationBands;
using spatial::SimulationScene;
using spatial::simulationBandCount;
using spatial::Vec3;

// Statistical checks (docs/acoustic-model.md 4.7, test-strategy.md 4):
// every condition is traced with the seeds 0..15, and a mean is compared
// with its standard error SE (sample standard deviation / sqrt(16)). The
// seeds are fixed, so the results do not change between runs.
//
// Under the hypothesis that the code is right, (mean - expected) / SE
// follows Student's t with 15 degrees of freedom: |t| > 3 has a probability
// of 0.9 %, |t| > 4 of 0.12 %. The 8 bands of one window come from the same
// rays and move together, so they count as about one comparison. A check
// that makes up to 5 comparisons uses 3 SE (the initial value of 4.7); a
// check that makes more uses 4 SE, so that the chance of a failure by
// chance alone stays near 1 % for the whole check.
//
// Below the t test there is a floor: a difference of at most 0.5 % of the
// window's whole energy (0.02 dB) passes. Some windows get only a few rays,
// or none, through the receiver sphere along the paths being compared; then
// the 16 seeds give the same value, the standard error is 0 (or rounding
// noise) and t means nothing. Measured for condition 2 (s = 0 and 0.5,
// N_ism = 6, window 60-80 ms): with 1024 rays no seed hit the sphere along
// those paths, which carry 0.16 % of the window; with 65536 rays the same
// difference had |t| < 1.7.

namespace
{
using Materials = std::array<spatial::AcousticMaterial, spatial::faceCount>;

constexpr std::uint64_t seedCount = 16;
constexpr double fewComparisons = 3.0;
constexpr double manyComparisons = 4.0;
constexpr double floorFraction = 0.005;

spatial::AcousticMaterial flatMaterial (double absorption, double scattering)
{
    spatial::MaterialBands bands {};
    bands.fill (absorption);
    return spatial::makeCustomMaterial ("test", bands, scattering);
}

Materials uniformMaterials (double absorption, double scattering)
{
    Materials materials;
    materials.fill (flatMaterial (absorption, scattering));
    return materials;
}

const spatial::AcousticMaterial& preset (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

Materials mixedMaterials()
{
    return { preset ("concrete"), preset ("brick"), preset ("marble"), preset ("wood"), preset ("carpet"), preset ("plasterboard") };
}

SimulationScene makeScene (const RoomDimensions& size, const Materials& materials, const Vec3& sourceM, const Vec3& listenerM, double yawDegrees = 0.0)
{
    return { spatial::RoomModel (size, materials), { sourceM, {} }, { listenerM, { yawDegrees, 0.0 } }, spatial::Medium() };
}

RayTracingSettings makeSettings (const SimulationScene& scene, std::uint64_t rays, double irLengthSeconds)
{
    RayTracingSettings settings;
    settings.rayCount = rays;
    settings.timeFrame = spatial::wetTimeFrame (scene, irLengthSeconds);
    return settings;
}

RayTracingResult trace (const SimulationScene& scene, const RayTracingSettings& settings)
{
    auto result = spatial::traceRays (scene, settings);
    REQUIRE (result.accepted);
    REQUIRE (result.completed);
    return result;
}

double sum (const SimulationBands& values)
{
    auto total = 0.0;
    for (const auto value : values)
        total += value;
    return total;
}

// Energy of one channel in windows of binsPerWindow bins: [window][band].
using Windows = std::vector<SimulationBands>;

Windows windowSums (const EnergyHistogram& histogram, std::size_t binsPerWindow, HistogramChannel channel = HistogramChannel::mono)
{
    Windows windows ((histogram.binCount() + binsPerWindow - 1) / binsPerWindow, SimulationBands {});
    for (std::size_t bin = 0; bin < histogram.binCount(); ++bin)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            windows[bin / binsPerWindow][band] += histogram.at (channel, bin)[band];
    return windows;
}

Windows totalOnly (const Windows& windows)
{
    Windows total (1, SimulationBands {});
    for (const auto& window : windows)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            total[0][band] += window[band];
    return total;
}

Windows difference (const Windows& a, const Windows& b)
{
    auto result = a;
    for (std::size_t window = 0; window < result.size(); ++window)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            result[window][band] -= b[window][band];
    return result;
}

// One Windows per seed.
using Samples = std::vector<Windows>;

Samples traceSeeds (const SimulationScene& scene, RayTracingSettings settings, std::size_t binsPerWindow)
{
    Samples samples;
    for (std::uint64_t seed = 0; seed < seedCount; ++seed)
    {
        settings.seed = seed;
        samples.push_back (windowSums (trace (scene, settings).histogram, binsPerWindow));
    }
    return samples;
}

Samples differences (const Samples& a, const Samples& b)
{
    Samples result;
    for (std::size_t seed = 0; seed < a.size(); ++seed)
        result.push_back (difference (a[seed], b[seed]));
    return result;
}

Samples totals (const Samples& samples)
{
    Samples result;
    for (const auto& windows : samples)
        result.push_back (totalOnly (windows));
    return result;
}

struct Estimate
{
    double mean = 0.0;
    double standardError = 0.0;
};

Estimate estimate (const Samples& samples, std::size_t window, std::size_t band)
{
    const auto count = static_cast<double> (samples.size());
    auto mean = 0.0;
    for (const auto& windows : samples)
        mean += windows[window][band];
    mean /= count;
    auto squares = 0.0;
    for (const auto& windows : samples)
        squares += (windows[window][band] - mean) * (windows[window][band] - mean);
    return { mean, std::sqrt (squares / (count - 1.0) / count) };
}

// Checks every window and band of the samples against expected: the
// difference must be within limit standard errors, or within floorFraction
// of scale (the whole energy of that window, see the top of this file).
void checkMeans (const Samples& samples, const Windows& expected, double limit, const Windows& scale)
{
    REQUIRE (! samples.empty());
    REQUIRE (samples.front().size() == expected.size());
    REQUIRE (scale.size() == expected.size());
    for (std::size_t window = 0; window < expected.size(); ++window)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto [mean, standardError] = estimate (samples, window, band);
            const auto target = expected[window][band];
            const auto t = standardError > 0.0 ? (mean - target) / standardError : 0.0;
            const auto floor = floorFraction * std::abs (scale[window][band]);
            CAPTURE (window, band, mean, target, standardError, t, floor);
            CHECK (std::abs (mean - target) <= std::max (limit * standardError, floor));
        }
}

void checkMeans (const Samples& samples, const Windows& expected, double limit)
{
    checkMeans (samples, expected, limit, expected);
}

// The mean over the seeds, as a scale for checkMeans.
Windows meanOf (const Samples& samples)
{
    Windows mean (samples.front().size(), SimulationBands {});
    for (std::size_t window = 0; window < mean.size(); ++window)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            mean[window][band] = estimate (samples, window, band).mean;
    return mean;
}

void checkZeroMean (const Samples& samples, double limit, const Windows& scale)
{
    REQUIRE (! samples.empty());
    checkMeans (samples, Windows (samples.front().size(), SimulationBands {}), limit, scale);
}

// Energy of every mirror-only path with minOrder to maxOrder reflections,
// binned as the ray tracer bins arrivals (acoustic-model.md 4.5). The
// lattice of acoustic-model.md 4.2 is walked here to any order, apart from
// the product code, which stops at order 6.
Windows imageEnergies (const SimulationScene& scene, const RayTracingSettings& settings, std::size_t binsPerWindow, int minOrder, int maxOrder)
{
    const RayTracer tracer (scene, settings);
    const auto speed = scene.medium.speedOfSound();
    const auto maxPathM = tracer.maxPathLengthM();
    const auto bins = tracer.binCount();
    Windows windows ((bins + binsPerWindow - 1) / binsPerWindow, SimulationBands {});

    const auto& size = scene.room.dimensions();
    const std::array<double, 3> extent { size.widthM, size.depthM, size.heightM };
    const auto& s = scene.source.positionM;
    const auto& l = scene.listener.positionM;
    const std::array<double, 3> source { s.x, s.y, s.z };
    std::array<int, 3> reach {};
    for (std::size_t axis = 0; axis < 3; ++axis)
        reach[axis] = static_cast<int> (std::ceil (maxPathM / (2.0 * extent[axis]))) + 1;

    std::array<SimulationBands, spatial::faceCount> factors {};
    for (const auto face : spatial::allFaces)
    {
        const auto& material = scene.room.material (face);
        factors[spatial::faceIndex (face)] = spatial::reflectionEnergyFactors (material);
        for (auto& factor : factors[spatial::faceIndex (face)])
            factor *= 1.0 - material.scattering;
    }

    for (int nx = -reach[0]; nx <= reach[0]; ++nx)
        for (int ny = -reach[1]; ny <= reach[1]; ++ny)
            for (int nz = -reach[2]; nz <= reach[2]; ++nz)
                for (int q = 0; q < 8; ++q)
                {
                    const std::array<int, 3> cell { nx, ny, nz };
                    const std::array<int, 3> mirrored { q & 1, (q >> 1) & 1, (q >> 2) & 1 };
                    std::array<double, 3> image {};
                    std::array<int, spatial::faceCount> counts {};
                    auto order = 0;
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        image[axis] = 2.0 * cell[axis] * extent[axis] + (1 - 2 * mirrored[axis]) * source[axis];
                        counts[2 * axis] = std::abs (cell[axis] - mirrored[axis]);
                        counts[2 * axis + 1] = std::abs (cell[axis]);
                        order += counts[2 * axis] + counts[2 * axis + 1];
                    }
                    if (order < minOrder || order > maxOrder)
                        continue;
                    const auto pathM = spatial::distance (Vec3 { image[0], image[1], image[2] }, l);
                    if (pathM > maxPathM)
                        continue;

                    const auto wetSeconds = pathM / speed - settings.timeFrame.originSeconds;
                    const auto bin = std::min (bins - 1, wetSeconds > 0.0 ? static_cast<std::size_t> (wetSeconds / settings.binWidthSeconds) : std::size_t { 0 });
                    const auto air = scene.medium.airEnergyFactors (pathM);
                    for (std::size_t band = 0; band < simulationBandCount; ++band)
                    {
                        auto energy = air[band] / (pathM * pathM);
                        for (std::size_t face = 0; face < spatial::faceCount; ++face)
                            energy *= std::pow (factors[face][band], counts[face]);
                        windows[bin / binsPerWindow][band] += energy;
                    }
                }
    return windows;
}

// Keeps the windows that hold at least minShare of the expected total
// (1 kHz band), in samples and expected alike. Windows with less get few
// rays or none, and are left to the check of the total.
std::pair<Samples, Windows> mainWindows (const Samples& samples, const Windows& expected, double minShare)
{
    const auto total = totalOnly (expected)[0][3];
    std::vector<std::size_t> kept;
    for (std::size_t window = 0; window < expected.size(); ++window)
        if (expected[window][3] >= minShare * total)
            kept.push_back (window);

    Samples keptSamples;
    for (const auto& windows : samples)
    {
        Windows selected;
        for (const auto window : kept)
            selected.push_back (windows[window]);
        keptSamples.push_back (selected);
    }
    Windows keptExpected;
    for (const auto window : kept)
        keptExpected.push_back (expected[window]);
    return { keptSamples, keptExpected };
}

// The product's image sources of order 1..N, binned like imageEnergies.
Windows productImageEnergies (const SimulationScene& scene, const RayTracingSettings& settings, std::size_t binsPerWindow, int order)
{
    const RayTracer tracer (scene, settings);
    const auto bins = tracer.binCount();
    Windows windows ((bins + binsPerWindow - 1) / binsPerWindow, SimulationBands {});
    spatial::ImageSourceSettings imageSettings;
    imageSettings.maxOrder = order;
    imageSettings.maxPathLengthM = tracer.maxPathLengthM();
    for (const auto& image : spatial::computeImageSources (scene, imageSettings))
    {
        if (image.order == 0)
            continue;
        const auto wetSeconds = image.arrivalTimeSeconds - settings.timeFrame.originSeconds;
        const auto bin = std::min (bins - 1, wetSeconds > 0.0 ? static_cast<std::size_t> (wetSeconds / settings.binWidthSeconds) : std::size_t { 0 });
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            windows[bin / binsPerWindow][band] += image.amplitude[band] * image.amplitude[band];
    }
    return windows;
}

Samples addToEach (const Samples& samples, const Windows& offset)
{
    Samples result;
    for (const auto& windows : samples)
    {
        auto sumWindows = windows;
        for (std::size_t window = 0; window < sumWindows.size(); ++window)
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                sumWindows[window][band] += offset[window][band];
        result.push_back (sumWindows);
    }
    return result;
}

// Traces the groups on several threads, in whatever order they finish,
// the way the simulation manager will (threading-model.md).
RayTracingResult traceOnThreads (const RayTracer& tracer, unsigned threadCount)
{
    spatial::RayGroupAccumulator accumulator (tracer);
    std::mutex mutex;
    std::atomic<std::size_t> nextGroup { 0 };
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < threadCount; ++i)
        threads.emplace_back ([&] {
            for (auto group = nextGroup++; group < RayTracingSettings::groupCount; group = nextGroup++)
            {
                auto result = tracer.traceGroup (group);
                const std::scoped_lock lock (mutex);
                accumulator.add (group, std::move (result));
            }
        });
    for (auto& thread : threads)
        thread.join();
    return accumulator.take();
}

void requireSameResult (const RayTracingResult& a, const RayTracingResult& b)
{
    REQUIRE (a.histogram == b.histogram);
    REQUIRE (a.statistics.rays == b.statistics.rays);
    REQUIRE (a.statistics.reflections == b.statistics.reflections);
    REQUIRE (a.statistics.absorbed == b.statistics.absorbed);
    REQUIRE (a.statistics.endedAtMaxPath == b.statistics.endedAtMaxPath);
    REQUIRE (a.statistics.endedBelowThreshold == b.statistics.endedBelowThreshold);
    REQUIRE (a.statistics.endedAtMaxReflections == b.statistics.endedAtMaxReflections);
}

const RoomDimensions mediumRoom { 6.0, 5.0, 3.5 };
const Vec3 mediumSource { 1.5, 1.2, 1.4 };
const Vec3 mediumListener { 4.2, 3.1, 1.6 };
} // namespace

TEST_CASE ("Ray tracing settings are clamped into their ranges", "[core][raytracing]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), mediumSource, mediumListener);
    RayTracingSettings settings;
    settings.rayCount = 0;
    settings.maxReflections = -5;
    settings.energyThreshold = std::numeric_limits<double>::quiet_NaN();
    settings.imageSourceOrder = 9;
    settings.receiverRadiusM = std::numeric_limits<double>::quiet_NaN();
    settings.binWidthSeconds = 0.0;
    settings.stereoSeparation = 2.0;
    settings.timeFrame = { -1.0, 100.0 };

    const RayTracer low (scene, settings);
    CHECK (low.settings().rayCount == 1);
    CHECK (low.settings().maxReflections == 0);
    CHECK (low.settings().energyThreshold == 0.0);
    CHECK (low.settings().imageSourceOrder == 6);
    CHECK (low.settings().receiverRadiusM == RayTracingSettings::minReceiverRadiusM);
    CHECK (low.settings().binWidthSeconds == RayTracingSettings::minBinWidthSeconds);
    CHECK (low.settings().stereoSeparation == 1.0);
    CHECK (low.settings().timeFrame.originSeconds == 0.0);
    CHECK (low.settings().timeFrame.lengthSeconds == spatial::IrTimeFrame::maxLengthSeconds);

    settings.rayCount = std::uint64_t { 1 } << 40;
    settings.maxReflections = 1 << 30;
    settings.energyThreshold = 5.0;
    settings.imageSourceOrder = -1;
    settings.receiverRadiusM = 5.0;
    settings.binWidthSeconds = 1.0;
    settings.stereoSeparation = -1.0;
    settings.timeFrame = { std::numeric_limits<double>::quiet_NaN(), 0.0 };

    const RayTracer high (scene, settings);
    CHECK (high.settings().rayCount == RayTracingSettings::maxRayCount);
    CHECK (high.settings().maxReflections == RayTracingSettings::maxMaxReflections);
    CHECK (high.settings().energyThreshold == 1.0);
    CHECK (high.settings().imageSourceOrder == 0);
    CHECK (high.settings().receiverRadiusM == RayTracingSettings::maxReceiverRadiusM);
    CHECK (high.settings().binWidthSeconds == RayTracingSettings::maxBinWidthSeconds);
    CHECK (high.settings().stereoSeparation == 0.0);
    CHECK (high.settings().timeFrame.originSeconds == 0.0);
    CHECK (high.settings().timeFrame.lengthSeconds == spatial::IrTimeFrame::minLengthSeconds);
}

TEST_CASE ("The histogram covers the IR length in bins of the set width", "[core][raytracing]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), mediumSource, mediumListener);
    auto settings = makeSettings (scene, 64, 0.2);
    const RayTracer tracer (scene, settings);
    CHECK (tracer.binCount() == 200);
    CHECK_THAT (tracer.maxPathLengthM(), WithinRel (scene.medium.speedOfSound() * settings.timeFrame.originSeconds + scene.medium.speedOfSound() * 0.2, 1e-12));

    settings.binWidthSeconds = 0.003;
    CHECK (RayTracer (scene, settings).binCount() == 67); // 66.7 bins, rounded up
}

TEST_CASE ("The rays are split into 32 fixed groups that cover every ray once", "[core][raytracing]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), mediumSource, mediumListener);
    for (const std::uint64_t rays : { std::uint64_t { 1 }, std::uint64_t { 5 }, std::uint64_t { 31 }, std::uint64_t { 32 }, std::uint64_t { 1000 }, std::uint64_t { 16384 } })
    {
        CAPTURE (rays);
        const RayTracer tracer (scene, makeSettings (scene, rays, 0.1));
        std::uint64_t next = 0;
        for (std::size_t group = 0; group < RayTracingSettings::groupCount; ++group)
        {
            const auto [first, end] = tracer.groupRays (group);
            CHECK (first == next);
            CHECK (end >= first);
            CHECK (end - first <= rays / RayTracingSettings::groupCount + 1);
            next = end;
        }
        CHECK (next == rays);
    }

    const RayTracer tracer (scene, makeSettings (scene, 64, 0.1));
    const auto outside = tracer.traceGroup (RayTracingSettings::groupCount);
    CHECK_FALSE (outside.completed);
    CHECK (outside.statistics.rays == 0);
}

TEST_CASE ("Quality presets have the ray counts and reflection limits of the design", "[core][raytracing]")
{
    // acoustic-model.md 4.6: the ray counts of the requirements, the
    // reflection limits chosen from the measurements in performance.md 8.
    const auto check = [] (spatial::SimulationQuality quality, std::uint64_t rays, int reflections) {
        const auto preset = spatial::qualityPreset (quality);
        CHECK (preset.rayCount == rays);
        CHECK (preset.maxReflections == reflections);
        CHECK (preset.rayCount <= RayTracingSettings::maxRayCount);
        CHECK (preset.maxReflections <= RayTracingSettings::maxMaxReflections);
    };
    check (spatial::SimulationQuality::draft, 4096, 1024);
    check (spatial::SimulationQuality::normal, 16384, 2048);
    check (spatial::SimulationQuality::high, 65536, 2048);
    check (spatial::SimulationQuality::ultra, 262144, 2048);
}

TEST_CASE ("Condition 8: a scene that breaks the position constraints is refused", "[core][raytracing]")
{
    const auto materials = uniformMaterials (0.1, 0.3);
    const std::array scenes {
        makeScene (mediumRoom, materials, mediumSource, mediumSource),                 // same position
        makeScene (mediumRoom, materials, mediumSource, mediumSource + Vec3 { 0.1, 0.0, 0.0 }), // closer than 0.2 m
        makeScene (mediumRoom, materials, mediumSource, { 0.0, 3.0, 1.6 }),           // on a face
        makeScene (mediumRoom, materials, mediumSource, { 4.2, 3.1, 4.0 }),           // outside the room
        makeScene (mediumRoom, materials, { 0.05, 0.05, 0.05 }, mediumListener),      // in a corner
    };
    for (std::size_t i = 0; i < scenes.size(); ++i)
    {
        CAPTURE (i);
        const auto settings = makeSettings (scenes[i], 256, 0.1);
        const RayTracer tracer (scenes[i], settings);
        CHECK_FALSE (tracer.accepted());
        const auto group = tracer.traceGroup (0);
        CHECK_FALSE (group.completed);
        CHECK (group.histogram.binCount() == 0);

        const auto result = spatial::traceRays (scenes[i], settings);
        CHECK_FALSE (result.accepted);
        CHECK_FALSE (result.completed);
        CHECK (result.histogram.binCount() == 0);
        CHECK (result.statistics.rays == 0);

        // After applyPositionConstraints the same scene is traced.
        const auto fixed = spatial::applyPositionConstraints (scenes[i]);
        const RayTracer fixedTracer (fixed, makeSettings (fixed, 256, 0.1));
        CHECK (fixedTracer.accepted());
        CHECK (fixedTracer.receiverRadiusM() >= RayTracingSettings::minReceiverRadiusM - spatial::positionToleranceM);
    }
}

TEST_CASE ("Condition 8: the receiver radius is limited by the nearest face and half the spacing", "[core][raytracing]")
{
    const auto materials = uniformMaterials (0.1, 0.3);
    const auto radius = [&] (const Vec3& source, const Vec3& listener, double set) {
        const auto scene = makeScene (mediumRoom, materials, source, listener);
        auto settings = makeSettings (scene, 64, 0.1);
        settings.receiverRadiusM = set;
        const RayTracer tracer (scene, settings);
        REQUIRE (tracer.accepted());
        return tracer.receiverRadiusM();
    };
    CHECK (radius (mediumSource, mediumListener, 0.3) == 0.3);
    CHECK (radius (mediumSource, mediumListener, 0.8) == 0.8);
    CHECK_THAT (radius (mediumSource, { 4.2, 3.1, 0.25 }, 0.3), WithinAbs (0.25, 1e-12));     // floor
    CHECK_THAT (radius (mediumSource, { 5.85, 3.1, 1.6 }, 0.3), WithinAbs (0.15, 1e-12));     // right wall
    CHECK_THAT (radius ({ 4.6, 3.1, 1.6 }, mediumListener, 0.8), WithinAbs (0.2, 1e-12));     // half of 0.4 m
    CHECK (radius (mediumSource, mediumListener, 0.0) == RayTracingSettings::minReceiverRadiusM);

    // Any scene after applyPositionConstraints, any r_set: r_eff >= 0.1 m.
    spatial::RandomStream random (7, 0);
    const auto uniform = [&random] (double low, double high) { return low + (high - low) * random.nextDouble(); };
    for (int i = 0; i < 200; ++i)
    {
        const RoomDimensions size { uniform (1.0, 30.0), uniform (1.0, 30.0), uniform (1.0, 10.0) };
        const auto point = [&] { return Vec3 { uniform (-1.0, size.widthM + 1.0), uniform (-1.0, size.depthM + 1.0), uniform (-1.0, size.heightM + 1.0) }; };
        const auto scene = spatial::applyPositionConstraints (makeScene (size, materials, point(), point()));
        auto settings = makeSettings (scene, 64, 0.1);
        settings.receiverRadiusM = uniform (-0.5, 1.5);
        const RayTracer tracer (scene, settings);
        CAPTURE (i);
        REQUIRE (tracer.accepted());
        CHECK (tracer.receiverRadiusM() >= RayTracingSettings::minReceiverRadiusM - spatial::positionToleranceM);
        CHECK (tracer.receiverRadiusM() <= tracer.settings().receiverRadiusM);
    }
}

TEST_CASE ("Stereo energy weights add up to 1 and favour the ear the sound comes from", "[core][raytracing][stereo]")
{
    const Vec3 left { -1.0, 0.0, 0.0 };
    const auto fromLeft = spatial::stereoEnergyWeights (left, left, 0.8);
    CHECK_THAT (fromLeft.left, WithinAbs (0.9, 1e-15));
    CHECK_THAT (fromLeft.right, WithinAbs (0.1, 1e-15));
    const auto fromFront = spatial::stereoEnergyWeights ({ 0.0, 1.0, 0.0 }, left, 0.8);
    CHECK_THAT (fromFront.left, WithinAbs (0.5, 1e-15));
    const auto noSeparation = spatial::stereoEnergyWeights ({ 1.0, 0.0, 0.0 }, left, 0.0);
    CHECK_THAT (noSeparation.left, WithinAbs (0.5, 1e-15));

    spatial::RandomStream random (3, 0);
    for (int i = 0; i < 100; ++i)
    {
        const auto u = spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble());
        const auto ear = spatial::uniformSphereDirection (random.nextDouble(), random.nextDouble());
        const auto weights = spatial::stereoEnergyWeights (u, ear, random.nextDouble());
        CHECK (weights.left >= 0.0);
        CHECK (weights.right >= 0.0);
        CHECK_THAT (weights.left + weights.right, WithinAbs (1.0, 1e-15));
    }
}

TEST_CASE ("Sound scattered from the left wall lands mostly in the left channel", "[core][raytracing][stereo]")
{
    // Every face absorbs everything apart from the left wall (x = 0), which
    // scatters everything: all energy reaches the listener as diffuse
    // contributions from that wall.
    auto materials = uniformMaterials (1.0, 0.0);
    materials[spatial::faceIndex (spatial::Face::left)] = flatMaterial (0.0, 1.0);
    const Vec3 listener { 3.0, 2.5, 1.7 };
    const auto facingBack = makeScene (mediumRoom, materials, { 4.0, 2.0, 1.5 }, listener, 0.0);    // left ear towards -x
    const auto facingFront = makeScene (mediumRoom, materials, { 4.0, 2.0, 1.5 }, listener, 180.0); // left ear towards +x

    const auto a = trace (facingBack, makeSettings (facingBack, 2048, 0.1));
    const auto b = trace (facingFront, makeSettings (facingFront, 2048, 0.1));
    const auto total = [] (const EnergyHistogram& histogram, HistogramChannel channel) {
        auto value = 0.0;
        for (std::size_t bin = 0; bin < histogram.binCount(); ++bin)
            value += sum (histogram.at (channel, bin));
        return value;
    };
    const auto mono = total (a.histogram, HistogramChannel::mono);
    const auto left = total (a.histogram, HistogramChannel::left);
    const auto right = total (a.histogram, HistogramChannel::right);
    REQUIRE (mono > 0.0);
    CHECK_THAT (left + right, WithinRel (mono, 1e-12));
    CHECK (left / mono > 0.6);
    CHECK (left / mono < 0.9); // at most (1 + 0.8) / 2

    // Turned around, the channels swap (the same rays: the facing does not
    // change the paths).
    CHECK_THAT (total (b.histogram, HistogramChannel::left), WithinRel (right, 1e-9));
    CHECK_THAT (total (b.histogram, HistogramChannel::right), WithinRel (left, 1e-9));

    // Left and right add up to mono in every bin and band.
    for (std::size_t bin = 0; bin < a.histogram.binCount(); ++bin)
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto m = a.histogram.at (HistogramChannel::mono, bin)[band];
            CHECK_THAT (a.histogram.at (HistogramChannel::left, bin)[band] + a.histogram.at (HistogramChannel::right, bin)[band], WithinAbs (m, 1e-12 * m));
        }
}

TEST_CASE ("Left and right are equal within the statistical error in a symmetric scene", "[core][raytracing][stereo]")
{
    // Source and listener on the plane x = W / 2, facing +y: the room is the
    // same on both sides of the listener.
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), { 3.0, 1.2, 1.4 }, { 3.0, 3.5, 1.6 }, 0.0);
    auto settings = makeSettings (scene, 2048, 0.1);
    Samples leftMinusRight;
    for (std::uint64_t seed = 0; seed < seedCount; ++seed)
    {
        settings.seed = seed;
        const auto result = trace (scene, settings);
        leftMinusRight.push_back (difference (totalOnly (windowSums (result.histogram, 1, HistogramChannel::left)), totalOnly (windowSums (result.histogram, 1, HistogramChannel::right))));
    }
    checkZeroMean (leftMinusRight, fewComparisons, Windows (1, SimulationBands {}));
}

TEST_CASE ("The energy balance of the rays closes in every band", "[core][raytracing][energy]")
{
    const auto scene = makeScene (mediumRoom, mixedMaterials(), mediumSource, mediumListener);
    const auto check = [&] (RayTracingSettings settings) {
        const auto result = trace (scene, settings);
        const auto& statistics = result.statistics;
        CHECK (statistics.rays == settings.rayCount);
        CHECK (statistics.raysLost == 0);
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CAPTURE (band);
            const auto total = statistics.absorbed[band] + statistics.endedAtMaxPath[band] + statistics.endedBelowThreshold[band] + statistics.endedAtMaxReflections[band] + statistics.lost[band];
            CHECK_THAT (total, WithinRel (1.0, 1e-12));
        }
        return statistics;
    };

    SECTION ("Ending at L_max")
    {
        auto settings = makeSettings (scene, 1024, 0.1);
        settings.energyThreshold = 0.0;
        const auto statistics = check (settings);
        CHECK (statistics.endedAtMaxPath[0] > 0.0);
        CHECK (sum (statistics.endedBelowThreshold) == 0.0);
        CHECK (sum (statistics.endedAtMaxReflections) == 0.0);
    }
    SECTION ("Ending below the threshold")
    {
        auto settings = makeSettings (scene, 1024, 2.0);
        settings.energyThreshold = 1e-2;
        const auto statistics = check (settings);
        CHECK (statistics.endedBelowThreshold[0] > 0.0);
    }
    SECTION ("Ending at the reflection limit")
    {
        auto settings = makeSettings (scene, 1024, 1.0);
        settings.maxReflections = 5;
        const auto statistics = check (settings);
        CHECK (statistics.endedAtMaxReflections[0] > 0.0);
        CHECK (statistics.reflections == 5 * settings.rayCount); // within 1 s, no ray ends earlier
    }
}

TEST_CASE ("Without absorption the weights of the rays do not fall", "[core][raytracing][energy]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.0, 0.5), mediumSource, mediumListener);
    const auto result = trace (scene, makeSettings (scene, 512, 0.2));
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CHECK (result.statistics.absorbed[band] == 0.0);
        CHECK (result.statistics.endedBelowThreshold[band] == 0.0);
        CHECK_THAT (result.statistics.endedAtMaxPath[band], WithinRel (1.0, 1e-12));
    }
}

TEST_CASE ("Condition 6: with every face absorbing everything, the ray tracer adds nothing", "[core][raytracing]")
{
    // The direct sound belongs to the image sources (order 0), so the
    // histogram stays empty whatever N_ism is.
    const auto scene = makeScene (mediumRoom, uniformMaterials (1.0, 0.5), mediumSource, mediumListener);
    for (int order = 0; order <= 6; ++order)
    {
        auto settings = makeSettings (scene, 1024, 0.2);
        settings.imageSourceOrder = order;
        const auto result = trace (scene, settings);
        for (std::size_t bin = 0; bin < result.histogram.binCount(); ++bin)
            for (const auto channel : { HistogramChannel::mono, HistogramChannel::left, HistogramChannel::right })
                REQUIRE (sum (result.histogram.at (channel, bin)) == 0.0);
        CHECK_THAT (result.statistics.absorbed[0], WithinRel (1.0, 1e-12));
    }
}

TEST_CASE ("The result is the same bit for bit on 1, 4 and 16 threads", "[core][raytracing][threads]")
{
    const auto scene = makeScene (mediumRoom, mixedMaterials(), mediumSource, mediumListener);
    auto settings = makeSettings (scene, 4096, 0.2);
    settings.seed = 12345;
    const RayTracer tracer (scene, settings);

    const auto reference = spatial::traceRays (scene, settings);
    REQUIRE (reference.completed);
    for (const unsigned threads : { 1U, 4U, 16U })
    {
        CAPTURE (threads);
        const auto result = traceOnThreads (tracer, threads);
        REQUIRE (result.completed);
        requireSameResult (result, reference);
    }

    // Groups added in reverse order give the same sums.
    spatial::RayGroupAccumulator reversed (tracer);
    for (std::size_t group = RayTracingSettings::groupCount; group-- > 0;)
    {
        CHECK_FALSE (reversed.complete());
        reversed.add (group, tracer.traceGroup (group));
    }
    CHECK (reversed.complete());
    requireSameResult (reversed.take(), reference);

    // Another seed gives another result.
    settings.seed = 12346;
    CHECK_FALSE (spatial::traceRays (scene, settings).histogram == reference.histogram);
}

TEST_CASE ("keepGoing stops the tracing and progress reaches 1", "[core][raytracing][threads]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), mediumSource, mediumListener);
    const auto settings = makeSettings (scene, 32 * 1000, 0.1);
    const RayTracer tracer (scene, settings);

    // keepGoing is asked before rays 0, 256, 512 and 768 of a group.
    auto calls = 0;
    const auto group = tracer.traceGroup (0, [&calls] { return ++calls < 3; });
    CHECK (calls == 3);
    CHECK_FALSE (group.completed);
    CHECK (group.statistics.rays == 512);

    calls = 0;
    CHECK (tracer.traceGroup (1, [&calls] { ++calls; return true; }).completed);
    CHECK (calls == 4);

    const auto stopped = spatial::traceRays (scene, settings, [] { return false; });
    CHECK (stopped.accepted);
    CHECK_FALSE (stopped.completed);
    CHECK (stopped.statistics.rays == 0);

    std::vector<double> fractions;
    const auto finished = spatial::traceRays (scene, makeSettings (scene, 256, 0.1), {}, [&fractions] (double fraction) { fractions.push_back (fraction); });
    CHECK (finished.completed);
    REQUIRE (fractions.size() == RayTracingSettings::groupCount);
    CHECK (std::is_sorted (fractions.begin(), fractions.end()));
    CHECK (fractions.back() == 1.0);
}

TEST_CASE ("Condition 1: without scattering, image sources plus rays match image sources of any order", "[core][raytracing][statistics]")
{
    // 10 windows of 20 ms; 8192 rays give a standard error of about 1.5 %
    // per window (measured: 1.2 to 2.2 % with 16384 rays at 0.2 s).
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.0), mediumSource, mediumListener);
    for (const int order : { 0, 3, 6 })
    {
        CAPTURE (order);
        auto settings = makeSettings (scene, 8192, 0.2);
        settings.imageSourceOrder = order;
        constexpr std::size_t binsPerWindow = 20;
        const auto samples = addToEach (traceSeeds (scene, settings, binsPerWindow), productImageEnergies (scene, settings, binsPerWindow, order));
        const auto reference = imageEnergies (scene, settings, binsPerWindow, 1, 1 << 20);
        checkMeans (samples, reference, manyComparisons);
        checkMeans (totals (samples), totalOnly (reference), fewComparisons);
    }
}

TEST_CASE ("Condition 2: the sum of image sources and rays does not depend on N_ism", "[core][raytracing][statistics]")
{
    // The same seeds trace the same paths whatever N_ism is; only the
    // counting changes. So the differences to N_ism = 0 are compared seed
    // by seed (4 scattering values x 6 orders: 4 SE).
    const RoomDimensions room { 4.0, 3.0, 2.5 };
    constexpr std::size_t binsPerWindow = 20;
    for (const double scattering : { 0.0, 0.2, 0.5, 1.0 })
    {
        const auto scene = makeScene (room, uniformMaterials (0.15, scattering), { 1.0, 0.9, 1.1 }, { 2.9, 2.0, 1.4 });
        auto settings = makeSettings (scene, 1024, 0.1);
        settings.imageSourceOrder = 0;
        const auto base = traceSeeds (scene, settings, binsPerWindow);
        for (int order = 1; order <= 6; ++order)
        {
            CAPTURE (scattering, order);
            settings.imageSourceOrder = order;
            const auto samples = addToEach (traceSeeds (scene, settings, binsPerWindow), productImageEnergies (scene, settings, binsPerWindow, order));
            const auto change = differences (samples, base);
            checkZeroMean (change, manyComparisons, meanOf (samples));
            checkZeroMean (totals (change), manyComparisons, meanOf (totals (samples)));
        }
    }
}

namespace
{
// Energy that reaches toM over one diffuse reflection on the floor (z = 0)
// from a point source of power 1 at fromM (acoustic-model.md 4.1, 4.4):
//   E_b = factor_b * int (cos(theta_in) / (4 pi r1^2)) * (4 cos(theta_out) / r2^2) * air_b(r1 + r2) dA
// with the midpoint rule on a grid of cells over the whole floor, binned
// by the arrival r1 + r2 like the ray tracer (acoustic-model.md 4.5).
// weight, if given, multiplies each cell by weight(r2). air_b is
// Medium::airEnergyFactors from its table (within 0.001 dB, MediumTests),
// so that 288000 cells cost one exponential per band each.
Windows floorIntegral (const SimulationScene& scene, const RayTracingSettings& settings, std::size_t binsPerWindow, const Vec3& fromM, const Vec3& toM,
                       const SimulationBands& factor, const std::function<double (double)>& weight = {})
{
    const RayTracer tracer (scene, settings);
    const auto speed = scene.medium.speedOfSound();
    const auto bins = tracer.binCount();
    Windows windows ((bins + binsPerWindow - 1) / binsPerWindow, SimulationBands {});

    const auto& size = scene.room.dimensions();
    constexpr int cellsX = 600;
    constexpr int cellsY = 480;
    const auto dx = size.widthM / cellsX;
    const auto dy = size.depthM / cellsY;
    const spatial::AirAttenuationTable air (scene.medium, tracer.maxPathLengthM());
    for (int i = 0; i < cellsX; ++i)
        for (int j = 0; j < cellsY; ++j)
        {
            const Vec3 point { (i + 0.5) * dx, (j + 0.5) * dy, 0.0 };
            const auto r1 = spatial::distance (fromM, point);
            const auto r2 = spatial::distance (toM, point);
            if (r1 + r2 > tracer.maxPathLengthM())
                continue;
            auto geometry = (fromM.z / r1) / (4.0 * std::numbers::pi * r1 * r1) * 4.0 * (toM.z / r2) / (r2 * r2) * dx * dy;
            if (weight)
                geometry *= weight (r2);
            const auto wetSeconds = (r1 + r2) / speed - settings.timeFrame.originSeconds;
            const auto bin = std::min (bins - 1, wetSeconds > 0.0 ? static_cast<std::size_t> (wetSeconds / settings.binWidthSeconds) : std::size_t { 0 });
            const auto airFactors = air.energyFactors (r1 + r2);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                windows[bin / binsPerWindow][band] += factor[band] * geometry * airFactors[band];
        }
    return windows;
}
} // namespace

TEST_CASE ("Condition 3: mixed second-order paths match a numerical integral", "[core][raytracing][statistics]")
{
    // The floor scatters everything, the ceiling mirrors everything, the
    // walls absorb everything. With N_ism = 1, two kinds of second-order
    // path can be isolated:
    // - mirror on the ceiling, then scatter on the floor: the diffuse
    //   contributions at the second reflection, i.e. the difference between
    //   maxReflections 2 and 1 (same seeds, same paths);
    // - scatter on the floor, then mirror on the ceiling: the receiver
    //   sphere with maxReflections 2 (nothing else reaches it).
    auto materials = uniformMaterials (1.0, 0.0);
    materials[spatial::faceIndex (spatial::Face::floor)] = flatMaterial (0.2, 1.0);
    materials[spatial::faceIndex (spatial::Face::ceiling)] = flatMaterial (0.1, 0.0);
    const RoomDimensions room { 5.0, 4.0, 3.0 };
    const Vec3 source { 1.5, 1.5, 2.0 };
    const Vec3 listener { 3.4, 2.6, 1.2 };
    const auto scene = makeScene (room, materials, source, listener);

    SimulationBands factor {};
    const auto floor = spatial::reflectionEnergyFactors (materials[spatial::faceIndex (spatial::Face::floor)]);
    const auto ceiling = spatial::reflectionEnergyFactors (materials[spatial::faceIndex (spatial::Face::ceiling)]);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        factor[band] = floor[band] * 1.0 * ceiling[band] * 1.0; // (1 - alpha) s on the floor, (1 - alpha)(1 - s) on the ceiling

    auto settings = makeSettings (scene, 32768, 0.1);
    settings.imageSourceOrder = 1;

    SECTION ("Mirror, then scatter")
    {
        settings.addReceiverSphere = false;
        settings.maxReflections = 1;
        const auto one = traceSeeds (scene, settings, 1);
        settings.maxReflections = 2;
        const auto two = traceSeeds (scene, settings, 1);
        const Vec3 mirroredSource { source.x, source.y, 2.0 * room.heightM - source.z };
        const auto expected = floorIntegral (scene, settings, 1, mirroredSource, listener, factor);
        checkMeans (totals (differences (two, one)), totalOnly (expected), fewComparisons);
    }
    SECTION ("Scatter, then mirror")
    {
        // The receiver sphere, with virtual sources on the floor
        // (acoustic-model.md 4.4: no correction). Also bin by bin, since the
        // sphere counts every ray at its centre's arrival time: the bins
        // with at least 2 % of the energy (4 SE).
        settings.addDiffuseRain = false;
        settings.maxReflections = 2;
        settings.receiverRadiusM = 0.5;
        const auto samples = traceSeeds (scene, settings, 1);
        const Vec3 mirroredListener { listener.x, listener.y, 2.0 * room.heightM - listener.z };
        const auto expected = floorIntegral (scene, settings, 1, source, mirroredListener, factor);
        const auto [binSamples, binExpected] = mainWindows (samples, expected, 0.02);
        CHECK (binExpected.size() >= 5);
        checkMeans (binSamples, binExpected, manyComparisons);
        checkMeans (totals (samples), totalOnly (expected), fewComparisons);
    }
}

TEST_CASE ("Condition 3: next to a corner, rays from a diffuse reflection need no sphere correction", "[core][raytracing][statistics]")
{
    // The floor scatters everything, the left wall (x = 0) mirrors
    // everything, the other faces absorb everything. With N_ism = 1 and
    // maxReflections 2, only "scatter on the floor, then mirror on the left
    // wall" reaches the receiver sphere. The listener is 1 m from both
    // faces with r_eff = 1 m, so the virtual sources (floor points mirrored
    // in the wall) come as close as 1.41 m: k = r / d up to 0.71. The
    // source is above that corner, so that much of the energy comes from
    // near it. The field of such a source, cos / rho^2, is harmonic, so its
    // mean over the sphere is its value at the centre (acoustic-model.md
    // 4.4). The expected value is the integral without correction, total
    // and bin by bin; with the factor g of a point source the total would be
    // 5.5 % (more than 6 SE) higher (checked below). 262144 rays: with 65536
    // the difference was only 4.6 SE.
    auto materials = uniformMaterials (1.0, 0.0);
    materials[spatial::faceIndex (spatial::Face::floor)] = flatMaterial (0.2, 1.0);
    materials[spatial::faceIndex (spatial::Face::left)] = flatMaterial (0.1, 0.0);
    const RoomDimensions room { 5.0, 4.0, 3.0 };
    const Vec3 source { 0.3, 2.0, 2.9 };
    const Vec3 listener { 1.0, 2.0, 1.0 };
    const auto scene = makeScene (room, materials, source, listener);

    SimulationBands factor {};
    const auto floor = spatial::reflectionEnergyFactors (materials[spatial::faceIndex (spatial::Face::floor)]);
    const auto wall = spatial::reflectionEnergyFactors (materials[spatial::faceIndex (spatial::Face::left)]);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        factor[band] = floor[band] * wall[band];

    auto settings = makeSettings (scene, 262144, 0.1);
    settings.imageSourceOrder = 1;
    settings.addDiffuseRain = false;
    settings.maxReflections = 2;
    settings.receiverRadiusM = 1.0;
    const auto radius = RayTracer (scene, settings).receiverRadiusM();
    REQUIRE_THAT (radius, WithinAbs (1.0, 1e-12));

    const auto samples = traceSeeds (scene, settings, 1);
    const Vec3 mirroredListener { -listener.x, listener.y, listener.z };
    const auto expected = floorIntegral (scene, settings, 1, source, mirroredListener, factor);
    const auto [binSamples, binExpected] = mainWindows (samples, expected, 0.02);
    CHECK (binExpected.size() >= 5);
    checkMeans (binSamples, binExpected, manyComparisons);
    checkMeans (totals (samples), totalOnly (expected), fewComparisons);

    const auto withPointFactor = totalOnly (floorIntegral (scene, settings, 1, source, mirroredListener, factor,
                                                           [radius] (double distanceM) { return spatial::receiverSphereMeanFactor (radius / distanceM); }));
    for (const std::size_t band : { std::size_t { 0 }, std::size_t { 3 }, std::size_t { 7 } })
    {
        const auto [mean, standardError] = estimate (totals (samples), 0, band);
        CAPTURE (band, mean, standardError, withPointFactor[0][band], totalOnly (expected)[0][band]);
        CHECK (withPointFactor[0][band] - totalOnly (expected)[0][band] > 6.0 * standardError);
    }
}

TEST_CASE ("The sphere factor g is the mean of 1 / rho^2 over the sphere", "[core][raytracing]")
{
    // Independent of the closed form: shells of radius rho around the point
    // cut a cap of area pi rho (r^2 - (rho - d)^2) / d out of the sphere, so
    //   g = d^2 / V int_{d-r}^{d+r} pi (r^2 - (rho - d)^2) / (d rho) d rho,
    // here with d = 1 and the midpoint rule.
    const auto shells = [] (double k) {
        constexpr int steps = 200000;
        const auto step = 2.0 * k / steps;
        auto integral = 0.0;
        for (int i = 0; i < steps; ++i)
        {
            const auto rho = 1.0 - k + (i + 0.5) * step;
            integral += std::numbers::pi * (k * k - (rho - 1.0) * (rho - 1.0)) / rho * step;
        }
        return integral / (4.0 / 3.0 * std::numbers::pi * k * k * k);
    };
    for (const double k : { 0.001, 0.01, 0.1, 0.2, 0.25, 0.3, 0.5, 0.71, 0.9, 0.99 })
    {
        CAPTURE (k);
        CHECK_THAT (spatial::receiverSphereMeanFactor (k), WithinRel (shells (k), 1e-9));
    }

    // 1 + k^2 / 5 for small k; continuous where the series hands over to the
    // closed form; the limits.
    CHECK_THAT (spatial::receiverSphereMeanFactor (1e-4), WithinRel (1.0 + 1e-8 / 5.0, 1e-15));
    CHECK_THAT (spatial::receiverSphereMeanFactor (std::nextafter (0.25, 0.0)), WithinRel (spatial::receiverSphereMeanFactor (0.25), 1e-14));
    CHECK (spatial::receiverSphereMeanFactor (0.0) == 1.0);
    CHECK (spatial::receiverSphereMeanFactor (-1.0) == 1.0);
    CHECK (spatial::receiverSphereMeanFactor (std::numeric_limits<double>::quiet_NaN()) == 1.0);
    CHECK (spatial::receiverSphereMeanFactor (1.0) == 1.5);
    CHECK (spatial::receiverSphereMeanFactor (2.0) == 1.5);
    CHECK_THAT (spatial::receiverSphereMeanFactor (std::nextafter (1.0, 0.0)), WithinAbs (1.5, 1e-6));
}

TEST_CASE ("Condition 4: the receiver sphere gives the value of a mirror image at its centre", "[core][raytracing][statistics]")
{
    // Only the left wall reflects (mirror, alpha 0); the other faces absorb
    // everything; N_ism = 0. The receiver sphere then counts one first-order
    // image source and nothing else. The rays through the sphere carry the
    // mean of 1 / rho^2 over it, g(k) / d^2 (acoustic-model.md 4.4); divided
    // by g they must give the image source's value exp(-kappa d) / d^2, all
    // of it in the bin of d / c, from the image's direction. The source is
    // 0.12 m from the wall and the listener 1 m, which allows r_eff = 1 m:
    // k = 0.47, g = 1.049, and without the division the mean would be more
    // than 6 SE off (checked below).
    auto materials = uniformMaterials (1.0, 0.0);
    materials[spatial::faceIndex (spatial::Face::left)] = flatMaterial (0.0, 0.0);
    const Vec3 source { 0.12, 3.0, 2.0 };
    const Vec3 listener { 1.0, 1.2, 2.0 };
    const auto scene = makeScene ({ 6.0, 5.0, 4.0 }, materials, source, listener);
    const Vec3 image { -source.x, source.y, source.z };
    const auto imageM = spatial::distance (image, listener);

    for (const double radius : { 1.0, 0.3 })
    {
        CAPTURE (radius);
        auto settings = makeSettings (scene, 65536, 0.05);
        settings.imageSourceOrder = 0;
        settings.receiverRadiusM = radius;
        const auto k = RayTracer (scene, settings).receiverRadiusM() / imageM;
        CAPTURE (k);
        REQUIRE_THAT (k, WithinAbs (radius / imageM, 1e-9));

        const auto expected = imageEnergies (scene, settings, 1, 1, 1);
        std::size_t imageBin = expected.size();
        for (std::size_t bin = 0; bin < expected.size(); ++bin)
            if (expected[bin][0] > 0.0)
            {
                REQUIRE (imageBin == expected.size());
                imageBin = bin;
            }
        REQUIRE (imageBin < expected.size());

        const auto weights = spatial::stereoEnergyWeights ((image - listener) / imageM, scene.listener.left(), settings.stereoSeparation);
        REQUIRE (weights.left > weights.right);
        Samples samples;
        for (std::uint64_t seed = 0; seed < seedCount; ++seed)
        {
            settings.seed = seed;
            const auto result = trace (scene, settings);
            auto elsewhere = 0;
            for (std::size_t bin = 0; bin < result.histogram.binCount(); ++bin)
                for (const auto channel : { HistogramChannel::mono, HistogramChannel::left, HistogramChannel::right })
                    if (bin != imageBin && sum (result.histogram.at (channel, bin)) != 0.0)
                        ++elsewhere;
            CHECK (elsewhere == 0);

            const auto& mono = result.histogram.at (HistogramChannel::mono, imageBin);
            const auto& left = result.histogram.at (HistogramChannel::left, imageBin);
            const auto& right = result.histogram.at (HistogramChannel::right, imageBin);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                CHECK_THAT (left[band], WithinRel (weights.left * mono[band], 1e-12));
                CHECK_THAT (right[band], WithinRel (weights.right * mono[band], 1e-12));
            }
            samples.push_back (Windows { mono });
        }
        checkMeans (samples, Windows { expected[imageBin] }, fewComparisons);

        if (radius == 1.0)
            for (const std::size_t band : { std::size_t { 0 }, std::size_t { 3 }, std::size_t { 7 } })
            {
                const auto [mean, standardError] = estimate (samples, 0, band);
                const auto bias = (spatial::receiverSphereMeanFactor (k) - 1.0) * expected[imageBin][band];
                CAPTURE (band, mean, standardError, bias);
                CHECK (bias > 6.0 * standardError);
            }
    }
}

TEST_CASE ("Condition 4: receiver radius and ray count do not change the expected energy", "[core][raytracing][statistics]")
{
    // Listener 0.1, 0.3 and 1.0 m from a wall; source 0.2, 0.6 and 2.0 m
    // from the listener. In each, r_set 0.1, 0.3 and 0.5 m and 1024 and
    // 4096 rays; the differences are compared seed by seed (6 placements x
    // 3 differences x 5 windows: 4 SE).
    struct Placement
    {
        Vec3 source;
        Vec3 listener;
    };
    const std::array placements {
        Placement { { 4.0, 2.0, 1.5 }, { 0.1, 2.5, 1.7 } },
        Placement { { 4.0, 2.0, 1.5 }, { 0.3, 2.5, 1.7 } },
        Placement { { 4.0, 2.0, 1.5 }, { 1.0, 2.5, 1.7 } },
        Placement { { 3.2, 2.5, 1.7 }, { 3.0, 2.5, 1.7 } },
        Placement { { 3.6, 2.5, 1.7 }, { 3.0, 2.5, 1.7 } },
        Placement { { 5.0, 2.5, 1.7 }, { 3.0, 2.5, 1.7 } },
    };
    constexpr std::size_t binsPerWindow = 20;
    for (std::size_t i = 0; i < placements.size(); ++i)
    {
        CAPTURE (i);
        const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), placements[i].source, placements[i].listener);
        auto settings = makeSettings (scene, 1024, 0.1);
        settings.receiverRadiusM = 0.1;
        const auto small = traceSeeds (scene, settings, binsPerWindow);
        settings.receiverRadiusM = 0.3;
        const auto middle = traceSeeds (scene, settings, binsPerWindow);
        settings.receiverRadiusM = 0.5;
        const auto large = traceSeeds (scene, settings, binsPerWindow);
        checkZeroMean (differences (middle, small), manyComparisons, meanOf (middle));
        checkZeroMean (differences (large, small), manyComparisons, meanOf (middle));

        settings.receiverRadiusM = 0.3;
        settings.rayCount = 4096;
        const auto more = traceSeeds (scene, settings, binsPerWindow);
        checkZeroMean (differences (more, middle), manyComparisons, meanOf (middle));
    }
}

TEST_CASE ("Condition 4: the variance falls in proportion to 1 / N_ray", "[core][raytracing][statistics]")
{
    // Relative variance of the window energies over the 16 seeds, averaged
    // over the windows and bands, for 1024 and 4096 rays. The ratio is 4
    // when the variance goes as 1 / N_ray; the band [2, 8] tells this apart
    // from 1 (no convergence) and 16 (1 / N^2).
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), { 4.0, 2.0, 1.5 }, { 1.0, 2.5, 1.7 });
    constexpr std::size_t binsPerWindow = 20;
    const auto relativeVariance = [&] (std::uint64_t rays) {
        const auto samples = traceSeeds (scene, makeSettings (scene, rays, 0.1), binsPerWindow);
        auto total = 0.0;
        auto count = 0.0;
        for (std::size_t window = 0; window < samples.front().size(); ++window)
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                const auto [mean, standardError] = estimate (samples, window, band);
                if (mean <= 0.0)
                    continue;
                total += standardError * standardError * static_cast<double> (seedCount) / (mean * mean);
                count += 1.0;
            }
        REQUIRE (count > 0.0);
        return total / count;
    };
    const auto ratio = relativeVariance (1024) / relativeVariance (4096);
    CAPTURE (ratio);
    CHECK (ratio > 2.0);
    CHECK (ratio < 8.0);
}

TEST_CASE ("Condition 9: a short IR far from the source still has energy at its end", "[core][raytracing]")
{
    // 100 x 100 x 50 m, source and listener 100.6 m apart. The direct sound
    // takes 0.29 s, longer than the last 20 % of every IR length here, so
    // L_max = c T_ir would leave the end of the IR empty.
    const RoomDimensions room { 100.0, 100.0, 50.0 };
    const auto scene = makeScene (room, uniformMaterials (0.1, 0.5), { 5.0, 5.0, 25.0 }, { 95.0, 50.0, 25.0 });
    REQUIRE (spatial::distance (scene.source.positionM, scene.listener.positionM) >= 90.0);
    for (const double length : { 0.1, 0.3, 1.0 })
    {
        CAPTURE (length);
        const auto settings = makeSettings (scene, 2048, length);
        const auto result = trace (scene, settings);
        const auto bins = result.histogram.binCount();
        const auto lastFifth = static_cast<std::size_t> (std::floor (0.8 * static_cast<double> (bins)));
        const auto energyFrom = [&] (const auto& binEnergy) {
            auto energy = 0.0;
            for (auto bin = lastFifth; bin < bins; ++bin)
                energy += binEnergy (bin);
            return energy;
        };
        CHECK (energyFrom ([&] (std::size_t bin) { return result.histogram.at (HistogramChannel::mono, bin)[0]; }) > 0.0);

        // The same histogram as it would be with L_max = c T_ir: every
        // arrival later than T_ir after emission is cut. The check above
        // tells the two apart.
        const auto speed = scene.medium.speedOfSound();
        const auto wrongMaxPathM = speed * length;
        CHECK (energyFrom ([&] (std::size_t bin) {
                   const auto startPathM = speed * (settings.timeFrame.originSeconds + static_cast<double> (bin) * settings.binWidthSeconds);
                   return startPathM < wrongMaxPathM ? result.histogram.at (HistogramChannel::mono, bin)[0] : 0.0;
               })
               == 0.0);
    }
}

TEST_CASE ("Every contribution gets the air factor of the band for its whole path", "[core][raytracing]")
{
    // The same scene at 30 % and at 70 % relative humidity: the speed of
    // sound, the rays and their weights are the same, only the air differs.
    // A bin collects energies w_j A_b(L_j) with L_j inside the bin, so the
    // ratio of the two histograms lies between the smallest and the largest
    // A_b^70(L) / A_b^30(L) over the bin (plus the 0.001 dB of the table,
    // twice). With one pure tone at the midband frequency the ratio would be
    // far outside that range on long paths in the upper bands (checked
    // below).
    const RoomDimensions room { 20.0, 15.0, 8.0 };
    const auto materials = uniformMaterials (0.05, 0.5);
    const Vec3 source { 4.0, 5.0, 2.0 };
    const Vec3 listener { 13.0, 9.0, 1.6 };
    const SimulationScene dry { spatial::RoomModel (room, materials), { source, {} }, { listener, {} }, spatial::Medium (20.0, 30.0) };
    const SimulationScene humid { spatial::RoomModel (room, materials), { source, {} }, { listener, {} }, spatial::Medium (20.0, 70.0) };
    REQUIRE (dry.medium.speedOfSound() == humid.medium.speedOfSound());

    auto settings = makeSettings (dry, 2048, 1.5);
    settings.binWidthSeconds = 5e-4;
    const auto a = trace (dry, settings);
    const auto b = trace (humid, settings);
    REQUIRE (a.histogram.binCount() == b.histogram.binCount());

    const auto speed = dry.medium.speedOfSound();
    const auto slackDb = 0.002 + 1e-9;
    std::size_t checkedBins = 0;
    std::size_t longPathBins = 0;
    for (std::size_t bin = 1; bin + 1 < a.histogram.binCount(); ++bin)
    {
        const auto startM = speed * (settings.timeFrame.originSeconds + static_cast<double> (bin) * settings.binWidthSeconds);
        const auto endM = speed * (settings.timeFrame.originSeconds + static_cast<double> (bin + 1) * settings.binWidthSeconds);
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto energyDry = a.histogram.at (HistogramChannel::mono, bin)[band];
            const auto energyHumid = b.histogram.at (HistogramChannel::mono, bin)[band];
            REQUIRE ((energyDry > 0.0) == (energyHumid > 0.0));
            if (! (energyDry > 1e-280 && energyHumid > 1e-280))
                continue;

            auto lowestDb = std::numeric_limits<double>::infinity();
            auto highestDb = -std::numeric_limits<double>::infinity();
            for (int step = 0; step <= 8; ++step)
            {
                const auto pathM = startM + (endM - startM) * step / 8.0;
                const auto ratioDb = 10.0 * std::log10 (humid.medium.airEnergyFactors (pathM)[band] / dry.medium.airEnergyFactors (pathM)[band]);
                lowestDb = std::min (lowestDb, ratioDb);
                highestDb = std::max (highestDb, ratioDb);
            }
            const auto observedDb = 10.0 * std::log10 (energyHumid / energyDry);
            CAPTURE (bin, band, startM, observedDb, lowestDb, highestDb);
            CHECK (observedDb >= lowestDb - slackDb);
            CHECK (observedDb <= highestDb + slackDb);
            ++checkedBins;

            // The midband pure tone would give exp(-(kappa_70 - kappa_30) L).
            if (band >= 5 && startM > 300.0)
            {
                const auto midbandDb = -(humid.medium.airAbsorptionDecibelsPerMetre()[band] - dry.medium.airAbsorptionDecibelsPerMetre()[band]) * startM;
                CHECK (std::abs (midbandDb - observedDb) > 1.0);
                ++longPathBins;
            }
        }
    }
    CHECK (checkedBins > 10000);
    CHECK (longPathBins > 1000);
}

TEST_CASE ("In a fully diffuse room the decay is close to Eyring's formula", "[core][raytracing][statistics]")
{
    // Every face alpha = 0.15, s = 1: the image sources give only the direct
    // sound, the rest is ray tracing. T30 from the energy decay curve of the
    // histogram (direct sound added at bin 0) against Eyring with air
    // absorption (test-strategy.md 4: within 15 %, initial value):
    //   T = 24 ln(10) V / (c (-S ln(1 - alpha) + 4 m V)),  m = alpha_air ln(10) / 10.
    // m is taken from the pure tone at the midband frequency. The simulation
    // uses the mean over the band (acoustic-model.md 2.2); in these bands it
    // differs from the midband value by about 1 % over the 1.5 s.
    const RoomDimensions room { 8.0, 6.0, 4.0 };
    constexpr double absorption = 0.15;
    const auto scene = makeScene (room, uniformMaterials (absorption, 1.0), { 2.0, 2.0, 1.5 }, { 5.5, 4.0, 1.7 });
    auto settings = makeSettings (scene, 4096, 1.5);
    const auto result = trace (scene, settings);

    const auto volume = scene.room.volume();
    const auto surface = scene.room.surfaceArea();
    const auto speed = scene.medium.speedOfSound();
    const auto directM = spatial::distance (scene.source.positionM, scene.listener.positionM);
    for (const std::size_t band : { std::size_t { 2 }, std::size_t { 3 } }) // 500 Hz, 1 kHz
    {
        CAPTURE (band);
        const auto m = scene.medium.airAbsorptionDecibelsPerMetre()[band] * std::numbers::ln10 / 10.0;
        const auto eyring = 24.0 * std::numbers::ln10 * volume / (speed * (-surface * std::log (1.0 - absorption) + 4.0 * m * volume));

        const auto bins = result.histogram.binCount();
        std::vector<double> remaining (bins + 1, 0.0);
        for (auto bin = bins; bin-- > 0;)
            remaining[bin] = remaining[bin + 1] + result.histogram.at (HistogramChannel::mono, bin)[band];
        remaining[0] += scene.medium.airEnergyFactors (directM)[band] / (directM * directM);

        // Least squares on the decay curve from -5 to -35 dB.
        auto n = 0.0, st = 0.0, sl = 0.0, stt = 0.0, stl = 0.0;
        for (std::size_t bin = 0; bin < bins; ++bin)
        {
            const auto level = 10.0 * std::log10 (remaining[bin] / remaining[0]);
            if (level > -5.0 || level < -35.0)
                continue;
            const auto t = static_cast<double> (bin) * settings.binWidthSeconds;
            n += 1.0;
            st += t;
            sl += level;
            stt += t * t;
            stl += t * level;
        }
        REQUIRE (n > 10.0);
        const auto slope = (n * stl - st * sl) / (n * stt - st * st);
        const auto t30 = -60.0 / slope;
        CAPTURE (t30, eyring);
        CHECK (std::abs (t30 / eyring - 1.0) < 0.15);
    }
}

namespace
{
// The coordinate of a face's plane and the axis it is across (RoomModel.h).
std::pair<double, double> facePlane (const RoomDimensions& size, spatial::Face face, const Vec3& point)
{
    switch (face)
    {
        case spatial::Face::left: return { point.x, 0.0 };
        case spatial::Face::right: return { point.x, size.widthM };
        case spatial::Face::front: return { point.y, 0.0 };
        case spatial::Face::back: return { point.y, size.depthM };
        case spatial::Face::floor: return { point.z, 0.0 };
        case spatial::Face::ceiling: return { point.z, size.heightM };
    }
    return { 0.0, 1.0 };
}

bool insideRoom (const RoomDimensions& size, const Vec3& point, double tolerance)
{
    return point.x >= -tolerance && point.x <= size.widthM + tolerance && point.y >= -tolerance && point.y <= size.depthM + tolerance
        && point.z >= -tolerance && point.z <= size.heightM + tolerance;
}

void requireSamePaths (const std::vector<spatial::RayPath>& a, const std::vector<spatial::RayPath>& b)
{
    REQUIRE (a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        REQUIRE (a[i].ray == b[i].ray);
        REQUIRE (a[i].end == b[i].end);
        REQUIRE (a[i].faces == b[i].faces);
        REQUIRE (a[i].diffuse == b[i].diffuse);
        REQUIRE (a[i].pointsM.size() == b[i].pointsM.size());
        for (std::size_t p = 0; p < a[i].pointsM.size(); ++p)
        {
            REQUIRE (a[i].pointsM[p].x == b[i].pointsM[p].x);
            REQUIRE (a[i].pointsM[p].y == b[i].pointsM[p].y);
            REQUIRE (a[i].pointsM[p].z == b[i].pointsM[p].z);
        }
    }
}
} // namespace

TEST_CASE ("Recording sample ray paths changes no other result", "[core][raytracing][paths]")
{
    const auto scene = makeScene (mediumRoom, mixedMaterials(), mediumSource, mediumListener);
    auto settings = makeSettings (scene, 4096, 0.2);
    settings.seed = 77;
    const auto reference = trace (scene, settings);
    CHECK (reference.samplePaths.empty());

    settings.sampleRayCount = 32;
    settings.sampleReflectionCount = 4;
    const auto recorded = trace (scene, settings);
    requireSameResult (recorded, reference);
    REQUIRE (recorded.samplePaths.size() == 32);
    for (std::size_t i = 0; i < recorded.samplePaths.size(); ++i)
        CHECK (recorded.samplePaths[i].ray == i);

    // The same paths on 1, 4 and 16 threads, and with the groups added in
    // reverse order.
    const RayTracer tracer (scene, settings);
    for (const unsigned threads : { 1U, 4U, 16U })
    {
        CAPTURE (threads);
        const auto result = traceOnThreads (tracer, threads);
        requireSameResult (result, reference);
        requireSamePaths (result.samplePaths, recorded.samplePaths);
    }
    spatial::RayGroupAccumulator reversed (tracer);
    for (std::size_t group = RayTracingSettings::groupCount; group-- > 0;)
        reversed.add (group, tracer.traceGroup (group));
    requireSamePaths (reversed.take().samplePaths, recorded.samplePaths);

    // Rays from several groups (4096 rays: 128 per group).
    settings.sampleRayCount = 300;
    const auto many = trace (scene, settings);
    requireSameResult (many, reference);
    REQUIRE (many.samplePaths.size() == 300);
    CHECK (many.samplePaths.back().ray == 299);
}

TEST_CASE ("Sample ray paths follow the traced rays", "[core][raytracing][paths]")
{
    // Scattering 0.5: both specular and diffuse reflections.
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.5), mediumSource, mediumListener);
    auto settings = makeSettings (scene, 4096, 0.5);
    settings.seed = 5;
    settings.sampleRayCount = 64;
    settings.sampleReflectionCount = 6;
    const auto result = trace (scene, settings);
    REQUIRE (result.samplePaths.size() == 64);

    std::size_t specular = 0;
    std::size_t diffuse = 0;
    for (const auto& path : result.samplePaths)
    {
        CAPTURE (path.ray);
        // At 0.5 s and 10 % absorption, every sample ray reflects 6 times.
        REQUIRE (path.end == spatial::RayPathEnd::recorded);
        REQUIRE (path.pointsM.size() == 7);
        REQUIRE (path.faces.size() == 6);
        REQUIRE (path.diffuse.size() == 6);
        CHECK (path.pointsM.front().x == mediumSource.x);
        CHECK (path.pointsM.front().y == mediumSource.y);
        CHECK (path.pointsM.front().z == mediumSource.z);

        // The first direction is the ray's own (RandomStream of seed, ray).
        spatial::RandomStream random (settings.seed, path.ray);
        const auto u1 = random.nextDouble();
        const auto u2 = random.nextDouble();
        const auto start = spatial::uniformSphereDirection (u1, u2);
        const auto first = spatial::normalized (path.pointsM[1] - path.pointsM[0]);
        CHECK_THAT (spatial::dot (first, start), WithinAbs (1.0, 1e-12));

        for (std::size_t i = 1; i < path.pointsM.size(); ++i)
        {
            REQUIRE (path.faces[i - 1].has_value());
            const auto face = *path.faces[i - 1];
            const auto [coordinate, plane] = facePlane (mediumRoom, face, path.pointsM[i]);
            CHECK_THAT (coordinate, WithinAbs (plane, 1e-9));
            CHECK (insideRoom (mediumRoom, path.pointsM[i], 1e-9));
            if (i + 1 < path.pointsM.size())
            {
                // The next segment leaves the face into the room; a specular
                // reflection keeps the mirror direction.
                const auto incoming = spatial::normalized (path.pointsM[i] - path.pointsM[i - 1]);
                const auto outgoing = spatial::normalized (path.pointsM[i + 1] - path.pointsM[i]);
                const auto normal = spatial::inwardNormal (face);
                CHECK (spatial::dot (outgoing, normal) > 0.0);
                if (! path.diffuse[i - 1])
                {
                    ++specular;
                    const auto mirror = spatial::reflectDirection (incoming, normal);
                    CHECK_THAT (spatial::dot (outgoing, mirror), WithinAbs (1.0, 1e-9));
                }
                else
                {
                    ++diffuse;
                }
            }
        }
    }
    CHECK (specular > 50);
    CHECK (diffuse > 50);
}

TEST_CASE ("Sample ray paths end where the ray ends", "[core][raytracing][paths]")
{
    const auto scene = makeScene (mediumRoom, uniformMaterials (0.1, 0.3), mediumSource, mediumListener);

    SECTION ("reflection limit")
    {
        auto settings = makeSettings (scene, 256, 0.5);
        settings.maxReflections = 0;
        settings.sampleRayCount = 8;
        for (const auto& path : trace (scene, settings).samplePaths)
        {
            CHECK (path.end == spatial::RayPathEnd::maxReflections);
            REQUIRE (path.pointsM.size() == 2);
            REQUIRE (path.faces.size() == 1);
            CHECK (path.faces[0].has_value());
            CHECK (path.diffuse.empty());
        }
    }

    SECTION ("energy threshold")
    {
        auto settings = makeSettings (scene, 256, 0.5);
        settings.energyThreshold = 1.0; // the first reflection ends every ray
        settings.sampleRayCount = 8;
        for (const auto& path : trace (scene, settings).samplePaths)
        {
            CHECK (path.end == spatial::RayPathEnd::energyThreshold);
            CHECK (path.pointsM.size() == 2);
            CHECK (path.diffuse.empty());
        }
    }

    SECTION ("maximum path length")
    {
        // T_ir 1 ms after the direct sound: every ray ends on its first or
        // second segment.
        auto settings = makeSettings (scene, 256, 0.001);
        settings.sampleRayCount = 32;
        // Every reflection recorded, so that the record ends with the ray.
        settings.sampleReflectionCount = RayTracingSettings::maxSampleReflectionCount;
        const RayTracer tracer (scene, settings);
        for (const auto& path : trace (scene, settings).samplePaths)
        {
            REQUIRE (path.end == spatial::RayPathEnd::maxPath);
            REQUIRE (path.faces.back() == std::nullopt);
            auto lengthM = 0.0;
            for (std::size_t i = 1; i < path.pointsM.size(); ++i)
                lengthM += spatial::distance (path.pointsM[i], path.pointsM[i - 1]);
            CHECK_THAT (lengthM, WithinRel (tracer.maxPathLengthM(), 1e-12));
            CHECK (insideRoom (mediumRoom, path.pointsM.back(), 1e-9));
        }
    }

    SECTION ("no reflections recorded")
    {
        auto settings = makeSettings (scene, 256, 0.5);
        settings.sampleRayCount = 4;
        settings.sampleReflectionCount = 0;
        for (const auto& path : trace (scene, settings).samplePaths)
        {
            CHECK (path.pointsM.size() == 1);
            CHECK (path.end == spatial::RayPathEnd::recorded);
        }
    }

    SECTION ("limits")
    {
        auto settings = makeSettings (scene, 64, 0.1);
        settings.sampleRayCount = std::uint64_t { 1 } << 40;
        settings.sampleReflectionCount = -3;
        const RayTracer low (scene, settings);
        CHECK (low.settings().sampleRayCount == RayTracingSettings::maxSampleRayCount);
        CHECK (low.settings().sampleReflectionCount == 0);
        settings.sampleReflectionCount = 1000;
        CHECK (RayTracer (scene, settings).settings().sampleReflectionCount == RayTracingSettings::maxSampleReflectionCount);
        // No more paths than rays.
        CHECK (trace (scene, settings).samplePaths.size() == 64);
    }
}
