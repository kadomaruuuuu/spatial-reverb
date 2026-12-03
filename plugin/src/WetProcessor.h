#pragma once

// The signal path of docs/dsp-design.md 1 around the convolution: Input Gain,
// the Dry path with its delay compensation, Pre-Delay, the two convolutions
// with Early and Late Level, Low Cut, High Cut, Stereo Width, Dry/Wet Mix,
// Wet Solo, Output Gain and Bypass. Real-time safe after prepare.

#include "ConvolutionEngine.h"
#include "RealtimeUtilities.h"

#include <juce_dsp/juce_dsp.h>

#include <cstdint>
#include <vector>

namespace spatial::plugin
{

// The DSP parameters (docs/dsp-design.md 5) in the units of the processor's
// parameters.
struct WetParameters
{
    float mixPercent = 30.0f;
    float inputGainDecibels = 0.0f;
    float outputGainDecibels = 0.0f;
    float preDelayMilliseconds = 0.0f;
    // -60 dB and below is silence.
    float earlyLevelDecibels = 0.0f;
    float lateLevelDecibels = 0.0f;
    float lowCutHz = 20.0f;
    float highCutHz = 20000.0f;
    float stereoWidthPercent = 100.0f;
    bool bypass = false;
    bool wetSolo = false;
};

class WetProcessor
{
public:
    static constexpr double smoothingSeconds = 0.020;
    static constexpr double maxPreDelaySeconds = 0.5;
    // A change of the pre-delay moves from the old read position to the new
    // one with a cross-fade of this length (docs/dsp-design.md 4).
    static constexpr double preDelayCrossfadeSeconds = 0.050;
    // The level at and below which Early and Late Level are silence.
    static constexpr float silentLevelDecibels = -60.0f;
    // The filters' cut-off frequencies are updated every this many samples.
    static constexpr int filterUpdateSamples = 16;

    WetProcessor() = default;

    ConvolutionEngine& convolution() noexcept { return engine; }
    const ConvolutionEngine& convolution() const noexcept { return engine; }

    // Allocates everything for the audio settings. numInputChannels is 1
    // or 2, numOutputChannels is 1 or 2 and not below numInputChannels.
    // parameters set the smoothed values without ramps. Not real-time safe.
    void prepare (double sampleRateHz, int maximumBlockSize, int numInputChannels, int numOutputChannels, const WetParameters& parameters);

    // Processes numSamples samples (any number, 0 included) in place:
    // channels[0 .. numInputChannels) hold the input, and every output
    // channel is written. minValidGeneration is passed to the convolution.
    // When wetEnabled is false the Wet signal fades out (after a failed
    // offline wait, docs/threading-model.md 5).
    void process (float* const* channels, int numSamples, const WetParameters& parameters, std::uint64_t minValidGeneration, bool wetEnabled) noexcept;

    // Clears the history of every delay line, filter and convolution.
    // Real-time safe.
    void reset() noexcept;

    // The processing latency to report to the host: 0 with the zero-latency
    // convolution (docs/dsp-design.md 4). The Dry path is delayed by the same
    // amount.
    [[nodiscard]] int latencySamples() const noexcept { return dryDelaySamples; }

    // The number of blocks silenced because the output had NaN or Inf
    // (docs/dsp-design.md 6).
    [[nodiscard]] int nonFiniteBlockCount() const noexcept { return nonFiniteBlocks; }

    // In debug builds a NaN or Inf in the output asserts (docs/dsp-design.md
    // 6). Tests that feed NaN on purpose turn it off.
    void setAssertOnNonFiniteOutput (bool shouldAssert) noexcept { assertOnNonFinite = shouldAssert; }

private:
    void processPiece (float* const* channels, int offset, int numSamples, const WetParameters& parameters, std::uint64_t minValidGeneration,
                       bool wetEnabled) noexcept;
    void setTargets (const WetParameters& parameters, bool wetEnabled) noexcept;
    void preDelay (int numSamples) noexcept;
    void filter (int numSamples) noexcept;
    [[nodiscard]] int preDelaySamplesFor (float milliseconds) const noexcept;

    ConvolutionEngine engine;

    double sampleRate = 48000.0;
    int maximumPiece = 0;
    int inputChannels = 0;
    int outputChannels = 0;

    // Smoothed values (linear gains, or log2 of the frequency).
    LinearRamp inputGain, outputGain, dryGain, wetGain, bypassGain, width, lowCutLog2, highCutLog2, wetOn;
    float earlyLevel = 1.0f, lateLevel = 1.0f;
    int filterCountdown = 0;

    // Dry delay compensation (0 samples with the current convolution).
    int dryDelaySamples = 0;
    std::vector<std::vector<float>> dryDelayLines;
    int dryDelayPosition = 0;

    // Pre-delay: a ring buffer per Wet channel, read at one or (during a
    // change) two positions.
    std::vector<std::vector<float>> preDelayLines;
    int preDelayLength = 1;
    int preDelayWrite = 0;
    int preDelayCurrent = 0;
    int preDelayNext = 0;
    int preDelayFadePosition = 0;
    int preDelayFadeLength = 1;
    int preDelayTarget = 0;
    bool preDelayFading = false;

    // 12 dB/oct (second order, Q = 1/sqrt(2)) on every Wet channel.
    juce::dsp::StateVariableTPTFilter<float> lowCut, highCut;
    float lowCutSetHz = 0.0f, highCutSetHz = 0.0f;

    // Work buffers [channel][sample] for one piece.
    std::vector<std::vector<float>> raw, gained, wetIn, wetOut;
    std::vector<float> gainCurve;
    std::vector<const float*> wetInPointers;
    std::vector<float*> wetOutPointers;

    int nonFiniteBlocks = 0;
    bool assertOnNonFinite = true;
};

} // namespace spatial::plugin
