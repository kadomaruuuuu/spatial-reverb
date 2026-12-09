#include "CliOptions.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/SimulationScene.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <initializer_list>
#include <utility>
#include <string_view>
#include <vector>

using Catch::Matchers::WithinAbs;
using spatial::cli::OutputParts;
using spatial::cli::parseArguments;

namespace
{
spatial::cli::ParseResult parse (std::initializer_list<std::string_view> arguments)
{
    const std::vector<std::string_view> list (arguments);
    return parseArguments (list);
}
} // namespace

TEST_CASE ("Without options the CLI uses its defaults", "[cli]")
{
    const auto result = parse ({ "--output", "room.wav" });
    REQUIRE (result.error.empty());
    const auto& options = result.options;
    CHECK (options.output == "room.wav");
    CHECK (options.room.widthM == 10.0);
    CHECK (options.room.depthM == 8.0);
    CHECK (options.room.heightM == 4.0);
    for (const auto& material : options.materials)
        CHECK (material == "plasterboard");
    CHECK (options.quality == spatial::SimulationQuality::normal);
    CHECK (options.lengthSeconds == 2.0);
    CHECK (options.sampleRateHz == 48000.0);
    CHECK (options.imageSourceOrder == 3);
    CHECK (options.parts == OutputParts::wet);
    CHECK (options.playback == spatial::PlaybackMode::headphones);
    CHECK (options.stereoSeparation == 0.8);
    CHECK_FALSE (options.mono);
    CHECK_FALSE (options.source.has_value());
    CHECK_FALSE (options.yawDegrees.has_value());
    CHECK_FALSE (options.scattering.has_value());
    CHECK (options.waveIr.empty());
    // Unset: 400 Hz, or 2 f_c with --crossover (LF-Step 4).
    CHECK_FALSE (options.waveMaximumFrequencyHz.has_value());
    CHECK (spatial::cli::makeWaveSettings (options).maximumFrequencyHz == 400.0);
    CHECK (options.wavePointsPerWavelength == 8.0);
    CHECK (options.waveThreads == 1u);
    CHECK (spatial::cli::makeWaveSettings (options).threadCount == 1u);
    CHECK_FALSE (options.crossover.has_value());
}

TEST_CASE ("The CLI reads every option", "[cli]")
{
    const auto result = parse ({ "--room", "12,9.5,+5", "--material", "brick", "--floor", "carpet", "--ceiling", "wood", "--source", "1,2,1.5",
                                 "--listener", "6,5,1.2", "--yaw", "-45", "--pitch", "10", "--temperature", "25", "--humidity", "70", "--quality",
                                 "draft", "--rays", "1000", "--max-reflections", "64", "--seed", "7", "--ism-order", "5", "--playback", "speakers", "--separation", "0.5",
                                 "--receiver-radius", "0.2", "--scattering", "0.4", "--threads", "4", "--wave-threads", "6", "--length", "3.5", "--rate", "96000", "--mono", "--split", "--quiet",
                                 "--wave-ir", "out/hall-low.wav", "--wave-max-frequency", "250", "--wave-points-per-wavelength", "10", "-o", "out/hall.wav" });
    REQUIRE (result.error.empty());
    const auto& options = result.options;
    CHECK (options.room.widthM == 12.0);
    CHECK (options.room.depthM == 9.5);
    CHECK (options.room.heightM == 5.0);
    CHECK (options.materials[0] == "brick");
    CHECK (options.materials[3] == "brick");
    CHECK (options.materials[4] == "carpet");
    CHECK (options.materials[5] == "wood");
    REQUIRE (options.source.has_value());
    CHECK (options.source->y == 2.0);
    REQUIRE (options.listener.has_value());
    CHECK (options.listener->z == 1.2);
    CHECK (options.yawDegrees == -45.0);
    CHECK (options.pitchDegrees == 10.0);
    CHECK (options.temperatureC == 25.0);
    CHECK (options.humidityPercent == 70.0);
    CHECK (options.quality == spatial::SimulationQuality::draft);
    CHECK (options.rays == 1000u);
    CHECK (options.maxReflections == 64);
    CHECK (options.seed == 7u);
    CHECK (options.imageSourceOrder == 5);
    CHECK (options.playback == spatial::PlaybackMode::speakers);
    CHECK (options.stereoSeparation == 0.5);
    CHECK (options.receiverRadiusM == 0.2);
    CHECK (options.scattering == 0.4);
    CHECK (options.threads == 4u);
    CHECK (options.lengthSeconds == 3.5);
    CHECK (options.sampleRateHz == 96000.0);
    CHECK (options.mono);
    CHECK (options.parts == OutputParts::split);
    CHECK (options.quiet);
    CHECK (options.output == "out/hall.wav");
    CHECK (options.waveIr == "out/hall-low.wav");
    CHECK (options.waveMaximumFrequencyHz == 250.0);
    CHECK (options.wavePointsPerWavelength == 10.0);
    CHECK (options.waveThreads == 6u);

    // The low-frequency IR takes the main output's rate and length.
    const auto wave = spatial::cli::makeWaveSettings (options);
    CHECK (wave.maximumFrequencyHz == 250.0);
    CHECK (wave.pointsPerWavelength == 10.0);
    CHECK (wave.sampleRateHz == 96000.0);
    CHECK (wave.lengthSeconds == 3.5);
    CHECK (wave.threadCount == 6u);
    CHECK (wave.earDistanceM == spatial::WaveImpulseResponseSettings().earDistanceM);
    CHECK (wave.lowerEdgeHz == spatial::WaveImpulseResponseSettings::defaultLowerEdgeHz);

    const auto paths = spatial::cli::outputPaths (options);
    REQUIRE (paths.size() == 3);
    CHECK (paths[0] == "out/hall-direct.wav");
    CHECK (paths[1] == "out/hall-early.wav");
    CHECK (paths[2] == "out/hall-late.wav");

    CHECK (parse ({ "-o", "x.wav", "--direct" }).options.parts == OutputParts::withDirect);
    CHECK (parse ({ "-o", "x.wav", "--playback", "headphones" }).options.playback == spatial::PlaybackMode::headphones);
    CHECK (parse ({ "--help" }).options.help);
    CHECK (parse ({ "--list-materials" }).options.listMaterials);
}

TEST_CASE ("The CLI refuses bad arguments with a message", "[cli]")
{
    CHECK (parse ({}).error == "--output is required");
    CHECK (parse ({ "-o", "x.wav", "--room" }).error == "missing value after --room");
    CHECK (parse ({ "-o", "x.wav", "--bogus", "1" }).error == "unknown option --bogus");
    CHECK (parse ({ "-o", "x.wav", "--bogus", "word" }).error == "unknown option --bogus");
    for (const auto& bad : { std::initializer_list<std::string_view> { "--room", "10,8" }, { "--room", "10,8,4,2" }, { "--room", "10,,4" },
                             { "--source", "1,2,x" }, { "--length", "nan" }, { "--length", "inf" }, { "--rate", "48k" }, { "--yaw", "" },
                             { "--quality", "best" }, { "--rays", "0" }, { "--rays", "-5" }, { "--max-reflections", "-1" },
                             { "--ism-order", "7" }, { "--ism-order", "-1" }, { "--seed", "1.5" }, { "--threads", "two" },
                             { "--wave-threads", "0" }, { "--wave-threads", "257" }, { "--wave-threads", "-1" }, { "--wave-threads", "2.5" },
                             { "--scattering", "1.5" }, { "--scattering", "-0.1" }, { "--playback", "binaural" }, { "--playback", "Speakers" },
                             { "--playback", "" }, { "--wave-max-frequency", "0" }, { "--wave-max-frequency", "-100" },
                             { "--wave-max-frequency", "nan" }, { "--wave-points-per-wavelength", "0" }, { "--wave-points-per-wavelength", "eight" },
                             { "--crossover", "Auto" }, { "--crossover", "" }, { "--crossover", "0" }, { "--crossover", "-200" },
                             { "--crossover", "nan" }, { "--crossover", "inf" }, { "--crossover", "200Hz" }, { "--late-weight", "Energy" },
                             { "--late-weight", "" }, { "--late-weight", "power" } })
    {
        std::vector<std::string_view> arguments { "-o", "x.wav" };
        arguments.insert (arguments.end(), bad.begin(), bad.end());
        const auto result = parseArguments (arguments);
        CAPTURE (std::string (*bad.begin()), std::string (*(bad.begin() + 1)));
        CHECK (result.error.starts_with ("invalid value for "));
    }
}

TEST_CASE ("The CLI refuses a low-frequency band above half the sample rate", "[cli]")
{
    // Above half the rate the low-frequency IR would fold back
    // (hybrid-ir-design.md 3.2; PR #18's review). Checked only with --wave-ir.
    const auto message = std::string ("--wave-max-frequency must be at most half of the sample rate (--rate)");
    CHECK (parse ({ "-o", "x.wav", "--wave-ir", "low.wav", "--rate", "8000", "--wave-max-frequency", "5000" }).error == message);
    CHECK (parse ({ "-o", "x.wav", "--wave-ir", "low.wav", "--rate", "8000", "--wave-max-frequency", "4000.5" }).error == message);
    CHECK (parse ({ "-o", "x.wav", "--wave-ir", "low.wav", "--rate", "8000", "--wave-max-frequency", "4000" }).error.empty());
    CHECK (parse ({ "-o", "x.wav", "--rate", "8000", "--wave-max-frequency", "5000" }).error.empty());
    // The rate is clamped as the IR's is (8 kHz at least).
    CHECK (parse ({ "-o", "x.wav", "--wave-ir", "low.wav", "--rate", "1000", "--wave-max-frequency", "4000" }).error.empty());
}

TEST_CASE ("The CLI reads the crossover and derives the upper edge of the low-frequency IR from it", "[cli]")
{
    // LF-Step 4: --crossover auto|HZ; Manual is held within 80..500 Hz when
    // used; without --wave-max-frequency the low-frequency IR goes up to
    // 2 f_c.
    auto options = parse ({ "-o", "x.wav", "--crossover", "auto" }).options;
    REQUIRE (options.crossover.has_value());
    CHECK (options.crossover->automatic);
    auto built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    auto choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    REQUIRE (choice->estimate.has_value());
    const auto estimate = spatial::estimateCrossoverFrequency (built.scene->room, built.scene->medium);
    CHECK (choice->crossoverHz == estimate.crossoverHz);
    CHECK (choice->estimate->schroederFrequencyHz == estimate.schroederFrequencyHz);
    CHECK_FALSE (choice->clamped);
    CHECK (spatial::cli::makeWaveSettings (options, choice->crossoverHz).maximumFrequencyHz == 2.0 * choice->crossoverHz);

    options = parse ({ "-o", "x.wav", "--crossover", "200" }).options;
    REQUIRE (options.crossover.has_value());
    CHECK_FALSE (options.crossover->automatic);
    CHECK (options.crossover->frequencyHz == 200.0);
    choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    CHECK (choice->crossoverHz == 200.0);
    CHECK_FALSE (choice->estimate.has_value());
    CHECK_FALSE (choice->clamped);
    CHECK (spatial::cli::makeWaveSettings (options, 200.0).maximumFrequencyHz == 400.0);

    for (const auto& [given, used] : { std::pair { "50", 80.0 }, std::pair { "800", 500.0 } })
    {
        options = parse ({ "-o", "x.wav", "--crossover", given }).options;
        choice = spatial::cli::chooseCrossover (options, *built.scene);
        REQUIRE (choice.has_value());
        CHECK (choice->crossoverHz == used);
        CHECK (choice->clamped);
    }

    // An explicit upper edge is kept.
    options = parse ({ "-o", "x.wav", "--crossover", "200", "--wave-max-frequency", "380" }).options;
    CHECK (spatial::cli::makeWaveSettings (options, 200.0).maximumFrequencyHz == 380.0);
    CHECK_FALSE (spatial::cli::chooseCrossover (parse ({ "-o", "x.wav" }).options, *built.scene).has_value());
}

TEST_CASE ("The CLI fits Auto to the budget of the low-frequency IR", "[cli]")
{
    // LF-Step 5b (owner's decision, 2026-12-07): Auto lowers f_c in 1/24
    // octave steps to fit the budget; Manual is never changed; with
    // --wave-max-frequency, f_max does not follow f_c and Auto is not
    // fitted. A hall of marble: the estimate (f_max 2 f_c) is over 3e10
    // cell updates for the default IR of 2 s.
    CHECK_FALSE (parse ({ "-o", "x.wav" }).options.waveOverBudget);
    const std::initializer_list<std::string_view> hall { "-o", "x.wav", "--room", "20,15,8", "--material", "marble", "--crossover", "auto" };
    auto options = parse (hall).options;
    const auto built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    auto choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    REQUIRE (choice->estimate.has_value());
    REQUIRE (choice->budget.has_value());
    CHECK (choice->budget->requestedHz == choice->estimate->crossoverHz);
    CHECK (choice->budget->loweredSteps > 0);
    CHECK (choice->budget->fits);
    CHECK (choice->combines());
    CHECK (choice->crossoverHz == choice->budget->crossoverHz);
    CHECK (choice->crossoverHz < choice->estimate->crossoverHz);
    const auto settings = spatial::cli::makeWaveSettings (options, choice->crossoverHz);
    CHECK (settings.budget.maxCellUpdates == spatial::WaveFieldBudget::defaultMaxCellUpdates);
    CHECK (settings.budget.maxMemoryBytes == spatial::WaveFieldBudget::defaultMaxMemoryBytes);
    const auto request = spatial::makeWaveFieldRequest (*built.scene, settings);
    REQUIRE (request.has_value());
    CHECK (spatial::estimateWaveField (*request)->budgetCheck == spatial::WaveFieldBudgetCheck::withinBudget);

    // --wave-over-budget lifts the limit of cell updates only.
    std::vector<std::string_view> overBudget (hall);
    overBudget.push_back ("--wave-over-budget");
    options = parseArguments (overBudget).options;
    CHECK (options.waveOverBudget);
    choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    CHECK (choice->crossoverHz == choice->estimate->crossoverHz);
    CHECK (choice->budget->loweredSteps == 0);
    CHECK (spatial::cli::makeWaveSettings (options).budget.maxCellUpdates == spatial::WaveFieldBudget::unlimited().maxCellUpdates);
    CHECK (spatial::cli::makeWaveSettings (options).budget.maxMemoryBytes == spatial::WaveFieldBudget::defaultMaxMemoryBytes);

    // An explicit upper edge: Auto is not fitted.
    std::vector<std::string_view> explicitEdge (hall);
    explicitEdge.insert (explicitEdge.end(), { "--wave-max-frequency", "1000" });
    options = parseArguments (explicitEdge).options;
    choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    CHECK_FALSE (choice->budget.has_value());
    CHECK (choice->combines());
    CHECK (choice->crossoverHz == choice->estimate->crossoverHz);

    // The largest room: even 80 Hz is over the budget, and the output is
    // the geometric IR alone.
    options = parse ({ "-o", "x.wav", "--room", "100,100,50", "--crossover", "auto" }).options;
    const auto largest = spatial::cli::makeScene (options);
    REQUIRE (largest.scene.has_value());
    choice = spatial::cli::chooseCrossover (options, *largest.scene);
    REQUIRE (choice.has_value());
    REQUIRE (choice->budget.has_value());
    CHECK_FALSE (choice->budget->fits);
    CHECK_FALSE (choice->combines());
    CHECK (choice->crossoverHz == 80.0);
    REQUIRE (choice->budget->estimate.has_value());
    CHECK (choice->budget->estimate->budgetCheck != spatial::WaveFieldBudgetCheck::withinBudget);

    // Manual is kept, over the budget or not (main stops with the estimate).
    options = parse ({ "-o", "x.wav", "--room", "20,15,8", "--material", "marble", "--crossover", "500" }).options;
    choice = spatial::cli::chooseCrossover (options, *built.scene);
    REQUIRE (choice.has_value());
    CHECK (choice->crossoverHz == 500.0);
    CHECK_FALSE (choice->budget.has_value());
    CHECK (choice->combines());
}

TEST_CASE ("The CLI reads the late weight of the hybrid IR and needs the crossover for it", "[cli]")
{
    // LF-Step 4, owner's decision 2026-12-06: amplitude by default; energy
    // to compare (hybrid-ir-design.md 5.8).
    CHECK_FALSE (parse ({ "-o", "x.wav", "--crossover", "auto" }).options.lateWeight.has_value());
    CHECK (parse ({ "-o", "x.wav", "--crossover", "auto", "--late-weight", "energy" }).options.lateWeight == spatial::HybridLateWeight::energy);
    CHECK (parse ({ "-o", "x.wav", "--crossover", "200", "--late-weight", "amplitude" }).options.lateWeight
           == spatial::HybridLateWeight::amplitude);
    CHECK (parse ({ "-o", "x.wav", "--late-weight", "energy" }).error == "--late-weight needs --crossover");
}

TEST_CASE ("The CLI refuses an upper edge too low for the crossover or above half the sample rate", "[cli]")
{
    // The transition band ends at sqrt(2) f_c, which must be within the flat
    // band f_max 2^(-1/3): f_max at least 356.4 Hz for 200 Hz.
    const auto low = parse ({ "-o", "x.wav", "--crossover", "200", "--wave-max-frequency", "356" });
    CHECK (low.error == "--wave-max-frequency must be at least 356.4 Hz for a crossover at 200.0 Hz (1.782 times)");
    CHECK (parse ({ "-o", "x.wav", "--crossover", "200", "--wave-max-frequency", "356.5" }).error.empty());
    // Manual values are held within 80..500 Hz before the check.
    CHECK (parse ({ "-o", "x.wav", "--crossover", "50", "--wave-max-frequency", "143" }).error.empty());
    CHECK_FALSE (parse ({ "-o", "x.wav", "--crossover", "50", "--wave-max-frequency", "140" }).error.empty());
    // Auto is checked once the room is known (spatial_cli itself).
    CHECK (parse ({ "-o", "x.wav", "--crossover", "auto", "--wave-max-frequency", "100" }).error.empty());
    // The sample rate is checked with --crossover as with --wave-ir.
    CHECK (parse ({ "-o", "x.wav", "--crossover", "200", "--rate", "8000", "--wave-max-frequency", "5000" }).error
           == "--wave-max-frequency must be at most half of the sample rate (--rate)");
    CHECK (parse ({ "-o", "x.wav", "--crossover", "500", "--rate", "8000" }).error.empty());
}

TEST_CASE ("The CLI scene places source and listener and faces the listener to the source", "[cli]")
{
    auto options = parse ({ "-o", "x.wav", "--room", "10,8,4" }).options;
    auto built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    CHECK_FALSE (built.positionsMoved);
    const auto& scene = *built.scene;
    CHECK (scene.source.positionM == spatial::Vec3 { 3.0, 2.8, 1.5 });
    CHECK (scene.listener.positionM == spatial::Vec3 { 6.5, 4.8, 1.5 });
    // The forward direction points at the source.
    const auto forward = spatial::forwardDirection (scene.listener.orientation);
    const auto towards = scene.source.positionM - scene.listener.positionM;
    CHECK_THAT (forward.x * towards.y - forward.y * towards.x, WithinAbs (0.0, 1e-12));
    CHECK (forward.x * towards.x + forward.y * towards.y > 0.0);
    CHECK (spatial::satisfiesPositionConstraints (scene));

    // A listener in the wall is moved into the room and reported.
    options = parse ({ "-o", "x.wav", "--listener", "0,4,1.5", "--yaw", "90" }).options;
    built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    CHECK (built.positionsMoved);
    CHECK (built.scene->listener.positionM.x > 0.0);
    CHECK (built.scene->listener.orientation.yawDegrees == 90.0);
    CHECK (spatial::satisfiesPositionConstraints (*built.scene));

    // --scattering keeps each preset's absorption and sets the scattering.
    options = parse ({ "-o", "x.wav", "--floor", "carpet", "--scattering", "0.6" }).options;
    built = spatial::cli::makeScene (options);
    REQUIRE (built.scene.has_value());
    const auto& floor = built.scene->room.material (spatial::Face::floor);
    CHECK (floor.scattering == 0.6);
    CHECK (floor.absorption == spatial::findPresetMaterial ("carpet")->absorption);
    CHECK (built.scene->room.material (spatial::Face::left).scattering == 0.6);

    // An unknown material is an error.
    options = parse ({ "-o", "x.wav", "--back", "cheese" }).options;
    built = spatial::cli::makeScene (options);
    CHECK_FALSE (built.scene.has_value());
    CHECK (built.error.starts_with ("unknown material cheese"));
}

TEST_CASE ("The CLI ray tracing settings follow the quality preset unless overridden", "[cli]")
{
    auto options = parse ({ "-o", "x.wav", "--quality", "high", "--length", "1.5", "--seed", "3", "--ism-order", "2" }).options;
    const auto scene = *spatial::cli::makeScene (options).scene;
    auto settings = spatial::cli::makeRayTracingSettings (options, scene);
    const auto preset = spatial::qualityPreset (spatial::SimulationQuality::high);
    CHECK (settings.rayCount == preset.rayCount);
    CHECK (settings.maxReflections == preset.maxReflections);
    CHECK (settings.seed == 3u);
    CHECK (settings.imageSourceOrder == 2);
    CHECK (settings.timeFrame.lengthSeconds == 1.5);
    CHECK (settings.timeFrame.originSeconds == spatial::wetTimeFrame (scene, 1.5).originSeconds);

    options.rays = 123;
    options.maxReflections = 9;
    settings = spatial::cli::makeRayTracingSettings (options, scene);
    CHECK (settings.rayCount == 123u);
    CHECK (settings.maxReflections == 9);
}
