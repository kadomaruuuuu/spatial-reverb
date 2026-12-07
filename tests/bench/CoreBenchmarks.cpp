// Benchmarks of the acoustic simulation core (docs/performance.md).
// Not run by ctest. Run by hand, preferably in the release preset:
//   build/release/tests/spatial_core_bench --benchmark-samples 50

#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/BandSplit.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdSolver.h>
#include <spatial/Fft.h>
#include <spatial/Hrtf.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/LateReverb.h>
#include <spatial/Medium.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/RandomStream.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/Reflection.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RiecKemar080.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>
#include <spatial/WaveField.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include "CliOptions.h"

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
spatial::RoomModel makeRoom()
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("concrete"));
    return spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials);
}
} // namespace

TEST_CASE ("Core benchmarks", "[!benchmark]")
{
    const auto room = makeRoom();

    // 1024 random rays from inside the room, prepared outside the timing.
    std::vector<spatial::Ray> rays;
    spatial::RandomStream setup (1, 0);
    for (int i = 0; i < 1024; ++i)
        rays.push_back ({ { 0.5 + 9.0 * setup.nextDouble(), 0.5 + 7.0 * setup.nextDouble(), 0.5 + 3.0 * setup.nextDouble() },
                          spatial::uniformSphereDirection (setup.nextDouble(), setup.nextDouble()) });

    BENCHMARK ("RoomModel::intersect, 1024 rays")
    {
        auto sum = 0.0;
        for (const auto& ray : rays)
            if (const auto hit = room.intersect (ray))
                sum += hit->distanceM;
        return sum;
    };

    BENCHMARK ("1024 bounces (intersect + Lambert or mirror direction)")
    {
        spatial::RandomStream random (2, 0);
        spatial::Ray ray = rays.front();
        auto sum = 0.0;
        for (int bounce = 0; bounce < 1024; ++bounce)
        {
            const auto hit = room.intersect (ray);
            if (! hit)
                break;
            sum += hit->distanceM;
            const auto direction = random.nextDouble() < 0.5
                                       ? spatial::lambertDirection (hit->normal, random.nextDouble(), random.nextDouble())
                                       : spatial::reflectDirection (ray.direction, hit->normal);
            ray = { hit->pointM, direction };
        }
        return sum;
    };

    BENCHMARK ("Medium construction (ISO 9613-1, 8 bands x 33 tones)")
    {
        return spatial::Medium (21.5, 43.0);
    };

    const spatial::Medium medium;
    BENCHMARK ("Medium::airEnergyFactors, 1024 distances")
    {
        auto sum = 0.0;
        for (int i = 0; i < 1024; ++i)
            sum += medium.airEnergyFactors (0.01 * i)[7];
        return sum;
    };

    // L_max of a 10 s IR: about 3,430 m.
    BENCHMARK ("AirAttenuationTable construction, 3430 m in 1 m steps")
    {
        return spatial::AirAttenuationTable (medium, 3430.0);
    };

    const spatial::AirAttenuationTable airTable (medium, 3430.0);
    BENCHMARK ("AirAttenuationTable::energyFactors, 1024 distances")
    {
        auto sum = 0.0;
        for (int i = 0; i < 1024; ++i)
            sum += airTable.energyFactors (3.3 * i)[7];
        return sum;
    };

    BENCHMARK ("RandomStream::nextDouble x 1024")
    {
        spatial::RandomStream random (3, 0);
        auto sum = 0.0;
        for (int i = 0; i < 1024; ++i)
            sum += random.nextDouble();
        return sum;
    };

    BENCHMARK ("RandomStream construction x 1024")
    {
        std::uint64_t sum = 0;
        for (std::uint64_t index = 0; index < 1024; ++index)
            sum += spatial::RandomStream (4, index).nextUint64();
        return sum;
    };

    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("wood"));
    const spatial::SimulationScene scene { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials), { { 5.05, 4.0, 1.2 }, {} }, { { 5.0, 4.0, 1.2 }, {} }, medium };
    BENCHMARK ("applyPositionConstraints (copies the scene)")
    {
        return spatial::applyPositionConstraints (scene).source.positionM.x;
    };
}

TEST_CASE ("Early reflection benchmarks", "[!benchmark]")
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("plasterboard"));
    const spatial::SimulationScene scene { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, materials), { { 2.0, 3.0, 1.5 }, {} }, { { 7.0, 5.0, 1.2 }, {} }, {} };
    const auto frame = spatial::wetTimeFrame (scene, 10.0);

    for (const auto order : { 3, 6 })
    {
        spatial::ImageSourceSettings settings;
        settings.maxOrder = order;
        BENCHMARK ("computeImageSources, N = " + std::to_string (order))
        {
            return spatial::computeImageSources (scene, settings).size();
        };
    }

    for (const auto sampleRate : { 48000.0, 192000.0 })
    {
        const spatial::ReflectionFilterDesigner designer (sampleRate);
        BENCHMARK ("ReflectionFilterDesigner construction, " + std::to_string (static_cast<int> (sampleRate)) + " Hz")
        {
            return spatial::ReflectionFilterDesigner (sampleRate).fftSize();
        };
        BENCHMARK ("ReflectionFilterDesigner::design, " + std::to_string (static_cast<int> (sampleRate)) + " Hz")
        {
            return designer.design ({ 0.9, 0.9, 0.8, 0.7, 0.7, 0.6, 0.5, 0.4 }, 1234.56).taps.size();
        };
        BENCHMARK ("ReflectionFilterDesigner::design on a whole sample, " + std::to_string (static_cast<int> (sampleRate)) + " Hz")
        {
            return designer.design ({ 0.9, 0.9, 0.8, 0.7, 0.7, 0.6, 0.5, 0.4 }, 1234.0).taps.size();
        };
        BENCHMARK ("ReflectionFilterDesigner::design, flat, " + std::to_string (static_cast<int> (sampleRate)) + " Hz")
        {
            return designer.design ({ 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9, 0.9 }, 1234.56).taps.size();
        };

        for (const auto order : { 3, 6 })
        {
            spatial::ImageSourceSettings ism;
            ism.maxOrder = order;
            ism.maxPathLengthM = frame.maxPathLengthM (scene.medium.speedOfSound());
            const auto images = spatial::computeImageSources (scene, ism);
            spatial::ReflectionRenderSettings render;
            render.sampleRateHz = sampleRate;
            render.timeFrame = frame;
            render.minOrder = 1;
            render.maxOrder = order;
            BENCHMARK ("renderReflections, N = " + std::to_string (order) + ", " + std::to_string (static_cast<int> (sampleRate)) + " Hz")
            {
                return spatial::renderReflections (images, render).size();
            };
        }
    }
}

// Not a benchmark: prints how closely the reflection FIR follows the band
// amplitudes of one and three reflections on each preset material, how
// closely the direct sound follows its air absorption, and the error of
// reflections just after the origin (docs/known-limitations.md 2.2). Run
// with the tags [report][early].
TEST_CASE ("Early reflection filter accuracy report", "[report][early]")
{
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const spatial::ReflectionFilterDesigner designer (sampleRate);
        std::cout << "fs = " << static_cast<int> (sampleRate) << " Hz, " << designer.filterLength() << " taps; error at the midband frequencies [dB]\n";
        for (const auto& material : spatial::presetMaterials())
        {
            for (const auto order : { 1, 3 })
            {
                spatial::SimulationBands amplitude {};
                for (std::size_t band = 0; band < amplitude.size(); ++band)
                    amplitude[band] = std::pow ((1.0 - material.simulationAbsorption()[band]) * (1.0 - material.scattering), 0.5 * order);

                const auto position = 321.37;
                {
                    const auto filter = designer.design (amplitude, position);
                    std::cout << std::setw (16) << material.id << " x" << order;
                    for (std::size_t band = 0; band < amplitude.size(); ++band)
                    {
                        std::complex<double> sum;
                        for (std::size_t k = 0; k < filter.taps.size(); ++k)
                        {
                            const auto t = static_cast<double> (filter.firstSample) + static_cast<double> (k) - position;
                            const auto angle = -2.0 * std::numbers::pi * spatial::exactBandFrequenciesHz[band] * t / sampleRate;
                            sum += filter.taps[k] * std::complex<double> { std::cos (angle), std::sin (angle) };
                        }
                        std::cout << std::setw (8) << std::fixed << std::setprecision (2) << 20.0 * std::log10 (std::abs (sum) / amplitude[band]);
                    }
                    std::cout << "\n";
                }
            }
        }

        // The direct sound on sample 0 of the Wet IR, through air only
        // (20 degC, 50 %): the largest error from 20 Hz to 20 kHz (61
        // frequencies on a log scale) and at the midband frequencies.
        const spatial::Medium air;
        for (const auto distance : { 1.0, 10.0, 30.0, 100.0, 150.0 })
        {
            spatial::ImageSource direct;
            direct.order = 0;
            direct.arrivalTimeSeconds = 1.0;
            const auto energy = air.airEnergyFactors (distance);
            for (std::size_t band = 0; band < direct.amplitude.size(); ++band)
                direct.amplitude[band] = std::sqrt (energy[band]) / distance;

            spatial::ReflectionRenderSettings settings;
            settings.sampleRateHz = sampleRate;
            settings.timeFrame = { 1.0, 1.0 };
            settings.minOrder = 0;
            settings.maxOrder = 0;
            const auto ir = spatial::renderReflections (std::span { &direct, 1 }, settings);

            const auto errorDb = [&] (double frequency)
            {
                const auto weights = spatial::bandSplitWeights (frequency);
                auto target = 0.0;
                for (std::size_t band = 0; band < weights.size(); ++band)
                    target += direct.amplitude[band] * weights[band];
                std::complex<double> sum;
                for (std::size_t n = 0; n < ir.size(); ++n)
                {
                    const auto angle = -2.0 * std::numbers::pi * frequency * static_cast<double> (n) / sampleRate;
                    sum += static_cast<double> (ir[n]) * std::complex<double> { std::cos (angle), std::sin (angle) };
                }
                return 20.0 * std::log10 (std::abs (sum) / target);
            };

            auto largest = 0.0;
            for (int i = 0; i <= 60; ++i)
            {
                const auto error = errorDb (20.0 * std::pow (1000.0, i / 60.0));
                if (std::abs (error) > std::abs (largest))
                    largest = error;
            }
            std::cout << "  direct " << std::setw (5) << std::setprecision (0) << distance << " m";
            for (const auto frequency : spatial::exactBandFrequenciesHz)
                std::cout << std::setw (8) << std::setprecision (2) << errorDb (frequency);
            std::cout << "  largest " << std::setprecision (2) << largest << "\n";
        }

        // Reflections just after the origin of the Wet IR: the part of the
        // fractional delay before sample 0 is dropped. The largest error
        // from 20 Hz to 20 kHz, for a flat reflection and for one on the
        // absorber panel.
        const auto* panel = spatial::findPresetMaterial ("absorber_panel");
        for (const auto position : { 0.25, 0.5, 1.0, 1.5, 2.5, 4.5, 8.5, 16.5, 32.5, 64.5, 126.5 })
        {
            std::cout << "  after the origin " << std::setw (6) << std::setprecision (2) << position << " samples:";
            for (const auto flatAmplitude : { true, false })
            {
                spatial::ImageSource reflection;
                reflection.order = 1;
                reflection.arrivalTimeSeconds = 1.0 + position / sampleRate;
                for (std::size_t band = 0; band < reflection.amplitude.size(); ++band)
                    reflection.amplitude[band] = flatAmplitude ? 1.0 : std::sqrt ((1.0 - panel->simulationAbsorption()[band]) * (1.0 - panel->scattering));

                spatial::ReflectionRenderSettings settings;
                settings.sampleRateHz = sampleRate;
                settings.timeFrame = { 1.0, 1.0 };
                const auto ir = spatial::renderReflections (std::span { &reflection, 1 }, settings);

                auto largest = 0.0;
                for (int i = 0; i <= 60; ++i)
                {
                    const auto frequency = 20.0 * std::pow (1000.0, i / 60.0);
                    const auto weights = spatial::bandSplitWeights (frequency);
                    auto target = 0.0;
                    for (std::size_t band = 0; band < weights.size(); ++band)
                        target += reflection.amplitude[band] * weights[band];
                    std::complex<double> sum;
                    for (std::size_t n = 0; n < ir.size(); ++n)
                    {
                        const auto angle = -2.0 * std::numbers::pi * frequency * static_cast<double> (n) / sampleRate;
                        sum += static_cast<double> (ir[n]) * std::complex<double> { std::cos (angle), std::sin (angle) };
                    }
                    const auto error = 20.0 * std::log10 (std::abs (sum) / target);
                    if (std::abs (error) > std::abs (largest))
                        largest = error;
                }
                std::cout << (flatAmplitude ? "  flat " : "  absorber_panel ") << std::setw (6) << largest;
            }
            std::cout << "\n";
        }
    }
}

namespace
{
std::array<spatial::AcousticMaterial, spatial::faceCount> flatMaterials (double absorption, double scattering)
{
    spatial::MaterialBands bands {};
    bands.fill (absorption);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (spatial::makeCustomMaterial ("report", bands, scattering));
    return materials;
}

std::array<spatial::AcousticMaterial, spatial::faceCount> mixedPresetMaterials()
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    const std::array ids { "concrete", "brick", "marble", "wood", "carpet", "plasterboard" };
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
        materials[face] = *spatial::findPresetMaterial (ids[face]);
    return materials;
}

// Traces the groups of several tracers on one pool of threads, taking the
// groups in turn from each tracer (one shared pool, threading-model.md 1).
// Returns the wall time at which each tracer's last group finished.
std::vector<double> traceOnPool (const std::vector<const spatial::RayTracer*>& tracers, unsigned threadCount, std::vector<spatial::RayTracingResult>* results = nullptr,
                                 const std::function<bool()>& keepGoing = {})
{
    const auto jobs = tracers.size() * spatial::RayTracingSettings::groupCount;
    std::vector<spatial::RayGroupAccumulator> accumulators;
    for (const auto* tracer : tracers)
        accumulators.emplace_back (*tracer);
    std::vector<double> finished (tracers.size(), 0.0);
    std::mutex mutex;
    std::atomic<std::size_t> next { 0 };
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < threadCount; ++i)
        threads.emplace_back ([&] {
            for (auto job = next++; job < jobs; job = next++)
            {
                const auto instance = job % tracers.size();
                const auto group = job / tracers.size();
                auto result = tracers[instance]->traceGroup (group, keepGoing);
                const std::scoped_lock lock (mutex);
                accumulators[instance].add (group, std::move (result));
                if (accumulators[instance].complete())
                    finished[instance] = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
            }
        });
    for (auto& thread : threads)
        thread.join();
    if (results != nullptr)
        for (auto& accumulator : accumulators)
            results->push_back (accumulator.take());
    return finished;
}

double bandTotal (const spatial::EnergyHistogram& histogram, std::size_t band)
{
    auto total = 0.0;
    for (std::size_t bin = 0; bin < histogram.binCount(); ++bin)
        total += histogram.at (spatial::HistogramChannel::mono, bin)[band];
    return total;
}

// The first 50 ms window where the histogram falls more than 1 dB below
// the reference, and the level of the reference's decay curve there
// (relative to its start). Negative time: no such window.
std::pair<double, double> cutPoint (const spatial::EnergyHistogram& histogram, const spatial::EnergyHistogram& reference, std::size_t band)
{
    const auto binsPerWindow = static_cast<std::size_t> (std::lround (0.05 / histogram.binWidthSeconds()));
    const auto total = bandTotal (reference, band);
    auto before = 0.0;
    for (std::size_t first = 0; first < histogram.binCount(); first += binsPerWindow)
    {
        auto value = 0.0;
        auto target = 0.0;
        for (auto bin = first; bin < std::min (first + binsPerWindow, histogram.binCount()); ++bin)
        {
            value += histogram.at (spatial::HistogramChannel::mono, bin)[band];
            target += reference.at (spatial::HistogramChannel::mono, bin)[band];
        }
        if (target > 0.0 && value < target * std::pow (10.0, -0.1))
            return { static_cast<double> (first) * histogram.binWidthSeconds(), 10.0 * std::log10 ((total - before) / total) };
        before += target;
    }
    return { -1.0, 0.0 };
}
} // namespace

// Not a benchmark: the time of the ray tracer and the energy that its limits
// cut off (docs/performance.md 8, acoustic-model.md 4.6 and 4.7 condition
// 7). Run with the tag [report] in the release preset.
TEST_CASE ("Ray tracing cost and truncation report", "[report][raytracing]")
{
    struct Case
    {
        const char* name;
        spatial::SimulationScene scene;
        double irSeconds;
        std::size_t band;
    };
    const std::vector<Case> cases {
        { "1 x 1 x 1 m, alpha 0.02, s 0.2, IR 10 s", { spatial::RoomModel ({ 1.0, 1.0, 1.0 }, flatMaterials (0.02, 0.2)), { { 0.3, 0.3, 0.4 }, {} }, { { 0.7, 0.65, 0.6 }, {} }, {} }, 10.0, 3 },
        { "10 x 8 x 4 m, alpha 0.02, s 0.2, IR 10 s", { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, flatMaterials (0.02, 0.2)), { { 2.5, 2.0, 1.5 }, {} }, { { 7.0, 5.5, 1.7 }, {} }, {} }, 10.0, 3 },
        { "100 x 100 x 50 m, alpha 0.02, s 0.2, IR 10 s", { spatial::RoomModel ({ 100.0, 100.0, 50.0 }, flatMaterials (0.02, 0.2)), { { 30.0, 40.0, 10.0 }, {} }, { { 70.0, 60.0, 12.0 }, {} }, {} }, 10.0, 3 },
        { "10 x 8 x 4 m, six preset materials, IR 2 s", { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, mixedPresetMaterials()), { { 2.5, 2.0, 1.5 }, {} }, { { 7.0, 5.5, 1.7 }, {} }, {} }, 2.0, 3 },
    };
    const std::array qualities { std::pair { "Draft ", spatial::SimulationQuality::draft }, std::pair { "Normal", spatial::SimulationQuality::normal },
                                 std::pair { "High  ", spatial::SimulationQuality::high }, std::pair { "Ultra ", spatial::SimulationQuality::ultra } };
    constexpr unsigned poolThreads = 16;

    std::cout << std::fixed;
    for (const auto& c : cases)
    {
        std::cout << c.name << " (band " << c.band << ", " << poolThreads << " threads)\n";
        for (const auto& [label, quality] : qualities)
        {
            const auto preset = spatial::qualityPreset (quality);
            spatial::RayTracingSettings settings;
            settings.rayCount = preset.rayCount;
            settings.maxReflections = preset.maxReflections;
            settings.timeFrame = spatial::wetTimeFrame (c.scene, c.irSeconds);
            settings.seed = 1;

            const auto run = [&] (const spatial::RayTracingSettings& s, double& seconds) {
                const spatial::RayTracer tracer (c.scene, s);
                std::vector<spatial::RayTracingResult> results;
                seconds = traceOnPool ({ &tracer }, poolThreads, &results).front();
                return std::move (results.front());
            };
            auto productSeconds = 0.0;
            const auto product = run (settings, productSeconds);
            auto thresholdOnly = settings;
            thresholdOnly.maxReflections = spatial::RayTracingSettings::maxMaxReflections;
            auto thresholdSeconds = 0.0;
            const auto onlyThreshold = run (thresholdOnly, thresholdSeconds);
            auto unlimited = thresholdOnly;
            unlimited.energyThreshold = 0.0;
            auto unlimitedSeconds = 0.0;
            const auto reference = run (unlimited, unlimitedSeconds);

            const auto& st = product.statistics;
            const auto reflectionsPerRay = static_cast<double> (st.reflections) / static_cast<double> (st.rays);
            const auto loss = [&] (const spatial::RayTracingResult& r) { return 100.0 * (1.0 - bandTotal (r.histogram, c.band) / bandTotal (reference.histogram, c.band)); };
            const auto [cutSeconds, cutLevel] = cutPoint (product.histogram, reference.histogram, c.band);
            std::cout << "  " << label << " " << std::setw (7) << preset.rayCount << " rays, max " << std::setw (4) << preset.maxReflections
                      << ": " << std::setprecision (3) << std::setw (7) << productSeconds << " s, " << std::setprecision (0) << std::setw (5) << reflectionsPerRay << " refl/ray, "
                      << std::setprecision (1) << std::setw (5) << 1e9 * productSeconds * poolThreads / static_cast<double> (st.reflections) << " ns/refl/thread"
                      << " | ended: path " << std::setprecision (3) << std::setw (6) << st.endedAtMaxPath[c.band]
                      << " threshold " << std::setw (6) << st.endedBelowThreshold[c.band]
                      << " max refl " << std::setw (6) << st.endedAtMaxReflections[c.band]
                      << " | energy lost: product " << std::setprecision (2) << std::setw (6) << loss (product) << " %, threshold only " << std::setw (6) << loss (onlyThreshold) << " %"
                      << " | cut " << (cutSeconds < 0.0 ? std::string ("none") : std::to_string (cutSeconds).substr (0, 5) + " s at " + std::to_string (cutLevel).substr (0, 6) + " dB")
                      << " | unlimited " << std::setprecision (3) << unlimitedSeconds << " s\n";
        }
    }

    // Threads, on the heaviest case of the product settings.
    {
        const auto& c = cases.front();
        spatial::RayTracingSettings settings;
        const auto preset = spatial::qualityPreset (spatial::SimulationQuality::ultra);
        settings.rayCount = preset.rayCount;
        settings.maxReflections = preset.maxReflections;
        settings.timeFrame = spatial::wetTimeFrame (c.scene, c.irSeconds);
        const spatial::RayTracer tracer (c.scene, settings);
        std::cout << c.name << ", Ultra: threads";
        for (const unsigned threads : { 1U, 4U, 8U, 16U, 30U })
            std::cout << "  " << threads << ": " << std::setprecision (3) << traceOnPool ({ &tracer }, threads).front() << " s";
        std::cout << "\n";
    }

    // The longest time between two keepGoing calls on one thread
    // (threading-model.md 3 and 5: how soon a job sees a cancellation, and
    // how often it can report that it is alive). The lossless room reaches
    // the reflection limit of every preset.
    {
        const spatial::SimulationScene lossless { spatial::RoomModel ({ 1.0, 1.0, 1.0 }, flatMaterials (0.0, 0.2)), { { 0.3, 0.3, 0.4 }, {} }, { { 0.7, 0.65, 0.6 }, {} }, {} };
        const std::array rooms { std::pair { "1 x 1 x 1 m, alpha 0.02", cases.front().scene }, std::pair { "1 x 1 x 1 m, alpha 0", lossless } };
        for (const auto& [roomName, scene] : rooms)
        {
            std::cout << roomName << ", s 0.2, IR 10 s, longest time between keepGoing calls on one thread (" << poolThreads << " threads):";
            for (const auto& [label, quality] : qualities)
            {
                const auto preset = spatial::qualityPreset (quality);
                spatial::RayTracingSettings settings;
                settings.rayCount = preset.rayCount;
                settings.maxReflections = preset.maxReflections;
                settings.timeFrame = spatial::wetTimeFrame (scene, 10.0);
                const spatial::RayTracer tracer (scene, settings);
                std::atomic<std::int64_t> longestNs { 0 };
                const auto keepGoing = [&longestNs] {
                    // Every pool thread is new, so its last call starts unset.
                    thread_local std::chrono::steady_clock::time_point last {};
                    const auto now = std::chrono::steady_clock::now();
                    if (last != std::chrono::steady_clock::time_point {})
                    {
                        const auto gap = std::chrono::duration_cast<std::chrono::nanoseconds> (now - last).count();
                        auto seen = longestNs.load();
                        while (gap > seen && ! longestNs.compare_exchange_weak (seen, gap))
                        {
                        }
                    }
                    last = now;
                    return true;
                };
                traceOnPool ({ &tracer }, poolThreads, nullptr, keepGoing);
                std::cout << "  " << label << " " << std::setprecision (1) << 1e-6 * static_cast<double> (longestNs.load()) << " ms";
            }
            std::cout << "\n";
        }
    }

    // Several instances on one shared pool of 16 threads, all asked at once.
    for (const auto quality : { spatial::SimulationQuality::draft, spatial::SimulationQuality::normal })
    {
        const auto& c = cases.back();
        spatial::RayTracingSettings settings;
        const auto preset = spatial::qualityPreset (quality);
        settings.rayCount = preset.rayCount;
        settings.maxReflections = preset.maxReflections;
        settings.timeFrame = spatial::wetTimeFrame (c.scene, c.irSeconds);
        const spatial::RayTracer tracer (c.scene, settings);
        std::cout << c.name << (quality == spatial::SimulationQuality::draft ? ", Draft" : ", Normal") << ", instances on one pool of 16 threads:";
        for (const std::size_t instances : { std::size_t { 1 }, std::size_t { 4 }, std::size_t { 16 } })
        {
            const std::vector<const spatial::RayTracer*> tracers (instances, &tracer);
            const auto finished = traceOnPool (tracers, poolThreads);
            const auto last = *std::max_element (finished.begin(), finished.end());
            const auto first = *std::min_element (finished.begin(), finished.end());
            std::cout << "  " << instances << ": first " << std::setprecision (3) << first << " s, last " << last << " s";
        }
        std::cout << "\n";
    }
}

// Not a benchmark: how much one ray's diffuse contribution stands out in a
// time bin when the listener is near a face (acoustic-model.md 4.7,
// condition 5). For every bin with energy: the largest single diffuse
// contribution divided by the bin's total. Run with the tag [report].
TEST_CASE ("Diffuse contribution spike report", "[report][raytracing]")
{
    std::cout << std::fixed;
    for (const auto wallDistance : { 0.1, 0.3, 1.0 })
        for (const std::uint64_t rays : { std::uint64_t { 4096 }, std::uint64_t { 16384 }, std::uint64_t { 65536 } })
        {
            const spatial::SimulationScene scene { spatial::RoomModel ({ 6.0, 5.0, 3.5 }, flatMaterials (0.1, 0.3)), { { 4.0, 2.0, 1.5 }, {} }, { { wallDistance, 2.5, 1.7 }, {} }, {} };
            spatial::RayTracingSettings settings;
            settings.rayCount = rays;
            settings.timeFrame = spatial::wetTimeFrame (scene, 1.0);
            settings.recordLargestDiffuseRain = true;
            const auto result = spatial::traceRays (scene, settings);
            for (const std::size_t band : { std::size_t { 3 }, std::size_t { 7 } })
            {
                std::vector<double> shares;
                for (std::size_t bin = 0; bin < result.histogram.binCount(); ++bin)
                {
                    const auto total = result.histogram.at (spatial::HistogramChannel::mono, bin)[band];
                    if (total > 0.0)
                        shares.push_back (result.largestDiffuseRain[bin][band] / total);
                }
                std::sort (shares.begin(), shares.end());
                const auto at = [&shares] (double q) { return shares[static_cast<std::size_t> (q * static_cast<double> (shares.size() - 1))]; };
                const auto over = std::count_if (shares.begin(), shares.end(), [] (double share) { return share > 0.5; });
                std::cout << "listener " << std::setprecision (1) << wallDistance << " m from the wall, " << std::setw (5) << rays << " rays, band " << band
                          << ": share of the largest single contribution per bin: median " << std::setprecision (3) << at (0.5) << ", 99 % " << at (0.99)
                          << ", max " << shares.back() << ", bins over 0.5: " << over << " of " << shares.size() << "\n";
            }
        }
}

// Not a benchmark: how much the histogram scatters from seed to seed when
// the listener is near a face and the receiver sphere shrinks
// (acoustic-model.md 4.4 and 4.7, condition 4). For 16 seeds: the
// coefficient of variation (standard deviation / mean) of each time bin
// between 20 and 500 ms, and of each 10 ms window, as the median over the
// bins. Run with the tag [report].
TEST_CASE ("Receiver sphere variance report", "[report][raytracing]")
{
    constexpr std::size_t band = 3;
    constexpr std::size_t seeds = 16;
    std::cout << std::fixed;
    for (const auto wallDistance : { 0.1, 0.3, 1.0 })
        for (const std::uint64_t rays : { std::uint64_t { 4096 }, std::uint64_t { 16384 }, std::uint64_t { 65536 } })
            for (const bool sphereOnly : { true, false })
            {
                const spatial::SimulationScene scene { spatial::RoomModel ({ 6.0, 5.0, 3.5 }, flatMaterials (0.1, 0.3)), { { 4.0, 2.0, 1.5 }, {} }, { { wallDistance, 2.5, 1.7 }, {} }, {} };
                std::vector<spatial::RayTracingResult> results;
                auto radius = 0.0;
                for (std::size_t seed = 0; seed < seeds; ++seed)
                {
                    spatial::RayTracingSettings settings;
                    settings.rayCount = rays;
                    settings.timeFrame = spatial::wetTimeFrame (scene, 1.0);
                    settings.seed = seed;
                    settings.addDiffuseRain = ! sphereOnly;
                    const spatial::RayTracer tracer (scene, settings);
                    radius = tracer.receiverRadiusM();
                    traceOnPool ({ &tracer }, 16, &results);
                }
                const auto medianVariation = [&] (std::size_t binsPerValue) {
                    std::vector<double> variations;
                    const auto firstBin = static_cast<std::size_t> (0.02 / results.front().histogram.binWidthSeconds());
                    const auto endBin = static_cast<std::size_t> (0.5 / results.front().histogram.binWidthSeconds());
                    for (auto first = firstBin; first + binsPerValue <= endBin; first += binsPerValue)
                    {
                        std::vector<double> values;
                        for (const auto& result : results)
                        {
                            auto value = 0.0;
                            for (auto bin = first; bin < first + binsPerValue; ++bin)
                                value += result.histogram.at (spatial::HistogramChannel::mono, bin)[band];
                            values.push_back (value);
                        }
                        auto mean = 0.0;
                        for (const auto value : values)
                            mean += value / static_cast<double> (values.size());
                        auto variance = 0.0;
                        for (const auto value : values)
                            variance += (value - mean) * (value - mean) / static_cast<double> (values.size() - 1);
                        if (mean > 0.0)
                            variations.push_back (std::sqrt (variance) / mean);
                    }
                    if (variations.empty())
                        return 0.0;
                    std::sort (variations.begin(), variations.end());
                    return variations[variations.size() / 2];
                };
                std::cout << "listener " << std::setprecision (1) << wallDistance << " m from the wall (r_eff " << std::setprecision (2) << radius << " m), "
                          << std::setw (5) << rays << " rays, " << (sphereOnly ? "sphere only" : "sphere and diffuse rain")
                          << ": median variation per 1 ms bin " << std::setprecision (3) << medianVariation (1) << ", per 10 ms window " << medianVariation (10) << "\n";
            }
}

// Not a benchmark: the time to turn a finished ray tracing into the IR
// (generateImpulseResponse: image sources, early and direct FIRs in three
// channels, late reverberation in three channels) and to analyse it
// (analyzeImpulseResponse, mono), for IR lengths 0.5-10 s at 44.1, 48 and
// 96 kHz, in a 10 x 8 x 4 m room of six preset materials traced at Normal
// (docs/performance.md 9), and the same for the headphone playback with the
// HRTF prepared beforehand (performance.md 10). Median of 5 runs on one
// thread. Run with the tag [report].
TEST_CASE ("IR generation time report", "[report][ir]")
{
    const spatial::SimulationScene scene { spatial::RoomModel ({ 10.0, 8.0, 4.0 }, mixedPresetMaterials()), { { 2.5, 2.0, 1.5 }, {} }, { { 7.0, 5.5, 1.7 }, { 30.0, 0.0 } }, {} };
    const auto preset = spatial::qualityPreset (spatial::SimulationQuality::normal);
    const auto median = [] (std::vector<double> values) {
        std::sort (values.begin(), values.end());
        if (values.empty())
            return 0.0;
        return values[values.size() / 2];
    };

    // The headphone playback needs the HRTF at each sample rate.
    std::vector<std::shared_ptr<const spatial::BinauralHrtf>> hrtfs;
    for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
        hrtfs.push_back (std::make_shared<const spatial::BinauralHrtf> (*spatial::prepareBinauralHrtf (spatial::hrtfdata::riecKemar080(), sampleRate)));

    std::cout << std::fixed
              << "IR length, sample rate: generateImpulseResponse for the speakers (of which late reverberation), analyzeImpulseResponse, "
                 "generateImpulseResponse for headphones [ms]\n";
    for (const auto lengthSeconds : { 0.5, 2.0, 5.0, 10.0 })
    {
        spatial::RayTracingSettings settings;
        settings.rayCount = preset.rayCount;
        settings.maxReflections = preset.maxReflections;
        settings.timeFrame = spatial::wetTimeFrame (scene, lengthSeconds);
        settings.seed = 1;
        const spatial::RayTracer tracer (scene, settings);
        std::vector<spatial::RayTracingResult> results;
        traceOnPool ({ &tracer }, 16, &results);
        const auto& histogram = results.front().histogram;

        for (std::size_t rate = 0; rate < 3; ++rate)
        {
            const auto sampleRate = hrtfs[rate]->sampleRateHz();
            spatial::ImpulseResponseSettings irSettings;
            irSettings.sampleRateHz = sampleRate;
            auto headphoneSettings = irSettings;
            headphoneSettings.playback = spatial::PlaybackMode::headphones;
            headphoneSettings.hrtf = hrtfs[rate];
            std::vector<double> whole, late, analysis, headphones;
            for (int run = 0; run < 5; ++run)
            {
                auto start = std::chrono::steady_clock::now();
                const auto response = spatial::generateImpulseResponse (scene, tracer.settings(), histogram, irSettings);
                whole.push_back (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count());

                spatial::LateReverbSettings lateSettings;
                lateSettings.sampleRateHz = sampleRate;
                lateSettings.timeFrame = tracer.settings().timeFrame;
                lateSettings.roomVolumeM3 = scene.room.volume();
                lateSettings.speedOfSoundMetresPerSecond = scene.medium.speedOfSound();
                lateSettings.seed = 1;
                start = std::chrono::steady_clock::now();
                const auto lateOnly = spatial::renderLateReverb (histogram, lateSettings);
                late.push_back (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count());

                start = std::chrono::steady_clock::now();
                const auto analysed = spatial::analyzeImpulseResponse (response);
                analysis.push_back (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count());
                start = std::chrono::steady_clock::now();
                const auto binaural = spatial::generateImpulseResponse (scene, tracer.settings(), histogram, headphoneSettings);
                headphones.push_back (std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count());
                REQUIRE (response.accepted);
                REQUIRE (! lateOnly.channels[0].empty());
                REQUIRE (analysed.c80Db.has_value());
                REQUIRE (! binaural.early[1].empty());
            }
            std::cout << std::setprecision (1) << std::setw (5) << lengthSeconds << " s, " << std::setw (6) << static_cast<int> (sampleRate) << " Hz: "
                      << std::setw (8) << median (whole) << " (" << std::setw (8) << median (late) << "), " << std::setw (8) << median (analysis) << ", "
                      << std::setw (8) << median (headphones) << "\n";
        }
    }
}

// The preparation of the embedded HRTF (acoustic-model.md 5.3): decoding the
// data, equaliseHrtf at 48 kHz, and resampleHrtf to each sample rate
// (performance.md 10). Median of 5 runs.
TEST_CASE ("HRTF preparation time report", "[report][hrtf]")
{
    const auto median = [] (std::vector<double> values) {
        std::sort (values.begin(), values.end());
        return values[values.size() / 2];
    };
    const auto milliseconds = [] (std::chrono::steady_clock::time_point start) {
        return std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
    };

    std::vector<double> decode, equalise;
    std::optional<spatial::BinauralHrtf> equalised;
    for (int run = 0; run < 5; ++run)
    {
        auto start = std::chrono::steady_clock::now();
        const auto measurement = spatial::hrtfdata::riecKemar080();
        decode.push_back (milliseconds (start));
        start = std::chrono::steady_clock::now();
        equalised = spatial::equaliseHrtf (measurement);
        equalise.push_back (milliseconds (start));
        REQUIRE (equalised.has_value());
    }
    std::cout << std::fixed << std::setprecision (1) << "HRTF preparation [ms]: riecKemar080 " << median (decode) << ", equaliseHrtf (48000 Hz) " << median (equalise) << "\n";
    for (const auto sampleRate : { 8000.0, 44100.0, 88200.0, 96000.0, 192000.0, 384000.0 })
    {
        std::vector<double> resample;
        for (int run = 0; run < 5; ++run)
        {
            const auto start = std::chrono::steady_clock::now();
            const auto resampled = spatial::resampleHrtf (*equalised, sampleRate);
            resample.push_back (milliseconds (start));
            REQUIRE (resampled.taps() > 0);
        }
        std::cout << "  resampleHrtf to " << std::setw (6) << static_cast<int> (sampleRate) << " Hz: " << std::setw (7) << median (resample) << "\n";
    }
}

// Not a benchmark: condition 8 of acoustic-model.md 5.4 (recorded, not a
// pass/fail check) and the spread between seeds of conditions 5 and 6
// (docs/known-limitations.md). Run with the tag [report].
TEST_CASE ("Late reverberation re-analysis report", "[report][late]")
{
    constexpr double sampleRate = 48000.0;
    constexpr double binWidth = 0.001;
    const auto makeHistogram = [] (double lengthSeconds, const std::function<spatial::SimulationBands (double)>& energy) {
        const auto bins = static_cast<std::size_t> (std::ceil (lengthSeconds / binWidth - 1e-9));
        spatial::EnergyHistogram histogram (bins, binWidth);
        for (std::size_t bin = 0; bin < bins; ++bin)
            for (const auto channel : spatial::allIrChannels)
                histogram.add (channel, bin, energy ((static_cast<double> (bin) + 0.5) * binWidth));
        return histogram;
    };
    const auto settingsFor = [] (double volumeM3, double lengthSeconds, std::uint64_t seed) {
        spatial::LateReverbSettings settings;
        settings.sampleRateHz = sampleRate;
        settings.timeFrame = { 0.02, lengthSeconds };
        settings.roomVolumeM3 = volumeM3;
        settings.seed = seed;
        return settings;
    };
    std::cout << std::fixed << std::setprecision (2);

    // Condition 8: bands alternately 0 and -10 dB, the waveform re-analysed
    // with H_b (the synthesis filters), minus beta_b E_b.
    {
        const auto beta = spatial::bandPowerFractions (sampleRate);
        spatial::SimulationBands energy;
        for (std::size_t band = 0; band < energy.size(); ++band)
            energy[band] = band % 2 == 0 ? 1e-6 : 1e-7;
        const auto histogram = makeHistogram (10.0, [&] (double) { return energy; });
        const auto late = spatial::renderLateReverb (histogram, settingsFor (1000.0, 10.0, 1));
        const auto& samples = late.channels[0];
        const auto size = spatial::nextPowerOfTwo (samples.size());
        const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (size)));
        std::vector<std::complex<double>> bins (size);
        for (std::size_t n = 0; n < samples.size(); ++n)
            bins[n] = static_cast<double> (samples[n]);
        fft.forward (bins);
        std::cout << "condition 8 (bands 10 dB apart), re-analysed with H_b minus beta_b E_b [dB]:";
        for (std::size_t band = 0; band < energy.size(); ++band)
        {
            auto sum = 0.0;
            for (std::size_t k = 0; k < size; ++k)
            {
                const auto weight = spatial::lateReverbBandWeights (static_cast<double> (std::min (k, size - k)) * sampleRate / static_cast<double> (size))[band];
                sum += weight * weight * std::norm (bins[k]);
            }
            sum /= static_cast<double> (size);
            std::cout << " " << std::showpos << 10.0 * std::log10 (sum / (beta[band] * energy[band] * static_cast<double> (histogram.binCount()))) << std::noshowpos;
        }
        std::cout << "\n";
    }

    // Condition 5: T30 per seed for three profiles, error against the input.
    struct Profile
    {
        const char* name;
        spatial::SimulationBands reverberationSeconds;
        double lengthSeconds;
        double volumeM3;
    };
    for (const auto& profile : { Profile { "gentle (1.6 ... 1.1 s)", { 1.6, 1.55, 1.5, 1.45, 1.4, 1.3, 1.2, 1.1 }, 2.5, 2000.0 },
                                 Profile { "hall (2.4 ... 0.7 s)", { 2.4, 2.2, 2.0, 1.8, 1.6, 1.3, 1.0, 0.7 }, 3.0, 5000.0 },
                                 Profile { "step x3 at 2.83 kHz (0.95 / 0.30 s)", { 0.95, 0.95, 0.95, 0.95, 0.95, 0.3, 0.3, 0.3 }, 2.0, 300.0 } })
    {
        const auto histogram = makeHistogram (profile.lengthSeconds, [&] (double t) {
            spatial::SimulationBands bands;
            for (std::size_t band = 0; band < bands.size(); ++band)
                bands[band] = 1e-6 * std::pow (10.0, -6.0 * t / profile.reverberationSeconds[band]);
            return bands;
        });
        constexpr int seeds = 16;
        spatial::SimulationBands mean {}, worst {};
        for (std::uint64_t seed = 1; seed <= seeds; ++seed)
        {
            const auto late = spatial::renderLateReverb (histogram, settingsFor (profile.volumeM3, profile.lengthSeconds, seed));
            const auto decay = spatial::analyzeDecay (late.channels[0], sampleRate, profile.lengthSeconds);
            for (std::size_t band = 0; band < mean.size(); ++band)
            {
                const auto error = decay.bands[band].t30Seconds.value_or (0.0) / profile.reverberationSeconds[band] - 1.0;
                mean[band] += 100.0 * error / seeds;
                worst[band] = std::max (worst[band], 100.0 * std::abs (error));
            }
        }
        std::cout << "condition 5, " << profile.name << ", T30 error over " << seeds << " seeds [%]: mean";
        for (const auto value : mean)
            std::cout << " " << std::showpos << value << std::noshowpos;
        std::cout << " | largest";
        for (const auto value : worst)
            std::cout << " " << value;
        std::cout << "\n";
    }

    // Condition 6: one reflection as an image source and as a histogram
    // value, per seed.
    struct Reflection
    {
        double volumeM3;
        double arrivalSeconds;
    };
    for (const auto test : { Reflection { 30.0, 0.3 }, Reflection { 1000.0, 0.5 }, Reflection { 100000.0, 1.8 }, Reflection { 100000.0, 0.2 } })
    {
        constexpr double amplitude = 0.01;
        const auto lengthSeconds = test.arrivalSeconds + 0.1;
        spatial::ImageSource image;
        image.order = 1;
        image.arrivalTimeSeconds = 0.02 + test.arrivalSeconds;
        image.amplitude.fill (amplitude);
        spatial::ReflectionRenderSettings render;
        render.sampleRateHz = sampleRate;
        render.timeFrame = { 0.02, lengthSeconds };
        const auto early = spatial::renderReflections (std::span<const spatial::ImageSource> (&image, 1), render);
        auto earlyEnergy = 0.0;
        for (const auto sample : early)
            earlyEnergy += static_cast<double> (sample) * static_cast<double> (sample);
        const auto bin = static_cast<std::size_t> (test.arrivalSeconds / binWidth);
        const auto histogram = makeHistogram (lengthSeconds, [&] (double t) {
            spatial::SimulationBands bands {};
            if (static_cast<std::size_t> (t / binWidth) == bin)
                bands.fill (amplitude * amplitude);
            return bands;
        });
        std::cout << "condition 6, V " << std::setprecision (0) << test.volumeM3 << " m3, arrival " << std::setprecision (2) << test.arrivalSeconds
                  << " s, late / early per seed [dB]:";
        auto mean = 0.0;
        for (std::uint64_t seed = 1; seed <= 16; ++seed)
        {
            const auto late = spatial::renderLateReverb (histogram, settingsFor (test.volumeM3, lengthSeconds, seed));
            auto lateEnergy = 0.0;
            for (const auto sample : late.channels[0])
                lateEnergy += static_cast<double> (sample) * static_cast<double> (sample);
            mean += lateEnergy / 16.0;
            std::cout << " " << std::showpos << 10.0 * std::log10 (lateEnergy / earlyEnergy) << std::noshowpos;
        }
        std::cout << " | mean energy " << std::showpos << 10.0 * std::log10 (mean / earlyEnergy) << std::noshowpos << "\n";
    }
}

// Not a benchmark: what recording the room view's sample rays costs the ray
// tracing (docs/performance.md 13, Step 8): the first 32 rays up to their
// 4th reflection, as the plug-in records them, against no recording. Room 03
// of the listening IRs (2 s IR), Draft, Normal and High on a pool of 16
// threads, Draft and Normal also on one thread; the median of 7 runs of
// each, taken in turn.
TEST_CASE ("Sample ray recording cost report", "[report][paths]")
{
    const auto custom = [] (const char* id) {
        const auto* preset = spatial::findPresetMaterial (id);
        return spatial::makeCustomMaterial (preset->name, preset->absorption, 0.3);
    };
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (custom ("wood"));
    materials[spatial::faceIndex (spatial::Face::left)] = custom ("absorber_panel");
    materials[spatial::faceIndex (spatial::Face::ceiling)] = custom ("absorber_panel");
    const auto scene = spatial::applyPositionConstraints (
        { spatial::RoomModel ({ 7.0, 6.0, 3.2 }, materials), { { 2.0, 2.0, 1.5 }, {} }, { { 5.0, 4.2, 1.5 }, {} }, spatial::Medium (20.0, 50.0) });
    const auto median = [] (std::vector<double> values) {
        std::sort (values.begin(), values.end());
        return values[values.size() / 2];
    };

    std::cout << std::fixed << std::setprecision (2) << "quality threads without_ms with_ms difference_ms difference_%\n";
    const std::array qualities { std::pair { "draft", spatial::SimulationQuality::draft }, std::pair { "normal", spatial::SimulationQuality::normal },
                                 std::pair { "high", spatial::SimulationQuality::high } };
    for (const auto& [name, quality] : qualities)
    {
        const auto preset = spatial::qualityPreset (quality);
        spatial::RayTracingSettings settings;
        settings.rayCount = preset.rayCount;
        settings.maxReflections = preset.maxReflections;
        settings.timeFrame = spatial::wetTimeFrame (scene, 2.0);
        auto recording = settings;
        recording.sampleRayCount = 32;
        recording.sampleReflectionCount = 4;
        const spatial::RayTracer plain (scene, settings);
        const spatial::RayTracer recorder (scene, recording);

        for (const unsigned threads : { 1u, 16u })
        {
            // One thread only for the shorter two.
            if (threads == 1 && quality == spatial::SimulationQuality::high)
                continue;
            std::vector<double> without;
            std::vector<double> with;
            for (int run = 0; run < 7; ++run)
                for (const auto* tracer : { &plain, &recorder })
                {
                    const auto start = std::chrono::steady_clock::now();
                    std::vector<spatial::RayTracingResult> results;
                    if (threads == 1)
                        results.push_back (spatial::traceRays (scene, tracer->settings()));
                    else
                        traceOnPool ({ tracer }, threads, &results);
                    const auto milliseconds = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
                    REQUIRE (results.front().samplePaths.size() == (tracer == &plain ? 0u : 32u));
                    (tracer == &plain ? without : with).push_back (milliseconds);
                }
            const auto a = median (without);
            const auto b = median (with);
            std::cout << name << ' ' << threads << ' ' << a << ' ' << b << ' ' << b - a << ' ' << 100.0 * (b - a) / a << std::endl;
        }
    }
}

// The spatial presets (Step 9): the time of the ray tracing and the loss by
// the truncation (as in "Ray tracing cost and truncation report") for each
// quality preset on the nine factory presets. The rooms are built from the
// render lines of scripts/render-listening-irs.sh by the CLI's own code;
// the plug-in tests check that the factory presets are those rooms
// (tests/plugin/PresetTests.cpp), with an IR of 2 s for room 03. The seed is
// the plug-in's (0).
TEST_CASE ("Ray tracing cost and truncation on the spatial presets", "[report][presets]")
{
    std::ifstream script (SPATIAL_SOURCE_DIR "/scripts/render-listening-irs.sh");
    REQUIRE (script.good());
    std::vector<std::string> lines;
    std::string line;
    std::string joined;
    while (std::getline (script, line))
    {
        if (! line.empty() && line.back() == '\\')
        {
            joined += line.substr (0, line.size() - 1);
            continue;
        }
        lines.push_back (joined + line);
        joined.clear();
    }

    const std::array qualities { std::pair { "Draft ", spatial::SimulationQuality::draft }, std::pair { "Normal", spatial::SimulationQuality::normal },
                                 std::pair { "High  ", spatial::SimulationQuality::high }, std::pair { "Ultra ", spatial::SimulationQuality::ultra } };
    constexpr unsigned poolThreads = 16;
    constexpr std::size_t band = 3;
    auto rooms = 0;
    std::cout << std::fixed;
    for (const auto& text : lines)
    {
        if (! text.starts_with ("render 0"))
            continue;
        std::istringstream words (text);
        std::string word;
        std::string name;
        words >> word >> name;
        std::vector<std::string> arguments;
        while (words >> word)
            arguments.push_back (word);
        arguments.emplace_back ("--output");
        arguments.emplace_back ("unused.wav");
        const std::vector<std::string_view> views (arguments.begin(), arguments.end());
        auto parsed = spatial::cli::parseArguments (views);
        REQUIRE (parsed.error.empty());
        if (name == "03-studio-live-room")
            parsed.options.lengthSeconds = 2.0;
        const auto scene = spatial::cli::makeScene (parsed.options);
        REQUIRE (scene.scene.has_value());
        ++rooms;
        std::cout << name << " (IR " << std::setprecision (1) << parsed.options.lengthSeconds << " s, band " << band << ", " << poolThreads << " threads)\n";

        for (const auto& [label, quality] : qualities)
        {
            auto options = parsed.options;
            options.quality = quality;
            const auto settings = spatial::cli::makeRayTracingSettings (options, *scene.scene);
            const auto run = [&] (const spatial::RayTracingSettings& s, double& seconds) {
                const spatial::RayTracer tracer (*scene.scene, s);
                std::vector<spatial::RayTracingResult> results;
                seconds = traceOnPool ({ &tracer }, poolThreads, &results).front();
                return std::move (results.front());
            };
            auto productSeconds = 0.0;
            const auto product = run (settings, productSeconds);
            auto unlimited = settings;
            unlimited.maxReflections = spatial::RayTracingSettings::maxMaxReflections;
            unlimited.energyThreshold = 0.0;
            auto unlimitedSeconds = 0.0;
            const auto reference = run (unlimited, unlimitedSeconds);

            const auto& st = product.statistics;
            const auto reflectionsPerRay = static_cast<double> (st.reflections) / static_cast<double> (st.rays);
            const auto loss = 100.0 * (1.0 - bandTotal (product.histogram, band) / bandTotal (reference.histogram, band));
            const auto [cutSeconds, cutLevel] = cutPoint (product.histogram, reference.histogram, band);
            std::cout << "  " << label << " " << std::setw (7) << settings.rayCount << " rays, max " << std::setw (4) << settings.maxReflections << ": "
                      << std::setprecision (3) << std::setw (7) << productSeconds << " s, " << std::setprecision (0) << std::setw (5) << reflectionsPerRay
                      << " refl/ray | ended: path " << std::setprecision (3) << std::setw (6) << st.endedAtMaxPath[band] << " threshold " << std::setw (6)
                      << st.endedBelowThreshold[band] << " max refl " << std::setw (6) << st.endedAtMaxReflections[band] << " | energy lost "
                      << std::setprecision (2) << std::setw (6) << loss << " % | cut "
                      << (cutSeconds < 0.0 ? std::string ("none") : std::to_string (cutSeconds).substr (0, 5) + " s at " + std::to_string (cutLevel).substr (0, 6) + " dB")
                      << " | unlimited " << std::setprecision (3) << unlimitedSeconds << " s\n";
        }
    }
    CHECK (rooms == 9);
}

// ---------------------------------------------------------------------------
// Low-frequency wave simulation, LF-Step 1 (docs/wave-acoustics-benchmark.md
// 7, docs/wave-acoustics-validation.md 2, items 7 and 11).

namespace
{
constexpr double fdtdSoundSpeed = 343.21; // 20 degC, as wave-acoustics-benchmark.md 3

struct FdtdBenchGrid
{
    const char* name;
    spatial::RoomDimensions room;
    double maximumFrequencyHz;
};

// Three sizes: fits in the L2 cache, in the L3 cache, and neither
// (wave-acoustics-benchmark.md 3).
const std::array fdtdBenchGrids { FdtdBenchGrid { "Living Room 5 x 4 x 3 m, 200 Hz", { 5.0, 4.0, 3.0 }, 200.0 },
                                  FdtdBenchGrid { "Living Room 5 x 4 x 3 m, 800 Hz", { 5.0, 4.0, 3.0 }, 800.0 },
                                  FdtdBenchGrid { "Large Hall 20 x 15 x 8 m, 400 Hz", { 20.0, 15.0, 8.0 }, 400.0 } };

spatial::FdtdGrid makeBenchGrid (const FdtdBenchGrid& entry, double pointsPerWavelength = 10.0)
{
    const auto grid = spatial::FdtdGrid::create (entry.room, fdtdSoundSpeed, { entry.maximumFrequencyHz, pointsPerWavelength });
    REQUIRE (grid.has_value());
    return *grid;
}

std::string gridText (const spatial::FdtdGrid& grid)
{
    return std::to_string (grid.cellCount (0)) + " x " + std::to_string (grid.cellCount (1)) + " x " + std::to_string (grid.cellCount (2));
}

std::complex<double> fdtdDtft (std::span<const double> signal, double sampleRateHz, double frequencyHz, std::size_t end)
{
    std::complex<double> sum {};
    end = std::min (end, signal.size());
    for (std::size_t n = 0; n < end; ++n)
        sum += signal[n] * std::polar (1.0, -2.0 * std::numbers::pi * frequencyHz * static_cast<double> (n) / sampleRateHz);
    return sum;
}

// One free-field measurement of A(f) = (R(f) / S(f)) / E(f): R the received
// signal up to the first unwanted reflection, S the excitation, E the
// expected response (sum over the given sources of exp(-j k r) / r: the
// source itself, and its mirror images where a wall is wanted).
struct FreeFieldPoint
{
    std::vector<spatial::Vec3> sources; // the source and the wanted image sources
    spatial::Vec3 receiver;
};

struct FreeFieldMeasurement
{
    std::vector<std::complex<double>> response; // per frequency
    bool windowLongEnough = false;
};

// Distance from p to the first image of q in the walls not listed as wanted.
double firstUnwantedImageDistance (const spatial::RoomDimensions& room, const spatial::Vec3& source, const spatial::Vec3& receiver,
                                   const std::vector<spatial::Face>& wanted)
{
    const std::array<spatial::Vec3, spatial::faceCount> images { spatial::Vec3 { -source.x, source.y, source.z },
                                                                  spatial::Vec3 { 2.0 * room.widthM - source.x, source.y, source.z },
                                                                  spatial::Vec3 { source.x, -source.y, source.z },
                                                                  spatial::Vec3 { source.x, 2.0 * room.depthM - source.y, source.z },
                                                                  spatial::Vec3 { source.x, source.y, -source.z },
                                                                  spatial::Vec3 { source.x, source.y, 2.0 * room.heightM - source.z } };
    double nearest = std::numeric_limits<double>::infinity();
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
    {
        if (std::find (wanted.begin(), wanted.end(), static_cast<spatial::Face> (face)) != wanted.end())
            continue;
        nearest = std::min (nearest, spatial::distance (images[face], receiver));
    }
    // Second-order images over a wanted wall and an unwanted one are farther
    // than the first-order image over the unwanted wall alone.
    return nearest;
}

// The excitation is the unit-sum low-pass pulse with its cutoff at 1.2 f_max
// (as the free-field tests).
std::vector<FreeFieldMeasurement> measureFreeField (const spatial::FdtdGrid& grid, double maximumFrequencyHz, const spatial::Vec3& source,
                                                    const std::vector<FreeFieldPoint>& points, const std::vector<spatial::Face>& wantedWalls,
                                                    const std::vector<double>& frequencies)
{
    const auto fs = grid.sampleRateHz();
    const auto pulse = spatial::lowPassPulse (fs, 1.2 * maximumFrequencyHz);
    REQUIRE_FALSE (pulse.empty());
    std::vector<spatial::AcousticReceiver> receivers;
    std::vector<std::size_t> windows;
    std::size_t longest = 0;
    for (const auto& point : points)
    {
        receivers.emplace_back (grid, point.receiver);
        const auto unwanted = firstUnwantedImageDistance (grid.dimensions(), source, point.receiver, wantedWalls);
        const auto window = static_cast<std::size_t> (std::floor (unwanted / grid.speedOfSound() * fs)) - 1;
        windows.push_back (window);
        longest = std::max (longest, window);
    }
    const spatial::AcousticExcitation excitation (grid, source, pulse);
    const auto run = spatial::runFdtd (grid, excitation, receivers, longest);
    REQUIRE (run.completed);

    std::vector<FreeFieldMeasurement> result;
    for (std::size_t r = 0; r < points.size(); ++r)
    {
        double lastArrival = 0.0;
        for (const auto& s : points[r].sources)
            lastArrival = std::max (lastArrival, spatial::distance (s, points[r].receiver));
        FreeFieldMeasurement m;
        m.windowLongEnough = static_cast<std::size_t> (std::ceil (lastArrival / grid.speedOfSound() * fs)) + pulse.size() + 10 <= windows[r];
        for (const auto f : frequencies)
        {
            const auto k = 2.0 * std::numbers::pi * f / grid.speedOfSound();
            std::complex<double> expected {};
            for (const auto& s : points[r].sources)
            {
                const auto d = spatial::distance (s, points[r].receiver);
                expected += std::polar (1.0 / d, -k * d);
            }
            const auto received = fdtdDtft (run.receiverSignals[r], fs, f, windows[r]) / fdtdDtft (pulse, fs, f, pulse.size());
            m.response.push_back (received / expected);
        }
        result.push_back (std::move (m));
    }
    return result;
}

double toDb (std::complex<double> value)
{
    return 20.0 * std::log10 (std::abs (value));
}
} // namespace

TEST_CASE ("FDTD benchmarks", "[!benchmark]")
{
    for (const auto& entry : fdtdBenchGrids)
    {
        const auto grid = makeBenchGrid (entry);
        spatial::FdtdSolver solver (grid);
        // A pulse in the field, so that the update works on real numbers.
        const spatial::AcousticExcitation source (grid, { 0.31 * entry.room.widthM, 0.37 * entry.room.depthM, 0.41 * entry.room.heightM },
                                                  spatial::lowPassPulse (grid.sampleRateHz(), 1.2 * entry.maximumFrequencyHz));
        for (std::size_t n = 0; n < source.signal().size(); ++n)
            solver.advance (source.weights(), source.gain() * source.value (n));

        BENCHMARK ("FdtdSolver::advance, " + std::string (entry.name) + " (" + gridText (grid) + ", " + std::to_string (grid.cellCount()) + " cells)")
        {
            solver.advance();
            return solver.current()[0];
        };
    }
}

// The speed of the single-threaded reference solver (wave-acoustics-
// benchmark.md 7): FdtdSolver::advance alone, and runFdtd with the source and
// two receivers. Each run does about 2e8 cell updates; median of 5 runs.
TEST_CASE ("FDTD update speed report", "[report][fdtd]")
{
    const auto median = [] (std::vector<double> values) {
        std::sort (values.begin(), values.end());
        return values[values.size() / 2];
    };
    std::cout << std::fixed << "FDTD update speed, 1 thread, double, 10 points per wavelength, c = " << fdtdSoundSpeed << " m/s\n";
    for (const auto& entry : fdtdBenchGrids)
    {
        const auto grid = makeBenchGrid (entry);
        const auto steps = std::max<std::size_t> (20, static_cast<std::size_t> (2e8 / static_cast<double> (grid.cellCount())));
        const auto updates = static_cast<double> (steps) * static_cast<double> (grid.cellCount());
        const spatial::AcousticExcitation source (grid, { 0.31 * entry.room.widthM, 0.37 * entry.room.depthM, 0.41 * entry.room.heightM },
                                                  spatial::differencedLowPassPulse (grid.sampleRateHz(), 1.2 * entry.maximumFrequencyHz));
        const std::vector<spatial::AcousticReceiver> receivers { spatial::AcousticReceiver (grid, { 0.7 * entry.room.widthM, 0.6 * entry.room.depthM, 0.4 * entry.room.heightM }),
                                                                 spatial::AcousticReceiver (grid, { 0.72 * entry.room.widthM, 0.6 * entry.room.depthM, 0.4 * entry.room.heightM }) };

        std::vector<double> solverRates;
        std::vector<double> runRates;
        for (int run = 0; run < 5; ++run)
        {
            spatial::FdtdSolver solver (grid);
            auto start = std::chrono::steady_clock::now();
            for (std::size_t n = 0; n < steps; ++n)
                solver.advance (source.weights(), source.gain() * source.value (n));
            solverRates.push_back (updates / std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            REQUIRE (std::isfinite (solver.current()[0]));

            start = std::chrono::steady_clock::now();
            const auto result = spatial::runFdtd (grid, source, receivers, steps + 1);
            runRates.push_back (updates / std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count());
            REQUIRE (result.completed);
        }
        std::cout << "  " << entry.name << ": " << gridText (grid) << " = " << grid.cellCount() << " cells, " << std::setprecision (1)
                  << static_cast<double> (grid.pressureMemoryBytes()) / 1048576.0 << " MiB, fs " << grid.sampleRateHz() << " Hz, " << steps << " steps\n"
                  << "    advance: " << std::setprecision (2) << median (solverRates) / 1e9 << " x 1e9 updates/s (" << std::setprecision (3)
                  << 1e9 / median (solverRates) << " ns each), runFdtd with 2 receivers: " << std::setprecision (2) << median (runRates) / 1e9
                  << " x 1e9 updates/s (" << std::setprecision (3) << 1e9 / median (runRates) << " ns each)\n";
    }
}

// Validation 2, item 11 (grid convergence) and the choice of the default
// points per wavelength. The criterion, written before running: the default
// is the smallest of 6, 8, 10, 12 and 16 points for which every mode up to
// f_max (not only up to the crossover f_max / 2) is within 2 % of the
// continuous frequency, in every room below. The free-field numbers are
// reported next to it; the decision is the owner's.
//
// The discrete mode frequencies come from the formula (fdtd-numerical-
// scheme.md 5.3); the tests of validation 3 check that the simulation's
// peaks sit there. The free field is simulated (as validation 2, item 5).
TEST_CASE ("FDTD grid convergence report", "[report][fdtd]")
{
    const std::array<double, 5> densities { 6.0, 8.0, 10.0, 12.0, 16.0 };
    const std::array rooms { std::pair { "Small Room 3 x 3 x 2.5 m", spatial::RoomDimensions { 3.0, 3.0, 2.5 } },
                             std::pair { "Living Room 5 x 4 x 3 m", spatial::RoomDimensions { 5.0, 4.0, 3.0 } },
                             std::pair { "6 x 4 x 3 m", spatial::RoomDimensions { 6.0, 4.0, 3.0 } },
                             std::pair { "Studio 8 x 6 x 3.5 m", spatial::RoomDimensions { 8.0, 6.0, 3.5 } },
                             std::pair { "12.3 x 7.9 x 4.1 m", spatial::RoomDimensions { 12.3, 7.9, 4.1 } },
                             std::pair { "Large Hall 20 x 15 x 8 m", spatial::RoomDimensions { 20.0, 15.0, 8.0 } } };

    std::cout << std::fixed << "Largest |f_discrete / f_continuous - 1| [%] of the modes up to f_max (up to f_max / 2 in brackets), c = " << fdtdSoundSpeed << " m/s\n";
    std::array<double, densities.size()> worstUpToMaximum {};
    for (const auto maximum : { 200.0, 400.0, 800.0 })
    {
        for (const auto& [name, room] : rooms)
        {
            if (maximum == 800.0 && room.widthM > 10.0)
                continue; // 2.6e8 modes of the hall are not needed for the trend
            std::cout << "  " << std::setw (26) << std::left << name << std::right << std::setw (4) << static_cast<int> (maximum) << " Hz:";
            for (std::size_t d = 0; d < densities.size(); ++d)
            {
                const auto grid = spatial::FdtdGrid::create (room, fdtdSoundSpeed, { maximum, densities[d] });
                REQUIRE (grid.has_value());
                double upToMaximum = 0.0;
                double upToCrossover = 0.0;
                for (const auto& mode : spatial::rigidRoomModes (*grid, maximum))
                {
                    const auto error = std::abs (mode.discreteFrequencyHz / mode.continuousFrequencyHz - 1.0);
                    upToMaximum = std::max (upToMaximum, error);
                    if (mode.continuousFrequencyHz <= 0.5 * maximum)
                        upToCrossover = std::max (upToCrossover, error);
                }
                worstUpToMaximum[d] = std::max (worstUpToMaximum[d], upToMaximum);
                std::cout << "  " << static_cast<int> (densities[d]) << " pt " << std::setprecision (3) << 100.0 * upToMaximum << " (" << 100.0 * upToCrossover << ")";
            }
            std::cout << "\n";
        }
    }
    std::cout << "  worst over the rooms, up to f_max:";
    for (std::size_t d = 0; d < densities.size(); ++d)
        std::cout << "  " << static_cast<int> (densities[d]) << " pt " << std::setprecision (3) << 100.0 * worstUpToMaximum[d] << " % (x N^2: "
                  << std::setprecision (1) << 100.0 * worstUpToMaximum[d] * densities[d] * densities[d] << ")";
    std::cout << "\n";

    // Cost of each density for the rooms of wave-acoustics-benchmark.md 3 at
    // 400 Hz and 2 s (the cells and updates follow from the grid; no time is measured).
    std::cout << "Cells and updates for 2 s at 400 Hz:\n";
    for (const auto& [name, room] : rooms)
    {
        std::cout << "  " << std::setw (26) << std::left << name << std::right;
        for (const auto density : densities)
        {
            const auto grid = spatial::FdtdGrid::create (room, fdtdSoundSpeed, { 400.0, density });
            REQUIRE (grid.has_value());
            const auto updates = std::ceil (2.0 * grid->sampleRateHz()) * static_cast<double> (grid->cellCount());
            std::cout << "  " << static_cast<int> (density) << " pt " << std::setw (9) << grid->cellCount() << " cells " << std::setprecision (1)
                      << std::scientific << updates << std::fixed;
        }
        std::cout << "\n";
    }

    // The free field: room 10.4 m cube at 400 Hz (larger than in the tests,
    // so that the window holds the longer margin of the 6-point grid). The
    // source and the receivers sit on the cell centres nearest to the points
    // below, so that the interpolation (item 7, the next report) does not mix
    // in; E uses the actual distances. The phase of A is compared with
    // -(k_num - k) r from the dispersion relation (in brackets).
    const spatial::RoomDimensions freeRoom { 10.4, 10.4, 10.4 };
    const std::array<spatial::Vec3, 5> nominal { spatial::Vec3 { 4.2, 4.9, 4.9 }, spatial::Vec3 { 5.2, 4.9, 4.9 }, spatial::Vec3 { 6.2, 4.9, 4.9 },
                                                 spatial::Vec3 { 4.78, 5.48, 5.48 }, spatial::Vec3 { 5.36, 6.06, 6.06 } };
    const std::array<const char*, 4> pointNames { "axial 1 m", "axial 2 m", "diagonal 1 m", "diagonal 2 m" };
    const std::vector<double> frequencies { 50.0, 100.0, 200.0, 400.0 };
    std::cout << "Free field, 10.4 m cube, f_max 400 Hz, on cell centres: A = (R / S) / E in dB and degrees (predicted phase) at 50, 100, 200, 400 Hz\n";
    for (const auto density : densities)
    {
        const auto grid = spatial::FdtdGrid::create (freeRoom, fdtdSoundSpeed, { 400.0, density });
        REQUIRE (grid.has_value());
        const auto snap = [&] (const spatial::Vec3& p) {
            return grid->cellCentreM (static_cast<std::size_t> (p.x / grid->spacingM (0)), static_cast<std::size_t> (p.y / grid->spacingM (1)),
                                      static_cast<std::size_t> (p.z / grid->spacingM (2)));
        };
        const auto source = snap (nominal[0]);
        std::vector<FreeFieldPoint> points;
        for (std::size_t r = 1; r < nominal.size(); ++r)
            points.push_back ({ { source }, snap (nominal[r]) });
        const auto start = std::chrono::steady_clock::now();
        const auto measured = measureFreeField (*grid, 400.0, source, points, {}, frequencies);
        const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        std::cout << "  " << static_cast<int> (density) << " points (" << gridText (*grid) << ", " << std::setprecision (2) << seconds << " s); phase velocity at 200 / 400 Hz: axial "
                  << std::setprecision (3) << 100.0 * (grid->phaseVelocity (200.0, { 1.0, 0.0, 0.0 }) / fdtdSoundSpeed - 1.0) << " / "
                  << 100.0 * (grid->phaseVelocity (400.0, { 1.0, 0.0, 0.0 }) / fdtdSoundSpeed - 1.0) << " %, diagonal "
                  << 100.0 * (grid->phaseVelocity (200.0, { 1.0, 1.0, 1.0 }) / fdtdSoundSpeed - 1.0) << " / "
                  << 100.0 * (grid->phaseVelocity (400.0, { 1.0, 1.0, 1.0 }) / fdtdSoundSpeed - 1.0) << " %\n";
        for (std::size_t r = 0; r < points.size(); ++r)
        {
            REQUIRE (measured[r].windowLongEnough);
            std::cout << "    " << std::setw (13) << std::left << pointNames[r] << std::right;
            const auto direction = points[r].receiver - source;
            const auto distanceM = spatial::length (direction);
            for (std::size_t f = 0; f < frequencies.size(); ++f)
            {
                const auto omega = 2.0 * std::numbers::pi * frequencies[f];
                const auto predicted = -(omega / grid->phaseVelocity (frequencies[f], direction) - omega / fdtdSoundSpeed) * distanceM;
                std::cout << "  " << std::setprecision (3) << std::showpos << toDb (measured[r].response[f]) << " dB " << std::setprecision (2)
                          << std::arg (measured[r].response[f]) * 180.0 / std::numbers::pi << " (" << predicted * 180.0 / std::numbers::pi << ") deg" << std::noshowpos;
            }
            std::cout << "\n";
        }
    }
}

// Validation 2, item 7: how much the amplitude and the arrival time change
// with the position of the receiver (and of the source) inside a cell, on
// coarse grids, in the free field and 0.1 m from a wall. The arrival time is
// taken from the phase of A: -arg(A) / (2 pi f) is how much later than
// expected the component at f arrives.
TEST_CASE ("FDTD interpolation spread report", "[report][fdtd]")
{
    constexpr double maximum = 400.0;
    const std::vector<double> frequencies { 50.0, 100.0, 200.0, 400.0 };
    const auto report = [&] (const char* label, const std::vector<FreeFieldMeasurement>& measured, double fs)
    {
        std::cout << "    " << label << " (" << measured.size() << " positions):";
        for (std::size_t f = 0; f < frequencies.size(); ++f)
        {
            double lowDb = 1e9, highDb = -1e9, lowDelay = 1e9, highDelay = -1e9;
            for (const auto& m : measured)
            {
                REQUIRE (m.windowLongEnough);
                const auto db = toDb (m.response[f]);
                const auto delay = -std::arg (m.response[f]) / (2.0 * std::numbers::pi * frequencies[f]);
                lowDb = std::min (lowDb, db);
                highDb = std::max (highDb, db);
                lowDelay = std::min (lowDelay, delay);
                highDelay = std::max (highDelay, delay);
            }
            std::cout << "  " << static_cast<int> (frequencies[f]) << " Hz: " << std::setprecision (3) << std::showpos << lowDb << ".." << highDb << std::noshowpos
                      << " dB, delay " << std::setprecision (1) << 1e6 * lowDelay << ".." << 1e6 * highDelay << " us (" << std::setprecision (3)
                      << (highDelay - lowDelay) * fs << " dt)";
        }
        std::cout << "\n";
    };

    std::cout << std::fixed << "Interpolation spread, f_max " << maximum << " Hz: min..max of A in dB and of the extra delay\n";
    for (const auto density : { 6.0, 8.0, 10.0 })
    {
        // Free field: receivers on a 4 x 4 x 4 lattice of positions inside
        // one cell, about 1.5 m from the source.
        const spatial::RoomDimensions freeRoom { 10.4, 10.4, 10.4 };
        const auto grid = spatial::FdtdGrid::create (freeRoom, fdtdSoundSpeed, { maximum, density });
        REQUIRE (grid.has_value());
        const spatial::Vec3 source { 4.2, 4.9, 4.9 };
        const auto base = grid->cellCentreM (static_cast<std::size_t> (5.45 / grid->spacingM (0)), static_cast<std::size_t> (5.5 / grid->spacingM (1)),
                                             static_cast<std::size_t> (5.5 / grid->spacingM (2)));
        std::vector<FreeFieldPoint> points;
        for (int a = 0; a < 4; ++a)
            for (int b = 0; b < 4; ++b)
                for (int c = 0; c < 4; ++c)
                    points.push_back ({ { source }, { base.x + 0.25 * a * grid->spacingM (0), base.y + 0.25 * b * grid->spacingM (1), base.z + 0.25 * c * grid->spacingM (2) } });
        std::cout << "  " << static_cast<int> (density) << " points, h = " << std::setprecision (4) << grid->spacingM (0) << " m:\n";
        report ("receiver in a cell, free field", measureFreeField (*grid, 400.0, source, points, {}, frequencies), grid->sampleRateHz());

        // The source moved inside a cell (8 corners of a half-cell cube),
        // receiver fixed.
        std::vector<FreeFieldMeasurement> moved;
        const auto sourceBase = grid->cellCentreM (static_cast<std::size_t> (4.2 / grid->spacingM (0)), static_cast<std::size_t> (4.9 / grid->spacingM (1)),
                                                   static_cast<std::size_t> (4.9 / grid->spacingM (2)));
        for (int corner = 0; corner < 8; ++corner)
        {
            const spatial::Vec3 s { sourceBase.x + 0.5 * (corner & 1) * grid->spacingM (0), sourceBase.y + 0.5 * ((corner >> 1) & 1) * grid->spacingM (1),
                                    sourceBase.z + 0.5 * ((corner >> 2) & 1) * grid->spacingM (2) };
            auto m = measureFreeField (*grid, maximum, s, { { { s }, { 5.48, 5.62, 5.31 } } }, {}, frequencies);
            moved.push_back (std::move (m.front()));
        }
        report ("source in a cell, free field", moved, grid->sampleRateHz());

        // 0.1 m (and 0.1 m + h/4, + h/2) from the wall x = 0, with the
        // mirror image as part of the expected response.
        const spatial::RoomDimensions wallRoom { 4.9, 9.2, 9.2 };
        const auto wallGrid = spatial::FdtdGrid::create (wallRoom, fdtdSoundSpeed, { maximum, density });
        REQUIRE (wallGrid.has_value());
        const spatial::Vec3 wallSource { 0.8, 4.6, 4.6 };
        const spatial::Vec3 image { -0.8, 4.6, 4.6 };
        std::vector<FreeFieldPoint> nearWall;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                for (int c = 0; c < 3; ++c)
                    nearWall.push_back ({ { wallSource, image }, { 0.1 + 0.25 * a * wallGrid->spacingM (0), 5.4 + b * wallGrid->spacingM (1) / 3.0, 4.6 + c * wallGrid->spacingM (2) / 3.0 } });
        report ("receiver 0.1 m from a wall", measureFreeField (*wallGrid, maximum, wallSource, nearWall, { spatial::Face::left }, frequencies), wallGrid->sampleRateHz());

        // The source 0.1 m from the wall, receiver 1 m away.
        std::vector<FreeFieldMeasurement> sourceNearWall;
        for (int b = 0; b < 3; ++b)
            for (int c = 0; c < 3; ++c)
            {
                const spatial::Vec3 s { 0.1, 4.6 + b * wallGrid->spacingM (1) / 3.0, 4.6 + c * wallGrid->spacingM (2) / 3.0 };
                auto m = measureFreeField (*wallGrid, maximum, s, { { { s, spatial::Vec3 { -s.x, s.y, s.z } }, { 0.9, 5.2, 4.9 } } }, { spatial::Face::left }, frequencies);
                sourceNearWall.push_back (std::move (m.front()));
            }
        report ("source 0.1 m from a wall", sourceNearWall, wallGrid->sampleRateHz());
    }
}

// Low-frequency wave simulation, LF-Step 2: absorbing walls
// (docs/wave-acoustics-benchmark.md 7.1, docs/acoustic-boundary-conditions.md
// 7.3, docs/wave-acoustics-validation.md 4.1).

namespace
{
constexpr double wallSoundSpeed = 343.0; // as the tests of validation 4.1

spatial::BoundaryAdmittance flatWall (double alpha)
{
    spatial::BoundaryAdmittance admittance;
    admittance.conductance = 1.0 / spatial::realImpedanceForDiffuseAbsorption (alpha);
    return admittance;
}

spatial::FdtdWalls fittedWalls (const std::array<std::string_view, spatial::faceCount>& ids)
{
    spatial::FdtdWalls walls {};
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
    {
        const auto* material = spatial::findPresetMaterial (ids[face]);
        REQUIRE (material != nullptr);
        const auto fit = spatial::fitBoundaryAdmittance (material->absorption);
        REQUIRE (fit.has_value());
        walls[face] = fit->admittance;
    }
    return walls;
}

// The 60 dB decay time from the least-squares line through the energy
// between -5 and -35 dB (as the tests).
double energyDecaySeconds (std::span<const double> energies, double dt)
{
    double st = 0.0, sl = 0.0, stt = 0.0, stl = 0.0, count = 0.0;
    for (std::size_t n = 0; n < energies.size(); ++n)
    {
        const auto level = 10.0 * std::log10 (energies[n] / energies.front());
        if (level > -5.0 || level < -35.0)
            continue;
        const auto t = static_cast<double> (n) * dt;
        st += t;
        sl += level;
        stt += t * t;
        stl += t * level;
        count += 1.0;
    }
    REQUIRE (count >= 10.0);
    return -60.0 / ((count * stl - st * sl) / (count * stt - st * st));
}

// The energy decay time of a room with the given walls, after a pulse at
// source (the excitation of the tests, cutoff 1.2 f_max).
double roomEnergyDecaySeconds (const spatial::FdtdGrid& grid, const spatial::FdtdWalls& walls, const spatial::Vec3& source, double maximumFrequencyHz)
{
    spatial::FdtdSolver solver (grid, walls);
    const spatial::AcousticExcitation excitation (grid, source, spatial::differencedLowPassPulse (grid.sampleRateHz(), 1.2 * maximumFrequencyHz));
    for (std::size_t n = 0; n < excitation.signal().size(); ++n)
        solver.advance (excitation.weights(), excitation.gain() * excitation.value (n));
    std::vector<double> energies { solver.energy() };
    const auto limit = static_cast<std::size_t> (5.0 / grid.timeStepSeconds());
    while (10.0 * std::log10 (energies.back() / energies.front()) > -36.0)
    {
        REQUIRE (energies.size() < limit);
        solver.advance();
        energies.push_back (solver.energy());
    }
    return energyDecaySeconds (energies, grid.timeStepSeconds());
}

// R_d of acoustic-model.md 8.9 for a real admittance g (the tests' formula).
std::complex<double> discreteWallReflection (double kxh, double lambda, double wdt, double g)
{
    const auto s = lambda * std::sin (0.5 * kxh);
    const auto q = 0.5 * g * std::sin (wdt);
    const auto half = std::complex<double> { 0.0, 0.5 * kxh };
    return (s - q * std::exp (half)) / (s + q * std::exp (-half));
}
} // namespace

// The update speed with absorbing walls, against rigid walls (wave-
// acoustics-benchmark.md 7.1). As "FDTD update speed report": about 2e8
// cell updates per run, median of 5 runs, FdtdSolver::advance with the source.
TEST_CASE ("FDTD absorbing wall update speed report", "[report][fdtd]")
{
    std::cout << std::fixed << "FDTD update speed with absorbing walls, 1 thread, double, 10 points per wavelength, c = " << fdtdSoundSpeed << " m/s\n";
    for (const auto& entry : fdtdBenchGrids)
    {
        const auto grid = makeBenchGrid (entry);
        struct WallSet
        {
            const char* name;
            spatial::FdtdWalls walls;
        };
        spatial::FdtdWalls resistive {};
        resistive.fill (flatWall (0.29));
        const std::array<WallSet, 4> sets { {
            { "rigid", {} },
            { "resistive (alpha 0.29) on 6 faces", resistive },
            { "plasterboard on 6 faces", fittedWalls ({ "plasterboard", "plasterboard", "plasterboard", "plasterboard", "plasterboard", "plasterboard" }) },
            { "6 materials", fittedWalls ({ "concrete", "wood", "plasterboard", "carpet", "curtain", "absorber_panel" }) },
        } };
        const auto steps = std::max<std::size_t> (20, static_cast<std::size_t> (2e8 / static_cast<double> (grid.cellCount())));
        const auto updates = static_cast<double> (steps) * static_cast<double> (grid.cellCount());
        const spatial::AcousticExcitation source (grid, { 0.31 * entry.room.widthM, 0.37 * entry.room.depthM, 0.41 * entry.room.heightM },
                                                  spatial::differencedLowPassPulse (grid.sampleRateHz(), 1.2 * entry.maximumFrequencyHz));
        const auto nx = grid.cellCount (0), ny = grid.cellCount (1), nz = grid.cellCount (2);
        const auto interior = (nx > 2 ? nx - 2 : 0) * (ny > 2 ? ny - 2 : 0) * (nz > 2 ? nz - 2 : 0);
        std::cout << "  " << entry.name << ": " << gridText (grid) << " = " << grid.cellCount() << " cells, " << std::setprecision (1)
                  << 100.0 * static_cast<double> (grid.cellCount() - interior) / static_cast<double> (grid.cellCount()) << " % on a wall, " << steps
                  << " steps\n";
        double rigidRate = 0.0;
        for (const auto& set : sets)
        {
            std::array<double, 5> rates {};
            std::size_t stateDoubles = 0;
            for (auto& runRate : rates)
            {
                spatial::FdtdSolver solver (grid, set.walls);
                stateDoubles = solver.wallStateSize();
                const auto start = std::chrono::steady_clock::now();
                for (std::size_t n = 0; n < steps; ++n)
                    solver.advance (source.weights(), source.gain() * source.value (n));
                runRate = updates / std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
                REQUIRE (std::isfinite (solver.current()[0]));
            }
            std::sort (rates.begin(), rates.end());
            const auto rate = rates[2]; // the median
            if (rigidRate == 0.0)
                rigidRate = rate;
            std::cout << "    " << set.name << ": " << std::setprecision (2) << rate / 1e9 << " x 1e9 updates/s (" << std::setprecision (3) << 1e9 / rate
                      << " ns each, " << rate / rigidRate << " of rigid), wall state " << stateDoubles << " doubles (" << std::setprecision (2)
                      << static_cast<double> (stateDoubles * sizeof (double)) / 1048576.0 << " MiB)\n";
        }
    }
}

// The fit of the 9 shipped materials (acoustic-boundary-conditions.md 6.1,
// validation 4.1 item 7 and 4.3): branches, errors, the bound g0 + sum 1/r
// and the largest |gamma| from 20 Hz to 1414 Hz against the limit
// 1 / xi_max, the time of one fit (median of 3), the fitted absorption per
// band (also above 1 kHz, where it is not fitted), and the change of the
// diffuse absorption by the trapezoidal rule on the grids of the booth of
// the shipped room 01 (2.0 x 1.8 x 2.4 m, 8 points per wavelength). Since
// LF-Step 2b the fit does not depend on the grid.
TEST_CASE ("Wall impedance fit report", "[report][fdtd]")
{
    const auto limit = 1.0 / spatial::peakAbsorptionImpedance();
    std::cout << std::fixed << "Wall impedance fit (diffuse incidence, bands 125 Hz .. 1 kHz, 1/3-octave points from 31.25 Hz, tolerance "
              << std::setprecision (0) << 100.0 * spatial::BoundaryFit::tolerance << " %, |gamma| <= 1 / xi_max = " << std::setprecision (6) << limit
              << ")\n";
    double longest = 0.0;
    for (const auto& material : spatial::presetMaterials())
    {
        std::array<double, 3> times {};
        std::optional<spatial::BoundaryFit> fit;
        for (auto& time : times)
        {
            const auto start = std::chrono::steady_clock::now();
            fit = spatial::fitBoundaryAdmittance (material.absorption);
            time = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        }
        REQUIRE (fit.has_value());
        std::sort (times.begin(), times.end());
        longest = std::max (longest, times[1]);
        double peaks = fit->admittance.conductance;
        for (const auto& branch : fit->admittance.branches)
            peaks += 1.0 / branch.resistance;
        double largest = 0.0;
        for (int i = 0; 20.0 * std::exp2 (i / 96.0) <= 1414.3; ++i)
            largest = std::max (largest, std::abs (fit->admittance.at (2.0 * std::numbers::pi * 20.0 * std::exp2 (i / 96.0))));
        std::cout << "  " << material.id << ": " << fit->admittance.branches.size() << " branches, band error " << std::setprecision (2)
                  << 100.0 * fit->maxBandError << " %, point error " << 100.0 * fit->maxPointError << " %" << (fit->withinTolerance ? "" : " (OVER)")
                  << ", g0 + sum 1/r " << std::setprecision (4) << peaks << ", max |gamma| " << largest << ", " << std::setprecision (1)
                  << 1e3 * times[1] << " ms; target/fitted";
        for (const auto& band : fit->bands)
            std::cout << "  " << std::setprecision (0) << band.centreHz << " Hz " << std::setprecision (3) << band.targetAbsorption << "/"
                      << band.fittedAbsorption << (band.clamped ? " (clamped)" : "");
        std::cout << "; above (material/wall)";
        for (std::size_t band = spatial::BoundaryFit::bandCount; band < spatial::materialBandCount; ++band)
        {
            const auto centre = spatial::nominalBandFrequenciesHz[band];
            std::cout << "  " << std::setprecision (0) << centre << " Hz " << std::setprecision (3) << material.absorption[band] << "/"
                      << spatial::diffuseAbsorptionOfAdmittance (fit->admittance.at (2.0 * std::numbers::pi * centre));
        }
        std::cout << "\n";
    }
    std::cout << "  longest fit: " << std::setprecision (1) << 1e3 * longest << " ms\n";

    // The trapezoidal rule (validation 4.3, tolerance 4: 3 % and 4 %).
    std::cout << "  trapezoidal rule, booth grids f_max 160 Hz .. 2 kHz (8 points), 20 Hz up in 1/24 octave: largest |alpha_d - alpha_c| / alpha_c"
              << " in the flat band (up to f_max 2^(-1/3)) / up to f_max, and |gamma_d - gamma_c| / |gamma_c| in the flat band\n";
    double worstFlat = 0.0, worstAll = 0.0;
    for (const auto& material : spatial::presetMaterials())
    {
        const auto fit = spatial::fitBoundaryAdmittance (material.absorption);
        REQUIRE (fit.has_value());
        double flat = 0.0, all = 0.0, admittance = 0.0;
        for (const auto maximumHz : { 160.0, 200.0, 250.0, 315.0, 400.0, 500.0, 630.0, 800.0, 1000.0, 1400.0, 2000.0 })
        {
            const auto grid = spatial::FdtdGrid::create ({ 2.0, 1.8, 2.4 }, wallSoundSpeed, { maximumHz, 8.0 });
            REQUIRE (grid.has_value());
            for (int i = 0; 20.0 * std::exp2 (i / 24.0) <= maximumHz; ++i)
            {
                const auto f = 20.0 * std::exp2 (i / 24.0);
                const auto continuous = fit->admittance.at (2.0 * std::numbers::pi * f);
                const auto discrete = fit->admittance.at (spatial::prewarpedAngularFrequency (f, grid->timeStepSeconds()));
                const auto ac = spatial::diffuseAbsorptionOfAdmittance (continuous);
                const auto difference = std::abs (spatial::diffuseAbsorptionOfAdmittance (discrete) - ac) / ac;
                all = std::max (all, difference);
                if (f <= maximumHz * std::exp2 (-1.0 / 3.0))
                {
                    flat = std::max (flat, difference);
                    admittance = std::max (admittance, std::abs (discrete - continuous) / std::abs (continuous));
                }
            }
        }
        worstFlat = std::max (worstFlat, flat);
        worstAll = std::max (worstAll, all);
        std::cout << "    " << material.id << ": " << std::setprecision (2) << 100.0 * flat << " % / " << 100.0 * all << " %, admittance "
                  << 100.0 * admittance << " %\n";
    }
    std::cout << "    largest: " << std::setprecision (2) << 100.0 * worstFlat << " % / " << 100.0 * worstAll << " %"
              << (worstFlat <= 0.03 && worstAll <= 0.04 ? "" : " (OVER)") << "\n";
}

namespace
{
// The energy of x (windowed) in the 1/3-octave band around centreHz:
// sum of |X(f)|^2 dt^2 at 0.25 Hz steps (a direct DFT).
double bandEnergy (std::span<const double> x, double dt, double centreHz)
{
    double sum = 0.0;
    for (auto f = centreHz * std::exp2 (-1.0 / 6.0); f < centreHz * std::exp2 (1.0 / 6.0); f += 0.25)
    {
        const auto step = std::polar (1.0, -2.0 * std::numbers::pi * f * dt);
        std::complex<double> phasor { 1.0, 0.0 }, spectrum {};
        for (const auto value : x)
        {
            spectrum += value * phasor;
            phasor *= step;
        }
        sum += std::norm (spectrum * dt);
    }
    return sum;
}
} // namespace

// LF-Step 2b, tolerance 5 (validation 4.3): the low-frequency result no
// longer depends on the maximum frequency through the walls. The booth of
// the shipped room 01 (2.0 x 1.8 x 2.4 m; absorber panel on the walls and
// the ceiling, carpet on the floor), through the product's entry at f_max
// 1, 1.4 and 2 kHz (8 points). The receiver signal from 0 to 80 ms after
// the centre of the excitation (half-cosine fade 75 .. 85 ms), its
// 1/3-octave band energies 31.5 .. 630 Hz (up to sqrt(2) 500 Hz, the top of
// the highest transition) divided by those of the same grid with flat walls
// of conductance 0.05 (removes the excitation and the grid's dispersion
// common to both). Limit decided before running: 0.5 dB between any two
// maximum frequencies (investigation: 0.16 dB; the fit before LF-Step 2b:
// 12.9 dB between 1 and 2 kHz).
TEST_CASE ("Wall fit grid independence report", "[report][fdtd]")
{
    const auto* panel = spatial::findPresetMaterial ("absorber_panel");
    const auto* carpet = spatial::findPresetMaterial ("carpet");
    REQUIRE (panel != nullptr);
    REQUIRE (carpet != nullptr);
    spatial::AcousticMaterial reference;
    reference.id = "reference";
    reference.absorption.fill (spatial::diffuseAbsorption (20.0)); // conductance 0.05
    std::vector<double> centres;
    for (int i = -15; 1000.0 * std::exp2 (i / 3.0) <= 707.0; ++i)
        centres.push_back (1000.0 * std::exp2 (i / 3.0));

    const auto levels = [&] (double maximumHz, bool flat, double& seconds)
    {
        spatial::WaveFieldRequest request;
        // Measurements run without the budget (LF-Step 5b).
        request.budget = spatial::WaveFieldBudget::unlimited();
        request.room = { 2.0, 1.8, 2.4 };
        if (flat)
            request.materials.fill (reference);
        else
            request.materials = { *panel, *panel, *panel, *panel, *carpet, *panel };
        request.speedOfSoundMetresPerSecond = wallSoundSpeed;
        request.sourcePositionM = { 1.0, 1.2, 1.6 };
        request.receiverPositionsM = { { 1.0, 0.6, 1.6 } };
        request.maximumFrequencyHz = maximumHz;
        request.pointsPerWavelength = 8.0;
        request.durationSeconds = 0.09;
        const auto start = std::chrono::steady_clock::now();
        const auto result = spatial::simulateWaveField (request);
        seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
        REQUIRE (result.has_value());
        const auto dt = 1.0 / result->sampleRateHz;
        const auto centre = 0.5 * static_cast<double> (result->excitation.size() - 1) * dt;
        auto x = result->receiverSignals.front();
        for (std::size_t n = 0; n < x.size(); ++n)
        {
            const auto t = result->timeOriginSeconds + static_cast<double> (n) * dt - centre;
            const auto weight = t < 0.075 ? 1.0 : t > 0.085 ? 0.0 : 0.5 * (1.0 + std::cos (std::numbers::pi * (t - 0.075) / 0.010));
            x[n] *= weight;
        }
        std::vector<double> energies;
        for (const auto c : centres)
            energies.push_back (bandEnergy (x, dt, c));
        return std::pair { energies, result->grid.cellCount };
    };

    std::cout << std::fixed << "Wall fit grid independence: booth 2.0 x 1.8 x 2.4 m (absorber panel, carpet floor), 0..80 ms, 1/3-octave levels "
              << "31.5..630 Hz relative to flat walls of conductance 0.05 on the same grid (limit 0.5 dB)\n";
    const std::array<double, 3> maxima { 1000.0, 1400.0, 2000.0 };
    std::array<std::vector<double>, 3> relative;
    for (std::size_t m = 0; m < maxima.size(); ++m)
    {
        double roomSeconds = 0.0, flatSeconds = 0.0;
        const auto [room, cells] = levels (maxima[m], false, roomSeconds);
        const auto [flat, flatCells] = levels (maxima[m], true, flatSeconds);
        REQUIRE (cells == flatCells);
        std::cout << "  f_max " << std::setprecision (0) << maxima[m] << " Hz: " << cells << " cells, " << std::setprecision (1) << roomSeconds << " s + "
                  << flatSeconds << " s; dB";
        for (std::size_t b = 0; b < centres.size(); ++b)
        {
            relative[m].push_back (10.0 * std::log10 (room[b] / flat[b]));
            std::cout << " " << std::setprecision (2) << relative[m].back();
        }
        std::cout << "\n";
    }
    double worst = 0.0;
    for (const auto& [a, b] : { std::pair { 0, 2 }, std::pair { 1, 2 }, std::pair { 0, 1 } })
    {
        double largest = 0.0, mean = 0.0;
        for (std::size_t band = 0; band < centres.size(); ++band)
        {
            const auto difference = std::abs (relative[static_cast<std::size_t> (a)][band] - relative[static_cast<std::size_t> (b)][band]);
            largest = std::max (largest, difference);
            mean += difference / static_cast<double> (centres.size());
        }
        worst = std::max (worst, largest);
        std::cout << "  " << std::setprecision (0) << maxima[static_cast<std::size_t> (a)] << " vs " << maxima[static_cast<std::size_t> (b)]
                  << " Hz: largest " << std::setprecision (2) << largest << " dB, mean " << mean << " dB\n";
    }
    std::cout << "  largest difference " << std::setprecision (2) << worst << " dB" << (worst <= 0.5 ? "" : " (OVER)") << "\n";
}

// The reflection of a resistive wall against the continuous one, by grid
// density, from the discrete formula (acoustic-model.md 8.9; validation 4.1,
// item 2 checks the formula against the solver). Cubic cells, lambda =
// 0.95 / sqrt(3), the wave in the plane of x and y.
TEST_CASE ("FDTD wall reflection error by grid density report", "[report][fdtd]")
{
    const auto lambda = 0.95 / std::numbers::sqrt3;
    std::cout << std::fixed << "Resistive wall: |R_d| - |R_c| and |R_d - R_c| by points per wavelength (cubic cells, lambda 0.95/sqrt 3)\n";
    for (const auto xi : { 1.6, 2.0, 5.0, 20.0 })
        for (const auto angle : { 0.0, 30.0, 60.0 })
        {
            const auto theta = angle * std::numbers::pi / 180.0;
            const auto continuous = (xi * std::cos (theta) - 1.0) / (xi * std::cos (theta) + 1.0);
            std::cout << "  xi " << std::setprecision (1) << xi << ", " << std::setprecision (0) << angle << " deg, R_c " << std::setprecision (4) << continuous
                      << ":";
            for (const auto points : { 6.0, 8.0, 10.0, 16.0, 40.0 })
            {
                const auto kh = 2.0 * std::numbers::pi / points;
                const auto kxh = kh * std::cos (theta);
                const auto kyh = kh * std::sin (theta);
                const auto wdt = 2.0 * std::asin (lambda * std::sqrt (std::pow (std::sin (0.5 * kxh), 2) + std::pow (std::sin (0.5 * kyh), 2)));
                const auto discrete = discreteWallReflection (kxh, lambda, wdt, 1.0 / xi);
                std::cout << "  " << std::setprecision (0) << points << " pts " << std::showpos << std::setprecision (4) << std::abs (discrete) - std::abs (continuous)
                          << std::noshowpos << " / " << std::abs (discrete - continuous);
            }
            std::cout << "\n";
        }
}

// The energy decay of 5 x 4 x 3 m with six equal resistive walls
// (acoustic-boundary-conditions.md 7.3): the condition of the LF-Step 0 probe
// (400 Hz, 10 points), the condition of validation 4.1, item 4 (200 Hz, 8
// points) and the same at 10 and 16 points.
TEST_CASE ("FDTD room decay with absorbing walls report", "[report][fdtd]")
{
    constexpr double volume = 60.0;
    constexpr double surface = 94.0;
    const spatial::Vec3 source { 1.1, 0.9, 1.3 };
    struct Condition
    {
        double maximumFrequencyHz;
        double points;
    };
    std::cout << std::fixed << "Energy decay time (-5 to -35 dB) of 5 x 4 x 3 m, six equal resistive walls, c = " << wallSoundSpeed << " m/s, source (1.1, 0.9, 1.3) m\n";
    for (const auto& condition : { Condition { 400.0, 10.0 }, Condition { 200.0, 8.0 }, Condition { 200.0, 10.0 }, Condition { 200.0, 16.0 } })
    {
        const auto grid = spatial::FdtdGrid::create ({ 5.0, 4.0, 3.0 }, wallSoundSpeed, { condition.maximumFrequencyHz, condition.points });
        REQUIRE (grid.has_value());
        std::cout << "  f_max " << std::setprecision (0) << condition.maximumFrequencyHz << " Hz, " << condition.points << " points (" << gridText (*grid)
                  << "):\n";
        for (const auto alpha : { 0.10, 0.29, 0.55 })
        {
            spatial::FdtdWalls walls {};
            walls.fill (flatWall (alpha));
            const auto t = roomEnergyDecaySeconds (*grid, walls, source, condition.maximumFrequencyHz);
            const auto sabine = 24.0 * std::log (10.0) * volume / (wallSoundSpeed * surface * alpha);
            const auto eyring = 24.0 * std::log (10.0) * volume / (wallSoundSpeed * surface * -std::log (1.0 - alpha));
            std::cout << "    alpha " << std::setprecision (2) << alpha << " (xi " << std::setprecision (2) << spatial::realImpedanceForDiffuseAbsorption (alpha)
                      << "): " << std::setprecision (3) << t << " s, Sabine " << sabine << " s (ratio " << t / sabine << "), Eyring " << eyring << " s (ratio "
                      << t / eyring << ")\n";
        }
    }
}

// Low-frequency wave simulation, PR #17 review: sources and receivers within
// half a cell of an absorbing wall (docs/wave-acoustics-validation.md 4.2).
// A(f) = H_8(f) / H_32(f): the same scene on the default grid (8 points) and
// on a 4 times finer one, H the windowed received spectrum over the
// excitation spectrum. Each run records the cells around the points and
// combines them with two sets of weights: the product's (FdtdGrid::
// pointWeights, mirrored at every wall) and, for comparison, a linear
// extrapolation from the two cells inside at the absorbing walls (the
// fallback of design risk 8, tried after the review and not used by the
// product). Everything is linear, so the combination equals a receiver with
// those weights.

namespace
{
struct NearWallScene
{
    const char* name;
    std::vector<spatial::Face> absorbing; // among left (x = 0), front (y = 0), floor (z = 0)
};

struct NearWallWall
{
    std::string name;
    std::function<spatial::BoundaryAdmittance (double maximumFrequencyHz, double dt)> make;
};

spatial::Vec3 mirroredAt (spatial::Vec3 point, spatial::Face face)
{
    if (face == spatial::Face::left)
        point.x = -point.x;
    else if (face == spatial::Face::front)
        point.y = -point.y;
    else
        point.z = -point.z;
    return point;
}

std::size_t nearWallAxis (spatial::Face face)
{
    return face == spatial::Face::left ? 0 : (face == spatial::Face::front ? 1 : 2);
}

using NearWallWeights = std::vector<spatial::FdtdCellWeight>;

// The extrapolated weights: as FdtdGrid::pointWeights, but within half a cell
// of a face marked in extrapolated, the straight line through the two cells
// inside (one weight negative).
NearWallWeights extrapolatedWeights (const spatial::FdtdGrid& grid, const spatial::Vec3& point, const std::array<bool, spatial::faceCount>& extrapolated)
{
    const auto room = grid.dimensions();
    const std::array<double, 3> lengths { room.widthM, room.depthM, room.heightM };
    const std::array<double, 3> coordinates { point.x, point.y, point.z };
    std::array<std::array<std::size_t, 2>, 3> indices {};
    std::array<double, 3> upper {};
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto count = grid.cellCount (axis);
        const auto last = static_cast<double> (count) - 1.0;
        const auto u = std::clamp (coordinates[axis], 0.0, lengths[axis]) / grid.spacingM (axis) - 0.5;
        if (count >= 2 && extrapolated[2 * axis] && u < 0.0)
        {
            indices[axis] = { 0, 1 };
            upper[axis] = u;
        }
        else if (count >= 2 && extrapolated[2 * axis + 1] && u > last)
        {
            indices[axis] = { count - 2, count - 1 };
            upper[axis] = u - (last - 1.0);
        }
        else
        {
            const auto lower = std::floor (u);
            const auto inside = [count] (double index)
            { return index < 0.0 ? std::size_t { 0 } : std::min (static_cast<std::size_t> (index), count - 1); };
            indices[axis] = { inside (lower), inside (lower + 1.0) };
            upper[axis] = u - lower;
        }
    }
    NearWallWeights weights;
    for (std::size_t corner = 0; corner < 8; ++corner)
    {
        double weight = 1.0;
        std::array<std::size_t, 3> ijk {};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const bool high = ((corner >> axis) & 1u) != 0;
            ijk[axis] = indices[axis][high ? 1 : 0];
            weight *= high ? upper[axis] : 1.0 - upper[axis];
        }
        weights.push_back ({ grid.cellIndex (ijk[0], ijk[1], ijk[2]), weight });
    }
    return weights;
}

// H per weighting (0: the product's, 1: extrapolated), receiver and
// frequency. The window ends before the first reflection from a wall that is
// not absorbing; it must hold the pulse and 10 samples after the last arrival
// over the absorbing walls.
std::array<std::vector<std::vector<std::complex<double>>>, 2> nearWallResponses (const spatial::FdtdGrid& grid, const spatial::FdtdWalls& walls,
                                                                                const spatial::Vec3& source, const std::vector<spatial::Vec3>& receivers,
                                                                                const std::vector<spatial::Face>& absorbing, double maximumFrequencyHz,
                                                                                const std::vector<double>& frequencies)
{
    const auto fs = grid.sampleRateHz();
    const auto c = grid.speedOfSound();
    const auto pulse = spatial::lowPassPulse (fs, 1.2 * maximumFrequencyHz);
    REQUIRE_FALSE (pulse.empty());
    std::array<bool, spatial::faceCount> extrapolated {};
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
        extrapolated[face] = ! walls[face].rigid();

    std::array<std::vector<NearWallWeights>, 2> weightings;
    std::vector<std::size_t> windows;
    std::size_t longest = 0;
    for (const auto& receiver : receivers)
    {
        const auto product = grid.pointWeights (receiver);
        weightings[0].emplace_back (product.begin(), product.end());
        weightings[1].push_back (extrapolatedWeights (grid, receiver, extrapolated));
        const auto unwanted = firstUnwantedImageDistance (grid.dimensions(), source, receiver, absorbing);
        const auto window = static_cast<std::size_t> (std::floor (unwanted / c * fs)) - 1;
        double last = 0.0;
        for (unsigned mask = 0; mask < (1u << absorbing.size()); ++mask)
        {
            auto image = source;
            for (std::size_t a = 0; a < absorbing.size(); ++a)
                if ((mask & (1u << a)) != 0)
                    image = mirroredAt (image, absorbing[a]);
            last = std::max (last, spatial::distance (image, receiver));
        }
        REQUIRE (static_cast<std::size_t> (std::ceil (last / c * fs)) + pulse.size() + 10 <= window);
        windows.push_back (window);
        longest = std::max (longest, window);
    }

    // One receiver at the centre of every cell the weights use.
    std::vector<std::size_t> used;
    for (const auto& weighting : weightings)
        for (const auto& weights : weighting)
            for (const auto& cellWeight : weights)
                used.push_back (cellWeight.cell);
    std::sort (used.begin(), used.end());
    used.erase (std::unique (used.begin(), used.end()), used.end());
    const auto slotOf = [&used] (std::size_t cell)
    { return static_cast<std::size_t> (std::lower_bound (used.begin(), used.end(), cell) - used.begin()); };
    std::vector<spatial::AcousticReceiver> cells;
    const auto nx = grid.cellCount (0);
    const auto ny = grid.cellCount (1);
    for (const auto cell : used)
        cells.emplace_back (grid, grid.cellCentreM (cell % nx, (cell / nx) % ny, cell / (nx * ny)));
    const spatial::AcousticExcitation excitation (grid, source, pulse);
    const auto run = spatial::runFdtd (grid, walls, excitation, cells, longest);
    REQUIRE (run.completed);

    std::array<std::vector<std::vector<std::complex<double>>>, 2> responses;
    for (std::size_t w = 0; w < 2; ++w)
        for (std::size_t r = 0; r < receivers.size(); ++r)
        {
            std::vector<double> signal (longest, 0.0);
            for (const auto& [cell, weight] : weightings[w][r])
            {
                const auto& recorded = run.receiverSignals[slotOf (cell)];
                for (std::size_t n = 0; n < longest; ++n)
                    signal[n] += weight * recorded[n];
            }
            std::vector<std::complex<double>> perFrequency;
            for (const auto f : frequencies)
                perFrequency.push_back (fdtdDtft (signal, fs, f, windows[r]) / fdtdDtft (pulse, fs, f, pulse.size()));
            responses[w].push_back (std::move (perFrequency));
        }
    return responses;
}

double nearWallDelay (std::complex<double> a, double frequencyHz)
{
    return -std::arg (a) / (2.0 * std::numbers::pi * frequencyHz);
}

struct NearWallSpread
{
    double lowDb = 1e9, highDb = -1e9, lowDelay = 1e9, highDelay = -1e9;

    void add (std::complex<double> a, double frequencyHz)
    {
        const auto db = toDb (a);
        const auto delay = nearWallDelay (a, frequencyHz);
        lowDb = std::min (lowDb, db);
        highDb = std::max (highDb, db);
        lowDelay = std::min (lowDelay, delay);
        highDelay = std::max (highDelay, delay);
    }
};
} // namespace

TEST_CASE ("FDTD interpolation near absorbing walls report", "[report][fdtd]")
{
    constexpr double coarsePoints = 8.0;
    constexpr double referencePoints = 32.0;
    constexpr double nearestM = 0.1; // the product's distance from the walls
    const std::vector<NearWallScene> scenes { { "1 wall, source ahead", { spatial::Face::left } },
                                              { "1 wall, source oblique", { spatial::Face::left } },
                                              { "edge (2 walls)", { spatial::Face::left, spatial::Face::front } },
                                              { "corner (3 walls)", { spatial::Face::left, spatial::Face::front, spatial::Face::floor } } };
    std::vector<NearWallWall> walls { { "rigid", [] (double, double) { return spatial::BoundaryAdmittance {}; } },
                                      { "resistive alpha 0.5", [] (double, double) { return flatWall (0.5); } },
                                      { "resistive alpha 0.951", [] (double, double) { return flatWall (0.951); } } };
    for (const auto& material : spatial::presetMaterials())
    {
        const auto absorption = material.absorption;
        walls.push_back ({ std::string (material.id),
                           [absorption] (double, double) // the same wall for every grid (LF-Step 2b)
                           {
                               const auto fit = spatial::fitBoundaryAdmittance (absorption);
                               REQUIRE (fit.has_value());
                               return fit->admittance;
                           } });
    }

    std::cout << std::fixed << "Interpolation near absorbing walls: A = H_8 / H_32 at 27 positions 0.1 m, 0.1 m + h/4, 0.1 m + h/2 from each absorbing wall"
              << " (thirds of a cell along the other axes). 'mirrored': the product's weights; 'extrapolated': the line through the two cells inside at"
              << " the absorbing walls (tried, not used). 'range': max - min over the 27 of |A| in dB and of the delay -arg(A) / (2 pi f) in dt of the"
              << " 8-point grid (limit decided before running: 0.25 dB and 0.1 dt at f_max/4 and f_max/2); 'mean': the mean of the 27; 'step at 0.1 m': the"
              << " largest change of A from 0.1 m to 0.1 m + h/4 along the first absorbing wall's normal (same lateral position); 'closer': the range with"
              << " 0, 0.025, 0.05 m added. c = " << wallSoundSpeed << " m/s\n";
    for (const auto maximum : { 160.0, 200.0 })
    {
        const std::vector<double> frequencies { 0.25 * maximum, 0.5 * maximum, maximum };
        const auto sampleGrid = spatial::FdtdGrid::create ({ 4.0, 4.0, 4.0 }, wallSoundSpeed, { maximum, coarsePoints });
        REQUIRE (sampleGrid.has_value());
        const auto pulse = spatial::lowPassPulse (sampleGrid->sampleRateHz(), 1.2 * maximum);
        const auto margin = static_cast<double> (pulse.size() + 11) * sampleGrid->timeStepSeconds() * wallSoundSpeed;
        std::cout << "  f_max " << std::setprecision (0) << maximum << " Hz:\n";

        for (std::size_t s = 0; s < scenes.size(); ++s)
        {
            const auto& scene = scenes[s];
            const auto far = 0.5 * margin + 2.5;
            spatial::RoomDimensions room {};
            spatial::Vec3 source {};
            spatial::Vec3 base {}; // receivers' coordinate along the axes without an absorbing wall
            if (s < 2)
            {
                room = { far, 2.0 * far, 2.0 * (far - 0.5) };
                base = { 0.0, far, far - 0.5 };
                source = s == 0 ? spatial::Vec3 { 1.2, far - 0.4, far - 0.75 } : spatial::Vec3 { 1.0, far - 1.6, far - 0.8 };
            }
            else if (s == 2)
            {
                room = { far, far, 2.0 * (far - 0.5) };
                base = { 0.0, 0.0, far - 0.5 };
                source = { 1.2, 1.0, far - 0.8 };
            }
            else
            {
                room = { far, far, far };
                source = { 1.2, 1.0, 0.8 };
            }
            const auto coarse = spatial::FdtdGrid::create (room, wallSoundSpeed, { maximum, coarsePoints });
            const auto reference = spatial::FdtdGrid::create (room, wallSoundSpeed, { maximum, referencePoints });
            REQUIRE (coarse.has_value());
            REQUIRE (reference.has_value());
            const auto h = coarse->spacingsM();
            const auto fs = coarse->sampleRateHz();

            std::array<bool, spatial::fdtdAxisCount> nearAxis {};
            for (const auto face : scene.absorbing)
                nearAxis[nearWallAxis (face)] = true;
            std::vector<spatial::Vec3> receivers;
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    for (int c = 0; c < 3; ++c)
                    {
                        const std::array<int, 3> step { a, b, c };
                        std::array<double, 3> xyz { base.x, base.y, base.z };
                        for (std::size_t axis = 0; axis < 3; ++axis)
                            xyz[axis] = nearAxis[axis] ? nearestM + 0.25 * step[axis] * h[axis] : xyz[axis] + step[axis] * h[axis] / 3.0;
                        receivers.push_back ({ xyz[0], xyz[1], xyz[2] });
                    }
            // Closer than the product allows (recorded only): 0, 0.025, 0.05 m.
            for (const auto closer : { 0.0, 0.025, 0.05 })
            {
                std::array<double, 3> xyz { base.x, base.y, base.z };
                for (std::size_t axis = 0; axis < 3; ++axis)
                    if (nearAxis[axis])
                        xyz[axis] = closer;
                receivers.push_back ({ xyz[0], xyz[1], xyz[2] });
            }
            std::cout << "    " << scene.name << ": room " << std::setprecision (1) << room.widthM << " x " << room.depthM << " x " << room.heightM
                      << " m, 8-point grid " << gridText (*coarse) << " (h " << std::setprecision (4) << h[0] << " m, h/2 " << 0.5 * h[0] << " m, dt "
                      << std::setprecision (3) << 1e3 * coarse->timeStepSeconds() << " ms), 32-point grid " << gridText (*reference) << ", source ("
                      << std::setprecision (2) << source.x << ", " << source.y << ", " << source.z << ") m\n";

            for (std::size_t w = 0; w < walls.size(); ++w)
            {
                // The materials only in the first scene; the others: rigid and the strongest wall.
                if (s > 0 && w != 0 && w != 2)
                    continue;
                spatial::FdtdWalls coarseWalls {}, referenceWalls {};
                for (const auto face : scene.absorbing)
                {
                    coarseWalls[static_cast<std::size_t> (face)] = walls[w].make (maximum, coarse->timeStepSeconds());
                    referenceWalls[static_cast<std::size_t> (face)] = walls[w].make (maximum, reference->timeStepSeconds());
                }
                const auto start = std::chrono::steady_clock::now();
                const auto h32 = nearWallResponses (*reference, referenceWalls, source, receivers, scene.absorbing, maximum, frequencies)[0];
                const auto h8 = nearWallResponses (*coarse, coarseWalls, source, receivers, scene.absorbing, maximum, frequencies);
                const auto seconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();

                const auto beta = coarseWalls[static_cast<std::size_t> (scene.absorbing.front())].at (2.0 * std::numbers::pi * 0.5 * maximum);
                const auto estimate = 1.823 * std::abs (beta) * (0.5 - nearestM / h[0]);
                std::cout << "      " << std::left << std::setw (22) << walls[w].name << std::right << " beta(f_max/2) " << std::setprecision (3) << beta.real()
                          << (beta.imag() < 0.0 ? " - " : " + ") << std::abs (beta.imag()) << "j, first-order estimate of the mirroring per wall "
                          << std::max (0.0, estimate) << " dt (" << std::setprecision (1) << seconds << " s)\n";
                for (std::size_t method = 0; method < 2; ++method)
                {
                    if (w == 0 && method == 1)
                        continue; // nothing to extrapolate at rigid walls
                    for (std::size_t f = 0; f < frequencies.size(); ++f)
                    {
                        NearWallSpread product, all;
                        double sumDb = 0.0, sumDelay = 0.0, stepDb = 0.0, stepDelay = 0.0;
                        for (std::size_t r = 0; r < receivers.size(); ++r)
                        {
                            const auto a = h8[method][r][f] / h32[r][f];
                            all.add (a, frequencies[f]);
                            if (r < 27)
                            {
                                product.add (a, frequencies[f]);
                                sumDb += toDb (a);
                                sumDelay += nearWallDelay (a, frequencies[f]);
                            }
                            if (r < 9) // a = 0 (0.1 m along x) against a = 1 (0.1 m + h/4)
                            {
                                const auto next = h8[method][r + 9][f] / h32[r + 9][f];
                                stepDb = std::max (stepDb, std::abs (toDb (a) - toDb (next)));
                                stepDelay = std::max (stepDelay, std::abs (nearWallDelay (a, frequencies[f]) - nearWallDelay (next, frequencies[f])));
                            }
                        }
                        const bool judged = f < 2;
                        const bool within = (product.highDb - product.lowDb) <= 0.25 && (product.highDelay - product.lowDelay) * fs <= 0.1;
                        std::cout << "        " << std::left << std::setw (12) << (method == 0 ? "mirrored" : "extrapolated") << std::right << std::setprecision (0)
                                  << std::setw (4) << frequencies[f] << " Hz: range " << std::setprecision (3) << product.highDb - product.lowDb << " dB, "
                                  << (product.highDelay - product.lowDelay) * fs << " dt" << (judged ? (within ? " (within)" : " (OVER)  ") : "          ")
                                  << " mean " << std::showpos << sumDb / 27.0 << " dB, " << sumDelay / 27.0 * fs << " dt" << std::noshowpos
                                  << "; step at 0.1 m " << stepDb << " dB, " << stepDelay * fs << " dt; closer " << all.highDb - all.lowDb << " dB, "
                                  << (all.highDelay - all.lowDelay) * fs << " dt\n";
                    }
                }

                // The reference itself: 16 against 32 points, for the strongest wall
                // in the first scene.
                if (s == 0 && w == 2)
                {
                    const auto middle = spatial::FdtdGrid::create (room, wallSoundSpeed, { maximum, 16.0 });
                    REQUIRE (middle.has_value());
                    spatial::FdtdWalls middleWalls {};
                    middleWalls[static_cast<std::size_t> (spatial::Face::left)] = walls[w].make (maximum, middle->timeStepSeconds());
                    const auto h16 = nearWallResponses (*middle, middleWalls, source, receivers, scene.absorbing, maximum, frequencies)[0];
                    for (std::size_t f = 0; f < frequencies.size(); ++f)
                    {
                        NearWallSpread middleReference;
                        double largestDelay = 0.0, largestDb = 0.0;
                        for (std::size_t r = 0; r < 27; ++r)
                        {
                            const auto a = h16[r][f] / h32[r][f];
                            middleReference.add (a, frequencies[f]);
                            largestDelay = std::max (largestDelay, std::abs (nearWallDelay (a, frequencies[f])));
                            largestDb = std::max (largestDb, std::abs (toDb (a)));
                        }
                        std::cout << "        reference check " << std::setprecision (0) << frequencies[f] << " Hz: H_16/H_32 range "
                                  << std::setprecision (3) << middleReference.highDb - middleReference.lowDb << " dB, "
                                  << (middleReference.highDelay - middleReference.lowDelay) * fs << " dt, largest " << largestDb << " dB, "
                                  << largestDelay * fs << " dt\n";
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Low-frequency IR, LF-Step 3 (docs/wave-acoustics-benchmark.md 8,
// docs/wave-acoustics-validation.md 5.1).

namespace
{
double waveDb (double ratio)
{
    return ratio > 0.0 ? 10.0 * std::log10 (ratio) : -std::numeric_limits<double>::infinity();
}

std::vector<double> waveDifference (std::vector<double> a, std::span<const double> b)
{
    a.resize (std::max (a.size(), b.size()), 0.0);
    for (std::size_t n = 0; n < b.size(); ++n)
        a[n] -= b[n];
    return a;
}

spatial::WaveBand waveBenchBand (double maximumFrequencyHz)
{
    return { spatial::WaveImpulseResponseSettings::defaultLowerEdgeHz, spatial::WaveTopWeightShape::flatUpperRatio * maximumFrequencyHz,
             maximumFrequencyHz };
}

double secondsFrom (std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
}
} // namespace

// Validation 5, item 4b, in full: the criterion of the LF-Step 3 plan
// (owner's decision 2026-12-06, hybrid-ir-design.md 4.3). With ref_k the
// reference closed at d_max / c + T_exc + k T_tail and E() the energy after
// the excitation removal and the weights, relative to that of ref_1:
//   R^(1) = (sqrt(E(ref_8 - ref_1)) + sqrt(Delta(4)))^2 <= -80 dB,
//   Delta(1) >= Delta(2) >= Delta(4), unless the earlier one is <= -100 dB,
//   Delta(4) <= -90 dB,
// with Delta(k) = E(ref_2k - ref_k). The candidate estimate per scene (the
// reference's last freeFieldFadeSeconds, not faded, through the same chain)
// could be used as an estimate only if it were at least R^(1) in every
// condition here; it was not, so the generator does not record it.
TEST_CASE ("Wave IR reference length convergence report", "[report][fdtd]")
{
    constexpr double multiple = 8.0;
    struct Direction
    {
        const char* name;
        spatial::Vec3 vector;
    };
    const std::array<Direction, 4> directions { { { "axis", { 1.0, 0.0, 0.0 } },
                                                  { "face diagonal", { 1.0, 1.0, 0.0 } },
                                                  { "space diagonal", { 1.0, 1.0, 1.0 } },
                                                  { "oblique", { 0.8, 0.5, 0.33 } } } };
    // The source's place in its cell (fractions of a cell); the receivers
    // fall where the distances put them.
    const std::array<spatial::Vec3, 2> offsets { { { 0.5, 0.5, 0.5 }, { 0.13, 0.71, 0.38 } } };
    struct Band
    {
        double maximumFrequencyHz;
        std::vector<double> distancesM;
    };
    // Up to the diagonal of the CLI's default room (10 x 8 x 4 m) at 200 Hz;
    // up to 4 m at 400 Hz (memory: the box grows with the distance).
    const auto roomDiagonalM = std::sqrt (10.0 * 10.0 + 8.0 * 8.0 + 4.0 * 4.0);
    const std::array<Band, 2> bands { { { 200.0, { 0.2, 0.5, 1.0, 2.0, 4.0, 8.0, roomDiagonalM } }, { 400.0, { 0.2, 0.5, 1.0, 2.0, 4.0 } } } };
    const spatial::RoomDimensions room { 15.0, 15.0, 15.0 };

    std::cout << std::fixed << "Wave IR reference length convergence, L = " << multiple << ", 8 points per wavelength, c = " << fdtdSoundSpeed
              << " m/s (energies in dB of the direct sound's, after the removal and the weights)\n";
    int conditions = 0;
    int failed = 0;
    int estimateBelow = 0;
    double worstBound = -std::numeric_limits<double>::infinity();
    for (const auto& band : bands)
        for (std::size_t o = 0; o < offsets.size(); ++o)
            for (const auto& direction : directions)
            {
                const auto grid = spatial::FdtdGrid::create (room, fdtdSoundSpeed, { band.maximumFrequencyHz, 8.0 });
                REQUIRE (grid.has_value());
                const spatial::Vec3 source { (4.0 + offsets[o].x) * grid->spacingM (0), (4.0 + offsets[o].y) * grid->spacingM (1),
                                             (4.0 + offsets[o].z) * grid->spacingM (2) };
                spatial::WaveFieldRequest request;
                // Measurements run without the budget (LF-Step 5b).
                request.budget = spatial::WaveFieldBudget::unlimited();
                request.room = room;
                request.speedOfSoundMetresPerSecond = fdtdSoundSpeed;
                request.sourcePositionM = source;
                for (const auto d : band.distancesM)
                    request.receiverPositionsM.push_back (source + spatial::normalized (direction.vector) * d);
                request.maximumFrequencyHz = band.maximumFrequencyHz;
                request.pointsPerWavelength = 8.0;
                request.durationSeconds = 0.002;
                request.freeFieldReference = true;
                request.freeFieldTailMultiple = multiple;
                const auto start = std::chrono::steady_clock::now();
                const auto result = spatial::simulateWaveField (request);
                REQUIRE (result.has_value());
                REQUIRE (result->completed);
                const auto fs = result->sampleRateHz;
                const spatial::WaveExcitationRemoval removal (result->excitation, fs, waveBenchBand (band.maximumFrequencyHz));
                REQUIRE (removal.valid());
                const auto& box = result->freeFieldGrid;
                std::cout << "  " << std::setprecision (0) << band.maximumFrequencyHz << " Hz, " << direction.name << ", source offset ("
                          << std::setprecision (2) << offsets[o].x << ", " << offsets[o].y << ", " << offsets[o].z << ") cell: reference "
                          << box.cellCounts[0] << " x " << box.cellCounts[1] << " x " << box.cellCounts[2] << ", T_tail " << std::setprecision (4)
                          << result->freeFieldTailSeconds << " s, T_ref(8) " << result->freeFieldReferenceSeconds << " s, " << std::setprecision (1)
                          << secondsFrom (start) << " s\n"
                          << "      d m   E(8-1)   D(1)    D(2)    D(4)    R^(1)  1 2 3  estimate  >= R^\n";
                for (std::size_t r = 0; r < band.distancesM.size(); ++r)
                {
                    const auto& open = result->freeFieldSignals[r];
                    const auto reference = [&] (double k)
                    { return spatial::closeFreeFieldReference (open, fs, result->freeFieldBaseSeconds + k * result->freeFieldTailSeconds); };
                    const auto ref1 = reference (1.0);
                    const auto ref2 = reference (2.0);
                    const auto ref4 = reference (4.0);
                    const auto ref8 = reference (multiple);
                    const auto direct = removal.processedEnergy (ref1);
                    const auto e = [&] (const std::vector<double>& a, const std::vector<double>& b) { return removal.processedEnergy (waveDifference (a, b)) / direct; };
                    const auto toLongest = e (ref8, ref1);
                    const auto delta1 = e (ref2, ref1);
                    const auto delta2 = e (ref4, ref2);
                    const auto delta4 = e (ref8, ref4);
                    const auto bound = std::pow (std::sqrt (toLongest) + std::sqrt (delta4), 2.0);
                    const auto first = waveDb (bound) <= -80.0;
                    const auto second = (waveDb (delta1) <= -100.0 || delta1 >= delta2) && (waveDb (delta2) <= -100.0 || delta2 >= delta4);
                    const auto third = waveDb (delta4) <= -90.0;
                    // The candidate estimate: the reference's fade part, not
                    // faded, through the same chain.
                    const auto fadeSamples = std::min (ref1.size(), static_cast<std::size_t> (std::max (1.0, std::round (spatial::freeFieldFadeSeconds * fs))));
                    std::vector<double> fadePart (ref1.size(), 0.0);
                    for (std::size_t n = ref1.size() - fadeSamples; n < ref1.size(); ++n)
                        fadePart[n] = open[n];
                    const auto estimate = removal.processedEnergy (fadePart) / direct;
                    ++conditions;
                    failed += first && second && third ? 0 : 1;
                    estimateBelow += estimate >= bound ? 0 : 1;
                    worstBound = std::max (worstBound, waveDb (bound));
                    std::cout << "    " << std::setw (6) << std::setprecision (2) << band.distancesM[r] << std::setprecision (1) << std::setw (8)
                              << waveDb (toLongest) << std::setw (8) << waveDb (delta1) << std::setw (8) << waveDb (delta2) << std::setw (8)
                              << waveDb (delta4) << std::setw (8) << waveDb (bound) << "  " << (first ? "o" : "x") << " " << (second ? "o" : "x") << " "
                              << (third ? "o" : "x") << std::setw (9) << waveDb (estimate) << "   " << (estimate >= bound ? "yes" : "no") << "\n";
                }
            }
    std::cout << "  " << conditions << " conditions, " << failed << " failing the criterion, worst R^(1) " << std::setprecision (1) << worstBound
              << " dB; the estimate below R^(1) in " << estimateBelow << "\n";
}

// The three low edges (hybrid-ir-design.md 3.4): the gain of the division
// |W_low / S| (against 1 / max |S|: what the division multiplies noise by,
// relative to the band's peak) and the energy before the arrival in the
// weights' own impulse responses (W_top alone, and W_top times each low
// edge), so that the part of W_top and that of the low edge are apart.
TEST_CASE ("Wave IR low edge report", "[report][fdtd]")
{
    std::cout << std::fixed << "Wave IR low edges, 8 points per wavelength, lower edge "
              << spatial::WaveImpulseResponseSettings::defaultLowerEdgeHz << " Hz\n";
    for (const auto maximumFrequency : { 200.0, 400.0 })
    {
        const auto grid = spatial::FdtdGrid::create ({ 10.0, 8.0, 4.0 }, fdtdSoundSpeed, { maximumFrequency, 8.0 });
        REQUIRE (grid.has_value());
        const auto fs = grid->sampleRateHz();
        const auto excitation = spatial::differencedLowPassPulse (fs, 1.2 * maximumFrequency);
        const auto band = waveBenchBand (maximumFrequency);
        double largestS = 0.0;
        for (double f = 0.5; f <= maximumFrequency; f += 0.5)
            largestS = std::max (largestS, std::abs (fdtdDtft (excitation, fs, f, excitation.size())));
        std::cout << "  f_max " << std::setprecision (0) << maximumFrequency << " Hz, fs " << std::setprecision (1) << fs
                  << " Hz; division gain in dB (high-pass: causal and zero-phase have the same magnitude)\n"
                  << "      f Hz   |S| dB   high-pass   none\n";
        for (const auto f : { 1.0, 2.0, 5.0, 10.0, 20.0, 40.0, 80.0, 160.0, 320.0 })
        {
            if (f > maximumFrequency)
                break;
            const auto s = std::abs (fdtdDtft (excitation, fs, f, excitation.size()));
            const auto highPass = std::abs (spatial::waveHighPassResponse (f, fs, band.lowerHz));
            std::cout << "    " << std::setw (6) << std::setprecision (0) << f << std::setprecision (1) << std::setw (9)
                      << 20.0 * std::log10 (s / largestS) << std::setw (11) << 20.0 * std::log10 (highPass * largestS / s) << std::setw (8)
                      << 20.0 * std::log10 (largestS / s) << "\n";
        }

        // W_top alone, from its taps (centre at time 0).
        const auto taps = spatial::waveTopWeightTaps (fs, maximumFrequency);
        const auto half = taps.size() / 2;
        double topBefore = 0.0;
        double topTotal = 0.0;
        for (std::size_t n = 0; n < taps.size(); ++n)
        {
            topTotal += taps[n] * taps[n];
            if (n < half)
                topBefore += taps[n] * taps[n];
        }
        std::cout << "    energy before the arrival: W_top alone " << std::setprecision (4) << 100.0 * topBefore / topTotal << " %\n";
        for (const auto& [edge, name] : { std::pair { spatial::WaveLowEdge::causalHighPass, "causal high-pass" },
                                          std::pair { spatial::WaveLowEdge::zeroPhaseHighPass, "zero-phase high-pass" },
                                          std::pair { spatial::WaveLowEdge::none, "none" } })
        {
            const spatial::WaveExcitationRemoval removal (excitation, fs, band, edge);
            const auto y = removal.process (excitation, excitation.size() + removal.leadSamples() + removal.tailSamples());
            double before = 0.0;
            double total = 0.0;
            for (std::size_t i = 0; i < y.size(); ++i)
            {
                total += y[i] * y[i];
                if (i < removal.leadSamples())
                    before += y[i] * y[i];
            }
            std::cout << "      W_top x " << std::setw (21) << std::left << name << std::right << std::setprecision (4) << 100.0 * before / total
                      << " %, of which the low edge " << std::showpos << 100.0 * (before / total - topBefore / topTotal) << std::noshowpos << " %\n";
        }
    }
}

// The interpolation to the host's rate (step 5): the largest error of
// interpolated sinusoids in the band (f_max / fs = 0.95 / (N sqrt(3)) for N
// points per wavelength: 0.0686 at 8, 0.0914 at 6), and the kernel's
// spectrum at the first two images. The default (6, 16) was chosen from
// this report: the error below 1e-4 at 6 points per wavelength.
TEST_CASE ("Wave IR resampling accuracy report", "[report][fdtd]")
{
    std::cout << std::scientific << std::setprecision (2) << "Wave IR resampling: Kaiser-windowed sinc, table of "
              << spatial::BandLimitedInterpolator::tableResolution << " points per sample\n"
              << "     Q   beta   error to 0.0686 fs   to 0.0914 fs   |K| at images (1 and 2) to 0.0914\n";
    const std::array<std::pair<std::size_t, double>, 7> kernels { { { 4, 12.0 }, { 4, 16.0 }, { 6, 12.0 }, { 6, 16.0 }, { 6, 20.0 }, { 8, 16.0 }, { 8, 20.0 } } };
    for (const auto& [width, beta] : kernels)
    {
        const spatial::BandLimitedInterpolator interpolator (width, beta);
        std::array<double, 2> errors {};
        const std::array<double, 2> edges { 0.95 / (8.0 * std::sqrt (3.0)), 0.95 / (6.0 * std::sqrt (3.0)) };
        std::vector<double> signal (400);
        for (std::size_t e = 0; e < edges.size(); ++e)
            for (int k = 0; k <= 40; ++k)
            {
                const auto nu = edges[e] * k / 40.0;
                for (std::size_t n = 0; n < signal.size(); ++n)
                    signal[n] = std::cos (2.0 * std::numbers::pi * nu * static_cast<double> (n) + 0.3);
                for (double position = 150.0; position < 250.0; position += 1.0 / 97.0)
                    errors[e] = std::max (errors[e], std::abs (interpolator.at (signal, position) - std::cos (2.0 * std::numbers::pi * nu * position + 0.3)));
            }
        // The kernel, read through at() on a unit impulse.
        std::vector<double> impulse (64, 0.0);
        impulse[32] = 1.0;
        const auto step = 1.0 / 512.0;
        const auto spectrum = [&] (double nu)
        {
            double sum = 0.0;
            for (double x = -static_cast<double> (width); x <= static_cast<double> (width); x += step)
                sum += interpolator.at (impulse, 32.0 + x) * std::cos (2.0 * std::numbers::pi * nu * x) * step;
            return sum;
        };
        double image = 0.0;
        for (const auto centre : { 1.0, 2.0 })
            for (double nu = centre - edges[1]; nu <= centre + edges[1]; nu += edges[1] / 20.0)
                image = std::max (image, std::abs (spectrum (nu)));
        std::cout << "    " << std::setw (2) << width << "  " << std::fixed << std::setprecision (0) << std::setw (4) << beta << std::scientific
                  << std::setprecision (2) << std::setw (18) << errors[0] << std::setw (15) << errors[1] << std::setw (18) << image << "\n";
    }
    std::cout << std::fixed;
}

// Time and memory of the low-frequency IR: the room's run, the free-field
// reference's run (the difference of a run with it and one without) and
// the rest (the removal, the interpolation), for three rooms of
// plasterboard with the CLI's default positions, a 2 s IR at 48 kHz.
TEST_CASE ("Wave IR time and memory report", "[report][fdtd]")
{
    struct Room
    {
        const char* name;
        spatial::RoomDimensions size;
    };
    const std::array<Room, 3> rooms { { { "5 x 4 x 3 m", { 5.0, 4.0, 3.0 } }, { "10 x 8 x 4 m (CLI default)", { 10.0, 8.0, 4.0 } }, { "20 x 15 x 8 m", { 20.0, 15.0, 8.0 } } } };
    std::cout << std::fixed << "Wave IR time and memory, 1 thread, double, 8 points per wavelength, 2 s IR, plasterboard\n";
    for (const auto& room : rooms)
        for (const auto maximumFrequency : { 200.0, 400.0 })
        {
            spatial::cli::Options options;
            options.room = room.size;
            const auto built = spatial::cli::makeScene (options);
            REQUIRE (built.scene.has_value());
            const auto& scene = *built.scene;
            spatial::WaveImpulseResponseSettings settings;
            // Measurements run without the budget (LF-Step 5b).
            settings.budget = spatial::WaveFieldBudget::unlimited();
            settings.maximumFrequencyHz = maximumFrequency;
            settings.lengthSeconds = 2.0;
            auto request = spatial::makeWaveFieldRequest (scene, settings);
            REQUIRE (request.has_value());

            request->freeFieldReference = false;
            auto start = std::chrono::steady_clock::now();
            const auto roomOnly = spatial::simulateWaveField (*request);
            const auto roomSeconds = secondsFrom (start);
            REQUIRE (roomOnly.has_value());

            request->freeFieldReference = true;
            start = std::chrono::steady_clock::now();
            const auto both = spatial::simulateWaveField (*request);
            const auto bothSeconds = secondsFrom (start);
            REQUIRE (both.has_value());

            start = std::chrono::steady_clock::now();
            const auto response = spatial::buildWaveImpulseResponse (scene, settings, *request, *both);
            const auto buildSeconds = secondsFrom (start);
            REQUIRE (response.accepted);

            const auto roomUpdates = static_cast<double> (both->grid.cellCount) * static_cast<double> (both->receiverSignals[0].size());
            const auto referenceUpdates = static_cast<double> (both->freeFieldGrid.cellCount) * static_cast<double> (both->freeFieldSamples);
            std::cout << "  " << room.name << ", " << std::setprecision (0) << maximumFrequency << " Hz: room " << both->grid.cellCounts[0] << " x "
                      << both->grid.cellCounts[1] << " x " << both->grid.cellCounts[2] << " (" << std::setprecision (1)
                      << static_cast<double> (both->grid.memoryBytes) / 1048576.0 << " MiB), " << std::scientific << std::setprecision (2) << roomUpdates
                      << " updates, " << std::fixed << std::setprecision (2) << roomSeconds << " s; reference " << both->freeFieldGrid.cellCounts[0]
                      << " x " << both->freeFieldGrid.cellCounts[1] << " x " << both->freeFieldGrid.cellCounts[2] << " (" << std::setprecision (1)
                      << static_cast<double> (both->freeFieldGrid.memoryBytes) / 1048576.0 << " MiB), " << std::scientific << std::setprecision (2)
                      << referenceUpdates << " updates, " << std::fixed << std::setprecision (2) << bothSeconds - roomSeconds << " s; the rest "
                      << std::setprecision (3) << buildSeconds << " s; distance " << spatial::distance (scene.source.positionM, scene.listener.positionM)
                      << " m\n";
        }
}

// Validation 5, item 11: what summing left and right to one channel loses,
// 10 log10(E((L + R) / 2) / E(mono)) in 1/3-octave bands, at four places of
// the listener (facing the source) in the CLI's default room.
TEST_CASE ("Wave IR mono sum report", "[report][fdtd]")
{
    const std::array<std::pair<const char*, spatial::Vec3>, 4> places { { { "CLI default", { 6.5, 4.8, 1.5 } },
                                                                          { "centre", { 5.0, 4.0, 2.0 } },
                                                                          { "1 m from a side wall", { 9.0, 4.4, 1.5 } },
                                                                          { "near a corner", { 9.2, 7.2, 1.2 } } } };
    std::vector<double> centres;
    for (int k = -16; k <= -5; ++k) // 25 .. 315 Hz (1000 Hz 2^(k/3), base 2)
        centres.push_back (1000.0 * std::pow (2.0, k / 3.0));
    std::cout << std::fixed << "Wave IR mono sum, 10 x 8 x 4 m plasterboard, 400 Hz, 8 points per wavelength, 1 s IR, ear distance "
              << spatial::WaveImpulseResponseSettings().earDistanceM << " m; dB per 1/3 octave\n    place                 ";
    for (const auto c : centres)
        std::cout << std::setw (6) << std::setprecision (0) << c;
    std::cout << "\n";
    for (const auto& [name, listener] : places)
    {
        spatial::cli::Options options;
        options.listener = listener;
        const auto built = spatial::cli::makeScene (options);
        REQUIRE (built.scene.has_value());
        spatial::WaveImpulseResponseSettings settings;
        // Measurements run without the budget (LF-Step 5b).
        settings.budget = spatial::WaveFieldBudget::unlimited();
        settings.lengthSeconds = 1.0;
        const auto response = spatial::generateWaveImpulseResponse (*built.scene, settings);
        REQUIRE (response.accepted);
        const auto n = spatial::nextPowerOfTwo (response.channels[0].size());
        const spatial::Fft fft (static_cast<unsigned> (std::countr_zero (n)));
        const auto spectrum = [&] (spatial::IrChannel channel)
        {
            const auto& samples = response.channels[spatial::channelIndex (channel)];
            std::vector<std::complex<double>> bins (n);
            std::copy (samples.begin(), samples.end(), bins.begin());
            fft.forward (bins);
            return bins;
        };
        const auto mono = spectrum (spatial::IrChannel::mono);
        const auto left = spectrum (spatial::IrChannel::left);
        const auto right = spectrum (spatial::IrChannel::right);
        std::cout << "    " << std::setw (22) << std::left << name << std::right;
        for (const auto c : centres)
        {
            double sum = 0.0;
            double centre = 0.0;
            for (std::size_t k = 1; k < n / 2; ++k)
            {
                const auto f = static_cast<double> (k) * response.sampleRateHz / static_cast<double> (n);
                if (f < c * std::pow (2.0, -1.0 / 6.0) || f >= c * std::pow (2.0, 1.0 / 6.0))
                    continue;
                sum += std::norm (0.5 * (left[k] + right[k]));
                centre += std::norm (mono[k]);
            }
            std::cout << std::setw (6) << std::setprecision (2) << waveDb (sum / centre);
        }
        std::cout << (response.receivers[1].clamped || response.receivers[2].clamped ? "  (a side point kept 0.1 m from the walls)" : "") << "\n";
    }
}
