#include "CliOptions.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/FdtdParallelSolver.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/Medium.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <sstream>

namespace spatial::cli
{

namespace
{
bool parseDouble (std::string_view text, double& value)
{
    if (text.empty())
        return false;
    const auto* first = text.data();
    const auto* last = text.data() + text.size();
    if (*first == '+')
        ++first;
#if defined(__cpp_lib_to_chars)
    const auto [end, error] = std::from_chars (first, last, value);
    return error == std::errc {} && end == last && std::isfinite (value);
#else
    // Apple's libc++ before LLVM 20 has no std::from_chars for double. strtod
    // reads the same decimal and exponent forms; the forms that from_chars
    // refuses and strtod would take (leading space, a second sign after the
    // '+', hexadecimal) are refused first. The program never changes the C
    // locale, so the decimal point is '.'.
    if (first == last || *first == '+' || std::isspace (static_cast<unsigned char> (*first)) != 0)
        return false;
    const std::string copy (first, last);
    if (copy.find_first_of ("xX") != std::string::npos)
        return false;
    errno = 0;
    char* end = nullptr;
    value = std::strtod (copy.c_str(), &end);
    return errno == 0 && end == copy.c_str() + copy.size() && std::isfinite (value);
#endif
}

template <typename Integer>
bool parseInteger (std::string_view text, Integer& value)
{
    if (text.empty())
        return false;
    const auto [end, error] = std::from_chars (text.data(), text.data() + text.size(), value);
    return error == std::errc {} && end == text.data() + text.size();
}

bool parseTriple (std::string_view text, std::array<double, 3>& values)
{
    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto comma = text.find (',');
        const auto last = i == 2;
        if (last != (comma == std::string_view::npos))
            return false;
        if (! parseDouble (text.substr (0, comma), values[i]))
            return false;
        if (! last)
            text.remove_prefix (comma + 1);
    }
    return true;
}

std::optional<std::size_t> faceOption (std::string_view name)
{
    constexpr std::array<std::string_view, faceCount> names { "--left", "--right", "--front", "--back", "--floor", "--ceiling" };
    for (std::size_t i = 0; i < names.size(); ++i)
        if (name == names[i])
            return i;
    return std::nullopt;
}
} // namespace

ParseResult parseArguments (std::span<const std::string_view> arguments)
{
    ParseResult result;
    auto& options = result.options;
    const auto fail = [&] (std::string message) {
        result.error = std::move (message);
        return result;
    };

    for (std::size_t i = 0; i < arguments.size(); ++i)
    {
        const auto name = arguments[i];
        if (name == "--help" || name == "-h")
        {
            options.help = true;
            continue;
        }
        if (name == "--list-materials")
        {
            options.listMaterials = true;
            continue;
        }
        if (name == "--mono")
        {
            options.mono = true;
            continue;
        }
        if (name == "--direct")
        {
            options.parts = OutputParts::withDirect;
            continue;
        }
        if (name == "--split")
        {
            options.parts = OutputParts::split;
            continue;
        }
        if (name == "--quiet")
        {
            options.quiet = true;
            continue;
        }
        if (name == "--wave-over-budget")
        {
            options.waveOverBudget = true;
            continue;
        }

        if (i + 1 >= arguments.size())
            return fail ("missing value after " + std::string (name));
        const auto value = arguments[++i];
        const auto badValue = [&] { return fail ("invalid value for " + std::string (name) + ": " + std::string (value)); };

        std::array<double, 3> triple {};
        double number = 0.0;
        if (name == "--room")
        {
            if (! parseTriple (value, triple))
                return badValue();
            options.room = { triple[0], triple[1], triple[2] };
        }
        else if (name == "--source" || name == "--listener")
        {
            if (! parseTriple (value, triple))
                return badValue();
            (name == "--source" ? options.source : options.listener) = Vec3 { triple[0], triple[1], triple[2] };
        }
        else if (name == "--material")
        {
            options.materials.fill (std::string (value));
        }
        else if (const auto face = faceOption (name))
        {
            options.materials[*face] = std::string (value);
        }
        else if (name == "--quality")
        {
            if (value == "draft")
                options.quality = SimulationQuality::draft;
            else if (value == "normal")
                options.quality = SimulationQuality::normal;
            else if (value == "high")
                options.quality = SimulationQuality::high;
            else if (value == "ultra")
                options.quality = SimulationQuality::ultra;
            else
                return badValue();
        }
        else if (name == "--playback")
        {
            if (value == "headphones")
                options.playback = PlaybackMode::headphones;
            else if (value == "speakers")
                options.playback = PlaybackMode::speakers;
            else
                return badValue();
        }
        else if (name == "--rays")
        {
            std::uint64_t rays = 0;
            if (! parseInteger (value, rays) || rays == 0)
                return badValue();
            options.rays = rays;
        }
        else if (name == "--max-reflections")
        {
            int reflections = 0;
            if (! parseInteger (value, reflections) || reflections < 0)
                return badValue();
            options.maxReflections = reflections;
        }
        else if (name == "--seed")
        {
            if (! parseInteger (value, options.seed))
                return badValue();
        }
        else if (name == "--ism-order")
        {
            if (! parseInteger (value, options.imageSourceOrder) || options.imageSourceOrder < ImageSourceSettings::minOrder
                || options.imageSourceOrder > ImageSourceSettings::maxOrderLimit)
                return badValue();
        }
        else if (name == "--threads")
        {
            if (! parseInteger (value, options.threads))
                return badValue();
        }
        else if (name == "--wave-threads")
        {
            if (! parseInteger (value, options.waveThreads) || options.waveThreads < 1
                || options.waveThreads > FdtdParallelSolver::maxThreadCount)
                return badValue();
        }
        else if (name == "--output" || name == "-o")
        {
            options.output = std::filesystem::path (std::string (value));
        }
        else if (name == "--report-json")
        {
            options.reportJson = std::filesystem::path (std::string (value));
        }
        else if (name == "--wave-ir")
        {
            options.waveIr = std::filesystem::path (std::string (value));
        }
        else if (name == "--crossover")
        {
            if (value == "auto")
                options.crossover = CrossoverOption {};
            else if (parseDouble (value, number) && number > 0.0)
                options.crossover = CrossoverOption { false, number };
            else
                return badValue();
        }
        else if (name == "--late-weight")
        {
            if (value == "amplitude")
                options.lateWeight = HybridLateWeight::amplitude;
            else if (value == "energy")
                options.lateWeight = HybridLateWeight::energy;
            else
                return badValue();
        }
        else if (parseDouble (value, number))
        {
            if (name == "--yaw")
                options.yawDegrees = number;
            else if (name == "--pitch")
                options.pitchDegrees = number;
            else if (name == "--temperature")
                options.temperatureC = number;
            else if (name == "--humidity")
                options.humidityPercent = number;
            else if (name == "--length")
                options.lengthSeconds = number;
            else if (name == "--rate")
                options.sampleRateHz = number;
            else if (name == "--separation")
                options.stereoSeparation = number;
            else if (name == "--receiver-radius")
                options.receiverRadiusM = number;
            else if (name == "--scattering")
            {
                if (number < 0.0 || number > 1.0)
                    return badValue();
                options.scattering = number;
            }
            else if (name == "--wave-max-frequency" || name == "--wave-points-per-wavelength")
            {
                // Further limits (the grid's) are the generator's: it
                // refuses what it cannot make. The sample rate's is checked
                // below, with a message.
                if (! (number > 0.0))
                    return badValue();
                if (name == "--wave-max-frequency")
                    options.waveMaximumFrequencyHz = number;
                else
                    options.wavePointsPerWavelength = number;
            }
            else
                return fail ("unknown option " + std::string (name));
        }
        else if (name == "--yaw" || name == "--pitch" || name == "--temperature" || name == "--humidity" || name == "--length"
                 || name == "--rate" || name == "--separation" || name == "--receiver-radius" || name == "--scattering"
                 || name == "--wave-max-frequency" || name == "--wave-points-per-wavelength")
        {
            return badValue();
        }
        else
        {
            return fail ("unknown option " + std::string (name));
        }
    }

    if (! options.help && ! options.listMaterials && options.output.empty())
        return fail ("--output is required");
    if (options.help || options.listMaterials)
        return result;
    if (options.lateWeight && ! options.crossover)
        return fail ("--late-weight needs --crossover");
    // Above half the rate the low-frequency IR would fold back
    // (hybrid-ir-design.md 3.2). With --crossover and no
    // --wave-max-frequency, 2 f_c is at most 1000 Hz, below half of the
    // lowest rate.
    if ((! options.waveIr.empty() || options.crossover)
        && ! spatial::waveBandFitsSampleRate (options.waveMaximumFrequencyHz.value_or (WaveImpulseResponseSettings::defaultMaximumFrequencyHz),
                                              options.sampleRateHz))
        return fail ("--wave-max-frequency must be at most half of the sample rate (--rate)");
    // The transition band must end within the flat band of the
    // low-frequency IR (hybrid-ir-design.md 6.3). Auto is checked with the
    // scene (chooseCrossover).
    if (options.crossover && ! options.crossover->automatic && options.waveMaximumFrequencyHz)
    {
        const auto crossoverHz = clampCrossoverFrequency (options.crossover->frequencyHz);
        if (! crossoverFitsWaveMaximum (crossoverHz, *options.waveMaximumFrequencyHz))
        {
            char text[160];
            std::snprintf (text, sizeof text, "--wave-max-frequency must be at least %.1f Hz for a crossover at %.1f Hz (1.782 times)",
                           minimumWaveMaximumFrequency (crossoverHz), crossoverHz);
            return fail (text);
        }
    }
    return result;
}

std::string usageText()
{
    return R"(Usage: spatial_cli --output FILE.wav [options]

Simulates a box room and writes its impulse response as a 32-bit float WAV
(docs/acoustic-model.md 5). Positions outside the allowed range are moved
into it (acoustic-model.md 1.1); the report shows the values used.

Room
  --room W,D,H             size in metres (default 10,8,4)
  --material ID            material of every face (default plasterboard)
  --left/--right/--front/--back/--floor/--ceiling ID
                           material of one face (x = 0, x = W, y = 0,
                           y = D, z = 0, z = H)
  --scattering S           scattering coefficient 0..1 of every face
                           (default: each material's own)
  --list-materials         print the material identifiers and exit
  --temperature C          air temperature (default 20)
  --humidity PERCENT       relative humidity (default 50)

Source and listener
  --source X,Y,Z           default (0.3 W, 0.35 D, min(1.5, H/2))
  --listener X,Y,Z         default (0.65 W, 0.6 D, same height)
  --yaw DEG --pitch DEG    listener orientation (default: facing the source)

Simulation
  --quality draft|normal|high|ultra   (default normal)
  --rays N --max-reflections N        override the quality preset
  --ism-order N            image source order 0..6 (default 3)
  --receiver-radius M      receiver sphere radius (default 0.3)
  --seed N                 random seed (default 0)
  --threads N              ray tracing threads (default: all)

Output
  --output FILE.wav        required
  --length SECONDS         IR length 0.1..10 (default 2)
  --rate HZ                sample rate (default 48000)
  --playback MODE          headphones (binaural with the HRTF, default) or
                           speakers (energy panning without time differences)
  --separation K           stereo separation 0..1 for speakers (default 0.8)
  --mono                   one channel instead of two
  --direct                 include the direct sound (default: early + late)
  --split                  three files: FILE-direct, FILE-early, FILE-late
  --quiet                  print nothing but errors
  --report-json FILE       also write the scene, the image sources and the
                           analysis as JSON (scripts/compare-pyroomacoustics.py)

Low frequencies (wave simulation, docs/wave-acoustics-design.md)
  --crossover auto|HZ      combine the IR above with the low-frequency IR of
                           the FDTD simulation below this crossover frequency
                           (docs/hybrid-ir-design.md): the output files, the
                           analysis and the JSON are then those of the hybrid
                           IR. auto: 2 times the Schroeder frequency of the
                           room; either way 80..500 Hz
  --late-weight amplitude|energy
                           weights of the late part at the crossover
                           (default energy: complementary in energy;
                           amplitude: complementary in amplitude, to
                           compare; docs/hybrid-ir-design.md 5.8)
  --wave-ir FILE.wav       also write the low-frequency IR of the FDTD
                           simulation (direct sound removed, as it is, not
                           combined; channels, length and rate as above).
                           It runs on --wave-threads threads; the work
                           grows with the room's volume times the 4th power
                           of the band's upper edge (docs/performance.md 18).
  --wave-max-frequency HZ  upper edge of its band (default 2 times the
                           crossover with --crossover, otherwise 400; at most
                           half of the sample rate; at least 1.782 times the
                           crossover)
  --wave-points-per-wavelength N
                           grid points per wavelength at that edge (default 8)
  --wave-threads N         threads of the FDTD simulation, 1..256 (default 1;
                           the result is the same on any number)
  --wave-over-budget       compute the low-frequency IR even when it needs
                           more than 3e10 cell updates (the budget;
                           docs/wave-acoustics-design.md 6.2). The memory
                           limit, 512 MiB, stays. Without it a request over
                           the budget stops with its estimate, except with
                           --crossover auto (and no --wave-max-frequency),
                           which lowers the crossover in 1/24 octave steps
                           down to 80 Hz to fit, and writes the geometric IR
                           alone when even 80 Hz does not fit
)";
}

SceneResult makeScene (const Options& options)
{
    SceneResult result;
    std::array<AcousticMaterial, faceCount> materials;
    for (std::size_t face = 0; face < faceCount; ++face)
    {
        const auto* material = findPresetMaterial (options.materials[face]);
        if (material == nullptr)
        {
            result.error = "unknown material " + options.materials[face] + " (see --list-materials)";
            return result;
        }
        materials[face] = options.scattering ? makeCustomMaterial (material->name, material->absorption, *options.scattering) : *material;
    }

    SimulationScene scene { RoomModel (options.room, materials), {}, {}, Medium (options.temperatureC, options.humidityPercent) };
    const auto& size = scene.room.dimensions();
    const auto height = std::min (1.5, 0.5 * size.heightM);
    scene.source.positionM = options.source.value_or (Vec3 { 0.3 * size.widthM, 0.35 * size.depthM, height });
    scene.listener.positionM = options.listener.value_or (Vec3 { 0.65 * size.widthM, 0.6 * size.depthM, height });

    const auto before = scene;
    scene = applyPositionConstraints (scene);
    result.positionsMoved = ! (before.source.positionM == scene.source.positionM && before.listener.positionM == scene.listener.positionM);

    if (options.yawDegrees)
    {
        scene.listener.orientation.yawDegrees = *options.yawDegrees;
    }
    else
    {
        // forward = (-sin yaw, cos yaw) in the horizontal plane.
        const auto towards = scene.source.positionM - scene.listener.positionM;
        scene.listener.orientation.yawDegrees = std::atan2 (-towards.x, towards.y) * 180.0 / std::numbers::pi;
    }
    scene.listener.orientation.pitchDegrees = options.pitchDegrees;
    result.scene = scene;
    return result;
}

RayTracingSettings makeRayTracingSettings (const Options& options, const SimulationScene& scene)
{
    RayTracingSettings settings;
    const auto preset = qualityPreset (options.quality);
    settings.rayCount = options.rays.value_or (preset.rayCount);
    settings.maxReflections = options.maxReflections.value_or (preset.maxReflections);
    settings.imageSourceOrder = options.imageSourceOrder;
    settings.receiverRadiusM = options.receiverRadiusM;
    settings.stereoSeparation = options.stereoSeparation;
    settings.seed = options.seed;
    settings.timeFrame = wetTimeFrame (scene, options.lengthSeconds);
    return settings;
}

std::optional<CrossoverChoice> chooseCrossover (const Options& options, const SimulationScene& scene)
{
    if (! options.crossover)
        return std::nullopt;
    CrossoverChoice choice;
    if (options.crossover->automatic)
    {
        choice.estimate = estimateCrossoverFrequency (scene.room, scene.medium);
        choice.crossoverHz = choice.estimate->crossoverHz;
        // With --wave-max-frequency, f_max does not follow f_c: lowering
        // f_c would not lower the work, and the budget is checked as for
        // Manual.
        if (! options.waveMaximumFrequencyHz)
        {
            choice.budget = fitCrossoverToBudget (scene, makeWaveSettings (options, choice.crossoverHz), choice.crossoverHz);
            choice.crossoverHz = choice.budget->crossoverHz;
        }
    }
    else
    {
        choice.crossoverHz = clampCrossoverFrequency (options.crossover->frequencyHz);
        choice.clamped = choice.crossoverHz != options.crossover->frequencyHz;
    }
    return choice;
}

WaveImpulseResponseSettings makeWaveSettings (const Options& options, std::optional<double> crossoverHz)
{
    WaveImpulseResponseSettings settings;
    settings.maximumFrequencyHz = options.waveMaximumFrequencyHz.value_or (
        crossoverHz ? defaultWaveMaximumFrequency (*crossoverHz) : WaveImpulseResponseSettings::defaultMaximumFrequencyHz);
    settings.pointsPerWavelength = options.wavePointsPerWavelength;
    settings.sampleRateHz = options.sampleRateHz;
    settings.lengthSeconds = options.lengthSeconds;
    settings.threadCount = options.waveThreads;
    if (options.waveOverBudget)
        settings.budget.maxCellUpdates = WaveFieldBudget::unlimited().maxCellUpdates;
    return settings;
}

std::vector<std::filesystem::path> outputPaths (const Options& options)
{
    if (options.parts != OutputParts::split)
        return { options.output };

    std::vector<std::filesystem::path> paths;
    for (const auto* part : { "-direct", "-early", "-late" })
    {
        auto path = options.output;
        path.replace_filename (options.output.stem().string() + part + options.output.extension().string());
        paths.push_back (path);
    }
    return paths;
}

} // namespace spatial::cli
