#include <spatial/AcousticAnalyzer.h>
#include <spatial/BandSplit.h>
#include <spatial/Fft.h>
#include <spatial/IrChannel.h>
#include <spatial/LateReverb.h>
#include <spatial/RandomStream.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::EnergyHistogram;
using spatial::IrChannel;
using spatial::LateReverbSettings;
using spatial::SimulationBands;
using spatial::simulationBandCount;

// The re-analysis tests of acoustic-model.md 5.4 (conditions 1-7; 8 is a
// report in tests/bench). The seeds are fixed, so every result is the same
// on every run; the tolerances are those of the design.

namespace
{
constexpr double binWidthSeconds = 0.001;
constexpr double speedOfSound = 343.2;

EnergyHistogram makeHistogram (double lengthSeconds, const std::function<SimulationBands (double)>& energy)
{
    const auto bins = static_cast<std::size_t> (std::ceil (lengthSeconds / binWidthSeconds - 1e-9));
    EnergyHistogram histogram (bins, binWidthSeconds);
    for (std::size_t bin = 0; bin < bins; ++bin)
        for (const auto channel : spatial::allIrChannels)
            histogram.add (channel, bin, energy ((static_cast<double> (bin) + 0.5) * binWidthSeconds));
    return histogram;
}

SimulationBands flat (double value)
{
    SimulationBands bands;
    bands.fill (value);
    return bands;
}

SimulationBands only (std::size_t band, double value)
{
    SimulationBands bands {};
    bands[band] = value;
    return bands;
}

LateReverbSettings settingsFor (double volumeM3, double originSeconds, double lengthSeconds, std::uint64_t seed = 1)
{
    LateReverbSettings settings;
    settings.sampleRateHz = 48000.0;
    settings.timeFrame.originSeconds = originSeconds;
    settings.timeFrame.lengthSeconds = lengthSeconds;
    settings.roomVolumeM3 = volumeM3;
    settings.speedOfSoundMetresPerSecond = speedOfSound;
    settings.seed = seed;
    return settings;
}

double sumSquares (std::span<const float> samples, std::size_t first = 0, std::size_t end = SIZE_MAX)
{
    auto sum = 0.0;
    for (auto n = first; n < std::min (end, samples.size()); ++n)
        sum += static_cast<double> (samples[n]) * static_cast<double> (samples[n]);
    return sum;
}

std::size_t sampleAt (double seconds, double sampleRateHz)
{
    return static_cast<std::size_t> (std::llround (seconds * sampleRateHz));
}

double decibels (double ratio)
{
    return 10.0 * std::log10 (ratio);
}

std::vector<std::complex<double>> spectrum (std::span<const float> samples)
{
    const auto size = spatial::nextPowerOfTwo (samples.size());
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    std::vector<std::complex<double>> bins (size);
    for (std::size_t n = 0; n < samples.size(); ++n)
        bins[n] = static_cast<double> (samples[n]);
    fft.forward (bins);
    return bins;
}

struct LineFit
{
    double slope = 0.0;
    double intercept = 0.0;
};

LineFit fitLine (const std::vector<double>& x, const std::vector<double>& y)
{
    const auto n = static_cast<double> (x.size());
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i)
    {
        sx += x[i];
        sy += y[i];
        sxx += x[i] * x[i];
        sxy += x[i] * y[i];
    }
    const auto slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    return { slope, (sy - slope * sx) / n };
}
} // namespace

TEST_CASE ("The late reverberation band filters add up to 1 and pass their own band", "[core][late]")
{
    for (auto frequencyHz = 1.0; frequencyHz < 48000.0; frequencyHz *= 1.01)
    {
        const auto weights = spatial::lateReverbBandWeights (frequencyHz);
        auto total = 0.0;
        for (const auto weight : weights)
        {
            CHECK (weight >= 0.0);
            CHECK (weight <= 1.0);
            total += weight;
        }
        CHECK_THAT (total, WithinAbs (1.0, 1e-12));
    }
    for (std::size_t band = 0; band < simulationBandCount; ++band)
        CHECK (spatial::lateReverbBandWeights (spatial::exactBandFrequenciesHz[band])[band] == 1.0);
    CHECK (spatial::lateReverbBandWeights (0.0)[0] == 1.0);

    // An impulse split into the 8 bands and added up again is the impulse.
    constexpr std::size_t size = 4096;
    constexpr double sampleRate = 48000.0;
    std::vector<std::complex<double>> impulse (size);
    impulse[100] = 1.0;
    const spatial::Fft fft (12);
    fft.forward (impulse);
    std::vector<double> total (size, 0.0);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        auto bandBins = impulse;
        for (std::size_t k = 0; k < size; ++k)
            bandBins[k] *= spatial::lateReverbBandWeights (static_cast<double> (std::min (k, size - k)) * sampleRate / size)[band];
        fft.inverse (bandBins);
        for (std::size_t n = 0; n < size; ++n)
            total[n] += bandBins[n].real();
    }
    for (std::size_t n = 0; n < size; ++n)
        CHECK_THAT (total[n], WithinAbs (n == 100 ? 1.0 : 0.0, 1e-12));
}

TEST_CASE ("The band power fractions are the mean of H_b squared up to fs / 2", "[core][late]")
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sampleRate);
        const auto beta = spatial::bandPowerFractions (sampleRate);
        constexpr int points = 400000;
        SimulationBands expected {};
        for (int i = 0; i < points; ++i)
        {
            const auto weights = spatial::lateReverbBandWeights ((i + 0.5) * 0.5 * sampleRate / points);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                expected[band] += weights[band] * weights[band] / points;
        }
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            CHECK_THAT (beta[band], WithinRel (expected[band], 1e-4));
    }
}

TEST_CASE ("The pulse rate grows with t squared up to its maximum", "[core][late]")
{
    constexpr double volume = 1000.0;
    const auto a = 4.0 * std::numbers::pi * speedOfSound * speedOfSound * speedOfSound / volume;
    CHECK_THAT (spatial::pulseRatePerSecond (0.05, volume, speedOfSound, 10000.0), WithinRel (a * 0.05 * 0.05, 1e-12));
    CHECK (spatial::pulseRatePerSecond (0.5, volume, speedOfSound, 10000.0) == 10000.0);
    CHECK (spatial::pulseRatePerSecond (0.0, volume, speedOfSound, 10000.0) == 0.0);

    // The integral: a t^3 / 3 up to t_sat = sqrt(mu_max / a), linear after.
    const auto saturation = std::sqrt (10000.0 / a);
    CHECK_THAT (spatial::expectedPulseCount (0.0, 0.1, volume, speedOfSound, 10000.0), WithinRel (a * 0.001 / 3.0, 1e-12));
    CHECK_THAT (spatial::expectedPulseCount (0.0, 1.0, volume, speedOfSound, 10000.0),
                WithinRel (a * saturation * saturation * saturation / 3.0 + 10000.0 * (1.0 - saturation), 1e-12));
}

TEST_CASE ("The pulse train has the expected number of pulses of either sign", "[core][late]")
{
    for (const auto volume : { 30.0, 1000.0, 100000.0 })
    {
        CAPTURE (volume);
        const auto settings = settingsFor (volume, 0.02, 3.0);
        const auto train = spatial::poissonPulseTrain (settings, spatial::carrierStreamBase);
        const auto expected = spatial::expectedPulseCount (0.02, 3.02, volume, speedOfSound, 10000.0);
        CHECK (std::abs (static_cast<double> (train.pulseCount) - expected) < 4.0 * std::sqrt (expected));

        // Each pulse is +-1; two in one sample add up.
        auto sum = 0.0;
        auto squares = 0.0;
        for (const auto sample : train.samples)
        {
            CHECK (sample == std::round (sample));
            sum += sample;
            squares += sample * sample;
        }
        const auto count = static_cast<double> (train.pulseCount);
        CHECK (std::abs (sum) < 4.0 * std::sqrt (count));
        CHECK (std::abs (squares - count) < 4.0 * std::sqrt (2.0 * count));

        // Before saturation the counts follow the cubic integral.
        const auto first = spatial::expectedPulseCount (0.02, 0.12, volume, speedOfSound, 10000.0);
        auto counted = 0.0;
        for (auto n = std::size_t { 0 }; n < sampleAt (0.1, 48000.0); ++n)
            counted += std::abs (train.samples[n]);
        CHECK (std::abs (counted - first) < 4.0 * std::sqrt (first) + 1.0);
    }

    // The same seed and stream give the same train; other streams differ.
    const auto settings = settingsFor (1000.0, 0.02, 1.0);
    const auto a = spatial::poissonPulseTrain (settings, spatial::carrierStreamBase);
    CHECK (a.samples == spatial::poissonPulseTrain (settings, spatial::carrierStreamBase).samples);
    CHECK (a.samples != spatial::poissonPulseTrain (settings, spatial::carrierStreamBase + 1).samples);
    CHECK (a.samples != spatial::poissonPulseTrain (settingsFor (1000.0, 0.02, 1.0, 2), spatial::carrierStreamBase).samples);
}

TEST_CASE ("The interaural correlation is the diffuse field value, without negative values", "[core][late]")
{
    const auto rho = spatial::interauralCorrelation (0.17, speedOfSound);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto x = 2.0 * std::numbers::pi * spatial::exactBandFrequenciesHz[band] * 0.17 / speedOfSound;
        CHECK_THAT (rho[band], WithinAbs (std::max (0.0, std::sin (x) / x), 1e-12));
    }
    CHECK_THAT (rho[0], WithinAbs (0.975, 0.001));
    CHECK_THAT (rho[1], WithinAbs (0.901, 0.001));
    CHECK (rho[4] == 0.0);
    CHECK (spatial::interauralCorrelation (0.0, speedOfSound)[7] == 1.0);
}

TEST_CASE ("The smoothing windows follow the band width", "[core][late]")
{
    CHECK_THAT (spatial::smoothingWindowSeconds (0), WithinRel (std::sqrt (2.0) / spatial::exactBandFrequenciesHz[0], 1e-12));
    CHECK (spatial::smoothingWindowSeconds (7) == LateReverbSettings::minSmoothingSeconds);
    // At 1 ms bins: 11 bins at 125 Hz, 5 at 250 Hz, 3 from 500 Hz up.
    CHECK (spatial::smoothingHalfWidthBins (0, binWidthSeconds) == 5);
    CHECK (spatial::smoothingHalfWidthBins (1, binWidthSeconds) == 2);
    for (std::size_t band = 2; band < simulationBandCount; ++band)
        CHECK (spatial::smoothingHalfWidthBins (band, binWidthSeconds) == 1);
}

TEST_CASE ("The late reverberation is deterministic and follows each channel's histogram", "[core][late]")
{
    const auto histogram = makeHistogram (0.5, [] (double) { return flat (1e-6); });
    const auto settings = settingsFor (1000.0, 0.02, 0.5);
    const auto first = spatial::renderLateReverb (histogram, settings);
    const auto second = spatial::renderLateReverb (histogram, settings);
    CHECK (first.channels == second.channels);
    CHECK (first.channels[0] != spatial::renderLateReverb (histogram, settingsFor (1000.0, 0.02, 0.5, 2)).channels[0]);

    for (const auto& channel : first.channels)
    {
        CHECK (channel.size() <= spatial::irSampleCount (settings.timeFrame, settings.sampleRateHz));
        CHECK (! channel.empty());
    }
    CHECK (first.channels[1] != first.channels[2]);
    CHECK_THAT (first.statistics.histogramEnergy[0][3], WithinRel (1e-6 * 500.0, 1e-9));
    CHECK (first.statistics.denseFromSeconds > 0.11);
    CHECK (first.statistics.denseFromSeconds < 0.13);

    // Only the mono histogram filled: left and right stay silent.
    EnergyHistogram monoOnly (500, binWidthSeconds);
    for (std::size_t bin = 0; bin < 500; ++bin)
        monoOnly.add (IrChannel::mono, bin, flat (1e-6));
    const auto mono = spatial::renderLateReverb (monoOnly, settings);
    CHECK (! mono.channels[0].empty());
    CHECK (mono.channels[1].empty());
    CHECK (mono.channels[2].empty());

    // An empty histogram gives silence.
    const auto silent = spatial::renderLateReverb (EnergyHistogram {}, settings);
    for (const auto& channel : silent.channels)
        CHECK (channel.empty());
}

TEST_CASE ("Condition 1: a constant histogram gives the same energy in every window", "[core][late][reanalysis]")
{
    // Dense part: 50 ms windows after the rate reaches mu_max, +-0.5 dB.
    // Sparse part: 100 ms windows before it, +-1.5 dB; the energy of bins
    // whose window held no pulse is lost and reported.
    constexpr double energy = 1e-6;
    constexpr double sampleRate = 48000.0;
    struct Room
    {
        double volumeM3;
        double originSeconds;
        double lengthSeconds;
    };
    for (const auto room : { Room { 30.0, 0.01, 1.0 }, Room { 1000.0, 0.02, 3.0 }, Room { 100000.0, 0.03, 3.0 } })
    {
        CAPTURE (room.volumeM3);
        const auto histogram = makeHistogram (room.lengthSeconds, [] (double) { return flat (energy); });
        const auto late = spatial::renderLateReverb (histogram, settingsFor (room.volumeM3, room.originSeconds, room.lengthSeconds));
        const auto& samples = late.channels[spatial::channelIndex (IrChannel::mono)];
        const auto dense = late.statistics.denseFromSeconds;

        auto windows = 0;
        for (auto start = std::ceil ((dense + 0.02) / 0.05) * 0.05; start + 0.05 <= room.lengthSeconds - 0.05; start += 0.05)
        {
            CAPTURE (start);
            const auto level = decibels (sumSquares (samples, sampleAt (start, sampleRate), sampleAt (start + 0.05, sampleRate)) / (energy * 50.0));
            CHECK (std::abs (level) < 0.5);
            ++windows;
        }
        CHECK (windows >= 15);

        for (auto start = 0.0; start < dense && start + 0.1 <= room.lengthSeconds - 0.05; start += 0.1)
        {
            CAPTURE (start);
            const auto level = decibels (sumSquares (samples, sampleAt (start, sampleRate), sampleAt (start + 0.1, sampleRate)) / (energy * 100.0));
            CHECK (std::abs (level) < 1.5);
        }

        const auto lost = late.statistics.unrepresentedEnergy[0][0] / late.statistics.histogramEnergy[0][0];
        if (room.volumeM3 < 10000.0)
            CHECK (lost == 0.0);
        else
            CHECK (lost < 0.02);
    }
}

TEST_CASE ("Condition 2: a constant histogram gives a flat spectrum", "[core][late][reanalysis]")
{
    // Third-octave power from 125 Hz to 16 kHz within +-1 dB of the mean.
    constexpr double sampleRate = 48000.0;
    const auto histogram = makeHistogram (10.0, [] (double) { return flat (1e-6); });
    const auto late = spatial::renderLateReverb (histogram, settingsFor (1000.0, 0.02, 10.0));
    const auto bins = spectrum (late.channels[0]);
    const auto size = bins.size();

    std::vector<double> levels;
    for (int k = -9; k <= 12; ++k)
    {
        const auto centreHz = 1000.0 * std::pow (2.0, k / 3.0);
        const auto lowHz = centreHz * std::pow (2.0, -1.0 / 6.0);
        const auto highHz = centreHz * std::pow (2.0, 1.0 / 6.0);
        auto power = 0.0;
        auto count = 0;
        for (std::size_t i = 1; i < size / 2; ++i)
        {
            const auto frequencyHz = static_cast<double> (i) * sampleRate / static_cast<double> (size);
            if (frequencyHz >= lowHz && frequencyHz < highHz)
            {
                power += std::norm (bins[i]);
                ++count;
            }
        }
        levels.push_back (decibels (power / count));
    }
    auto mean = 0.0;
    for (const auto level : levels)
        mean += level / static_cast<double> (levels.size());
    for (std::size_t i = 0; i < levels.size(); ++i)
    {
        CAPTURE (i);
        CHECK (std::abs (levels[i] - mean) < 1.0);
    }
}

TEST_CASE ("Condition 3: one band alone gives beta_b times its energy", "[core][late][reanalysis]")
{
    constexpr double energy = 1e-6;
    constexpr double lengthSeconds = 4.0;
    const auto beta = spatial::bandPowerFractions (48000.0);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band);
        const auto histogram = makeHistogram (lengthSeconds, [band] (double) { return only (band, energy); });
        const auto late = spatial::renderLateReverb (histogram, settingsFor (1000.0, 0.02, lengthSeconds));
        const auto expected = beta[band] * energy * static_cast<double> (histogram.binCount());
        CHECK (std::abs (decibels (sumSquares (late.channels[0]) / expected)) < 0.5);
    }
}

TEST_CASE ("Condition 4: an exponential decay keeps its slope and level", "[core][late][reanalysis]")
{
    // A line through the levels of 50 ms windows of the waveform and of the
    // histogram, from 20 ms after the dense part starts: slope within 2 %,
    // level at t = 0 within 0.5 dB.
    constexpr double sampleRate = 48000.0;
    struct Case
    {
        double reverberationSeconds;
        double volumeM3;
    };
    for (const auto test : { Case { 0.5, 1000.0 }, Case { 2.0, 1000.0 }, Case { 8.0, 1000.0 }, Case { 2.0, 100000.0 } })
    {
        CAPTURE (test.reverberationSeconds, test.volumeM3);
        const auto lengthSeconds = std::min (10.0, 1.2 * test.reverberationSeconds + 0.5);
        const auto decayDbPerSecond = 60.0 / test.reverberationSeconds;
        const auto histogram = makeHistogram (lengthSeconds, [&] (double t) { return flat (1e-6 * std::pow (10.0, -decayDbPerSecond * t / 10.0)); });
        const auto late = spatial::renderLateReverb (histogram, settingsFor (test.volumeM3, 0.02, lengthSeconds));

        std::vector<double> times, waveLevels, histogramLevels;
        for (auto start = late.statistics.denseFromSeconds + 0.02; start + 0.05 <= lengthSeconds - 0.1; start += 0.05)
        {
            times.push_back (start + 0.025);
            waveLevels.push_back (decibels (sumSquares (late.channels[0], sampleAt (start, sampleRate), sampleAt (start + 0.05, sampleRate))));
            auto sum = 0.0;
            for (auto bin = sampleAt (start, 1000.0); bin < sampleAt (start + 0.05, 1000.0); ++bin)
                sum += histogram.at (IrChannel::mono, bin)[0];
            histogramLevels.push_back (decibels (sum));
        }
        REQUIRE (times.size() >= 10);
        const auto wave = fitLine (times, waveLevels);
        const auto expected = fitLine (times, histogramLevels);
        CHECK (std::abs (wave.slope / expected.slope - 1.0) < 0.02);
        CHECK (std::abs (wave.intercept - expected.intercept) < 0.5);
    }
}

TEST_CASE ("Condition 5: each band keeps its own reverberation time", "[core][late][reanalysis]")
{
    // Exponential decays with a different RT60 in every band, T30 measured by
    // the analyzer (acoustic-model.md 6): the mean over 8 seeds within 5 % of
    // the input. Two profiles: a gentle one (neighbouring bands differ by at
    // most 9 %) and a hall (up to 43 % between 4 and 8 kHz). Steeper steps
    // between neighbours bias the shorter band upwards: the next test.
    constexpr double sampleRate = 48000.0;
    struct Profile
    {
        SimulationBands reverberationSeconds;
        double lengthSeconds;
        double volumeM3;
    };
    const Profile gentle { { 1.6, 1.55, 1.5, 1.45, 1.4, 1.3, 1.2, 1.1 }, 2.5, 2000.0 };
    const Profile hall { { 2.4, 2.2, 2.0, 1.8, 1.6, 1.3, 1.0, 0.7 }, 3.0, 5000.0 };
    for (const auto& profile : { gentle, hall })
    {
        const auto histogram = makeHistogram (profile.lengthSeconds, [&] (double t) {
            SimulationBands bands;
            for (std::size_t band = 0; band < simulationBandCount; ++band)
                bands[band] = 1e-6 * std::pow (10.0, -6.0 * t / profile.reverberationSeconds[band]);
            return bands;
        });
        constexpr int seeds = 8;
        SimulationBands mean {};
        for (std::uint64_t seed = 1; seed <= seeds; ++seed)
        {
            const auto late = spatial::renderLateReverb (histogram, settingsFor (profile.volumeM3, 0.02, profile.lengthSeconds, seed));
            const auto decay = spatial::analyzeDecay (late.channels[0], sampleRate, profile.lengthSeconds);
            for (std::size_t band = 0; band < simulationBandCount; ++band)
            {
                CAPTURE (seed, band);
                REQUIRE (decay.bands[band].t30Seconds.has_value());
                mean[band] += *decay.bands[band].t30Seconds / seeds;
            }
        }
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CAPTURE (band, mean[band], profile.reverberationSeconds[band]);
            CHECK (std::abs (mean[band] / profile.reverberationSeconds[band] - 1.0) < 0.05);
        }
    }
}

TEST_CASE ("Condition 5 with a steep step: the bands decay like an ideal band split", "[core][late][reanalysis]")
{
    // RT60 0.95 s up to 2 kHz and 0.30 s from 4 kHz (V = 300 m3), a step
    // far steeper than the profiles above. The analyzer gives the 4 kHz band
    // a T30 of about 2.3 times the input: around the edge at 2.82 kHz the
    // band filters of the synthesis and of the analysis overlap, and the
    // 2 kHz decay takes over the end of the 4 kHz EDC (known-limitations.md
    // 2.4). An ideal signal shows the same: white noise split by the same
    // band filters, each band with its exact exponential envelope. Comparing
    // with it shows what the pulse carrier and the gains add; the overlap of
    // the band filters is watched by an upper bound. Means over 8 seeds: in
    // the 4 kHz band the late reverberation within 10 % of the ideal signal
    // and below 2.5 times the input (so that a larger error shows up), in
    // the other bands within 5 % of the input.
    constexpr double sampleRate = 48000.0;
    constexpr double origin = 0.02;
    constexpr double lengthSeconds = 1.2;
    constexpr std::size_t stepBand = 5;
    const SimulationBands reverberationSeconds { 0.95, 0.95, 0.95, 0.95, 0.95, 0.3, 0.3, 0.3 };
    const auto histogram = makeHistogram (lengthSeconds, [&] (double t) {
        SimulationBands bands;
        for (std::size_t band = 0; band < simulationBandCount; ++band)
            bands[band] = 1e-6 * std::pow (10.0, -6.0 * t / reverberationSeconds[band]);
        return bands;
    });

    const auto samples = static_cast<std::size_t> (std::llround (lengthSeconds * sampleRate));
    const auto fftSize = spatial::nextPowerOfTwo (2 * samples);
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (fftSize)));
    std::vector<SimulationBands> weights (fftSize / 2 + 1);
    for (std::size_t k = 0; k < weights.size(); ++k)
        weights[k] = spatial::lateReverbBandWeights (static_cast<double> (k) * sampleRate / static_cast<double> (fftSize));
    const auto ideal = [&] (std::uint64_t seed) {
        spatial::RandomStream random (seed, 0);
        std::vector<std::complex<double>> noise (fftSize);
        for (std::size_t n = 0; n < samples; ++n)
            noise[n] = 2.0 * random.nextDouble() - 1.0;
        fft.forward (noise);
        std::vector<double> sum (samples, 0.0);
        std::vector<std::complex<double>> band (fftSize);
        for (std::size_t b = 0; b < simulationBandCount; ++b)
        {
            for (std::size_t k = 0; k < fftSize; ++k)
                band[k] = noise[k] * weights[std::min (k, fftSize - k)][b];
            fft.inverse (band);
            // Histogram bin k covers t_wet = k dt .. (k + 1) dt, as sample n
            // covers t_wet = n / fs.
            for (std::size_t n = 0; n < samples; ++n)
            {
                const auto t = static_cast<double> (n) / sampleRate;
                sum[n] += std::pow (10.0, -3.0 * t / reverberationSeconds[b]) * band[n].real();
            }
        }
        spatial::applyIrFadeOut (sum, sampleRate);
        std::vector<float> waveform (samples);
        for (std::size_t n = 0; n < samples; ++n)
            waveform[n] = static_cast<float> (sum[n]);
        return waveform;
    };

    constexpr int seeds = 8;
    SimulationBands lateMean {};
    SimulationBands idealMean {};
    for (std::uint64_t seed = 1; seed <= seeds; ++seed)
    {
        const auto late = spatial::renderLateReverb (histogram, settingsFor (300.0, origin, lengthSeconds, seed));
        const auto lateDecay = spatial::analyzeDecay (late.channels[0], sampleRate, lengthSeconds);
        const auto idealDecay = spatial::analyzeDecay (ideal (seed), sampleRate, lengthSeconds);
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CAPTURE (seed, band);
            REQUIRE (lateDecay.bands[band].t30Seconds.has_value());
            REQUIRE (idealDecay.bands[band].t30Seconds.has_value());
            lateMean[band] += *lateDecay.bands[band].t30Seconds / reverberationSeconds[band] / seeds;
            idealMean[band] += *idealDecay.bands[band].t30Seconds / reverberationSeconds[band] / seeds;
        }
    }
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band, lateMean[band], idealMean[band]);
        if (band == stepBand)
        {
            CHECK (std::abs (lateMean[band] / idealMean[band] - 1.0) < 0.1);
            CHECK (lateMean[band] < 2.5);
        }
        else
        {
            CHECK (std::abs (lateMean[band] - 1.0) < 0.05);
        }
    }
}

TEST_CASE ("Condition 6: a reflection as a histogram value has the energy of the image source", "[core][late][reanalysis]")
{
    // One reflection of amplitude a in every band, rendered by the early
    // reflection renderer and given to the late reverberation as a^2 in its
    // bin. The mean energy over 8 seeds: +-0.5 dB where the carrier is
    // dense, +-1.5 dB where it is sparse (V = 100000 m3 at 0.2 s). A single
    // seed varies more, because the few pulses near the bin do not spread
    // their power evenly over the bands (known-limitations.md).
    constexpr double amplitude = 0.01;
    constexpr double origin = 0.02;
    struct Case
    {
        double volumeM3;
        double arrivalSeconds;
        double toleranceDb;
    };
    for (const auto test : { Case { 30.0, 0.3, 0.5 }, Case { 1000.0, 0.5, 0.5 }, Case { 100000.0, 1.8, 0.5 }, Case { 100000.0, 0.2, 1.5 } })
    {
        CAPTURE (test.volumeM3, test.arrivalSeconds);
        const auto lengthSeconds = test.arrivalSeconds + 0.1;

        spatial::ImageSource image;
        image.order = 1;
        image.arrivalTimeSeconds = origin + test.arrivalSeconds;
        image.amplitude.fill (amplitude);
        spatial::ReflectionRenderSettings renderSettings;
        renderSettings.sampleRateHz = 48000.0;
        renderSettings.timeFrame = { origin, lengthSeconds };
        const auto early = spatial::renderReflections (std::span<const spatial::ImageSource> (&image, 1), renderSettings);
        const auto earlyEnergy = sumSquares (early);

        const auto bin = static_cast<std::size_t> (test.arrivalSeconds / binWidthSeconds);
        const auto histogram = makeHistogram (lengthSeconds, [&] (double t) {
            return static_cast<std::size_t> (t / binWidthSeconds) == bin ? flat (amplitude * amplitude) : SimulationBands {};
        });
        auto lateEnergy = 0.0;
        constexpr int seeds = 8;
        for (std::uint64_t seed = 1; seed <= seeds; ++seed)
            lateEnergy += sumSquares (spatial::renderLateReverb (histogram, settingsFor (test.volumeM3, origin, lengthSeconds, seed)).channels[0]) / seeds;
        CHECK (std::abs (decibels (lateEnergy / earlyEnergy)) < test.toleranceDb);
    }
}

TEST_CASE ("Condition 7: left plus right follows the designed correlation", "[core][late][reanalysis]")
{
    constexpr double energy = 1e-6;
    constexpr double lengthSeconds = 4.0;
    const auto beta = spatial::bandPowerFractions (48000.0);
    const auto rho = spatial::interauralCorrelation (LateReverbSettings::defaultEarDistanceM, speedOfSound);
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        CAPTURE (band, rho[band]);
        const auto histogram = makeHistogram (lengthSeconds, [band] (double) { return only (band, energy); });
        const auto late = spatial::renderLateReverb (histogram, settingsFor (1000.0, 0.02, lengthSeconds));
        const auto& left = late.channels[spatial::channelIndex (IrChannel::left)];
        const auto& right = late.channels[spatial::channelIndex (IrChannel::right)];
        auto total = 0.0;
        for (std::size_t n = 0; n < std::max (left.size(), right.size()); ++n)
        {
            const auto sum = (n < left.size() ? static_cast<double> (left[n]) : 0.0) + (n < right.size() ? static_cast<double> (right[n]) : 0.0);
            total += sum * sum;
        }
        const auto expected = 2.0 * (1.0 + rho[band]) * beta[band] * energy * static_cast<double> (histogram.binCount());
        CHECK (std::abs (decibels (total / expected)) < 1.0);
    }
}

TEST_CASE ("A given side correlation replaces the two-point correlation", "[core][late][stereo]")
{
    // The headphone playback gives the HRTF's diffuse-field coherence as
    // rho_b; left and right are then correlated by it in every band, whether
    // their energy comes from their own histograms or from half the mono one.
    constexpr double energy = 1e-6;
    constexpr double lengthSeconds = 4.0;
    const SimulationBands rho { 0.95, 0.8, 0.6, 0.4, 0.2, 0.0, 0.1, 0.3 };
    for (const auto sideEnergy : { spatial::LateSideEnergy::sideHistograms, spatial::LateSideEnergy::halfMono })
        for (std::size_t band = 0; band < simulationBandCount; ++band)
        {
            CAPTURE (sideEnergy == spatial::LateSideEnergy::halfMono, band, rho[band]);
            const auto histogram = makeHistogram (lengthSeconds, [band] (double) { return only (band, energy); });
            auto settings = settingsFor (1000.0, 0.02, lengthSeconds);
            settings.sideCorrelation = rho;
            settings.sideEnergy = sideEnergy;
            const auto late = spatial::renderLateReverb (histogram, settings);
            const auto& left = late.channels[spatial::channelIndex (IrChannel::left)];
            const auto& right = late.channels[spatial::channelIndex (IrChannel::right)];
            REQUIRE (left.size() == right.size());
            auto cross = 0.0;
            for (std::size_t n = 0; n < left.size(); ++n)
                cross += static_cast<double> (left[n]) * static_cast<double> (right[n]);
            const auto correlation = cross / std::sqrt (sumSquares (left) * sumSquares (right));
            CHECK_THAT (correlation, WithinAbs (rho[band], 0.05));
        }
}

TEST_CASE ("With half the mono histogram on each side, left and right together carry the mono energy", "[core][late][stereo]")
{
    // Only the mono channel of the histogram has energy: an exponential decay.
    constexpr double lengthSeconds = 1.5;
    const auto bins = static_cast<std::size_t> (std::llround (lengthSeconds / binWidthSeconds));
    EnergyHistogram histogram (bins, binWidthSeconds);
    for (std::size_t bin = 0; bin < bins; ++bin)
        histogram.add (IrChannel::mono, bin, flat (1e-4 * std::exp (-13.8 * static_cast<double> (bin) * binWidthSeconds / 0.8)));

    auto settings = settingsFor (200.0, 0.01, lengthSeconds);
    settings.sideEnergy = spatial::LateSideEnergy::halfMono;
    const auto half = spatial::renderLateReverb (histogram, settings);
    const auto& mono = half.channels[spatial::channelIndex (IrChannel::mono)];
    const auto& left = half.channels[spatial::channelIndex (IrChannel::left)];
    const auto& right = half.channels[spatial::channelIndex (IrChannel::right)];
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto monoEnergy = half.statistics.histogramEnergy[spatial::channelIndex (IrChannel::mono)][band];
        CHECK (half.statistics.histogramEnergy[spatial::channelIndex (IrChannel::left)][band] == 0.5 * monoEnergy);
        CHECK (half.statistics.histogramEnergy[spatial::channelIndex (IrChannel::right)][band] == 0.5 * monoEnergy);
    }
    CHECK (std::abs (decibels (sumSquares (left) / (0.5 * sumSquares (mono)))) < 0.2);
    CHECK (std::abs (decibels (sumSquares (right) / (0.5 * sumSquares (mono)))) < 0.2);
    CHECK (std::abs (decibels ((sumSquares (left) + sumSquares (right)) / sumSquares (mono))) < 0.2);
    // The mono channel does not depend on where the side energy comes from.
    settings.sideEnergy = spatial::LateSideEnergy::sideHistograms;
    const auto own = spatial::renderLateReverb (histogram, settings);
    CHECK (own.channels[0] == mono);
    // From the side histograms, which are empty here, the sides are silent.
    CHECK (sumSquares (own.channels[spatial::channelIndex (IrChannel::left)]) == 0.0);
    CHECK (sumSquares (own.channels[spatial::channelIndex (IrChannel::right)]) == 0.0);

    // rho = 1: both sides are the mono waveform times sqrt(1/2).
    settings.sideEnergy = spatial::LateSideEnergy::halfMono;
    settings.sideCorrelation = flat (1.0);
    const auto coherent = spatial::renderLateReverb (histogram, settings);
    const auto& coherentMono = coherent.channels[0];
    CHECK (coherent.channels[1] == coherent.channels[2]);
    REQUIRE (coherent.channels[1].size() == coherentMono.size());
    auto peak = 0.0;
    for (const auto sample : coherentMono)
        peak = std::max (peak, std::abs (static_cast<double> (sample)));
    for (std::size_t n = 0; n < coherentMono.size(); ++n)
        REQUIRE_THAT (static_cast<double> (coherent.channels[1][n]), WithinAbs (std::sqrt (0.5) * static_cast<double> (coherentMono[n]), 1e-6 * peak));

    // The correlation is clamped into 0..1; NaN becomes 0.
    settings.sideCorrelation = flat (2.0);
    CHECK (spatial::renderLateReverb (histogram, settings).channels == coherent.channels);
    settings.sideCorrelation = flat (0.0);
    const auto uncorrelated = spatial::renderLateReverb (histogram, settings);
    settings.sideCorrelation = flat (-0.5);
    CHECK (spatial::renderLateReverb (histogram, settings).channels == uncorrelated.channels);
    settings.sideCorrelation = flat (std::numeric_limits<double>::quiet_NaN());
    CHECK (spatial::renderLateReverb (histogram, settings).channels == uncorrelated.channels);
}
