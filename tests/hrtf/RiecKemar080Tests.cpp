#include <spatial/AcousticMaterial.h>
#include <spatial/Fft.h>
#include <spatial/Hrtf.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/IrChannel.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RiecKemar080.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::BinauralHrtf;

// The embedded RIEC HRTF data set (subject 080, KEMAR) and its preparation
// (docs/acoustic-model.md 5.3). The data is downloaded and checked at
// configure time (cmake/SpatialHrtf.cmake).

namespace
{
const BinauralHrtf& prepared()
{
    static const auto hrtf = spatial::equaliseHrtf (spatial::hrtfdata::riecKemar080());
    REQUIRE (hrtf.has_value());
    return *hrtf;
}

std::size_t indexOf (const BinauralHrtf& hrtf, double azimuthDegrees, double elevationDegrees)
{
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
        if (hrtf.measuredDirection (d).azimuthDegrees == azimuthDegrees && hrtf.measuredDirection (d).elevationDegrees == elevationDegrees)
            return d;
    FAIL ("no such direction");
    return 0;
}

double energy (std::span<const double> ir)
{
    double sum = 0.0;
    for (const auto value : ir)
        sum += value * value;
    return sum;
}

double energy (std::span<const float> ir)
{
    double sum = 0.0;
    for (const auto value : ir)
        sum += static_cast<double> (value) * static_cast<double> (value);
    return sum;
}

// The lag (in taps) at which sum_n a[n + lag] b[n] is largest.
std::ptrdiff_t correlationLag (std::span<const double> a, std::span<const double> b, std::ptrdiff_t maxLag)
{
    std::ptrdiff_t best = 0;
    auto bestValue = -std::numeric_limits<double>::infinity();
    for (auto lag = -maxLag; lag <= maxLag; ++lag)
    {
        double sum = 0.0;
        for (std::ptrdiff_t n = 0; n < static_cast<std::ptrdiff_t> (b.size()); ++n)
        {
            const auto m = n + lag;
            if (m >= 0 && m < static_cast<std::ptrdiff_t> (a.size()))
                sum += a[static_cast<std::size_t> (m)] * b[static_cast<std::size_t> (n)];
        }
        if (sum > bestValue)
        {
            bestValue = sum;
            best = lag;
        }
    }
    return best;
}

// H(f) = sum_n h[n] exp(-j 2 pi f (n - lead) / fs).
std::complex<double> response (std::span<const double> ir, double frequencyHz, double rateHz, std::size_t leadTaps)
{
    std::complex<double> sum;
    for (std::size_t n = 0; n < ir.size(); ++n)
        sum += ir[n] * std::polar (1.0, -2.0 * std::numbers::pi * frequencyHz * (static_cast<double> (n) - static_cast<double> (leadTaps)) / rateHz);
    return sum;
}
} // namespace

TEST_CASE ("The embedded RIEC set is the measurement of subject 080", "[hrtf][data]")
{
    const auto measurement = spatial::hrtfdata::riecKemar080();
    CHECK (measurement.sampleRateHz == 48000.0);
    CHECK (measurement.taps == 512);
    REQUIRE (measurement.directions.size() == 865);
    REQUIRE (measurement.samples.size() == 865 * 2 * 512);
    CHECK (std::all_of (measurement.samples.begin(), measurement.samples.end(), [] (double value) { return std::isfinite (value); }));

    // 12 rings from -30 to 80 degrees with 72 directions 5 degrees apart,
    // and straight up; all at 1.5 m.
    for (std::size_t d = 0; d < measurement.directions.size(); ++d)
    {
        const auto& direction = measurement.directions[d];
        CAPTURE (d, direction.azimuthDegrees, direction.elevationDegrees);
        CHECK (direction.distanceM == 1.5);
        if (d + 1 < measurement.directions.size())
        {
            CHECK (direction.elevationDegrees == -30.0 + 10.0 * static_cast<double> (d / 72));
            CHECK (direction.azimuthDegrees == 5.0 * static_cast<double> (d % 72));
        }
        else
            CHECK (direction.elevationDegrees == 90.0);
    }
}

TEST_CASE ("The prepared RIEC set is symmetric and flat in the diffuse field", "[hrtf][data]")
{
    const auto& hrtf = prepared();
    CHECK (hrtf.sampleRateHz() == 48000.0);
    CHECK (hrtf.taps() == 1024);
    CHECK (hrtf.leadTaps() == 0);
    // The earliest onset is tap 89 of the measurement; 8 taps before it stay.
    CHECK (hrtf.removedDelayTaps() == 81);

    // Nothing is measured below -30 degrees: the rings reach down to -35.
    double total = 0.0;
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
        total += hrtf.solidAngle (d);
    CHECK_THAT (total, WithinRel (2.0 * std::numbers::pi * (1.0 + std::sin (35.0 * std::numbers::pi / 180.0)), 1e-12));

    // The right ear is the left one of the mirrored direction; straight
    // ahead both are the same.
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
    {
        const auto& direction = hrtf.measuredDirection (d);
        const auto mirror = direction.elevationDegrees == 90.0 ? d : indexOf (hrtf, direction.azimuthDegrees == 0.0 ? 0.0 : 360.0 - direction.azimuthDegrees, direction.elevationDegrees);
        const auto right = hrtf.right (d);
        const auto mirrored = hrtf.left (mirror);
        CAPTURE (d);
        for (std::size_t t = 0; t < right.size(); ++t)
            REQUIRE_THAT (right[t], WithinAbs (mirrored[t], 1e-12));
    }

    // The diffuse-field power (weighted with the solid angles, both ears) in
    // octave bands from 125 Hz to 8 kHz is 0 dB within 0.5 dB.
    constexpr std::size_t fftSize = 4096;
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    std::vector<double> power (fftSize / 2 + 1, 0.0);
    std::vector<std::complex<double>> bins (fftSize);
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
        for (const auto ir : { hrtf.left (d), hrtf.right (d) })
        {
            std::fill (bins.begin(), bins.end(), std::complex<double> {});
            std::copy (ir.begin(), ir.end(), bins.begin());
            fft.forward (bins);
            for (std::size_t k = 0; k <= fftSize / 2; ++k)
                power[k] += hrtf.solidAngle (d) * 0.5 * std::norm (bins[k]) / total;
        }
    for (const auto centreHz : { 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 })
    {
        double sum = 0.0;
        int count = 0;
        for (std::size_t k = 1; k <= fftSize / 2; ++k)
        {
            const auto frequencyHz = static_cast<double> (k) * 48000.0 / static_cast<double> (fftSize);
            if (frequencyHz >= centreHz / std::numbers::sqrt2 && frequencyHz < centreHz * std::numbers::sqrt2)
            {
                sum += power[k];
                ++count;
            }
        }
        CAPTURE (centreHz);
        CHECK (std::abs (10.0 * std::log10 (sum / count)) < 0.5);
    }
}

TEST_CASE ("The RIEC set keeps the KEMAR's time and level differences", "[hrtf][data]")
{
    const auto& hrtf = prepared();

    // Straight to the left: the left ear is louder (12.9 dB broadband here)
    // and earlier (36 taps, 0.75 ms, by the cross-correlation); straight to
    // the right the other way round.
    const auto left = indexOf (hrtf, 90.0, 0.0);
    const auto right = indexOf (hrtf, 270.0, 0.0);
    CHECK (10.0 * std::log10 (energy (hrtf.left (left)) / energy (hrtf.right (left))) > 8.0);
    CHECK (10.0 * std::log10 (energy (hrtf.right (right)) / energy (hrtf.left (right))) > 8.0);
    const auto lagSeconds = static_cast<double> (correlationLag (hrtf.right (left), hrtf.left (left), 60)) / 48000.0;
    CHECK (lagSeconds > 0.6e-3);
    CHECK (lagSeconds < 0.85e-3);

    // Straight ahead and straight up there is no difference.
    for (const auto index : { indexOf (hrtf, 0.0, 0.0), indexOf (hrtf, 0.0, 90.0) })
        for (std::size_t t = 0; t < hrtf.taps(); ++t)
            REQUIRE_THAT (hrtf.left (index)[t], WithinAbs (hrtf.right (index)[t], 1e-12));

    // Below the measured directions the lowest ring is used.
    CHECK (hrtf.measuredDirection (hrtf.nearestDirection ({ 0.0, 0.0, -1.0 })).elevationDegrees == -30.0);
    CHECK (hrtf.nearestDirection (spatial::hrirDirectionVector ({ 90.0, -70.0, 1.0 })) == indexOf (hrtf, 90.0, -30.0));
}

TEST_CASE ("The diffuse-field coherence of the RIEC set", "[hrtf][data]")
{
    // The values of the prototype (acoustic-model.md 5.4): high at 125 and
    // 250 Hz, near 0 from 500 Hz up.
    const spatial::SimulationBands expected { 0.9186, 0.6768, 0.0749, 0.0, 0.0, 0.0, 0.0, 0.0265 };
    const auto& rho = prepared().interauralCoherence();
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CAPTURE (band);
        CHECK_THAT (rho[band], WithinAbs (expected[band], 5e-4));
    }
}

TEST_CASE ("The RIEC set at other sample rates", "[hrtf][data]")
{
    const auto& hrtf = prepared();
    for (const auto rateHz : { 44100.0, 96000.0 })
    {
        CAPTURE (rateHz);
        const auto resampled = spatial::prepareBinauralHrtf (spatial::hrtfdata::riecKemar080(), rateHz);
        REQUIRE (resampled.has_value());
        CHECK (resampled->sampleRateHz() == rateHz);
        CHECK (resampled->taps() == resampled->leadTaps() + static_cast<std::size_t> (std::ceil (1024.0 * rateHz / 48000.0 - 1e-9)));
        CHECK (resampled->interauralCoherence() == hrtf.interauralCoherence());
        for (const auto index : { indexOf (hrtf, 90.0, 0.0), indexOf (hrtf, 135.0, 30.0) })
            for (const auto frequencyHz : { 100.0, 1000.0, 5000.0, 10000.0, 16000.0 })
            {
                CAPTURE (index, frequencyHz);
                const auto before = response (hrtf.left (index), frequencyHz, 48000.0, 0);
                const auto after = response (resampled->left (index), frequencyHz, rateHz, resampled->leadTaps());
                CHECK (std::abs (after - before) < 1e-4 * std::abs (before));
            }
    }
}

TEST_CASE ("A headphone IR with the RIEC set", "[hrtf][data][ir]")
{
    // A 7 x 6 x 3.2 m room, the source straight to the listener's left.
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    spatial::MaterialBands absorption {};
    absorption.fill (0.2);
    materials.fill (spatial::makeCustomMaterial ("test", absorption, 0.3));
    const spatial::SimulationScene scene { spatial::RoomModel ({ 7.0, 6.0, 3.2 }, materials), { { 2.0, 4.2, 1.5 }, {} }, { { 5.0, 4.2, 1.5 }, { 0.0, 0.0 } }, spatial::Medium() };
    spatial::RayTracingSettings rayTracing;
    rayTracing.rayCount = 8192;
    rayTracing.timeFrame = spatial::wetTimeFrame (scene, 0.8);
    const spatial::RayTracer tracer (scene, rayTracing);
    const auto traced = spatial::traceRays (scene, tracer.settings());
    REQUIRE (traced.accepted);

    spatial::ImpulseResponseSettings speakers;
    auto headphones = speakers;
    headphones.playback = spatial::PlaybackMode::headphones;
    headphones.hrtf = std::make_shared<const BinauralHrtf> (prepared());
    const auto withSpeakers = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, speakers);
    const auto withHeadphones = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, headphones);
    REQUIRE (withHeadphones.accepted);

    // The mono IR is the same; the direct sound is louder and earlier in the
    // left ear.
    CHECK (withHeadphones.direct[0] == withSpeakers.direct[0]);
    CHECK (withHeadphones.early[0] == withSpeakers.early[0]);
    CHECK (withHeadphones.late[0] == withSpeakers.late[0]);
    const auto& leftEar = withHeadphones.direct[spatial::channelIndex (spatial::IrChannel::left)];
    const auto& rightEar = withHeadphones.direct[spatial::channelIndex (spatial::IrChannel::right)];
    CHECK (10.0 * std::log10 (energy (leftEar) / energy (rightEar)) > 8.0);
    const std::vector<double> left (leftEar.begin(), leftEar.end());
    const std::vector<double> right (rightEar.begin(), rightEar.end());
    CHECK (correlationLag (right, left, 60) > 28);
    // Both ears together carry the mono energy of the late part.
    CHECK (std::abs (10.0 * std::log10 ((energy (std::span<const float> (withHeadphones.late[1])) + energy (std::span<const float> (withHeadphones.late[2])))
                                        / energy (std::span<const float> (withHeadphones.late[0]))))
           < 0.3);
}
