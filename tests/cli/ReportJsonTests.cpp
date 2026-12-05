#include "CliOptions.h"
#include "ReportJson.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace
{
std::size_t countOf (const std::string& text, std::string_view part)
{
    std::size_t count = 0;
    for (auto at = text.find (part); at != std::string::npos; at = text.find (part, at + part.size()))
        ++count;
    return count;
}

// The number after the n-th (0-based) occurrence of "key": in the text; for
// an array, its first element.
double numberAfter (const std::string& text, std::string_view key, std::size_t occurrence = 0)
{
    const auto quoted = "\"" + std::string (key) + "\": ";
    auto at = text.find (quoted);
    for (std::size_t i = 0; i < occurrence && at != std::string::npos; ++i)
        at = text.find (quoted, at + quoted.size());
    REQUIRE (at != std::string::npos);
    at += quoted.size();
    if (text[at] == '[')
        ++at;
    char* end = nullptr;
    const auto value = std::strtod (text.c_str() + at, &end);
    REQUIRE (end != text.c_str() + at);
    return value;
}
} // namespace

TEST_CASE ("The CLI reads --report-json", "[cli]")
{
    const std::vector<std::string_view> arguments { "-o", "room.wav", "--report-json", "out/room.json" };
    const auto parsed = spatial::cli::parseArguments (arguments);
    REQUIRE (parsed.error.empty());
    CHECK (parsed.options.reportJson == "out/room.json");

    const std::vector<std::string_view> missing { "-o", "room.wav", "--report-json" };
    CHECK (spatial::cli::parseArguments (missing).error == "missing value after --report-json");
}

TEST_CASE ("The JSON report holds the scene, every image source and the analysis", "[cli]")
{
    const std::vector<std::string_view> arguments { "--room", "7,6,3.2", "--material", "wood", "--left", "absorber_panel", "--scattering", "0.3",
                                                    "--source", "2,2,1.5", "--listener", "5,4.2,1.5", "--length", "0.6", "--rays", "2000",
                                                    "--seed", "3", "--playback", "speakers", "-o", "unused.wav" };
    const auto parsed = spatial::cli::parseArguments (arguments);
    REQUIRE (parsed.error.empty());
    const auto built = spatial::cli::makeScene (parsed.options);
    REQUIRE (built.scene.has_value());
    const auto& scene = *built.scene;
    const spatial::RayTracer tracer (scene, spatial::cli::makeRayTracingSettings (parsed.options, scene));
    const auto traced = spatial::traceRays (scene, tracer.settings(), {}, {});
    REQUIRE (traced.completed);
    spatial::ImpulseResponseSettings irSettings;
    irSettings.playback = spatial::PlaybackMode::speakers;
    const auto response = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, irSettings);
    REQUIRE (response.accepted);
    REQUIRE (response.imageSources.size() > 10);

    const auto text = spatial::cli::reportJson (scene, tracer.settings(), tracer.receiverRadiusM(), response);

    // Well formed as far as brackets go, and no bare non-finite numbers.
    CHECK (text.front() == '{');
    CHECK (text.substr (text.size() - 2) == "}\n");
    CHECK (countOf (text, "{") == countOf (text, "}"));
    CHECK (countOf (text, "[") == countOf (text, "]"));
    CHECK (countOf (text, "nan") == 0);
    CHECK (countOf (text, "inf") == 0);

    // The scene as it was simulated.
    CHECK (countOf (text, "\"face\": ") == spatial::faceCount);
    // --scattering makes custom materials with the presets' absorption.
    CHECK (countOf (text, "\"material\": \"custom\"") == spatial::faceCount);
    const auto panel = spatial::findPresetMaterial ("absorber_panel")->simulationAbsorption();
    const auto wood = spatial::findPresetMaterial ("wood")->simulationAbsorption();
    CHECK (numberAfter (text, "absorption", 0) == panel[0]); // left
    CHECK (numberAfter (text, "absorption", 1) == wood[0]);  // right
    CHECK (numberAfter (text, "scattering", 5) == 0.3);
    CHECK (numberAfter (text, "speedOfSoundMetresPerSecond") == scene.medium.speedOfSound());
    CHECK (numberAfter (text, "rays") == 2000.0);
    CHECK (numberAfter (text, "receiverRadiusM") == tracer.receiverRadiusM());

    // Every image source, with its numbers written exactly (17 digits).
    CHECK (countOf (text, "\"order\": ") == response.imageSources.size());
    for (const std::size_t i : { std::size_t { 0 }, response.imageSources.size() / 2, response.imageSources.size() - 1 })
    {
        const auto& image = response.imageSources[i];
        CHECK (numberAfter (text, "order", i) == image.order);
        CHECK (numberAfter (text, "pathLengthM", i) == image.pathLengthM);
        CHECK (numberAfter (text, "arrivalSeconds", i) == image.arrivalTimeSeconds);
        CHECK (numberAfter (text, "amplitude", i) == image.amplitude[0]);
        CHECK (numberAfter (text, "positionM", i) == image.positionM.x);
    }
    // The direct sound: order 0, the free field 1 / d times the air.
    CHECK (response.imageSources.front().order == 0);
    const auto air = scene.medium.airEnergyFactors (response.imageSources.front().pathLengthM);
    CHECK (std::abs (response.imageSources.front().amplitude[7] - std::sqrt (air[7]) / response.imageSources.front().pathLengthM) < 1e-12);

    // The analysis per band, with the Sabine and Eyring values.
    const auto sabine = spatial::sabineReverberationTimeSeconds (scene.room, scene.medium);
    CHECK (countOf (text, "\"sabineSeconds\": ") == spatial::simulationBandCount);
    CHECK (numberAfter (text, "sabineSeconds", 3) == sabine[3]);
}
