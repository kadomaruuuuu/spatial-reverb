// Tests of the processor as a reverb (Step 6): the 11 parameters, the Wet
// output of the simulated IR (from the first sample of an offline render),
// the offline wait in prepareToPlay and processBlock
// (docs/threading-model.md 5, tests 9 to 12), real-time
// processing while IRs switch, the state of the parameters, and destruction
// during a computation.
//
// Real-time processBlock calls run inside runAsAudioThread (checked by the
// rtsan build). The offline calls do not: waiting is their documented
// exception.

#include "AudioThread.h"
#include "PluginProcessor.h"
#include "TestTimeLimits.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/ReflectionRenderer.h>
#include <spatial/RiecKemar080.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

using spatial::plugin::SimulationManager;
using spatial::plugin::SimulationSettings;
using spatial::plugin::SpatialReverbProcessor;
using Stage = SimulationManager::Stage;
using WaitResult = SimulationManager::WaitResult;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace ids = spatial::plugin::parameterIds;

namespace
{

constexpr double rateHz = 48000.0;
constexpr int blockSize = 512;

SimulationSettings quickSettings (spatial::PlaybackMode playback = spatial::PlaybackMode::speakers)
{
    auto settings = spatial::plugin::defaultSimulationSettings();
    settings.quality = spatial::SimulationQuality::draft;
    settings.irLengthSeconds = 0.3;
    settings.playback = playback;
    return settings;
}

SimulationSettings smallerRoom()
{
    auto settings = quickSettings();
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (*spatial::findPresetMaterial ("plasterboard"));
    settings.scene = spatial::applyPositionConstraints (
        spatial::SimulationScene { spatial::RoomModel ({ 5.0, 4.0, 3.0 }, materials), settings.scene.source, settings.scene.listener, settings.scene.medium });
    return settings;
}

SimulationManager::Options testOptions (SimulationManager::StageHook hook = {})
{
    SimulationManager::Options options;
    // Not a test of the limits (TestTimeLimits.h).
    options.timeouts.stage = spatial::test::generousLimit;
    options.timeouts.convolverPreparation = spatial::test::generousLimit;
    options.stageHook = std::move (hook);
    options.assertOnDesignErrors = false;
    return options;
}

void setParameter (SpatialReverbProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.parameterState().getParameter (id);
    REQUIRE (parameter != nullptr);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

// Prepares the processor offline, which waits for the IR (stage 2).
void prepareOffline (SpatialReverbProcessor& processor, const SimulationSettings& settings)
{
    processor.simulation().setSettings (settings);
    processor.setRateAndBufferSizeDetails (rateHz, blockSize);
    processor.setNonRealtime (true);
    processor.prepareToPlay (rateHz, blockSize);
}

// Processes one block of the given channels in place.
void processBlock (SpatialReverbProcessor& processor, juce::AudioBuffer<float>& buffer, bool realtime)
{
    juce::MidiBuffer midi;
    if (realtime)
        spatial::test::runAsAudioThread ([&] { processor.processBlock (buffer, midi); });
    else
        processor.processBlock (buffer, midi);
}

juce::AudioBuffer<float> silence (int numSamples)
{
    juce::AudioBuffer<float> buffer (2, numSamples);
    buffer.clear();
    return buffer;
}

double seconds (Clock::time_point start)
{
    return std::chrono::duration<double> (Clock::now() - start).count();
}

std::uint64_t adopted (SpatialReverbProcessor& processor)
{
    return processor.wetProcessor().convolution().adoptedGeneration();
}

// The Wet output that an impulse should give with the settings (48 kHz,
// headphones or speakers, Mix 100 %, the other parameters at their
// defaults): the IR computed here on one thread, without the direct sound,
// through the same filters (Low Cut 20 Hz, High Cut 20 kHz). At most
// numSamples long.
std::array<std::vector<float>, 2> expectedImpulseWet (const SimulationSettings& settings, std::size_t numSamples)
{
    const auto scene = settings.scene;
    const auto rayTracing = spatial::plugin::makeRayTracingSettings (settings);
    const auto traced = spatial::traceRays (scene, rayTracing);
    spatial::ImpulseResponseSettings irSettings;
    irSettings.sampleRateHz = rateHz;
    irSettings.playback = settings.playback;
    if (settings.playback == spatial::PlaybackMode::headphones)
    {
        auto hrtf = spatial::prepareBinauralHrtf (spatial::hrtfdata::riecKemar080(), rateHz);
        REQUIRE (hrtf.has_value());
        irSettings.hrtf = std::make_shared<const spatial::BinauralHrtf> (std::move (*hrtf));
    }
    const spatial::RayTracer tracer (scene, rayTracing);
    const auto response = spatial::generateImpulseResponse (scene, tracer.settings(), traced.histogram, irSettings);
    REQUIRE (response.accepted);

    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
    lowCut.setType (juce::dsp::StateVariableTPTFilterType::highpass);
    highCut.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
    lowCut.prepare ({ rateHz, 1, 2 });
    highCut.prepare ({ rateHz, 1, 2 });
    lowCut.setCutoffFrequency (20.0f);
    highCut.setCutoffFrequency (20000.0f);

    const std::array irChannels { spatial::IrChannel::left, spatial::IrChannel::right };
    std::array<std::vector<float>, 2> expected;
    for (int channel = 0; channel < 2; ++channel)
        expected[static_cast<std::size_t> (channel)] = spatial::combineParts (response, irChannels[static_cast<std::size_t> (channel)], false);
    const auto length = std::min (expected[0].size(), numSamples);
    for (auto& channel : expected)
        channel.resize (length);
    for (std::size_t i = 0; i < length; ++i)
        for (int channel = 0; channel < 2; ++channel)
        {
            auto& sample = expected[static_cast<std::size_t> (channel)][i];
            sample = highCut.processSample (channel, lowCut.processSample (channel, sample));
        }
    return expected;
}

// The error of a channel of output from sample start on against expected,
// in dB of the energy of expected (which must not be silent).
double errorDecibels (const juce::AudioBuffer<float>& output, int channel, int start, const std::vector<float>& expected)
{
    double error = 0.0, energy = 0.0;
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto want = static_cast<double> (expected[i]);
        const auto got = static_cast<double> (output.getSample (channel, start + static_cast<int> (i)));
        error += (got - want) * (got - want);
        energy += want * want;
    }
    CAPTURE (channel, energy);
    REQUIRE (energy > 0.0);
    return 10.0 * std::log10 (std::max (error, 1e-300) / energy);
}

} // namespace

TEST_CASE ("The processor has the 11 DSP parameters with fixed IDs, and Bypass is the host's bypass", "[plugin][parameters]")
{
    SpatialReverbProcessor processor;
    const std::vector<std::pair<const char*, std::pair<float, float>>> ranges {
        { ids::mix, { 0.0f, 100.0f } },         { ids::inputGain, { -24.0f, 24.0f } }, { ids::outputGain, { -24.0f, 24.0f } },
        { ids::preDelay, { 0.0f, 500.0f } },    { ids::earlyLevel, { -60.0f, 12.0f } }, { ids::lateLevel, { -60.0f, 12.0f } },
        { ids::lowCut, { 20.0f, 1000.0f } },    { ids::highCut, { 1000.0f, 20000.0f } }, { ids::stereoWidth, { 0.0f, 200.0f } },
    };
    for (const auto& [id, range] : ranges)
    {
        CAPTURE (id);
        auto* parameter = dynamic_cast<juce::AudioParameterFloat*> (processor.parameterState().getParameter (id));
        REQUIRE (parameter != nullptr);
        CHECK (std::abs (parameter->getNormalisableRange().start - range.first) < 1e-6f);
        CHECK (std::abs (parameter->getNormalisableRange().end - range.second) < 1e-6f);
        CHECK (parameter->isAutomatable());
    }
    for (const auto* id : { ids::bypass, ids::wetSolo })
        CHECK (dynamic_cast<juce::AudioParameterBool*> (processor.parameterState().getParameter (id)) != nullptr);
    CHECK (processor.getParameters().size() == 11);
    CHECK (processor.getBypassParameter() == processor.parameterState().getParameter (ids::bypass));

    // Defaults (docs/dsp-design.md 5).
    const auto value = [&] (const char* id) { return processor.parameterState().getRawParameterValue (id)->load(); };
    CHECK (std::abs (value (ids::mix) - 30.0f) < 1e-3f);
    CHECK (std::abs (value (ids::inputGain)) < 1e-6f);
    CHECK (std::abs (value (ids::preDelay)) < 1e-6f);
    CHECK (std::abs (value (ids::stereoWidth) - 100.0f) < 1e-3f);
    CHECK (std::abs (value (ids::lowCut) - 20.0f) < 1e-3f);
    CHECK (std::abs (value (ids::highCut) - 20000.0f) < 1e-2f);
    CHECK (value (ids::bypass) < 0.5f);
    CHECK (value (ids::wetSolo) < 0.5f);
}

TEST_CASE ("The parameter values survive saving and restoring the state", "[plugin][state]")
{
    SpatialReverbProcessor first;
    setParameter (first, ids::mix, 62.0f);
    setParameter (first, ids::preDelay, 120.0f);
    setParameter (first, ids::wetSolo, 1.0f);
    juce::MemoryBlock state;
    first.getStateInformation (state);

    SpatialReverbProcessor second;
    second.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    CHECK (std::abs (second.parameterState().getRawParameterValue (ids::mix)->load() - 62.0f) < 0.01f);
    CHECK (std::abs (second.parameterState().getRawParameterValue (ids::preDelay)->load() - 120.0f) < 0.01f);
    CHECK (second.parameterState().getRawParameterValue (ids::wetSolo)->load() > 0.5f);
}

TEST_CASE ("The Wet output of an impulse is the simulated IR of the room, through the filters", "[plugin][reverb]")
{
    const auto settings = quickSettings (spatial::PlaybackMode::headphones);
    SpatialReverbProcessor processor (testOptions());
    prepareOffline (processor, settings);
    REQUIRE (processor.lastWaitResult() == WaitResult::ready);
    const auto timings = processor.simulation().lastTimings();
    std::printf ("first request (Draft, 0.3 s IR, headphones, HRTF included): ray tracing %.1f ms, IR %.1f ms, convolver %.1f ms\n",
                 timings.rayTracingSeconds * 1000.0, timings.impulseResponseSeconds * 1000.0, timings.convolverPreparationSeconds * 1000.0);
    processor.setNonRealtime (false);
    setParameter (processor, ids::mix, 100.0f);

    // Silence through the 30 ms fade-in of the IR and the 20 ms Mix ramp,
    // then an impulse.
    constexpr int start = 4 * blockSize;
    const auto totalSamples = start + static_cast<int> (0.4 * rateHz);
    juce::AudioBuffer<float> output (2, totalSamples);
    for (int position = 0; position < totalSamples; position += blockSize)
    {
        auto block = silence (blockSize);
        if (position == start)
        {
            block.setSample (0, 0, 1.0f);
            block.setSample (1, 0, 1.0f);
        }
        processBlock (processor, block, true);
        for (int channel = 0; channel < 2; ++channel)
            output.copyFrom (channel, position, block, channel, 0, std::min (blockSize, totalSamples - position));
    }

    const auto expected = expectedImpulseWet (settings, static_cast<std::size_t> (totalSamples - start));
    for (int channel = 0; channel < 2; ++channel)
    {
        const auto errorDb = errorDecibels (output, channel, start, expected[static_cast<std::size_t> (channel)]);
        std::printf ("impulse through the processor, channel %d: error %.1f dB against the IR\n", channel, errorDb);
        CHECK (errorDb < -90.0);
        // Nothing before the impulse.
        CHECK (output.getMagnitude (channel, 0, start) <= 0.0f);
    }
}

TEST_CASE ("Offline: an impulse at the first sample of a render has its whole Wet output", "[plugin][offline][reverb]")
{
    // The offline wait ends before the first block, in prepareToPlay or (when
    // the host turns offline without preparing again) in processBlock. The
    // first IR then starts at full gain: a 30 ms fade-in of its input would
    // drop the first sample's reverberation and soften the first 30 ms.
    const auto settings = quickSettings (spatial::PlaybackMode::headphones);
    const auto totalSamples = static_cast<int> (0.4 * rateHz);
    const auto expected = expectedImpulseWet (settings, static_cast<std::size_t> (totalSamples));

    for (const auto waitInPrepare : { true, false })
    {
        CAPTURE (waitInPrepare);
        SpatialReverbProcessor processor (testOptions());
        // Mix 100 % before prepareToPlay, which sets it without a ramp.
        setParameter (processor, ids::mix, 100.0f);
        processor.simulation().setSettings (settings);
        processor.setRateAndBufferSizeDetails (rateHz, blockSize);
        processor.setNonRealtime (waitInPrepare);
        processor.prepareToPlay (rateHz, blockSize);
        if (waitInPrepare)
        {
            REQUIRE (processor.lastWaitResult() == WaitResult::ready);
        }
        else
        {
            REQUIRE (processor.lastWaitResult() == std::nullopt);
            processor.setNonRealtime (true);
        }

        juce::AudioBuffer<float> output (2, totalSamples);
        for (int position = 0; position < totalSamples; position += blockSize)
        {
            auto block = silence (blockSize);
            if (position == 0)
            {
                block.setSample (0, 0, 1.0f);
                block.setSample (1, 0, 1.0f);
            }
            processBlock (processor, block, false);
            if (position == 0)
                REQUIRE (processor.lastWaitResult() == WaitResult::ready);
            for (int channel = 0; channel < 2; ++channel)
                output.copyFrom (channel, position, block, channel, 0, std::min (blockSize, totalSamples - position));
        }

        for (int channel = 0; channel < 2; ++channel)
        {
            const auto errorDb = errorDecibels (output, channel, 0, expected[static_cast<std::size_t> (channel)]);
            std::printf ("impulse at the first sample, offline (wait in %s), channel %d: error %.1f dB against the IR\n",
                         waitInPrepare ? "prepareToPlay" : "processBlock", channel, errorDb);
            CHECK (errorDb < -90.0);
        }
    }
}

TEST_CASE ("At 44.1, 48 and 96 kHz the Wet output has the same decay and level", "[plugin][reverb]")
{
    // prepareToPlay with another sample rate makes the IR again from the
    // cached ray tracing (docs/dsp-design.md 7). The decay (T20 of the
    // Schroeder curve of an impulse's Wet output) and the level must not
    // depend on the rate. The IR keeps its frequency response at every rate
    // (docs/acoustic-model.md 5), so the energy of the response to a
    // one-sample impulse goes as 1/fs (Parseval); the level compared is
    // that energy times fs.
    auto settings = quickSettings();
    settings.irLengthSeconds = 1.0;
    SpatialReverbProcessor processor (testOptions());

    std::vector<double> decays, energies;
    for (const auto sampleRateHz : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sampleRateHz);
        processor.simulation().setSettings (settings);
        processor.setRateAndBufferSizeDetails (sampleRateHz, blockSize);
        processor.setNonRealtime (true);
        processor.prepareToPlay (sampleRateHz, blockSize);
        REQUIRE (processor.lastWaitResult() == WaitResult::ready);
        processor.setNonRealtime (false);
        setParameter (processor, ids::mix, 100.0f);

        // Silence through the fades, then an impulse and 1.2 s.
        const auto start = 8 * blockSize;
        const auto total = start + static_cast<int> (1.2 * sampleRateHz);
        std::vector<double> energy (static_cast<std::size_t> (total - start), 0.0);
        for (int position = 0; position < total; position += blockSize)
        {
            auto block = silence (blockSize);
            if (position == start)
            {
                block.setSample (0, 0, 1.0f);
                block.setSample (1, 0, 1.0f);
            }
            processBlock (processor, block, true);
            for (int i = 0; i < blockSize; ++i)
                if (position + i >= start && position + i < total)
                    for (int channel = 0; channel < 2; ++channel)
                        energy[static_cast<std::size_t> (position + i - start)] += std::pow (static_cast<double> (block.getSample (channel, i)), 2.0);
        }

        // Schroeder's backward integration; T20 from -5 to -25 dB, times 3.
        std::vector<double> curve (energy.size());
        auto sum = 0.0;
        for (auto i = energy.size(); i-- > 0;)
            curve[i] = (sum += energy[i]);
        const auto timeAt = [&] (double decibels) {
            const auto limit = curve[0] * std::pow (10.0, decibels / 10.0);
            for (std::size_t i = 0; i < curve.size(); ++i)
                if (curve[i] <= limit)
                    return static_cast<double> (i) / sampleRateHz;
            return std::numeric_limits<double>::infinity();
        };
        decays.push_back (3.0 * (timeAt (-25.0) - timeAt (-5.0)));
        energies.push_back (10.0 * std::log10 (curve[0] * sampleRateHz));
        std::printf ("rate %.0f Hz: T20 x 3 = %.3f s, energy x fs %.2f dB\n", sampleRateHz, decays.back(), energies.back());
    }

    for (std::size_t i = 1; i < decays.size(); ++i)
    {
        CHECK (std::abs (decays[i] / decays[1] - 1.0) < 0.05);
        CHECK (std::abs (energies[i] - energies[1]) < 0.5);
    }
}

TEST_CASE ("Offline test 9: in real time the processor never waits, and plays Dry until the IR is ready", "[plugin][offline]")
{
    SpatialReverbProcessor processor (testOptions ([] (Stage stage, const SimulationManager::StageContext& context) {
        if (stage == Stage::rayTracing)
            while (! context.shouldStop())
            {
                context.heartbeat();
                std::this_thread::sleep_for (5ms);
            }
        return true;
    }));
    processor.simulation().setSettings (quickSettings());
    processor.setRateAndBufferSizeDetails (rateHz, blockSize);
    processor.prepareToPlay (rateHz, blockSize);

    juce::AudioBuffer<float> block (2, blockSize);
    for (int i = 0; i < blockSize; ++i)
    {
        block.setSample (0, i, 0.5f);
        block.setSample (1, i, -0.25f);
    }
    const auto started = Clock::now();
    processBlock (processor, block, true);
    CHECK (seconds (started) < 0.05);
    CHECK (processor.lastWaitResult() == std::nullopt);
    // Mix 30 %: 70 % of the Dry signal, no Wet.
    CHECK (std::abs (block.getSample (0, 100) - 0.35f) < 1e-6f);
    CHECK (std::abs (block.getSample (1, 100) + 0.175f) < 1e-6f);
}

TEST_CASE ("Offline test 10: after a change, offline processing starts with the new IR", "[plugin][offline]")
{
    SpatialReverbProcessor processor (testOptions());
    prepareOffline (processor, quickSettings());
    REQUIRE (processor.lastWaitResult() == WaitResult::ready);
    const auto first = adopted (processor);

    processor.simulation().setSettings (smallerRoom());
    auto block = silence (blockSize);
    processBlock (processor, block, false);
    CHECK (processor.lastWaitResult() == WaitResult::ready);
    CHECK (adopted (processor) == processor.simulation().latestRequestedGeneration());
    CHECK (adopted (processor) > first);
}

TEST_CASE ("Offline test 11: a request with the same content ends the wait at once", "[plugin][offline]")
{
    SpatialReverbProcessor processor (testOptions());
    prepareOffline (processor, quickSettings());
    REQUIRE (processor.lastWaitResult() == WaitResult::ready);
    const auto built = processor.simulation().builtSlotCount();

    processor.simulation().setSettings (quickSettings());
    auto block = silence (blockSize);
    const auto started = Clock::now();
    processBlock (processor, block, false);
    CHECK (seconds (started) < 0.5);
    CHECK (processor.simulation().builtSlotCount() == built);
    CHECK (processor.simulation().completedGeneration() == processor.simulation().latestRequestedGeneration());
}

TEST_CASE ("Offline test 12: a change during an offline render switches at the next block with the input cross-fade", "[plugin][offline]")
{
    SpatialReverbProcessor processor (testOptions());
    prepareOffline (processor, quickSettings());
    REQUIRE (processor.lastWaitResult() == WaitResult::ready);
    const auto first = adopted (processor);

    juce::AudioBuffer<float> block (2, blockSize);
    for (int index = 0; index < 20; ++index)
    {
        if (index == 10)
            processor.simulation().setSettings (smallerRoom());
        for (int i = 0; i < blockSize; ++i)
        {
            block.setSample (0, i, 0.1f * std::sin (0.05f * static_cast<float> (index * blockSize + i)));
            block.setSample (1, i, block.getSample (0, i));
        }
        processBlock (processor, block, false);
        if (index < 10)
            REQUIRE (adopted (processor) == first);
        if (index == 10)
        {
            CHECK (adopted (processor) == processor.simulation().latestRequestedGeneration());
            // The old IR rings out beside the new one.
            CHECK (processor.wetProcessor().convolution().runningSlotCount() == 2);
        }
    }
}

TEST_CASE ("Offline test 13: an edit still waiting for its 250 ms is requested by an offline render, without the message loop", "[plugin][offline]")
{
    // The message loop never runs in this test, as when a host keeps the
    // message thread busy during a render: the processor's 250 ms timer
    // cannot request the edit.
    SpatialReverbProcessor processor (testOptions());
    processor.setSpaceSettingsNow (quickSettings());
    processor.setRateAndBufferSizeDetails (rateHz, blockSize);

    SECTION ("an edit before prepareToPlay")
    {
        processor.editSpaceSettings (smallerRoom());
        REQUIRE (processor.hasPendingSpaceRequest());
        processor.setNonRealtime (true);
        processor.prepareToPlay (rateHz, blockSize);
        CHECK (processor.lastWaitResult() == WaitResult::ready);
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        const auto offered = processor.simulation().offeredSettings();
        REQUIRE (offered.has_value());
        CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, processor.spaceSettings()));
        CHECK (adopted (processor) == processor.simulation().latestRequestedGeneration());
    }
    SECTION ("an edit just before the first block of a render")
    {
        processor.setNonRealtime (true);
        processor.prepareToPlay (rateHz, blockSize);
        REQUIRE (processor.lastWaitResult() == WaitResult::ready);
        const auto first = adopted (processor);

        processor.editSpaceSettings (smallerRoom());
        REQUIRE (processor.hasPendingSpaceRequest());
        auto block = silence (blockSize);
        processBlock (processor, block, false);
        CHECK (processor.lastWaitResult() == WaitResult::ready);
        CHECK_FALSE (processor.hasPendingSpaceRequest());
        CHECK (adopted (processor) > first);
        CHECK (adopted (processor) == processor.simulation().latestRequestedGeneration());
        const auto offered = processor.simulation().offeredSettings();
        REQUIRE (offered.has_value());
        CHECK (spatial::plugin::sameImpulseResponseInputs (*offered, processor.spaceSettings()));

        // The timer, when it runs later, requests nothing more.
        const auto requests = processor.simulation().latestRequestedGeneration();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (2 * SpatialReverbProcessor::spaceRequestDelayMilliseconds);
        CHECK (processor.simulation().latestRequestedGeneration() == requests);
    }
    SECTION ("in real time the edit waits for the timer")
    {
        processor.prepareToPlay (rateHz, blockSize);
        const auto requests = processor.simulation().latestRequestedGeneration();
        processor.editSpaceSettings (smallerRoom());
        auto block = silence (blockSize);
        // Inside runAsAudioThread: no lock, no copy (checked by rtsan).
        processBlock (processor, block, true);
        CHECK (processor.hasPendingSpaceRequest());
        CHECK (processor.simulation().latestRequestedGeneration() == requests);
    }
}

TEST_CASE ("After a failed offline wait, the Wet stays silent", "[plugin][offline]")
{
    SpatialReverbProcessor processor (testOptions ([] (Stage stage, const SimulationManager::StageContext&) { return stage != Stage::impulseResponse; }));
    prepareOffline (processor, quickSettings());
    CHECK (processor.lastWaitResult() == WaitResult::failed);
    CHECK (processor.simulation().status() == SimulationManager::Status::error);

    juce::AudioBuffer<float> block (2, blockSize);
    for (int i = 0; i < blockSize; ++i)
    {
        block.setSample (0, i, 0.5f);
        block.setSample (1, i, 0.5f);
    }
    processBlock (processor, block, false);
    CHECK (std::abs (block.getSample (0, 200) - 0.35f) < 1e-6f);
}

TEST_CASE ("In real time, new IRs are adopted and old ones returned on the audio thread without allocation", "[plugin][reverb]")
{
    SpatialReverbProcessor processor (testOptions());
    prepareOffline (processor, quickSettings());
    REQUIRE (processor.lastWaitResult() == WaitResult::ready);
    processor.setNonRealtime (false);

    juce::AudioBuffer<float> block (2, blockSize);
    auto settings = quickSettings();
    for (int change = 0; change < 3; ++change)
    {
        settings.scene.listener.orientation.yawDegrees += 20.0;
        processor.simulation().setSettings (settings);
        const auto deadline = Clock::now() + 20s;
        while (adopted (processor) != processor.simulation().latestRequestedGeneration() && Clock::now() < deadline)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                block.setSample (0, i, 0.01f * static_cast<float> (i % 7));
                block.setSample (1, i, 0.0f);
            }
            processBlock (processor, block, true);
            std::this_thread::sleep_for (1ms);
        }
        CHECK (adopted (processor) == processor.simulation().latestRequestedGeneration());
    }
    // Ring out the last switch; afterwards one slot plays.
    for (int i = 0; i < static_cast<int> (0.5 * rateHz) / blockSize; ++i)
    {
        block.clear();
        processBlock (processor, block, true);
    }
    CHECK (processor.wetProcessor().convolution().runningSlotCount() == 1);
}

TEST_CASE ("The processor can be destroyed during a computation", "[plugin][lifecycle]")
{
    for (const auto stage : { Stage::rayTracing, Stage::impulseResponse, Stage::convolverPreparation })
    {
        CAPTURE (static_cast<int> (stage));
        auto processor = std::make_unique<SpatialReverbProcessor> (testOptions ([stage] (Stage current, const SimulationManager::StageContext& context) {
            if (current == stage)
                while (! context.shouldStop())
                {
                    context.heartbeat();
                    std::this_thread::sleep_for (2ms);
                }
            return true;
        }));
        processor->simulation().setSettings (quickSettings());
        processor->setRateAndBufferSizeDetails (rateHz, blockSize);
        processor->prepareToPlay (rateHz, blockSize);
        const auto deadline = Clock::now() + 10s;
        while (processor->simulation().stage() != stage && Clock::now() < deadline)
            std::this_thread::sleep_for (1ms);
        REQUIRE (processor->simulation().stage() == stage);

        const auto started = Clock::now();
        processor.reset();
        CHECK (seconds (started) < 1.0);
    }
}
