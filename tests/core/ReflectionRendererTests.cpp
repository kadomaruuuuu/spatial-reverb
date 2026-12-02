#include <spatial/AcousticMaterial.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/Medium.h>
#include <spatial/ReflectionRenderer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::ImageSource;
using spatial::ReflectionFilter;
using spatial::ReflectionFilterDesigner;
using spatial::SimulationBands;

namespace
{
SimulationBands flat (double amplitude)
{
    SimulationBands bands {};
    bands.fill (amplitude);
    return bands;
}

// The filter's response at f, with the delay of positionSamples removed:
// for an ideal filter this is the real magnitude A(f).
std::complex<double> response (const ReflectionFilter& filter, double positionSamples, double frequencyHz, double sampleRateHz)
{
    std::complex<double> sum;
    for (std::size_t k = 0; k < filter.taps.size(); ++k)
    {
        const auto t = static_cast<double> (filter.firstSample) + static_cast<double> (k) - positionSamples;
        const auto angle = -2.0 * std::numbers::pi * frequencyHz * t / sampleRateHz;
        sum += filter.taps[k] * std::complex<double> { std::cos (angle), std::sin (angle) };
    }
    return sum;
}

// sum n h[n] / sum h[n]: the group delay at 0 Hz.
double firstMoment (const ReflectionFilter& filter)
{
    auto weighted = 0.0;
    auto sum = 0.0;
    for (std::size_t k = 0; k < filter.taps.size(); ++k)
    {
        weighted += (static_cast<double> (filter.firstSample) + static_cast<double> (k)) * filter.taps[k];
        sum += filter.taps[k];
    }
    return weighted / sum;
}

double energy (const ReflectionFilter& filter)
{
    auto sum = 0.0;
    for (const auto tap : filter.taps)
        sum += tap * tap;
    return sum;
}

double decibels (double ratio)
{
    return 20.0 * std::log10 (ratio);
}

ImageSource makeImage (int order, double arrivalTimeSeconds, const SimulationBands& amplitude)
{
    ImageSource image;
    image.order = order;
    image.arrivalTimeSeconds = arrivalTimeSeconds;
    image.amplitude = amplitude;
    return image;
}

spatial::ReflectionRenderSettings renderSettings (double sampleRateHz, double originSeconds, double lengthSeconds)
{
    spatial::ReflectionRenderSettings settings;
    settings.sampleRateHz = sampleRateHz;
    settings.timeFrame = { originSeconds, lengthSeconds };
    return settings;
}
} // namespace

TEST_CASE ("The reflection FIR is about 5.33 ms long at every sample rate", "[core][early]")
{
    CHECK (spatial::reflectionFilterLength (48000.0) == 256);
    CHECK (spatial::reflectionFilterLength (96000.0) == 512);
    CHECK (spatial::reflectionFilterLength (192000.0) == 1024);
    CHECK (spatial::reflectionFilterLength (44100.0) == 236); // 235.2 rounded to an even number
    CHECK (spatial::reflectionFilterLength (8000.0) == 42);
    CHECK (spatial::reflectionFilterLength (1000.0) == 42);   // clamped to 8 kHz
    CHECK (spatial::reflectionFilterLength (1e6) == 2048);    // clamped to 384 kHz
    CHECK (spatial::reflectionFilterLength (std::numeric_limits<double>::quiet_NaN()) == 42);

    const ReflectionFilterDesigner designer (48000.0);
    CHECK (designer.filterLength() == 256);
    CHECK (designer.fftSize() == 1024);
    CHECK (ReflectionFilterDesigner (44100.0).fftSize() == 1024);
}

TEST_CASE ("A flat reflection on a whole sample is a single impulse", "[core][early]")
{
    const ReflectionFilterDesigner designer (48000.0);
    const auto filter = designer.design (flat (0.25), 1000.0);
    REQUIRE (filter.taps.size() == 256);
    CHECK (filter.firstSample == 1000 - 127);

    for (std::size_t k = 0; k < filter.taps.size(); ++k)
    {
        const auto sample = filter.firstSample + static_cast<std::ptrdiff_t> (k);
        CHECK_THAT (filter.taps[k], WithinAbs (sample == 1000 ? 0.25 : 0.0, 1e-14));
    }
}

TEST_CASE ("A flat reflection between samples keeps its level, phase and delay", "[core][early]")
{
    const ReflectionFilterDesigner designer (48000.0);
    for (const auto fraction : { 0.1, 0.25, 0.5, 0.77 })
    {
        CAPTURE (fraction);
        const auto position = 500.0 + fraction;
        const auto filter = designer.design (flat (1.0), position);

        CHECK_THAT (firstMoment (filter), WithinAbs (position, 1e-6));

        // The window costs at most 1 % of the energy (near the Nyquist
        // frequency, where a delay of half a sample must be 0).
        CHECK (energy (filter) <= 1.0 + 1e-12);
        CHECK (energy (filter) > 0.99);

        // Flat within 0.01 dB and linear in phase from 20 Hz to 20 kHz.
        for (auto f = 20.0; f <= 20000.0; f *= 1.1)
        {
            CAPTURE (f);
            const auto r = response (filter, position, f, 48000.0);
            CHECK_THAT (decibels (std::abs (r)), WithinAbs (0.0, 0.01));
            CHECK (std::abs (std::arg (r)) < 1e-3);
        }
    }
}

TEST_CASE ("Moving the arrival by 0.1 sample moves the FIR by 0.1 sample", "[core][early]")
{
    const ReflectionFilterDesigner designer (48000.0);
    const SimulationBands carpet { 0.98, 0.94, 0.86, 0.63, 0.40, 0.35, 0.35, 0.35 };
    for (const auto start : { 1000.0, 1000.3, 1000.95 })
    {
        CAPTURE (start);
        const auto a = firstMoment (designer.design (carpet, start));
        const auto b = firstMoment (designer.design (carpet, start + 0.1));
        CHECK_THAT (b - a, WithinAbs (0.1, 1e-6));
        CHECK_THAT (a, WithinAbs (start, 1e-6));
    }
}

TEST_CASE ("The FIR follows a smooth band spectrum within 0.05 dB", "[core][early]")
{
    // Air absorption over 30 m at 20 degrees Celsius and 50 %: a smooth
    // high-frequency roll-off.
    const spatial::Medium air;
    const auto factors = air.airEnergyFactors (30.0);
    SimulationBands amplitude {};
    for (std::size_t band = 0; band < amplitude.size(); ++band)
        amplitude[band] = std::sqrt (factors[band]);

    const ReflectionFilterDesigner designer (48000.0);
    const auto filter = designer.design (amplitude, 700.37);
    for (std::size_t band = 0; band < amplitude.size(); ++band)
    {
        CAPTURE (band);
        const auto r = response (filter, 700.37, spatial::exactBandFrequenciesHz[band], 48000.0);
        CHECK_THAT (decibels (std::abs (r) / amplitude[band]), WithinAbs (0.0, 0.05));
    }
}

TEST_CASE ("The FIR of one reflection on a preset material", "[core][early]")
{
    // 5.33 ms of filter cannot separate bands closer than about 190 Hz:
    // where the absorption changes a lot between 125 and 500 Hz, the low
    // bands blur together (known-limitations.md). The limits below hold for
    // one reflection on every preset at 48 kHz.
    const ReflectionFilterDesigner designer (48000.0);
    for (const auto& material : spatial::presetMaterials())
    {
        SimulationBands amplitude {};
        for (std::size_t band = 0; band < amplitude.size(); ++band)
            amplitude[band] = std::sqrt ((1.0 - material.simulationAbsorption()[band]) * (1.0 - material.scattering));

        const auto filter = designer.design (amplitude, 321.6);
        for (std::size_t band = 0; band < amplitude.size(); ++band)
        {
            CAPTURE (material.id, band);
            const auto errorDb = decibels (std::abs (response (filter, 321.6, spatial::exactBandFrequenciesHz[band], 48000.0)) / amplitude[band]);
            const auto limitDb = band <= 2 ? 1.5 : (band == 3 ? 0.5 : 0.1);
            CHECK (std::abs (errorDb) < limitDb);
        }
    }
}

TEST_CASE ("Reflections land at their arrival time after the origin", "[core][early]")
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sampleRate);
        const auto origin = 0.0137;
        const auto arrival = origin + 0.0123;
        const std::array<ImageSource, 1> images { makeImage (1, arrival, flat (0.5)) };
        const auto ir = spatial::renderReflections (images, renderSettings (sampleRate, origin, 1.0));
        REQUIRE_FALSE (ir.empty());

        auto weighted = 0.0;
        auto sum = 0.0;
        auto squares = 0.0;
        for (std::size_t n = 0; n < ir.size(); ++n)
        {
            weighted += static_cast<double> (n) * static_cast<double> (ir[n]);
            sum += static_cast<double> (ir[n]);
            squares += static_cast<double> (ir[n]) * static_cast<double> (ir[n]);
        }
        CHECK_THAT (weighted / sum, WithinAbs (0.0123 * sampleRate, 1e-3));
        CHECK_THAT (squares, WithinRel (0.25, 0.01));
        CHECK (ir.size() <= static_cast<std::size_t> (0.0123 * sampleRate) + spatial::reflectionFilterLength (sampleRate));
    }
}

TEST_CASE ("Rendering adds the reflection FIRs of the chosen orders", "[core][early]")
{
    const SimulationBands wood { 0.90, 0.92, 0.93, 0.94, 0.95, 0.94, 0.94, 0.94 };
    const std::vector<ImageSource> images { makeImage (0, 0.010, flat (0.3)), makeImage (1, 0.0102, wood),
                                            makeImage (2, 0.01035, flat (0.1)), makeImage (4, 0.02, flat (0.2)) };
    const auto settings = renderSettings (48000.0, 0.010, 0.5);
    auto early = settings;
    early.minOrder = 1;
    early.maxOrder = 3;
    const auto ir = spatial::renderReflections (images, early);

    // The sum of the FIRs of orders 1 and 2, nothing of orders 0 and 4.
    const ReflectionFilterDesigner designer (48000.0);
    std::vector<double> expected (ir.size() + 300, 0.0);
    for (const auto& image : { images[1], images[2] })
    {
        const auto filter = designer.design (image.amplitude, (image.arrivalTimeSeconds - 0.010) * 48000.0);
        for (std::size_t k = 0; k < filter.taps.size(); ++k)
        {
            const auto n = filter.firstSample + static_cast<std::ptrdiff_t> (k);
            if (n >= 0)
                expected[static_cast<std::size_t> (n)] += filter.taps[k];
        }
    }
    for (std::size_t n = 0; n < ir.size(); ++n)
        CHECK_THAT (static_cast<double> (ir[n]), WithinAbs (expected[n], 1e-7));
    CHECK (ir.size() < static_cast<std::size_t> (0.01 * 48000.0)); // order 4 at 10 ms is left out

    // The direct sound alone: order 0 at t = 0. Its taps before sample 0
    // are dropped; for a flat spectrum they are 0 anyway.
    auto direct = settings;
    direct.minOrder = 0;
    direct.maxOrder = 0;
    const auto directIr = spatial::renderReflections (images, direct);
    REQUIRE_FALSE (directIr.empty());
    CHECK_THAT (static_cast<double> (directIr[0]), WithinAbs (0.3, 1e-7));
    for (std::size_t n = 1; n < directIr.size(); ++n)
        CHECK (std::abs (directIr[n]) < 1e-7F);
}

TEST_CASE ("The end of the IR is cut at T_ir and faded out over 20 ms", "[core][early]")
{
    // T_ir = 0.1 s at 48 kHz: 4800 samples, the fade covers the last 960.
    const auto settings = renderSettings (48000.0, 0.0, 0.1);
    const auto fadeLength = 960;
    for (const auto position : { 3840, 4000, 4500, 4799 })
    {
        CAPTURE (position);
        const std::array<ImageSource, 1> images { makeImage (1, position / 48000.0, flat (1.0)) };
        const auto ir = spatial::renderReflections (images, settings);
        CHECK (ir.size() <= 4800);
        const auto i = position - (4800 - fadeLength);
        const auto gain = 0.5 * (1.0 + std::cos (std::numbers::pi * (i + 1) / fadeLength));
        const auto index = static_cast<std::size_t> (position);
        const auto value = index < ir.size() ? static_cast<double> (ir[index]) : 0.0; // the last sample fades to 0
        CHECK_THAT (value, WithinAbs (gain, 1e-7));
    }

    // Before the fade the reflection is untouched; after T_ir it is gone.
    const std::array<ImageSource, 2> images { makeImage (1, 0.05, flat (1.0)), makeImage (1, 0.11, flat (1.0)) };
    const auto ir = spatial::renderReflections (images, settings);
    REQUIRE (ir.size() > 2400);
    CHECK_THAT (static_cast<double> (ir[2400]), WithinAbs (1.0, 1e-7));
    CHECK (ir.size() < 4800 - fadeLength);
}

TEST_CASE ("Rendering nothing gives an empty IR", "[core][early]")
{
    CHECK (spatial::renderReflections ({}, renderSettings (48000.0, 0.0, 1.0)).empty());

    const std::array<ImageSource, 1> images { makeImage (1, 0.01, flat (0.0)) };
    CHECK (spatial::renderReflections (images, renderSettings (48000.0, 0.0, 1.0)).empty());

    const std::array<ImageSource, 1> late { makeImage (1, 2.0, flat (1.0)) };
    CHECK (spatial::renderReflections (late, renderSettings (48000.0, 0.0, 1.0)).empty());

    const ReflectionFilterDesigner designer (48000.0);
    CHECK (designer.design (flat (1.0), std::numeric_limits<double>::quiet_NaN()).taps.empty());
}

TEST_CASE ("The early IR of a room", "[core][early]")
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("plasterboard"));
    const spatial::SimulationScene scene { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials),
                                           { { 2.0, 3.0, 1.5 }, {} }, { { 7.0, 5.0, 1.2 }, {} }, {} };

    const auto frame = spatial::wetTimeFrame (scene, 1.0);
    spatial::ImageSourceSettings ism;
    ism.maxOrder = 3;
    ism.maxPathLengthM = frame.maxPathLengthM (scene.medium.speedOfSound());
    const auto images = spatial::computeImageSources (scene, ism);
    REQUIRE (images.size() == 63);

    spatial::ReflectionRenderSettings settings;
    settings.sampleRateHz = 48000.0;
    settings.timeFrame = frame;
    settings.minOrder = 1;
    settings.maxOrder = 3;
    const auto ir = spatial::renderReflections (images, settings);

    // The IR ends half a filter after the latest third-order reflection.
    const auto latest = images.back().arrivalTimeSeconds - frame.originSeconds;
    CHECK (ir.size() <= static_cast<std::size_t> (std::ceil (latest * 48000.0)) + 128);
    CHECK (ir.size() > static_cast<std::size_t> (latest * 48000.0));

    // Nothing before the first reflection's filter starts.
    const auto first = images[1].arrivalTimeSeconds - frame.originSeconds;
    for (std::size_t n = 0; n + 128 < static_cast<std::size_t> (first * 48000.0); ++n)
        CHECK (ir[n] == 0.0F);

    for (const auto sample : ir)
        CHECK (std::isfinite (sample));
}
