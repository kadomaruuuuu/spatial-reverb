// Tests of the low-frequency IR (WaveImpulseResponseGenerator.h, LF-Step 3;
// docs/wave-acoustics-validation.md 5 and 5.1, docs/hybrid-ir-design.md 3, 4
// and 8). The tolerances were fixed before the tests were first run; 5.1 gives
// where each comes from.

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdBoundaryCondition.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/Fft.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/WavWriter.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include "FdtdReferences.h"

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
#include <span>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
using spatial::IrChannel;
using spatial::Vec3;

constexpr double soundSpeed = 343.0;
// Spacing exactly 0.2 m at 8 points per wavelength (c / (f_max 8)).
constexpr double exactSpacingFrequencyHz = 214.375;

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

// A scene at 20 degrees Celsius has c = 343.2 m/s; the tests that compare
// with formulas read c from the scene.
spatial::SimulationScene makeScene (const spatial::RoomDimensions& size, const spatial::AcousticMaterial& material, const Vec3& source,
                                    const Vec3& listener, double yawDegrees = 0.0)
{
    spatial::SimulationScene scene { spatial::RoomModel (size, uniformMaterials (material)), {}, {}, spatial::Medium() };
    scene.source.positionM = source;
    scene.listener.positionM = listener;
    scene.listener.orientation.yawDegrees = yawDegrees;
    return scene;
}

spatial::WaveImpulseResponseSettings makeSettings (double maximumFrequencyHz, double lengthSeconds)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = maximumFrequencyHz;
    settings.lengthSeconds = lengthSeconds;
    return settings;
}

double energy (std::span<const double> signal)
{
    double sum = 0.0;
    for (const auto value : signal)
        sum += value * value;
    return sum;
}

std::vector<double> toDouble (std::span<const float> samples)
{
    return { samples.begin(), samples.end() };
}

std::vector<double> difference (std::vector<double> a, std::span<const double> b)
{
    a.resize (std::max (a.size(), b.size()), 0.0);
    for (std::size_t n = 0; n < b.size(); ++n)
        a[n] -= b[n];
    return a;
}

double decibels (double ratio)
{
    return 10.0 * std::log10 (ratio);
}

// The index of the largest magnitude and its position refined by a parabola
// through the three samples around it.
double peakPosition (std::span<const double> signal, std::size_t first = 0, std::size_t last = std::numeric_limits<std::size_t>::max())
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

double peakMagnitude (std::span<const double> signal)
{
    double peak = 0.0;
    for (const auto value : signal)
        peak = std::max (peak, std::abs (value));
    return peak;
}

// The DTFT of a series whose sample i is at time (i - lead) / fs.
std::complex<double> spectrumAt (std::span<const double> signal, double sampleRateHz, std::size_t lead, double frequencyHz)
{
    const auto shift = std::polar (1.0, 2.0 * std::numbers::pi * frequencyHz * static_cast<double> (lead) / sampleRateHz);
    return spatial::test::dtft (signal, sampleRateHz, frequencyHz) * shift;
}

// The frequency response of W_top (real).
double topWeightAt (std::span<const double> taps, double sampleRateHz, double frequencyHz)
{
    const auto half = taps.size() / 2;
    double sum = 0.0;
    for (std::size_t n = 0; n < taps.size(); ++n)
        sum += taps[n] * std::cos (2.0 * std::numbers::pi * frequencyHz * (static_cast<double> (n) - static_cast<double> (half)) / sampleRateHz);
    return sum;
}

spatial::WaveBand bandFor (double maximumFrequencyHz)
{
    return { spatial::WaveImpulseResponseSettings::defaultLowerEdgeHz, spatial::WaveTopWeightShape::flatUpperRatio * maximumFrequencyHz,
             maximumFrequencyHz };
}

// The whole processed series of a signal (lead, signal and the tail of W_hp).
std::vector<double> processWhole (const spatial::WaveExcitationRemoval& removal, std::span<const double> signal)
{
    return removal.process (signal, signal.size() + removal.leadSamples() + removal.tailSamples());
}

// A request with only the reference of interest: a small room around the
// points (its run is short) and the free-field reference.
spatial::WaveFieldRequest freeFieldRequest (const Vec3& source, std::vector<Vec3> receivers, double maximumFrequencyHz,
                                            const spatial::RoomDimensions& room)
{
    spatial::WaveFieldRequest request;
    request.room = room;
    request.speedOfSoundMetresPerSecond = soundSpeed;
    request.sourcePositionM = source;
    request.receiverPositionsM = std::move (receivers);
    request.maximumFrequencyHz = maximumFrequencyHz;
    request.pointsPerWavelength = 8.0;
    request.durationSeconds = 0.005;
    request.freeFieldReference = true;
    return request;
}

// The sum of a series (the 0 Hz value of its spectrum) and its average
// magnitude spectrum over the flat band, from 30 Hz in steps of 3 Hz: the
// measure of tests 7, 7b and 7c.
std::pair<double, double> sumAndAverageSpectrum (std::span<const double> series, double sampleRateHz, double flatUpperHz)
{
    double sum = 0.0;
    for (const auto value : series)
        sum += value;
    double average = 0.0;
    int count = 0;
    for (double f = 30.0; f <= flatUpperHz; f += 3.0)
    {
        average += std::abs (spatial::test::dtft (series, sampleRateHz, f));
        ++count;
    }
    return { sum, average / count };
}

// The pole of the uniform pressure through which the volume put in leaks out
// of the walls, in 1/s (acoustic-model.md 8.11, weighted by the faces' areas):
// p = -(c/V) sum A g0 / (1 + (c/V) sum A sum_m 1/k_m).
double uniformPressureLeakPole (const spatial::SimulationScene& scene, const spatial::WaveImpulseResponse& response)
{
    const auto& size = scene.room.dimensions();
    const auto volume = size.widthM * size.depthM * size.heightM;
    const auto c = scene.medium.speedOfSound();
    double conductance = 0.0;
    double compliance = 0.0;
    for (const auto face : spatial::allFaces)
    {
        const auto area = scene.room.faceArea (face);
        const auto& admittance = response.walls[spatial::faceIndex (face)].fit.admittance;
        conductance += area * admittance.conductance;
        for (const auto& branch : admittance.branches)
            if (branch.stiffnessPerSecond > 0.0)
                compliance += area / branch.stiffnessPerSecond;
    }
    return -(c / volume) * conductance / (1.0 + (c / volume) * compliance);
}
} // namespace

// ---------------------------------------------------------------------------
// The weights and the interpolation.

TEST_CASE ("Wave IR: the upper weight is flat to the ripple below f_max 2^-1/3 and in its stop band from f_max", "[fdtd]")
{
    for (const auto maximumFrequency : { 150.0, 400.0 })
    {
        // fs of a grid at 8 points per wavelength: 8 sqrt(3) / 0.95 f_max.
        const auto fs = 8.0 * std::sqrt (3.0) / 0.95 * maximumFrequency;
        const auto taps = spatial::waveTopWeightTaps (fs, maximumFrequency);
        REQUIRE (taps.size() % 2 == 1);
        const auto half = taps.size() / 2;
        // M = ceil((A - 7.95) / (2.285 2 pi (f_max - f_max 2^(-1/3)) / fs) / 2)
        // with A = 9 / 0.1102 + 8.7: 203 at this ratio of fs to f_max.
        CHECK (half == 203);
        for (std::size_t n = 0; n < half; ++n)
            CHECK (taps[n] == taps[taps.size() - 1 - n]);

        // Ripple and stop band about 3e-5 for beta = 9; checked against 1e-4.
        CAPTURE (maximumFrequency);
        double ripple = 0.0;
        for (double f = 0.0; f <= spatial::WaveTopWeightShape::flatUpperRatio * maximumFrequency; f += 0.25)
            ripple = std::max (ripple, std::abs (topWeightAt (taps, fs, f) - 1.0));
        CHECK (ripple < 1e-4);
        double stop = 0.0;
        for (double f = maximumFrequency; f < 0.5 * fs; f += 0.5)
            stop = std::max (stop, std::abs (topWeightAt (taps, fs, f)));
        CHECK (stop < 1e-4);
    }
    CHECK (spatial::waveTopWeightTaps (1000.0, 600.0).empty());
    CHECK (spatial::waveTopWeightTaps (0.0, 100.0).empty());
}

TEST_CASE ("Wave IR: the high-pass is 3 dB down at the lower edge and never above 1", "[fdtd]")
{
    const auto fs = 5834.0;
    const auto lower = 20.0;
    CHECK_THAT (std::norm (spatial::waveHighPassResponse (lower, fs, lower)), WithinAbs (0.5, 1e-12));
    CHECK (std::abs (spatial::waveHighPassResponse (0.0, fs, lower)) == 0.0);
    double largest = 0.0;
    for (double f = 0.1; f < 0.5 * fs; f *= 1.01)
        largest = std::max (largest, std::abs (spatial::waveHighPassResponse (f, fs, lower)));
    CHECK (largest <= 1.0 + 1e-12);
    CHECK_THAT (std::abs (spatial::waveHighPassResponse (400.0, fs, lower)), WithinAbs (1.0, 1e-5));
}

TEST_CASE ("Wave IR: test 13: the discrete impulse response of the high-pass is causal", "[fdtd]")
{
    // Validation 5.1, item 13: W_hp alone is causal. Its weights on the FFT
    // grid of the excitation removal, transformed back, have nothing at
    // negative times beyond what the wrap-around of its tail leaves: the
    // grid holds 10 / f_low seconds, after which the tail is below 1e-16 of
    // its peak. Checked against 1e-12.
    const auto fs = 5834.0;
    const auto lower = 20.0;
    const auto n = spatial::nextPowerOfTwo (static_cast<std::size_t> (std::ceil (10.0 / lower * fs)) * 2);
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (n)));
    std::vector<std::complex<double>> weights (n);
    for (std::size_t k = 1; k < n / 2; ++k)
    {
        const auto value = spatial::waveHighPassResponse (static_cast<double> (k) * fs / static_cast<double> (n), fs, lower);
        weights[k] = value;
        weights[n - k] = std::conj (value);
    }
    weights[n / 2] = spatial::waveHighPassResponse (0.5 * fs, fs, lower).real();
    fft.inverse (weights);
    double peak = 0.0;
    for (const auto& value : weights)
        peak = std::max (peak, std::abs (value.real()));
    double negative = 0.0;
    for (std::size_t i = n / 2; i < n; ++i)
        negative = std::max (negative, std::abs (weights[i].real()));
    CAPTURE (peak, negative);
    CHECK (negative <= 1e-12 * peak);
}

TEST_CASE ("Wave IR: test 14: the high-pass adds no energy before an arrival", "[fdtd]")
{
    // Validation 5.1, item 14. One arrival: the excitation itself, 300 samples
    // late, so the processed series is the band-limited impulse at sample
    // 300. The whole chain spreads energy before it (W_top is symmetric);
    // multiplying by W_hp (causal, |W_hp| <= 1) does not add any.
    const auto fs = 14.6 * 400.0;
    const auto excitation = spatial::differencedLowPassPulse (fs, 1.2 * 400.0);
    std::vector<double> arrival (300, 0.0);
    arrival.insert (arrival.end(), excitation.begin(), excitation.end());
    const spatial::WaveExcitationRemoval withHighPass (excitation, fs, bandFor (400.0));
    const spatial::WaveExcitationRemoval topOnly (excitation, fs, bandFor (400.0), spatial::WaveLowEdge::none);
    const auto a = processWhole (withHighPass, arrival);
    const auto b = processWhole (topOnly, arrival);
    const auto before = withHighPass.leadSamples() + 300;
    const auto energyBefore = [before] (const std::vector<double>& y) { return energy (std::span<const double> (y).first (before)); };
    CAPTURE (energyBefore (a), energyBefore (b), energy (a));
    CHECK (energyBefore (a) <= energyBefore (b));
    // The whole chain is not causal: there is energy before the arrival.
    CHECK (energyBefore (a) > 1e-6 * energy (a));
}

TEST_CASE ("Wave IR: the interpolation is exact at the samples and accurate in the band", "[fdtd]")
{
    const spatial::BandLimitedInterpolator interpolator;
    std::vector<double> signal (400);
    const auto fs = 1000.0;
    // Components up to 0.0686 fs (f_max at 8 points per wavelength).
    const auto value = [] (double t) { return std::sin (2.0 * std::numbers::pi * 20.0 * t) + 0.5 * std::cos (2.0 * std::numbers::pi * 68.6 * t + 0.3); };
    for (std::size_t n = 0; n < signal.size(); ++n)
        signal[n] = value (static_cast<double> (n) / fs);
    for (std::size_t n = 10; n < 20; ++n)
        CHECK (interpolator.at (signal, static_cast<double> (n)) == signal[n]);
    // The kernel's in-band error is about 7e-8 and the table's about 1e-7
    // (estimates); checked against 1e-6.
    double largest = 0.0;
    for (double position = 50.0; position < 350.0; position += 0.137)
        largest = std::max (largest, std::abs (interpolator.at (signal, position) - value (position / fs)));
    CHECK (largest < 1e-6);
    CHECK (interpolator.at (signal, std::numeric_limits<double>::quiet_NaN()) == 0.0);
    CHECK (interpolator.at (signal, -100.0) == 0.0);
}

// ---------------------------------------------------------------------------
// Validation 5, items 1 to 3: free field and the excitation removal.

TEST_CASE ("Wave IR: tests 1 and 2: in free field the response is band-limited 1/r at r/c", "[fdtd]")
{
    // The source and the receivers at cell centres (no interpolation) along
    // the space diagonal (the least dispersion), 1.04 m and 2.08 m apart.
    // The tolerances and what was changed after the first run:
    // wave-acoustics-validation.md 5.1.
    const Vec3 source { 1.1, 1.1, 1.1 };
    const std::vector<Vec3> receivers { source + Vec3 { 0.6, 0.6, 0.6 }, source + Vec3 { 1.2, 1.2, 1.2 } };
    const auto request = freeFieldRequest (source, receivers, exactSpacingFrequencyHz, { 3.0, 3.0, 3.0 });
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->completed);
    const auto fs = result->sampleRateHz;
    const auto band = bandFor (exactSpacingFrequencyHz);
    const spatial::WaveExcitationRemoval removal (result->excitation, fs, band);
    REQUIRE (removal.valid());
    const auto lead = removal.leadSamples();
    const auto taps = spatial::waveTopWeightTaps (fs, exactSpacingFrequencyHz);
    const auto weight = [&] (double f) { return topWeightAt (taps, fs, f) * spatial::waveHighPassResponse (f, fs, band.lowerHz); };

    // The band-limited impulse w = IDFT(W_top W_hp): the excitation through
    // the chain. Without the low edge its peak is at time 0 (W_top is
    // symmetric); W_hp's phase moves it.
    const auto w = processWhole (removal, result->excitation);
    const auto wPeakSeconds = (peakPosition (w) - static_cast<double> (lead)) / fs;
    const auto wPeak = peakMagnitude (w);
    const spatial::WaveExcitationRemoval topOnly (result->excitation, fs, band, spatial::WaveLowEdge::none);
    const auto wTop = processWhole (topOnly, result->excitation);
    CHECK (std::abs (peakPosition (wTop) - static_cast<double> (topOnly.leadSamples())) < 1e-3);

    const spatial::BandLimitedInterpolator interpolator;
    for (std::size_t r = 0; r < receivers.size(); ++r)
    {
        const auto distanceM = spatial::distance (receivers[r], source);
        const auto closed = spatial::closeFreeFieldReference (result->freeFieldSignals[r], fs, result->freeFieldReferenceSeconds);
        const auto h = processWhole (removal, closed);
        CAPTURE (r, distanceM);

        // A(f): the simulation's own response over that of a point source,
        // X(f) / S(f) r e^{j 2 pi f r / c}, before any weight.
        const auto ratioToPointSource = [&] (double f)
        {
            return spatial::test::dtft (closed, fs, f) / spatial::test::dtft (result->excitation, fs, f) * distanceM
                 * std::polar (1.0, 2.0 * std::numbers::pi * f * distanceM / soundSpeed);
        };

        // Test 1: the peak at r/c after w's, within 0.05 ms.
        const auto peakSeconds = (peakPosition (h) - static_cast<double> (lead)) / fs;
        CHECK_THAT (peakSeconds, WithinAbs (distanceM / soundSpeed + wPeakSeconds, 5e-5));

        // Test 1: r h(t + r / c) - w(t) is no larger than the simulation's
        // own error allows: its DTFT is W(f) (A(f) - 1), so it is at most
        // (2 / fs) times the integral of |W| |A - 1| from 0 to f_max (by the
        // trapezoid rule on 0.25 Hz; 1 % and the interpolation's 1e-5 of the
        // peak added). The removal and the alignment add nothing.
        double bound = 0.0;
        const auto step = 0.25;
        for (double f = step; f <= exactSpacingFrequencyHz; f += step)
            bound += std::abs (weight (f)) * std::abs (ratioToPointSource (f) - 1.0) * step;
        bound *= 2.0 / fs;
        double largest = 0.0;
        for (std::size_t i = 0; i < w.size(); ++i)
        {
            const auto shifted = interpolator.at (h, static_cast<double> (i) + distanceM / soundSpeed * fs);
            largest = std::max (largest, std::abs (distanceM * shifted - w[i]));
        }
        CAPTURE (bound / wPeak, largest / wPeak, peakMagnitude (h) * distanceM / wPeak);
        CHECK (largest <= 1.01 * bound + 1e-5 * wPeak);

        // Test 2: the removal itself is exact: H(f) = X(f) W_top(f) W_hp(f) / S(f)
        // in the flat band, to 1e-6 of the largest value.
        double largestH = 0.0;
        double largestError = 0.0;
        for (double f = 25.0; f <= band.flatUpperHz; f += 5.0)
        {
            const auto measured = spectrumAt (h, fs, lead, f);
            const auto expected = spatial::test::dtft (closed, fs, f) / spatial::test::dtft (result->excitation, fs, f) * weight (f);
            largestH = std::max (largestH, std::abs (measured));
            largestError = std::max (largestError, std::abs (measured - expected));
        }
        CHECK (largestError <= 1e-6 * largestH);

        // Test 2: A(f), not corrected. At 40 points per wavelength and more
        // (up to 42.9 Hz here) within 0.1 dB, as in validation 2, item 5; up
        // to f_max / 2 within 0.3 dB and 3 degrees. Above, up to the flat
        // band's top, it is recorded (the benchmark's report).
        double worstDb = 0.0;
        double worstDegrees = 0.0;
        double worstWholeBandDb = 0.0;
        for (double f = 25.0; f <= band.flatUpperHz; f += 5.0)
        {
            const auto ratio = ratioToPointSource (f);
            const auto levelDb = std::abs (20.0 * std::log10 (std::abs (ratio)));
            const auto degrees = std::abs (std::arg (ratio)) * 180.0 / std::numbers::pi;
            worstWholeBandDb = std::max (worstWholeBandDb, levelDb);
            if (f <= soundSpeed / (40.0 * 0.2))
                CHECK (levelDb <= 0.1);
            if (f <= 0.5 * exactSpacingFrequencyHz)
            {
                worstDb = std::max (worstDb, levelDb);
                worstDegrees = std::max (worstDegrees, degrees);
            }
        }
        CAPTURE (worstDb, worstDegrees, worstWholeBandDb);
        CHECK (worstDb <= 0.3);
        CHECK (worstDegrees <= 3.0);
    }
}

TEST_CASE ("Wave IR: test 3: another excitation or zeros before it give the same result", "[fdtd]")
{
    // A room of very absorbing walls run three times: with the excitation,
    // with a pulse of another cutoff (1.45 f_max: another length and shape),
    // and with 37 zeros before the excitation (another time to its centre).
    // Each divided by its own complex spectrum. The run lasts until the
    // signal has decayed, so that its end leaves nothing (with
    // rigid walls the cut of the run reaches back through the stop band of
    // W_top cut off at f_max, about 3e-5: validation 5.1). The results agree
    // to rounding amplified by the division (1e-9 of the peak).
    const auto maximumFrequency = 150.0;
    const auto grid = spatial::FdtdGrid::create ({ 4.1, 3.3, 2.7 }, soundSpeed, { maximumFrequency, 8.0 });
    REQUIRE (grid.has_value());
    const auto fs = grid->sampleRateHz();
    const auto fit = spatial::fitBoundaryAdmittance ({ 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8 });
    REQUIRE (fit.has_value());
    spatial::FdtdWalls walls;
    walls.fill (fit->admittance);
    const auto first = spatial::differencedLowPassPulse (fs, 1.2 * maximumFrequency);
    const auto second = spatial::differencedLowPassPulse (fs, 1.45 * maximumFrequency);
    REQUIRE (second.size() != first.size());
    std::vector<double> delayed (37, 0.0);
    delayed.insert (delayed.end(), first.begin(), first.end());

    const Vec3 sourcePosition { 0.73, 0.61, 0.52 };
    const std::vector<spatial::AcousticReceiver> receivers { spatial::AcousticReceiver (*grid, { 3.21, 2.47, 1.93 }) };
    const std::size_t samples = 2000;
    const auto band = bandFor (maximumFrequency);
    std::vector<std::vector<double>> results;
    for (const auto& excitation : { first, second, delayed })
    {
        const spatial::AcousticExcitation source (*grid, sourcePosition, excitation);
        const auto run = spatial::runFdtd (*grid, walls, source, receivers, samples);
        REQUIRE (run.completed);
        // The premise: at the end the signal is below 1e-6 of its peak, so
        // what its cut leaks back through W_top's stop band (3e-5 of it) is
        // below the tolerance.
        const auto& signal = run.receiverSignals[0];
        CHECK (peakMagnitude (std::span<const double> (signal).last (100)) <= 1e-6 * peakMagnitude (signal));
        const spatial::WaveExcitationRemoval removal (excitation, fs, band);
        results.push_back (removal.process (signal, samples + removal.leadSamples()));
        // Align the outputs on time 0.
        results.back().erase (results.back().begin(), results.back().begin() + static_cast<std::ptrdiff_t> (removal.leadSamples()));
    }
    const auto peak = peakMagnitude (results[0]);
    for (std::size_t other = 1; other < 3; ++other)
    {
        REQUIRE (results[other].size() == results[0].size());
        double largest = 0.0;
        for (std::size_t n = 0; n < results[0].size(); ++n)
            largest = std::max (largest, std::abs (results[other][n] - results[0][n]));
        CAPTURE (other, peak, largest);
        CHECK (largest <= 1e-9 * peak);
    }
}

// ---------------------------------------------------------------------------
// Validation 5, items 4 and 4b: the direct sound.

TEST_CASE ("Wave IR: test 4b: the reference length converges and the residual direct sound is below -80 dB", "[fdtd]")
{
    // The criterion of the plan (owner's decision 2026-12-06,
    // hybrid-ir-design.md 4.3, validation 5.1): with ref_k the reference
    // closed at d_max / c + T_exc + k T_tail, proc() the excitation removal
    // and E() the energy of proc() relative to proc(ref_1):
    //   R^(1) = (sqrt(E(ref_L - ref_1)) + sqrt(Delta(L/2)))^2 <= -80 dB,
    //   Delta(1) >= Delta(2) unless Delta(1) <= -100 dB,
    //   Delta(L/2) <= -90 dB,
    // with Delta(k) = E(ref_2k - ref_k) and L = 4 here. Small conditions:
    // 200 Hz, 1 m and 2 m, axial and space diagonal. The full set of
    // distances, directions and places in the cell is the benchmark's.
    const Vec3 source { 1.03, 1.07, 0.98 };
    const std::vector<Vec3> receivers { source + Vec3 { 1.0, 0.0, 0.0 }, source + Vec3 { 0.0, 2.0, 0.0 },
                                        source + Vec3 { 0.5774, 0.5774, 0.5774 }, source + Vec3 { 1.1547, 1.1547, 1.1547 } };
    auto request = freeFieldRequest (source, receivers, 200.0, { 4.0, 4.0, 3.5 });
    request.freeFieldTailMultiple = 4.0;
    const auto result = spatial::simulateWaveField (request);
    REQUIRE (result.has_value());
    REQUIRE (result->completed);
    const auto fs = result->sampleRateHz;
    const spatial::WaveExcitationRemoval removal (result->excitation, fs, bandFor (200.0));

    for (std::size_t r = 0; r < receivers.size(); ++r)
    {
        const auto& open = result->freeFieldSignals[r];
        const auto reference = [&] (double k)
        { return spatial::closeFreeFieldReference (open, fs, result->freeFieldBaseSeconds + k * result->freeFieldTailSeconds); };
        const auto ref1 = reference (1.0);
        const auto ref2 = reference (2.0);
        const auto ref4 = reference (4.0);
        const auto direct = removal.processedEnergy (ref1);
        const auto e = [&] (const std::vector<double>& a, const std::vector<double>& b) { return removal.processedEnergy (difference (a, b)) / direct; };
        const auto toLongest = e (ref4, ref1);
        const auto delta1 = e (ref2, ref1);
        const auto delta2 = e (ref4, ref2);
        const auto bound = std::pow (std::sqrt (toLongest) + std::sqrt (delta2), 2.0);
        CAPTURE (r, decibels (toLongest), decibels (delta1), decibels (delta2), decibels (bound));
        CHECK (decibels (bound) <= -80.0);
        if (decibels (delta1) > -100.0)
            CHECK (delta1 >= delta2);
        CHECK (decibels (delta2) <= -90.0);
    }
}

TEST_CASE ("Wave IR: test 4: the IR holds no direct sound", "[fdtd]")
{
    // A rigid 9 m cube with the source and the listener 0.5 m apart near its
    // centre: the first reflection comes about 23 ms after the direct sound.
    // Around t_wet = 0 the IR is far below the direct sound (which would be
    // there if it were counted): within 3 ms, below 5 % of its peak. The
    // direct sound is processed at the simulation's rate; at the host's rate
    // its samples are fs / fs_host as large (step 5; first compared without
    // the factor, see test 16).
    const auto scene = makeScene ({ 9.0, 9.0, 9.0 }, {}, { 4.2, 4.5, 4.4 }, { 4.7, 4.5, 4.4 });
    const auto settings = makeSettings (150.0, 0.1);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
    REQUIRE (response.accepted);

    const spatial::WaveExcitationRemoval removal (result->excitation, result->sampleRateHz, response.band);
    const auto direct = processWhole (removal, spatial::closeFreeFieldReference (result->freeFieldSignals[0], result->sampleRateHz, result->freeFieldReferenceSeconds));
    const auto directPeak = peakMagnitude (direct) * result->sampleRateHz / response.sampleRateHz;
    const auto& mono = response.channels[spatial::channelIndex (IrChannel::mono)];
    const auto window = static_cast<std::size_t> (0.003 * response.sampleRateHz);
    double nearOrigin = 0.0;
    for (std::size_t j = 0; j < window; ++j)
        nearOrigin = std::max (nearOrigin, static_cast<double> (std::abs (mono[j])));
    CAPTURE (directPeak, nearOrigin);
    CHECK (nearOrigin < 0.05 * directPeak);
}

// ---------------------------------------------------------------------------
// Validation 5, items 5 to 12.

TEST_CASE ("Wave IR: test 5: the first reflection comes at the Wet time of its mirror source", "[fdtd]")
{
    // A large rigid room, the source and the listener 0.8 m above the floor
    // and 2 m apart: the floor reflection (path 2.561 m) comes 1.63 ms after
    // the direct sound; the next ones (the walls behind the source) come
    // 29 ms later, where the spread of W_top is down to about 2 % of the
    // floor reflection's peak (validation 5.1). Its peak within 0.15 ms of
    // the Wet time plus the time of w's peak (W_hp's phase moves it), its
    // height 1/2.561 of w's within 15 %. w is at the simulation's rate; at
    // the host's rate its samples are fs / fs_host as large (step 5; first
    // compared without the factor, see test 16).
    const auto scene = makeScene ({ 14.0, 14.0, 10.0 }, {}, { 5.0, 7.0, 0.8 }, { 7.0, 7.0, 0.8 });
    const auto c = scene.medium.speedOfSound();
    const auto settings = makeSettings (150.0, 0.1);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
    REQUIRE (response.accepted);

    const spatial::WaveExcitationRemoval removal (result->excitation, result->sampleRateHz, response.band);
    const auto w = processWhole (removal, result->excitation);
    const auto wPeakSeconds = (peakPosition (w) - static_cast<double> (removal.leadSamples())) / result->sampleRateHz;

    const auto mirrorPath = std::sqrt (4.0 + 1.6 * 1.6);
    const auto expectedSeconds = (mirrorPath - 2.0) / c + wPeakSeconds;
    const auto mono = toDouble (response.channels[spatial::channelIndex (IrChannel::mono)]);
    const auto fs = response.sampleRateHz;
    const auto window = static_cast<std::size_t> (0.005 * fs);
    const auto peak = peakPosition (mono, 0, window);
    CAPTURE (expectedSeconds, wPeakSeconds, peak / fs);
    CHECK_THAT (peak / fs, WithinAbs (expectedSeconds, 1.5e-4));

    const auto height = peakMagnitude (std::span<const double> (mono).first (window));
    const auto wPeakAtHostRate = peakMagnitude (w) * result->sampleRateHz / fs;
    CAPTURE (height * mirrorPath / wPeakAtHostRate);
    CHECK_THAT (height * mirrorPath / wPeakAtHostRate, WithinAbs (1.0, 0.15));
}

TEST_CASE ("Wave IR: test 6: at 44.1, 48 and 96 kHz the IR has the same spectrum and nothing above f_max", "[fdtd]")
{
    // One simulation, built at three rates. The same Kaiser-windowed
    // segment (beta 14, 0.03 to 0.18 s: away from the cut at 0 and the end
    // fade) has the same spectrum in the band within 1e-4 of its largest
    // value (the interpolation's error is about 1e-7), and its energy above
    // 1.25 f_max (outside the window's main lobe) is below -80 dB. The
    // spectrum is the samples' discrete-time Fourier transform as it is: the
    // gain of convolving with them at that rate. (It was first divided by
    // the rate, which hid a gain proportional to the rate; PR #18's review.)
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto settings = makeSettings (150.0, 0.25);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());

    const auto start = 0.03;
    const auto length = 0.15;
    const auto window = [&] (double t)
    {
        const auto x = (t - start) / length * 2.0 - 1.0;
        if (std::abs (x) >= 1.0)
            return 0.0;
        // I0 by its series, as in the code.
        const auto i0 = [] (double v)
        {
            double sum = 1.0;
            double term = 1.0;
            for (int k = 1; k < 200; ++k)
            {
                term *= (0.5 * v / k) * (0.5 * v / k);
                sum += term;
            }
            return sum;
        };
        return i0 (14.0 * std::sqrt (1.0 - x * x)) / i0 (14.0);
    };

    std::vector<std::vector<std::complex<double>>> spectra;
    std::vector<double> frequencies;
    for (double f = 25.0; f <= spatial::WaveTopWeightShape::flatUpperRatio * 150.0; f += 7.0)
        frequencies.push_back (f);
    for (const auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        settings.sampleRateHz = rate;
        const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
        REQUIRE (response.accepted);
        CHECK (response.sampleRateHz == rate);
        const auto mono = toDouble (response.channels[spatial::channelIndex (IrChannel::mono)]);
        std::vector<double> segment (mono.size());
        for (std::size_t j = 0; j < mono.size(); ++j)
            segment[j] = mono[j] * window (static_cast<double> (j) / rate);

        std::vector<std::complex<double>> spectrum;
        for (const auto f : frequencies)
            spectrum.push_back (spatial::test::dtft (segment, rate, f));
        spectra.push_back (spectrum);

        // Energy above 1.25 f_max.
        const auto n = spatial::nextPowerOfTwo (segment.size());
        const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (n)));
        std::vector<std::complex<double>> bins (n);
        std::copy (segment.begin(), segment.end(), bins.begin());
        fft.forward (bins);
        double total = 0.0;
        double above = 0.0;
        for (std::size_t k = 0; k <= n / 2; ++k)
        {
            const auto e = std::norm (bins[k]);
            total += e;
            if (static_cast<double> (k) * rate / static_cast<double> (n) > 1.25 * 150.0)
                above += e;
        }
        CAPTURE (rate, decibels (above / total));
        CHECK (above <= 1e-8 * total);
    }
    double largest = 0.0;
    for (const auto& value : spectra[1])
        largest = std::max (largest, std::abs (value));
    double largestDifference = 0.0;
    for (const std::size_t other : { std::size_t { 0 }, std::size_t { 2 } })
        for (std::size_t i = 0; i < frequencies.size(); ++i)
        {
            CAPTURE (other, frequencies[i]);
            CHECK (std::abs (spectra[other][i] - spectra[1][i]) <= 1e-4 * largest);
            largestDifference = std::max (largestDifference, std::abs (spectra[other][i] - spectra[1][i]));
        }
    CAPTURE (largestDifference / largest);
    CHECK (largestDifference <= 1e-4 * largest);
}

TEST_CASE ("Wave IR: test 7: with absorbing walls the IR has almost no DC", "[fdtd]")
{
    // The high-pass has a double zero at 0 Hz. With absorbing walls the
    // update keeps only a uniform static pressure (a single pole at 0 Hz,
    // acoustic-model.md 8.5), which the excitation's two zeros leave at 0, so
    // the response's sum is 0 (with rigid walls it is not: 8.11). Checked on
    // the whole processed series, before time 0 included: its sum is below
    // 1 % of its average spectrum in the band. The IR from t_wet = 0 lacks
    // the part cut before 0, so its own sum is not 0; it is recorded
    // (validation 5.1).
    // The wall is the resistance of absorption 0.29 (plasterboard's 125 Hz
    // value), the wall plasterboard got at this maximum frequency before
    // LF-Step 2b. The single pole needs a wall that absorbs at 0 Hz: with
    // plasterboard's fit since LF-Step 2b (g0 = 0.0047) the uniform pressure
    // leaks out at about 2 /s, and the sum is 2.1 % after 2 s (validation
    // 4.3, acoustic-model.md 8.11).
    spatial::AcousticMaterial resistive;
    resistive.id = "resistive_0_29";
    resistive.absorption.fill (preset ("plasterboard").absorption[0]);
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, resistive, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    const auto response = spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 1.0));
    REQUIRE (response.accepted);
    REQUIRE_FALSE (response.lengthTooShort);
    const auto sumAndAverage = [&] (std::span<const double> series, double fs)
    {
        double sum = 0.0;
        for (const auto value : series)
            sum += value;
        double average = 0.0;
        int count = 0;
        for (double f = 30.0; f <= response.band.flatUpperHz; f += 3.0)
        {
            average += std::abs (spatial::test::dtft (series, fs, f));
            ++count;
        }
        return std::pair { std::abs (sum), average / count };
    };
    const auto [dc, average] = sumAndAverage (response.internalSignals[spatial::channelIndex (IrChannel::mono)], response.internalSampleRateHz);
    const auto mono = toDouble (response.channels[spatial::channelIndex (IrChannel::mono)]);
    const auto [cutDc, cutAverage] = sumAndAverage (mono, response.sampleRateHz);
    CAPTURE (dc / average, cutDc / cutAverage);
    CHECK (dc <= 0.01 * average);
}

TEST_CASE ("Wave IR: test 7b: with plasterboard's fitted walls the processed sum decays at the leak pole of the uniform pressure", "[fdtd]")
{
    // PR #21's review (regression test R1, owner's decision 2026-12-07).
    // Plasterboard's fit since LF-Step 2b absorbs at 0 Hz (g0 = 0.0047), but
    // the volume put in leaks out of the walls only through a pole near 0 Hz
    // (about -2 /s here), so the sum of the whole processed series is not
    // yet 0 after the IR's length: what is left is proportional to
    // exp(p T) (hybrid-ir-design.md 3.3, acoustic-model.md 8.11). The sums
    // of a 3 s and a 2 s run are compared with exp(p * 1 s), p from the
    // fitted walls. Tolerance: relative difference 10 %, decided before the
    // run (a throwaway calculation gave 0.138 against 0.137). It catches a
    // change in plasterboard's fit at 0 Hz or in how the processing keeps
    // the sum.
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    const auto shorter = spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 2.0));
    const auto longer = spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 3.0));
    REQUIRE (shorter.accepted);
    REQUIRE (longer.accepted);
    const auto mono = spatial::channelIndex (IrChannel::mono);
    const auto [shorterSum, shorterAverage] =
        sumAndAverageSpectrum (shorter.internalSignals[mono], shorter.internalSampleRateHz, shorter.band.flatUpperHz);
    const auto [longerSum, longerAverage] =
        sumAndAverageSpectrum (longer.internalSignals[mono], longer.internalSampleRateHz, longer.band.flatUpperHz);
    const auto pole = uniformPressureLeakPole (scene, longer);
    const auto expected = std::exp (pole * 1.0);
    const auto ratio = longerSum / shorterSum;
    CAPTURE (pole, expected, ratio, shorterSum / shorterAverage, longerSum / longerAverage);
    REQUIRE (pole < 0.0);
    CHECK (std::abs (ratio / expected - 1.0) <= 0.10);
}

TEST_CASE ("Wave IR: test 7c: with absorber panel walls the processed sum stays within its average spectrum", "[fdtd]")
{
    // PR #21's review (regression test R2, owner's decision 2026-12-07).
    // The absorber panel's fit since LF-Step 2b hardly absorbs at 0 Hz
    // (g0 about 1e-12), so the sum of the whole processed series does not
    // come near 0 (hybrid-ir-design.md 3.3). It must not exceed the average
    // spectrum of
    // the flat band. Tolerance: 1.00 times, decided before the run (a
    // throwaway calculation gave 0.95). It catches a regression that makes
    // the DC of walls with g0 near 0 larger.
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("absorber_panel"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    const auto response = spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 2.0));
    REQUIRE (response.accepted);
    const auto mono = spatial::channelIndex (IrChannel::mono);
    const auto [sum, average] = sumAndAverageSpectrum (response.internalSignals[mono], response.internalSampleRateHz, response.band.flatUpperHz);
    CAPTURE (sum / average, uniformPressureLeakPole (scene, response));
    REQUIRE (average > 0.0);
    CHECK (std::abs (sum) <= 1.00 * average);
}

TEST_CASE ("Wave IR: test 8: only the end fade is applied, short IRs are flagged, and a longer run changes nothing", "[fdtd]")
{
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, {}, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    const auto settings = makeSettings (150.0, 0.3);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
    REQUIRE (response.accepted);

    // The IR is the interpolated series times fs / fs_host (step 5), times
    // the half cosine over the last 20 ms and 1 elsewhere: no other window.
    const auto fs = response.sampleRateHz;
    const spatial::BandLimitedInterpolator interpolator;
    const auto& internal = response.internalSignals[spatial::channelIndex (IrChannel::mono)];
    const auto& mono = response.channels[spatial::channelIndex (IrChannel::mono)];
    const auto total = spatial::irSampleCount (response.timeFrame, fs);
    const auto fade = static_cast<std::size_t> (std::llround (spatial::irFadeOutSeconds * fs));
    const auto rateScale = response.internalSampleRateHz / fs;
    bool same = true;
    for (std::size_t j = 0; j < mono.size(); ++j)
    {
        const auto position = static_cast<double> (response.internalLeadSamples)
                            + (static_cast<double> (j) / fs + response.timeFrame.originSeconds) * response.internalSampleRateHz;
        auto value = rateScale * interpolator.at (internal, position);
        if (j >= total - fade)
            value *= 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (j - (total - fade) + 1) / static_cast<double> (fade)));
        same = same && mono[j] == static_cast<float> (value);
    }
    CHECK (same);

    // A rigid room after 0.3 s has not decayed: flagged.
    CHECK (response.lengthTooShort);
    CHECK (response.tailDecayDb > spatial::WaveImpulseResponseSettings::tailDecayLimitDb);

    // A longer run: the IR's range of the internal series is the same within
    // 1e-5 of its peak (only W_top's stop band, cut off at f_max, reaches
    // past the margin, decayed by its length).
    auto longer = *request;
    longer.durationSeconds += 0.08;
    const auto longResult = spatial::simulateWaveField (longer);
    REQUIRE (longResult.has_value());
    const auto longResponse = spatial::buildWaveImpulseResponse (scene, settings, longer, *longResult);
    REQUIRE (longResponse.accepted);
    for (std::size_t channel = 0; channel < spatial::irChannelCount; ++channel)
    {
        const auto& a = response.internalSignals[channel];
        const auto& b = longResponse.internalSignals[channel];
        REQUIRE (a.size() == b.size());
        double largest = 0.0;
        for (std::size_t i = 0; i < a.size(); ++i)
            largest = std::max (largest, std::abs (a[i] - b[i]));
        CAPTURE (channel, largest, peakMagnitude (a));
        CHECK (largest <= 1e-5 * peakMagnitude (a));
    }

    // A room of very absorbing walls has decayed after 1 s: not flagged.
    const auto absorbing = spatial::makeCustomMaterial ("absorbing", { 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8 }, 0.1);
    const auto dead = makeScene ({ 5.0, 4.0, 3.0 }, absorbing, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    const auto deadResponse = spatial::generateWaveImpulseResponse (dead, makeSettings (150.0, 1.0));
    REQUIRE (deadResponse.accepted);
    CAPTURE (deadResponse.tailDecayDb);
    CHECK_FALSE (deadResponse.lengthTooShort);
}

TEST_CASE ("Wave IR: test 9: more absorption gives a smaller IR (no normalisation)", "[fdtd]")
{
    const auto rigid = spatial::generateWaveImpulseResponse (makeScene ({ 5.0, 4.0, 3.0 }, {}, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 }),
                                                             makeSettings (150.0, 0.5));
    const auto absorbing = spatial::generateWaveImpulseResponse (
        makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 }), makeSettings (150.0, 0.5));
    REQUIRE (rigid.accepted);
    REQUIRE (absorbing.accepted);
    const auto a = toDouble (rigid.channels[0]);
    const auto b = toDouble (absorbing.channels[0]);
    CAPTURE (energy (a), energy (b));
    CHECK (energy (b) < 0.5 * energy (a));
    CHECK (peakMagnitude (a) != 1.0);
    CHECK (peakMagnitude (b) != peakMagnitude (a));
}

TEST_CASE ("Wave IR: test 10: at a node of a mode its peak is lower", "[fdtd]")
{
    // Mode (1, 0, 0) of a 5 m room: 34.3 Hz, a node at x = 2.5 m. At the node
    // its level is at least 6 dB below that at x = 1 m (cos(pi / 5) = 0.81 of
    // the antinode), with the source near a corner.
    const auto settings = makeSettings (120.0, 1.0);
    const auto material = preset ("plasterboard");
    const auto atNode = spatial::generateWaveImpulseResponse (makeScene ({ 5.0, 3.3, 2.7 }, material, { 0.6, 0.5, 0.5 }, { 2.5, 1.2, 1.1 }), settings);
    const auto away = spatial::generateWaveImpulseResponse (makeScene ({ 5.0, 3.3, 2.7 }, material, { 0.6, 0.5, 0.5 }, { 1.0, 1.2, 1.1 }), settings);
    REQUIRE (atNode.accepted);
    REQUIRE (away.accepted);
    const auto c = spatial::Medium().speedOfSound();
    const auto modeHz = c / (2.0 * 5.0);
    const auto level = [&] (const spatial::WaveImpulseResponse& response)
    { return std::abs (spatial::test::dtft (toDouble (response.channels[0]), response.sampleRateHz, modeHz)); };
    CAPTURE (20.0 * std::log10 (level (atNode) / level (away)));
    CHECK (20.0 * std::log10 (level (atNode) / level (away)) <= -6.0);
}

TEST_CASE ("Wave IR: test 11: the stereo points follow the listener and the mono point is the listener's", "[fdtd]")
{
    const auto settings = makeSettings (150.0, 0.1);
    const auto material = preset ("plasterboard");
    // Yaw 0 faces +y: the left ear is towards -x. Yaw 90 faces -x: left is -y.
    for (const auto& [yaw, left] : { std::pair { 0.0, Vec3 { -1.0, 0.0, 0.0 } }, std::pair { 90.0, Vec3 { 0.0, -1.0, 0.0 } } })
    {
        const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, material, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 }, yaw);
        const auto request = spatial::makeWaveFieldRequest (scene, settings);
        REQUIRE (request.has_value());
        REQUIRE (request->receiverPositionsM.size() == 3);
        CAPTURE (yaw);
        CHECK (request->receiverPositionsM[0] == scene.listener.positionM);
        const auto toLeft = request->receiverPositionsM[1] - scene.listener.positionM;
        const auto toRight = request->receiverPositionsM[2] - scene.listener.positionM;
        CHECK (spatial::distance (toLeft, left * 0.085) < 1e-12);
        CHECK (spatial::distance (toRight, left * -0.085) < 1e-12);
    }

    // Near a face the side point is kept 0.1 m inside, and that is recorded.
    const auto nearWall = makeScene ({ 5.0, 4.0, 3.0 }, material, { 3.2, 1.1, 1.3 }, { 0.12, 2.7, 1.5 });
    const auto clamped = spatial::makeWaveFieldRequest (nearWall, settings);
    REQUIRE (clamped.has_value());
    CHECK (clamped->receiverPositionsM[1].x == spatial::minDistanceFromFaceM);

    // The mono channel is the listener's point alone: the side points do not
    // change it (and nothing depends on a playback mode).
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, material, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto request = *spatial::makeWaveFieldRequest (scene, settings);
    const auto three = spatial::simulateWaveField (request);
    request.receiverPositionsM.resize (1);
    const auto one = spatial::simulateWaveField (request);
    REQUIRE (three.has_value());
    REQUIRE (one.has_value());
    // The run lasts to the farthest receiver: compared over the shorter one.
    const auto& centre = one->receiverSignals[0];
    REQUIRE (three->receiverSignals[0].size() >= centre.size());
    CHECK (std::equal (centre.begin(), centre.end(), three->receiverSignals[0].begin()));
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *spatial::makeWaveFieldRequest (scene, settings), *three);
    REQUIRE (response.accepted);
    CHECK_FALSE (response.receivers[1].clamped);
    const auto edge = spatial::generateWaveImpulseResponse (nearWall, settings);
    REQUIRE (edge.accepted);
    CHECK (edge.receivers[1].clamped);
    CHECK_FALSE (edge.receivers[2].clamped);
}

TEST_CASE ("Wave IR: test 11: left plus right loses level as two points in free field do", "[fdtd]")
{
    // The source 1.4 m to the listener's left on the line of the ears, the
    // listener at a cell centre (the two side points are placed alike in
    // their cells). |H_L + H_R| / (2 |H_C|) of the free-field signals follows
    // the spherical waves of the three points within 0.3 dB up to f_max / 2
    // (the spread of the interpolation within a cell there, validation 2,
    // item 7). Above, up to the flat band's top, the linear interpolation of
    // the side points loses more (about 0.4 dB at 0.79 f_max); it is
    // recorded (validation 5.1).
    const auto c = spatial::Medium().speedOfSound();
    const auto scene = makeScene ({ 3.0, 2.2, 2.2 }, {}, { 0.7, 1.1, 1.1 }, { 2.1, 1.1, 1.1 });
    const auto settings = makeSettings (exactSpacingFrequencyHz * c / soundSpeed, 0.1);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    const auto fs = result->sampleRateHz;
    const auto band = bandFor (settings.maximumFrequencyHz);
    const spatial::WaveExcitationRemoval removal (result->excitation, fs, band);
    std::array<std::vector<double>, 3> h;
    std::array<double, 3> distances {};
    for (std::size_t r = 0; r < 3; ++r)
    {
        h[r] = processWhole (removal, spatial::closeFreeFieldReference (result->freeFieldSignals[r], fs, result->freeFieldReferenceSeconds));
        distances[r] = spatial::distance (request->receiverPositionsM[r], scene.source.positionM);
    }
    double worst = 0.0;
    double worstWholeBand = 0.0;
    for (double f = 25.0; f <= band.flatUpperHz; f += 5.0)
    {
        const auto lead = removal.leadSamples();
        const auto measured = std::abs (spectrumAt (h[1], fs, lead, f) + spectrumAt (h[2], fs, lead, f)) / (2.0 * std::abs (spectrumAt (h[0], fs, lead, f)));
        const auto k = 2.0 * std::numbers::pi * f / c;
        const auto expected = std::abs (std::polar (1.0 / distances[1], -k * distances[1]) + std::polar (1.0 / distances[2], -k * distances[2]))
                            / (2.0 / distances[0]);
        const auto errorDb = std::abs (20.0 * std::log10 (measured / expected));
        worstWholeBand = std::max (worstWholeBand, errorDb);
        if (f <= 0.5 * settings.maximumFrequencyHz)
            worst = std::max (worst, errorDb);
    }
    CAPTURE (worst, worstWholeBand);
    CHECK (worst <= 0.3);
}

TEST_CASE ("Wave IR: test 12: the WAV holds the IR's samples exactly", "[fdtd]")
{
    const auto response = spatial::generateWaveImpulseResponse (
        makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 }), makeSettings (150.0, 0.2));
    REQUIRE (response.accepted);
    const auto& left = response.channels[spatial::channelIndex (IrChannel::left)];
    const auto& right = response.channels[spatial::channelIndex (IrChannel::right)];
    const std::vector<std::span<const float>> channels { left, right };
    const auto bytes = spatial::encodeWavFloat32 (channels, response.sampleRateHz);
    // 12 (RIFF) + 26 (fmt) + 12 (fact) + 8 (data header), then interleaved frames.
    const std::size_t data = 12 + 26 + 12 + 8;
    const auto frames = std::max (left.size(), right.size());
    REQUIRE (bytes.size() == data + frames * 2 * 4);
    const auto sample = [&] (std::size_t frame, std::size_t channel)
    {
        const auto at = data + (frame * 2 + channel) * 4;
        const auto bits = static_cast<std::uint32_t> (bytes[at]) | (static_cast<std::uint32_t> (bytes[at + 1]) << 8)
                        | (static_cast<std::uint32_t> (bytes[at + 2]) << 16) | (static_cast<std::uint32_t> (bytes[at + 3]) << 24);
        return std::bit_cast<float> (bits);
    };
    bool same = true;
    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        same = same && sample (frame, 0) == (frame < left.size() ? left[frame] : 0.0f);
        same = same && sample (frame, 1) == (frame < right.size() ? right[frame] : 0.0f);
    }
    CHECK (same);
}

TEST_CASE ("Wave IR: test 15: the energy cut before time 0 is that of the series before alignment", "[fdtd]")
{
    // The floor reflection of test 5 comes 0.45 ms after time 0; its spread
    // reaches before it, so something is cut.
    const auto scene = makeScene ({ 7.0, 6.0, 5.0 }, {}, { 2.5, 3.0, 0.4 }, { 4.5, 3.0, 0.4 });
    const auto response = spatial::generateWaveImpulseResponse (scene, makeSettings (150.0, 0.1));
    REQUIRE (response.accepted);
    for (std::size_t channel = 0; channel < spatial::irChannelCount; ++channel)
    {
        const auto& series = response.internalSignals[channel];
        const auto origin = static_cast<double> (response.internalLeadSamples) + response.timeFrame.originSeconds * response.internalSampleRateHz;
        const auto end = origin + response.timeFrame.lengthSeconds * response.internalSampleRateHz;
        double before = 0.0;
        double within = 0.0;
        for (std::size_t i = 0; i < series.size(); ++i)
        {
            const auto value = series[i] * series[i];
            if (static_cast<double> (i) < origin)
                before += value;
            else if (static_cast<double> (i) < end)
                within += value;
        }
        CAPTURE (channel);
        CHECK_THAT (response.cutBeforeOriginRatio[channel], WithinRel (before / within, 1e-12));
        CHECK (response.cutBeforeOriginRatio[channel] > 0.0);
    }
}

// ---------------------------------------------------------------------------
// The gain at the host's rate and the host's Nyquist frequency (PR #18's
// review; validation 5.1, items 16 and 17).

TEST_CASE ("Wave IR: test 16: a delayed and scaled excitation gives the same known gain at every host rate", "[fdtd]")
{
    // A known amplitude, independent of the wave simulation: the room's
    // signals replaced by the excitation delayed by D samples and scaled by
    // a (0.5, 0.25 and 0.5 / 3 for the three channels), the reference by
    // zeros. Steps 4 and 5 must then give a W_top(f) W_hp(f) e^(-j 2 pi f tau),
    // tau = D / fs - d_direct / c: one path of gain a at tau. The IR's
    // discrete-time Fourier transform at the host's rate, which is the gain
    // of convolving with its samples as they are (the WAV holds them exactly,
    // test 12), equals it in the flat band within 1e-4 of a, at 8, 22.05,
    // 44.1, 48, 96 and 192 kHz. Without the factor fs / fs_host of step 5 it
    // was fs_host / fs times as large.
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto settings = makeSettings (150.0, 0.4);
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    REQUIRE (result->completed);
    const auto fs = result->sampleRateHz;
    const auto origin = spatial::wetTimeFrame (scene, settings.lengthSeconds).originSeconds;
    // The path at 0.15 s: W_top's spread (its half length is 0.093 s here)
    // and the high-pass's tail stay within the IR, before the end fade.
    const auto delaySamples = static_cast<std::size_t> (std::llround ((0.15 + origin) * fs));
    const auto tauSeconds = static_cast<double> (delaySamples) / fs - origin;
    const auto gain = [] (std::size_t channel) { return 0.5 / static_cast<double> (channel + 1); };
    for (std::size_t channel = 0; channel < spatial::irChannelCount; ++channel)
    {
        auto& room = result->receiverSignals[channel];
        REQUIRE (room.size() >= delaySamples + result->excitation.size());
        std::fill (room.begin(), room.end(), 0.0);
        for (std::size_t n = 0; n < result->excitation.size(); ++n)
            room[delaySamples + n] = gain (channel) * result->excitation[n];
        std::fill (result->freeFieldSignals[channel].begin(), result->freeFieldSignals[channel].end(), 0.0);
    }

    const auto taps = spatial::waveTopWeightTaps (fs, settings.maximumFrequencyHz);
    for (const auto rate : { 8000.0, 22050.0, 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        settings.sampleRateHz = rate;
        const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
        REQUIRE (response.accepted);
        REQUIRE (response.sampleRateHz == rate);
        for (std::size_t channel = 0; channel < spatial::irChannelCount; ++channel)
        {
            const auto ir = toDouble (response.channels[channel]);
            double largestError = 0.0;
            for (double f = 25.0; f <= response.band.flatUpperHz; f += 5.0)
            {
                const auto expected = gain (channel) * topWeightAt (taps, fs, f) * spatial::waveHighPassResponse (f, fs, settings.lowerEdgeHz)
                                    * std::polar (1.0, -2.0 * std::numbers::pi * f * tauSeconds);
                largestError = std::max (largestError, std::abs (spatial::test::dtft (ir, rate, f) - expected));
            }
            CAPTURE (rate, channel, largestError / gain (channel));
            CHECK (largestError <= 1e-4 * gain (channel));
        }
    }
}

TEST_CASE ("Wave IR: test 17: an upper edge above half the host rate is refused", "[fdtd]")
{
    // Above the host's Nyquist frequency the conversion would fold the band
    // back (hybrid-ir-design.md 3.2). Such settings are refused before any
    // simulation, and a result whose f_max does not fit the host's rate is
    // not built. Up to half the rate is accepted. The rate is clamped like
    // clampSampleRate (8 to 384 kHz; NaN becomes 8 kHz).
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    CHECK (spatial::waveBandFitsSampleRate (4000.0, 8000.0));
    CHECK_FALSE (spatial::waveBandFitsSampleRate (std::nextafter (4000.0, 5000.0), 8000.0));
    CHECK (spatial::waveBandFitsSampleRate (4000.0, 1000.0));
    CHECK_FALSE (spatial::waveBandFitsSampleRate (5000.0, 1000.0));
    CHECK (spatial::waveBandFitsSampleRate (4000.0, nan));
    CHECK (spatial::waveBandFitsSampleRate (192000.0, 1.0e9));
    CHECK_FALSE (spatial::waveBandFitsSampleRate (192001.0, 1.0e9));
    CHECK_FALSE (spatial::waveBandFitsSampleRate (0.0, 48000.0));
    CHECK_FALSE (spatial::waveBandFitsSampleRate (nan, 48000.0));

    // The reviewer's example: 5 kHz at an 8 kHz output.
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto settings = makeSettings (5000.0, 0.1);
    settings.sampleRateHz = 8000.0;
    CHECK_FALSE (spatial::makeWaveFieldRequest (scene, settings).has_value());
    CHECK_FALSE (spatial::generateWaveImpulseResponse (scene, settings).accepted);
    settings.maximumFrequencyHz = 4000.0;
    CHECK (spatial::makeWaveFieldRequest (scene, settings).has_value());

    // A result of f_max 150 Hz is built at 8 kHz. To reach the build's own
    // check without a simulation at 4 kHz, the same signals are given the
    // rate of such a simulation (60 kHz, about 14.6 f_max): with f_max 4 kHz
    // they are built, with 4.1 kHz they are not. Only the check refuses it
    // (an f_max above the simulation's Nyquist frequency would also be
    // refused by W_top, so the result's own rate is not used for this).
    settings = makeSettings (150.0, 0.1);
    settings.sampleRateHz = 8000.0;
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    CHECK (spatial::buildWaveImpulseResponse (scene, settings, *request, *result).accepted);
    auto relabelled = *result;
    relabelled.sampleRateHz = 60000.0;
    relabelled.validBandUpperHz = 4000.0;
    CHECK (spatial::buildWaveImpulseResponse (scene, settings, *request, relabelled).accepted);
    relabelled.validBandUpperHz = 4100.0;
    CHECK_FALSE (spatial::buildWaveImpulseResponse (scene, settings, *request, relabelled).accepted);
}

// ---------------------------------------------------------------------------
// The result as a whole.

TEST_CASE ("Wave IR: the result describes its band, time frame, receivers and reference", "[fdtd]")
{
    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto settings = makeSettings (150.0, 0.2);
    settings.sampleRateHz = 1e9; // clamped
    const auto request = spatial::makeWaveFieldRequest (scene, settings);
    REQUIRE (request.has_value());
    CHECK (request->freeFieldReference);
    CHECK (request->freeFieldTailMultiple == 1.0);
    CHECK (request->maximumFrequencyHz == 150.0);
    CHECK (request->speedOfSoundMetresPerSecond == scene.medium.speedOfSound());
    const auto result = spatial::simulateWaveField (*request);
    REQUIRE (result.has_value());
    const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *result);
    REQUIRE (response.accepted);

    CHECK (response.sampleRateHz == spatial::clampSampleRate (1e9));
    const auto frame = spatial::wetTimeFrame (scene, 0.2);
    CHECK (response.timeFrame.originSeconds == frame.originSeconds);
    CHECK (response.timeFrame.lengthSeconds == frame.lengthSeconds);
    CHECK (response.band.lowerHz == 20.0);
    CHECK (response.band.flatUpperHz == spatial::WaveTopWeightShape::flatUpperRatio * 150.0);
    CHECK (response.band.upperHz == 150.0);
    for (const auto& channel : response.channels)
        CHECK (channel.size() <= spatial::irSampleCount (frame, response.sampleRateHz));
    CHECK (response.internalSampleRateHz == result->sampleRateHz);
    CHECK (response.referenceSeconds == result->freeFieldReferenceSeconds);
    CHECK (response.referenceTailSeconds == result->freeFieldTailSeconds);
    CHECK (response.referenceGrid.cellCount == result->freeFieldGrid.cellCount);
    CHECK (response.grid.cellCount == result->grid.cellCount);
    for (std::size_t c = 0; c < 3; ++c)
        CHECK (response.receivers[c].positionM == request->receiverPositionsM[c]);

    // The run reaches past the IR by W_top's half length, the interpolation
    // and 64 samples.
    const spatial::WaveExcitationRemoval removal (result->excitation, result->sampleRateHz, response.band);
    CHECK_THAT (request->durationSeconds,
                WithinAbs (frame.lengthSeconds + static_cast<double> (removal.topHalfLength() + spatial::BandLimitedInterpolator::defaultHalfWidth + 64) / result->sampleRateHz,
                           1e-12));
    CHECK (response.internalLeadSamples == removal.leadSamples());

    // The same scene gives the same IR.
    const auto again = spatial::buildWaveImpulseResponse (scene, settings, *request, *spatial::simulateWaveField (*request));
    CHECK (again.channels == response.channels);
}

TEST_CASE ("Wave IR: scenes outside the constraints, invalid settings and stopped runs give no IR", "[fdtd]")
{
    const auto settings = makeSettings (150.0, 0.1);
    const auto tooClose = makeScene ({ 5.0, 4.0, 3.0 }, {}, { 1.2, 1.1, 1.3 }, { 1.25, 1.1, 1.3 });
    CHECK_FALSE (spatial::makeWaveFieldRequest (tooClose, settings).has_value());
    CHECK_FALSE (spatial::generateWaveImpulseResponse (tooClose, settings).accepted);

    const auto scene = makeScene ({ 5.0, 4.0, 3.0 }, {}, { 1.2, 1.1, 1.3 }, { 3.6, 2.7, 1.5 });
    auto invalid = settings;
    invalid.maximumFrequencyHz = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE (spatial::generateWaveImpulseResponse (scene, invalid).accepted);

    std::size_t asked = 0;
    std::vector<double> fractions;
    const auto stopped = spatial::generateWaveImpulseResponse (scene, settings, [&] { return ++asked < 100; }, [&] (double f) { fractions.push_back (f); });
    CHECK_FALSE (stopped.accepted);
    CHECK (stopped.channels[0].empty());
    CHECK_FALSE (fractions.empty());
}
