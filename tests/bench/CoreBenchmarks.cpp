// Benchmarks of the acoustic simulation core (docs/performance.md).
// Not run by ctest. Run by hand, preferably in the release preset:
//   build/release/tests/spatial_core_bench --benchmark-samples 50

#include <spatial/AcousticMaterial.h>
#include <spatial/BandSplit.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/Medium.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <span>
#include <string>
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

    BENCHMARK ("Medium construction (ISO 9613-1, 8 bands)")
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
// with the tag [report].
TEST_CASE ("Early reflection filter accuracy report", "[report]")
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
