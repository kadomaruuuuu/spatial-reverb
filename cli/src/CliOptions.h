#pragma once

#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/Orientation.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>
#include <spatial/Vec3.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spatial::cli
{

// Which parts of the IR go into the WAV files (acoustic-model.md 5.5).
enum class OutputParts
{
    wet,        // early + late in one file (what the plugin convolves)
    withDirect, // direct + early + late in one file
    split       // three files: <name>-direct, <name>-early, <name>-late
};

// The command line of spatial_cli (docs/architecture.md 3.1). Defaults
// describe a 10 x 8 x 4 m room of plasterboard; see usageText().
struct Options
{
    RoomDimensions room { 10.0, 8.0, 4.0 };
    std::array<std::string, faceCount> materials { "plasterboard", "plasterboard", "plasterboard", "plasterboard", "plasterboard", "plasterboard" };
    // Empty: each preset's own scattering coefficient. Else this value on
    // every face (the absorption stays the preset's).
    std::optional<double> scattering;
    // Empty: placed relative to the room (makeScene).
    std::optional<Vec3> source;
    std::optional<Vec3> listener;
    // Empty: the listener faces the source horizontally.
    std::optional<double> yawDegrees;
    double pitchDegrees = 0.0;
    double temperatureC = 20.0;
    double humidityPercent = 50.0;
    SimulationQuality quality = SimulationQuality::normal;
    std::optional<std::uint64_t> rays;
    std::optional<int> maxReflections;
    double lengthSeconds = 2.0;
    double sampleRateHz = 48000.0;
    std::uint64_t seed = 0;
    int imageSourceOrder = 3;
    // headphones: the HRTF (binaural); speakers: energy panning with the
    // separation below (acoustic-model.md 5.3).
    PlaybackMode playback = PlaybackMode::headphones;
    double stereoSeparation = 0.8;
    double receiverRadiusM = RayTracingSettings::defaultReceiverRadiusM;
    // 0: as many as the hardware has.
    unsigned threads = 0;
    bool mono = false;
    OutputParts parts = OutputParts::wet;
    std::filesystem::path output;
    // Not empty: the scene, the image sources and the analysis are also
    // written to this file as JSON (reportJson).
    std::filesystem::path reportJson;
    // Not empty: the low-frequency IR of the wave simulation
    // (WaveImpulseResponseGenerator.h, LF-Step 3) is also written to this
    // file, with the channels (--mono), the length and the sample rate of
    // the main output. It is not combined with the main IR (LF-Step 4).
    std::filesystem::path waveIr;
    double waveMaximumFrequencyHz = WaveImpulseResponseSettings::defaultMaximumFrequencyHz;
    double wavePointsPerWavelength = WaveFieldRequest::defaultPointsPerWavelength;
    bool help = false;
    bool listMaterials = false;
    bool quiet = false;
};

struct ParseResult
{
    Options options;
    // Empty on success.
    std::string error;
};

// Parses the arguments after the program name. Every option takes its value
// as the next argument; numbers must be finite. Without --help or
// --list-materials, --output is required.
[[nodiscard]] ParseResult parseArguments (std::span<const std::string_view> arguments);

[[nodiscard]] std::string usageText();

struct SceneResult
{
    std::optional<SimulationScene> scene;
    std::string error;
    // True when applyPositionConstraints moved the source or the listener.
    bool positionsMoved = false;
};

// The scene of the options: the room (sizes clamped by RoomModel), the
// preset materials by identifier (unknown identifiers are an error; with
// --scattering, custom materials with the preset's absorption and that
// scattering coefficient), the
// positions (default source at (0.3 W, 0.35 D, min(1.5, H / 2)), listener
// at (0.65 W, 0.6 D, the same height)) after applyPositionConstraints, the
// listener's orientation, and the medium.
[[nodiscard]] SceneResult makeScene (const Options& options);

// The ray tracing settings of the options for the scene (the Wet time
// frame of the scene and the IR length, the quality preset unless --rays or
// --max-reflections override it).
[[nodiscard]] RayTracingSettings makeRayTracingSettings (const Options& options, const SimulationScene& scene);

// The settings of the low-frequency IR of the options: --wave-max-frequency,
// --wave-points-per-wavelength, --rate and --length; the ear distance and
// the lower edge are the defaults.
[[nodiscard]] WaveImpulseResponseSettings makeWaveSettings (const Options& options);

// The files to write: the output path, or three paths with -direct,
// -early and -late added before the extension (split).
[[nodiscard]] std::vector<std::filesystem::path> outputPaths (const Options& options);

} // namespace spatial::cli
