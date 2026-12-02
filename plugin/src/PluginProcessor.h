#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace spatial::plugin
{

// Step 1: the processor only passes the input through. The reverb, its
// parameters and the saved state are added in Steps 6 and 9.
//
// Supported bus layouts (docs/dsp-design.md section 2):
//   mono in -> mono out, mono in -> stereo out, stereo in -> stereo out.
class SpatialReverbProcessor final : public juce::AudioProcessor
{
public:
    SpatialReverbProcessor();
    ~SpatialReverbProcessor() override;

    void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    using juce::AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbProcessor)
};

} // namespace spatial::plugin
