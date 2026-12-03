#include "PluginProcessor.h"
#include "AudioThread.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cmath>
#include <memory>
#include <vector>

using spatial::plugin::SpatialReverbProcessor;

namespace
{

// Sets a parameter by its value in the parameter's own units.
void setParameter (SpatialReverbProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.parameterState().getParameter (id);
    REQUIRE (parameter != nullptr);
    parameter->setValueNotifyingHost (parameter->convertTo0to1 (value));
}

// Step 1 checked that the processor passed audio through. Since Step 6 it is
// a reverb; with Bypass on (set before prepareToPlay, so without the 20 ms
// cross-fade) it must still pass audio through bit for bit.
void bypass (SpatialReverbProcessor& processor)
{
    setParameter (processor, spatial::plugin::parameterIds::bypass, 1.0f);
}

struct Layout
{
    juce::AudioChannelSet input;
    juce::AudioChannelSet output;
};

juce::AudioProcessor::BusesLayout makeLayout (const Layout& layout)
{
    juce::AudioProcessor::BusesLayout result;
    result.inputBuses.add (layout.input);
    result.outputBuses.add (layout.output);
    return result;
}

// Deterministic test signal: a different sine per channel so that a channel
// mix-up is visible.
float testSample (int channel, int sampleIndex)
{
    const auto frequency = 0.01 + 0.003 * channel;
    return static_cast<float> (0.5 * std::sin (frequency * sampleIndex));
}

// Runs the input through the processor in blocks of the given sizes and
// returns the output. The output buffer has max(inputs, outputs) channels,
// as a host would provide for in-place processing.
juce::AudioBuffer<float> runBlocks (SpatialReverbProcessor& processor,
                                    const juce::AudioBuffer<float>& input,
                                    const std::vector<int>& blockSizes,
                                    int numOutputChannels)
{
    const auto numInputChannels = input.getNumChannels();
    const auto numChannels = std::max (numInputChannels, numOutputChannels);
    const auto totalSamples = input.getNumSamples();

    juce::AudioBuffer<float> output (numOutputChannels, totalSamples);
    juce::AudioBuffer<float> block (numChannels, std::max (1, *std::max_element (blockSizes.begin(), blockSizes.end())));
    juce::MidiBuffer midi;

    auto position = 0;
    auto blockIndex = 0u;

    while (position < totalSamples)
    {
        const auto size = std::min (blockSizes[blockIndex % blockSizes.size()], totalSamples - position);
        ++blockIndex;

        juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), numChannels, size);

        for (auto channel = 0; channel < numChannels; ++channel)
        {
            if (channel < numInputChannels)
                view.copyFrom (channel, 0, input, channel, position, size);
            else
                juce::FloatVectorOperations::fill (view.getWritePointer (channel), 12345.0f, size); // garbage
        }

        spatial::test::runAsAudioThread ([&] { processor.processBlock (view, midi); });

        for (auto channel = 0; channel < numOutputChannels; ++channel)
            output.copyFrom (channel, position, view, channel, 0, size);

        position += size;
    }

    return output;
}

juce::AudioBuffer<float> makeInput (int numChannels, int numSamples)
{
    juce::AudioBuffer<float> input (numChannels, numSamples);
    for (auto channel = 0; channel < numChannels; ++channel)
        for (auto i = 0; i < numSamples; ++i)
            input.setSample (channel, i, testSample (channel, i));
    return input;
}

// Pass-through must be bit-exact, so samples are compared by their bit
// patterns rather than with a tolerance.
bool bitIdentical (float a, float b)
{
    return std::bit_cast<std::uint32_t> (a) == std::bit_cast<std::uint32_t> (b);
}

bool channelsAreIdentical (const juce::AudioBuffer<float>& a, int channelA, const juce::AudioBuffer<float>& b, int channelB)
{
    if (a.getNumSamples() != b.getNumSamples())
        return false;

    const auto* x = a.getReadPointer (channelA);
    const auto* y = b.getReadPointer (channelB);

    for (auto i = 0; i < a.getNumSamples(); ++i)
        if (! bitIdentical (x[i], y[i]))
            return false;

    return true;
}

} // namespace

TEST_CASE ("The processor accepts only the documented bus layouts", "[plugin][layout]")
{
    SpatialReverbProcessor processor;

    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();
    const auto surround = juce::AudioChannelSet::create5point1();

    CHECK (processor.checkBusesLayoutSupported (makeLayout ({ mono, mono })));
    CHECK (processor.checkBusesLayoutSupported (makeLayout ({ mono, stereo })));
    CHECK (processor.checkBusesLayoutSupported (makeLayout ({ stereo, stereo })));

    CHECK_FALSE (processor.checkBusesLayoutSupported (makeLayout ({ stereo, mono })));
    CHECK_FALSE (processor.checkBusesLayoutSupported (makeLayout ({ surround, surround })));
    CHECK_FALSE (processor.checkBusesLayoutSupported (makeLayout ({ stereo, surround })));
}

TEST_CASE ("With Bypass on, audio passes through unchanged", "[plugin][passthrough]")
{
    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    const auto layout = GENERATE_COPY (Layout { mono, mono }, Layout { mono, stereo }, Layout { stereo, stereo });
    const auto sampleRate = GENERATE (44100.0, 48000.0, 96000.0);
    const auto blockSizes = GENERATE (std::vector<int> { 32 },
                                      std::vector<int> { 64 },
                                      std::vector<int> { 128 },
                                      std::vector<int> { 256 },
                                      std::vector<int> { 512 },
                                      std::vector<int> { 1024 },
                                      std::vector<int> { 1, 7, 0, 333, 1024, 2, 64 });

    CAPTURE (layout.input.getDescription(), layout.output.getDescription(), sampleRate, blockSizes);

    SpatialReverbProcessor processor;
    REQUIRE (processor.setBusesLayout (makeLayout (layout)));
    bypass (processor);

    const auto maximumBlockSize = *std::max_element (blockSizes.begin(), blockSizes.end());
    processor.setRateAndBufferSizeDetails (sampleRate, maximumBlockSize);
    processor.prepareToPlay (sampleRate, maximumBlockSize);

    const auto numInputs = layout.input.size();
    const auto numOutputs = layout.output.size();
    const auto input = makeInput (numInputs, 5000);

    const auto output = runBlocks (processor, input, blockSizes, numOutputs);

    for (auto channel = 0; channel < numOutputs; ++channel)
    {
        // A mono input feeds every output channel.
        const auto sourceChannel = numInputs == 1 ? 0 : channel;
        CAPTURE (channel, sourceChannel);
        CHECK (channelsAreIdentical (output, channel, input, sourceChannel));
    }

    CHECK (processor.getLatencySamples() == 0);
    processor.releaseResources();
}

TEST_CASE ("Silence in gives exact silence out", "[plugin][passthrough]")
{
    SpatialReverbProcessor processor;
    processor.setRateAndBufferSizeDetails (48000.0, 512);
    processor.prepareToPlay (48000.0, 512);

    juce::AudioBuffer<float> silence (2, 48000);
    silence.clear();

    const auto output = runBlocks (processor, silence, { 512 }, 2);

    for (auto channel = 0; channel < 2; ++channel)
        for (auto i = 0; i < output.getNumSamples(); ++i)
            REQUIRE (bitIdentical (output.getSample (channel, i), 0.0f));
}

TEST_CASE ("The processor reports no latency, and the IR length plus the pre-delay as its tail", "[plugin]")
{
    SpatialReverbProcessor processor;
    processor.prepareToPlay (48000.0, 256);

    // The zero-latency convolution (docs/dsp-design.md 4); room 03 has a 2 s
    // IR.
    CHECK (processor.getLatencySamples() == 0);
    CHECK (std::abs (processor.getTailLengthSeconds() - 2.0) < 1e-9);
    setParameter (processor, spatial::plugin::parameterIds::preDelay, 250.0f);
    CHECK (std::abs (processor.getTailLengthSeconds() - 2.25) < 1e-3);
    CHECK_FALSE (processor.acceptsMidi());
    CHECK_FALSE (processor.producesMidi());
    CHECK (processor.hasEditor());
}

TEST_CASE ("The processor can be created, used and destroyed repeatedly", "[plugin][lifecycle]")
{
    const auto input = makeInput (2, 4096);

    for (auto iteration = 0; iteration < 100; ++iteration)
    {
        auto processor = std::make_unique<SpatialReverbProcessor>();
        bypass (*processor);
        const auto sampleRate = std::array { 44100.0, 48000.0, 96000.0 }[static_cast<size_t> (iteration % 3)];
        processor->setRateAndBufferSizeDetails (sampleRate, 256);
        processor->prepareToPlay (sampleRate, 256);
        const auto output = runBlocks (*processor, input, { 256 }, 2);
        REQUIRE (channelsAreIdentical (output, 1, input, 1));
        processor->releaseResources();
    }
}

TEST_CASE ("prepareToPlay can be called again with a different sample rate and block size", "[plugin][lifecycle]")
{
    SpatialReverbProcessor processor;
    bypass (processor);
    const auto input = makeInput (2, 3000);

    for (const auto& [sampleRate, blockSize] : std::array { std::pair { 44100.0, 64 }, std::pair { 96000.0, 1024 }, std::pair { 48000.0, 32 } })
    {
        CAPTURE (sampleRate, blockSize);
        processor.setRateAndBufferSizeDetails (sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        const auto output = runBlocks (processor, input, { blockSize }, 2);
        CHECK (channelsAreIdentical (output, 0, input, 0));
        CHECK (channelsAreIdentical (output, 1, input, 1));
    }
}

TEST_CASE ("Saving and restoring the state does not fail", "[plugin][state]")
{
    SpatialReverbProcessor first;
    juce::MemoryBlock state;
    first.getStateInformation (state);

    SpatialReverbProcessor second;
    second.setStateInformation (state.getData(), static_cast<int> (state.getSize()));

    // Random bytes must not crash the processor either.
    const std::array<char, 7> garbage { 'n', 'o', 't', 'x', 'm', 'l', '\0' };
    second.setStateInformation (garbage.data(), static_cast<int> (garbage.size()));
    second.setStateInformation (nullptr, 0);

    SUCCEED ("state round trip completed");
}

TEST_CASE ("The real-time safety check is active in the rtsan build", "[plugin][rtsan]")
{
    // This test documents which builds check real-time safety: only the
    // rtsan preset (Clang RealtimeSanitizer) does. In that build, every
    // processBlock call in this file runs through runAsAudioThread.
#if defined(SPATIAL_RTSAN) && SPATIAL_RTSAN
    CHECK (spatial::test::realtimeSafetyIsChecked());
#else
    CHECK_FALSE (spatial::test::realtimeSafetyIsChecked());
#endif
}
