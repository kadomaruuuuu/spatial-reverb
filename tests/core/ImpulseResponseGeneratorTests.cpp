#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/Fft.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/IrChannel.h>
#include <spatial/LateReverb.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/SimulationScene.h>

#include "SyntheticHrtf.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::ImpulseResponse;
using spatial::IrChannel;
using spatial::RayTracingSettings;
using spatial::RoomDimensions;
using spatial::SimulationBands;
using spatial::SimulationScene;
using spatial::simulationBandCount;
using spatial::Vec3;

namespace
{
using Materials = std::array<spatial::AcousticMaterial, spatial::faceCount>;

spatial::AcousticMaterial flatMaterial (double absorption, double scattering)
{
    spatial::MaterialBands bands {};
    bands.fill (absorption);
    return spatial::makeCustomMaterial ("test", bands, scattering);
}

Materials uniform (const spatial::AcousticMaterial& material)
{
    Materials materials;
    materials.fill (material);
    return materials;
}

SimulationScene makeScene (const RoomDimensions& size, const Materials& materials, const Vec3& sourceM, const Vec3& listenerM, double yawDegrees = 0.0)
{
    return { spatial::RoomModel (size, materials), { sourceM, {} }, { listenerM, { yawDegrees, 0.0 } }, spatial::Medium() };
}

RayTracingSettings makeSettings (const SimulationScene& scene, std::uint64_t rays, double lengthSeconds, std::uint64_t seed = 0)
{
    RayTracingSettings settings;
    settings.rayCount = rays;
    settings.seed = seed;
    settings.timeFrame = spatial::wetTimeFrame (scene, lengthSeconds);
    return settings;
}

ImpulseResponse simulate (const SimulationScene& scene, const RayTracingSettings& settings)
{
    auto response = spatial::simulateImpulseResponse (scene, settings, {});
    REQUIRE (response.accepted);
    return response;
}

double energy (std::span<const float> samples)
{
    auto sum = 0.0;
    for (const auto sample : samples)
        sum += static_cast<double> (sample) * static_cast<double> (sample);
    return sum;
}

// RT60 of the mono IR in a band: T30, else T20.
std::optional<double> reverberation (const ImpulseResponse& response, std::size_t band)
{
    return spatial::reverberationTimeSeconds (spatial::analyzeImpulseResponse (response).decay.bands[band]);
}

// T30 of one band of the histogram (mono channel): the backward sum of the
// bin energies in dB, a least-squares line from -5 to -35 dB.
std::optional<double> histogramT30Seconds (const spatial::EnergyHistogram& histogram, std::size_t band)
{
    const auto bins = histogram.binCount();
    std::vector<double> remaining (bins + 1, 0.0);
    for (std::size_t bin = bins; bin-- > 0;)
        remaining[bin] = remaining[bin + 1] + histogram.at (IrChannel::mono, bin)[band];
    if (! (remaining[0] > 0.0))
        return std::nullopt;

    double sumT = 0.0, sumL = 0.0, sumTT = 0.0, sumTL = 0.0;
    double count = 0.0;
    for (std::size_t bin = 0; bin < bins; ++bin)
    {
        const auto levelDb = 10.0 * std::log10 (remaining[bin] / remaining[0]);
        if (levelDb > -5.0 || levelDb < -35.0)
            continue;
        const auto timeSeconds = static_cast<double> (bin) * histogram.binWidthSeconds();
        sumT += timeSeconds;
        sumL += levelDb;
        sumTT += timeSeconds * timeSeconds;
        sumTL += timeSeconds * levelDb;
        count += 1.0;
    }
    if (count < 2.0)
        return std::nullopt;
    const auto slopeDbPerSecond = (count * sumTL - sumT * sumL) / (count * sumTT - sumT * sumT);
    if (! (slopeDbPerSecond < 0.0))
        return std::nullopt;
    return -60.0 / slopeDbPerSecond;
}

// Energies of two waveforms and of their sum in one band of
// analysisBandWeights, through one FFT.
struct BandEnergies
{
    double left = 0.0;
    double right = 0.0;
    double product = 0.0; // sum of left_b * right_b
};

std::array<BandEnergies, simulationBandCount> bandEnergies (std::span<const float> left, std::span<const float> right, double sampleRateHz)
{
    const auto size = spatial::nextPowerOfTwo (std::max (left.size(), right.size()));
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    std::vector<std::complex<double>> z (size);
    for (std::size_t n = 0; n < left.size(); ++n)
        z[n] += static_cast<double> (left[n]);
    for (std::size_t n = 0; n < right.size(); ++n)
        z[n] += std::complex<double> { 0.0, static_cast<double> (right[n]) };
    fft.forward (z);

    std::array<BandEnergies, simulationBandCount> result {};
    for (std::size_t k = 0; k < size; ++k)
    {
        const auto mirror = std::conj (z[(size - k) % size]);
        const auto l = 0.5 * (z[k] + mirror);
        const auto r = std::complex<double> { 0.0, -0.5 } * (z[k] - mirror);
        const auto weights = spatial::analysisBandWeights (static_cast<double> (std::min (k, size - k)) * sampleRateHz / static_cast<double> (size));
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            const auto h2 = weights[band] * weights[band];
            result[band].left += h2 * std::norm (l);
            result[band].right += h2 * std::norm (r);
            result[band].product += h2 * (l * std::conj (r)).real();
        }
    }
    return result;
}
} // namespace

TEST_CASE ("The IR is the direct sound, the image sources and the late reverberation on one time axis", "[core][ir]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, uniform (*spatial::findPresetMaterial ("plasterboard")), { 3.0, 2.8, 1.5 }, { 6.5, 4.8, 1.5 }, 30.0);
    const auto settings = makeSettings (scene, 2048, 1.0, 3);
    const auto response = simulate (scene, settings);

    CHECK (response.sampleRateHz == 48000.0);
    CHECK (response.timeFrame.originSeconds == settings.timeFrame.originSeconds);
    CHECK (response.timeFrame.lengthSeconds == settings.timeFrame.lengthSeconds);
    const auto maxSamples = spatial::irSampleCount (response.timeFrame, response.sampleRateHz);
    for (const auto channel : spatial::allIrChannels)
    {
        const auto index = spatial::channelIndex (channel);
        CAPTURE (index);
        CHECK (! response.direct[index].empty());
        CHECK (! response.early[index].empty());
        CHECK (! response.late[index].empty());
        CHECK (response.direct[index].size() <= maxSamples);
        CHECK (response.early[index].size() <= maxSamples);
        CHECK (response.late[index].size() <= maxSamples);
    }

    // The direct sound is the order-0 image at sample 0: its taps add up to
    // the gain at 0 Hz, 1 / d (the air absorbs almost nothing there), and
    // left^2 + right^2 = mono^2.
    const auto distanceM = spatial::distance (scene.source.positionM, scene.listener.positionM);
    const auto& direct = response.direct[spatial::channelIndex (IrChannel::mono)];
    auto directSum = 0.0;
    for (const auto sample : direct)
        directSum += static_cast<double> (sample);
    CHECK_THAT (directSum, WithinRel (1.0 / distanceM, 0.01));
    CHECK (std::abs (direct[0]) == *std::max_element (direct.begin(), direct.end(), [] (float a, float b) { return std::abs (a) < std::abs (b); }));
    CHECK_THAT (energy (response.direct[1]) + energy (response.direct[2]), WithinRel (energy (direct), 1e-6));

    // The early part is renderReflections of orders 1..N_ism.
    spatial::ImageSourceSettings ism;
    ism.maxOrder = settings.imageSourceOrder;
    ism.maxPathLengthM = response.timeFrame.maxPathLengthM (scene.medium.speedOfSound());
    const auto images = spatial::computeImageSources (scene, ism);
    spatial::ReflectionRenderSettings render;
    render.sampleRateHz = response.sampleRateHz;
    render.timeFrame = response.timeFrame;
    render.minOrder = 1;
    render.maxOrder = spatial::ImageSourceSettings::maxOrderLimit;
    CHECK (response.early[0] == spatial::renderReflections (images, render));

    // The IR keeps the image sources it was made from (for drawing), and
    // impulseResponseImageSources gives the same list.
    const auto listed = spatial::impulseResponseImageSources (scene, settings);
    REQUIRE (response.imageSources.size() == images.size());
    REQUIRE (listed.size() == images.size());
    for (std::size_t i = 0; i < images.size(); ++i)
    {
        for (const auto* image : { &response.imageSources[i], &listed[i] })
        {
            CHECK (image->order == images[i].order);
            CHECK (image->cell == images[i].cell);
            CHECK (image->mirrored == images[i].mirrored);
            CHECK (image->pathLengthM == images[i].pathLengthM);
            CHECK (image->amplitude == images[i].amplitude);
        }
    }

    // The first reflection: the shortest first-order path.
    auto first = 1e9;
    for (const auto& image : images)
        if (image.order >= 1)
            first = std::min (first, image.arrivalTimeSeconds - response.timeFrame.originSeconds);
    REQUIRE (response.firstReflectionSeconds.has_value());
    CHECK (*response.firstReflectionSeconds == first);

    // The parts add up sample by sample (to float rounding).
    const auto whole = spatial::combineParts (response, IrChannel::left, true);
    const auto wet = spatial::combineParts (response, IrChannel::left, false);
    REQUIRE (whole.size() >= wet.size());
    for (std::size_t n = 0; n < whole.size(); ++n)
    {
        const auto d = n < response.direct[1].size() ? response.direct[1][n] : 0.0f;
        const auto w = n < wet.size() ? wet[n] : 0.0f;
        CHECK_THAT (static_cast<double> (whole[n]), WithinAbs (static_cast<double> (d + w), 1e-7));
    }
    CHECK (spatial::combineParts (response, IrChannel::right, false, false, true) == response.late[2]);
    CHECK (spatial::combineParts (response, IrChannel::right, false, false, false).empty());

    // The same settings give the same IR.
    const auto again = simulate (scene, settings);
    CHECK (again.late == response.late);
    CHECK (again.early == response.early);
}

TEST_CASE ("Waveforms of different lengths are mixed sample by sample", "[core][ir]")
{
    const std::vector<float> a { 1.0f, 2.0f };
    const std::vector<float> b { 0.5f, 0.5f, 0.5f };
    const std::vector<std::span<const float>> parts { a, b };
    CHECK (spatial::mixWaveforms (parts) == std::vector<float> { 1.5f, 2.5f, 0.5f });
    CHECK (spatial::mixWaveforms ({}).empty());
}

TEST_CASE ("A scene that breaks the position constraints gives no IR", "[core][ir]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, uniform (flatMaterial (0.2, 0.3)), { 3.0, 2.8, 1.5 }, { 0.05, 4.8, 1.5 });
    const auto settings = makeSettings (scene, 256, 0.5);
    const auto response = spatial::simulateImpulseResponse (scene, settings, {});
    CHECK_FALSE (response.accepted);
    for (const auto& channel : response.late)
        CHECK (channel.empty());
    CHECK (response.imageSources.empty());
    CHECK (spatial::impulseResponseImageSources (scene, settings).empty());
    CHECK_FALSE (spatial::generateImpulseResponse (scene, settings, spatial::EnergyHistogram (500, 0.001), {}).accepted);

    // Stopped through keepGoing: not accepted either.
    const auto good = makeScene ({ 10.0, 8.0, 4.0 }, uniform (flatMaterial (0.2, 0.3)), { 3.0, 2.8, 1.5 }, { 6.5, 4.8, 1.5 });
    CHECK_FALSE (spatial::simulateImpulseResponse (good, makeSettings (good, 4096, 0.5), {}, [] { return false; }).accepted);
}

TEST_CASE ("With every face absorbing everything only the direct sound is left", "[core][ir][acoustics]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, uniform (flatMaterial (1.0, 0.5)), { 3.0, 2.8, 1.5 }, { 6.5, 4.8, 1.5 });
    const auto response = simulate (scene, makeSettings (scene, 1024, 0.5));
    for (const auto channel : spatial::allIrChannels)
    {
        const auto index = spatial::channelIndex (channel);
        CHECK (energy (response.direct[index]) > 0.0);
        CHECK (energy (response.early[index]) == 0.0);
        CHECK (energy (response.late[index]) == 0.0);
    }
    const auto analysis = spatial::analyzeImpulseResponse (response);
    CHECK_FALSE (analysis.directToReverberantDb.has_value());
    // The image sources exist but are silent: no first reflection.
    CHECK_FALSE (response.firstReflectionSeconds.has_value());
    CHECK_FALSE (analysis.firstReflectionSeconds.has_value());
}

TEST_CASE ("The first reflection is the earliest one that carries sound", "[core][ir]")
{
    // The floor absorbs everything, the other faces do not. The floor's
    // reflection would come first (path 5.03 m); the first one that sounds
    // is the ceiling's (6.42 m).
    auto materials = uniform (flatMaterial (0.2, 0.3));
    materials[spatial::faceIndex (spatial::Face::floor)] = flatMaterial (1.0, 0.3);
    const Vec3 source { 3.0, 2.8, 1.5 };
    const Vec3 listener { 6.5, 4.8, 1.5 };
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, materials, source, listener);
    const auto response = simulate (scene, makeSettings (scene, 256, 0.5));

    const auto c = scene.medium.speedOfSound();
    const auto direct = spatial::distance (listener, source);
    const auto ceiling = spatial::distance (listener, Vec3 { source.x, source.y, 2.0 * 4.0 - source.z });
    REQUIRE (response.firstReflectionSeconds.has_value());
    CHECK_THAT (*response.firstReflectionSeconds, WithinAbs ((ceiling - direct) / c, 1e-12));
}

TEST_CASE ("More absorption gives a shorter reverberation", "[core][ir][acoustics]")
{
    // alpha 0.1, 0.3, 0.6 on every face (s = 0.5): RT60 falls at 500 Hz and
    // 1 kHz (test-strategy.md 4).
    std::optional<double> previous[2];
    for (const auto absorption : { 0.1, 0.3, 0.6 })
    {
        CAPTURE (absorption);
        const auto scene = makeScene ({ 8.0, 6.0, 4.0 }, uniform (flatMaterial (absorption, 0.5)), { 2.0, 2.0, 1.5 }, { 5.5, 4.0, 1.7 });
        const auto response = simulate (scene, makeSettings (scene, 4096, 2.0));
        for (std::size_t i = 0; i < 2; ++i)
        {
            const auto band = std::size_t { 2 } + i;
            const auto value = reverberation (response, band);
            CAPTURE (band, previous[i].value_or (-1.0), value.value_or (-1.0));
            REQUIRE (value.has_value());
            if (previous[i])
                CHECK (*value < 0.8 * *previous[i]);
            previous[i] = value;
        }
    }
}

TEST_CASE ("A larger room gives a longer reverberation", "[core][ir][acoustics]")
{
    // The same materials, every size doubled: in a diffuse field V / S
    // doubles, so RT60 nearly doubles where the air absorbs little (500 Hz
    // and 1 kHz, requirements.md 6.5).
    const auto materials = uniform (flatMaterial (0.25, 0.7));
    const auto small = makeScene ({ 5.0, 4.0, 3.0 }, materials, { 1.5, 1.2, 1.2 }, { 3.5, 2.8, 1.5 });
    const auto large = makeScene ({ 10.0, 8.0, 6.0 }, materials, { 3.0, 2.4, 2.4 }, { 7.0, 5.6, 3.0 });
    const auto smallResponse = simulate (small, makeSettings (small, 4096, 1.5));
    const auto largeResponse = simulate (large, makeSettings (large, 4096, 2.5));
    for (const std::size_t band : { std::size_t { 2 }, std::size_t { 3 } })
    {
        const auto smallRt = reverberation (smallResponse, band);
        const auto largeRt = reverberation (largeResponse, band);
        CAPTURE (band, smallRt.value_or (-1.0), largeRt.value_or (-1.0));
        REQUIRE (smallRt.has_value());
        REQUIRE (largeRt.has_value());
        CHECK (*largeRt > 1.6 * *smallRt);
        CHECK (*largeRt < 2.2 * *smallRt);
    }
}

TEST_CASE ("More absorption at 4 and 8 kHz shortens only those bands", "[core][ir][acoustics]")
{
    // alpha 0.15 everywhere, then 0.3 at 4 and 8 kHz (16 kHz follows 8 kHz):
    // RT60 at 4 and 8 kHz falls, at 500 Hz and 1 kHz it stays within 5 %.
    // With 0.5 the step from 2 to 4 kHz is so steep that the overlapping
    // band filters lengthen the 4 kHz T30 a lot: the next test.
    spatial::MaterialBands bands {};
    bands.fill (0.15);
    const auto plain = uniform (spatial::makeCustomMaterial ("plain", bands, 0.5));
    bands[5] = 0.3; // 4 kHz
    bands[6] = 0.3; // 8 kHz
    const auto damped = uniform (spatial::makeCustomMaterial ("damped", bands, 0.5));

    const Vec3 source { 2.0, 2.0, 1.5 };
    const Vec3 listener { 5.5, 4.0, 1.7 };
    const auto plainScene = makeScene ({ 8.0, 6.0, 4.0 }, plain, source, listener);
    const auto dampedScene = makeScene ({ 8.0, 6.0, 4.0 }, damped, source, listener);
    const auto plainResponse = simulate (plainScene, makeSettings (plainScene, 4096, 2.0));
    const auto dampedResponse = simulate (dampedScene, makeSettings (dampedScene, 4096, 2.0));

    for (std::size_t band = 2; band <= 6; ++band)
    {
        const auto before = reverberation (plainResponse, band);
        const auto after = reverberation (dampedResponse, band);
        CAPTURE (band, before.value_or (-1.0), after.value_or (-1.0));
        REQUIRE (before.has_value());
        REQUIRE (after.has_value());
        if (band >= 5)
            CHECK (*after < 0.8 * *before);
        else if (band <= 3)
            CHECK (std::abs (*after / *before - 1.0) < 0.05);
    }
}

TEST_CASE ("Much more absorption at 4 and 8 kHz: the 4 kHz T30 keeps much of the 2 kHz decay", "[core][ir][acoustics]")
{
    // The rooms of the test above with alpha 0.5 at 4 and 8 kHz. The
    // histogram's T30 at 4 kHz falls from 0.82 to 0.23 s, about a quarter of
    // the 2 kHz value (0.89 s). Around the band edge the band filters of the
    // late reverberation and of the analysis overlap, so with so steep a step
    // the IR's T30 at 4 kHz comes out about 3.2 times the histogram's
    // (known-limitations.md 2.4). The test bounds that error: at 4 kHz the IR's
    // T30 is shorter than before and at most 4 times the histogram's, and
    // its EDT falls below half of before. From 500 Hz to 2 kHz and at 8 kHz
    // the IR's T30 is within 10 % of the histogram's.
    spatial::MaterialBands bands {};
    bands.fill (0.15);
    const auto plain = uniform (spatial::makeCustomMaterial ("plain", bands, 0.5));
    bands[5] = 0.5; // 4 kHz
    bands[6] = 0.5; // 8 kHz
    const auto damped = uniform (spatial::makeCustomMaterial ("damped", bands, 0.5));

    const Vec3 source { 2.0, 2.0, 1.5 };
    const Vec3 listener { 5.5, 4.0, 1.7 };
    const auto run = [&] (const Materials& materials) {
        const auto scene = makeScene ({ 8.0, 6.0, 4.0 }, materials, source, listener);
        const auto settings = makeSettings (scene, 4096, 2.0);
        const spatial::RayTracer tracer (scene, settings);
        const auto traced = spatial::traceRays (scene, settings, {}, {});
        REQUIRE (traced.completed);
        return std::pair { spatial::analyzeImpulseResponse (spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, {})).decay,
                           traced.histogram };
    };
    const auto [plainDecay, plainHistogram] = run (plain);
    const auto [dampedDecay, dampedHistogram] = run (damped);

    for (std::size_t band = 2; band <= 6; ++band)
    {
        const auto histogramT30 = histogramT30Seconds (dampedHistogram, band);
        const auto& after = dampedDecay.bands[band];
        const auto& before = plainDecay.bands[band];
        CAPTURE (band, histogramT30.value_or (-1.0), after.t30Seconds.value_or (-1.0), before.t30Seconds.value_or (-1.0),
                 after.edtSeconds.value_or (-1.0), before.edtSeconds.value_or (-1.0));
        REQUIRE (histogramT30.has_value());
        REQUIRE (after.t30Seconds.has_value());
        if (band == 5)
        {
            REQUIRE (before.t30Seconds.has_value());
            REQUIRE (after.edtSeconds.has_value());
            REQUIRE (before.edtSeconds.has_value());
            CHECK (*histogramT30 < 0.35 * *histogramT30Seconds (plainHistogram, band));
            CHECK (*after.t30Seconds < *before.t30Seconds);
            CHECK (*after.t30Seconds < 4.0 * *histogramT30);
            CHECK (*after.edtSeconds < 0.5 * *before.edtSeconds);
        }
        else
        {
            CHECK (std::abs (*after.t30Seconds / *histogramT30 - 1.0) < 0.1);
        }
    }
}

TEST_CASE ("In a symmetric scene left and right are equal and correlated as designed", "[core][ir][acoustics][stereo]")
{
    // Source and listener on the plane x = W / 2, the listener facing +y,
    // the same material on the left and right walls. The early IR is exactly
    // mirror symmetric; the late IR is so statistically. Band energies of
    // left and right within 0.5 dB; the correlation of the late left and
    // right in each band near rho_b (the analysis bands take in a little of
    // their neighbours, so within 0.15).
    const auto scene = makeScene ({ 8.0, 10.0, 4.0 }, uniform (flatMaterial (0.12, 0.5)), { 4.0, 3.0, 1.5 }, { 4.0, 7.0, 1.6 }, 0.0);
    const auto response = simulate (scene, makeSettings (scene, 16384, 1.5));
    const auto sampleRate = response.sampleRateHz;

    const auto whole = bandEnergies (spatial::combineParts (response, IrChannel::left, true), spatial::combineParts (response, IrChannel::right, true), sampleRate);
    const auto early = bandEnergies (response.early[1], response.early[2], sampleRate);
    const auto late = bandEnergies (response.late[1], response.late[2], sampleRate);
    const auto rho = spatial::interauralCorrelation (spatial::LateReverbSettings::defaultEarDistanceM, scene.medium.speedOfSound());
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK (std::abs (10.0 * std::log10 (whole[band].left / whole[band].right)) < 0.5);
        CHECK_THAT (early[band].left, WithinRel (early[band].right, 1e-4));
        const auto correlation = late[band].product / std::sqrt (late[band].left * late[band].right);
        CAPTURE (correlation, rho[band]);
        CHECK (std::abs (correlation - rho[band]) < 0.15);
    }
}

TEST_CASE ("In a diffuse room the IR's reverberation time is close to Eyring's formula", "[core][ir][acoustics]")
{
    // The same room as the ray tracing test (test-strategy.md 4), now
    // measured on the generated IR: T30 at 500 Hz and 1 kHz within 15 %.
    const auto scene = makeScene ({ 8.0, 6.0, 4.0 }, uniform (flatMaterial (0.15, 1.0)), { 2.0, 2.0, 1.5 }, { 5.5, 4.0, 1.7 });
    const auto response = simulate (scene, makeSettings (scene, 4096, 1.5));
    const auto analysis = spatial::analyzeImpulseResponse (response);
    const auto eyring = spatial::eyringReverberationTimeSeconds (scene.room, scene.medium);
    const auto sabine = spatial::sabineReverberationTimeSeconds (scene.room, scene.medium);
    for (const std::size_t band : { std::size_t { 2 }, std::size_t { 3 } })
    {
        const auto& decay = analysis.decay.bands[band];
        CAPTURE (band, decay.t30Seconds.value_or (-1.0), eyring[band], sabine[band]);
        REQUIRE (decay.t30Seconds.has_value());
        CHECK (std::abs (*decay.t30Seconds / eyring[band] - 1.0) < 0.15);
    }
}

TEST_CASE ("Both playback modes come from one ray tracing, with the same mono IR", "[core][ir][stereo][hrtf]")
{
    // The source straight to the listener's left (the listener faces +y, so
    // its left is -x). One ray tracing; the IR in every playback mode.
    const auto scene = makeScene ({ 7.0, 6.0, 3.2 }, uniform (flatMaterial (0.2, 0.3)), { 2.0, 4.2, 1.5 }, { 5.0, 4.2, 1.5 }, 0.0);
    const spatial::RayTracer tracer (scene, makeSettings (scene, 8192, 0.8, 3));
    const auto traced = spatial::traceRays (scene, tracer.settings());
    REQUIRE (traced.accepted);
    const auto hrtf = std::make_shared<const spatial::BinauralHrtf> (*spatial::equaliseHrtf (spatial::test::makeMeasurement()));

    const auto generate = [&] (spatial::PlaybackMode playback, std::shared_ptr<const spatial::BinauralHrtf> set) {
        spatial::ImpulseResponseSettings settings;
        settings.playback = playback;
        settings.hrtf = std::move (set);
        auto response = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, settings);
        REQUIRE (response.accepted);
        return response;
    };
    const auto byDefault = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, {});
    const auto speakers = generate (spatial::PlaybackMode::speakers, hrtf);
    const auto headphones = generate (spatial::PlaybackMode::headphones, hrtf);
    const auto withoutHrtf = generate (spatial::PlaybackMode::headphones, nullptr);
    const auto otherRate = generate (spatial::PlaybackMode::headphones, std::make_shared<const spatial::BinauralHrtf> (spatial::resampleHrtf (*hrtf, 96000.0)));

    // The default is the speakers, which need no HRTF and ignore one.
    CHECK (byDefault.direct == speakers.direct);
    CHECK (byDefault.early == speakers.early);
    CHECK (byDefault.late == speakers.late);

    // The mono IR and its statistics are the same in every mode.
    const auto mono = spatial::channelIndex (IrChannel::mono);
    for (const auto* response : { &headphones, &withoutHrtf, &otherRate })
    {
        CHECK (response->direct[mono] == speakers.direct[mono]);
        CHECK (response->early[mono] == speakers.early[mono]);
        CHECK (response->late[mono] == speakers.late[mono]);
        CHECK (response->lateStatistics.histogramEnergy[mono] == speakers.lateStatistics.histogramEnergy[mono]);
        CHECK (response->lateStatistics.pulseCount == speakers.lateStatistics.pulseCount);
        CHECK (response->firstReflectionSeconds == speakers.firstReflectionSeconds);
    }

    // Both modes have left and right channels, and they differ.
    for (const auto channel : { IrChannel::left, IrChannel::right })
    {
        const auto index = spatial::channelIndex (channel);
        for (const auto* response : { &speakers, &headphones })
        {
            CHECK (! response->direct[index].empty());
            CHECK (! response->early[index].empty());
            CHECK (! response->late[index].empty());
        }
        CHECK (headphones.direct[index] != speakers.direct[index]);
        CHECK (headphones.early[index] != speakers.early[index]);
        CHECK (headphones.late[index] != speakers.late[index]);
    }

    // Headphones: the direct sound from the left is louder in the left ear
    // (the synthetic HRIRs differ by a factor of 3 there).
    const auto left = spatial::channelIndex (IrChannel::left);
    const auto right = spatial::channelIndex (IrChannel::right);
    CHECK_THAT (10.0 * std::log10 (energy (headphones.direct[left]) / energy (headphones.direct[right])), WithinAbs (20.0 * std::log10 (3.0), 0.1));
    // The late part: half the mono histogram in each ear, so both ears
    // together carry the mono energy.
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CHECK (headphones.lateStatistics.histogramEnergy[left][band] == 0.5 * headphones.lateStatistics.histogramEnergy[mono][band]);
        CHECK (headphones.lateStatistics.histogramEnergy[right][band] == 0.5 * headphones.lateStatistics.histogramEnergy[mono][band]);
    }
    CHECK (std::abs (10.0 * std::log10 ((energy (headphones.late[left]) + energy (headphones.late[right])) / energy (headphones.late[mono]))) < 0.3);

    // Without the HRTF at the IR's sample rate the IR is mono only.
    for (const auto* response : { &withoutHrtf, &otherRate })
        for (const auto index : { left, right })
        {
            CHECK (response->direct[index].empty());
            CHECK (response->early[index].empty());
            CHECK (response->late[index].empty());
        }
}

TEST_CASE ("In a symmetric scene the headphone channels are mirror images, correlated as the HRTF", "[core][ir][acoustics][stereo][hrtf]")
{
    // The scene of the speakers' symmetry test, with the synthetic HRTF (a
    // symmetric head). The direct sound and the early reflections are mirror
    // images: band energies of left and right within 10^-4. The late part
    // gives both ears half the mono histogram, so their band energies are
    // the same in expectation; with one seed they spread (16 seeds: up to
    // 1.4 dB, as for the speakers, known-limitations.md), so the whole IR
    // within 1.5 dB. The correlation of the late left and right in each band
    // is near the HRTF's rho_b (within 0.15, as for the speakers).
    const auto scene = makeScene ({ 8.0, 10.0, 4.0 }, uniform (flatMaterial (0.12, 0.5)), { 4.0, 3.0, 1.5 }, { 4.0, 7.0, 1.6 }, 0.0);
    const auto hrtf = std::make_shared<const spatial::BinauralHrtf> (*spatial::equaliseHrtf (spatial::test::makeMeasurement()));
    spatial::ImpulseResponseSettings settings;
    settings.playback = spatial::PlaybackMode::headphones;
    settings.hrtf = hrtf;
    const auto response = spatial::simulateImpulseResponse (scene, makeSettings (scene, 16384, 1.5), settings);
    REQUIRE (response.accepted);
    const auto sampleRate = response.sampleRateHz;

    const auto whole = bandEnergies (spatial::combineParts (response, IrChannel::left, true), spatial::combineParts (response, IrChannel::right, true), sampleRate);
    const auto direct = bandEnergies (response.direct[1], response.direct[2], sampleRate);
    const auto early = bandEnergies (response.early[1], response.early[2], sampleRate);
    const auto late = bandEnergies (response.late[1], response.late[2], sampleRate);
    const auto& rho = hrtf->interauralCoherence();
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK_THAT (direct[band].left, WithinRel (direct[band].right, 1e-4));
        CHECK_THAT (early[band].left, WithinRel (early[band].right, 1e-4));
        CHECK (std::abs (10.0 * std::log10 (whole[band].left / whole[band].right)) < 1.5);
        const auto correlation = late[band].product / std::sqrt (late[band].left * late[band].right);
        CAPTURE (correlation, rho[band]);
        CHECK (std::abs (correlation - rho[band]) < 0.15);
    }
}
