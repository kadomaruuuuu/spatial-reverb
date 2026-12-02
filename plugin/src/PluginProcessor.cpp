#include "PluginProcessor.h"

#include "PluginEditor.h"

namespace spatial::plugin
{

SpatialReverbProcessor::SpatialReverbProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

SpatialReverbProcessor::~SpatialReverbProcessor() = default;

void SpatialReverbProcessor::prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock)
{
    juce::ignoreUnused (sampleRate, maximumExpectedSamplesPerBlock);
    setLatencySamples (0);
}

void SpatialReverbProcessor::releaseResources()
{
}

bool SpatialReverbProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();

    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    return (input == mono && output == mono)
        || (input == mono && output == stereo)
        || (input == stereo && output == stereo);
}

void SpatialReverbProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused (midiMessages);
    const juce::ScopedNoDenormals noDenormals;

    const auto numInputs = getTotalNumInputChannels();
    const auto numOutputs = getTotalNumOutputChannels();
    const auto numSamples = buffer.getNumSamples();

    // The buffer is processed in place: the input channels already hold the
    // input. Output channels beyond the inputs hold undefined data and must
    // be written. A mono input feeds every output channel.
    for (auto channel = numInputs; channel < numOutputs; ++channel)
    {
        if (numInputs == 1)
            buffer.copyFrom (channel, 0, buffer, 0, 0, numSamples);
        else
            buffer.clear (channel, 0, numSamples);
    }
}

juce::AudioProcessorEditor* SpatialReverbProcessor::createEditor()
{
    return new SpatialReverbEditor (*this);
}

bool SpatialReverbProcessor::hasEditor() const
{
    return true;
}

const juce::String SpatialReverbProcessor::getName() const
{
    return "Spatial Reverb";
}

bool SpatialReverbProcessor::acceptsMidi() const
{
    return false;
}

bool SpatialReverbProcessor::producesMidi() const
{
    return false;
}

bool SpatialReverbProcessor::isMidiEffect() const
{
    return false;
}

double SpatialReverbProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int SpatialReverbProcessor::getNumPrograms()
{
    return 1;
}

int SpatialReverbProcessor::getCurrentProgram()
{
    return 0;
}

void SpatialReverbProcessor::setCurrentProgram (int index)
{
    juce::ignoreUnused (index);
}

const juce::String SpatialReverbProcessor::getProgramName (int index)
{
    juce::ignoreUnused (index);
    return {};
}

void SpatialReverbProcessor::changeProgramName (int index, const juce::String& newName)
{
    juce::ignoreUnused (index, newName);
}

void SpatialReverbProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    // No state yet. The state format and its version are defined in Step 9
    // (docs/architecture.md section 5).
    juce::ignoreUnused (destData);
}

void SpatialReverbProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    juce::ignoreUnused (data, sizeInBytes);
}

} // namespace spatial::plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new spatial::plugin::SpatialReverbProcessor();
}
