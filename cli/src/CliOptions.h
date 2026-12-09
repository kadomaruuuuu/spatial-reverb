#pragma once

#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/Orientation.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/RoomModel.h>
#include <spatial/SimulationScene.h>
#include <spatial/Vec3.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/HybridIrCombiner.h>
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
// --crossover (LF-Step 4): Auto, f_c from the room
// (estimateCrossoverFrequency), or Manual, a frequency that is clamped into
// [80, 500] Hz when it is used (chooseCrossover).
struct CrossoverOption
{
    bool automatic = true;
    double frequencyHz = 0.0;
};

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
    // Set: the main output (every file of --split), the report's analysis
    // and the JSON are those of the hybrid IR of the geometric IR and the
    // low-frequency IR (HybridIrCombiner.h, LF-Step 4).
    std::optional<CrossoverOption> crossover;
    // --late-weight amplitude|energy: the weights of the late part of the
    // hybrid IR (HybridLateWeight; unset: defaultHybridLateWeight, energy).
    // Needs --crossover.
    std::optional<HybridLateWeight> lateWeight;
    // Not empty: the low-frequency IR of the wave simulation
    // (WaveImpulseResponseGenerator.h, LF-Step 3) is also written to this
    // file, with the channels (--mono), the length and the sample rate of
    // the main output, as it is (not combined).
    std::filesystem::path waveIr;
    // Unset: 2 f_c with --crossover (defaultWaveMaximumFrequency), otherwise
    // WaveImpulseResponseSettings::defaultMaximumFrequencyHz (400 Hz).
    std::optional<double> waveMaximumFrequencyHz;
    double wavePointsPerWavelength = WaveFieldRequest::defaultPointsPerWavelength;
    // --wave-over-budget: compute a wave simulation over the limit of cell
    // updates (WaveFieldBudget::maxCellUpdates); the memory limit stays
    // (LF-Step 5b). Auto then lowers the crossover for the memory only.
    bool waveOverBudget = false;
    // --wave-threads: threads of the wave simulation
    // (WaveImpulseResponseSettings::threadCount). The result is the same, bit
    // for bit, on any number (LF-Step 5); only the time changes.
    std::size_t waveThreads = 1;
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

// f_c of --crossover for the scene. Empty without --crossover.
struct CrossoverChoice
{
    double crossoverHz = CrossoverSettings::minFrequencyHz;
    // Auto: what f_c was estimated from.
    std::optional<CrossoverEstimate> estimate;
    // Auto without --wave-max-frequency: the estimate fitted to the budget
    // of makeWaveSettings (fitCrossoverToBudget, LF-Step 5b); crossoverHz
    // is its crossoverHz. When budget->fits is false, no low-frequency IR
    // is made for the crossover and the output is the geometric IR.
    std::optional<CrossoverBudgetChoice> budget;
    // Manual: the frequency given was outside [80, 500] Hz.
    bool clamped = false;

    // False when Auto found nothing within the budget.
    [[nodiscard]] bool combines() const noexcept { return ! budget || budget->fits; }
};
[[nodiscard]] std::optional<CrossoverChoice> chooseCrossover (const Options& options, const SimulationScene& scene);

// The settings of the low-frequency IR of the options: --wave-max-frequency
// (unset: 2 crossoverHz when it is given, otherwise 400 Hz),
// --wave-points-per-wavelength, --rate and --length; the ear distance and
// the lower edge are the defaults. The budget is the default one; with
// --wave-over-budget, without the limit of cell updates.
[[nodiscard]] WaveImpulseResponseSettings makeWaveSettings (const Options& options, std::optional<double> crossoverHz = std::nullopt);

// The files to write: the output path, or three paths with -direct,
// -early and -late added before the extension (split).
[[nodiscard]] std::vector<std::filesystem::path> outputPaths (const Options& options);

} // namespace spatial::cli
