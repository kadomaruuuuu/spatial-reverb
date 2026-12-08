// Tests of the hybrid IR (HybridIrCombiner.h, CrossoverFrequencyEstimator.h,
// LF-Step 4; docs/wave-acoustics-validation.md 6 and 6.1,
// docs/hybrid-ir-design.md 5 to 7). The numbers are those of validation 6;
// 4 and 13 are measurements without a pass mark (spatial_core_bench
// "[report][hybrid]"). The tolerances were fixed before the tests were first
// run; 6.1 gives where each comes from. The tests that run the wave
// simulation use f_c = 80 Hz and f_max = 160 Hz, which keeps them short.

#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/Fft.h>
#include <spatial/HybridIrCombiner.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
using spatial::IrChannel;
using spatial::Vec3;

constexpr double hostRate = 48000.0;
constexpr double lowCrossoverHz = 80.0;
constexpr double lowMaximumHz = 160.0;

std::array<spatial::AcousticMaterial, spatial::faceCount> uniformMaterials (const spatial::AcousticMaterial& material)
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (material);
    return materials;
}

spatial::AcousticMaterial preset (const char* id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

// The same absorption in every band, no scattering: a reflection then has a
// flat reflection factor in both simulations (only for the tests).
spatial::AcousticMaterial flatMaterial (double absorption)
{
    spatial::MaterialBands bands {};
    bands.fill (absorption);
    return spatial::makeCustomMaterial ("flat", bands, 0.0);
}

spatial::SimulationScene makeScene (const spatial::RoomDimensions& size, const spatial::AcousticMaterial& material, const Vec3& source,
                                    const Vec3& listener, double yawDegrees = 0.0)
{
    spatial::SimulationScene scene { spatial::RoomModel (size, uniformMaterials (material)), {}, {}, spatial::Medium() };
    scene.source.positionM = source;
    scene.listener.positionM = listener;
    scene.listener.orientation.yawDegrees = yawDegrees;
    return scene;
}

spatial::WaveImpulseResponseSettings waveSettings (double maximumFrequencyHz, double lengthSeconds)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = maximumFrequencyHz;
    settings.lengthSeconds = lengthSeconds;
    settings.sampleRateHz = hostRate;
    return settings;
}

spatial::ImpulseResponse simulateGeometric (const spatial::SimulationScene& scene, double lengthSeconds,
                                            spatial::PlaybackMode playback = spatial::PlaybackMode::speakers)
{
    spatial::RayTracingSettings rayTracing;
    rayTracing.rayCount = 8192;
    rayTracing.seed = 1;
    rayTracing.timeFrame = spatial::wetTimeFrame (scene, lengthSeconds);
    spatial::ImpulseResponseSettings settings;
    settings.sampleRateHz = hostRate;
    settings.playback = playback;
    auto response = spatial::simulateImpulseResponse (scene, rayTracing, settings);
    REQUIRE (response.accepted);
    return response;
}

struct Pair
{
    spatial::ImpulseResponse geometric;
    spatial::WaveImpulseResponse wave;
};

Pair simulatePair (const spatial::SimulationScene& scene, double lengthSeconds, double maximumFrequencyHz = lowMaximumHz)
{
    Pair pair { simulateGeometric (scene, lengthSeconds), spatial::generateWaveImpulseResponse (scene, waveSettings (maximumFrequencyHz, lengthSeconds)) };
    REQUIRE (pair.wave.accepted);
    return pair;
}

// The scenes of tests 5 to 8 (validation 6.1).
spatial::SimulationScene smallRoomCentre()
{
    return makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.3, 1.5 }, { 3.6, 2.6, 1.5 });
}

// The listener 0.1 m from a wall.
spatial::SimulationScene smallRoomNearWall()
{
    return makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.3, 1.5 }, { 3.6, 3.9, 1.5 });
}

spatial::SimulationScene cube()
{
    return makeScene ({ 9.0, 9.0, 9.0 }, flatMaterial (0.1), { 4.2, 4.5, 4.4 }, { 4.7, 4.5, 4.4 });
}

spatial::SimulationScene largeRoom()
{
    return makeScene ({ 14.0, 14.0, 10.0 }, flatMaterial (0.1), { 5.0, 7.0, 0.8 }, { 7.0, 7.0, 0.8 });
}

std::size_t sampleCount (const spatial::ImpulseResponse& response)
{
    return spatial::irSampleCount (response.timeFrame, response.sampleRateHz);
}

// The waveform padded or cut to count samples, in double.
std::vector<double> toDouble (const std::vector<float>& waveform, std::size_t count)
{
    std::vector<double> values (count, 0.0);
    for (std::size_t n = 0; n < std::min (count, waveform.size()); ++n)
        values[n] = static_cast<double> (waveform[n]);
    return values;
}

// early + late of one channel, in double.
std::vector<double> partsSum (const spatial::ImpulseResponse& response, std::size_t channel)
{
    const auto count = sampleCount (response);
    auto sum = toDouble (response.early[channel], count);
    const auto late = toDouble (response.late[channel], count);
    for (std::size_t n = 0; n < count; ++n)
        sum[n] += late[n];
    return sum;
}

double peakOf (std::span<const double> signal)
{
    double peak = 0.0;
    for (const auto value : signal)
        peak = std::max (peak, std::abs (value));
    return peak;
}

double energyOf (std::span<const double> signal)
{
    double sum = 0.0;
    for (const auto value : signal)
        sum += value * value;
    return sum;
}

// The index of the largest magnitude within [first, last), refined by a
// parabola through the three samples around it.
double peakPosition (std::span<const double> signal, std::size_t first, std::size_t last)
{
    last = std::min (last, signal.size());
    std::size_t at = first;
    for (std::size_t n = first; n < last; ++n)
        if (std::abs (signal[n]) > std::abs (signal[at]))
            at = n;
    if (at == 0 || at + 1 >= signal.size())
        return static_cast<double> (at);
    const auto a = std::abs (signal[at - 1]);
    const auto b = std::abs (signal[at]);
    const auto c = std::abs (signal[at + 1]);
    return static_cast<double> (at) + 0.5 * (a - c) / (a - 2.0 * b + c);
}

// The zero-phase convolution of a signal with l at index i of the signal:
// sum over m in [-M, M] of l[m] signal[i - m] (indices outside count as 0).
double weightedAt (std::span<const double> signal, std::span<const double> taps, std::ptrdiff_t i)
{
    const auto half = static_cast<std::ptrdiff_t> (taps.size() / 2);
    double sum = 0.0;
    for (std::ptrdiff_t m = -half; m <= half; ++m)
    {
        const auto index = i - m;
        if (index >= 0 && index < static_cast<std::ptrdiff_t> (signal.size()))
            sum += taps[static_cast<std::size_t> (m + half)] * signal[static_cast<std::size_t> (index)];
    }
    return sum;
}

std::vector<std::complex<double>> spectrumOf (std::span<const double> signal, std::size_t size)
{
    std::vector<std::complex<double>> spectrum (size);
    for (std::size_t n = 0; n < std::min (size, signal.size()); ++n)
        spectrum[n] = signal[n];
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    fft.forward (spectrum);
    return spectrum;
}

// The linear convolution of a signal with l (test code: its own FFT size and
// placement). Result index k is signal index k - M.
std::vector<double> convolveWithWeight (std::span<const double> signal, std::span<const double> taps)
{
    const auto count = signal.size() + taps.size() - 1;
    const auto size = spatial::nextPowerOfTwo (count);
    auto a = spectrumOf (signal, size);
    const auto b = spectrumOf (taps, size);
    for (std::size_t k = 0; k < size; ++k)
        a[k] *= b[k];
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    fft.inverse (a);
    std::vector<double> result (count);
    for (std::size_t k = 0; k < count; ++k)
        result[k] = a[k].real();
    return result;
}

// (1 / F) times the sum of |X_k|^2 over the bins whose frequency (either
// sign) is within [lowerHz, upperHz]: the energy of that band by Parseval.
double bandEnergy (std::span<const std::complex<double>> spectrum, double sampleRateHz, double lowerHz, double upperHz)
{
    const auto size = spectrum.size();
    double sum = 0.0;
    for (std::size_t k = 0; k < size; ++k)
    {
        const auto bin = std::min (k, size - k);
        const auto frequency = static_cast<double> (bin) * sampleRateHz / static_cast<double> (size);
        if (frequency >= lowerHz && frequency <= upperHz)
            sum += std::norm (spectrum[k]);
    }
    return sum / static_cast<double> (size);
}

// A uniform value in [-0.5, 0.5) from the raw 32 bits of the generator (the
// same on every platform, unlike the distributions of <random>).
double uniform (std::mt19937& generator)
{
    return (static_cast<double> (generator()) + 0.5) / 4294967296.0 - 0.5;
}

// Noise that decays with the time constant, from sample first on.
std::vector<double> decayingNoise (std::mt19937& generator, std::size_t count, std::size_t first, double timeConstantSamples)
{
    std::vector<double> values (count, 0.0);
    for (std::size_t n = first; n < count; ++n)
        values[n] = uniform (generator) * std::exp (-static_cast<double> (n - first) / timeConstantSamples);
    return values;
}

std::vector<float> toFloat (std::span<const double> values)
{
    // Each value converted on purpose (MSVC warns of the implicit
    // conversion in the range constructor, C4244).
    std::vector<float> result (values.size());
    std::transform (values.begin(), values.end(), result.begin(), [] (double value) { return static_cast<float> (value); });
    return result;
}

// A mono geometric IR of count samples at hostRate (the tests give it
// signals of their own).
spatial::ImpulseResponse syntheticGeometric (std::size_t count, std::vector<float> early, std::vector<float> late)
{
    spatial::ImpulseResponse response;
    response.accepted = true;
    response.sampleRateHz = hostRate;
    response.timeFrame.originSeconds = 0.01;
    response.timeFrame.lengthSeconds = static_cast<double> (count) / hostRate;
    REQUIRE (sampleCount (response) == count);
    response.early[0] = std::move (early);
    response.late[0] = std::move (late);
    return response;
}

// The Kaiser window at x in [-1, 1]: I0(beta sqrt(1 - x^2)) / I0(beta), with
// I0 by its power series.
double kaiser (double beta, double x)
{
    const auto besselI0 = [] (double value)
    {
        double sum = 1.0;
        double term = 1.0;
        for (int k = 1; k < 200; ++k)
        {
            const auto factor = 0.5 * value / static_cast<double> (k);
            term *= factor * factor;
            sum += term;
        }
        return sum;
    };
    return besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - x * x))) / besselI0 (beta);
}

// The end fade of the IR as a gain per sample (applyIrFadeOut).
std::vector<double> fadeGains (std::size_t count)
{
    std::vector<double> gains (count, 1.0);
    spatial::applyIrFadeOut (gains, hostRate);
    return gains;
}

// The weights of the late part, the default first (owner's decisions,
// 2026-12-06). The tests of what the product must have run with both; the
// tests of the amplitude weights' own formulas pass them by name
// (wave-acoustics-validation.md 6.3).
constexpr std::array bothLateWeights { spatial::HybridLateWeight::energy, spatial::HybridLateWeight::amplitude };
static_assert (bothLateWeights[0] == spatial::defaultHybridLateWeight);

const char* nameOf (spatial::HybridLateWeight weight)
{
    return weight == spatial::HybridLateWeight::energy ? "energy" : "amplitude";
}

// The value at offset (from the centre) of symmetric taps, 0 outside.
double tapAt (std::span<const double> taps, std::ptrdiff_t offset)
{
    const auto index = offset + static_cast<std::ptrdiff_t> (taps.size() / 2);
    return index >= 0 && index < static_cast<std::ptrdiff_t> (taps.size()) ? taps[static_cast<std::size_t> (index)] : 0.0;
}

// delta - b: the taps of the late part's correction of h_geo,late with the
// energy weights.
std::vector<double> complementOf (std::vector<double> taps)
{
    for (auto& tap : taps)
        tap = -tap;
    taps[taps.size() / 2] += 1.0;
    return taps;
}
} // namespace

// ---------------------------------------------------------------------------
// The crossover weight and the window.

TEST_CASE ("Hybrid IR: test 2: the two weights add up to 1, and l is within 1e-4 of 1 and 0 outside its transition band", "[fdtd][hybrid]")
{
    for (const auto fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const auto fc : { 80.0, 125.0, 200.0, 315.0, 500.0 })
        {
            CAPTURE (fs, fc);
            const auto taps = spatial::crossoverWeightTaps (fs, fc);
            REQUIRE (taps.size() % 2 == 1);
            const auto half = taps.size() / 2;
            for (std::size_t n = 0; n < half; ++n)
                CHECK (taps[n] == taps[taps.size() - 1 - n]);
            // Kaiser's length formula: M / fs does not depend on fs.
            const auto halfSeconds = (82.0 - 7.95) / (2.285 * 2.0 * std::numbers::pi * (2.0 * std::numbers::sqrt2 - 2.0) * fc) / 2.0;
            CHECK (static_cast<double> (half) / fs >= halfSeconds);
            CHECK (static_cast<double> (half) / fs < halfSeconds + 1.0 / fs);

            // delta - l, as the combination applies it.
            auto high = taps;
            for (auto& tap : high)
                tap = -tap;
            high[half] += 1.0;

            const auto lower = spatial::crossoverTransitionLowerHz (fc);
            const auto upper = spatial::crossoverTransitionUpperHz (fc);
            const auto check = [&] (double frequency)
            {
                const auto low = spatial::crossoverWeightResponse (taps, fs, frequency);
                const auto highResponse = spatial::crossoverWeightResponse (high, fs, frequency);
                CHECK (std::abs (low + highResponse - 1.0) <= 1e-12);
                if (frequency <= lower)
                    CHECK (std::abs (low - 1.0) <= 1e-4);
                if (frequency >= upper)
                    CHECK (std::abs (low) <= 1e-4);
            };
            // The ripple is largest next to the transition band: dense there,
            // sparse up to fs / 2.
            for (int i = 0; i <= 400; ++i)
                check (lower * i / 400.0);
            for (int i = 0; i <= 400; ++i)
                check (upper + 3.0 * upper * i / 400.0);
            for (int i = 0; i <= 200; ++i)
                check (4.0 * upper + (0.5 * fs - 4.0 * upper) * i / 200.0);
            for (int i = 1; i < 100; ++i)
                check (lower + (upper - lower) * i / 100.0);
            CHECK_THAT (spatial::crossoverWeightResponse (taps, fs, fc), WithinAbs (0.5, 1e-4));
        }

    CHECK (spatial::crossoverWeightTaps (std::numeric_limits<double>::quiet_NaN(), 200.0).empty());
    CHECK (spatial::crossoverWeightTaps (48000.0, 0.0).empty());
    CHECK (spatial::crossoverWeightTaps (48000.0, -200.0).empty());
    CHECK (spatial::crossoverWeightTaps (8000.0, 3000.0).empty());
}

TEST_CASE ("Hybrid IR: test 12: the early window is 1 to 60 ms, a half cosine to 100 ms and 0 after", "[fdtd][hybrid]")
{
    CHECK (spatial::earlyWindowWeight (-1.0) == 1.0);
    CHECK (spatial::earlyWindowWeight (0.0) == 1.0);
    CHECK (spatial::earlyWindowWeight (0.06) == 1.0);
    // (0.08 - 0.06) / 0.04 rounds to just above 1/2.
    CHECK_THAT (spatial::earlyWindowWeight (0.08), WithinAbs (0.5, 1e-15));
    CHECK (spatial::earlyWindowWeight (0.1) == 0.0);
    CHECK (spatial::earlyWindowWeight (5.0) == 0.0);
    CHECK (spatial::earlyWindowWeight (std::numeric_limits<double>::quiet_NaN()) == 1.0);

    // No step: the slope of the half cosine is at most pi / 2 / 40 ms.
    const auto step = 1e-5;
    for (double t = 0.05; t < 0.11; t += step)
    {
        const auto a = spatial::earlyWindowWeight (t);
        const auto b = spatial::earlyWindowWeight (t + step);
        CHECK (b <= a);
        CHECK (a - b <= 0.5 * std::numbers::pi / 0.04 * step * (1.0 + 1e-9));
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 1 to 3: the combination of given signals.

TEST_CASE ("Hybrid IR: test 1: with the amplitude weights, the geometric IR as the low-frequency input gives the geometric IR back", "[fdtd][hybrid]")
{
    // Both inputs are 0 before t_wet = 0: the geometric IR has nothing there,
    // and the low-frequency input is given zeros. Then d = 0 and early +
    // late is the geometric IR, to the float rounding (1e-6 of its peak).
    // The amplitude weights only: with the energy weights (the default) the
    // late part does not come back within the transition band
    // (known-limitations.md 2.14).
    const auto geometric = simulateGeometric (smallRoomCentre(), 0.5);
    const auto count = sampleCount (geometric);
    spatial::HybridLowInput low;
    low.leadSamples = 1000;
    for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
    {
        const auto sum = partsSum (geometric, c);
        low.channels[c].assign (low.leadSamples, 0.0);
        low.channels[c].insert (low.channels[c].end(), sum.begin(), sum.end());
    }

    for (const auto fc : { 80.0, 200.0, 500.0 })
    {
        const auto hybrid = spatial::combineHybridImpulseResponse (geometric, low, fc, spatial::HybridLateWeight::amplitude);
        REQUIRE (hybrid.accepted());
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            CAPTURE (fc, c);
            const auto expected = partsSum (geometric, c);
            const auto actual = partsSum (hybrid.response, c);
            double largest = 0.0;
            for (std::size_t n = 0; n < count; ++n)
                largest = std::max (largest, std::abs (actual[n] - expected[n]));
            CHECK (largest <= 1e-6 * peakOf (expected));
            CHECK (hybrid.response.direct[c] == geometric.direct[c]);
        }
    }
}

TEST_CASE ("Hybrid IR: test 3: with the amplitude weights, an anti-phase pair cancels at f_c and an uncorrelated pair loses energy as calculated", "[fdtd][hybrid]")
{
    // Noise bursts within 0.15 to 0.40 s of a 0.6 s IR: l (at most 39 ms on
    // either side) keeps everything away from the cut at 0 and the end fade,
    // so the result is exactly h_geo + l * (h_wave - h_geo).
    constexpr std::size_t count = 28800;
    constexpr std::size_t first = 7200;
    constexpr std::size_t last = 19200;
    std::mt19937 generator (20261206);
    const auto burst = [&]
    {
        std::vector<double> values (count, 0.0);
        for (std::size_t n = first; n < last; ++n)
            values[n] = uniform (generator);
        return values;
    };

    SECTION ("anti-phase: h_wave = -h_geo gives (1 - 2 l) h_geo")
    {
        const auto fc = 200.0;
        const auto taps = spatial::crossoverWeightTaps (hostRate, fc);
        const auto g = toDouble (toFloat (burst()), count);
        spatial::HybridLowInput low;
        low.channels[0] = g;
        for (auto& value : low.channels[0])
            value = -value;
        const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, toFloat (g), {}), low, fc, spatial::HybridLateWeight::amplitude);
        REQUIRE (hybrid.accepted());
        const auto actual = partsSum (hybrid.response, 0);
        double largest = 0.0;
        for (std::size_t n = 0; n < count; ++n)
            largest = std::max (largest, std::abs (actual[n] - (g[n] - 2.0 * weightedAt (g, taps, static_cast<std::ptrdiff_t> (n)))));
        CHECK (largest <= 1e-6 * peakOf (g));

        // At f_c, 1 - 2 l(f_c) is about 3e-5.
        const auto at = [&] (std::span<const double> signal)
        {
            std::complex<double> sum;
            for (std::size_t n = 0; n < signal.size(); ++n)
                sum += signal[n] * std::polar (1.0, -2.0 * std::numbers::pi * fc * static_cast<double> (n) / hostRate);
            return std::abs (sum);
        };
        CAPTURE (at (actual), at (g));
        CHECK (at (actual) <= 1e-4 * at (g));
    }

    SECTION ("uncorrelated: the energy in the transition band is that of (1 - l)^2 |G|^2 + l^2 |W|^2")
    {
        // Eight pairs, summed, so that the cross terms average out (each
        // pair has about 170 independent bins in the band).
        const auto fc = 500.0;
        const auto taps = spatial::crossoverWeightTaps (hostRate, fc);
        const auto lower = spatial::crossoverTransitionLowerHz (fc);
        const auto upper = spatial::crossoverTransitionUpperHz (fc);
        const std::size_t size = 32768;
        double actualEnergy = 0.0;
        double expectedEnergy = 0.0;
        double sameEnergy = 0.0;
        for (int pair = 0; pair < 8; ++pair)
        {
            const auto g = toDouble (toFloat (burst()), count);
            spatial::HybridLowInput low;
            low.channels[0] = burst();
            const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, toFloat (g), {}), low, fc, spatial::HybridLateWeight::amplitude);
            REQUIRE (hybrid.accepted());
            const auto actual = spectrumOf (partsSum (hybrid.response, 0), size);
            const auto geometricSpectrum = spectrumOf (g, size);
            const auto waveSpectrum = spectrumOf (low.channels[0], size);
            for (std::size_t k = 0; k <= size / 2; ++k)
            {
                const auto frequency = static_cast<double> (k) * hostRate / static_cast<double> (size);
                if (frequency < lower || frequency > upper)
                    continue;
                const auto weight = spatial::crossoverWeightResponse (taps, hostRate, frequency);
                actualEnergy += std::norm (actual[k]);
                expectedEnergy += (1.0 - weight) * (1.0 - weight) * std::norm (geometricSpectrum[k]) + weight * weight * std::norm (waveSpectrum[k]);
                sameEnergy += 0.5 * (std::norm (geometricSpectrum[k]) + std::norm (waveSpectrum[k]));
            }
        }
        const auto differenceDb = 10.0 * std::log10 (actualEnergy / expectedEnergy);
        CAPTURE (differenceDb, 10.0 * std::log10 (expectedEnergy / sameEnergy));
        CHECK (std::abs (differenceDb) <= 0.5);
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 5 and 6: the spectrum before the cut.

TEST_CASE ("Hybrid IR: tests 5 and 6: with the amplitude weights, before the cut, below the transition band it is the wave IR and above it the geometric IR", "[fdtd][hybrid]")
{
    // The signals are moved later by the low-frequency input's lead plus M
    // within a longer IR, so that nothing reaches before 0 or into the end
    // fade: the result is then h_geo + l * d over its whole support. In the
    // DFT (no wrap-around), H - H_wave = (l - 1) D below the transition band
    // and H - H_geo = l D above it, both within 1e-4 |D|; checked against
    // 2e-4 of the largest |D| among the bins checked. With the energy weights
    // the time window enters the sum; tests 15 and 16 check those bands with
    // the window's leak in the bound.
    for (const auto& scene : { smallRoomCentre(), smallRoomNearWall() })
    {
        const auto pair = simulatePair (scene, 0.5);
        const auto low = spatial::makeHybridLowInput (pair.wave);
        const auto count = sampleCount (pair.geometric);
        const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
        const auto half = taps.size() / 2;
        const auto shift = low.leadSamples + half + 64;
        const auto padded = shift + count + half + static_cast<std::size_t> (spatial::irFadeOutSeconds * hostRate) + 64;

        auto geometric = syntheticGeometric (padded, {}, {});
        spatial::HybridLowInput shifted;
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto move = [&] (const std::vector<float>& waveform)
            {
                std::vector<float> values (shift, 0.0f);
                values.insert (values.end(), waveform.begin(), waveform.end());
                return values;
            };
            geometric.early[c] = move (pair.geometric.early[c]);
            geometric.late[c] = move (pair.geometric.late[c]);
            shifted.channels[c].assign (shift - low.leadSamples, 0.0);
            shifted.channels[c].insert (shifted.channels[c].end(), low.channels[c].begin(), low.channels[c].end());
        }
        const auto hybrid = spatial::combineHybridImpulseResponse (geometric, shifted, lowCrossoverHz, spatial::HybridLateWeight::amplitude);
        REQUIRE (hybrid.accepted());

        const auto size = spatial::nextPowerOfTwo (padded);
        const auto lower = spatial::crossoverTransitionLowerHz (lowCrossoverHz);
        const auto upper = spatial::crossoverTransitionUpperHz (lowCrossoverHz);
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto result = spectrumOf (partsSum (hybrid.response, c), size);
            const auto geometricSpectrum = spectrumOf (partsSum (geometric, c), size);
            const auto waveSpectrum = spectrumOf (shifted.channels[c], size);
            double lowLargest = 0.0;
            double lowDifference = 0.0;
            double highLargest = 0.0;
            double highDifference = 0.0;
            for (std::size_t k = 0; k <= size / 2; ++k)
            {
                const auto frequency = static_cast<double> (k) * hostRate / static_cast<double> (size);
                const auto d = std::abs (waveSpectrum[k] - geometricSpectrum[k]);
                if (frequency <= lower)
                {
                    lowLargest = std::max (lowLargest, d);
                    lowDifference = std::max (lowDifference, std::abs (result[k] - waveSpectrum[k]));
                }
                if (frequency >= upper)
                {
                    highLargest = std::max (highLargest, d);
                    highDifference = std::max (highDifference, std::abs (result[k] - geometricSpectrum[k]));
                }
            }
            CAPTURE (c, lowDifference / lowLargest, highDifference / highLargest);
            CHECK (lowDifference <= 2e-4 * lowLargest);
            CHECK (highDifference <= 2e-4 * highLargest);
        }
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 7 and 8: the direct sound and the time origin.

TEST_CASE ("Hybrid IR: test 7: the hybrid IR holds no direct sound", "[fdtd][hybrid]")
{
    // The 9 m cube of LF-Step 3's test 4 (walls absorbing 0.1), the source
    // and the listener 0.5 m apart: within 3 ms of t_wet = 0, early + late
    // stay below 5 % of the direct sound's peak. With both weights.
    const auto pair = simulatePair (cube(), 0.2);
    const auto window = static_cast<std::size_t> (0.003 * hostRate);
    for (const auto weight : bothLateWeights)
    {
        const auto hybrid = spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, lowCrossoverHz, weight);
        REQUIRE (hybrid.accepted());
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto direct = toDouble (hybrid.response.direct[c], hybrid.response.direct[c].size());
            const auto sum = partsSum (hybrid.response, c);
            const auto nearOrigin = peakOf (std::span<const double> (sum).first (window));
            CAPTURE (nameOf (weight), c, nearOrigin, peakOf (direct));
            CHECK (nearOrigin < 0.05 * peakOf (direct));
        }
    }
}

TEST_CASE ("Hybrid IR: test 8: the first reflection comes at the Wet time of its mirror source in both simulations and the result", "[fdtd][hybrid]")
{
    // LF-Step 3's test 5: the floor reflection comes 1.63 ms after the direct
    // sound, the next ones 29 ms later. Walls with the same absorption in
    // every band, so that the reflection's minimum-phase FIR is close to one
    // tap. The expectations come from the mirror source only: t_ref, and
    // tau_w, the time of the peak of the band weight w (W_top W_hp) of the
    // low-frequency IR. 0.15 ms as in LF-Step 3's test 5.
    const auto scene = largeRoom();
    const auto c = scene.medium.speedOfSound();
    const auto lengthSeconds = 0.1;
    const auto geometric = simulateGeometric (scene, lengthSeconds);
    const auto settings = waveSettings (lowMaximumHz, lengthSeconds);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto field = spatial::simulateWaveField (*request);
    REQUIRE (field.has_value());
    const auto wave = spatial::buildWaveImpulseResponse (scene, settings, *request, *field);
    REQUIRE (wave.accepted);

    const auto tReference = (std::sqrt (4.0 + 1.6 * 1.6) - 2.0) / c;
    const auto tolerance = 1.5e-4;

    // w at the host's rate: sample k at time k / fs - kLead (step 5).
    const spatial::WaveExcitationRemoval removal (field->excitation, field->sampleRateHz, wave.band);
    const auto w = removal.process (field->excitation, field->excitation.size() + removal.leadSamples() + removal.tailSamples());
    const auto wLead = static_cast<double> (removal.leadSamples());
    const auto wPeakSeconds = (peakPosition (w, 0, w.size()) - wLead) / field->sampleRateHz;
    const spatial::BandLimitedInterpolator interpolator;
    const auto wAt = [&] (double seconds) { return field->sampleRateHz / hostRate * interpolator.at (w, wLead + seconds * field->sampleRateHz); };
    const std::size_t kLead = static_cast<std::size_t> (std::ceil (wLead / field->sampleRateHz * hostRate)) + 8;
    const std::size_t kCount = kLead + static_cast<std::size_t> (std::ceil (static_cast<double> (w.size()) / field->sampleRateHz * hostRate));
    std::vector<double> wHost (kCount);
    for (std::size_t k = 0; k < kCount; ++k)
        wHost[k] = wAt ((static_cast<double> (k) - static_cast<double> (kLead)) / hostRate);

    const auto count = sampleCount (geometric);
    const auto window = static_cast<std::size_t> (0.005 * hostRate);

    // 1. The geometric IR: its first reflection, and its early part through w.
    REQUIRE (geometric.firstReflectionSeconds.has_value());
    CHECK_THAT (*geometric.firstReflectionSeconds, WithinRel (tReference, 1e-9));
    const auto early = toDouble (geometric.early[0], count);
    std::vector<double> earlyThroughW (window, 0.0);
    for (std::size_t n = 0; n < window; ++n)
        for (std::size_t m = 0; m < count; ++m)
        {
            const auto k = static_cast<std::ptrdiff_t> (n) - static_cast<std::ptrdiff_t> (m) + static_cast<std::ptrdiff_t> (kLead);
            if (k >= 0 && k < static_cast<std::ptrdiff_t> (kCount))
                earlyThroughW[n] += early[m] * wHost[static_cast<std::size_t> (k)];
        }
    const auto geometricPeak = peakPosition (earlyThroughW, 0, window) / hostRate;
    CAPTURE (tReference, wPeakSeconds, geometricPeak);
    CHECK_THAT (geometricPeak, WithinAbs (tReference + wPeakSeconds, tolerance));

    // 2. The low-frequency IR.
    const auto waveMono = toDouble (wave.channels[0], count);
    const auto wavePeak = peakPosition (waveMono, 0, window) / hostRate;
    CAPTURE (wavePeak);
    CHECK_THAT (wavePeak, WithinAbs (tReference + wPeakSeconds, tolerance));

    // 3. The two against each other.
    CHECK_THAT (wavePeak, WithinAbs (geometricPeak, tolerance));

    // 4. The hybrid IR in the band of l and in that of delta - l, against
    // ideal inputs through the same combination and analysis: a unit
    // impulse at t_ref (a Kaiser-windowed sinc) and w placed at t_ref. With
    // both weights.
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto bandPeaks = [&] (const spatial::ImpulseResponse& response)
    {
        const auto sum = partsSum (response, 0);
        std::vector<double> lowBand (window);
        std::vector<double> highBand (window);
        for (std::size_t n = 0; n < window; ++n)
        {
            lowBand[n] = weightedAt (sum, taps, static_cast<std::ptrdiff_t> (n));
            highBand[n] = sum[n] - lowBand[n];
        }
        return std::array<double, 2> { peakPosition (lowBand, 0, window) / hostRate, peakPosition (highBand, 0, window) / hostRate };
    };
    std::vector<double> impulse (count, 0.0);
    const auto centre = tReference * hostRate;
    for (std::size_t n = 0; n < count; ++n)
    {
        const auto x = static_cast<double> (n) - centre;
        if (std::abs (x) >= 32.0)
            continue;
        const auto ratio = x / 32.0;
        impulse[n] = (x == 0.0 ? 1.0 : std::sin (std::numbers::pi * x) / (std::numbers::pi * x)) * kaiser (8.0, ratio);
    }
    const auto lowInput = spatial::makeHybridLowInput (wave);
    spatial::HybridLowInput idealLow;
    idealLow.leadSamples = lowInput.leadSamples;
    idealLow.channels[0].resize (lowInput.leadSamples + count);
    for (std::size_t i = 0; i < idealLow.channels[0].size(); ++i)
        idealLow.channels[0][i] = wAt ((static_cast<double> (i) - static_cast<double> (lowInput.leadSamples)) / hostRate - tReference);
    auto ideal = syntheticGeometric (count, toFloat (impulse), {});
    ideal.timeFrame = geometric.timeFrame;
    for (const auto weight : bothLateWeights)
    {
        const auto hybrid = spatial::combineHybridImpulseResponse (geometric, wave, lowCrossoverHz, weight);
        REQUIRE (hybrid.accepted());
        const auto actual = bandPeaks (hybrid.response);
        const auto idealHybrid = spatial::combineHybridImpulseResponse (ideal, idealLow, lowCrossoverHz, weight);
        REQUIRE (idealHybrid.accepted());
        const auto expected = bandPeaks (idealHybrid.response);
        CAPTURE (nameOf (weight), actual[0], expected[0], actual[1], expected[1]);
        CHECK_THAT (actual[0], WithinAbs (expected[0], tolerance));
        CHECK_THAT (actual[1], WithinAbs (expected[1], tolerance));
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 9 to 12: the records, the FFT, the channels and the
// parts.

TEST_CASE ("Hybrid IR: test 9: with the amplitude weights, the energies cut and lost at the end are those of a direct convolution", "[fdtd][hybrid]")
{
    // c = l * d by the sum of the definition, for the mono channel; the
    // ratios within 1e-6. Next to a wall, something is cut in every channel.
    // The records with the energy weights: E2.
    const auto pair = simulatePair (smallRoomNearWall(), 0.2);
    const auto hybrid = spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, lowCrossoverHz, spatial::HybridLateWeight::amplitude);
    REQUIRE (hybrid.accepted());
    const auto low = spatial::makeHybridLowInput (pair.wave);
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto half = static_cast<std::ptrdiff_t> (taps.size() / 2);
    const auto count = sampleCount (pair.geometric);
    const auto lead = static_cast<std::ptrdiff_t> (low.leadSamples);
    const auto fade = fadeGains (count);

    // The geometric parts on the axis of the low-frequency input.
    const auto onLowAxis = [&] (const std::vector<float>& waveform)
    {
        std::vector<double> values (low.leadSamples, 0.0);
        const auto part = toDouble (waveform, count);
        values.insert (values.end(), part.begin(), part.end());
        return values;
    };
    const auto geometricEarly = onLowAxis (pair.geometric.early[0]);
    const auto geometricLate = onLowAxis (pair.geometric.late[0]);
    const auto& wave = low.channels[0];

    std::array<double, 3> cut {};
    std::array<double, 3> end {};
    double lowEnergy = 0.0;
    for (std::ptrdiff_t t = -lead - half; t < static_cast<std::ptrdiff_t> (count) + half; ++t)
    {
        const auto i = t + lead;
        const auto x = weightedAt (wave, taps, i);
        const auto e = weightedAt (geometricEarly, taps, i);
        const auto l = weightedAt (geometricLate, taps, i);
        const auto weight = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
        const std::array<double, 3> correction { x - e - l, weight * x - e, (1.0 - weight) * x - l };
        for (std::size_t part = 0; part < 3; ++part)
        {
            const auto square = correction[part] * correction[part];
            if (t < 0)
                cut[part] += square;
            else if (t < static_cast<std::ptrdiff_t> (count))
            {
                const auto removed = 1.0 - fade[static_cast<std::size_t> (t)];
                end[part] += removed * removed * square;
            }
            else
                end[part] += square;
        }
        if (t >= 0 && t < static_cast<std::ptrdiff_t> (count))
            lowEnergy += x * x;
    }

    // Relative 1e-6; the early part ends long before T_ir, so its loss at the
    // end is 0 by the sums and about 1e-32 from the FFT.
    const auto near = [] (double actual, double expected) { return std::abs (actual - expected) <= 1e-6 * std::abs (expected) + 1e-20; };
    CHECK (near (hybrid.lowEnergy[0], lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].sum, cut[0] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].early, cut[1] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].late, cut[2] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].sum, end[0] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].early, end[1] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].late, end[2] / lowEnergy));
    CAPTURE (hybrid.cutBeforeOrigin[0].sum, hybrid.endLoss[0].sum);

    for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
    {
        CAPTURE (c);
        CHECK (hybrid.cutBeforeOrigin[c].sum > 0.0);
        CHECK (hybrid.cutBeforeOrigin[c].early > 0.0);
        CHECK (hybrid.cutBeforeOrigin[c].late > 0.0);
        CHECK (hybrid.endLoss[c].sum > 0.0);
        CHECK (hybrid.endLoss[c].late > 0.0);
        CHECK (hybrid.lowEnergy[c] > 0.0);
    }
    CHECK (hybrid.weightHalfLengthSamples == taps.size() / 2);
    CHECK (hybrid.lowLeadSamples == low.leadSamples);
    CHECK (hybrid.crossoverHz == lowCrossoverHz);
    CHECK (hybrid.transitionLowerHz == spatial::crossoverTransitionLowerHz (lowCrossoverHz));
    CHECK (hybrid.transitionUpperHz == spatial::crossoverTransitionUpperHz (lowCrossoverHz));
}

TEST_CASE ("Hybrid IR: test 10: with the amplitude weights, impulses at the start and the end do not wrap around", "[fdtd][hybrid]")
{
    // The lead is chosen so that the FFT is exactly as long as the support of
    // the convolution (2M + lead + N): the tightest case. Impulses at the
    // first and the last sample of both inputs; beyond M from them the result
    // is below 1e-9 of its peak, and the records are those of the impulses'
    // spread (a wrap-around would move energy between the cut and the end).
    // With the energy weights (a longer FFT): E5.
    const std::size_t count = 12000;
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto half = taps.size() / 2;
    const auto size = spatial::nextPowerOfTwo (2 * half + count);
    spatial::HybridLowInput low;
    low.leadSamples = size - 2 * half - count;
    low.channels[0].assign (low.leadSamples + count, 0.0);
    low.channels[0].front() = 1.0;
    low.channels[0].back() = 1.0;
    std::vector<float> early (count, 0.0f);
    std::vector<float> late (count, 0.0f);
    early.front() = 1.0f;
    early.back() = -0.5f;
    late.back() = 0.7f;
    const auto lateValue = static_cast<double> (late.back());
    const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, early, late), low, lowCrossoverHz, spatial::HybridLateWeight::amplitude);
    REQUIRE (hybrid.accepted());

    const auto resultEarly = toDouble (hybrid.response.early[0], count);
    const auto resultLate = toDouble (hybrid.response.late[0], count);
    const auto peak = std::max (peakOf (resultEarly), peakOf (resultLate));
    double far = 0.0;
    for (std::size_t n = half + 1; n + half + 1 < count; ++n)
        far = std::max ({ far, std::abs (resultEarly[n]), std::abs (resultLate[n]) });
    CAPTURE (far, peak);
    CHECK (far <= 1e-9 * peak);

    // The spread of each impulse is l itself.
    const auto lead = static_cast<std::ptrdiff_t> (low.leadSamples);
    const auto n = static_cast<std::ptrdiff_t> (count);
    const auto tap = [&] (std::ptrdiff_t offset)
    {
        const auto index = offset + static_cast<std::ptrdiff_t> (half);
        return index >= 0 && index < static_cast<std::ptrdiff_t> (taps.size()) ? taps[static_cast<std::size_t> (index)] : 0.0;
    };
    const auto fade = fadeGains (count);
    std::array<double, 3> cut {};
    std::array<double, 3> end {};
    double lowEnergy = 0.0;
    for (std::ptrdiff_t t = -lead - static_cast<std::ptrdiff_t> (half); t < n + static_cast<std::ptrdiff_t> (half); ++t)
    {
        const auto x = tap (t + lead) + tap (t - (n - 1));
        const auto e = tap (t) - 0.5 * tap (t - (n - 1));
        const auto l = lateValue * tap (t - (n - 1));
        const auto weight = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
        const std::array<double, 3> correction { x - e - l, weight * x - e, (1.0 - weight) * x - l };
        for (std::size_t part = 0; part < 3; ++part)
        {
            const auto square = correction[part] * correction[part];
            if (t < 0)
                cut[part] += square;
            else if (t < n)
                end[part] += (1.0 - fade[static_cast<std::size_t> (t)]) * (1.0 - fade[static_cast<std::size_t> (t)]) * square;
            else
                end[part] += square;
        }
        if (t >= 0 && t < n)
            lowEnergy += x * x;
    }
    // Relative 1e-9; a ratio that is 0 by the definition (the late part
    // before 0) comes out of the FFT as about 1e-34.
    const auto near = [] (double actual, double expected) { return std::abs (actual - expected) <= 1e-9 * std::abs (expected) + 1e-20; };
    CHECK (near (hybrid.lowEnergy[0], lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].sum, cut[0] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].early, cut[1] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].late, cut[2] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].sum, end[0] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].early, end[1] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].late, end[2] / lowEnergy));
}

TEST_CASE ("Hybrid IR: test 11: the channels, the sample rate and the time frame are those of the geometric IR", "[fdtd][hybrid]")
{
    // Speakers (three channels) and headphones without an HRTF (mono only):
    // the hybrid IR has the same non-empty channels, sample rate, time frame
    // and direct sound; early and late are no longer than the IR. With both
    // weights.
    const auto scene = smallRoomCentre();
    const auto wave = spatial::generateWaveImpulseResponse (scene, waveSettings (lowMaximumHz, 0.2));
    REQUIRE (wave.accepted);
    for (const auto playback : { spatial::PlaybackMode::speakers, spatial::PlaybackMode::headphones })
    {
        const auto geometric = simulateGeometric (scene, 0.2, playback);
        for (const auto weight : bothLateWeights)
        {
            CAPTURE (nameOf (weight));
            const auto hybrid = spatial::combineHybridImpulseResponse (geometric, wave, lowCrossoverHz, weight);
            REQUIRE (hybrid.accepted());
            const auto& response = hybrid.response;
            CHECK (response.accepted);
            CHECK (response.sampleRateHz == geometric.sampleRateHz);
            CHECK (response.timeFrame.originSeconds == geometric.timeFrame.originSeconds);
            CHECK (response.timeFrame.lengthSeconds == geometric.timeFrame.lengthSeconds);
            CHECK (response.firstReflectionSeconds == geometric.firstReflectionSeconds);
            CHECK (response.imageSources.size() == geometric.imageSources.size());
            const auto count = sampleCount (geometric);
            for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
            {
                CAPTURE (static_cast<int> (playback), c);
                const auto present = ! geometric.early[c].empty() || ! geometric.late[c].empty();
                CHECK (present == (playback == spatial::PlaybackMode::speakers || c == 0));
                CHECK (! response.early[c].empty() == present);
                CHECK (! response.late[c].empty() == present);
                CHECK (response.early[c].size() <= count);
                CHECK (response.late[c].size() <= count);
                CHECK (response.direct[c] == geometric.direct[c]);
                if (! present)
                {
                    CHECK (hybrid.lowEnergy[c] == 0.0);
                    CHECK (hybrid.cutBeforeOrigin[c].sum == 0.0);
                }
            }
        }
    }
}

TEST_CASE ("Hybrid IR: test 12: with the amplitude weights, each part follows its formula and the parts add up to the hybrid IR", "[fdtd][hybrid]")
{
    // Noise for the three inputs, the low-frequency one reaching before
    // t_wet = 0: at every 7th sample,
    //   early = h_geo,early + f (w_e x_low - l * h_geo,early)
    //   late  = h_geo,late  + f (w_l x_low - l * h_geo,late)
    // by the sums of the definition, within 1e-6 of the peak; their sum is
    // h_geo + f l * d. The late part with the energy weights: E2.
    const std::size_t count = 14400;
    const std::size_t lead = 3000;
    std::mt19937 generator (7);
    const auto geometricEarly = toDouble (toFloat (decayingNoise (generator, count, 0, 2000.0)), count);
    const auto geometricLate = toDouble (toFloat (decayingNoise (generator, count, 1500, 6000.0)), count);
    spatial::HybridLowInput low;
    low.leadSamples = lead;
    low.channels[0] = decayingNoise (generator, lead + count, 0, 8000.0);
    const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, toFloat (geometricEarly), toFloat (geometricLate)), low,
                                                               lowCrossoverHz, spatial::HybridLateWeight::amplitude);
    REQUIRE (hybrid.accepted());
    const auto early = toDouble (hybrid.response.early[0], count);
    const auto late = toDouble (hybrid.response.late[0], count);
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto fade = fadeGains (count);
    const auto peak = std::max ({ peakOf (geometricEarly), peakOf (geometricLate), peakOf (low.channels[0]) });

    double earlyError = 0.0;
    double lateError = 0.0;
    double sumError = 0.0;
    for (std::size_t n = 0; n < count; n += 7)
    {
        const auto t = static_cast<std::ptrdiff_t> (n);
        const auto x = weightedAt (low.channels[0], taps, t + static_cast<std::ptrdiff_t> (lead));
        const auto e = weightedAt (geometricEarly, taps, t);
        const auto l = weightedAt (geometricLate, taps, t);
        const auto weight = spatial::earlyWindowWeight (static_cast<double> (n) / hostRate);
        const auto expectedEarly = geometricEarly[n] + fade[n] * (weight * x - e);
        const auto expectedLate = geometricLate[n] + fade[n] * ((1.0 - weight) * x - l);
        const auto expectedSum = geometricEarly[n] + geometricLate[n] + fade[n] * (x - e - l);
        earlyError = std::max (earlyError, std::abs (early[n] - expectedEarly));
        lateError = std::max (lateError, std::abs (late[n] - expectedLate));
        sumError = std::max (sumError, std::abs (early[n] + late[n] - expectedSum));
    }
    CAPTURE (earlyError / peak, lateError / peak, sumError / peak);
    CHECK (earlyError <= 1e-6 * peak);
    CHECK (lateError <= 1e-6 * peak);
    CHECK (sumError <= 1e-6 * peak);
}

// ---------------------------------------------------------------------------
// Validation 6, item 14: only the crossover changes.

TEST_CASE ("Hybrid IR: test 14: one low-frequency IR serves several crossovers, and the lowest f_max is accepted", "[fdtd][hybrid]")
{
    const auto scene = smallRoomCentre();
    const auto geometric = simulateGeometric (scene, 0.2);

    // f_max = 160 Hz fits f_c up to 160 2^(-1/3) / sqrt 2 = 89.8 Hz. The
    // combination takes the low-frequency IR as it is: it neither runs the
    // simulation again nor changes the IR.
    const auto wave = spatial::generateWaveImpulseResponse (scene, waveSettings (lowMaximumHz, 0.2));
    REQUIRE (wave.accepted);
    const auto before = wave.channels;

    // The lowest f_max for 80 Hz, sqrt(2) 2^(1/3) 80 Hz: accepted; slightly
    // below it: refused. With both weights.
    const auto lowest = spatial::minimumWaveMaximumFrequency (80.0);
    const auto exact = spatial::generateWaveImpulseResponse (scene, waveSettings (lowest, 0.2));
    REQUIRE (exact.accepted);
    const auto below = spatial::generateWaveImpulseResponse (scene, waveSettings (lowest * (1.0 - 1e-6), 0.2));
    REQUIRE (below.accepted);
    for (const auto weight : bothLateWeights)
    {
        CAPTURE (nameOf (weight));
        const auto first = spatial::combineHybridImpulseResponse (geometric, wave, 80.0, weight);
        const auto second = spatial::combineHybridImpulseResponse (geometric, wave, 89.0, weight);
        REQUIRE (first.accepted());
        REQUIRE (second.accepted());
        CHECK (first.response.late[0] != second.response.late[0]);
        CHECK (wave.channels == before);
        CHECK (spatial::combineHybridImpulseResponse (geometric, wave, 90.0, weight).status == spatial::HybridIrStatus::crossoverAboveWaveBand);
        CHECK (spatial::combineHybridImpulseResponse (geometric, exact, 80.0, weight).accepted());
        CHECK (spatial::combineHybridImpulseResponse (geometric, below, 80.0, weight).status == spatial::HybridIrStatus::crossoverAboveWaveBand);
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 15 and 16 (6.1): the final output, after the cut and
// the end fade.

TEST_CASE ("Hybrid IR: tests 15 and 16: the final output stays within its bound and its mid and high bands are those of the geometric IR",
           "[fdtd][hybrid]")
{
    // 15: with c = l * d over its whole support (here by the test's own FFT
    // convolution), the final output is h_geo + f c on [0, T_ir). Above the
    // transition band (DFT bins without wrap-around) its difference from
    // h_geo has at most the energy (1e-4 |d| + sqrt(E_cut + E_tail +
    // E_fade))^2; below it, its difference from the low-frequency input
    // (with its part before 0) has the same bound. Each part: the bound of
    // its own difference, with |h_geo,part| for |d| and the energy of w x_low
    // in the band (the window's leak) added. Checked as
    // sqrt(lhs) <= sqrt(1.01 rhs) + sqrt(N) peak 2^-24 (the float rounding).
    // 16: 1/3-octave bands whose lower edge is at least 2 f_c within 0.1 dB
    // of the geometric IR, for the sum and the late part; for the early part
    // from 4 f_c. Changed after the first run, and not passed under the
    // original condition (validation 6.1; the owner accepted the change on
    // 2026-12-06 and keeps the failure as a limitation): from 2 f_c the early part differed by up to
    // 0.20 dB in the 198 Hz band, in 3 of the 12 scene-channel pairs, while
    // the early part before the cut and the end handling stayed within
    // 0.001 dB. The original condition is reported by the benchmark
    // ("Hybrid IR test 16 original condition report",
    // wave-acoustics-benchmark.md 9.7).
    // Both with both weights (owner's decisions, 2026-12-06; validation 6.3).
    // With the energy weights the late correction is w_l (a * h_wave) -
    // (delta - b) * h_geo,late: in the late part's bound a takes l's place in
    // the window's leak and delta - b that of l (both within 1e-4 of 0
    // outside the transition band, E1). The windows no longer drop out of the
    // sum: the sum's bounds take 1e-4 (|h_geo,early| + |h_geo,late|) for
    // 1e-4 |d| and add the window's leak, the energy of w_e (l * h_wave) +
    // w_l (a * h_wave) above the transition band and of the same minus
    // h_wave below it. The factor, the rounding term and the thresholds of
    // 16 are the same; decided before the first run.
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto half = taps.size() / 2;
    const auto energyWeights = spatial::crossoverEnergyWeightTaps (hostRate, lowCrossoverHz);
    const auto highComplement = complementOf (energyWeights.high);
    const auto lower = spatial::crossoverTransitionLowerHz (lowCrossoverHz);
    const auto upper = spatial::crossoverTransitionUpperHz (lowCrossoverHz);
    const auto rounding = std::ldexp (1.0, -24);
    for (const auto& scene : { smallRoomCentre(), smallRoomNearWall(), cube(), largeRoom() })
    {
        const auto pair = simulatePair (scene, 0.3);
        const auto low = spatial::makeHybridLowInput (pair.wave);
        const auto count = sampleCount (pair.geometric);
        const auto lead = low.leadSamples;
        const auto fade = fadeGains (count);
        for (const auto lateWeight : bothLateWeights)
        {
            const auto energy = lateWeight == spatial::HybridLateWeight::energy;
            const auto hybrid = spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, lowCrossoverHz, lateWeight);
            REQUIRE (hybrid.accepted());
            // Index k of the full axis is t_wet = k - R - lead, R the longest
            // half length (M, or H of a and b).
            const auto reach = energy ? energyWeights.low.size() / 2 : half;
            const auto full = lead + count + 2 * reach;
            const auto size = spatial::nextPowerOfTwo (full);
            const auto origin = reach + lead;

            for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
            {
                CAPTURE (nameOf (lateWeight), scene.room.dimensions().widthM, scene.listener.positionM.y, c);
                const auto geometricEarly = toDouble (pair.geometric.early[c], count);
                const auto geometricLate = toDouble (pair.geometric.late[c], count);
                const auto finalEarly = toDouble (hybrid.response.early[c], count);
                const auto finalLate = toDouble (hybrid.response.late[c], count);

                // The inputs on the axis of the low-frequency input, and their
                // convolutions with l (result index k: input index k - M) and
                // with a and delta - b (k - H).
                std::vector<double> d (lead + count, 0.0);
                std::vector<double> earlyInput (lead + count, 0.0);
                std::vector<double> lateInput (lead + count, 0.0);
                for (std::size_t i = 0; i < lead + count; ++i)
                {
                    const auto wave = i < low.channels[c].size() ? low.channels[c][i] : 0.0;
                    earlyInput[i] = i >= lead ? geometricEarly[i - lead] : 0.0;
                    lateInput[i] = i >= lead ? geometricLate[i - lead] : 0.0;
                    d[i] = wave - earlyInput[i] - lateInput[i];
                }
                const auto x = convolveWithWeight (low.channels[c], taps);
                const auto e = convolveWithWeight (earlyInput, taps);
                // The late part's: l * h_geo,late and l * h_wave, or
                // (delta - b) * h_geo,late and a * h_wave.
                const auto l = convolveWithWeight (lateInput, energy ? std::span<const double> (highComplement) : std::span<const double> (taps));
                const auto xLate = energy ? convolveWithWeight (low.channels[c], energyWeights.low) : x;
                const auto at = [] (const std::vector<double>& v, std::size_t k) { return k < v.size() ? v[k] : 0.0; };
                const auto shift = reach - half;
                const auto atShifted = [&] (const std::vector<double>& v, std::size_t k) { return k >= shift ? at (v, k - shift) : 0.0; };

                // c of the sum and of each part, and their energies outside
                // [0, T_ir) and removed by the fade.
                std::array<double, 3> lost {};
                std::vector<double> windowedEarly (full, 0.0);
                std::vector<double> windowedLate (full, 0.0);
                for (std::size_t k = 0; k < full; ++k)
                {
                    const auto t = static_cast<std::ptrdiff_t> (k) - static_cast<std::ptrdiff_t> (origin);
                    const auto window = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
                    windowedEarly[k] = window * atShifted (x, k);
                    windowedLate[k] = (1.0 - window) * (energy ? at (xLate, k) : atShifted (x, k));
                    const auto correctionEarly = windowedEarly[k] - atShifted (e, k);
                    const auto correctionLate = windowedLate[k] - (energy ? at (l, k) : atShifted (l, k));
                    const std::array<double, 3> correction { energy ? correctionEarly + correctionLate
                                                                    : atShifted (x, k) - atShifted (e, k) - atShifted (l, k),
                                                             correctionEarly, correctionLate };
                    for (std::size_t part = 0; part < 3; ++part)
                    {
                        auto value = correction[part];
                        if (t >= 0 && t < static_cast<std::ptrdiff_t> (count))
                            value *= 1.0 - fade[static_cast<std::size_t> (t)];
                        lost[part] += value * value;
                    }
                }

                // The final differences on the full axis.
                std::vector<double> sumDifference (full, 0.0);
                std::vector<double> earlyDifference (full, 0.0);
                std::vector<double> lateDifference (full, 0.0);
                std::vector<double> waveDifference (full, 0.0);
                for (std::size_t n = 0; n < count; ++n)
                {
                    sumDifference[origin + n] = finalEarly[n] + finalLate[n] - geometricEarly[n] - geometricLate[n];
                    earlyDifference[origin + n] = finalEarly[n] - geometricEarly[n];
                    lateDifference[origin + n] = finalLate[n] - geometricLate[n];
                    waveDifference[origin + n] = finalEarly[n] + finalLate[n];
                }
                for (std::size_t i = 0; i < low.channels[c].size() && i < lead + count; ++i)
                    waveDifference[reach + i] -= low.channels[c][i];

                const auto peak = peakOf (finalEarly) + peakOf (finalLate);
                const auto roundingTerm = std::sqrt (static_cast<double> (count)) * peak * rounding;
                const auto bound = [&] (double stopBand, double leak, double lostEnergy)
                { return std::sqrt (1.01) * (stopBand + leak + std::sqrt (lostEnergy)) + roundingTerm; };
                const auto high = [&] (const std::vector<double>& v) { return std::sqrt (bandEnergy (spectrumOf (v, size), hostRate, upper, hostRate)); };
                const auto below = [&] (const std::vector<double>& v) { return std::sqrt (bandEnergy (spectrumOf (v, size), hostRate, 0.0, lower)); };

                // The sum's bounds above and below the transition band.
                auto sumBound = bound (1e-4 * std::sqrt (energyOf (d)), 0.0, lost[0]);
                auto belowBound = sumBound;
                if (energy)
                {
                    std::vector<double> windowedSum (full, 0.0);
                    std::vector<double> belowLeak (full, 0.0);
                    for (std::size_t k = 0; k < full; ++k)
                    {
                        windowedSum[k] = windowedEarly[k] + windowedLate[k];
                        belowLeak[k] = windowedSum[k] - (k >= reach ? at (low.channels[c], k - reach) : 0.0);
                    }
                    const auto stopBand = 1e-4 * (std::sqrt (energyOf (geometricEarly)) + std::sqrt (energyOf (geometricLate)));
                    sumBound = bound (stopBand, high (windowedSum), lost[0]);
                    belowBound = bound (stopBand, below (belowLeak), lost[0]);
                }
                CAPTURE (high (sumDifference), sumBound);
                CHECK (high (sumDifference) <= sumBound);
                const auto lowBand = below (waveDifference);
                CAPTURE (lowBand, belowBound);
                CHECK (lowBand <= belowBound);

                const auto earlyBound = bound (1e-4 * std::sqrt (energyOf (geometricEarly)), high (windowedEarly), lost[1]);
                const auto lateBound = bound (1e-4 * std::sqrt (energyOf (geometricLate)), high (windowedLate), lost[2]);
                CAPTURE (high (earlyDifference), earlyBound, high (lateDifference), lateBound);
                CHECK (high (earlyDifference) <= earlyBound);
                CHECK (high (lateDifference) <= lateBound);

                // 16.
                const auto levels = [&] (const std::vector<double>& a, const std::vector<double>& b)
                {
                    std::vector<float> waveform (count);
                    for (std::size_t n = 0; n < count; ++n)
                        waveform[n] = static_cast<float> (a[n] + b[n]);
                    std::vector<double> frequencies;
                    std::vector<double> dB;
                    spatial::thirdOctaveSpectrum (waveform, hostRate, frequencies, dB);
                    return std::pair { frequencies, dB };
                };
                const std::vector<double> zeros (count, 0.0);
                const std::array<std::pair<std::vector<double>, std::vector<double>>, 3> results { levels (finalEarly, finalLate), levels (finalEarly, zeros),
                                                                                                   levels (finalLate, zeros) };
                const std::array<std::pair<std::vector<double>, std::vector<double>>, 3> references {
                    levels (geometricEarly, geometricLate), levels (geometricEarly, zeros), levels (geometricLate, zeros)
                };
                for (std::size_t part = 0; part < 3; ++part)
                {
                    const auto& [frequencies, result] = results[part];
                    const auto& reference = references[part].second;
                    REQUIRE (result.size() == reference.size());
                    double largest = 0.0;
                    double largestAtHz = 0.0;
                    const auto lowestEdge = (part == 1 ? 4.0 : 2.0) * lowCrossoverHz;
                    for (std::size_t band = 0; band < frequencies.size(); ++band)
                        if (frequencies[band] * std::pow (2.0, -1.0 / 6.0) >= lowestEdge && std::abs (result[band] - reference[band]) > largest)
                        {
                            largest = std::abs (result[band] - reference[band]);
                            largestAtHz = frequencies[band];
                        }
                    CAPTURE (part, largest, largestAtHz);
                    CHECK (largest <= 0.1);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Validation 6, items 17 to 19: the low-frequency IR before time 0.

TEST_CASE ("Hybrid IR: test 17: the low-frequency IR is still made by LF-Step 3's formula, to the bit", "[fdtd][hybrid]")
{
    // Step 5 and 6 of LF-Step 3 written out here: the IR, the samples of
    // waveSamplesAtHostRate from 0 and the low-frequency input from 0 are
    // all these values, to the bit; before -P the samples are 0.
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.3, 1.5 }, { 3.6, 2.6, 1.5 }, 30.0);
    auto settings = waveSettings (200.0, 0.3);
    settings.sampleRateHz = 44100.0;
    const auto wave = spatial::generateWaveImpulseResponse (scene, settings);
    REQUIRE (wave.accepted);
    const auto count = spatial::irSampleCount (wave.timeFrame, wave.sampleRateHz);
    const auto low = spatial::makeHybridLowInput (wave);
    const spatial::BandLimitedInterpolator interpolator;
    const auto fs = wave.internalSampleRateHz;
    const auto rateScale = fs / wave.sampleRateHz;
    const auto lead = static_cast<double> (wave.internalLeadSamples);
    for (const auto channel : spatial::allIrChannels)
    {
        const auto c = spatial::channelIndex (channel);
        CAPTURE (c);
        const auto& processed = wave.internalSignals[c];
        std::vector<double> ir (count);
        for (std::size_t j = 0; j < count; ++j)
            ir[j] = rateScale * interpolator.at (processed, lead + (static_cast<double> (j) / wave.sampleRateHz + wave.timeFrame.originSeconds) * fs);
        const auto unfaded = ir;
        spatial::applyIrFadeOut (ir, wave.sampleRateHz);
        CHECK (spatial::toTrimmedFloat (ir) == wave.channels[c]);
        CHECK (spatial::waveSamplesAtHostRate (wave, channel, 0, count) == unfaded);
        REQUIRE (low.channels[c].size() == low.leadSamples + count);
        CHECK (std::equal (ir.begin(), ir.end(), low.channels[c].begin() + static_cast<std::ptrdiff_t> (low.leadSamples)));

        const auto before = spatial::waveSamplesAtHostRate (wave, channel, -static_cast<std::ptrdiff_t> (low.leadSamples) - 20, 20);
        CHECK (std::all_of (before.begin(), before.end(), [] (double value) { return value == 0.0; }));
        const auto reached = spatial::waveSamplesAtHostRate (wave, channel, -static_cast<std::ptrdiff_t> (low.leadSamples), low.leadSamples);
        CHECK (std::equal (reached.begin(), reached.end(), low.channels[c].begin()));
    }

    CHECK (spatial::wavePreOriginSamples (spatial::WaveImpulseResponse {}) == 0);
    CHECK (spatial::waveSamplesAtHostRate (spatial::WaveImpulseResponse {}, IrChannel::mono, 0, 10).empty());
    const auto empty = spatial::makeHybridLowInput (spatial::WaveImpulseResponse {});
    CHECK (empty.leadSamples == 0);
    CHECK (empty.channels[0].empty());
}

TEST_CASE ("Hybrid IR: test 18: with the amplitude weights, the part of the low-frequency IR before time 0 enters as l * h_wave", "[fdtd][hybrid]")
{
    // The geometric input is the low-frequency input's part from 0 (made
    // float-exact in both), so d is its part before 0 alone: early + late -
    // h_geo is then l * (h_wave before 0) on [0, T_ir), by the sum of the
    // definition, within 1e-6 of the peak. Near the corner, where the first
    // reflections come early and the part before 0 is large. (With the energy
    // weights the late part takes h_wave through a, not l: the sum is not this
    // formula; the part before 0 enters the early part alike.)
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 0.1, 0.1, 1.5 }, { 3.6, 3.9, 0.15 }, -60.0);
    const auto wave = spatial::generateWaveImpulseResponse (scene, waveSettings (lowMaximumHz, 0.3));
    REQUIRE (wave.accepted);
    auto low = spatial::makeHybridLowInput (wave);
    const auto count = spatial::irSampleCount (wave.timeFrame, wave.sampleRateHz);
    const auto lead = low.leadSamples;
    auto geometric = syntheticGeometric (count, {}, {});
    geometric.timeFrame = wave.timeFrame;
    for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
    {
        std::vector<float> part (count);
        for (std::size_t n = 0; n < count; ++n)
        {
            part[n] = static_cast<float> (low.channels[c][lead + n]);
            low.channels[c][lead + n] = static_cast<double> (part[n]);
        }
        geometric.early[c] = part;
    }
    const auto hybrid = spatial::combineHybridImpulseResponse (geometric, low, lowCrossoverHz, spatial::HybridLateWeight::amplitude);
    REQUIRE (hybrid.accepted());
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto half = taps.size() / 2;
    for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
    {
        CAPTURE (c);
        const std::vector<double> before (low.channels[c].begin(), low.channels[c].begin() + static_cast<std::ptrdiff_t> (lead));
        const auto input = toDouble (geometric.early[c], count);
        const auto result = partsSum (hybrid.response, c);
        const auto peak = peakOf (input);
        double largest = 0.0;
        double spread = 0.0;
        for (std::size_t n = 0; n < count; ++n)
        {
            const auto expected = n <= half ? weightedAt (before, taps, static_cast<std::ptrdiff_t> (n + lead)) : 0.0;
            spread = std::max (spread, std::abs (expected));
            largest = std::max (largest, std::abs (result[n] - input[n] - expected));
        }
        CAPTURE (spread / peak, largest / peak);
        CHECK (spread > 1e-3 * peak);
        CHECK (largest <= 1e-6 * peak);
    }
}

TEST_CASE ("Hybrid IR: test 19: the internal series holds next to nothing before W_top's half length and the interpolation's width",
           "[fdtd][hybrid]")
{
    // From the start of the series to t_wet = -(M_top + Q) / fs, at most
    // 1e-4 of the series' peak: what wavePreOriginSamples treats as the
    // part of the IR before 0 that matters is all there is.
    for (const auto& scene : { smallRoomNearWall(), cube() })
    {
        const auto wave = spatial::generateWaveImpulseResponse (scene, waveSettings (lowMaximumHz, 0.2));
        REQUIRE (wave.accepted);
        const auto fs = wave.internalSampleRateHz;
        const auto topHalf = spatial::waveTopWeightTaps (fs, wave.band.upperHz).size() / 2;
        const auto limit = static_cast<double> (wave.internalLeadSamples) + wave.timeFrame.originSeconds * fs - static_cast<double> (topHalf)
                         - static_cast<double> (spatial::BandLimitedInterpolator::defaultHalfWidth);
        REQUIRE (limit > 10.0);
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto& series = wave.internalSignals[c];
            double early = 0.0;
            for (std::size_t i = 0; static_cast<double> (i) < limit; ++i)
                early = std::max (early, std::abs (series[i]));
            CAPTURE (c, early / peakOf (series));
            CHECK (early <= 1e-4 * peakOf (series));
        }
    }
}

// ---------------------------------------------------------------------------
// The mark for a large cut (owner's decision, 2026-12-06).

TEST_CASE ("Hybrid IR: the cut mark is set when the largest cut of the sum over the channels is above 1 percent", "[fdtd][hybrid]")
{
    spatial::HybridImpulseResponse records;
    records.status = spatial::HybridIrStatus::combined;
    records.cutBeforeOrigin[0].sum = 0.005;
    records.cutBeforeOrigin[1].sum = 0.0101;
    records.cutBeforeOrigin[2].early = 0.5; // the parts do not count
    CHECK (spatial::largestCutBeforeOrigin (records) == 0.0101);
    CHECK (spatial::hybridCutIsMarked (records));
    for (auto& ratios : records.cutBeforeOrigin)
        ratios = { 0.01, 0.0, 0.0 };
    CHECK (spatial::largestCutBeforeOrigin (records) == 0.01);
    CHECK_FALSE (spatial::hybridCutIsMarked (records)); // above, not at
    records.cutBeforeOrigin[2].sum = 0.02;
    CHECK (spatial::hybridCutIsMarked (records));
    records.status = spatial::HybridIrStatus::waveNotAccepted;
    CHECK (spatial::largestCutBeforeOrigin (records) == 0.0);
    CHECK_FALSE (spatial::hybridCutIsMarked (records));

    // A low-frequency impulse at t_wet = 0 spreads half of l before 0; one
    // 0.1 s later (beyond M = 39 ms) spreads nothing there. With both
    // weights (the late window is 0 before 60 ms, so the energy weights
    // reach before 0 no further).
    const std::size_t count = 12000;
    const auto lead = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz).size();
    for (const auto weight : bothLateWeights)
        for (const auto [at, marked] : { std::pair { std::size_t { 0 }, true }, std::pair { std::size_t { 4800 }, false } })
        {
            spatial::HybridLowInput low;
            low.leadSamples = lead;
            low.channels[0].assign (lead + count, 0.0);
            low.channels[0][lead + at] = 1.0;
            const auto hybrid = spatial::combineHybridImpulseResponse (
                syntheticGeometric (count, std::vector<float> (count, 0.0f), std::vector<float> (count, 0.0f)), low, lowCrossoverHz, weight);
            REQUIRE (hybrid.accepted());
            CAPTURE (nameOf (weight), at, hybrid.cutBeforeOrigin[0].sum);
            CHECK (spatial::largestCutBeforeOrigin (hybrid) == hybrid.cutBeforeOrigin[0].sum);
            CHECK (spatial::hybridCutIsMarked (hybrid) == marked);
        }
}

// ---------------------------------------------------------------------------
// The late part complementary in energy, to compare (owner's decision,
// 2026-12-06; hybrid-ir-design.md 5.8, validation 6.2). Tolerances decided
// before the first run.

namespace
{
// The response of symmetric taps on an FFT grid of the given size (real).
std::vector<double> gridResponse (std::span<const double> taps, std::size_t size)
{
    const auto half = taps.size() / 2;
    std::vector<std::complex<double>> buffer (size);
    for (std::size_t k = 0; k <= half; ++k)
        buffer[k] = taps[half + k];
    for (std::size_t k = 1; k <= half; ++k)
        buffer[size - k] = taps[half - k];
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    fft.forward (buffer);
    std::vector<double> response (size);
    for (std::size_t k = 0; k < size; ++k)
        response[k] = buffer[k].real();
    return response;
}
} // namespace

TEST_CASE ("Hybrid IR: E1: the energy weights are symmetric, within 1e-4 of the ideal a and b, and of 1 and 0 outside the transition band",
           "[fdtd][hybrid]")
{
    std::vector<std::pair<double, double>> cases;
    for (const auto fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const auto fc : { 80.0, 500.0 })
            cases.emplace_back (fs, fc);
    for (const auto fc : { 125.0, 200.0, 315.0 })
        cases.emplace_back (48000.0, fc);
    for (const auto& [fs, fc] : cases)
    {
        CAPTURE (fs, fc);
        const auto taps = spatial::crossoverWeightTaps (fs, fc);
        const auto weights = spatial::crossoverEnergyWeightTaps (fs, fc);
        const auto half = taps.size() / 2;
        const auto energyHalf = 3 * half;
        REQUIRE (weights.low.size() == 2 * energyHalf + 1);
        REQUIRE (weights.high.size() == 2 * energyHalf + 1);
        for (std::size_t n = 0; n < energyHalf; ++n)
        {
            CHECK (weights.low[n] == weights.low[weights.low.size() - 1 - n]);
            CHECK (weights.high[n] == weights.high[weights.high.size() - 1 - n]);
        }

        const auto lower = spatial::crossoverTransitionLowerHz (fc);
        const auto upper = spatial::crossoverTransitionUpperHz (fc);
        double ideal = 0.0;
        double outside = 0.0;
        double energy = 0.0;
        const auto check = [&] (double frequency, double l, double a, double b)
        {
            const auto s = std::sqrt (l * l + (1.0 - l) * (1.0 - l));
            ideal = std::max ({ ideal, std::abs (a - l / s), std::abs (b - (1.0 - l) / s) });
            if (frequency <= lower)
                outside = std::max ({ outside, std::abs (a - 1.0), std::abs (b) });
            if (frequency >= upper)
                outside = std::max ({ outside, std::abs (a), std::abs (b - 1.0) });
            energy = std::max (energy, std::abs (a * a + b * b - 1.0));
        };
        // Every point of a grid with a spacing of at most fs / (8 (2H + 1)).
        const auto size = spatial::nextPowerOfTwo (8 * weights.low.size());
        const auto l = gridResponse (taps, size);
        const auto a = gridResponse (weights.low, size);
        const auto b = gridResponse (weights.high, size);
        for (std::size_t k = 0; k <= size / 2; ++k)
            check (fs * static_cast<double> (k) / static_cast<double> (size), l[k], a[k], b[k]);
        for (const auto frequency : { lower, fc, upper })
            check (frequency, spatial::crossoverWeightResponse (taps, fs, frequency), spatial::crossoverWeightResponse (weights.low, fs, frequency),
                   spatial::crossoverWeightResponse (weights.high, fs, frequency));
        CAPTURE (ideal, outside, energy);
        CHECK (ideal <= 1e-4);
        CHECK (outside <= 1e-4);
        CHECK (energy <= 3e-4);
    }
}

TEST_CASE ("Hybrid IR: E2: with the energy weights the late part follows its formula and the early part is unchanged", "[fdtd][hybrid]")
{
    // Noise for the three inputs, the low-frequency one reaching before
    // t_wet = 0; f_c = 200 Hz, 0.3 s. At every 7th sample
    //   late = h_geo,late + f (w_l (a * h_wave) - (delta - b) * h_geo,late)
    // by the sums of the definition within 1e-6 of the peak (as test 12);
    // the records of the late part and of the sum as test 9 (relative 1e-6).
    constexpr double crossoverHz = 200.0;
    const std::size_t count = 14400;
    const std::size_t lead = 3000;
    std::mt19937 generator (11);
    const auto geometricEarly = toDouble (toFloat (decayingNoise (generator, count, 0, 2000.0)), count);
    const auto geometricLate = toDouble (toFloat (decayingNoise (generator, count, 1500, 6000.0)), count);
    spatial::HybridLowInput low;
    low.leadSamples = lead;
    low.channels[0] = decayingNoise (generator, lead + count, 0, 8000.0);
    const auto geometric = syntheticGeometric (count, toFloat (geometricEarly), toFloat (geometricLate));
    const auto amplitude = spatial::combineHybridImpulseResponse (geometric, low, crossoverHz, spatial::HybridLateWeight::amplitude);
    const auto hybrid = spatial::combineHybridImpulseResponse (geometric, low, crossoverHz, spatial::HybridLateWeight::energy);
    REQUIRE (amplitude.accepted());
    REQUIRE (hybrid.accepted());
    CHECK (hybrid.lateWeight == spatial::HybridLateWeight::energy);
    CHECK (amplitude.lateWeight == spatial::HybridLateWeight::amplitude);

    // The early part does not change. Its records sum the longer support of
    // a and b (3 M), whose extra terms are FFT rounding (about 1e-17): within
    // 1e-12 relative (changed after the first run, validation 6.2).
    CHECK (hybrid.response.early[0] == amplitude.response.early[0]);
    CHECK_THAT (hybrid.cutBeforeOrigin[0].early, WithinRel (amplitude.cutBeforeOrigin[0].early, 1e-12));
    CHECK_THAT (hybrid.endLoss[0].early, WithinRel (amplitude.endLoss[0].early, 1e-12));
    // The energy of x_low differed in the last digit on macOS (ARM, Apple
    // Clang): the same rounding, within 1e-12 relative (owner's decision,
    // 2026-12-07, validation 6.2).
    CHECK_THAT (hybrid.lowEnergy[0], WithinRel (amplitude.lowEnergy[0], 1e-12));

    const auto taps = spatial::crossoverWeightTaps (hostRate, crossoverHz);
    const auto weights = spatial::crossoverEnergyWeightTaps (hostRate, crossoverHz);
    auto highComplement = weights.high;
    for (auto& tap : highComplement)
        tap = -tap;
    highComplement[highComplement.size() / 2] += 1.0;
    const auto energyHalf = static_cast<std::ptrdiff_t> (weights.low.size() / 2);
    CHECK (hybrid.lateWeightHalfLengthSamples == weights.low.size() / 2);
    CHECK (amplitude.lateWeightHalfLengthSamples == taps.size() / 2);

    const auto late = toDouble (hybrid.response.late[0], count);
    const auto fade = fadeGains (count);
    const auto peak = std::max ({ peakOf (geometricEarly), peakOf (geometricLate), peakOf (low.channels[0]) });
    double lateError = 0.0;
    for (std::size_t n = 0; n < count; n += 7)
    {
        const auto t = static_cast<std::ptrdiff_t> (n);
        const auto x = weightedAt (low.channels[0], weights.low, t + static_cast<std::ptrdiff_t> (lead));
        const auto g = weightedAt (geometricLate, highComplement, t);
        const auto weight = spatial::earlyWindowWeight (static_cast<double> (n) / hostRate);
        lateError = std::max (lateError, std::abs (late[n] - (geometricLate[n] + fade[n] * ((1.0 - weight) * x - g))));
    }
    CAPTURE (lateError / peak);
    CHECK (lateError <= 1e-6 * peak);

    // The records by the sums of the definition, over the whole support.
    std::vector<double> earlyOnLowAxis (lead, 0.0);
    earlyOnLowAxis.insert (earlyOnLowAxis.end(), geometricEarly.begin(), geometricEarly.end());
    std::vector<double> lateOnLowAxis (lead, 0.0);
    lateOnLowAxis.insert (lateOnLowAxis.end(), geometricLate.begin(), geometricLate.end());
    std::array<double, 2> cut {};
    std::array<double, 2> end {};
    double lowEnergy = 0.0;
    for (std::ptrdiff_t t = -static_cast<std::ptrdiff_t> (lead) - energyHalf; t < static_cast<std::ptrdiff_t> (count) + energyHalf; ++t)
    {
        const auto i = t + static_cast<std::ptrdiff_t> (lead);
        const auto xLow = weightedAt (low.channels[0], taps, i);
        const auto xLate = weightedAt (low.channels[0], weights.low, i);
        const auto e = weightedAt (earlyOnLowAxis, taps, i);
        const auto g = weightedAt (lateOnLowAxis, highComplement, i);
        const auto weight = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
        const auto correctionLate = (1.0 - weight) * xLate - g;
        const std::array<double, 2> correction { weight * xLow - e + correctionLate, correctionLate };
        for (std::size_t part = 0; part < 2; ++part)
        {
            const auto square = correction[part] * correction[part];
            if (t < 0)
                cut[part] += square;
            else if (t < static_cast<std::ptrdiff_t> (count))
            {
                const auto removed = 1.0 - fade[static_cast<std::size_t> (t)];
                end[part] += removed * removed * square;
            }
            else
                end[part] += square;
        }
        if (t >= 0 && t < static_cast<std::ptrdiff_t> (count))
            lowEnergy += xLow * xLow;
    }
    const auto near = [] (double actual, double expected) { return std::abs (actual - expected) <= 1e-6 * std::abs (expected) + 1e-20; };
    CAPTURE (hybrid.cutBeforeOrigin[0].sum, hybrid.cutBeforeOrigin[0].late, hybrid.endLoss[0].sum, hybrid.endLoss[0].late);
    CHECK (near (hybrid.lowEnergy[0], lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].sum, cut[0] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].late, cut[1] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].sum, end[0] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].late, end[1] / lowEnergy));
}

TEST_CASE ("Hybrid IR: E3: with the energy weights an impulse in both late inputs gives a + b, whose response is 1 / s", "[fdtd][hybrid]")
{
    // 48 kHz, f_c = 80 Hz, 1 s; both impulses at 0.5 s, beyond the window
    // (100 ms) and the end fade by more than H. Within 2e-4 plus the float
    // rounding of the output.
    const std::size_t count = 48000;
    const std::size_t at = 24000;
    std::vector<float> late (count, 0.0f);
    late[at] = 1.0f;
    spatial::HybridLowInput low;
    low.leadSamples = 0;
    low.channels[0].assign (count, 0.0);
    low.channels[0][at] = 1.0;
    const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, std::vector<float> (count, 0.0f), late), low,
                                                               lowCrossoverHz, spatial::HybridLateWeight::energy);
    REQUIRE (hybrid.accepted());
    const auto output = toDouble (hybrid.response.late[0], count);
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto energyHalf = hybrid.lateWeightHalfLengthSamples;
    REQUIRE (energyHalf == 3 * (taps.size() / 2));
    REQUIRE (at >= static_cast<std::size_t> (0.1 * hostRate) + energyHalf);
    REQUIRE (at + energyHalf < count - static_cast<std::size_t> (spatial::irFadeOutSeconds * hostRate));

    // The part about the impulse, centred on index 0.
    const auto size = spatial::nextPowerOfTwo (8 * (2 * energyHalf + 1));
    std::vector<std::complex<double>> spectrum (size);
    double absoluteSum = 0.0;
    for (std::size_t k = 0; k <= 2 * energyHalf; ++k)
    {
        const auto value = output[at - energyHalf + k];
        absoluteSum += std::abs (value);
        spectrum[(k + size - energyHalf) % size] = value;
    }
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    fft.forward (spectrum);
    const auto l = gridResponse (taps, size);
    double largest = 0.0;
    for (std::size_t k = 0; k <= size / 2; ++k)
    {
        const auto s = std::sqrt (l[k] * l[k] + (1.0 - l[k]) * (1.0 - l[k]));
        largest = std::max (largest, std::abs (spectrum[k] - std::complex<double> (1.0 / s, 0.0)));
    }
    // Nothing else in the late part but FFT rounding (changed after the
    // first run from exactly 0, validation 6.2).
    double elsewhere = 0.0;
    for (std::size_t n = 0; n < count; ++n)
        if (n + energyHalf < at || n > at + energyHalf)
            elsewhere = std::max (elsewhere, std::abs (output[n]));
    CAPTURE (largest, absoluteSum, elsewhere);
    CHECK (largest <= 2e-4 + absoluteSum * std::ldexp (1.0, -24));
    CHECK (elsewhere <= 1e-12);
}

TEST_CASE ("Hybrid IR: E4: with the energy weights an uncorrelated pair keeps the energy in the transition band as calculated", "[fdtd][hybrid]")
{
    // As test 3's second section, in the late part: noise bursts within 0.15
    // to 0.40 s of a 0.6 s IR, f_c = 500 Hz (H = 19 ms), so that the window
    // is 0 for the early part and 1 for the late part over the bursts and
    // their spread, and nothing reaches the cut at 0 or the end fade: the
    // result is exactly b * h_geo,late + a * h_wave. Eight pairs, summed; the
    // energy in the transition band within 0.5 dB of the sum of |B|^2 |G|^2 +
    // |A|^2 |W|^2 (A, B the responses of a and b). Decided before the first
    // run (validation 6.3).
    constexpr std::size_t count = 28800;
    constexpr std::size_t first = 7200;
    constexpr std::size_t last = 19200;
    const auto fc = 500.0;
    const auto weights = spatial::crossoverEnergyWeightTaps (hostRate, fc);
    const auto energyHalf = weights.low.size() / 2;
    REQUIRE (first >= static_cast<std::size_t> (spatial::EarlyLateWindowShape::endSeconds * hostRate) + energyHalf);
    REQUIRE (last + energyHalf < count - static_cast<std::size_t> (spatial::irFadeOutSeconds * hostRate));
    std::mt19937 generator (20261207);
    const auto burst = [&]
    {
        std::vector<double> values (count, 0.0);
        for (std::size_t n = first; n < last; ++n)
            values[n] = uniform (generator);
        return values;
    };
    const auto lower = spatial::crossoverTransitionLowerHz (fc);
    const auto upper = spatial::crossoverTransitionUpperHz (fc);
    const std::size_t size = 32768;
    double actualEnergy = 0.0;
    double expectedEnergy = 0.0;
    double sameEnergy = 0.0;
    for (int pair = 0; pair < 8; ++pair)
    {
        const auto g = toDouble (toFloat (burst()), count);
        spatial::HybridLowInput low;
        low.channels[0] = burst();
        const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, std::vector<float> (count, 0.0f), toFloat (g)), low, fc,
                                                                   spatial::HybridLateWeight::energy);
        REQUIRE (hybrid.accepted());
        const auto actual = spectrumOf (partsSum (hybrid.response, 0), size);
        const auto geometricSpectrum = spectrumOf (g, size);
        const auto waveSpectrum = spectrumOf (low.channels[0], size);
        for (std::size_t k = 0; k <= size / 2; ++k)
        {
            const auto frequency = static_cast<double> (k) * hostRate / static_cast<double> (size);
            if (frequency < lower || frequency > upper)
                continue;
            const auto a = spatial::crossoverWeightResponse (weights.low, hostRate, frequency);
            const auto b = spatial::crossoverWeightResponse (weights.high, hostRate, frequency);
            actualEnergy += std::norm (actual[k]);
            expectedEnergy += b * b * std::norm (geometricSpectrum[k]) + a * a * std::norm (waveSpectrum[k]);
            sameEnergy += 0.5 * (std::norm (geometricSpectrum[k]) + std::norm (waveSpectrum[k]));
        }
    }
    const auto differenceDb = 10.0 * std::log10 (actualEnergy / expectedEnergy);
    CAPTURE (differenceDb, 10.0 * std::log10 (expectedEnergy / sameEnergy));
    CHECK (std::abs (differenceDb) <= 0.5);
}

TEST_CASE ("Hybrid IR: E5: with the energy weights impulses at the start and the end do not wrap around", "[fdtd][hybrid]")
{
    // Test 10 with the energy weights, whose FFT is longer (2 H + lead + N):
    // the lead is chosen so that the FFT is exactly that long. Beyond H from
    // the impulses the result is below 1e-9 of its peak, and the records are
    // those of the sums of the definition with l (early), a and delta - b
    // (late), relative 1e-9. Decided before the first run (validation 6.3).
    const std::size_t count = 12000;
    const auto taps = spatial::crossoverWeightTaps (hostRate, lowCrossoverHz);
    const auto weights = spatial::crossoverEnergyWeightTaps (hostRate, lowCrossoverHz);
    const auto highComplement = complementOf (weights.high);
    const auto energyHalf = weights.low.size() / 2;
    const auto size = spatial::nextPowerOfTwo (2 * energyHalf + count);
    spatial::HybridLowInput low;
    low.leadSamples = size - 2 * energyHalf - count;
    low.channels[0].assign (low.leadSamples + count, 0.0);
    low.channels[0].front() = 1.0;
    low.channels[0].back() = 1.0;
    std::vector<float> early (count, 0.0f);
    std::vector<float> late (count, 0.0f);
    early.front() = 1.0f;
    early.back() = -0.5f;
    late.back() = 0.7f;
    const auto lateValue = static_cast<double> (late.back());
    const auto hybrid = spatial::combineHybridImpulseResponse (syntheticGeometric (count, early, late), low, lowCrossoverHz, spatial::HybridLateWeight::energy);
    REQUIRE (hybrid.accepted());
    REQUIRE (hybrid.lateWeightHalfLengthSamples == energyHalf);

    const auto resultEarly = toDouble (hybrid.response.early[0], count);
    const auto resultLate = toDouble (hybrid.response.late[0], count);
    const auto peak = std::max (peakOf (resultEarly), peakOf (resultLate));
    double far = 0.0;
    for (std::size_t n = energyHalf + 1; n + energyHalf + 1 < count; ++n)
        far = std::max ({ far, std::abs (resultEarly[n]), std::abs (resultLate[n]) });
    CAPTURE (far, peak);
    CHECK (far <= 1e-9 * peak);

    const auto lead = static_cast<std::ptrdiff_t> (low.leadSamples);
    const auto n = static_cast<std::ptrdiff_t> (count);
    const auto reach = static_cast<std::ptrdiff_t> (energyHalf);
    const auto fade = fadeGains (count);
    std::array<double, 3> cut {};
    std::array<double, 3> end {};
    double lowEnergy = 0.0;
    for (std::ptrdiff_t t = -lead - reach; t < n + reach; ++t)
    {
        const auto xLow = tapAt (taps, t + lead) + tapAt (taps, t - (n - 1));
        const auto xLate = tapAt (weights.low, t + lead) + tapAt (weights.low, t - (n - 1));
        const auto e = tapAt (taps, t) - 0.5 * tapAt (taps, t - (n - 1));
        const auto g = lateValue * tapAt (highComplement, t - (n - 1));
        const auto window = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
        const auto correctionEarly = window * xLow - e;
        const auto correctionLate = (1.0 - window) * xLate - g;
        const std::array<double, 3> correction { correctionEarly + correctionLate, correctionEarly, correctionLate };
        for (std::size_t part = 0; part < 3; ++part)
        {
            const auto square = correction[part] * correction[part];
            if (t < 0)
                cut[part] += square;
            else if (t < n)
                end[part] += (1.0 - fade[static_cast<std::size_t> (t)]) * (1.0 - fade[static_cast<std::size_t> (t)]) * square;
            else
                end[part] += square;
        }
        if (t >= 0 && t < n)
            lowEnergy += xLow * xLow;
    }
    // A ratio that is 0 by the definition (the late part before 0) comes out
    // of the FFT as rounding.
    const auto near = [] (double actual, double expected) { return std::abs (actual - expected) <= 1e-9 * std::abs (expected) + 1e-20; };
    CAPTURE (hybrid.cutBeforeOrigin[0].sum, hybrid.cutBeforeOrigin[0].late, hybrid.endLoss[0].sum, hybrid.endLoss[0].late);
    CHECK (near (hybrid.lowEnergy[0], lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].sum, cut[0] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].early, cut[1] / lowEnergy));
    CHECK (near (hybrid.cutBeforeOrigin[0].late, cut[2] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].sum, end[0] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].early, end[1] / lowEnergy));
    CHECK (near (hybrid.endLoss[0].late, end[2] / lowEnergy));
}

TEST_CASE ("Hybrid IR: without a late weight the combination is the energy one, to the bit", "[fdtd][hybrid]")
{
    // The default (owner's decision, 2026-12-06). Changed by that decision
    // from "the amplitude one" before it was run (validation 6.3).
    STATIC_REQUIRE (spatial::defaultHybridLateWeight == spatial::HybridLateWeight::energy);
    CHECK (spatial::HybridImpulseResponse {}.lateWeight == spatial::defaultHybridLateWeight);
    const std::size_t count = 9600;
    std::mt19937 generator (13);
    const auto geometric = syntheticGeometric (count, toFloat (decayingNoise (generator, count, 0, 2000.0)),
                                               toFloat (decayingNoise (generator, count, 500, 4000.0)));
    spatial::HybridLowInput low;
    low.leadSamples = 1000;
    low.channels[0] = decayingNoise (generator, 1000 + count, 0, 4000.0);
    const auto byDefault = spatial::combineHybridImpulseResponse (geometric, low, lowCrossoverHz);
    const auto energy = spatial::combineHybridImpulseResponse (geometric, low, lowCrossoverHz, spatial::HybridLateWeight::energy);
    REQUIRE (byDefault.accepted());
    CHECK (byDefault.lateWeight == spatial::HybridLateWeight::energy);
    CHECK (byDefault.response.early[0] == energy.response.early[0]);
    CHECK (byDefault.response.late[0] == energy.response.late[0]);
    CHECK (byDefault.cutBeforeOrigin[0].sum == energy.cutBeforeOrigin[0].sum);
    CHECK (byDefault.endLoss[0].sum == energy.endLoss[0].sum);
    CHECK (byDefault.lateWeightHalfLengthSamples == 3 * byDefault.weightHalfLengthSamples);
}

// ---------------------------------------------------------------------------
// What cannot be combined.

TEST_CASE ("Hybrid IR: inputs that cannot be combined are refused with their reason", "[fdtd][hybrid]")
{
    const auto scene = smallRoomCentre();
    const auto pair = simulatePair (scene, 0.2);
    using Status = spatial::HybridIrStatus;
    const auto status = [] (const spatial::HybridImpulseResponse& result)
    {
        CHECK (result.accepted() == (result.status == Status::combined));
        if (! result.accepted())
            CHECK_FALSE (result.response.accepted);
        return result.status;
    };

    // With both weights (the energy weights need a longer FFT).
    for (const auto weight : bothLateWeights)
    {
        CAPTURE (nameOf (weight));
        CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, 80.0, weight)) == Status::combined);
        CHECK (status (spatial::combineHybridImpulseResponse (spatial::ImpulseResponse {}, pair.wave, 80.0, weight)) == Status::geometricNotAccepted);
        CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, spatial::WaveImpulseResponse {}, 80.0, weight)) == Status::waveNotAccepted);

        auto otherRate = pair.geometric;
        otherRate.sampleRateHz = 44100.0;
        CHECK (status (spatial::combineHybridImpulseResponse (otherRate, pair.wave, 80.0, weight)) == Status::sampleRateMismatch);
        auto longer = pair.geometric;
        longer.timeFrame.lengthSeconds = 0.3;
        CHECK (status (spatial::combineHybridImpulseResponse (longer, pair.wave, 80.0, weight)) == Status::timeFrameMismatch);
        auto moved = pair.geometric;
        moved.timeFrame.originSeconds += 1e-6;
        CHECK (status (spatial::combineHybridImpulseResponse (moved, pair.wave, 80.0, weight)) == Status::timeFrameMismatch);

        const auto low = spatial::makeHybridLowInput (pair.wave);
        for (const auto fc : { 79.9, 500.1, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
        {
            CAPTURE (fc);
            CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, fc, weight)) == Status::crossoverOutOfRange);
            CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, low, fc, weight)) == Status::crossoverOutOfRange);
        }
        CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, pair.wave, 90.0, weight)) == Status::crossoverAboveWaveBand);
        // The low-level form does not know the band of its input.
        CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, low, 500.0, weight)) == Status::combined);

        spatial::HybridLowInput huge;
        huge.leadSamples = std::size_t { 1 } << spatial::Fft::maxOrder;
        CHECK (status (spatial::combineHybridImpulseResponse (pair.geometric, huge, 80.0, weight)) == Status::tooLong);
        CHECK (status (spatial::combineHybridImpulseResponse (spatial::ImpulseResponse {}, low, 80.0, weight)) == Status::geometricNotAccepted);
    }
}

// ---------------------------------------------------------------------------
// The crossover frequency.

TEST_CASE ("Crossover: the Schroeder frequency, Auto and the range of f_c", "[fdtd][hybrid]")
{
    // 5 x 4 x 3 m with T60 = 0.5 s: 2000 sqrt(0.5 / 60) = 182.6 Hz
    // (hybrid-ir-design.md 6.2).
    CHECK_THAT (spatial::schroederFrequencyHz (0.5, 60.0), WithinAbs (182.57, 0.005));
    CHECK (spatial::schroederFrequencyHz (0.0, 60.0) == 0.0);
    CHECK (spatial::schroederFrequencyHz (0.5, 0.0) == 0.0);
    CHECK (spatial::schroederFrequencyHz (std::numeric_limits<double>::quiet_NaN(), 60.0) == 0.0);
    CHECK (spatial::schroederFrequencyHz (0.5, std::numeric_limits<double>::infinity()) == 0.0);

    CHECK (spatial::clampCrossoverFrequency (200.0) == 200.0);
    CHECK (spatial::clampCrossoverFrequency (50.0) == 80.0);
    CHECK (spatial::clampCrossoverFrequency (600.0) == 500.0);
    CHECK (spatial::clampCrossoverFrequency (std::numeric_limits<double>::quiet_NaN()) == 80.0);
    CHECK (spatial::clampCrossoverFrequency (std::numeric_limits<double>::infinity()) == 500.0);
    CHECK (spatial::clampCrossoverFrequency (-std::numeric_limits<double>::infinity()) == 80.0);

    const auto room = smallRoomCentre().room;
    const spatial::Medium medium;
    const auto eyring = spatial::eyringReverberationTimeSeconds (room, medium);
    const auto estimate = spatial::estimateCrossoverFrequency (room, medium);
    CHECK (estimate.volumeM3 == room.volume());
    CHECK (estimate.reverberationTimeSeconds == 0.5 * (eyring[0] + eyring[1]));
    CHECK (estimate.schroederFrequencyHz == spatial::schroederFrequencyHz (estimate.reverberationTimeSeconds, estimate.volumeM3));
    CHECK (estimate.multiplier == 2.0);
    CHECK (estimate.crossoverHz == spatial::clampCrossoverFrequency (2.0 * estimate.schroederFrequencyHz));
    CHECK (spatial::estimateCrossoverFrequency (room, medium, 1.5).crossoverHz == spatial::clampCrossoverFrequency (1.5 * estimate.schroederFrequencyHz));
    for (const auto bad : { 0.0, -1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
        CHECK (spatial::estimateCrossoverFrequency (room, medium, bad).multiplier == 2.0);

    // A large hall (T60 about 1.3 s, f_S about 27 Hz) is held at 80 Hz, a
    // small booth (about 0.15 s, 270 Hz) at 500 Hz, a room that absorbs
    // everything (T60 = 0) at 80 Hz.
    const spatial::RoomModel hall ({ 30.0, 20.0, 12.0 }, uniformMaterials (flatMaterial (0.3)));
    CHECK (spatial::estimateCrossoverFrequency (hall, medium).crossoverHz == 80.0);
    const spatial::RoomModel booth ({ 2.0, 1.8, 2.4 }, uniformMaterials (flatMaterial (0.3)));
    CHECK (spatial::estimateCrossoverFrequency (booth, medium).crossoverHz == 500.0);
    const spatial::RoomModel absorbing ({ 5.0, 4.0, 3.0 }, uniformMaterials (flatMaterial (1.0)));
    const auto dead = spatial::estimateCrossoverFrequency (absorbing, medium);
    CHECK (dead.reverberationTimeSeconds == 0.0);
    CHECK (dead.schroederFrequencyHz == 0.0);
    CHECK (dead.crossoverHz == 80.0);
}

TEST_CASE ("Crossover: the transition band and the upper edge of the low-frequency IR it needs", "[fdtd][hybrid]")
{
    CHECK_THAT (spatial::crossoverTransitionLowerHz (200.0), WithinRel ((2.0 - std::sqrt (2.0)) * 200.0, 1e-15));
    CHECK_THAT (spatial::crossoverTransitionUpperHz (200.0), WithinRel (std::sqrt (2.0) * 200.0, 1e-15));
    CHECK (spatial::defaultWaveMaximumFrequency (200.0) == 400.0);
    CHECK_THAT (spatial::minimumWaveMaximumFrequency (80.0), WithinRel (std::sqrt (2.0) * std::cbrt (2.0) * 80.0, 1e-15));
    CHECK_THAT (spatial::minimumWaveMaximumFrequency (1.0), WithinAbs (1.782, 0.0005));

    const auto band = [] (double maximumFrequencyHz)
    {
        return spatial::WaveBand { 20.0, spatial::WaveTopWeightShape::flatUpperRatio * maximumFrequencyHz, maximumFrequencyHz };
    };
    for (const auto fc : { 80.0, 113.0, 200.0, 333.3, 500.0 })
    {
        CAPTURE (fc);
        CHECK (spatial::crossoverFitsWaveBand (fc, band (spatial::minimumWaveMaximumFrequency (fc))));
        CHECK_FALSE (spatial::crossoverFitsWaveBand (fc, band (spatial::minimumWaveMaximumFrequency (fc) * (1.0 - 1e-9))));
        CHECK (spatial::crossoverFitsWaveBand (fc, band (spatial::defaultWaveMaximumFrequency (fc))));
    }
    CHECK_FALSE (spatial::crossoverFitsWaveBand (std::numeric_limits<double>::quiet_NaN(), band (400.0)));
    CHECK_FALSE (spatial::crossoverFitsWaveBand (0.0, band (400.0)));
}

// ---------------------------------------------------------------------------
// The audition Wave Only (LF-Step 7b, docs/hybrid-ir-design.md 9).

TEST_CASE ("Hybrid IR: the low-frequency IR alone is the wave IR from time 0, split by the early window, with the geometric direct sound",
           "[fdtd][hybrid][audition]")
{
    // Speakers (three channels) and headphones without an HRTF (mono only):
    // the channels, the sample rate, the time frame and the direct sound are
    // the geometric IR's; early + late is the low-frequency IR as the
    // combination takes it (makeHybridLowInput from t_wet = 0), early being
    // w_e x and late (1 - w_e) x, each within a float rounding of it. Up to
    // 60 ms the early part, and from 100 ms the late part, are the exported
    // low-frequency IR to the bit (w_e is 1 and 0 there).
    const auto scene = smallRoomCentre();
    const auto wave = spatial::generateWaveImpulseResponse (scene, waveSettings (lowMaximumHz, 0.2));
    REQUIRE (wave.accepted);
    const auto low = spatial::makeHybridLowInput (wave);
    for (const auto playback : { spatial::PlaybackMode::speakers, spatial::PlaybackMode::headphones })
    {
        CAPTURE (static_cast<int> (playback));
        const auto geometric = simulateGeometric (scene, 0.2, playback);
        const auto alone = spatial::makeWaveOnlyImpulseResponse (geometric, wave);
        REQUIRE (alone.accepted);
        CHECK (alone.sampleRateHz == geometric.sampleRateHz);
        CHECK (alone.timeFrame.originSeconds == geometric.timeFrame.originSeconds);
        CHECK (alone.timeFrame.lengthSeconds == geometric.timeFrame.lengthSeconds);
        CHECK (alone.firstReflectionSeconds == geometric.firstReflectionSeconds);
        const auto count = sampleCount (geometric);
        const auto windowEnd = static_cast<std::size_t> (0.06 * hostRate);
        const auto lateStart = static_cast<std::size_t> (0.1 * hostRate) + 1;
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            CAPTURE (c);
            const auto present = ! geometric.early[c].empty() || ! geometric.late[c].empty();
            CHECK (alone.direct[c] == geometric.direct[c]);
            CHECK (! alone.early[c].empty() == present);
            CHECK (! alone.late[c].empty() == present);
            if (! present)
                continue;
            CHECK (alone.early[c].size() <= count);
            CHECK (alone.late[c].size() <= count);
            const auto exported = toDouble (wave.channels[c], count);
            const auto early = toDouble (alone.early[c], count);
            const auto late = toDouble (alone.late[c], count);
            const auto peak = peakOf (exported);
            REQUIRE (peak > 0.0);
            double sumError = 0.0;
            double partError = 0.0;
            for (std::size_t n = 0; n < count; ++n)
            {
                const auto x = low.channels[c][low.leadSamples + n];
                const auto weight = spatial::earlyWindowWeight (static_cast<double> (n) / hostRate);
                sumError = std::max (sumError, std::abs (early[n] + late[n] - x));
                partError = std::max ({ partError, std::abs (early[n] - weight * x), std::abs (late[n] - (1.0 - weight) * x) });
                if (n < windowEnd)
                {
                    CHECK (early[n] == exported[n]);
                    CHECK (late[n] == 0.0);
                }
                if (n >= lateStart)
                {
                    CHECK (late[n] == exported[n]);
                    CHECK (early[n] == 0.0);
                }
            }
            CAPTURE (sumError / peak, partError / peak);
            CHECK (sumError <= 1e-6 * peak);
            CHECK (partError <= 1e-6 * peak);
        }
    }
}

TEST_CASE ("Hybrid IR: the low-frequency IR alone is refused when the combination would be", "[fdtd][hybrid][audition]")
{
    const auto scene = smallRoomCentre();
    const auto pair = simulatePair (scene, 0.2);
    CHECK (spatial::makeWaveOnlyImpulseResponse (pair.geometric, pair.wave).accepted);
    CHECK_FALSE (spatial::makeWaveOnlyImpulseResponse (spatial::ImpulseResponse {}, pair.wave).accepted);
    CHECK_FALSE (spatial::makeWaveOnlyImpulseResponse (pair.geometric, spatial::WaveImpulseResponse {}).accepted);
    auto otherRate = pair.geometric;
    otherRate.sampleRateHz = 44100.0;
    CHECK_FALSE (spatial::makeWaveOnlyImpulseResponse (otherRate, pair.wave).accepted);
    auto longer = pair.geometric;
    longer.timeFrame.lengthSeconds = 0.3;
    CHECK_FALSE (spatial::makeWaveOnlyImpulseResponse (longer, pair.wave).accepted);
    auto moved = pair.geometric;
    moved.timeFrame.originSeconds += 1e-6;
    CHECK_FALSE (spatial::makeWaveOnlyImpulseResponse (moved, pair.wave).accepted);
}
