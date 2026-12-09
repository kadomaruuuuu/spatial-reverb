// Measurements of the plug-in's audio processing (docs/performance.md 11)
// and of its editor (12). Not run by ctest. Run by hand in the release
// preset, for example:
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][convolution]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][processor]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][analysis]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][drag]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][roomview]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][presets]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][state]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][wave]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][wave-display]"
//   build/release/tests/spatial_plugin_bench_artefacts/Release/spatial_plugin_bench "[report][wave-slices]"

#include "AnalysisPanel.h"
#include "DisplayAnalysis.h"
#include "DisplayPaths.h"
#include "EditorTheme.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PresetManager.h"
#include "RayTracingPool.h"
#include "RoomViewport.h"
#include "SpaceState.h"
#include "WaveDisplay.h"
#include "WavePanel.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/WaveAcousticsEngine.h>
#include <spatial/WaveImpulseResponseGenerator.h>

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <malloc.h>
#include <sched.h>
#include <sys/resource.h>

namespace
{

using juce::dsp::Convolution;
using Clock = std::chrono::steady_clock;

juce::AudioBuffer<float> makeImpulseResponse (int numChannels, int lengthSamples, std::uint32_t seed)
{
    juce::AudioBuffer<float> ir (numChannels, lengthSamples);
    std::mt19937 random (seed);
    std::normal_distribution<float> noise (0.0f, 1.0f);
    const auto decayPerSample = std::exp (-6.9 / static_cast<double> (lengthSamples));

    for (int channel = 0; channel < numChannels; ++channel)
    {
        auto envelope = 1.0;
        for (int sample = 0; sample < lengthSamples; ++sample)
        {
            ir.setSample (channel, sample, static_cast<float> (envelope) * noise (random));
            envelope *= decayPerSample;
        }
    }

    return ir;
}

std::unique_ptr<Convolution> makePreparedConvolution (const juce::AudioBuffer<float>& ir,
                                                      double sampleRateHz,
                                                      int maximumBlockSize,
                                                      int headSizeSamples)
{
    auto convolution = std::make_unique<Convolution> (Convolution::NonUniform { headSizeSamples });
    const juce::dsp::ProcessSpec spec { sampleRateHz,
                                        static_cast<juce::uint32> (maximumBlockSize),
                                        static_cast<juce::uint32> (ir.getNumChannels()) };
    convolution->prepare (spec);
    auto copy = ir;
    convolution->loadImpulseResponse (std::move (copy), sampleRateHz, Convolution::Stereo::yes, Convolution::Trim::no, Convolution::Normalise::no);
    convolution->prepare (spec);
    return convolution;
}

struct Distribution
{
    double meanUs = 0.0, p50Us = 0.0, p99Us = 0.0, p999Us = 0.0, maxUs = 0.0;
};

Distribution summarise (std::vector<double> timesUs)
{
    std::sort (timesUs.begin(), timesUs.end());
    const auto at = [&] (double fraction) {
        const auto index = static_cast<std::size_t> (fraction * static_cast<double> (timesUs.size() - 1));
        return timesUs[index];
    };

    Distribution result;
    for (const auto t : timesUs)
        result.meanUs += t;
    result.meanUs /= static_cast<double> (timesUs.size());
    result.p50Us = at (0.5);
    result.p99Us = at (0.99);
    result.p999Us = at (0.999);
    result.maxUs = timesUs.back();
    return result;
}

} // namespace

// The time of one process() call of a stereo juce::dsp::Convolution with a
// non-uniform partition, for the head sizes that docs/dsp-design.md 3.1
// considers. The tail engine computes all of its partitions once every
// head-size samples, inside one call: the maximum shows that peak.
TEST_CASE ("Convolution process() time by head size", "[report][convolution]")
{
    std::cout << "rate_hz ir_s block head mean_us p50_us p99_us p99.9_us max_us max_%_of_block\n";

    for (const auto sampleRateHz : { 48000.0, 96000.0 })
    {
        for (const auto irSeconds : { 3.0, 10.0 })
        {
            const auto irLength = static_cast<int> (irSeconds * sampleRateHz);
            const auto ir = makeImpulseResponse (2, irLength, 1);

            for (const auto blockSize : { 32, 128, 512 })
            {
                for (const auto headSize : { 256, 1024, 2048, 4096 })
                {
                    auto convolution = makePreparedConvolution (ir, sampleRateHz, blockSize, headSize);

                    // 10 s of noise, processed in place block by block.
                    const auto totalSamples = static_cast<int> (10.0 * sampleRateHz);
                    juce::AudioBuffer<float> buffer (2, blockSize);
                    std::mt19937 random (2);
                    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);

                    std::vector<double> timesUs;
                    timesUs.reserve (static_cast<std::size_t> (totalSamples / blockSize + 1));

                    for (int position = 0; position + blockSize <= totalSamples; position += blockSize)
                    {
                        for (int channel = 0; channel < 2; ++channel)
                            for (int sample = 0; sample < blockSize; ++sample)
                                buffer.setSample (channel, sample, noise (random));

                        juce::dsp::AudioBlock<float> block (buffer);
                        const auto start = Clock::now();
                        convolution->process (juce::dsp::ProcessContextReplacing<float> (block));
                        const auto end = Clock::now();
                        timesUs.push_back (std::chrono::duration<double, std::micro> (end - start).count());
                    }

                    const auto d = summarise (std::move (timesUs));
                    const auto blockUs = 1.0e6 * blockSize / sampleRateHz;
                    std::cout << std::fixed << std::setprecision (1)
                              << sampleRateHz << ' ' << irSeconds << ' ' << blockSize << ' ' << headSize << ' '
                              << d.meanUs << ' ' << d.p50Us << ' ' << d.p99Us << ' ' << d.p999Us << ' ' << d.maxUs << ' '
                              << 100.0 * d.maxUs / blockUs << '\n';
                }
            }
        }
    }
}

// The time of preparing a stereo convolution on the worker thread
// (prepare(), loadImpulseResponse(), prepare(): docs/dsp-design.md 3.2).
TEST_CASE ("Convolution preparation time", "[report][convolution]")
{
    std::cout << "rate_hz ir_s block head prepare_ms\n";

    for (const auto sampleRateHz : { 48000.0, 96000.0 })
    {
        for (const auto irSeconds : { 0.5, 3.0, 10.0 })
        {
            const auto ir = makeImpulseResponse (2, static_cast<int> (irSeconds * sampleRateHz), 1);

            for (const auto blockSize : { 128, 1024 })
            {
                for (const auto headSize : { 256, 1024, 4096 })
                {
                    const auto start = Clock::now();
                    auto convolution = makePreparedConvolution (ir, sampleRateHz, blockSize, headSize);
                    const auto end = Clock::now();
                    std::cout << std::fixed << std::setprecision (1)
                              << sampleRateHz << ' ' << irSeconds << ' ' << blockSize << ' ' << headSize << ' '
                              << std::chrono::duration<double, std::milli> (end - start).count() << '\n';
                }
            }
        }
    }
}

namespace
{

using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;

// The threads of this process (Linux).
int threadCount()
{
    auto count = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator ("/proc/self/task"))
        ++count;
    return count;
}

double processCpuSeconds()
{
    rusage usage {};
    getrusage (RUSAGE_SELF, &usage);
    return static_cast<double> (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + 1e-6 * static_cast<double> (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
}

// SPATIAL_BENCH_RATE, SPATIAL_BENCH_IR and SPATIAL_BENCH_BLOCK limit the
// processBlock table to the rows with that value (to measure a row again).
bool selected (const char* variable, double value)
{
    const char* text = std::getenv (variable);
    return text == nullptr || std::abs (std::atof (text) - value) < 1e-9;
}

bool waitForOffer (SimulationManager& simulation, std::chrono::seconds limit = std::chrono::seconds (120))
{
    const auto end = Clock::now() + limit;
    while (simulation.completedGeneration() != simulation.latestRequestedGeneration())
    {
        if (Clock::now() > end)
            return false;
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
    return true;
}

// Room 03 with another IR length. Its reverb ends at about 1.2 s (the IR is
// exactly 0 after that, and the slot leaves those zeros out), so a longer
// IR length does not make its convolution longer.
// The headphone playback, as in the Step 6 measurements (the plug-in's
// default was the headphones then; it is the speakers since Step 7).
SimulationSettings room03 (double irLengthSeconds)
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.irLengthSeconds = irLengthSeconds;
    settings.playback = spatial::PlaybackMode::headphones;
    return settings;
}

// A concrete hall (20 x 15 x 10 m, the CLI's default positions for that
// size) whose reverb fills a 10 s IR, so the convolution is as long as the
// IR length: the cost of long IRs (docs/performance.md 11.3).
SimulationSettings concreteHall (double irLengthSeconds)
{
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("concrete"));

    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.scene.room = spatial::RoomModel ({ 20.0, 15.0, 10.0 }, materials);
    settings.scene.source.positionM = { 6.0, 5.25, 1.5 };
    settings.scene.listener.positionM = { 13.0, 9.0, 1.5 };
    settings.scene = spatial::applyPositionConstraints (settings.scene);
    const auto towards = settings.scene.source.positionM - settings.scene.listener.positionM;
    settings.scene.listener.orientation.yawDegrees = std::atan2 (-towards.x, towards.y) * 180.0 / std::numbers::pi;
    settings.irLengthSeconds = irLengthSeconds;
    settings.playback = spatial::PlaybackMode::headphones;
    return settings;
}

// Room 03 for its own IR length (2 s, the plug-in's setting in Step 6), the
// concrete hall for longer IRs.
SimulationSettings roomForLength (double irLengthSeconds)
{
    return irLengthSeconds <= 2.0 ? room03 (irLengthSeconds) : concreteHall (irLengthSeconds);
}

// A processor at the audio settings, with the IR in place (prepared offline,
// which waits for it), then switched to real time.
std::unique_ptr<SpatialReverbProcessor> makeReadyProcessor (const SimulationSettings& settings, double sampleRateHz, int blockSize)
{
    auto processor = std::make_unique<SpatialReverbProcessor>();
    processor->simulation().setSettings (settings);
    processor->setRateAndBufferSizeDetails (sampleRateHz, blockSize);
    processor->setNonRealtime (true);
    processor->prepareToPlay (sampleRateHz, blockSize);
    processor->setNonRealtime (false);
    return processor;
}

} // namespace

// The time of one processBlock call of the whole plug-in (room 03 for the
// 2 s IR, the concrete hall for 3 s and 10 s; the headphone playback, the
// default parameters), over 60 s of audio per row
// (docs/performance.md 3): steady, and while the IR switches every 0.5 s.
// With these IR lengths the previous IR is still ringing out at each switch,
// so every switch first fades it out (100 ms) and 2 slots run nearly all the
// time: the worst case of continuous updates. The switching rows use Draft
// quality (the same IR length, so the same convolution cost, computed
// faster); each switch waits outside the timing until the new slot is
// offered.
TEST_CASE ("processBlock time", "[report][processor]")
{
    std::cout << "mode rate_hz ir_s block blocks mean_us p50_us p99_us p99.9_us max_us mean_%_of_block max_%_of_block\n";

    for (const auto sampleRateHz : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto irSeconds : { 2.0, 3.0, 10.0 })
        {
            for (const auto blockSize : { 32, 64, 128, 256, 512, 1024 })
            {
                if (! selected ("SPATIAL_BENCH_RATE", sampleRateHz) || ! selected ("SPATIAL_BENCH_IR", irSeconds)
                    || ! selected ("SPATIAL_BENCH_BLOCK", blockSize))
                    continue;

                for (const auto switching : { false, true })
                {
                    auto settings = roomForLength (irSeconds);
                    if (switching)
                        settings.quality = spatial::SimulationQuality::draft;
                    auto processor = makeReadyProcessor (settings, sampleRateHz, blockSize);
                    REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);

                    juce::AudioBuffer<float> buffer (2, blockSize);
                    juce::MidiBuffer midi;
                    std::mt19937 random (3);
                    std::uniform_real_distribution<float> noise (-0.5f, 0.5f);
                    const auto blocksPerSecond = sampleRateHz / blockSize;
                    const auto totalBlocks = static_cast<int> (60.0 * blocksPerSecond);
                    const auto switchEvery = std::max (1, static_cast<int> (0.5 * blocksPerSecond));
                    std::vector<double> timesUs;
                    timesUs.reserve (static_cast<std::size_t> (totalBlocks));

                    for (int index = 0; index < totalBlocks; ++index)
                    {
                        if (switching && index % switchEvery == 0)
                        {
                            settings.scene.listener.orientation.yawDegrees += 1.0;
                            processor->simulation().setSettings (settings);
                            REQUIRE (waitForOffer (processor->simulation()));
                        }
                        for (int channel = 0; channel < 2; ++channel)
                            for (int sample = 0; sample < blockSize; ++sample)
                                buffer.setSample (channel, sample, noise (random));

                        const auto start = Clock::now();
                        processor->processBlock (buffer, midi);
                        const auto end = Clock::now();
                        timesUs.push_back (std::chrono::duration<double, std::micro> (end - start).count());
                    }

                    const auto d = summarise (std::move (timesUs));
                    const auto blockUs = 1.0e6 * blockSize / sampleRateHz;
                    std::cout << std::fixed << std::setprecision (1) << (switching ? "switching " : "steady ") << sampleRateHz << ' ' << irSeconds << ' '
                              << blockSize << ' ' << totalBlocks << ' ' << d.meanUs << ' ' << d.p50Us << ' ' << d.p99Us << ' ' << d.p999Us << ' '
                              << d.maxUs << ' ' << 100.0 * d.meanUs / blockUs << ' ' << 100.0 * d.maxUs / blockUs << std::endl;
                }
            }
        }
    }
}

// The heap in use (glibc's mallinfo2: small blocks and mmap'd ones) after a
// processor has made its IR (room 03 for 2 s, the concrete hall for longer
// IRs), by IR length and sample rate, and the part of it that is one
// convolution slot (early and late, stereo, decaying noise of the full
// length).
TEST_CASE ("Memory by IR length and sample rate", "[report][processor]")
{
    const auto inUse = [] {
        const auto info = mallinfo2();
        return static_cast<double> (info.uordblks + info.hblkhd);
    };
    std::cout << "rate_hz ir_s processor_mib slot_mib\n";
    for (const auto sampleRateHz : { 44100.0, 48000.0, 96000.0 })
    {
        for (const auto irSeconds : { 2.0, 3.0, 10.0 })
        {
            const auto before = inUse();
            auto processor = makeReadyProcessor (roomForLength (irSeconds), sampleRateHz, 512);
            REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
            // The display analysis (Step 7) runs after the hand-over: wait for
            // it, so that its temporary buffers are not counted (they made the
            // slot column negative for 10 s IRs in Step 10).
            auto& simulation = processor->simulation();
            const auto analysed = [&] {
                const auto latest = simulation.latestAnalysis();
                return latest != nullptr && latest->generation == simulation.completedGeneration() && simulation.stage() == SimulationManager::Stage::idle;
            };
            const auto end = Clock::now() + std::chrono::seconds (60);
            while (! analysed() && Clock::now() < end)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            REQUIRE (analysed());
            std::this_thread::sleep_for (std::chrono::milliseconds (100));
            const auto processorBytes = inUse() - before;

            // A slot of the same size, made here: decaying noise of the IR's
            // length in both parts.
            spatial::plugin::WetImpulseResponse ir;
            const auto length = static_cast<int> (irSeconds * sampleRateHz);
            const auto noise = makeImpulseResponse (2, length, 4);
            for (int channel = 0; channel < 2; ++channel)
            {
                const auto* samples = noise.getReadPointer (channel);
                ir.early.emplace_back (samples, samples + static_cast<int> (0.1 * sampleRateHz));
                ir.late.emplace_back (samples, samples + length);
            }
            const auto beforeSlot = inUse();
            auto slot = spatial::plugin::makeConvolutionSlot (ir, { sampleRateHz, 512, 2 }, 1);
            const auto slotBytes = inUse() - beforeSlot;
            slot.reset();

            std::cout << std::fixed << std::setprecision (1) << sampleRateHz << ' ' << irSeconds << ' ' << processorBytes / 1048576.0 << ' '
                      << slotBytes / 1048576.0 << std::endl;
        }
    }
}

// The time from a request to the offered slot (development-plan.md risk 7),
// per quality, for room 03 (2 s) and the concrete hall (10 s): a change of
// the listener's direction, so the ray tracing runs again. The median of 5
// requests per row.
TEST_CASE ("Time until the IR arrives", "[report][processor]")
{
    std::cout << "quality rate_hz ir_s ray_tracing_ms ir_ms convolver_ms total_ms\n";
    using Quality = spatial::SimulationQuality;
    const std::vector<std::pair<Quality, const char*>> qualities { { Quality::draft, "draft" }, { Quality::normal, "normal" }, { Quality::high, "high" }, { Quality::ultra, "ultra" } };

    for (const auto& [sampleRateHz, irSeconds] : { std::pair { 48000.0, 2.0 }, std::pair { 48000.0, 10.0 }, std::pair { 96000.0, 10.0 } })
    {
        for (const auto& [quality, name] : qualities)
        {
            auto settings = roomForLength (irSeconds);
            settings.quality = quality;
            auto processor = makeReadyProcessor (settings, sampleRateHz, 512);
            REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);

            std::vector<SimulationManager::Timings> runs;
            for (int run = 0; run < 5; ++run)
            {
                settings.scene.listener.orientation.yawDegrees += 1.0;
                processor->simulation().setSettings (settings);
                REQUIRE (waitForOffer (processor->simulation()));
                runs.push_back (processor->simulation().lastTimings());
                // Let the audio side take it, so the slots go back.
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                buffer.clear();
                processor->processBlock (buffer, midi);
            }
            const auto median = [&] (double SimulationManager::Timings::*member) {
                std::vector<double> values;
                for (const auto& timings : runs)
                    values.push_back (timings.*member * 1000.0);
                std::sort (values.begin(), values.end());
                return values[values.size() / 2];
            };
            std::cout << std::fixed << std::setprecision (1) << name << ' ' << sampleRateHz << ' ' << irSeconds << ' '
                      << median (&SimulationManager::Timings::rayTracingSeconds) << ' ' << median (&SimulationManager::Timings::impulseResponseSeconds) << ' '
                      << median (&SimulationManager::Timings::convolverPreparationSeconds) << ' ' << median (&SimulationManager::Timings::totalSeconds)
                      << std::endl;
        }
    }
}

// Threads and idle load with 1, 4 and 16 instances (docs/threading-model.md
// 4): the threads of the process with every instance's IR in place, the CPU
// time the process uses in 5 s without audio (the JUCE convolution threads
// wake every 10 ms), and the most threads seen (every ~10 ms) while every
// instance switches IRs continuously, with the slots built meanwhile.
TEST_CASE ("Threads and idle load by instance count", "[report][processor]")
{
    std::cout << "instances threads_before threads_steady idle_cpu_% threads_switching_max slots_built_while_switching\n";
    for (const auto count : { 1, 4, 16 })
    {
        const auto before = threadCount();
        std::vector<std::unique_ptr<SpatialReverbProcessor>> processors;
        for (int i = 0; i < count; ++i)
            processors.push_back (makeReadyProcessor (room03 (2.0), 48000.0, 512));

        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        buffer.clear();
        for (auto& processor : processors)
            processor->processBlock (buffer, midi);
        std::this_thread::sleep_for (std::chrono::milliseconds (200));
        const auto steady = threadCount();

        const auto cpuStart = processCpuSeconds();
        const auto wallStart = Clock::now();
        std::this_thread::sleep_for (std::chrono::seconds (5));
        const auto idleCpu = 100.0 * (processCpuSeconds() - cpuStart) / std::chrono::duration<double> (Clock::now() - wallStart).count();

        // Continuous switching for 5 s while the audio runs in real time:
        // each instance gets a new direction as soon as its last request
        // has been offered. (A request that comes before the last one is
        // offered stops it, so faster requests would switch nothing.)
        auto most = steady;
        std::vector<SimulationSettings> settings (static_cast<std::size_t> (count), room03 (2.0));
        std::vector<int> firstSlots;
        for (const auto& processor : processors)
            firstSlots.push_back (processor->simulation().builtSlotCount());
        const auto end = Clock::now() + std::chrono::seconds (5);
        while (Clock::now() < end)
        {
            for (int i = 0; i < count; ++i)
            {
                auto& simulation = processors[static_cast<std::size_t> (i)]->simulation();
                if (simulation.completedGeneration() == simulation.latestRequestedGeneration())
                {
                    settings[static_cast<std::size_t> (i)].scene.listener.orientation.yawDegrees += 1.0;
                    simulation.setSettings (settings[static_cast<std::size_t> (i)]);
                }
            }
            for (auto& processor : processors)
                processor->processBlock (buffer, midi);
            most = std::max (most, threadCount());
            std::this_thread::sleep_for (std::chrono::milliseconds (10));
        }
        auto switches = 0;
        for (std::size_t i = 0; i < processors.size(); ++i)
            switches += processors[i]->simulation().builtSlotCount() - firstSlots[i];

        std::cout << count << ' ' << before << ' ' << steady << ' ' << std::fixed << std::setprecision (2) << idleCpu << ' ' << most << ' '
                  << switches << std::endl;
    }
}

// ---- The editor (docs/performance.md 12) ----

namespace
{
// The bytes the vectors of an analysis for the editor hold.
double analysisBytes (const spatial::plugin::DisplayAnalysis& analysis)
{
    double bytes = sizeof (analysis);
    for (const auto* parts : { &analysis.early, &analysis.late })
        for (const auto& envelope : *parts)
            bytes += static_cast<double> ((envelope.minimum.capacity() + envelope.maximum.capacity()) * sizeof (float));
    for (const auto& edc : analysis.acoustic.decay.edcDb)
        bytes += static_cast<double> (edc.capacity() * sizeof (float));
    bytes += static_cast<double> ((analysis.acoustic.thirdOctaveFrequenciesHz.capacity() + analysis.acoustic.thirdOctaveLevelsDb.capacity())
                                  * sizeof (double));
    return bytes;
}

// The samples an IR holds (direct sound, early part and late part, each as
// mono, left and right): what the manager keeps when an analysis is skipped
// (docs/threading-model.md 2).
double impulseResponseBytes (const spatial::ImpulseResponse& response)
{
    double bytes = sizeof (response);
    for (const auto* parts : { &response.direct, &response.early, &response.late })
        for (const auto& channel : *parts)
            bytes += static_cast<double> (channel.capacity() * sizeof (float));
    return bytes;
}

double medianOf (std::vector<double> values)
{
    std::sort (values.begin(), values.end());
    return values[values.size() / 2];
}
} // namespace

// The analysis the management thread makes after each hand-over
// (makeDisplayAnalysis: the core analysis of the mono IR, the waveform
// envelopes, Sabine and Eyring), for room 03 (2 s) and the concrete hall
// (10 s), the plug-in's default playback (speakers), stereo output: its time
// (the median of 5) and the memory it keeps, and the memory of the IR it is
// made from. Then the time to paint the
// analysis panel and the whole editor with the 10 s, 96 kHz analysis: 20
// paints into an image, one thread; the first paint, then the median and
// the maximum of the other 19.
TEST_CASE ("Editor analysis and paint", "[report][analysis]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    std::cout << "rate_hz ir_s analysis_ms analysis_kib ir_kib\n";
    std::shared_ptr<const spatial::plugin::DisplayAnalysis> longest;
    for (const auto& [sampleRateHz, irSeconds] : { std::pair { 48000.0, 2.0 }, std::pair { 48000.0, 10.0 }, std::pair { 96000.0, 10.0 } })
    {
        auto settings = roomForLength (irSeconds);
        settings.playback = spatial::PlaybackMode::speakers;
        spatial::ImpulseResponseSettings irSettings;
        irSettings.sampleRateHz = sampleRateHz;
        irSettings.playback = settings.playback;
        const auto response = spatial::simulateImpulseResponse (settings.scene, spatial::plugin::makeRayTracingSettings (settings), irSettings);
        REQUIRE (response.accepted);

        std::vector<double> times;
        std::shared_ptr<const spatial::plugin::DisplayAnalysis> analysis;
        for (int run = 0; run < 5; ++run)
        {
            analysis = std::make_shared<const spatial::plugin::DisplayAnalysis> (spatial::plugin::makeDisplayAnalysis (response, settings, 2, 1));
            times.push_back (analysis->analysisSeconds * 1000.0);
        }
        std::cout << std::fixed << std::setprecision (1) << sampleRateHz << ' ' << irSeconds << ' ' << medianOf (times) << ' '
                  << analysisBytes (*analysis) / 1024.0 << ' ' << impulseResponseBytes (response) / 1024.0 << std::endl;
        longest = analysis;
    }

    const auto paintTimes = [] (juce::Component& component) {
        std::vector<double> times;
        for (int run = 0; run < 20; ++run)
        {
            const auto start = Clock::now();
            const auto image = component.createComponentSnapshot (component.getLocalBounds(), true, 1.0f);
            times.push_back (std::chrono::duration<double, std::milli> (Clock::now() - start).count());
            REQUIRE (image.isValid());
        }
        return times;
    };

    using View = spatial::plugin::AnalysisPanel::View;
    const std::vector<std::pair<View, const char*>> views { { View::waveform, "waveform" }, { View::edc, "edc" }, { View::spectrum, "spectrum" } };
    std::cout << "painted view first_ms median_ms max_ms\n";
    const auto print = [] (const std::string& name, const std::vector<double>& times) {
        const std::vector<double> rest (times.begin() + 1, times.end());
        std::cout << std::fixed << std::setprecision (2) << name << ' ' << times.front() << ' ' << medianOf (rest) << ' '
                  << *std::max_element (rest.begin(), rest.end()) << std::endl;
    };

    SpatialReverbProcessor processor;
    {
        spatial::plugin::AnalysisPanel panel (processor);
        spatial::plugin::EditorLookAndFeel lookAndFeel;
        panel.setLookAndFeel (&lookAndFeel);
        // The analysis panel at the default size of the editor.
        panel.setSize (450, 544);
        panel.showAnalysis (longest);
        for (const auto& [view, name] : views)
        {
            panel.setView (view);
            if (view == View::edc)
                panel.setEdcBand (std::nullopt);
            print (std::string ("panel ") + name, paintTimes (panel));
        }
        panel.setView (View::waveform);
        panel.setWaveformScale (spatial::plugin::WaveformScale::decibels);
        print ("panel waveform_db", paintTimes (panel));
        panel.setLookAndFeel (nullptr);
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto& view = dynamic_cast<spatial::plugin::SpatialReverbEditor&> (*editor);
    for (const auto& [width, height] : { std::pair { 1200, 760 }, std::pair { 960, 620 } })
    {
        view.setSize (width, height);
        view.analysis().showAnalysis (longest);
        view.analysis().setView (View::waveform);
        print ("editor " + std::to_string (width) + 'x' + std::to_string (height), paintTimes (view));
    }
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

namespace
{

double millisecondsBetween (Clock::time_point from, Clock::time_point to)
{
    return std::chrono::duration<double, std::milli> (to - from).count();
}

std::string medianAndMaximum (std::vector<double> values)
{
    if (values.empty())
        return "- -";
    std::ostringstream text;
    text << std::fixed << std::setprecision (1) << medianOf (values) << ' ' << *std::max_element (values.begin(), values.end());
    return text.str();
}

} // namespace

// The IR during a drag (docs/performance.md 13; development-plan.md 4, risks
// 7 and 20): a drag moves the source back and forth (1 m each way, 3 s a
// round) and asks for its position every 30 ms
// (SpatialReverbProcessor::dragRequestIntervalMilliseconds) for 6 s, as drag
// requests with the drag's settings (Draft; the IR at most 2 s, or, without
// the cap, the full length). The audio runs in real time meanwhile: the
// bench thread processes the blocks that are due, 512 samples each, then
// waits for the next request. Room 03 (2 s, so the cap changes nothing) and
// the concrete hall (10 s); the speaker playback (the plug-in's default),
// Normal quality before the drag (the drag starts when the management
// thread is idle). Per row: the requests, the IRs offered
// during the drag, the time from the drag's start to the first offer, the
// interval between offers, the time from each offered IR's request to its
// offer, and the switches the audio made (with their interval).
TEST_CASE ("IR updates during a drag", "[report][drag]")
{
    std::cout << "room rate_hz ir_s cap requests offers first_ms interval_p50_ms interval_max_ms latency_p50_ms latency_max_ms switches "
                 "switch_interval_p50_ms\n";
    struct Row
    {
        const char* room;
        double irSeconds;
        double sampleRateHz;
        bool cap;
    };
    const std::vector<Row> rows { { "room03", 2.0, 48000.0, true },  { "room03", 2.0, 96000.0, true },  { "hall", 10.0, 48000.0, true },
                                  { "hall", 10.0, 48000.0, false }, { "hall", 10.0, 96000.0, true }, { "hall", 10.0, 96000.0, false } };
    constexpr int blockSize = 512;
    for (const auto& row : rows)
    {
        auto base = roomForLength (row.irSeconds);
        base.playback = spatial::PlaybackMode::speakers;
        base.quality = spatial::SimulationQuality::normal;
        auto processor = makeReadyProcessor (base, row.sampleRateHz, blockSize);
        REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
        auto& manager = processor->simulation();
        const auto& engine = processor->wetProcessor().convolution();
        // The analysis of that IR comes after the hand-over and cannot be
        // stopped: the drag starts once it is done, as it would some time
        // after an edit.
        const auto idleBy = Clock::now() + std::chrono::seconds (60);
        while (manager.stage() != SimulationManager::Stage::idle && Clock::now() < idleBy)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        REQUIRE (manager.stage() == SimulationManager::Stage::idle);

        // The offers, seen every 0.2 ms.
        std::atomic<bool> watching { true };
        std::vector<std::pair<std::uint64_t, Clock::time_point>> offers;
        std::thread watcher ([&] {
            auto last = manager.completedGeneration();
            while (watching.load())
            {
                const auto now = manager.completedGeneration();
                if (now != last)
                    offers.emplace_back (now, Clock::now());
                last = now;
                std::this_thread::sleep_for (std::chrono::microseconds (200));
            }
        });

        std::map<std::uint64_t, Clock::time_point> requested;
        std::vector<Clock::time_point> switches;
        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        auto adopted = engine.adoptedGeneration();
        auto samples = 0.0;
        const auto start = Clock::now();
        const auto interval = std::chrono::milliseconds (SpatialReverbProcessor::dragRequestIntervalMilliseconds);
        auto settings = base;
        for (auto step = 0; Clock::now() - start < std::chrono::seconds (6); ++step)
        {
            const auto tick = start + step * interval;
            std::this_thread::sleep_until (tick);
            const auto phase = 2.0 * std::numbers::pi * millisecondsBetween (start, Clock::now()) / 3000.0;
            auto target = base.scene.source.positionM;
            target.x += std::sin (phase);
            settings.scene = spatial::applyDragConstraints (settings.scene, spatial::MovedObject::source, target);
            auto drag = SpatialReverbProcessor::dragRequestSettings (settings, row.sampleRateHz);
            if (! row.cap)
                drag.irLengthSeconds = settings.irLengthSeconds;
            manager.setSettings (drag, SimulationManager::RequestKind::drag);
            requested[manager.latestRequestedGeneration()] = Clock::now();

            // The audio that is due.
            while (samples < row.sampleRateHz * std::chrono::duration<double> (Clock::now() - start).count())
            {
                buffer.clear();
                processor->processBlock (buffer, midi);
                samples += blockSize;
                if (engine.adoptedGeneration() != adopted)
                {
                    adopted = engine.adoptedGeneration();
                    switches.push_back (Clock::now());
                }
            }
        }
        watching = false;
        watcher.join();

        std::vector<double> latencies;
        std::vector<double> intervals;
        for (std::size_t i = 0; i < offers.size(); ++i)
        {
            if (const auto found = requested.find (offers[i].first); found != requested.end())
                latencies.push_back (millisecondsBetween (found->second, offers[i].second));
            if (i > 0)
                intervals.push_back (millisecondsBetween (offers[i - 1].second, offers[i].second));
        }
        std::vector<double> switchIntervals;
        for (std::size_t i = 1; i < switches.size(); ++i)
            switchIntervals.push_back (millisecondsBetween (switches[i - 1], switches[i]));
        std::cout << std::fixed << std::setprecision (1) << row.room << ' ' << row.sampleRateHz << ' ' << row.irSeconds << ' '
                  << (row.cap ? "yes" : "no") << ' ' << requested.size() << ' ' << offers.size() << ' '
                  << (offers.empty() ? -1.0 : millisecondsBetween (start, offers.front().second)) << ' ' << medianAndMaximum (intervals) << ' '
                  << medianAndMaximum (latencies) << ' ' << switches.size() << ' ' << (switchIntervals.empty() ? -1.0 : medianOf (switchIntervals))
                  << std::endl;

        // The pointer goes up: the chosen quality again.
        manager.setSettings (base);
        REQUIRE (waitForOffer (manager));
    }
}

// The room view (docs/performance.md 13): the paths the management thread
// makes after each ray tracing (the image sources of the IR and the 50
// strongest reflections' paths; the median of 20), for room 03 and the
// concrete hall; then the time to paint the room view in each view, with the
// default layers (the direct sound and the early reflections) and with the
// sample rays too, at the room view's size in the editor at its default and
// smallest sizes, and the whole editor: 20 paints into an image, one thread;
// the first, then the median and the maximum of the other 19.
TEST_CASE ("Room view paths and paint", "[report][roomview]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    std::cout << "room images reflections paths_ms\n";
    for (const auto& [name, settings] : { std::pair { "room03", room03 (2.0) }, std::pair { "hall", concreteHall (10.0) } })
    {
        const auto rayTracing = spatial::plugin::makeRayTracingSettings (settings);
        const spatial::RayTracer tracer (settings.scene, rayTracing);
        std::vector<double> times;
        std::size_t images = 0;
        std::size_t reflections = 0;
        for (int run = 0; run < 20; ++run)
        {
            const auto start = Clock::now();
            const auto list = spatial::impulseResponseImageSources (settings.scene, tracer.settings());
            const auto paths = spatial::plugin::makeDisplayPaths (settings, list, {}, tracer.settings().timeFrame, 1);
            times.push_back (millisecondsBetween (start, Clock::now()));
            images = list.size();
            reflections = paths.reflections.size();
        }
        std::cout << std::fixed << std::setprecision (3) << name << ' ' << images << ' ' << reflections << ' ' << medianOf (times) << std::endl;
    }

    SpatialReverbProcessor processor;
    const auto end = Clock::now() + std::chrono::seconds (120);
    while (processor.simulation().latestPaths() == nullptr && Clock::now() < end)
        std::this_thread::sleep_for (std::chrono::milliseconds (5));
    REQUIRE (processor.simulation().latestPaths() != nullptr);

    const auto paintTimes = [] (juce::Component& component) {
        std::vector<double> times;
        for (int run = 0; run < 20; ++run)
        {
            const auto start = Clock::now();
            const auto image = component.createComponentSnapshot (component.getLocalBounds(), true, 1.0f);
            times.push_back (millisecondsBetween (start, Clock::now()));
            REQUIRE (image.isValid());
        }
        return times;
    };
    const auto print = [] (const std::string& name, const std::vector<double>& times) {
        const std::vector<double> rest (times.begin() + 1, times.end());
        std::cout << std::fixed << std::setprecision (2) << name << ' ' << times.front() << ' ' << medianOf (rest) << ' '
                  << *std::max_element (rest.begin(), rest.end()) << std::endl;
    };

    using spatial::plugin::RoomView;
    using Layer = spatial::plugin::RoomViewport::Layer;
    const std::vector<std::pair<RoomView, const char*>> views { { RoomView::perspective, "perspective" }, { RoomView::top, "top" }, { RoomView::front, "front" },
                                                                { RoomView::side, "side" } };
    std::cout << "painted size view layers first_ms median_ms max_ms\n";
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto& window = dynamic_cast<spatial::plugin::SpatialReverbEditor&> (*editor);
    auto& room = window.room();
    for (const auto& [width, height] : { std::pair { 1200, 760 }, std::pair { 960, 620 } })
    {
        window.setSize (width, height);
        room.update();
        const auto size = std::to_string (room.getWidth()) + 'x' + std::to_string (room.getHeight());
        for (const auto& [view, name] : views)
        {
            room.setView (view);
            room.setLayerVisible (Layer::rays, false);
            print ("room_view " + size + ' ' + name + " direct+early", paintTimes (room));
            room.setLayerVisible (Layer::rays, true);
            print ("room_view " + size + ' ' + name + " all", paintTimes (room));
        }
        room.setView (RoomView::perspective);
        room.setLayerVisible (Layer::rays, false);
        print ("editor " + std::to_string (width) + 'x' + std::to_string (height) + " perspective direct+early", paintTimes (window));
    }
    processor.editorBeingDeleted (editor.get());
    editor.reset();
}

// The spatial presets (Step 9, docs/performance.md 14): for each factory
// preset and quality, the time from the request until the IR is offered
// (48 kHz, the speaker playback, the other settings at their defaults), the
// median of 3 requests (each turns the listener by 1 degree, so that the
// ray tracing runs again). Each request follows the hand-over of the one
// before at once, as before Step 10. The last column (Step 10) is the median
// total of 3 more requests, each made only after the manager thread has
// published the analysis of the IR before: the difference between the two
// totals is the time spent waiting for that analysis.
TEST_CASE ("Time until the IR of a spatial preset arrives", "[report][presets]")
{
    std::cout << "preset quality ir_s ray_tracing_ms ir_ms convolver_ms total_ms total_after_analysis_ms\n";
    using Quality = spatial::SimulationQuality;
    const std::vector<std::pair<Quality, const char*>> qualities { { Quality::draft, "draft" }, { Quality::normal, "normal" }, { Quality::high, "high" }, { Quality::ultra, "ultra" } };
    for (const auto& preset : spatial::plugin::PresetManager::factoryPresets())
    {
        auto settings = spatial::plugin::applyPreset (spatial::plugin::defaultSimulationSettings(), preset);
        auto processor = makeReadyProcessor (settings, 48000.0, 512);
        REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
        for (const auto& [quality, name] : qualities)
        {
            settings.quality = quality;
            std::vector<SimulationManager::Timings> runs;
            std::vector<double> totalsAfterAnalysis;
            for (int run = 0; run < 6; ++run)
            {
                const auto afterAnalysis = run >= 3;
                auto& simulation = processor->simulation();
                settings.scene.listener.orientation.yawDegrees += 1.0;
                simulation.setSettings (settings);
                REQUIRE (waitForOffer (simulation));
                if (afterAnalysis)
                    totalsAfterAnalysis.push_back (simulation.lastTimings().totalSeconds * 1000.0);
                else
                    runs.push_back (simulation.lastTimings());
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                buffer.clear();
                processor->processBlock (buffer, midi);
                if (run >= 2)
                {
                    // Before the next request in the second half: until the
                    // analysis of the IR just offered is published.
                    const auto analysed = [&] {
                        const auto latest = simulation.latestAnalysis();
                        return latest != nullptr && latest->generation == simulation.completedGeneration();
                    };
                    const auto end = Clock::now() + std::chrono::seconds (60);
                    while (! analysed() && Clock::now() < end)
                        std::this_thread::sleep_for (std::chrono::milliseconds (1));
                    REQUIRE (analysed());
                }
            }
            const auto median = [&] (double SimulationManager::Timings::*member) {
                std::vector<double> values;
                for (const auto& timings : runs)
                    values.push_back (timings.*member * 1000.0);
                std::sort (values.begin(), values.end());
                return values[values.size() / 2];
            };
            std::cout << std::fixed << std::setprecision (1) << '"' << preset.name << "\" " << name << ' ' << preset.irLengthSeconds << ' '
                      << median (&SimulationManager::Timings::rayTracingSeconds) << ' ' << median (&SimulationManager::Timings::impulseResponseSeconds) << ' '
                      << median (&SimulationManager::Timings::convolverPreparationSeconds) << ' ' << median (&SimulationManager::Timings::totalSeconds) << ' '
                      << (std::sort (totalsAfterAnalysis.begin(), totalsAfterAnalysis.end()), totalsAfterAnalysis[1]) << std::endl;
        }
    }
}

// The state and the preset files (Step 9, docs/performance.md 14): their
// size, and the time to save and to load them (the median of 200 calls on
// the message thread).
TEST_CASE ("State and preset sizes and times", "[report][state]")
{
    using spatial::plugin::PresetManager;
    const auto median = [] (std::vector<double> values) {
        std::sort (values.begin(), values.end());
        return values[values.size() / 2];
    };
    const auto timeMicroseconds = [] (const std::function<void()>& work) {
        const auto start = Clock::now();
        work();
        return std::chrono::duration<double, std::micro> (Clock::now() - start).count();
    };

    SpatialReverbProcessor processor;
    juce::MemoryBlock state;
    processor.getStateInformation (state);
    std::cout << "state bytes, new instance: " << state.getSize() << "\n";
    const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), static_cast<int> (state.getSize()));
    REQUIRE (xml != nullptr);
    std::cout << "state XML characters, new instance: " << xml->toString().length() << "\n";

    // Custom materials with long names on every face, a long preset name.
    auto settings = processor.spaceSettings();
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    for (std::size_t face = 0; face < spatial::faceCount; ++face)
        materials[face] = spatial::makeCustomMaterial (std::string (60, 'm'), { 0.11, 0.22, 0.33, 0.44, 0.55, 0.66, 0.77 }, 0.123456789);
    settings.scene.room = spatial::RoomModel (settings.scene.room.dimensions(), materials);
    settings.customRayCount = 123456;
    settings.customMaxReflections = 999;
    processor.setSpaceSettingsNow (settings);
    processor.presetSaved (juce::String::repeatedString ("n", 60), juce::String::repeatedString ("n", 60) + ".json");
    processor.getStateInformation (state);
    std::cout << "state bytes, custom materials and a 60-character preset name: " << state.getSize() << "\n";

    std::vector<double> saves, loads;
    SpatialReverbProcessor other;
    for (int run = 0; run < 200; ++run)
    {
        juce::MemoryBlock data;
        saves.push_back (timeMicroseconds ([&] { processor.getStateInformation (data); }));
        loads.push_back (timeMicroseconds ([&] { other.setStateInformation (data.getData(), static_cast<int> (data.getSize())); }));
    }
    std::cout << std::fixed << std::setprecision (1) << "getStateInformation median us: " << median (saves) << "\n";
    std::cout << "setStateInformation median us (message thread, the same space again): " << median (loads) << "\n";

    const auto& presets = PresetManager::factoryPresets();
    std::size_t largest = 0;
    for (const auto& preset : presets)
        largest = std::max (largest, static_cast<std::size_t> (spatial::plugin::writePresetJson (preset).getNumBytesAsUTF8()));
    std::cout << "largest factory preset JSON bytes: " << largest << "\n";

    std::vector<double> writes, reads;
    for (int run = 0; run < 200; ++run)
    {
        juce::String text;
        writes.push_back (timeMicroseconds ([&] { text = spatial::plugin::writePresetJson (presets[static_cast<std::size_t> (run) % presets.size()]); }));
        reads.push_back (timeMicroseconds ([&] { const auto read = spatial::plugin::readPresetJson (text); REQUIRE (read.preset.has_value()); }));
    }
    std::cout << "preset JSON write median us: " << median (writes) << ", read median us: " << median (reads) << "\n";

    // The user's folder with 100 presets: the list the menu reads.
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("spatial-preset-bench", "", false);
    PresetManager manager (folder);
    for (int index = 0; index < 100; ++index)
        REQUIRE (manager.save (spatial::plugin::presetOf (settings, "Preset " + juce::String (index))).isEmpty());
    std::vector<double> lists;
    for (int run = 0; run < 20; ++run)
        lists.push_back (timeMicroseconds ([&] { REQUIRE (manager.userPresets().size() == 100); }));
    std::cout << "userPresets() with 100 files median ms: " << std::setprecision (2) << median (lists) / 1000.0 << "\n";
    folder.deleteRecursively();
}

// ---- The low-frequency wave simulation in the plug-in (LF-Step 6, docs/wave-acoustics-benchmark.md 13) ----

namespace
{

SimulationSettings withWave (SimulationSettings settings, spatial::CrossoverMode mode, double crossoverHz = 200.0)
{
    settings.waveAcoustics.enabled = true;
    settings.waveAcoustics.crossoverMode = mode;
    settings.waveAcoustics.crossoverHz = crossoverHz;
    return settings;
}

const char* outcomeName (spatial::WaveAcousticsOutcome outcome)
{
    using Outcome = spatial::WaveAcousticsOutcome;
    switch (outcome)
    {
        case Outcome::off:
            return "off";
        case Outcome::combined:
            return "combined";
        case Outcome::overBudget:
            return "over_budget";
        case Outcome::noCrossoverFits:
            return "no_crossover_fits";
        case Outcome::notComputable:
            return "not_computable";
        case Outcome::stopped:
            return "stopped";
        case Outcome::cancelled:
            return "cancelled";
        case Outcome::threadsUnavailable:
            return "threads_unavailable";
        case Outcome::waveFailed:
            return "wave_failed";
        case Outcome::hybridFailed:
            return "hybrid_failed";
        case Outcome::notFinite:
            return "not_finite";
    }
    return "?";
}

// The longest time the heartbeat stood still in the two low-frequency
// stages, polled every millisecond while waiting for the offer.
struct HeartbeatGaps
{
    double simulationMs = 0.0;
    double waitingMs = 0.0;
    // The low band's progress when the longest gap in the simulation stage
    // was seen: 0 before the first time step (the preparation), 1 after the
    // last (the IR is built from the result), between them in the steps.
    double simulationGapAtFraction = 0.0;

    void poll (const SimulationManager& simulation)
    {
        const auto stage = simulation.stage();
        const auto fraction = simulation.waveSimulationProgress();
        const auto gapMs = std::chrono::duration<double, std::milli> (Clock::now() - simulation.lastHeartbeat()).count();
        if (stage == SimulationManager::Stage::waveSimulation && gapMs > simulationMs)
        {
            simulationMs = gapMs;
            simulationGapAtFraction = fraction;
        }
        else if (stage == SimulationManager::Stage::waitingForWaveSimulation)
            waitingMs = std::max (waitingMs, gapMs);
    }
};

bool waitForOfferPolling (SimulationManager& simulation, HeartbeatGaps& gaps, std::chrono::seconds limit = std::chrono::seconds (600))
{
    const auto end = Clock::now() + limit;
    while (simulation.completedGeneration() != simulation.latestRequestedGeneration())
    {
        if (Clock::now() > end)
            return false;
        gaps.poll (simulation);
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }
    return true;
}

std::unique_ptr<SpatialReverbProcessor> makeReadyProcessorWith (SimulationManager::Options options, const SimulationSettings& settings,
                                                                double sampleRateHz, int blockSize)
{
    auto processor = std::make_unique<SpatialReverbProcessor> (std::move (options));
    processor->simulation().setSettings (settings);
    processor->setRateAndBufferSizeDetails (sampleRateHz, blockSize);
    processor->setNonRealtime (true);
    processor->prepareToPlay (sampleRateHz, blockSize);
    processor->setNonRealtime (false);
    return processor;
}

void printReport (const char* label, const SimulationManager& simulation, const HeartbeatGaps& gaps)
{
    const auto timings = simulation.lastTimings();
    const auto report = simulation.offeredWaveReport();
    std::cout << std::fixed << std::setprecision (1) << label << ' ' << timings.totalSeconds * 1000.0 << ' ' << timings.rayTracingSeconds * 1000.0 << ' '
              << timings.waveWaitingSeconds * 1000.0 << ' ' << timings.waveSimulationSeconds * 1000.0 << ' ' << timings.impulseResponseSeconds * 1000.0
              << ' ' << timings.convolverPreparationSeconds * 1000.0 << ' ';
    if (report)
        std::cout << outcomeName (report->outcome) << ' ' << std::setprecision (2) << report->requestedCrossoverHz << ' ' << report->crossoverHz << ' '
                  << report->loweredSteps << ' ' << report->maximumFrequencyHz << ' ' << (report->fromCache ? "yes" : "no") << ' ' << report->threadCount
                  << ' ' << report->grid.cellCount << ' '
                  << (report->estimate ? static_cast<double> (report->estimate->memoryBytes) / (1024.0 * 1024.0) : 0.0);
    else
        std::cout << "off - - - - - - - -";
    std::cout << ' ' << std::setprecision (1) << gaps.simulationMs << ' ' << std::setprecision (3) << gaps.simulationGapAtFraction << ' '
              << std::setprecision (1) << gaps.waitingMs;
    // The cell updates of the estimate and the speed the screen keeps for
    // the estimated time of a request over the budget (LF-Step 8): the
    // updates over the time of the simulation stage, as SimulationManager
    // records it (WaveSimulationGate::recordSpeed), when it computed.
    if (report && report->estimate)
    {
        std::cout << ' ' << std::setprecision (0) << static_cast<double> (report->estimate->cellUpdates) << ' ';
        if (report->outcome == spatial::WaveAcousticsOutcome::combined && ! report->fromCache && timings.waveSimulationSeconds > 0.0)
            std::cout << std::setprecision (3) << static_cast<double> (report->estimate->cellUpdates) / timings.waveSimulationSeconds / 1.0e9;
        else
            std::cout << '-';
    }
    else
        std::cout << " - -";
    std::cout << std::endl;
}

const char* const reportColumns
    = "total_ms ray_tracing_ms wave_wait_ms wave_ms ir_ms convolver_ms outcome requested_hz crossover_hz lowered_steps f_max_hz from_cache threads cells "
      "estimate_mib max_beat_gap_simulation_ms gap_at_fraction max_beat_gap_waiting_ms cell_updates speed_g_updates_per_s";

} // namespace

// 1. Each factory preset (48 kHz, Normal, the speaker playback) with the low
// band off, Manual 200 Hz and Auto: a new processor per mode (an empty
// cache), its IR without the low band in place first, then the request with
// it. The default thread count and budget.
TEST_CASE ("Low band per factory preset", "[report][wave]")
{
    std::cout << "preset mode " << reportColumns << '\n';
    using Mode = spatial::CrossoverMode;
    for (const auto& preset : spatial::plugin::PresetManager::factoryPresets())
    {
        const auto base = spatial::plugin::applyPreset (spatial::plugin::defaultSimulationSettings(), preset);
        for (const auto& [name, settings] : { std::pair { "off", base }, std::pair { "manual_200", withWave (base, Mode::manual, 200.0) },
                                              std::pair { "auto", withWave (base, Mode::automatic) } })
        {
            auto ready = base;
            ready.scene.listener.orientation.yawDegrees += 1.0;
            auto processor = makeReadyProcessor (ready, 48000.0, 512);
            REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
            HeartbeatGaps gaps;
            processor->simulation().setSettings (settings);
            REQUIRE (waitForOfferPolling (processor->simulation(), gaps));
            const auto label = std::string ("\"") + preset.name.toStdString() + "\" " + name;
            printReport (label.c_str(), processor->simulation(), gaps);
        }
    }
}

// 2. The same low band from the cache: the IR at 44.1 kHz after the one at
// 48 kHz (room 03, Manual 200 Hz).
TEST_CASE ("Low band from the cache at another sample rate", "[report][wave]")
{
    std::cout << "step " << reportColumns << '\n';
    const auto settings = withWave (spatial::plugin::defaultSimulationSettings(), spatial::CrossoverMode::manual, 200.0);
    auto processor = makeReadyProcessor (settings, 48000.0, 512);
    REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
    printReport ("48000_first", processor->simulation(), {});
    for (const auto rate : { 44100.0, 96000.0 })
    {
        processor->releaseResources();
        processor->setRateAndBufferSizeDetails (rate, 512);
        processor->setNonRealtime (true);
        processor->prepareToPlay (rate, 512);
        REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
        printReport (rate < 48000.0 ? "44100_cache" : "96000_cache", processor->simulation(), {});
    }
}

// 3. processBlock while the low band is simulated, paced like an audio
// callback (one 512-sample block every 10.67 ms at 48 kHz, 20 s at most):
// the distribution of its time and the CPU time of the process, idle and
// during the simulation, with 1, 4 and 8 threads (room 03, Manual 200 Hz;
// each run on a new processor, so the cache is empty).
TEST_CASE ("processBlock during a low-frequency simulation", "[report][wave]")
{
    std::cout << "threads phase blocks mean_us p50_us p99_us p99.9_us max_us max_%_of_block process_cpu_% wave_ms\n";
    // wave_ms is the job's time in the simulation stage, read once its IR is
    // offered ("-" for the idle phase).
    constexpr double rateHz = 48000.0;
    constexpr int blockSize = 512;
    const auto blockDuration = std::chrono::duration<double> (blockSize / rateHz);
    const auto base = spatial::plugin::defaultSimulationSettings();
    for (const std::size_t threads : { std::size_t { 1 }, std::size_t { 4 }, std::size_t { 8 } })
    {
        SimulationManager::Options options;
        options.waveThreadCount = threads;
        auto processor = makeReadyProcessorWith (options, base, rateHz, blockSize);
        REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);

        juce::AudioBuffer<float> buffer (2, blockSize);
        juce::MidiBuffer midi;
        std::mt19937 random (5);
        std::uniform_real_distribution<float> noise (-0.5f, 0.5f);
        const auto run = [&] (const char* phase, const std::function<bool()>& goOn) -> std::string {
            std::vector<double> timesUs;
            const auto cpuStart = processCpuSeconds();
            const auto wallStart = Clock::now();
            auto next = Clock::now();
            const auto end = wallStart + std::chrono::seconds (20);
            while (goOn() && Clock::now() < end)
            {
                for (int channel = 0; channel < 2; ++channel)
                    for (int sample = 0; sample < blockSize; ++sample)
                        buffer.setSample (channel, sample, noise (random));
                const auto start = Clock::now();
                processor->processBlock (buffer, midi);
                timesUs.push_back (std::chrono::duration<double, std::micro> (Clock::now() - start).count());
                next += std::chrono::duration_cast<Clock::duration> (blockDuration);
                std::this_thread::sleep_until (next);
            }
            const auto wallSeconds = std::chrono::duration<double> (Clock::now() - wallStart).count();
            const auto cpu = 100.0 * (processCpuSeconds() - cpuStart) / wallSeconds;
            REQUIRE (! timesUs.empty());
            const auto blocks = timesUs.size();
            const auto d = summarise (std::move (timesUs));
            const auto blockUs = 1.0e6 * blockSize / rateHz;
            std::ostringstream line;
            line << std::fixed << std::setprecision (1) << threads << ' ' << phase << ' ' << blocks << ' ' << d.meanUs << ' ' << d.p50Us << ' '
                 << d.p99Us << ' ' << d.p999Us << ' ' << d.maxUs << ' ' << 100.0 * d.maxUs / blockUs << ' ' << cpu;
            return line.str();
        };

        auto idleBlocks = 0;
        const auto idle = run ("idle", [&] { return ++idleBlocks <= 1000; });
        processor->simulation().setSettings (withWave (base, spatial::CrossoverMode::manual, 200.0));
        const auto end = Clock::now() + std::chrono::seconds (30);
        while (processor->simulation().stage() != SimulationManager::Stage::waveSimulation && Clock::now() < end)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        REQUIRE (processor->simulation().stage() == SimulationManager::Stage::waveSimulation);
        const auto simulating = run ("simulating", [&] { return processor->simulation().stage() == SimulationManager::Stage::waveSimulation; });
        REQUIRE (waitForOffer (processor->simulation()));
        std::cout << idle << " -\n"
                  << simulating << ' ' << std::setprecision (1) << processor->simulation().lastTimings().waveSimulationSeconds * 1000.0 << std::endl;
    }
}

// 3b. processBlock with few CPUs (LF-Step 8, docs/wave-acoustics-benchmark.md
// 17): run the program under taskset (e.g. taskset -c 0,2 for 2 CPUs).
// std::thread::hardware_concurrency() does not follow the affinity mask on
// Linux (32 on the development machine under taskset), so the plug-in's
// default thread counts stay those of the whole machine. Two sets of thread
// counts per block size: "machine", the counts the plug-in picks on a
// machine with as many CPUs as the mask holds (the low band clamp(n/2, 1, 8),
// the ray tracing pool clamp(n - 2, 1, 16), at least 1), passed through
// SimulationManager::Options; and "default", the counts it picks here. Room
// 03 at 48 kHz with blocks of 512 and 128 samples, paced like an audio
// callback on a thread of normal priority (a DAW's audio thread usually has a
// real-time priority, which this does not give). Phases: idle (3 s of
// blocks with the IR without the low band), wave (from the request of the
// low band at Manual 200 Hz until its IR is offered) and room (from moving
// the listener 0.5 m, which traces the room and simulates the low band
// again, until the IR is offered) and room_off (moving the listener another
// 0.5 m with the low band off: the ray tracing and the IR alone, as in
// 1.0.0). late is how long after its planned start
// a block began; missed counts the blocks that ended after their planned
// start plus one block's duration.
namespace
{

std::size_t affinityCpuCount()
{
    cpu_set_t set;
    CPU_ZERO (&set);
    if (sched_getaffinity (0, sizeof set, &set) != 0)
        return std::thread::hardware_concurrency();
    return static_cast<std::size_t> (CPU_COUNT (&set));
}

} // namespace

TEST_CASE ("processBlock with few CPUs", "[report][wave-cpus]")
{
    const auto cpus = affinityCpuCount();
    std::cout << "CPUs in the affinity mask: " << cpus << ", std::thread::hardware_concurrency(): " << std::thread::hardware_concurrency() << '\n'
              << "counts wave_threads tracing_threads block phase blocks mean_us p50_us p99_us max_us max_%_of_block late_p99_us late_max_us "
                 "missed process_cpu_% total_ms ray_tracing_ms wave_ms outcome\n";
    constexpr double rateHz = 48000.0;
    struct Counts
    {
        const char* name;
        std::size_t wave;
        unsigned tracing;
    };
    const Counts machine { "machine", std::clamp<std::size_t> (cpus / 2, 1, 8),
                           static_cast<unsigned> (std::clamp<std::size_t> (cpus > 2 ? cpus - 2 : 1, 1, 16)) };
    const Counts defaults { "default", SimulationManager::defaultWaveThreadCount(), spatial::plugin::RayTracingPool::defaultThreadCount() };
    const auto base = spatial::plugin::defaultSimulationSettings();
    const auto wave = withWave (base, spatial::CrossoverMode::manual, 200.0);
    auto moved = wave;
    moved.scene.listener.positionM.x -= 0.5;
    // Without the low band, at a third position (so the room is traced again).
    auto movedOff = base;
    movedOff.scene.listener.positionM.x -= 1.0;
    for (const auto& counts : { machine, defaults })
    {
        for (const int blockSize : { 512, 128 })
        {
            SimulationManager::Options options;
            options.waveThreadCount = counts.wave;
            options.pool = std::make_shared<spatial::plugin::RayTracingPool> (counts.tracing);
            auto processor = makeReadyProcessorWith (options, base, rateHz, blockSize);
            REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
            auto& simulation = processor->simulation();

            juce::AudioBuffer<float> buffer (2, blockSize);
            juce::MidiBuffer midi;
            std::mt19937 random (5);
            std::uniform_real_distribution<float> noise (-0.5f, 0.5f);
            const auto blockDuration = std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> (blockSize / rateHz));
            const auto run = [&] (const char* phase, const std::function<bool()>& goOn) {
                std::vector<double> timesUs;
                std::vector<double> lateUs;
                std::size_t missed = 0;
                const auto cpuStart = processCpuSeconds();
                const auto wallStart = Clock::now();
                auto planned = Clock::now();
                const auto end = wallStart + std::chrono::seconds (120);
                while (goOn() && Clock::now() < end)
                {
                    for (int channel = 0; channel < 2; ++channel)
                        for (int sample = 0; sample < blockSize; ++sample)
                            buffer.setSample (channel, sample, noise (random));
                    const auto start = Clock::now();
                    processor->processBlock (buffer, midi);
                    const auto finish = Clock::now();
                    timesUs.push_back (std::chrono::duration<double, std::micro> (finish - start).count());
                    lateUs.push_back (std::max (0.0, std::chrono::duration<double, std::micro> (start - planned).count()));
                    if (finish - planned > blockDuration)
                        ++missed;
                    planned += blockDuration;
                    std::this_thread::sleep_until (planned);
                }
                const auto wallSeconds = std::chrono::duration<double> (Clock::now() - wallStart).count();
                const auto cpu = 100.0 * (processCpuSeconds() - cpuStart) / wallSeconds;
                REQUIRE (! timesUs.empty());
                const auto blocks = timesUs.size();
                const auto d = summarise (std::move (timesUs));
                const auto late = summarise (std::move (lateUs));
                const auto blockUs = 1.0e6 * blockSize / rateHz;
                std::cout << std::fixed << std::setprecision (1) << counts.name << ' ' << counts.wave << ' ' << counts.tracing << ' ' << blockSize << ' '
                          << phase << ' ' << blocks << ' ' << d.meanUs << ' ' << d.p50Us << ' ' << d.p99Us << ' ' << d.maxUs << ' '
                          << 100.0 * d.maxUs / blockUs << ' ' << late.p99Us << ' ' << late.maxUs << ' ' << missed << ' ' << cpu;
            };
            const auto notOffered = [&] { return simulation.completedGeneration() != simulation.latestRequestedGeneration(); };
            const auto printTimings = [&] {
                const auto timings = simulation.lastTimings();
                const auto report = simulation.offeredWaveReport();
                std::cout << ' ' << timings.totalSeconds * 1000.0 << ' ' << timings.rayTracingSeconds * 1000.0 << ' '
                          << timings.waveSimulationSeconds * 1000.0 << ' ' << (report ? outcomeName (report->outcome) : "off") << std::endl;
            };

            const auto idleBlocks = static_cast<int> (3.0 * rateHz / blockSize);
            auto counted = 0;
            run ("idle", [&] { return ++counted <= idleBlocks; });
            std::cout << " - - - -" << std::endl;
            simulation.setSettings (wave);
            run ("wave", notOffered);
            REQUIRE (waitForOffer (simulation));
            printTimings();
            simulation.setSettings (moved);
            run ("room", notOffered);
            REQUIRE (waitForOffer (simulation));
            printTimings();
            simulation.setSettings (movedOff);
            run ("room_off", notOffered);
            REQUIRE (waitForOffer (simulation));
            printTimings();
        }
    }
}

// 4. 1, 2 and 4 instances asking for their low band at once (room 03 with
// the listener turned per instance, Manual 200 Hz): the time until every
// instance's IR is offered, and each instance's wait for its turn. The
// instances share the process's gate (one simulation at a time).
TEST_CASE ("Low band of several instances at once", "[report][wave]")
{
    std::cout << "instances all_ms instance " << reportColumns << '\n';
    for (const auto count : { 1, 2, 4 })
    {
        std::vector<std::unique_ptr<SpatialReverbProcessor>> processors;
        std::vector<SimulationSettings> settings;
        for (int i = 0; i < count; ++i)
        {
            auto base = spatial::plugin::defaultSimulationSettings();
            base.scene.listener.orientation.yawDegrees += static_cast<double> (i);
            processors.push_back (makeReadyProcessor (base, 48000.0, 512));
            // Another position per instance, so that no two simulations are
            // the same.
            base.scene.listener.positionM.x -= 0.1 * static_cast<double> (i);
            settings.push_back (withWave (base, spatial::CrossoverMode::manual, 200.0));
        }
        std::vector<HeartbeatGaps> gaps (static_cast<std::size_t> (count));
        const auto start = Clock::now();
        for (int i = 0; i < count; ++i)
            processors[static_cast<std::size_t> (i)]->simulation().setSettings (settings[static_cast<std::size_t> (i)]);
        const auto end = Clock::now() + std::chrono::seconds (600);
        auto allDone = false;
        while (! allDone && Clock::now() < end)
        {
            allDone = true;
            for (int i = 0; i < count; ++i)
            {
                auto& simulation = processors[static_cast<std::size_t> (i)]->simulation();
                gaps[static_cast<std::size_t> (i)].poll (simulation);
                allDone = allDone && simulation.completedGeneration() == simulation.latestRequestedGeneration();
            }
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        REQUIRE (allDone);
        const auto allMs = std::chrono::duration<double, std::milli> (Clock::now() - start).count();
        for (int i = 0; i < count; ++i)
        {
            const auto label = std::to_string (count) + ' ' + std::to_string (static_cast<long long> (allMs)) + ' ' + std::to_string (i);
            printReport (label.c_str(), processors[static_cast<std::size_t> (i)]->simulation(), gaps[static_cast<std::size_t> (i)]);
        }
    }
}

// 5. The low band's display (LF-Step 7): for each factory preset with
// Manual 200 Hz and Auto (48 kHz, stereo, Normal, the speakers; a new
// processor each, its IR waited for), the time the management thread took
// to make the WaveDisplay after the hand-over (WaveDisplay::analysisSeconds,
// one run), the rows of the mode list and the memory the display keeps. Then the time to paint the low band's panel
// with the largest display (20 paints into an image, one thread: the first,
// then the median and the maximum of the other 19), at the width of the
// tab at the editor's minimum and default sizes. Run under xvfb-run.
TEST_CASE ("Low band display per factory preset", "[report][wave-display]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    const auto displayBytes = [] (const spatial::plugin::WaveDisplay& display) {
        auto bytes = 0.0;
        for (const auto* values : { &display.frequenciesHz, &display.geometricDb, &display.waveDb, &display.hybridDb })
            bytes += static_cast<double> (values->capacity() * sizeof (double));
        bytes += static_cast<double> (display.theory.modes.capacity() * sizeof (spatial::RoomMode));
        bytes += static_cast<double> (display.peaks.capacity() * sizeof (spatial::SpectralPeak));
        for (const auto& channel : display.waveChannels)
            bytes += static_cast<double> (channel.capacity() * sizeof (float));
        // The decays of the low bands (LF-Step 7b).
        for (const auto* decay : { &display.geometricDecay, display.waveDecay ? &*display.waveDecay : nullptr,
                                   display.hybridDecay ? &*display.hybridDecay : nullptr })
            if (decay != nullptr)
                for (const auto& edc : decay->edcDb)
                    bytes += static_cast<double> (edc.capacity() * sizeof (float));
        return bytes;
    };

    // The audition switches (LF-Step 7b) of the Auto IRs, printed after the
    // displays: from the request to the offer, with the ray tracing and the
    // low band kept.
    struct Switch
    {
        std::string label;
        const char* audition = "";
        double totalMs = 0.0;
        double irMs = 0.0;
        double convolverMs = 0.0;
        bool kept = false;
    };
    std::vector<Switch> switches;

    // The slices of the field (LF-Step 7c), which the display shares with
    // the cache: their bytes as the cache counts them.
    const auto sliceBytes = [] (const spatial::plugin::WaveDisplay& display) {
        return display.slices != nullptr ? static_cast<double> (display.slices->bytes()) : 0.0;
    };
    std::cout << "preset mode outcome crossover_hz display_ms theory_rows theory_total peak_rows decay_bands display_kib slices_kib\n";
    using Mode = spatial::CrossoverMode;
    std::shared_ptr<const spatial::plugin::WaveDisplay> largest;
    std::unique_ptr<SpatialReverbProcessor> largestProcessor;
    std::string largestLabel;
    for (const auto& preset : spatial::plugin::PresetManager::factoryPresets())
    {
        const auto base = spatial::plugin::applyPreset (spatial::plugin::defaultSimulationSettings(), preset);
        for (const auto& [name, settings] : { std::pair { "manual_200", withWave (base, Mode::manual, 200.0) },
                                              std::pair { "auto", withWave (base, Mode::automatic) } })
        {
            auto processor = makeReadyProcessor (settings, 48000.0, 512);
            REQUIRE (processor->lastWaitResult() == SimulationManager::WaitResult::ready);
            auto& simulation = processor->simulation();
            const auto end = Clock::now() + std::chrono::seconds (600);
            while (simulation.waveDisplayCount() == 0 || simulation.stage() != SimulationManager::Stage::idle)
            {
                REQUIRE (Clock::now() < end);
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
            }
            const auto display = simulation.latestWaveDisplay();
            REQUIRE (display != nullptr);
            std::cout << std::fixed << std::setprecision (1) << '"' << preset.name << "\" " << name << ' ' << outcomeName (display->report.outcome) << ' '
                      << display->report.crossoverHz << ' ' << display->analysisSeconds * 1000.0 << ' ' << display->theory.modes.size() << ' ' << display->theory.totalCount << ' '
                      << display->peaks.size() << ' ' << display->decayBandCount << ' ' << displayBytes (*display) / 1024.0 << ' '
                      << sliceBytes (*display) / 1024.0 << std::endl;
            if (std::string_view (name) == "auto" && display->report.outcome == spatial::WaveAcousticsOutcome::combined)
            {
                using spatial::plugin::WaveAudition;
                const auto traced = simulation.rayTracingCount();
                const auto simulated = simulation.waveSimulationCount();
                for (const auto& [auditionName, audition] : { std::pair { "geometric_only", WaveAudition::geometricOnly },
                                                              std::pair { "wave_only", WaveAudition::waveOnly }, std::pair { "hybrid", WaveAudition::hybrid } })
                {
                    auto chosen = settings;
                    chosen.audition = audition;
                    simulation.setSettings (chosen);
                    while (simulation.completedGeneration() != simulation.latestRequestedGeneration())
                    {
                        REQUIRE (Clock::now() < end);
                        std::this_thread::sleep_for (std::chrono::milliseconds (1));
                    }
                    const auto timings = simulation.lastTimings();
                    switches.push_back ({ '"' + preset.name.toStdString() + '"', auditionName, timings.totalSeconds * 1000.0,
                                          timings.impulseResponseSeconds * 1000.0, timings.convolverPreparationSeconds * 1000.0,
                                          simulation.offeredAudition() == audition && simulation.rayTracingCount() == traced
                                              && simulation.waveSimulationCount() == simulated });
                }
                // Back to the hybrid display before the largest is chosen.
                while (simulation.latestWaveDisplay() == nullptr || simulation.latestWaveDisplay()->generation != simulation.offeredGeneration()
                       || simulation.stage() != SimulationManager::Stage::idle)
                {
                    REQUIRE (Clock::now() < end);
                    std::this_thread::sleep_for (std::chrono::milliseconds (1));
                }
            }
            if (largest == nullptr || displayBytes (*display) > displayBytes (*largest))
            {
                largest = display;
                largestLabel = '"' + preset.name.toStdString() + "\" " + name;
                largestProcessor = std::move (processor);
            }
        }
    }

    std::cout << "audition preset to total_ms ir_ms convolver_ms kept\n";
    for (const auto& entry : switches)
        std::cout << std::fixed << std::setprecision (1) << "switch " << entry.label << ' ' << entry.audition << ' ' << entry.totalMs << ' ' << entry.irMs
                  << ' ' << entry.convolverMs << ' ' << (entry.kept ? "yes" : "no") << std::endl;

    REQUIRE (largest != nullptr);
    // The panel shows the results while the space it edits has the low band
    // on (makeReadyProcessor requested the settings past the processor).
    largestProcessor->setSpaceSettingsNow (largest->settings);
    std::cout << "painted preset width height first_ms median_ms max_ms\n";
    spatial::plugin::WavePanel panel (*largestProcessor);
    spatial::plugin::EditorLookAndFeel lookAndFeel;
    panel.setLookAndFeel (&lookAndFeel);
    // The tab's viewport less its scroll bar: the analysis panel is 400 px
    // wide at 960 x 620 and 450 px at 1200 x 760.
    for (const auto width : { 400 - 20 - 8 + 6, 450 - 20 - 8 + 6 })
    {
        panel.setSize (width, 100);
        panel.showDisplay (largest);
        panel.setSize (width, panel.preferredHeight());
        std::vector<double> times;
        for (int run = 0; run < 20; ++run)
        {
            const auto start = Clock::now();
            const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
            times.push_back (std::chrono::duration<double, std::milli> (Clock::now() - start).count());
            REQUIRE (image.isValid());
        }
        const std::vector<double> rest (times.begin() + 1, times.end());
        REQUIRE (panel.spectrumVisible());
        std::cout << std::fixed << std::setprecision (2) << largestLabel << ' ' << width << ' ' << panel.getHeight() << ' ' << times.front() << ' ' << medianOf (rest) << ' ' << *std::max_element (rest.begin(), rest.end())
                  << std::endl;
    }
    panel.setLookAndFeel (nullptr);

    // The field in the room view (LF-Step 7c) of the same display, at the
    // room view's sizes in the editor's minimum and default sizes: the top,
    // front and side views, a map and a frame. The first paint makes the
    // image of the plane (a pixel per block); the next ones draw the image
    // kept. Then a frame per paint, as the playback does.
    REQUIRE (largest->slices != nullptr);
    std::cout << "field preset width height view kind first_ms median_ms max_ms\n";
    spatial::plugin::RoomViewport view (*largestProcessor);
    view.setLookAndFeel (&lookAndFeel);
    view.setLayerVisible (spatial::plugin::RoomViewport::Layer::field, true);
    using spatial::plugin::RoomView;
    using spatial::plugin::WaveFieldKind;
    const auto viewName = [] (RoomView which) { return which == RoomView::top ? "top" : (which == RoomView::front ? "front" : "side"); };
    for (const auto& [width, height] : { std::pair { 246, 380 }, std::pair { 416, 520 } })
    {
        view.setSize (width, height);
        for (const auto which : { RoomView::top, RoomView::front, RoomView::side })
        {
            view.setView (which);
            for (const auto kind : { WaveFieldKind::level, WaveFieldKind::time })
            {
                largestProcessor->setWaveFieldView ({ kind, 0.0, false, 100 });
                view.update();
                REQUIRE (view.fieldAbsence() == spatial::plugin::WaveFieldAbsence::none);
                std::vector<double> times;
                for (int run = 0; run < 20; ++run)
                {
                    const auto start = Clock::now();
                    const auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
                    times.push_back (std::chrono::duration<double, std::milli> (Clock::now() - start).count());
                    REQUIRE (image.isValid());
                }
                const std::vector<double> rest (times.begin() + 1, times.end());
                std::cout << std::fixed << std::setprecision (2) << "field " << largestLabel << ' ' << width << ' ' << height << ' ' << viewName (which) << ' '
                          << (kind == WaveFieldKind::level ? "level" : "time") << ' ' << times.front() << ' ' << medianOf (rest) << ' '
                          << *std::max_element (rest.begin(), rest.end()) << std::endl;
            }
        }
        // Playing: each paint a new frame (its image made anew).
        view.setView (RoomView::top);
        std::vector<double> times;
        for (std::size_t frame = 0; frame < largest->slices->frameTimesSeconds.size(); ++frame)
        {
            largestProcessor->setWaveFieldView ({ WaveFieldKind::time, 0.0, true, frame });
            view.update();
            const auto start = Clock::now();
            const auto image = view.createComponentSnapshot (view.getLocalBounds(), true, 1.0f);
            times.push_back (std::chrono::duration<double, std::milli> (Clock::now() - start).count());
            REQUIRE (image.isValid());
        }
        std::cout << std::fixed << std::setprecision (2) << "field " << largestLabel << ' ' << width << ' ' << height << " top frames " << times.size() << ' '
                  << medianOf (times) << ' ' << *std::max_element (times.begin(), times.end()) << std::endl;
    }
    view.setLookAndFeel (nullptr);
}

// The slices of the field (LF-Step 7c; docs/wave-acoustics-benchmark.md
// 16): for each factory preset at Manual 200 Hz and Auto (48 kHz, the
// plug-in's thread count and budget), the low-frequency IR without and with
// the slices (generateWaveImpulseResponse: the room's run, the reference and
// the IR), five times each in turn, and the shortest of each. Then what the
// slices are: the frames, the blocks, the frequencies, the steps between the
// sums and their memory.
TEST_CASE ("Low band with and without the slices per factory preset", "[report][wave-slices]")
{
    using Mode = spatial::CrossoverMode;
    const spatial::WaveAcousticsEngine engine (spatial::WaveFieldBudget {}, SimulationManager::defaultWaveThreadCount());
    std::cout << "threads " << engine.threadCount() << '\n';
    std::cout << "preset mode crossover_hz f_max_hz cells steps frames frame_block level_block frequencies sum_interval recording_mib result_mib "
                 "without_ms with_ms increase_percent\n";
    for (const auto& preset : spatial::plugin::PresetManager::factoryPresets())
    {
        const auto base = spatial::plugin::applyPreset (spatial::plugin::defaultSimulationSettings(), preset);
        for (const auto& [name, settings] : { std::pair { "manual_200", withWave (base, Mode::manual, 200.0) },
                                              std::pair { "auto", withWave (base, Mode::automatic) } })
        {
            const auto plan = engine.plan (settings.scene, settings.irLengthSeconds, settings.waveAcoustics, 48000.0);
            const auto label = std::string ("\"") + preset.name.toStdString() + "\" " + name;
            if (! plan.proceeds)
            {
                std::cout << label << " not computed" << std::endl;
                continue;
            }
            auto with = plan.waveSettings;
            with.recordSlices = true;
            auto without = with;
            without.recordSlices = false;
            const auto estimate = spatial::estimateWaveField (*spatial::makeWaveFieldRequest (settings.scene, with));
            REQUIRE (estimate.has_value());

            std::vector<double> withoutMs;
            std::vector<double> withMs;
            std::shared_ptr<const spatial::WaveFieldSlices> slices;
            for (auto repeat = 0; repeat < 5; ++repeat)
                for (const auto record : { false, true })
                {
                    const auto start = Clock::now();
                    const auto response = spatial::generateWaveImpulseResponse (settings.scene, record ? with : without);
                    const auto ms = std::chrono::duration<double, std::milli> (Clock::now() - start).count();
                    REQUIRE (response.accepted);
                    (record ? withMs : withoutMs).push_back (ms);
                    if (record)
                        slices = response.slices;
                }
            REQUIRE (slices != nullptr);
            const auto shortestWithout = *std::min_element (withoutMs.begin(), withoutMs.end());
            const auto shortestWith = *std::min_element (withMs.begin(), withMs.end());
            constexpr double mib = 1024.0 * 1024.0;
            std::cout << std::fixed << std::setprecision (1) << label << ' ' << plan.report.crossoverHz << ' ' << with.maximumFrequencyHz << ' '
                      << estimate->grid.cellCount << ' ' << estimate->steps << ' ' << slices->frameTimesSeconds.size() << ' ' << slices->frameBlock << ' '
                      << slices->levelBlock << ' ' << slices->request.frequencies.size() << ' ' << slices->sumInterval << ' ' << std::setprecision (2)
                      << static_cast<double> (estimate->sliceRecordingBytes) / mib << ' ' << static_cast<double> (estimate->sliceResultBytes) / mib << ' '
                      << std::setprecision (1) << shortestWithout << ' ' << shortestWith << ' ' << std::setprecision (2)
                      << 100.0 * (shortestWith - shortestWithout) / shortestWithout << std::endl;
        }
    }
}
