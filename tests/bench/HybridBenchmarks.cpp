// Measurements of the hybrid IR (LF-Step 4; docs/wave-acoustics-benchmark.md
// 9, docs/wave-acoustics-validation.md 6, items 4 and 13). Run by hand:
// spatial_core_bench "[report][hybrid]" (release preset, nothing else heavy
// running). The rooms are those of scripts/render-listening-irs.sh, with the
// speaker playback, Auto (m = 2) and f_max = 2 f_c unless a table says
// otherwise.

#include <spatial/AcousticAnalyzer.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/Fft.h>
#include <spatial/HybridIrCombiner.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include "CliOptions.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <complex>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
constexpr double hostRate = 48000.0;

double secondsSince (std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
}

double toDb (double ratio)
{
    return ratio > 0.0 ? 10.0 * std::log10 (ratio) : -999.0;
}

// The geometric IR as spatial_cli makes it (ray tracing on up to 16
// threads), for the speaker playback.
spatial::ImpulseResponse simulateGeometric (const spatial::SimulationScene& scene, const spatial::RayTracingSettings& settings)
{
    const spatial::RayTracer tracer (scene, settings);
    REQUIRE (tracer.accepted());
    spatial::RayGroupAccumulator accumulator (tracer);
    std::mutex mutex;
    std::atomic<std::size_t> nextGroup { 0 };
    const auto work = [&]
    {
        for (;;)
        {
            const auto group = nextGroup.fetch_add (1);
            if (group >= spatial::RayTracingSettings::groupCount)
                return;
            auto result = tracer.traceGroup (group);
            const std::scoped_lock lock (mutex);
            accumulator.add (group, std::move (result));
        }
    };
    const auto threads = std::clamp (std::thread::hardware_concurrency(), 1u, 16u);
    std::vector<std::thread> workers;
    for (unsigned i = 1; i < threads; ++i)
        workers.emplace_back (work);
    work();
    for (auto& worker : workers)
        worker.join();
    const auto traced = accumulator.take();
    spatial::ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = hostRate;
    irSettings.playback = spatial::PlaybackMode::speakers;
    auto response = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, irSettings);
    REQUIRE (response.accepted);
    return response;
}

struct RoomCase
{
    std::string name;
    spatial::cli::Options options;
    spatial::SimulationScene scene;
};

RoomCase parseRoom (std::string name, const std::vector<std::string>& words)
{
    auto arguments = words;
    arguments.emplace_back ("--output");
    arguments.emplace_back ("unused.wav");
    const std::vector<std::string_view> views (arguments.begin(), arguments.end());
    auto parsed = spatial::cli::parseArguments (views);
    REQUIRE (parsed.error.empty());
    parsed.options.seed = 1;
    parsed.options.playback = spatial::PlaybackMode::speakers;
    const auto built = spatial::cli::makeScene (parsed.options);
    REQUIRE (built.scene.has_value());
    return { std::move (name), parsed.options, *built.scene };
}

std::vector<std::string> split (const std::string& text)
{
    std::istringstream stream (text);
    std::vector<std::string> words;
    std::string word;
    while (stream >> word)
        words.push_back (word);
    return words;
}

// The nine rooms of the listening script (lines "render 0..."), and with
// wallCases the living room with the listener 0.1 m from a wall, the source
// 0.1 m from a wall, and the listener near a corner.
std::vector<RoomCase> listeningRooms (bool wallCases)
{
    std::ifstream script (SPATIAL_SOURCE_DIR "/scripts/render-listening-irs.sh");
    REQUIRE (script.good());
    std::vector<RoomCase> rooms;
    std::string line;
    std::string joined;
    while (std::getline (script, line))
    {
        if (! line.empty() && line.back() == '\\')
        {
            joined += line.substr (0, line.size() - 1);
            continue;
        }
        const auto text = joined + line;
        joined.clear();
        if (! text.starts_with ("render 0"))
            continue;
        auto words = split (text);
        auto name = words[1];
        words.erase (words.begin(), words.begin() + 2);
        rooms.push_back (parseRoom (name, words));
    }
    REQUIRE (rooms.size() == 9);
    if (wallCases)
    {
        const std::string living = "--room 5.0,4.0,2.5 --material plasterboard --left curtain --back curtain --front glass --floor carpet --length 1.2 ";
        rooms.push_back (parseRoom ("10-listener-0.1m-from-wall", split (living + "--source 1.5,2.0,1.5 --listener 4.9,2.0,1.2")));
        rooms.push_back (parseRoom ("10-source-0.1m-from-wall", split (living + "--source 0.1,2.0,1.5 --listener 3.5,2.0,1.2")));
        rooms.push_back (parseRoom ("10-listener-near-corner", split (living + "--source 1.5,2.0,1.5 --listener 4.9,3.9,1.2")));
    }
    return rooms;
}

struct RoomResult
{
    spatial::CrossoverEstimate estimate;
    double crossoverHz = 0.0;
    double waveMaximumHz = 0.0;
    spatial::ImpulseResponse geometric;
    spatial::WaveImpulseResponse wave;
    spatial::HybridImpulseResponse hybrid;
    double waveSeconds = 0.0;
    double hybridSeconds = 0.0;
};

spatial::WaveImpulseResponse makeWave (const spatial::SimulationScene& scene, double maximumHz, double lengthSeconds, double* seconds = nullptr)
{
    spatial::WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = maximumHz;
    settings.lengthSeconds = lengthSeconds;
    settings.sampleRateHz = hostRate;
    const auto start = std::chrono::steady_clock::now();
    auto wave = spatial::generateWaveImpulseResponse (scene, settings);
    if (seconds != nullptr)
        *seconds = secondsSince (start);
    REQUIRE (wave.accepted);
    return wave;
}

RoomResult computeRoom (const RoomCase& room, const spatial::ImpulseResponse& geometric, double multiplier, double waveRatio)
{
    RoomResult result;
    result.estimate = spatial::estimateCrossoverFrequency (room.scene.room, room.scene.medium, multiplier);
    result.crossoverHz = result.estimate.crossoverHz;
    result.waveMaximumHz = waveRatio * result.crossoverHz;
    result.geometric = geometric;
    result.wave = makeWave (room.scene, result.waveMaximumHz, room.options.lengthSeconds, &result.waveSeconds);
    const auto start = std::chrono::steady_clock::now();
    result.hybrid = spatial::combineHybridImpulseResponse (geometric, result.wave, result.crossoverHz);
    result.hybridSeconds = secondsSince (start);
    REQUIRE (result.hybrid.accepted());
    return result;
}

std::size_t sampleCount (const spatial::ImpulseResponse& response)
{
    return spatial::irSampleCount (response.timeFrame, response.sampleRateHz);
}

std::vector<double> toDouble (const std::vector<float>& waveform, std::size_t count)
{
    std::vector<double> values (count, 0.0);
    for (std::size_t n = 0; n < std::min (count, waveform.size()); ++n)
        values[n] = static_cast<double> (waveform[n]);
    return values;
}

std::vector<double> partsSum (const spatial::ImpulseResponse& response, std::size_t channel)
{
    const auto count = sampleCount (response);
    auto sum = toDouble (response.early[channel], count);
    const auto late = toDouble (response.late[channel], count);
    for (std::size_t n = 0; n < count; ++n)
        sum[n] += late[n];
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

// l * signal, zero-phase, on the signal's own axis.
std::vector<double> lowBand (std::span<const double> signal, std::span<const double> taps)
{
    const auto half = taps.size() / 2;
    const auto size = spatial::nextPowerOfTwo (signal.size() + taps.size());
    auto a = spectrumOf (signal, size);
    const auto b = spectrumOf (taps, size);
    for (std::size_t k = 0; k < size; ++k)
        a[k] *= b[k];
    const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    fft.inverse (a);
    std::vector<double> result (signal.size());
    for (std::size_t n = 0; n < signal.size(); ++n)
        result[n] = a[n + half].real();
    return result;
}

double energyBetween (std::span<const double> signal, std::size_t first, std::size_t last)
{
    double sum = 0.0;
    for (std::size_t n = first; n < std::min (last, signal.size()); ++n)
        sum += signal[n] * signal[n];
    return sum;
}

std::vector<float> toFloat (std::span<const double> values)
{
    return { values.begin(), values.end() };
}

// 1/3-octave levels (thirdOctaveSpectrum) of a + b.
std::pair<std::vector<double>, std::vector<double>> levelsOf (std::span<const double> a, std::span<const double> b)
{
    std::vector<float> waveform (a.size());
    for (std::size_t n = 0; n < a.size(); ++n)
        waveform[n] = static_cast<float> (a[n] + (n < b.size() ? b[n] : 0.0));
    std::vector<double> frequencies;
    std::vector<double> levels;
    spatial::thirdOctaveSpectrum (waveform, hostRate, frequencies, levels);
    return { frequencies, levels };
}

// Band energies of a signal times a time window, per 1/3 octave with the
// given centres.
std::vector<double> windowBandEnergies (std::span<const double> signal, std::span<const double> weights, const std::vector<double>& centres)
{
    std::vector<double> window (std::min (signal.size(), weights.size()));
    for (std::size_t n = 0; n < window.size(); ++n)
        window[n] = signal[n] * weights[n];
    const auto size = spatial::nextPowerOfTwo (std::max<std::size_t> (window.size(), static_cast<std::size_t> (hostRate)));
    const auto spectrum = spectrumOf (window, size);
    std::vector<double> energies;
    for (const auto centre : centres)
    {
        double sum = 0.0;
        for (std::size_t k = 1; k < size / 2; ++k)
        {
            const auto f = static_cast<double> (k) * hostRate / static_cast<double> (size);
            if (f >= centre * std::pow (2.0, -1.0 / 6.0) && f < centre * std::pow (2.0, 1.0 / 6.0))
                sum += std::norm (spectrum[k]);
        }
        energies.push_back (sum);
    }
    return energies;
}

const char* channelNames[] = { "mono", "left", "right" };
} // namespace

// ---------------------------------------------------------------------------
// 3.1 The crossover weight.

TEST_CASE ("Hybrid IR crossover weight report", "[report][hybrid]")
{
    std::cout << std::fixed << "Crossover weight l (Kaiser, A = " << spatial::CrossoverWeightShape::attenuationDb
              << " dB): half length M, largest error in the pass band [0, (2 - sqrt 2) f_c] and the stop band [sqrt 2 f_c, fs/2], l(f_c)\n";
    for (const auto fc : { 80.0, 125.0, 200.0, 315.0, 500.0 })
        for (const auto fs : { 44100.0, 48000.0, 96000.0, 192000.0 })
        {
            const auto taps = spatial::crossoverWeightTaps (fs, fc);
            const auto half = taps.size() / 2;
            const auto lower = spatial::crossoverTransitionLowerHz (fc);
            const auto upper = spatial::crossoverTransitionUpperHz (fc);
            double pass = 0.0;
            double stop = 0.0;
            for (int i = 0; i <= 2000; ++i)
                pass = std::max (pass, std::abs (spatial::crossoverWeightResponse (taps, fs, lower * i / 2000.0) - 1.0));
            for (int i = 0; i <= 2000; ++i)
                stop = std::max (stop, std::abs (spatial::crossoverWeightResponse (taps, fs, upper + 3.0 * upper * i / 2000.0)));
            for (int i = 0; i <= 500; ++i)
                stop = std::max (stop, std::abs (spatial::crossoverWeightResponse (taps, fs, 4.0 * upper + (0.5 * fs - 4.0 * upper) * i / 500.0)));
            std::cout << "  f_c " << std::setw (3) << std::setprecision (0) << fc << " Hz, " << std::setw (6) << fs << " Hz: M " << std::setw (5) << half
                      << " (" << std::setprecision (2) << std::setw (5) << 1e3 * static_cast<double> (half) / fs << " ms), transition "
                      << std::setprecision (1) << lower << " .. " << upper << " Hz, pass " << std::scientific << std::setprecision (2) << pass
                      << ", stop " << stop << std::fixed << ", l(f_c) " << std::setprecision (6)
                      << spatial::crossoverWeightResponse (taps, fs, fc) << "\n";
        }
}

// ---------------------------------------------------------------------------
// 3.2 to 3.4 on the listening rooms.

TEST_CASE ("Hybrid IR room report", "[report][hybrid]")
{
    const auto rooms = listeningRooms (true);
    std::vector<RoomResult> results;
    std::cout << std::fixed << "Hybrid IR on the listening rooms (speakers, Normal quality, seed 1, 48 kHz, Auto m = 2, f_max = 2 f_c)\n";
    for (const auto& room : rooms)
    {
        const auto geometric = simulateGeometric (room.scene, spatial::cli::makeRayTracingSettings (room.options, room.scene));
        results.push_back (computeRoom (room, geometric, 2.0, 2.0));
        const auto& r = results.back();
        std::cout << "  " << std::setw (28) << std::left << room.name << std::right << " IR " << std::setprecision (1) << room.options.lengthSeconds
                  << " s; V " << std::setprecision (0) << r.estimate.volumeM3 << " m3, T60 " << std::setprecision (3) << r.estimate.reverberationTimeSeconds
                  << " s, f_S " << std::setprecision (1) << r.estimate.schroederFrequencyHz << " Hz, f_c " << r.crossoverHz << " Hz, f_max "
                  << r.waveMaximumHz << " Hz; FDTD " << std::setprecision (2) << r.waveSeconds << " s, combination " << std::setprecision (3)
                  << r.hybridSeconds << " s\n";
    }

    // 3.2: the energy cut before 0 and lost at the end (percent of the low
    // band's energy from 0), and the pre-ring: the energy of the low band
    // (l at the same f_c) before 1 ms ahead of the first reflection,
    // relative to that of the first 80 ms, for the hybrid IR, the geometric
    // IR alone and the low-frequency IR alone (mono).
    std::cout << "\n3.2 Cut before 0 and lost at the end, % of the low band's energy from 0 (sum / early / late), and pre-ring in dB (mono)\n";
    for (std::size_t i = 0; i < rooms.size(); ++i)
    {
        const auto& r = results[i];
        std::cout << "  " << rooms[i].name << "\n";
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto& cut = r.hybrid.cutBeforeOrigin[c];
            const auto& end = r.hybrid.endLoss[c];
            std::cout << "    " << std::setw (5) << std::left << channelNames[c] << std::right << " cut " << std::scientific << std::setprecision (2)
                      << 100.0 * cut.sum << " / " << 100.0 * cut.early << " / " << 100.0 * cut.late << "; end " << 100.0 * end.sum << " / "
                      << 100.0 * end.early << " / " << 100.0 * end.late << std::fixed << "\n";
        }
        const auto taps = spatial::crossoverWeightTaps (hostRate, r.crossoverHz);
        const auto count = sampleCount (r.geometric);
        if (! r.geometric.firstReflectionSeconds || *r.geometric.firstReflectionSeconds < 0.001)
        {
            std::cout << "    pre-ring: - (first reflection at "
                      << (r.geometric.firstReflectionSeconds ? 1e3 * *r.geometric.firstReflectionSeconds : -1.0) << " ms, less than 1 ms)\n";
            continue;
        }
        const auto before = static_cast<std::size_t> ((*r.geometric.firstReflectionSeconds - 0.001) * hostRate);
        const auto first80 = static_cast<std::size_t> (0.08 * hostRate);
        const auto preRing = [&] (std::span<const double> signal)
        {
            const auto low = lowBand (signal, taps);
            return toDb (energyBetween (low, 0, before) / energyBetween (low, 0, first80));
        };
        std::cout << "    pre-ring before " << std::setprecision (2) << 1e3 * *r.geometric.firstReflectionSeconds - 1.0 << " ms: hybrid "
                  << std::setprecision (1) << preRing (partsSum (r.hybrid.response, 0)) << " dB, geometric " << preRing (partsSum (r.geometric, 0))
                  << " dB, low-frequency IR " << preRing (toDouble (r.wave.channels[0], count)) << " dB\n";
    }

    // 3.3: the largest level difference between the final output and the
    // geometric IR in the 1/3-octave bands whose lower edge is at least
    // 2 f_c (sum, early, late); bands over 0.1 dB are listed with "!".
    std::cout << "\n3.3 Final output against the geometric IR, 1/3-octave bands from 2 f_c: largest |dB| (sum / early / late); ! = over 0.1 dB\n";
    for (std::size_t i = 0; i < rooms.size(); ++i)
    {
        const auto& r = results[i];
        const auto count = sampleCount (r.geometric);
        std::cout << "  " << rooms[i].name << "\n";
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto geometricEarly = toDouble (r.geometric.early[c], count);
            const auto geometricLate = toDouble (r.geometric.late[c], count);
            const auto finalEarly = toDouble (r.hybrid.response.early[c], count);
            const auto finalLate = toDouble (r.hybrid.response.late[c], count);
            const std::vector<double> zeros (count, 0.0);
            const std::array<std::pair<std::vector<double>, std::vector<double>>, 3> results3 { levelsOf (finalEarly, finalLate),
                                                                                                levelsOf (finalEarly, zeros), levelsOf (finalLate, zeros) };
            const std::array<std::pair<std::vector<double>, std::vector<double>>, 3> references { levelsOf (geometricEarly, geometricLate),
                                                                                                  levelsOf (geometricEarly, zeros),
                                                                                                  levelsOf (geometricLate, zeros) };
            std::ostringstream flagged;
            std::cout << "    " << std::setw (5) << std::left << channelNames[c] << std::right;
            for (std::size_t part = 0; part < 3; ++part)
            {
                const auto& frequencies = results3[part].first;
                double largest = 0.0;
                for (std::size_t band = 0; band < frequencies.size(); ++band)
                {
                    if (frequencies[band] * std::pow (2.0, -1.0 / 6.0) < 2.0 * r.crossoverHz)
                        continue;
                    const auto difference = results3[part].second[band] - references[part].second[band];
                    largest = std::max (largest, std::abs (difference));
                    if (std::abs (difference) > 0.1)
                        flagged << " !" << (part == 0 ? "sum" : part == 1 ? "early" : "late") << " " << std::setprecision (0) << frequencies[band] << " Hz "
                                << std::showpos << std::setprecision (2) << difference << std::noshowpos;
                }
                std::cout << (part == 0 ? " " : " / ") << std::setprecision (3) << largest;
            }
            std::cout << flagged.str() << "\n";
        }
    }

    // 3.4: the dip in the transition band. The late output (mono, equal
    // levels) from 100 ms to T - 20 ms and the early output from 0 to 60 ms,
    // in the 1/3-octave bands whose centre is in the transition band, against
    // sum (l^2 |W|^2 + (1 - l)^2 |G|^2) / (l^2 + (1 - l)^2) with W and G the
    // spectra of the low-frequency IR and the geometric part in the same
    // window; the same for weights made complementary in energy (a = l / s,
    // b = (1 - l) / s, s = sqrt(l^2 + (1 - l)^2); for the measurement only).
    std::cout << "\n3.4 Dip in the transition band, dB against the energy-complementary reference (amplitude weights | energy weights); ! = below -1 dB\n";
    for (std::size_t i = 0; i < rooms.size(); ++i)
    {
        const auto& r = results[i];
        const auto count = sampleCount (r.geometric);
        const auto taps = spatial::crossoverWeightTaps (hostRate, r.crossoverHz);
        const auto lower = spatial::crossoverTransitionLowerHz (r.crossoverHz);
        const auto upper = spatial::crossoverTransitionUpperHz (r.crossoverHz);
        std::vector<double> centres;
        for (int k = -20; k <= 10; ++k)
        {
            const auto centre = 1000.0 * std::pow (2.0, k / 3.0);
            if (centre >= lower && centre <= upper)
                centres.push_back (centre);
        }
        std::cout << "  " << rooms[i].name << " (f_c " << std::setprecision (1) << r.crossoverHz << " Hz)\n";
        const auto wave = toDouble (r.wave.channels[0], count);
        for (const auto late : { true, false })
        {
            const auto first = late ? static_cast<std::size_t> (0.1 * hostRate) : 0;
            const auto last = late ? count - static_cast<std::size_t> (spatial::irFadeOutSeconds * hostRate) : static_cast<std::size_t> (0.06 * hostRate);
            const auto output = toDouble (late ? r.hybrid.response.late[0] : r.hybrid.response.early[0], count);
            const auto geometric = toDouble (late ? r.geometric.late[0] : r.geometric.early[0], count);
            const auto cut = [&] (const std::vector<double>& v)
            { return std::vector<double> (v.begin() + static_cast<std::ptrdiff_t> (first), v.begin() + static_cast<std::ptrdiff_t> (last)); };
            const auto size = spatial::nextPowerOfTwo (std::max<std::size_t> (last - first, static_cast<std::size_t> (hostRate)));
            const auto y = spectrumOf (cut (output), size);
            const auto w = spectrumOf (cut (wave), size);
            const auto g = spectrumOf (cut (geometric), size);
            std::cout << "    " << (late ? "late  100 ms .. T - 20 ms:" : "early 0 .. 60 ms:         ");
            for (const auto centre : centres)
            {
                double amplitude = 0.0;
                double energyWeighted = 0.0;
                double reference = 0.0;
                for (std::size_t k = 1; k < size / 2; ++k)
                {
                    const auto f = static_cast<double> (k) * hostRate / static_cast<double> (size);
                    if (f < centre * std::pow (2.0, -1.0 / 6.0) || f >= centre * std::pow (2.0, 1.0 / 6.0))
                        continue;
                    const auto l = spatial::crossoverWeightResponse (taps, hostRate, f);
                    const auto s = std::sqrt (l * l + (1.0 - l) * (1.0 - l));
                    amplitude += std::norm (y[k]);
                    energyWeighted += std::norm (l / s * w[k] + (1.0 - l) / s * g[k]);
                    reference += (l * l * std::norm (w[k]) + (1.0 - l) * (1.0 - l) * std::norm (g[k])) / (s * s);
                }
                const auto dip = toDb (amplitude / reference);
                std::cout << "  " << std::setprecision (0) << centre << " Hz " << std::showpos << std::setprecision (2) << dip << " | "
                          << toDb (energyWeighted / reference) << std::noshowpos << (late && dip < -1.0 ? " !" : "");
            }
            std::cout << "\n";
        }
    }
}

// ---------------------------------------------------------------------------
// 3.5 Against a finer wave simulation (validation 6, item 13).

TEST_CASE ("Hybrid IR fine FDTD comparison report", "[report][hybrid]")
{
    // The vocal booth (0.6 s) and the living room (0.5 s) of the listening
    // script, with a low-frequency IR up to 2 kHz as the reference. The
    // booth at 1.6 kHz is run first and timed; the living room at 2 kHz is
    // run only if 1.6 kHz times (2 / 1.6)^4 stays within 5 minutes. The
    // bands used are those up to 800 Hz where the references at 1.6 and
    // 2 kHz agree within 0.2 dB, in each window (0 .. 80 ms and
    // 80 ms .. T - 20 ms).
    //
    // Every signal first goes through the same zero-phase low-pass (W_top of
    // 1150 Hz: flat to 913 Hz, 0 from 1150 Hz), and the windows meet with
    // 10 ms half cosines (the early window falls from 75 to 85 ms, the late
    // one rises there and falls from T - 30 ms to T - 20 ms). Both were
    // added after the first run, to rule out leakage from above 800 Hz; the
    // booth stayed about 7.6 dB off. Its cause is the wall fit of the
    // absorber panel, which takes a different solution at 1.6 and 2 kHz
    // than at 1.4 kHz and below, so the booth cannot be compared
    // (wave-acoustics-benchmark.md 9.5, known-limitations.md 2.12).
    const auto commonTaps = spatial::waveTopWeightTaps (hostRate, 1150.0);
    auto rooms = listeningRooms (false);
    struct Fine
    {
        RoomCase room;
        double lengthSeconds;
    };
    std::vector<Fine> fines { { rooms[0], 0.6 }, { rooms[1], 0.5 } };
    std::vector<double> centres;
    for (int k = -16; k <= -1; ++k) // 25 .. 800 Hz
        centres.push_back (1000.0 * std::pow (2.0, k / 3.0));
    std::cout << std::fixed << "Fine FDTD comparison (mono, 1/3-octave band levels against the 2 kHz low-frequency IR, dB)\n";

    for (auto& [room, lengthSeconds] : fines)
    {
        room.options.lengthSeconds = lengthSeconds;
        double coarseSeconds = 0.0;
        const auto coarse = makeWave (room.scene, 1600.0, lengthSeconds, &coarseSeconds);
        std::cout << "  " << room.name << " (" << std::setprecision (1) << lengthSeconds << " s): reference at 1.6 kHz " << std::setprecision (1)
                  << coarseSeconds << " s (grid " << coarse.grid.cellCount << " cells, " << std::setprecision (1)
                  << static_cast<double> (coarse.grid.memoryBytes) / 1048576.0 << " MiB)";
        const auto expected = coarseSeconds * std::pow (2.0 / 1.6, 4.0);
        if (expected > 300.0)
        {
            std::cout << "; 2 kHz expected " << std::setprecision (0) << expected << " s, over 5 minutes: skipped\n";
            continue;
        }
        double fineSeconds = 0.0;
        const auto fine = makeWave (room.scene, 2000.0, lengthSeconds, &fineSeconds);
        std::cout << ", at 2 kHz " << std::setprecision (1) << fineSeconds << " s (grid " << fine.grid.cellCount << " cells, "
                  << static_cast<double> (fine.grid.memoryBytes) / 1048576.0 << " MiB)\n";

        const auto count = spatial::irSampleCount (fine.timeFrame, fine.sampleRateHz);
        const auto halfCosine = [] (double t, double from, double to)
        {
            if (t <= from)
                return 1.0;
            if (t >= to)
                return 0.0;
            return 0.5 * (1.0 + std::cos (std::numbers::pi * (t - from) / (to - from)));
        };
        const auto endSeconds = static_cast<double> (count) / hostRate;
        std::array<std::vector<double>, 2> windows;
        for (std::size_t n = 0; n < count; ++n)
        {
            const auto t = static_cast<double> (n) / hostRate;
            windows[0].push_back (halfCosine (t, 0.075, 0.085));
            windows[1].push_back ((1.0 - halfCosine (t, 0.075, 0.085)) * halfCosine (t, endSeconds - 0.03, endSeconds - 0.02));
        }
        const auto prepare = [&] (std::span<const double> signal) { return lowBand (signal, commonTaps); };
        const auto fineMono = prepare (toDouble (fine.channels[0], count));
        const auto coarseMono = prepare (toDouble (coarse.channels[0], count));
        std::array<std::vector<double>, 2> reference;
        std::array<std::vector<bool>, 2> used;
        for (std::size_t wi = 0; wi < 2; ++wi)
        {
            reference[wi] = windowBandEnergies (fineMono, windows[wi], centres);
            const auto other = windowBandEnergies (coarseMono, windows[wi], centres);
            std::cout << "    window " << (wi == 0 ? "0 .. 80 ms" : "80 ms .. T - 20 ms") << ": bands used";
            used[wi].resize (centres.size());
            for (std::size_t b = 0; b < centres.size(); ++b)
            {
                used[wi][b] = std::abs (toDb (reference[wi][b] / other[b])) <= 0.2;
                if (used[wi][b])
                    std::cout << " " << std::setprecision (0) << centres[b];
            }
            std::cout << " Hz\n";
        }

        const auto geometric = simulateGeometric (room.scene, spatial::cli::makeRayTracingSettings (room.options, room.scene));
        const auto report = [&] (const std::string& label, std::span<const double> signal, const std::string& extra)
        {
            std::cout << "    " << std::setw (40) << std::left << label << std::right;
            const auto prepared = prepare (signal);
            for (std::size_t wi = 0; wi < 2; ++wi)
            {
                const auto energies = windowBandEnergies (prepared, windows[wi], centres);
                double largest = 0.0;
                double sum = 0.0;
                int bands = 0;
                for (std::size_t b = 0; b < centres.size(); ++b)
                {
                    if (! used[wi][b])
                        continue;
                    const auto difference = std::abs (toDb (energies[b] / reference[wi][b]));
                    largest = std::max (largest, difference);
                    sum += difference;
                    ++bands;
                }
                std::cout << (wi == 0 ? " early window: max " : "; late window: max ") << std::setprecision (2) << largest << " mean "
                          << (bands > 0 ? sum / bands : 0.0);
            }
            std::cout << extra << "\n";
        };
        report ("geometric IR alone", partsSum (geometric, 0), "");
        for (const auto multiplier : { 1.0, 1.5, 2.0, 3.0 })
            for (const auto ratio : { 2.0, spatial::minimumWaveMaximumFrequency (1.0) })
            {
                const auto r = computeRoom (room, geometric, multiplier, ratio);
                std::ostringstream label;
                label << std::fixed << "m " << std::setprecision (1) << multiplier << ", f_max " << std::setprecision (3) << ratio << " f_c (f_c "
                      << std::setprecision (1) << r.crossoverHz << " Hz)";
                std::ostringstream extra;
                extra << std::fixed << "; FDTD " << std::setprecision (2) << r.waveSeconds << " s";
                report (label.str(), partsSum (r.hybrid.response, 0), extra.str());
                if (ratio == 2.0)
                    report ("  its low-frequency IR alone", toDouble (r.wave.channels[0], count), "");
            }
    }
}

// ---------------------------------------------------------------------------
// 3.6 Time and memory of the combination.

// ---------------------------------------------------------------------------
// Test 16 of HybridIrTests.cpp under the condition decided before the first
// run (validation 6.1): the early part, too, in the bands whose lower edge
// is at least 2 f_c. The test checks the early part from 4 f_c; this report
// gives both, and the early part before the cut at 0 and the end fade (the
// correction on its whole support), so that the share of the cut shows.

TEST_CASE ("Hybrid IR test 16 original condition report", "[report][hybrid]")
{
    // The scenes, settings and analysis of tests 15 and 16: f_c = 80 Hz,
    // f_max = 160 Hz, 0.3 s, 8192 rays with seed 1, speakers, 48 kHz.
    constexpr double crossoverHz = 80.0;
    constexpr double lengthSeconds = 0.3;
    const auto flat = [] (double absorption)
    {
        spatial::MaterialBands bands {};
        bands.fill (absorption);
        return spatial::makeCustomMaterial ("flat", bands, 0.0);
    };
    const auto preset = [] (std::string_view id)
    {
        for (const auto& material : spatial::presetMaterials())
            if (material.id == id)
                return material;
        FAIL ("no material " << id);
        return spatial::AcousticMaterial {};
    };
    const auto makeScene = [] (spatial::RoomDimensions size, const spatial::AcousticMaterial& material, spatial::Vec3 source, spatial::Vec3 listener)
    {
        std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
        materials.fill (material);
        spatial::SimulationScene scene { spatial::RoomModel (size, materials), {}, {}, spatial::Medium() };
        scene.source.positionM = source;
        scene.listener.positionM = listener;
        return scene;
    };
    struct Case
    {
        const char* name;
        spatial::SimulationScene scene;
    };
    const std::array<Case, 4> cases { Case { "5x4x3 m centre", makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.3, 1.5 }, { 3.6, 2.6, 1.5 }) },
                                      Case { "5x4x3 m wall 0.1 m", makeScene ({ 5.0, 4.0, 3.0 }, preset ("plasterboard"), { 1.2, 1.3, 1.5 }, { 3.6, 3.9, 1.5 }) },
                                      Case { "9 m cube", makeScene ({ 9.0, 9.0, 9.0 }, flat (0.1), { 4.2, 4.5, 4.4 }, { 4.7, 4.5, 4.4 }) },
                                      Case { "14x14x10 m", makeScene ({ 14.0, 14.0, 10.0 }, flat (0.1), { 5.0, 7.0, 0.8 }, { 7.0, 7.0, 0.8 }) } };

    const auto taps = spatial::crossoverWeightTaps (hostRate, crossoverHz);
    const auto half = taps.size() / 2;
    const auto convolve = [&] (std::span<const double> signal)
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
    };
    // The largest |difference| of the 1/3-octave levels in the bands whose
    // lower edge is at least lowestHz, and its band.
    const auto largest = [] (const std::pair<std::vector<double>, std::vector<double>>& result, const std::vector<double>& reference, double lowestHz)
    {
        std::pair<double, double> worst { 0.0, 0.0 };
        for (std::size_t band = 0; band < result.first.size(); ++band)
            if (result.first[band] * std::pow (2.0, -1.0 / 6.0) >= lowestHz && std::abs (result.second[band] - reference[band]) > worst.first)
                worst = { std::abs (result.second[band] - reference[band]), result.first[band] };
        return worst;
    };
    const auto print = [] (std::pair<double, double> value)
    { std::cout << "  " << std::setw (6) << std::setprecision (3) << value.first << " (" << std::setw (4) << std::setprecision (0) << value.second << ")"; };

    std::cout << std::fixed << "Test 16 under the original condition: largest |level difference| against the geometric IR, dB (band Hz), f_c = 80 Hz\n"
              << "  early from 2 f_c: final, before the cut and the fade; early from 4 f_c: final (the test's condition); sum and late from 2 f_c: final\n";
    std::cout << "  scene               channel  early 2fc final     early 2fc uncut     early 4fc final     sum 2fc            late 2fc\n";
    for (const auto& [name, scene] : cases)
    {
        spatial::RayTracingSettings rayTracing;
        rayTracing.rayCount = 8192;
        rayTracing.seed = 1;
        rayTracing.timeFrame = spatial::wetTimeFrame (scene, lengthSeconds);
        const auto geometric = simulateGeometric (scene, rayTracing);
        const auto wave = makeWave (scene, 160.0, lengthSeconds);
        const auto hybrid = spatial::combineHybridImpulseResponse (geometric, wave, crossoverHz);
        REQUIRE (hybrid.accepted());
        const auto low = spatial::makeHybridLowInput (wave);
        const auto count = sampleCount (geometric);
        const auto lead = low.leadSamples;
        const auto full = lead + count + 2 * half;
        const auto origin = half + lead;
        for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
        {
            const auto geometricEarly = toDouble (geometric.early[c], count);
            const auto geometricLate = toDouble (geometric.late[c], count);
            const auto finalEarly = toDouble (hybrid.response.early[c], count);
            const auto finalLate = toDouble (hybrid.response.late[c], count);
            const std::vector<double> zeros (count, 0.0);

            // The early output on the full axis (t_wet = k - origin), before
            // the cut at 0 and the end: h_geo,e + w_e x_low - l * h_geo,e,
            // with w_e = 1 before 0.
            std::vector<double> earlyInput (lead + count, 0.0);
            for (std::size_t n = 0; n < count; ++n)
                earlyInput[lead + n] = geometricEarly[n];
            const auto x = convolve (low.channels[c]);
            const auto e = convolve (earlyInput);
            std::vector<double> uncut (full, 0.0);
            std::vector<double> geometricFull (full, 0.0);
            for (std::size_t k = 0; k < full; ++k)
            {
                const auto t = static_cast<std::ptrdiff_t> (k) - static_cast<std::ptrdiff_t> (origin);
                const auto weight = t < 0 ? 1.0 : spatial::earlyWindowWeight (static_cast<double> (t) / hostRate);
                const auto inside = t >= 0 && t < static_cast<std::ptrdiff_t> (count);
                geometricFull[k] = inside ? geometricEarly[static_cast<std::size_t> (t)] : 0.0;
                uncut[k] = geometricFull[k] + weight * (k < x.size() ? x[k] : 0.0) - (k < e.size() ? e[k] : 0.0);
            }
            const std::vector<double> fullZeros (full, 0.0);
            const auto earlyReference = levelsOf (geometricEarly, zeros).second;
            const auto earlyFinal = levelsOf (finalEarly, zeros);
            const auto earlyUncut = levelsOf (uncut, fullZeros);
            const auto earlyFullReference = levelsOf (geometricFull, fullZeros).second;
            const auto sumReference = levelsOf (geometricEarly, geometricLate).second;
            const auto lateReference = levelsOf (geometricLate, zeros).second;
            std::cout << "  " << std::left << std::setw (20) << name << std::setw (6) << channelNames[c] << std::right;
            print (largest (earlyFinal, earlyReference, 2.0 * crossoverHz));
            print (largest (earlyUncut, earlyFullReference, 2.0 * crossoverHz));
            print (largest (earlyFinal, earlyReference, 4.0 * crossoverHz));
            print (largest (levelsOf (finalEarly, finalLate), sumReference, 2.0 * crossoverHz));
            print (largest (levelsOf (finalLate, zeros), lateReference, 2.0 * crossoverHz));
            std::cout << "\n";
        }
    }
}

TEST_CASE ("Hybrid IR combination time report", "[report][hybrid]")
{
    // Noise for the geometric parts (three channels) and the low-frequency
    // input, which reaches 0.1 s before 0. Memory: the two complex FFT
    // buffers and the real spectrum of l (F samples each) and three arrays of
    // N doubles, computed from the sizes (not measured), besides the inputs
    // and the result.
    std::cout << std::fixed << "Hybrid IR combination: time (median of 3) and working memory (computed from the buffer sizes)\n";
    std::mt19937 generator (1);
    const auto noise = [&] (std::size_t count)
    {
        std::vector<double> values (count);
        for (auto& value : values)
            value = (static_cast<double> (generator()) + 0.5) / 4294967296.0 - 0.5;
        return values;
    };
    for (const auto lengthSeconds : { 1.0, 2.0, 5.0, 10.0 })
        for (const auto rate : { 48000.0, 96000.0, 192000.0 })
            for (const auto fc : { 80.0, 500.0 })
            {
                spatial::ImpulseResponse geometric;
                geometric.accepted = true;
                geometric.sampleRateHz = rate;
                geometric.timeFrame.originSeconds = 0.01;
                geometric.timeFrame.lengthSeconds = lengthSeconds;
                const auto count = sampleCount (geometric);
                spatial::HybridLowInput low;
                low.leadSamples = static_cast<std::size_t> (0.1 * rate);
                for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
                {
                    geometric.early[c] = toFloat (noise (count));
                    geometric.late[c] = toFloat (noise (count));
                    low.channels[c] = noise (low.leadSamples + count);
                }
                std::vector<double> times;
                std::size_t half = 0;
                for (int run = 0; run < 3; ++run)
                {
                    const auto start = std::chrono::steady_clock::now();
                    const auto hybrid = spatial::combineHybridImpulseResponse (geometric, low, fc);
                    times.push_back (secondsSince (start));
                    REQUIRE (hybrid.accepted());
                    half = hybrid.weightHalfLengthSamples;
                }
                std::sort (times.begin(), times.end());
                const auto size = spatial::nextPowerOfTwo (2 * half + low.leadSamples + count);
                const auto bytes = static_cast<double> (size) * (2.0 * 16.0 + 8.0) + static_cast<double> (count) * 3.0 * 8.0;
                std::cout << "  " << std::setw (4) << std::setprecision (0) << lengthSeconds << " s, " << std::setw (6) << rate << " Hz, f_c "
                          << std::setw (3) << fc << " Hz: N " << std::setw (7) << count << ", FFT " << std::setw (7) << size << ", "
                          << std::setprecision (3) << std::setw (7) << times[1] << " s, " << std::setprecision (1) << bytes / 1048576.0 << " MiB\n";
            }
}
