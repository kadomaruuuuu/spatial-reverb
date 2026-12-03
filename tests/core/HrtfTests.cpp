#include <spatial/Fft.h>
#include <spatial/Hrtf.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/LateReverb.h>
#include <spatial/Orientation.h>
#include <spatial/ReflectionRenderer.h>

#include "SyntheticHrtf.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <numbers>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::BinauralHrtf;
using spatial::HrirDirection;
using spatial::HrirMeasurement;
using spatial::Vec3;

// The preparation of the HRTF and the binaural rendering
// (docs/acoustic-model.md 5.3) on a synthetic measurement whose answers are
// known. The RIEC data set itself is tested in tests/hrtf.

namespace
{
constexpr double sampleRateHz = spatial::test::measuredSampleRateHz;
constexpr double degreesToRadians = std::numbers::pi / 180.0;

using spatial::test::fullSphere;
using spatial::test::leftAmplitude;
using spatial::test::leftArrivalTap;
using spatial::test::makeMeasurement;
using spatial::test::measuredTaps;

std::size_t mirrorOf (const BinauralHrtf& hrtf, std::size_t index)
{
    const auto& direction = hrtf.measuredDirection (index);
    for (std::size_t m = 0; m < hrtf.directionCount(); ++m)
    {
        const auto& candidate = hrtf.measuredDirection (m);
        const auto azimuthDifference = std::remainder (candidate.azimuthDegrees + direction.azimuthDegrees, 360.0);
        if (candidate.elevationDegrees == direction.elevationDegrees && (std::abs (direction.elevationDegrees) == 90.0 || std::abs (azimuthDifference) < 1e-9))
            return m;
    }
    FAIL ("no mirror image");
    return 0;
}

std::size_t indexOf (const BinauralHrtf& hrtf, double azimuthDegrees, double elevationDegrees)
{
    for (std::size_t d = 0; d < hrtf.directionCount(); ++d)
        if (hrtf.measuredDirection (d).azimuthDegrees == azimuthDegrees && hrtf.measuredDirection (d).elevationDegrees == elevationDegrees)
            return d;
    FAIL ("no such direction");
    return 0;
}

// H(f) = sum_n h[n] exp(-j 2 pi f (n - lead) / fs): tap lead is time 0.
std::complex<double> response (std::span<const double> ir, double frequencyHz, double rateHz, std::size_t leadTaps = 0)
{
    std::complex<double> sum;
    for (std::size_t n = 0; n < ir.size(); ++n)
        sum += ir[n] * std::polar (1.0, -2.0 * std::numbers::pi * frequencyHz * (static_cast<double> (n) - static_cast<double> (leadTaps)) / rateHz);
    return sum;
}

double energy (std::span<const double> ir)
{
    double sum = 0.0;
    for (const auto value : ir)
        sum += value * value;
    return sum;
}

// The lag (in taps) at which the cross-correlation sum_n a[n + lag] b[n]
// is largest; positive when a comes after b.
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

spatial::ImageSource makeImage (int order, double arrivalTimeSeconds, double amplitude, const Vec3& arrivalDirection)
{
    spatial::ImageSource image;
    image.order = order;
    image.arrivalTimeSeconds = arrivalTimeSeconds;
    image.amplitude.fill (amplitude);
    image.arrivalDirection = arrivalDirection;
    return image;
}

spatial::ReflectionRenderSettings renderSettings (double rateHz)
{
    spatial::ReflectionRenderSettings settings;
    settings.sampleRateHz = rateHz;
    settings.timeFrame = { 0.005, 0.5 };
    return settings;
}

double vectorDistance (const Vec3& a, const Vec3& b)
{
    return std::sqrt ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}
} // namespace

TEST_CASE ("Directions in the listener's frame: x to the front, y to the left, z up", "[core][hrtf]")
{
    CHECK (vectorDistance (spatial::hrirDirectionVector ({ 0.0, 0.0, 1.5 }), { 1.0, 0.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::hrirDirectionVector ({ 90.0, 0.0, 1.5 }), { 0.0, 1.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::hrirDirectionVector ({ 270.0, 0.0, 1.5 }), { 0.0, -1.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::hrirDirectionVector ({ 45.0, 90.0, 1.5 }), { 0.0, 0.0, 1.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::hrirDirectionVector ({ 180.0, -30.0, 1.5 }), { -std::cos (30.0 * degreesToRadians), 0.0, -0.5 }) < 1e-15);

    // Yaw 0 faces +y with the left ear towards -x.
    const spatial::Orientation ahead;
    CHECK (vectorDistance (spatial::toListenerFrame ({ 0.0, 1.0, 0.0 }, ahead), { 1.0, 0.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::toListenerFrame ({ -1.0, 0.0, 0.0 }, ahead), { 0.0, 1.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::toListenerFrame ({ 0.0, 0.0, 1.0 }, ahead), { 0.0, 0.0, 1.0 }) < 1e-15);

    // Turned round (yaw 180), the same room direction is on the right.
    const spatial::Orientation turned { 180.0, 0.0 };
    CHECK (vectorDistance (spatial::toListenerFrame ({ -1.0, 0.0, 0.0 }, turned), { 0.0, -1.0, 0.0 }) < 1e-15);
    CHECK (vectorDistance (spatial::toListenerFrame ({ 0.0, 1.0, 0.0 }, turned), { -1.0, 0.0, 0.0 }) < 1e-15);

    // Facing 30 degrees up, straight up is 60 degrees above the front.
    const spatial::Orientation raised { 0.0, 30.0 };
    CHECK (vectorDistance (spatial::toListenerFrame ({ 0.0, 0.0, 1.0 }, raised), { 0.5, 0.0, std::cos (30.0 * degreesToRadians) }) < 1e-15);
    CHECK (vectorDistance (spatial::toListenerFrame (spatial::forwardDirection (raised), raised), { 1.0, 0.0, 0.0 }) < 1e-15);
}

TEST_CASE ("A measurement that cannot be used gives no HRTF", "[core][hrtf]")
{
    REQUIRE (spatial::equaliseHrtf (makeMeasurement()).has_value());

    const auto refused = [] (auto change) {
        auto measurement = makeMeasurement();
        change (measurement);
        return ! spatial::equaliseHrtf (measurement).has_value() && ! spatial::prepareBinauralHrtf (measurement, 44100.0).has_value();
    };
    CHECK (refused ([] (HrirMeasurement& m) { m = {}; }));
    CHECK (refused ([] (HrirMeasurement& m) { m.sampleRateHz = 0.0; }));
    CHECK (refused ([] (HrirMeasurement& m) { m.sampleRateHz = std::numeric_limits<double>::quiet_NaN(); }));
    CHECK (refused ([] (HrirMeasurement& m) { m.samples.pop_back(); }));
    CHECK (refused ([] (HrirMeasurement& m) { m.taps = 63; }));
    CHECK (refused ([] (HrirMeasurement& m) { m.samples[5] = std::numeric_limits<double>::infinity(); }));
    CHECK (refused ([] (HrirMeasurement& m) { m.directions[3].elevationDegrees = 91.0; }));
    CHECK (refused ([] (HrirMeasurement& m) { m.directions[3].azimuthDegrees = std::numeric_limits<double>::quiet_NaN(); }));
    // The left ear of one direction is silent.
    CHECK (refused ([] (HrirMeasurement& m) { std::fill_n (m.samples.begin() + 4 * measuredTaps, measuredTaps, 0.0); }));
    // A direction without its mirror image: (45, 0) moved to (40, 0).
    CHECK (refused ([] (HrirMeasurement& m) { m.directions[10].azimuthDegrees = 40.0; }));
    // A direction twice: its mirror is not unique.
    CHECK (refused ([] (HrirMeasurement& m) { m.directions[10].azimuthDegrees = 0.0; }));

    // Only the measured right ear is silent: it is not used.
    auto measurement = makeMeasurement();
    std::fill_n (measurement.samples.begin() + 5 * measuredTaps, measuredTaps, 0.0);
    CHECK (spatial::equaliseHrtf (measurement).has_value());
}

TEST_CASE ("The solid angles of the rings cover the sphere", "[core][hrtf]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement());
    REQUIRE (hrtf.has_value());
    REQUIRE (hrtf->directionCount() == 26);

    // Ring bounds half-way between the elevations: the poles reach 67.5
    // degrees, the ring at 45 degrees 22.5..67.5, the one at 0 +-22.5.
    const auto ring = [] (double lowerDegrees, double upperDegrees) {
        return 2.0 * std::numbers::pi * (std::sin (upperDegrees * degreesToRadians) - std::sin (lowerDegrees * degreesToRadians));
    };
    double total = 0.0;
    for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
    {
        const auto elevation = hrtf->measuredDirection (d).elevationDegrees;
        CAPTURE (d, elevation);
        double expected = 0.0;
        if (std::abs (elevation) == 90.0)
            expected = ring (67.5, 90.0);
        else if (std::abs (elevation) == 45.0)
            expected = ring (22.5, 67.5) / 8.0;
        else
            expected = ring (-22.5, 22.5) / 8.0;
        CHECK_THAT (hrtf->solidAngle (d), WithinRel (expected, 1e-12));
        total += hrtf->solidAngle (d);
    }
    CHECK_THAT (total, WithinRel (4.0 * std::numbers::pi, 1e-12));

    // Without the lower half, the lowest ring reaches half a ring step
    // below itself and nothing stands for the rest.
    const auto upper = spatial::equaliseHrtf (makeMeasurement ({ { 0.0, 8 }, { 45.0, 8 }, { 90.0, 1 } }));
    REQUIRE (upper.has_value());
    total = 0.0;
    for (std::size_t d = 0; d < upper->directionCount(); ++d)
        total += upper->solidAngle (d);
    CHECK_THAT (total, WithinRel (ring (-22.5, 90.0), 1e-12));
}

TEST_CASE ("The right ear is the left ear of the mirrored direction", "[core][hrtf]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement());
    REQUIRE (hrtf.has_value());
    CHECK (hrtf->sampleRateHz() == sampleRateHz);
    CHECK (hrtf->measurementSampleRateHz() == sampleRateHz);
    CHECK (hrtf->taps() == spatial::HrtfPreparation::outputTaps);

    for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
    {
        CAPTURE (d);
        const auto right = hrtf->right (d);
        const auto mirrored = hrtf->left (mirrorOf (*hrtf, d));
        for (std::size_t t = 0; t < right.size(); ++t)
            REQUIRE_THAT (right[t], WithinAbs (mirrored[t], 1e-12));
    }
}

TEST_CASE ("The equalised set is flat in the diffuse field and keeps the time and level differences", "[core][hrtf]")
{
    const auto measurement = makeMeasurement();
    const auto hrtf = spatial::equaliseHrtf (measurement);
    REQUIRE (hrtf.has_value());

    // The earliest arrival is tap 16 (straight to the left); 8 taps before it
    // stay.
    CHECK (hrtf->removedDelayTaps() == 8);

    // The diffuse-field power (the solid-angle weighted mean over directions
    // and ears), smoothed over a third of an octave, is 1 (0 dB) from 100 Hz
    // to 16 kHz, although every measured IR has a comb-filter colouring of
    // -6..+3.5 dB.
    double totalWeight = 0.0;
    for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
        totalWeight += hrtf->solidAngle (d);
    const auto diffusePower = [&] (double frequencyHz) {
        double sum = 0.0;
        for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
            sum += hrtf->solidAngle (d) * 0.5 * (std::norm (response (hrtf->left (d), frequencyHz, sampleRateHz)) + std::norm (response (hrtf->right (d), frequencyHz, sampleRateHz)));
        return sum / totalWeight;
    };
    for (const auto centreHz : { 100.0, 200.0, 500.0, 1000.0, 2000.0, 4000.0, 6000.0, 8000.0, 10000.0, 12500.0, 16000.0 })
    {
        double sum = 0.0;
        constexpr int points = 12;
        for (int i = 0; i < points; ++i)
            sum += diffusePower (centreHz * std::exp2 ((static_cast<double> (i) + 0.5) / points / 3.0 - 1.0 / 6.0));
        CAPTURE (centreHz);
        CHECK (std::abs (10.0 * std::log10 (sum / points)) < 0.5);
    }

    // Straight to the left the left ear comes 8 taps earlier and is 3 times
    // as loud: the same equaliser is on both ears.
    const auto left = indexOf (*hrtf, 90.0, 0.0);
    CHECK (correlationLag (hrtf->right (left), hrtf->left (left), 20) == 8);
    CHECK_THAT (10.0 * std::log10 (energy (hrtf->left (left)) / energy (hrtf->right (left))), WithinAbs (20.0 * std::log10 (3.0), 0.05));

    // Straight ahead both ears are the same.
    const auto front = indexOf (*hrtf, 0.0, 0.0);
    for (std::size_t t = 0; t < hrtf->taps(); ++t)
        REQUIRE_THAT (hrtf->right (front)[t], WithinAbs (hrtf->left (front)[t], 1e-12));
}

TEST_CASE ("The coherence is the band average of the two ears' coherence in a diffuse field", "[core][hrtf]")
{
    // Every equalised IR is a * c(t - tau) with the same colouring c, so the
    // coherence of the two ears is
    //   gamma(f) = sum_d w a_L a_R cos(2 pi f (tau_R - tau_L)) / sqrt(sum_d w a_L^2 sum_d w a_R^2)
    // and rho_b its mean weighted with H_b(f)^2.
    const auto measurement = makeMeasurement();
    const auto hrtf = spatial::equaliseHrtf (measurement);
    REQUIRE (hrtf.has_value());

    constexpr std::size_t fftSize = spatial::HrtfPreparation::coherenceFftSize;
    spatial::SimulationBands expected {};
    spatial::SimulationBands sum {};
    for (std::size_t k = 1; k <= fftSize / 2; ++k)
    {
        const auto frequencyHz = static_cast<double> (k) * sampleRateHz / static_cast<double> (fftSize);
        double cross = 0.0, powerLeft = 0.0, powerRight = 0.0;
        for (std::size_t d = 0; d < measurement.directions.size(); ++d)
        {
            const auto& direction = measurement.directions[d];
            const HrirDirection mirrored { -direction.azimuthDegrees, direction.elevationDegrees, direction.distanceM };
            const auto w = hrtf->solidAngle (d);
            const auto aLeft = leftAmplitude (direction, 0.5);
            const auto aRight = leftAmplitude (mirrored, 0.5);
            const auto lagTaps = static_cast<double> (leftArrivalTap (mirrored, 4.0)) - static_cast<double> (leftArrivalTap (direction, 4.0));
            cross += w * aLeft * aRight * std::cos (2.0 * std::numbers::pi * frequencyHz * lagTaps / sampleRateHz);
            powerLeft += w * aLeft * aLeft;
            powerRight += w * aRight * aRight;
        }
        const auto gamma = cross / std::sqrt (powerLeft * powerRight);
        const auto weights = spatial::lateReverbBandWeights (frequencyHz);
        for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        {
            expected[band] += weights[band] * weights[band] * gamma;
            sum[band] += weights[band] * weights[band];
        }
    }
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        CAPTURE (band, hrtf->interauralCoherence()[band]);
        CHECK_THAT (hrtf->interauralCoherence()[band], WithinAbs (std::clamp (expected[band] / sum[band], 0.0, 1.0), 2e-3));
    }
    // Low frequencies are coherent, the bands above lose it.
    CHECK (hrtf->interauralCoherence()[0] > 0.8);
    CHECK (hrtf->interauralCoherence()[3] < hrtf->interauralCoherence()[0]);

    // Without time and level differences both ears are the same everywhere.
    const auto same = spatial::equaliseHrtf (makeMeasurement (fullSphere, 0.0, 0.0));
    REQUIRE (same.has_value());
    for (const auto rho : same->interauralCoherence())
        CHECK_THAT (rho, WithinAbs (1.0, 1e-9));
}

TEST_CASE ("The nearest measured direction is the one with the largest dot product", "[core][hrtf]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement ({ { 0.0, 8 }, { 45.0, 8 }, { 90.0, 1 } }));
    REQUIRE (hrtf.has_value());
    for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
    {
        CHECK (hrtf->nearestDirection (hrtf->direction (d)) == d);
        CHECK (vectorDistance (hrtf->direction (d), spatial::hrirDirectionVector (hrtf->measuredDirection (d))) < 1e-15);
    }
    // 20 degrees to the left is nearer to 0 than to 45; 30 degrees nearer to
    // 45.
    CHECK (hrtf->nearestDirection (spatial::hrirDirectionVector ({ 20.0, 0.0, 1.0 })) == indexOf (*hrtf, 0.0, 0.0));
    CHECK (hrtf->nearestDirection (spatial::hrirDirectionVector ({ 30.0, 0.0, 1.0 })) == indexOf (*hrtf, 45.0, 0.0));
    // Below the lowest measured ring: that ring.
    CHECK (hrtf->nearestDirection (spatial::hrirDirectionVector ({ 90.0, -60.0, 1.0 })) == indexOf (*hrtf, 90.0, 0.0));
    CHECK (hrtf->measuredDirection (hrtf->nearestDirection ({ 0.0, 0.0, -1.0 })).elevationDegrees == 0.0);
    // Not normalised: only the direction counts.
    CHECK (hrtf->nearestDirection ({ 0.0, 5.0, 0.0 }) == indexOf (*hrtf, 90.0, 0.0));
}

TEST_CASE ("Resampling keeps the frequency response, the delays and the coherence", "[core][hrtf]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement());
    REQUIRE (hrtf.has_value());

    // The same rate: an exact copy.
    const auto copy = spatial::resampleHrtf (*hrtf, sampleRateHz);
    REQUIRE (copy.taps() == hrtf->taps());
    CHECK (copy.leadTaps() == 0);
    for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
    {
        CHECK (std::ranges::equal (copy.left (d), hrtf->left (d)));
        CHECK (std::ranges::equal (copy.right (d), hrtf->right (d)));
    }

    // Out-of-range rates are clamped.
    CHECK (spatial::resampleHrtf (*hrtf, 1e9).sampleRateHz() == spatial::clampSampleRate (1e9));

    const auto left = indexOf (*hrtf, 90.0, 0.0);
    const auto front = indexOf (*hrtf, 45.0, 45.0);
    // The HRIR keeps its length after time 0, ceil(1024 * new / old) taps,
    // and gets the 32 periods of the lower rate that the filter reaches
    // before it.
    for (const auto [rateHz, leadTaps, taps, highestHz] :
         { std::tuple { 96000.0, std::size_t { 64 }, std::size_t { 2048 }, 20000.0 }, std::tuple { 44100.0, std::size_t { 32 }, std::size_t { 941 }, 18000.0 },
           std::tuple { 192000.0, std::size_t { 128 }, std::size_t { 4096 }, 20000.0 }, std::tuple { 22050.0, std::size_t { 32 }, std::size_t { 471 }, 9000.0 } })
    {
        CAPTURE (rateHz);
        const auto resampled = spatial::resampleHrtf (*hrtf, rateHz);
        CHECK (resampled.sampleRateHz() == rateHz);
        CHECK (resampled.leadTaps() == leadTaps);
        CHECK (resampled.taps() == leadTaps + taps);
        CHECK (resampled.measurementSampleRateHz() == sampleRateHz);
        CHECK (resampled.removedDelayTaps() == hrtf->removedDelayTaps());
        CHECK (resampled.interauralCoherence() == hrtf->interauralCoherence());
        REQUIRE (resampled.directionCount() == hrtf->directionCount());
        for (std::size_t d = 0; d < hrtf->directionCount(); ++d)
        {
            CHECK (resampled.solidAngle (d) == hrtf->solidAngle (d));
            CHECK (resampled.measuredDirection (d).azimuthDegrees == hrtf->measuredDirection (d).azimuthDegrees);
        }

        // Up to near the lower Nyquist frequency the complex response (level
        // and phase, so also the time difference of the ears) stays.
        for (const auto index : { left, front })
            for (const auto frequencyHz : { 50.0, 300.0, 1000.0, 3000.0, 7000.0, 9000.0, 12000.0, 16000.0, 18000.0, 20000.0 })
            {
                if (frequencyHz > highestHz)
                    continue;
                CAPTURE (index, frequencyHz);
                for (const auto ear : { 0, 1 })
                {
                    const auto before = response (ear == 0 ? hrtf->left (index) : hrtf->right (index), frequencyHz, sampleRateHz);
                    const auto after = response (ear == 0 ? resampled.left (index) : resampled.right (index), frequencyHz, rateHz, resampled.leadTaps());
                    CHECK (std::abs (after - before) < 1e-4 * std::abs (before));
                }
            }
    }
}

TEST_CASE ("Each image is convolved with the HRIRs of its direction", "[core][hrtf][early]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement());
    REQUIRE (hrtf.has_value());
    const auto settings = renderSettings (sampleRateHz);

    // From the left of a listener at yaw 0 (room -x), from the front right
    // (room direction of azimuth -45 in the listener's frame) and from above.
    const std::vector<spatial::ImageSource> images { makeImage (1, 0.010, 0.5, { -1.0, 0.0, 0.0 }),
                                                     makeImage (2, 0.0137, 0.3, { std::sqrt (0.5), std::sqrt (0.5), 0.0 }),
                                                     makeImage (3, 0.0171, 0.2, { 0.0, 0.0, 1.0 }) };
    const spatial::Orientation orientation;

    // The reference: the mono FIR of every image convolved directly with the
    // HRIR pair of its nearest direction (tap leadTaps at the FIR's
    // position), times 1 / sqrt(2). At 48 kHz and with the set resampled to
    // 96 kHz.
    const auto resampled = spatial::resampleHrtf (*hrtf, 96000.0);
    for (const auto* set : { &*hrtf, &resampled })
    {
        const auto rateHz = set->sampleRateHz();
        CAPTURE (rateHz);
        const auto rateSettings = renderSettings (rateHz);
        const auto ears = spatial::renderBinauralReflections (images, rateSettings, orientation, *set);
        REQUIRE (! ears[0].empty());
        REQUIRE (! ears[1].empty());

        std::array<std::vector<double>, 2> expected;
        for (auto& channel : expected)
            channel.assign (static_cast<std::size_t> (0.5 * rateHz) + 2 * set->taps(), 0.0);
        const auto lead = static_cast<std::ptrdiff_t> (set->leadTaps());
        for (const auto& image : images)
        {
            const auto mono = spatial::renderReflections (std::span<const spatial::ImageSource> (&image, 1), rateSettings);
            const auto d = set->nearestDirection (spatial::toListenerFrame (image.arrivalDirection, orientation));
            for (std::size_t ear = 0; ear < 2; ++ear)
            {
                const auto hrir = ear == 0 ? set->left (d) : set->right (d);
                for (std::size_t n = 0; n < mono.size(); ++n)
                    for (std::size_t t = 0; t < hrir.size(); ++t)
                    {
                        const auto sample = static_cast<std::ptrdiff_t> (n + t) - lead;
                        if (sample >= 0)
                            expected[ear][static_cast<std::size_t> (sample)] += spatial::binauralChannelGain * static_cast<double> (mono[n]) * hrir[t];
                    }
            }
        }
        for (std::size_t ear = 0; ear < 2; ++ear)
        {
            CAPTURE (ear);
            for (std::size_t n = 0; n < expected[ear].size(); ++n)
                REQUIRE_THAT (n < ears[ear].size() ? static_cast<double> (ears[ear][n]) : 0.0, WithinAbs (expected[ear][n], 1e-7));
        }
    }

    // One image from the left: the left ear is louder and earlier; turned
    // round (yaw 180) the same image is on the right.
    const std::span<const spatial::ImageSource> first (images.data(), 1);
    const auto fromLeft = spatial::renderBinauralReflections (first, settings, orientation, *hrtf);
    const auto turned = spatial::renderBinauralReflections (first, settings, { 180.0, 0.0 }, *hrtf);
    const auto asDouble = [] (const std::vector<float>& samples) { return std::vector<double> (samples.begin(), samples.end()); };
    const auto leftEar = asDouble (fromLeft[0]);
    const auto rightEar = asDouble (fromLeft[1]);
    CHECK_THAT (10.0 * std::log10 (energy (leftEar) / energy (rightEar)), WithinAbs (20.0 * std::log10 (3.0), 0.05));
    CHECK (correlationLag (rightEar, leftEar, 20) == 8);
    REQUIRE (turned[0].size() == fromLeft[1].size());
    REQUIRE (turned[1].size() == fromLeft[0].size());
    for (std::size_t n = 0; n < turned[0].size(); ++n)
    {
        REQUIRE_THAT (static_cast<double> (turned[0][n]), WithinAbs (static_cast<double> (fromLeft[1][n]), 1e-7));
        REQUIRE_THAT (static_cast<double> (turned[1][n]), WithinAbs (static_cast<double> (fromLeft[0][n]), 1e-7));
    }
}

TEST_CASE ("The binaural channels follow the order range and the end of the IR", "[core][hrtf][early]")
{
    const auto hrtf = spatial::equaliseHrtf (makeMeasurement());
    REQUIRE (hrtf.has_value());
    const std::vector<spatial::ImageSource> images { makeImage (0, 0.005, 0.5, { 0.0, 1.0, 0.0 }), makeImage (1, 0.012, 0.3, { -1.0, 0.0, 0.0 }),
                                                     makeImage (2, 0.6, 0.3, { 1.0, 0.0, 0.0 }) };
    const spatial::Orientation orientation;
    auto settings = renderSettings (sampleRateHz);

    // Order 1 only: the same as rendering that image alone.
    settings.minOrder = 1;
    settings.maxOrder = 1;
    const auto firstOrder = spatial::renderBinauralReflections (images, settings, orientation, *hrtf);
    const auto alone = spatial::renderBinauralReflections (std::span<const spatial::ImageSource> (images.data() + 1, 1), renderSettings (sampleRateHz), orientation, *hrtf);
    CHECK (firstOrder == alone);

    // The image after T_ir (0.595 s after the origin) adds nothing; the IR
    // ends within T_ir.
    settings.minOrder = 0;
    settings.maxOrder = 2;
    const auto all = spatial::renderBinauralReflections (images, settings, orientation, *hrtf);
    settings.maxOrder = 1;
    CHECK (all == spatial::renderBinauralReflections (images, settings, orientation, *hrtf));
    CHECK (all[0].size() <= static_cast<std::size_t> (std::llround (0.5 * sampleRateHz)));

    // Nothing to render, or an HRTF at another sample rate: no channels.
    CHECK (spatial::renderBinauralReflections ({}, settings, orientation, *hrtf)[0].empty());
    const auto other = spatial::renderBinauralReflections (images, renderSettings (44100.0), orientation, *hrtf);
    CHECK (other[0].empty());
    CHECK (other[1].empty());
    // At 44.1 kHz with the HRTF resampled to it, there are.
    const auto resampled = spatial::resampleHrtf (*hrtf, 44100.0);
    CHECK (! spatial::renderBinauralReflections (images, renderSettings (44100.0), orientation, resampled)[0].empty());
}
