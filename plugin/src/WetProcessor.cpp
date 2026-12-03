#include "WetProcessor.h"

#include <algorithm>
#include <cmath>

namespace spatial::plugin
{

namespace
{
int samplesFor (double seconds, double sampleRateHz) noexcept
{
    return std::max (1, static_cast<int> (std::lround (seconds * sampleRateHz)));
}

float gainFor (float decibels) noexcept
{
    return juce::Decibels::decibelsToGain (decibels);
}

float levelFor (float decibels) noexcept
{
    // -60 dB and below is silence (docs/dsp-design.md 5).
    return decibels <= WetProcessor::silentLevelDecibels ? 0.0f : juce::Decibels::decibelsToGain (decibels);
}

bool isAllFinite (const float* samples, int numSamples) noexcept
{
    for (int i = 0; i < numSamples; ++i)
        if (! std::isfinite (samples[i]))
            return false;
    return true;
}
} // namespace

int WetProcessor::preDelaySamplesFor (float milliseconds) const noexcept
{
    const auto seconds = std::clamp (static_cast<double> (milliseconds) / 1000.0, 0.0, maxPreDelaySeconds);
    return std::clamp (static_cast<int> (std::lround (seconds * sampleRate)), 0, preDelayLength - 1);
}

void WetProcessor::prepare (double sampleRateHz, int maximumBlockSize, int numInputChannels, int numOutputChannels, const WetParameters& parameters)
{
    sampleRate = sampleRateHz;
    maximumPiece = std::max (1, maximumBlockSize);
    outputChannels = std::clamp (numOutputChannels, 1, 2);
    inputChannels = std::clamp (numInputChannels, 1, outputChannels);

    engine.prepare (sampleRateHz, maximumPiece, outputChannels);

    const auto rampSamples = samplesFor (smoothingSeconds, sampleRateHz);
    for (auto* ramp : { &inputGain, &outputGain, &dryGain, &wetGain, &bypassGain, &width, &lowCutLog2, &highCutLog2, &wetOn })
        ramp->reset (rampSamples, 0.0f);

    const auto channels = static_cast<std::size_t> (outputChannels);
    const auto piece = static_cast<std::size_t> (maximumPiece);

    dryDelaySamples = 0;
    dryDelayLines.assign (channels, std::vector<float> (static_cast<std::size_t> (dryDelaySamples) + 1, 0.0f));
    dryDelayPosition = 0;

    preDelayLength = static_cast<int> (std::ceil (maxPreDelaySeconds * sampleRateHz)) + 1;
    preDelayLines.assign (channels, std::vector<float> (static_cast<std::size_t> (preDelayLength), 0.0f));
    preDelayWrite = 0;
    preDelayFadeLength = samplesFor (preDelayCrossfadeSeconds, sampleRateHz);
    preDelayFading = false;
    preDelayFadePosition = 0;

    const juce::dsp::ProcessSpec spec { sampleRateHz, static_cast<juce::uint32> (maximumPiece), static_cast<juce::uint32> (outputChannels) };
    lowCut.setType (juce::dsp::StateVariableTPTFilterType::highpass);
    highCut.setType (juce::dsp::StateVariableTPTFilterType::lowpass);
    lowCut.setResonance (1.0f / std::sqrt (2.0f));
    highCut.setResonance (1.0f / std::sqrt (2.0f));
    lowCut.prepare (spec);
    highCut.prepare (spec);
    lowCutSetHz = highCutSetHz = 0.0f;
    filterCountdown = 0;

    for (auto* buffers : { &raw, &gained, &wetIn, &wetOut })
        buffers->assign (channels, std::vector<float> (piece, 0.0f));
    gainCurve.assign (piece, 0.0f);
    wetInPointers.resize (channels);
    wetOutPointers.resize (channels);
    for (std::size_t channel = 0; channel < channels; ++channel)
    {
        wetInPointers[channel] = wetIn[channel].data();
        wetOutPointers[channel] = wetOut[channel].data();
    }

    // Start at the parameters' values, without ramps.
    setTargets (parameters, true);
    for (auto* ramp : { &inputGain, &outputGain, &dryGain, &wetGain, &bypassGain, &width, &lowCutLog2, &highCutLog2, &wetOn })
        ramp->reset (rampSamples, ramp->targetValue());
    preDelayCurrent = preDelayNext = preDelayTarget;
    nonFiniteBlocks = 0;
}

void WetProcessor::setTargets (const WetParameters& parameters, bool wetEnabled) noexcept
{
    const auto mix = std::clamp (parameters.mixPercent / 100.0f, 0.0f, 1.0f);
    inputGain.setTarget (gainFor (parameters.inputGainDecibels));
    outputGain.setTarget (gainFor (parameters.outputGainDecibels));
    dryGain.setTarget (parameters.wetSolo ? 0.0f : 1.0f - mix);
    wetGain.setTarget (parameters.wetSolo ? 1.0f : mix);
    bypassGain.setTarget (parameters.bypass ? 1.0f : 0.0f);
    width.setTarget (std::clamp (parameters.stereoWidthPercent / 100.0f, 0.0f, 2.0f));
    wetOn.setTarget (wetEnabled ? 1.0f : 0.0f);

    // The filters stay below the Nyquist frequency (JUCE's filter requires
    // it, and the high cut at 20 kHz is close to it at 44.1 kHz).
    const auto highestHz = static_cast<float> (0.49 * sampleRate);
    lowCutLog2.setTarget (std::log2 (std::clamp (parameters.lowCutHz, 10.0f, highestHz)));
    highCutLog2.setTarget (std::log2 (std::clamp (parameters.highCutHz, 10.0f, highestHz)));

    earlyLevel = levelFor (parameters.earlyLevelDecibels);
    lateLevel = levelFor (parameters.lateLevelDecibels);
    preDelayTarget = preDelaySamplesFor (parameters.preDelayMilliseconds);
}

void WetProcessor::process (float* const* channels, int numSamples, const WetParameters& parameters, std::uint64_t minValidGeneration,
                            bool wetEnabled) noexcept
{
    jassert (maximumPiece > 0);
    if (numSamples <= 0 || maximumPiece == 0)
        return;

    setTargets (parameters, wetEnabled);
    for (int offset = 0; offset < numSamples; offset += maximumPiece)
        processPiece (channels, offset, std::min (maximumPiece, numSamples - offset), parameters, minValidGeneration, wetEnabled);
}

void WetProcessor::preDelay (int numSamples) noexcept
{
    if (! preDelayFading && preDelayTarget != preDelayCurrent)
    {
        preDelayNext = preDelayTarget;
        preDelayFadePosition = 0;
        preDelayFading = true;
    }

    for (int i = 0; i < numSamples; ++i)
    {
        const auto index = static_cast<std::size_t> (i);
        const auto readCurrent = static_cast<std::size_t> ((preDelayWrite - preDelayCurrent + preDelayLength) % preDelayLength);
        const auto readNext = static_cast<std::size_t> ((preDelayWrite - preDelayNext + preDelayLength) % preDelayLength);
        const auto fade = preDelayFading ? static_cast<float> (preDelayFadePosition) / static_cast<float> (preDelayFadeLength) : 0.0f;

        for (int channel = 0; channel < outputChannels; ++channel)
        {
            auto& line = preDelayLines[static_cast<std::size_t> (channel)];
            line[static_cast<std::size_t> (preDelayWrite)] = gained[static_cast<std::size_t> (channel)][index];
            const auto current = line[readCurrent];
            wetIn[static_cast<std::size_t> (channel)][index] = preDelayFading ? current + (line[readNext] - current) * fade : current;
        }

        preDelayWrite = (preDelayWrite + 1) % preDelayLength;
        if (preDelayFading && ++preDelayFadePosition >= preDelayFadeLength)
        {
            preDelayCurrent = preDelayNext;
            preDelayFading = false;
            // A change that came during the fade starts its own fade next.
            if (preDelayTarget != preDelayCurrent)
            {
                preDelayNext = preDelayTarget;
                preDelayFadePosition = 0;
                preDelayFading = true;
            }
        }
    }
}

void WetProcessor::filter (int numSamples) noexcept
{
    const auto highestHz = static_cast<float> (0.49 * sampleRate);
    for (int i = 0; i < numSamples; ++i)
    {
        const auto lowLog2 = lowCutLog2.next();
        const auto highLog2 = highCutLog2.next();
        if (--filterCountdown <= 0)
        {
            filterCountdown = filterUpdateSamples;
            const auto lowHz = std::clamp (std::exp2 (lowLog2), 10.0f, highestHz);
            const auto highHz = std::clamp (std::exp2 (highLog2), 10.0f, highestHz);
            if (std::abs (lowHz - lowCutSetHz) > 0.0f)
            {
                lowCut.setCutoffFrequency (lowHz);
                lowCutSetHz = lowHz;
            }
            if (std::abs (highHz - highCutSetHz) > 0.0f)
            {
                highCut.setCutoffFrequency (highHz);
                highCutSetHz = highHz;
            }
        }

        for (int channel = 0; channel < outputChannels; ++channel)
        {
            auto& sample = wetOut[static_cast<std::size_t> (channel)][static_cast<std::size_t> (i)];
            sample = highCut.processSample (channel, lowCut.processSample (channel, sample));
        }
    }
    lowCut.snapToZero();
    highCut.snapToZero();
}

void WetProcessor::processPiece (float* const* channels, int offset, int numSamples, const WetParameters&, std::uint64_t minValidGeneration,
                                 bool) noexcept
{
    const auto length = static_cast<std::size_t> (numSamples);

    // The input of every Wet channel: a mono input feeds both.
    for (int channel = 0; channel < outputChannels; ++channel)
    {
        const auto* source = channels[std::min (channel, inputChannels - 1)] + offset;
        std::copy_n (source, length, raw[static_cast<std::size_t> (channel)].begin());
    }

    // Input Gain, then the Wet path: Pre-Delay, the convolutions with Early
    // and Late Level, Low Cut, High Cut, Stereo Width.
    for (std::size_t i = 0; i < length; ++i)
        gainCurve[i] = inputGain.next();
    for (int channel = 0; channel < outputChannels; ++channel)
    {
        const auto index = static_cast<std::size_t> (channel);
        for (std::size_t i = 0; i < length; ++i)
            gained[index][i] = raw[index][i] * gainCurve[i];
    }

    preDelay (numSamples);
    engine.process (wetInPointers.data(), wetOutPointers.data(), numSamples, earlyLevel, lateLevel, minValidGeneration);
    filter (numSamples);

    if (outputChannels == 2)
    {
        // M = (L + R) / 2, S = (L - R) / 2, S times the width.
        auto* left = wetOut[0].data();
        auto* right = wetOut[1].data();
        for (std::size_t i = 0; i < length; ++i)
        {
            const auto amount = width.next();
            const auto mid = 0.5f * (left[i] + right[i]);
            const auto side = 0.5f * (left[i] - right[i]) * amount;
            left[i] = mid + side;
            right[i] = mid - side;
        }
    }

    // The Dry path: the input delayed like the Wet path's processing (0
    // samples now), with Input Gain. Bypass uses the delayed input without
    // the gain.
    if (dryDelaySamples > 0)
    {
        const auto lineLength = dryDelaySamples + 1;
        for (int channel = 0; channel < outputChannels; ++channel)
        {
            auto& line = dryDelayLines[static_cast<std::size_t> (channel)];
            auto position = dryDelayPosition;
            for (std::size_t i = 0; i < length; ++i)
            {
                line[static_cast<std::size_t> (position)] = raw[static_cast<std::size_t> (channel)][i];
                raw[static_cast<std::size_t> (channel)][i] = line[static_cast<std::size_t> ((position + 1) % lineLength)];
                position = (position + 1) % lineLength;
            }
        }
        dryDelayPosition = static_cast<int> ((static_cast<std::size_t> (dryDelayPosition) + length) % static_cast<std::size_t> (lineLength));
    }

    const auto fullyBypassed = ! bypassGain.isRamping() && bypassGain.value() >= 1.0f;
    for (std::size_t i = 0; i < length; ++i)
    {
        const auto dry = dryGain.next() * gainCurve[i];
        const auto wet = wetGain.next() * wetOn.next();
        const auto out = outputGain.next();
        const auto bypass = bypassGain.next();
        for (int channel = 0; channel < outputChannels; ++channel)
        {
            const auto index = static_cast<std::size_t> (channel);
            const auto input = raw[index][i];
            if (fullyBypassed)
            {
                // Bit-exact pass-through.
                channels[channel][static_cast<std::size_t> (offset) + i] = input;
                continue;
            }
            const auto processed = (input * dry + wetOut[index][i] * wet) * out;
            channels[channel][static_cast<std::size_t> (offset) + i] = processed + (input - processed) * bypass;
        }
    }

    // NaN or Inf: silence the block and clear every state
    // (docs/dsp-design.md 6).
    auto finite = true;
    for (int channel = 0; channel < outputChannels && finite; ++channel)
        finite = isAllFinite (channels[channel] + offset, numSamples);
    if (! finite)
    {
        for (int channel = 0; channel < outputChannels; ++channel)
            std::fill_n (channels[channel] + offset, numSamples, 0.0f);
        reset();
        ++nonFiniteBlocks;
        jassert (! assertOnNonFinite);
    }
}

void WetProcessor::reset() noexcept
{
    engine.reset();
    lowCut.reset();
    highCut.reset();
    for (auto& line : preDelayLines)
        std::fill (line.begin(), line.end(), 0.0f);
    for (auto& line : dryDelayLines)
        std::fill (line.begin(), line.end(), 0.0f);
}

} // namespace spatial::plugin
