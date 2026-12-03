#pragma once

#include "SimulationManager.h"
#include "WetProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <optional>

namespace spatial::plugin
{

// The parameter IDs (docs/dsp-design.md 5). Fixed once published.
namespace parameterIds
{
inline constexpr const char* mix = "mix";
inline constexpr const char* inputGain = "input_gain";
inline constexpr const char* outputGain = "output_gain";
inline constexpr const char* preDelay = "pre_delay";
inline constexpr const char* earlyLevel = "early_level";
inline constexpr const char* lateLevel = "late_level";
inline constexpr const char* lowCut = "low_cut";
inline constexpr const char* highCut = "high_cut";
inline constexpr const char* stereoWidth = "stereo_width";
inline constexpr const char* bypass = "bypass";
inline constexpr const char* wetSolo = "wet_solo";
} // namespace parameterIds

// Step 6: the reverb with the 11 DSP parameters. The space is fixed to room
// 03 of the listening set (defaultSimulationSettings) until the space
// editor and the presets (Steps 7 to 9).
//
// Supported bus layouts (docs/dsp-design.md section 2):
//   mono in -> mono out, mono in -> stereo out, stereo in -> stereo out.
class SpatialReverbProcessor final : public juce::AudioProcessor
{
public:
    SpatialReverbProcessor();
    // For tests: the simulation's time limits, stage hooks and pool.
    explicit SpatialReverbProcessor (SimulationManager::Options simulationOptions);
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
    // The IR length plus the pre-delay.
    double getTailLengthSeconds() const override;

    // The Bypass parameter is the host's bypass (docs/dsp-design.md 1).
    juce::AudioProcessorParameter* getBypassParameter() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    // The parameter values only, as the XML of the parameter tree. The full
    // state (the space, its format version) comes in Step 9
    // (docs/architecture.md 5).
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    [[nodiscard]] static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    juce::AudioProcessorValueTreeState& parameterState() noexcept { return parameters; }
    SimulationManager& simulation() noexcept { return simulationManager; }
    WetProcessor& wetProcessor() noexcept { return wet; }

    // The last offline wait's result (for tests and the log).
    [[nodiscard]] std::optional<SimulationManager::WaitResult> lastWaitResult() const noexcept;

private:
    [[nodiscard]] WetParameters readParameters() const noexcept;
    void handleWaitResult (SimulationManager::WaitResult result) noexcept;

    juce::AudioProcessorValueTreeState parameters;

    struct RawParameters
    {
        std::atomic<float>* mix = nullptr;
        std::atomic<float>* inputGain = nullptr;
        std::atomic<float>* outputGain = nullptr;
        std::atomic<float>* preDelay = nullptr;
        std::atomic<float>* earlyLevel = nullptr;
        std::atomic<float>* lateLevel = nullptr;
        std::atomic<float>* lowCut = nullptr;
        std::atomic<float>* highCut = nullptr;
        std::atomic<float>* stereoWidth = nullptr;
        std::atomic<float>* bypass = nullptr;
        std::atomic<float>* wetSolo = nullptr;
    } raw;

    // Declared before the manager, which uses its convolution engine: the
    // manager stops first.
    WetProcessor wet;
    SimulationManager simulationManager;

    std::atomic<double> irLengthSeconds { 0.0 };
    std::optional<AudioSpec> preparedSpec;

    // Audio side: after a failed offline wait the Wet stays silent while
    // this generation is the adopted one (docs/threading-model.md 5).
    std::optional<std::uint64_t> wetMutedWhileAdopted;
    std::atomic<int> lastWait { -1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpatialReverbProcessor)
};

} // namespace spatial::plugin
