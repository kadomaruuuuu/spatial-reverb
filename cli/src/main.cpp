// spatial_cli: simulates a box room and writes its impulse response as WAV
// (docs/architecture.md 3.1, development-plan.md Step 5). The ray tracing
// groups run on std::thread workers; core itself creates no threads. For the
// headphone playback it prepares the embedded HRTF (spatial_hrtf_data) at the
// IR's sample rate.

#include "CliOptions.h"
#include "ReportJson.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/AcousticMaterial.h>
#include <spatial/CrossoverFrequencyEstimator.h>
#include <spatial/HybridIrCombiner.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RiecKemar080.h>
#include <spatial/Version.h>
#include <spatial/WavWriter.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using spatial::IrChannel;

double secondsSince (std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
}

std::string optionalSeconds (const std::optional<double>& value)
{
    char text[32];
    if (! value)
        return "     -";
    std::snprintf (text, sizeof text, "%6.3f", *value);
    return text;
}

std::string optionalDb (const std::optional<double>& value)
{
    char text[32];
    if (! value)
        return "     -";
    std::snprintf (text, sizeof text, "%6.1f", *value);
    return text;
}

spatial::RayTracingResult traceInParallel (const spatial::RayTracer& tracer, unsigned threadCount)
{
    spatial::RayGroupAccumulator accumulator (tracer);
    std::mutex mutex;
    std::atomic<std::size_t> nextGroup { 0 };

    const auto work = [&] {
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

    std::vector<std::thread> workers;
    for (unsigned i = 1; i < threadCount; ++i)
        workers.emplace_back (work);
    work();
    for (auto& worker : workers)
        worker.join();
    return accumulator.take();
}

void printReport (const spatial::SimulationScene& scene, const spatial::cli::Options& options, const spatial::RayTracer& tracer,
                  const spatial::RayTracingResult& traced, const spatial::ImpulseResponse& response, double traceSeconds, double generateSeconds,
                  double hrtfSeconds, unsigned threads, bool positionsMoved)
{
    const auto& size = scene.room.dimensions();
    const auto& settings = tracer.settings();
    std::printf ("spatial_cli %s\n", std::string (spatial::libraryVersionString()).c_str());
    std::printf ("room        %.2f x %.2f x %.2f m (V %.1f m3, S %.1f m2)\n", size.widthM, size.depthM, size.heightM, scene.room.volume(), scene.room.surfaceArea());
    std::printf ("materials   left %s, right %s, front %s, back %s, floor %s, ceiling %s\n", options.materials[0].c_str(), options.materials[1].c_str(),
                 options.materials[2].c_str(), options.materials[3].c_str(), options.materials[4].c_str(), options.materials[5].c_str());
    if (options.scattering)
        std::printf ("            scattering %.2f on every face (instead of the materials' own)\n", *options.scattering);
    std::printf ("source      (%.3f, %.3f, %.3f) m\n", scene.source.positionM.x, scene.source.positionM.y, scene.source.positionM.z);
    std::printf ("listener    (%.3f, %.3f, %.3f) m, yaw %.1f deg, pitch %.1f deg%s\n", scene.listener.positionM.x, scene.listener.positionM.y,
                 scene.listener.positionM.z, scene.listener.orientation.yawDegrees, scene.listener.orientation.pitchDegrees,
                 positionsMoved ? " (positions moved into the allowed range)" : "");
    std::printf ("air         %.1f C, %.0f %% RH, c = %.2f m/s\n", scene.medium.temperatureC(), scene.medium.relativeHumidityPercent(), scene.medium.speedOfSound());
    std::printf ("IR          %.3f s at %.0f Hz, origin %.4f s (direct sound), N_ism %d\n", response.timeFrame.lengthSeconds,
                 response.sampleRateHz, response.timeFrame.originSeconds, settings.imageSourceOrder);
    if (options.playback == spatial::PlaybackMode::headphones)
        std::printf ("playback    headphones: HRTF of the %s, prepared in %.3f s\n", std::string (spatial::hrtfdata::riecKemar080Description).c_str(), hrtfSeconds);
    else
        std::printf ("playback    speakers: energy panning, separation %.2f\n", settings.stereoSeparation);
    std::printf ("rays        %llu rays, max %d reflections, seed %llu, receiver radius %.3f m, %u threads, %.3f s\n",
                 static_cast<unsigned long long> (settings.rayCount), settings.maxReflections, static_cast<unsigned long long> (settings.seed),
                 tracer.receiverRadiusM(), threads, traceSeconds);

    const auto& statistics = traced.statistics;
    const auto band = 3; // 1 kHz
    const auto started = static_cast<double> (statistics.rays) / static_cast<double> (settings.rayCount);
    std::printf ("            reflections %llu; at 1 kHz: absorbed %.2f %%, ended at L_max %.2f %%, below threshold %.4f %%, at max reflections %.4f %%, lost %llu rays\n",
                 static_cast<unsigned long long> (statistics.reflections), 100.0 * statistics.absorbed[band] / started,
                 100.0 * statistics.endedAtMaxPath[band] / started, 100.0 * statistics.endedBelowThreshold[band] / started,
                 100.0 * statistics.endedAtMaxReflections[band] / started, static_cast<unsigned long long> (statistics.raysLost));

    const auto& late = response.lateStatistics;
    double unrepresented = 0.0;
    double histogram = 0.0;
    for (std::size_t b = 0; b < spatial::simulationBandCount; ++b)
    {
        unrepresented += late.unrepresentedEnergy[0][b];
        histogram += late.histogramEnergy[0][b];
    }
    std::printf ("IR build    %.3f s; late carrier %zu pulses, dense from %.3f s; histogram energy without pulses %.3f %%\n", generateSeconds,
                 late.pulseCount[0], late.denseFromSeconds, histogram > 0.0 ? 100.0 * unrepresented / histogram : 0.0);

    const auto analysis = spatial::analyzeImpulseResponse (response, IrChannel::mono);
    const auto sabine = spatial::sabineReverberationTimeSeconds (scene.room, scene.medium);
    const auto eyring = spatial::eyringReverberationTimeSeconds (scene.room, scene.medium);
    std::printf ("analysis    first reflection %s s, C80 %s dB, D/R %s dB (mono, octave bands; - = not measurable)\n",
                 optionalSeconds (analysis.firstReflectionSeconds).c_str(), optionalDb (analysis.c80Db).c_str(),
                 optionalDb (analysis.directToReverberantDb).c_str());
    std::printf ("   band Hz    T30 s    T20 s    EDT s  range dB  C80 dB  D/R dB  Sabine s  Eyring s\n");
    for (std::size_t b = 0; b < spatial::simulationBandCount; ++b)
    {
        const auto& decay = analysis.decay.bands[b];
        std::printf ("%8.0f   %s   %s   %s   %6.1f   %s  %s    %6.3f    %6.3f\n", spatial::nominalBandFrequenciesHz[b],
                     optionalSeconds (decay.t30Seconds).c_str(), optionalSeconds (decay.t20Seconds).c_str(),
                     optionalSeconds (decay.edtSeconds).c_str(), decay.decayRangeDb, optionalDb (decay.c80Db).c_str(),
                     optionalDb (analysis.directToReverberantBandsDb[b]).c_str(), sabine[b], eyring[b]);
    }
}

const char* hybridStatusText (spatial::HybridIrStatus status)
{
    switch (status)
    {
        case spatial::HybridIrStatus::combined: return "combined";
        case spatial::HybridIrStatus::geometricNotAccepted: return "the geometric IR was not made";
        case spatial::HybridIrStatus::waveNotAccepted: return "the low-frequency IR was not made";
        case spatial::HybridIrStatus::sampleRateMismatch: return "the two IRs have different sample rates";
        case spatial::HybridIrStatus::timeFrameMismatch: return "the two IRs have different time frames";
        case spatial::HybridIrStatus::crossoverOutOfRange: return "the crossover frequency is outside 80..500 Hz";
        case spatial::HybridIrStatus::crossoverAboveWaveBand:
            return "the transition band reaches above the flat band of the low-frequency IR (raise --wave-max-frequency)";
        case spatial::HybridIrStatus::tooLong: return "the IR is too long for the FFT";
    }
    return "unknown";
}

const char* budgetCheckText (spatial::WaveFieldBudgetCheck check)
{
    switch (check)
    {
        case spatial::WaveFieldBudgetCheck::withinBudget: return "within the budget";
        case spatial::WaveFieldBudgetCheck::overMemory: return "over the memory limit";
        case spatial::WaveFieldBudgetCheck::overCellUpdates: return "over the limit of cell updates";
    }
    return "unknown";
}

constexpr double bytesPerMiB = 1024.0 * 1024.0;

// The estimate against its limits, on one line (no newline).
void printEstimate (std::FILE* stream, const spatial::WaveFieldEstimate& estimate, const spatial::WaveFieldBudget& budget)
{
    if (budget.maxCellUpdates == spatial::WaveFieldBudget::unlimited().maxCellUpdates)
        std::fprintf (stream, "%.3g cell updates (no limit: --wave-over-budget)", static_cast<double> (estimate.cellUpdates));
    else
        std::fprintf (stream, "%.3g cell updates (limit %.3g)", static_cast<double> (estimate.cellUpdates), static_cast<double> (budget.maxCellUpdates));
    std::fprintf (stream, ", %.1f MiB of memory (limit %.0f MiB)", static_cast<double> (estimate.memoryBytes) / bytesPerMiB,
                  static_cast<double> (budget.maxMemoryBytes) / bytesPerMiB);
}

// Why Auto made no hybrid IR (no newline).
std::string noCrossoverText (double requestedHz)
{
    char text[160];
    if (requestedHz > spatial::CrossoverSettings::minFrequencyHz)
        std::snprintf (text, sizeof text, "no crossover from %.1f Hz down to 80 Hz fits the budget of the low-frequency IR", requestedHz);
    else
        std::snprintf (text, sizeof text, "the crossover of 80 Hz, the lowest, does not fit the budget of the low-frequency IR");
    return text;
}

void printBudgetLowering (const spatial::cli::CrossoverChoice& choice)
{
    if (! choice.budget || choice.budget->loweredSteps == 0)
        return;
    const auto& budget = *choice.budget;
    std::printf ("            lowered from %.1f Hz in %zu steps of 1/24 octave: at %.1f Hz the low-frequency IR was %s\n", budget.requestedHz,
                 budget.loweredSteps, budget.requestedHz,
                 budget.requestedCheck ? budgetCheckText (*budget.requestedCheck) : "not possible (no grid could be made)");
}

void printHybridReport (const spatial::cli::CrossoverChoice& choice, const spatial::HybridImpulseResponse& hybrid, double seconds)
{
    if (choice.estimate)
        std::printf ("hybrid      crossover %.1f Hz (auto: %.1f x Schroeder frequency %.1f Hz, from T60 %.3f s (Eyring, mean of 125 and 250 Hz) "
                     "and V %.1f m3; held within 80..500 Hz)\n",
                     choice.crossoverHz, choice.estimate->multiplier, choice.estimate->schroederFrequencyHz, choice.estimate->reverberationTimeSeconds,
                     choice.estimate->volumeM3);
    else
        std::printf ("hybrid      crossover %.1f Hz (manual%s)\n", choice.crossoverHz, choice.clamped ? ", held within 80..500 Hz" : "");
    printBudgetLowering (choice);
    std::printf ("            transition band %.1f .. %.1f Hz, weight half length %.2f ms, combined in %.3f s\n", hybrid.transitionLowerHz,
                 hybrid.transitionUpperHz, 1e3 * static_cast<double> (hybrid.weightHalfLengthSamples) / hybrid.response.sampleRateHz, seconds);
    const auto* lateDefault = hybrid.lateWeight == spatial::defaultHybridLateWeight ? "the default" : "to compare";
    if (hybrid.lateWeight == spatial::HybridLateWeight::energy)
        std::printf ("            late part complementary in energy (%s; weight half length %.2f ms)\n", lateDefault,
                     1e3 * static_cast<double> (hybrid.lateWeightHalfLengthSamples) / hybrid.response.sampleRateHz);
    else
        std::printf ("            late part complementary in amplitude (%s)\n", lateDefault);
    const char* names[] = { "mono", "left", "right" };
    for (std::size_t c = 0; c < spatial::irChannelCount; ++c)
    {
        if (hybrid.lowEnergy[c] <= 0.0)
            continue;
        const auto& cut = hybrid.cutBeforeOrigin[c];
        const auto& end = hybrid.endLoss[c];
        std::printf ("            %-5s energy cut before time 0 %.3g %% (early %.3g %%, late %.3g %%), lost at the end %.3g %% (early %.3g %%, late %.3g %%)\n",
                     names[c], 100.0 * cut.sum, 100.0 * cut.early, 100.0 * cut.late, 100.0 * end.sum, 100.0 * end.early, 100.0 * end.late);
    }
    std::printf ("            (relative to the energy of the low band from time 0; the analysis above is that of the hybrid IR)\n");
    std::printf ("            largest cut %.3g %%%s\n", 100.0 * spatial::largestCutBeforeOrigin (hybrid),
                 spatial::hybridCutIsMarked (hybrid) ? ": MARKED, above the provisional mark of 1 % (not a limit of audibility)"
                                                     : " (mark above 1 %, a provisional guide)");
}

void printWaveReport (const spatial::cli::Options& options, const spatial::WaveImpulseResponse& wave, double seconds,
                      const spatial::WaveFieldEstimate& estimate, const spatial::WaveFieldBudget& budget)
{
    const auto& grid = wave.grid;
    const auto& reference = wave.referenceGrid;
    std::printf ("wave IR     band %.1f Hz (high-pass, -3 dB) .. %.1f Hz flat .. %.1f Hz, %.1f points per wavelength at the top, built in %.3f s (%zu thread%s)\n",
                 wave.band.lowerHz, wave.band.flatUpperHz, wave.band.upperHz, options.wavePointsPerWavelength, seconds, options.waveThreads,
                 options.waveThreads == 1 ? "" : "s");
    std::printf ("            grid %zu x %zu x %zu cells of %.4f x %.4f x %.4f m (%zu cells, %.2f MB), internal rate %.1f Hz\n", grid.cellCounts[0],
                 grid.cellCounts[1], grid.cellCounts[2], grid.spacingM[0], grid.spacingM[1], grid.spacingM[2], grid.cellCount,
                 static_cast<double> (grid.memoryBytes) / 1e6, wave.internalSampleRateHz);
    std::printf ("            free-field reference %zu x %zu x %zu cells (%zu cells, %.2f MB), %.4f s (tail %.4f s), top of the excitation %.1f Hz\n",
                 reference.cellCounts[0], reference.cellCounts[1], reference.cellCounts[2], reference.cellCount,
                 static_cast<double> (reference.memoryBytes) / 1e6, wave.referenceSeconds, wave.referenceTailSeconds, wave.excitationTopFrequencyHz);
    std::printf ("            estimate before the run: ");
    printEstimate (stdout, estimate, budget);
    std::printf ("\n");
    double largestBandError = 0.0;
    bool withinTolerance = true;
    for (const auto& wall : wave.walls)
    {
        largestBandError = std::max (largestBandError, wall.fit.maxBandError);
        withinTolerance = withinTolerance && wall.fit.withinTolerance;
    }
    std::printf ("            walls fitted to the materials: largest error at the octave centres %.2f %%%s\n", 100.0 * largestBandError,
                 withinTolerance ? "" : " (beyond the tolerance of 10 % on some face)");
    std::printf ("            receivers  mono (%.3f, %.3f, %.3f), left (%.3f, %.3f, %.3f)%s, right (%.3f, %.3f, %.3f)%s m\n",
                 wave.receivers[0].positionM.x, wave.receivers[0].positionM.y, wave.receivers[0].positionM.z, wave.receivers[1].positionM.x,
                 wave.receivers[1].positionM.y, wave.receivers[1].positionM.z, wave.receivers[1].clamped ? " (kept 0.1 m from the walls)" : "",
                 wave.receivers[2].positionM.x, wave.receivers[2].positionM.y, wave.receivers[2].positionM.z,
                 wave.receivers[2].clamped ? " (kept 0.1 m from the walls)" : "");
    std::printf ("            energy cut before time 0: mono %.2f %%, left %.2f %%, right %.2f %%; tail %.1f dB below the strongest 50 ms%s\n",
                 100.0 * wave.cutBeforeOriginRatio[0], 100.0 * wave.cutBeforeOriginRatio[1], 100.0 * wave.cutBeforeOriginRatio[2], -wave.tailDecayDb,
                 wave.lengthTooShort ? " (the IR is too short: it has not decayed by 60 dB)" : "");
}
} // namespace

int main (int argc, char** argv)
{
    std::vector<std::string_view> arguments;
    for (int i = 1; i < argc; ++i)
        arguments.emplace_back (argv[i]);

    const auto parsed = spatial::cli::parseArguments (arguments);
    if (! parsed.error.empty())
    {
        std::fprintf (stderr, "spatial_cli: %s\nRun spatial_cli --help for the options.\n", parsed.error.c_str());
        return 2;
    }
    const auto& options = parsed.options;
    if (options.help)
    {
        std::fputs (spatial::cli::usageText().c_str(), stdout);
        return 0;
    }
    if (options.listMaterials)
    {
        for (const auto& material : spatial::presetMaterials())
            std::printf ("%-16s %s\n", material.id.c_str(), material.name.c_str());
        return 0;
    }

    const auto built = spatial::cli::makeScene (options);
    if (! built.scene)
    {
        std::fprintf (stderr, "spatial_cli: %s\n", built.error.c_str());
        return 2;
    }
    const auto& scene = *built.scene;

    const spatial::RayTracer tracer (scene, spatial::cli::makeRayTracingSettings (options, scene));
    if (! tracer.accepted())
    {
        std::fprintf (stderr, "spatial_cli: the scene does not satisfy the position constraints\n");
        return 1;
    }

    auto threads = options.threads != 0 ? options.threads : std::max (1u, std::thread::hardware_concurrency());
    threads = std::min<unsigned> (threads, static_cast<unsigned> (spatial::RayTracingSettings::groupCount));

    const auto traceStart = std::chrono::steady_clock::now();
    const auto traced = traceInParallel (tracer, threads);
    const auto traceSeconds = secondsSince (traceStart);

    spatial::ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = options.sampleRateHz;
    irSettings.playback = options.playback;
    double hrtfSeconds = 0.0;
    if (options.playback == spatial::PlaybackMode::headphones)
    {
        const auto hrtfStart = std::chrono::steady_clock::now();
        auto hrtf = spatial::prepareBinauralHrtf (spatial::hrtfdata::riecKemar080(), spatial::clampSampleRate (options.sampleRateHz));
        hrtfSeconds = secondsSince (hrtfStart);
        if (! hrtf)
        {
            std::fprintf (stderr, "spatial_cli: the embedded HRTF could not be prepared\n");
            return 1;
        }
        irSettings.hrtf = std::make_shared<const spatial::BinauralHrtf> (std::move (*hrtf));
    }
    const auto generateStart = std::chrono::steady_clock::now();
    const auto geometric = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, irSettings);
    const auto generateSeconds = secondsSince (generateStart);
    if (! geometric.accepted)
    {
        std::fprintf (stderr, "spatial_cli: the IR could not be generated\n");
        return 1;
    }

    // The low-frequency IR (--wave-ir or --crossover) and the hybrid IR
    // (--crossover), before anything is written.
    const auto crossover = spatial::cli::chooseCrossover (options, scene);
    if (crossover && options.waveMaximumFrequencyHz && ! spatial::crossoverFitsWaveMaximum (crossover->crossoverHz, *options.waveMaximumFrequencyHz))
    {
        std::fprintf (stderr, "spatial_cli: --wave-max-frequency must be at least %.1f Hz for the crossover at %.1f Hz (1.782 times)\n",
                      spatial::minimumWaveMaximumFrequency (crossover->crossoverHz), crossover->crossoverHz);
        return 2;
    }
    // Auto that found no crossover within the budget writes the geometric
    // IR alone (wave-acoustics-design.md 6.2).
    const auto combine = crossover && crossover->combines();
    if (crossover && ! combine)
        std::fprintf (stderr, "spatial_cli: %s; writing the geometric IR alone\n", noCrossoverText (crossover->budget->requestedHz).c_str());
    std::optional<spatial::WaveImpulseResponse> wave;
    std::optional<spatial::WaveFieldEstimate> waveEstimate;
    spatial::WaveImpulseResponseSettings waveSettings;
    double waveSeconds = 0.0;
    if (! options.waveIr.empty() || combine)
    {
        waveSettings = spatial::cli::makeWaveSettings (options, crossover ? std::optional<double> (crossover->crossoverHz) : std::nullopt);
        // The budget, before anything is computed (LF-Step 5b). A request
        // the generator would refuse for other reasons is reported below.
        if (const auto request = spatial::makeWaveFieldRequest (scene, waveSettings))
            waveEstimate = spatial::estimateWaveField (*request);
        if (waveEstimate && waveEstimate->budgetCheck != spatial::WaveFieldBudgetCheck::withinBudget)
        {
            std::fprintf (stderr, "spatial_cli: the low-frequency IR at %.1f Hz is %s: ", waveSettings.maximumFrequencyHz,
                          budgetCheckText (waveEstimate->budgetCheck));
            printEstimate (stderr, *waveEstimate, waveSettings.budget);
            std::fprintf (stderr, "; grid %zu cells for %zu steps, free-field reference %zu cells for %zu steps.\n", waveEstimate->grid.cellCount,
                          waveEstimate->steps, waveEstimate->referenceGrid.cellCount, waveEstimate->referenceSteps);
            if (waveEstimate->budgetCheck == spatial::WaveFieldBudgetCheck::overCellUpdates)
                std::fprintf (stderr, "spatial_cli: lower --crossover, --wave-max-frequency or --length, or add --wave-over-budget to compute it anyway\n");
            else
                std::fprintf (stderr, "spatial_cli: lower --crossover, --wave-max-frequency, --wave-points-per-wavelength or --length "
                                      "(--wave-over-budget does not lift the memory limit)\n");
            return 2;
        }
        const auto waveStart = std::chrono::steady_clock::now();
        wave = spatial::generateWaveImpulseResponse (scene, waveSettings);
        waveSeconds = secondsSince (waveStart);
        if (! wave->accepted)
        {
            std::fprintf (stderr, "spatial_cli: the low-frequency IR could not be made (check --wave-max-frequency and "
                                  "--wave-points-per-wavelength, and the memory the grid needs)\n");
            return 1;
        }
    }
    std::optional<spatial::HybridImpulseResponse> hybrid;
    double hybridSeconds = 0.0;
    if (combine)
    {
        const auto hybridStart = std::chrono::steady_clock::now();
        hybrid = spatial::combineHybridImpulseResponse (geometric, *wave, crossover->crossoverHz,
                                                        options.lateWeight.value_or (spatial::defaultHybridLateWeight));
        hybridSeconds = secondsSince (hybridStart);
        if (! hybrid->accepted())
        {
            std::fprintf (stderr, "spatial_cli: the hybrid IR could not be made: %s\n", hybridStatusText (hybrid->status));
            return 1;
        }
    }
    const auto& response = hybrid ? hybrid->response : geometric;

    std::vector<IrChannel> channels;
    if (options.mono)
        channels = { IrChannel::mono };
    else
        channels = { IrChannel::left, IrChannel::right };

    const auto paths = spatial::cli::outputPaths (options);
    for (std::size_t file = 0; file < paths.size(); ++file)
    {
        std::vector<std::vector<float>> waveforms;
        for (const auto channel : channels)
        {
            if (options.parts == spatial::cli::OutputParts::split)
                waveforms.push_back (spatial::combineParts (response, channel, file == 0, file == 1, file == 2));
            else
                waveforms.push_back (spatial::combineParts (response, channel, options.parts == spatial::cli::OutputParts::withDirect));
        }
        std::vector<std::span<const float>> spans (waveforms.begin(), waveforms.end());
        if (! spatial::writeWavFloat32 (paths[file], spans, response.sampleRateHz))
        {
            std::fprintf (stderr, "spatial_cli: could not write %s\n", paths[file].string().c_str());
            return 1;
        }
        if (! options.quiet)
            std::printf ("wrote       %s\n", paths[file].string().c_str());
    }

    if (! options.reportJson.empty())
    {
        const auto text = spatial::cli::reportJson (scene, tracer.settings(), tracer.receiverRadiusM(), response);
        std::ofstream file (options.reportJson, std::ios::binary);
        file.write (text.data(), static_cast<std::streamsize> (text.size()));
        file.close();
        if (! file)
        {
            std::fprintf (stderr, "spatial_cli: could not write %s\n", options.reportJson.string().c_str());
            return 1;
        }
        if (! options.quiet)
            std::printf ("wrote       %s\n", options.reportJson.string().c_str());
    }

    if (! options.waveIr.empty())
    {
        std::vector<std::span<const float>> spans;
        for (const auto channel : channels)
            spans.emplace_back (wave->channels[spatial::channelIndex (channel)]);
        if (! spatial::writeWavFloat32 (options.waveIr, spans, wave->sampleRateHz))
        {
            std::fprintf (stderr, "spatial_cli: could not write %s\n", options.waveIr.string().c_str());
            return 1;
        }
        if (! options.quiet)
            std::printf ("wrote       %s\n", options.waveIr.string().c_str());
    }

    if (! options.quiet)
    {
        printReport (scene, options, tracer, traced, response, traceSeconds, generateSeconds, hrtfSeconds, threads, built.positionsMoved);
        if (wave && waveEstimate)
            printWaveReport (options, *wave, waveSeconds, *waveEstimate, waveSettings.budget);
        if (hybrid)
            printHybridReport (*crossover, *hybrid, hybridSeconds);
        if (crossover && ! combine)
        {
            std::printf ("hybrid      not made: %s; the output is the geometric IR alone\n", noCrossoverText (crossover->budget->requestedHz).c_str());
            if (crossover->budget->estimate)
            {
                std::printf ("            at 80 Hz: %s, ", budgetCheckText (crossover->budget->estimate->budgetCheck));
                printEstimate (stdout, *crossover->budget->estimate, spatial::cli::makeWaveSettings (options).budget);
                std::printf ("\n");
            }
        }
    }
    return 0;
}
