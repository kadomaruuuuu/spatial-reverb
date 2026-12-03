// Tests of WetProcessor (docs/dsp-design.md 1, 2, 5, 6): the effect of each
// DSP parameter, the channel layouts, blocks of any length and the NaN and
// Inf safety. The IR is a hand-made slot with known impulses, so that the Wet
// signal is predictable. Audio-side calls run inside runAsAudioThread.

#include "AudioThread.h"
#include "WetProcessor.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

using spatial::plugin::WetImpulseResponse;
using spatial::plugin::WetParameters;
using spatial::plugin::WetProcessor;

namespace
{

constexpr double rateHz = 48000.0;
constexpr int blockSize = 256;
// Long enough for the 30 ms fade-in of the first IR.
constexpr int primeSamples = 4096;

using Channels = std::vector<std::vector<float>>;

// Exact comparisons without -Wfloat-equal: the bit patterns (+0 and -0
// differ; neither occurs in these tests).
bool sameBits (float a, float b)
{
    return std::bit_cast<std::uint32_t> (a) == std::bit_cast<std::uint32_t> (b);
}

bool isSilent (const std::vector<float>& samples)
{
    return std::all_of (samples.begin(), samples.end(), [] (float sample) { return sameBits (sample, 0.0f); });
}

// An IR of impulses: per channel, early[earlyDelay] = earlyGain and
// late[lateDelay] = lateGain.
WetImpulseResponse impulses (int numChannels, std::vector<float> earlyGains, int earlyDelay = 0, std::vector<float> lateGains = {}, int lateDelay = 0)
{
    WetImpulseResponse ir;
    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto index = static_cast<std::size_t> (channel);
        std::vector<float> early (static_cast<std::size_t> (earlyDelay) + 1, 0.0f);
        early.back() = index < earlyGains.size() ? earlyGains[index] : 0.0f;
        std::vector<float> late (static_cast<std::size_t> (lateDelay) + 1, 0.0f);
        late.back() = index < lateGains.size() ? lateGains[index] : 0.0f;
        ir.early.push_back (std::move (early));
        ir.late.push_back (std::move (late));
    }
    return ir;
}

Channels sine (int numChannels, int numSamples, double frequencyHz, float amplitude = 0.25f)
{
    Channels signal (static_cast<std::size_t> (numChannels), std::vector<float> (static_cast<std::size_t> (numSamples)));
    for (auto& channel : signal)
        for (int i = 0; i < numSamples; ++i)
            channel[static_cast<std::size_t> (i)] = amplitude * static_cast<float> (std::sin (2.0 * std::numbers::pi * frequencyHz * i / rateHz));
    return signal;
}

Channels noise (int numChannels, int numSamples)
{
    Channels signal (static_cast<std::size_t> (numChannels), std::vector<float> (static_cast<std::size_t> (numSamples)));
    std::uint32_t state = 12345;
    for (auto& channel : signal)
        for (auto& sample : channel)
        {
            state = state * 1664525u + 1013904223u;
            sample = static_cast<float> (state >> 8) / static_cast<float> (1u << 24) - 0.5f;
        }
    return signal;
}

struct Fixture
{
    Fixture (const WetImpulseResponse& ir, int numInputs, int numOutputs, const WetParameters& parameters)
        : inputs (numInputs), outputs (numOutputs)
    {
        processor.prepare (rateHz, blockSize, numInputs, numOutputs, parameters);
        auto slot = spatial::plugin::makeConvolutionSlot (ir, { rateHz, blockSize, numOutputs }, 1);
        REQUIRE (processor.convolution().offer (std::move (slot)) == nullptr);
        // Silence through the fade-in of the IR.
        render (Channels (static_cast<std::size_t> (numInputs), std::vector<float> (primeSamples, 0.0f)), parameters);
    }

    // Processes the input in blocks; changes(position) may change the
    // parameters before each block.
    Channels render (const Channels& input, WetParameters parameters, const std::vector<int>& lengths = { blockSize },
                     const std::function<void (int, WetParameters&)>& changes = {})
    {
        const auto numSamples = static_cast<int> (input[0].size());
        const auto numChannels = std::max (inputs, outputs);
        Channels buffer (static_cast<std::size_t> (numChannels), std::vector<float> (static_cast<std::size_t> (numSamples), 0.0f));
        for (int channel = 0; channel < inputs; ++channel)
            buffer[static_cast<std::size_t> (channel)] = input[static_cast<std::size_t> (channel)];

        std::vector<float*> pointers (static_cast<std::size_t> (numChannels));
        auto position = 0;
        auto index = 0u;
        while (position < numSamples)
        {
            const auto length = std::min (lengths[index++ % lengths.size()], numSamples - position);
            if (changes)
                changes (position, parameters);
            for (int channel = 0; channel < numChannels; ++channel)
                pointers[static_cast<std::size_t> (channel)] = buffer[static_cast<std::size_t> (channel)].data() + position;
            spatial::test::runAsAudioThread ([&] { processor.process (pointers.data(), length, parameters, 0, true); });
            position += length;
        }
        buffer.resize (static_cast<std::size_t> (outputs));
        return buffer;
    }

    WetProcessor processor;
    int inputs;
    int outputs;
};

// Renders the input with a fresh processor (the same IR and the same
// history every time).
Channels renderFresh (const WetImpulseResponse& ir, const Channels& input, const WetParameters& parameters, int numOutputs = 2)
{
    Fixture fixture (ir, static_cast<int> (input.size()), numOutputs, parameters);
    return fixture.render (input, parameters);
}

double rms (const std::vector<float>& signal, std::size_t from = 0)
{
    double sum = 0.0;
    for (auto i = from; i < signal.size(); ++i)
        sum += static_cast<double> (signal[i]) * signal[i];
    return std::sqrt (sum / static_cast<double> (signal.size() - from));
}

double decibels (double ratio)
{
    return 20.0 * std::log10 (std::max (ratio, 1e-30));
}

// Relative error of `actual` against `expected` in dB.
double errorDb (const std::vector<float>& actual, const std::vector<double>& expected, std::size_t from = 0)
{
    double error = 0.0, energy = 0.0;
    for (auto i = from; i < expected.size(); ++i)
    {
        const auto difference = static_cast<double> (actual[i]) - expected[i];
        error += difference * difference;
        energy += expected[i] * expected[i];
    }
    return 10.0 * std::log10 (std::max (error, 1e-300) / std::max (energy, 1e-300));
}

std::vector<double> scaled (const std::vector<float>& signal, double factor)
{
    std::vector<double> result (signal.size());
    for (std::size_t i = 0; i < signal.size(); ++i)
        result[i] = signal[i] * factor;
    return result;
}

WetParameters wetOnly()
{
    WetParameters parameters;
    parameters.mixPercent = 100.0f;
    return parameters;
}

} // namespace

TEST_CASE ("Wet processor: Mix 0 % gives the input unchanged, and Mix is a straight line between Dry and Wet", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 120, { 0.2f, 0.3f }, 900);
    const auto input = noise (2, 9600);

    WetParameters dryOnly;
    dryOnly.mixPercent = 0.0f;
    const auto dry = renderFresh (ir, input, dryOnly);
    CHECK (dry == input);

    const auto wet = renderFresh (ir, input, wetOnly());
    WetParameters half;
    half.mixPercent = 50.0f;
    const auto mixed = renderFresh (ir, input, half);
    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        std::vector<double> expected (input[channel].size());
        for (std::size_t i = 0; i < expected.size(); ++i)
            expected[i] = 0.5 * dry[channel][i] + 0.5 * wet[channel][i];
        CHECK (errorDb (mixed[channel], expected) < -100.0);
    }

    // Wet Solo: the Wet signal whatever Mix says.
    WetParameters solo;
    solo.mixPercent = 30.0f;
    solo.wetSolo = true;
    CHECK (renderFresh (ir, input, solo) == wet);
}

TEST_CASE ("Wet processor: Input Gain and Output Gain scale the output", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 50, { 0.2f, 0.3f }, 700);
    const auto input = noise (2, 9600);
    WetParameters plain;
    plain.mixPercent = 40.0f;
    const auto reference = renderFresh (ir, input, plain);

    for (const auto gain : { -12.0f, 6.0f })
    {
        CAPTURE (gain);
        auto withInput = plain;
        withInput.inputGainDecibels = gain;
        auto withOutput = plain;
        withOutput.outputGainDecibels = gain;
        const auto factor = std::pow (10.0, gain / 20.0);
        const auto viaInput = renderFresh (ir, input, withInput);
        const auto viaOutput = renderFresh (ir, input, withOutput);
        for (std::size_t channel = 0; channel < 2; ++channel)
        {
            CHECK (errorDb (viaInput[channel], scaled (reference[channel], factor)) < -100.0);
            CHECK (errorDb (viaOutput[channel], scaled (reference[channel], factor)) < -100.0);
        }
    }
}

TEST_CASE ("Wet processor: Early and Late Level scale their parts, and -60 dB silences one", "[plugin][wet]")
{
    const auto both = impulses (2, { 0.7f, 0.4f }, 50, { 0.2f, 0.3f }, 700);
    const auto earlyOnly = impulses (2, { 0.7f, 0.4f }, 50, { 0.0f, 0.0f }, 700);
    const auto lateHalf = impulses (2, { 0.0f, 0.0f }, 50, { 0.1f, 0.15f }, 700);
    const auto input = noise (2, 9600);

    auto noLate = wetOnly();
    noLate.lateLevelDecibels = -60.0f;
    auto halfLateNoEarly = wetOnly();
    halfLateNoEarly.earlyLevelDecibels = -60.0f;
    halfLateNoEarly.lateLevelDecibels = static_cast<float> (20.0 * std::log10 (0.5));

    const auto a = renderFresh (both, input, noLate);
    const auto b = renderFresh (earlyOnly, input, wetOnly());
    const auto c = renderFresh (both, input, halfLateNoEarly);
    const auto d = renderFresh (lateHalf, input, wetOnly());
    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        CHECK (errorDb (a[channel], scaled (b[channel], 1.0)) < -100.0);
        CHECK (errorDb (c[channel], scaled (d[channel], 1.0)) < -100.0);
    }
}

TEST_CASE ("Wet processor: Pre-Delay delays the Wet signal, and a change moves without a jump", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.8f, 0.6f }, 10, { 0.1f, 0.1f }, 300);
    const auto input = sine (2, 24000, 440.0);

    const auto direct = renderFresh (ir, input, wetOnly());
    auto delayed = wetOnly();
    delayed.preDelayMilliseconds = 10.0f;
    const auto late = renderFresh (ir, input, delayed);

    // 10 ms = 480 samples later (the filters are the same, so the shift is
    // exact once both have settled).
    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        std::vector<double> shifted (input[channel].size(), 0.0);
        for (std::size_t i = 480; i < shifted.size(); ++i)
            shifted[i] = direct[channel][i - 480];
        CHECK (errorDb (late[channel], shifted, 4800) < -90.0);
    }

    // A change during playback: a 50 ms cross-fade between the two read
    // positions, then the new delay.
    Fixture fixture (ir, 2, 2, wetOnly());
    const auto changed = fixture.render (input, wetOnly(), { blockSize }, [] (int position, WetParameters& parameters) {
        if (position >= 4096)
            parameters.preDelayMilliseconds = 10.0f;
    });
    const auto steadyFrom = std::size_t { 4096 + 2400 + 9600 };
    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        std::vector<double> expected (late[channel].begin(), late[channel].end());
        CHECK (errorDb (changed[channel], expected, steadyFrom) < -60.0);

        // No jump: the largest step between samples stays near that of the
        // steady 440 Hz signal.
        auto largestStep = 0.0f;
        for (std::size_t i = 1; i < changed[channel].size(); ++i)
            largestStep = std::max (largestStep, std::abs (changed[channel][i] - changed[channel][i - 1]));
        auto steadyStep = 0.0f;
        for (std::size_t i = 1; i < late[channel].size(); ++i)
            steadyStep = std::max (steadyStep, std::abs (late[channel][i] - late[channel][i - 1]));
        CHECK (largestStep < 1.5f * steadyStep);
    }
}

TEST_CASE ("Wet processor: Low Cut and High Cut filter the Wet signal at 12 dB/oct", "[plugin][wet]")
{
    const auto ir = impulses (2, { 1.0f, 1.0f });
    const auto level = [&] (double frequencyHz, float lowCutHz, float highCutHz) {
        auto parameters = wetOnly();
        parameters.lowCutHz = lowCutHz;
        parameters.highCutHz = highCutHz;
        const auto input = sine (2, 24000, frequencyHz);
        const auto output = renderFresh (ir, input, parameters);
        return decibels (rms (output[0], 9600) / rms (input[0], 9600));
    };

    // At the defaults a 1 kHz tone passes.
    CHECK (std::abs (level (1000.0, 20.0f, 20000.0f)) < 0.1);
    // One decade below the low cut and above the high cut: about -40 dB for
    // a second-order filter.
    CHECK (level (100.0, 1000.0f, 20000.0f) < -35.0);
    CHECK (level (10000.0, 20.0f, 1000.0f) < -35.0);
    // At the cut-off: -3 dB (Butterworth).
    CHECK (std::abs (level (1000.0, 1000.0f, 20000.0f) + 3.01) < 0.2);
    CHECK (std::abs (level (1000.0, 20.0f, 1000.0f) + 3.01) < 0.2);
}

TEST_CASE ("Wet processor: Stereo Width scales the side signal of the Wet output", "[plugin][wet]")
{
    // Left Wet = s, right Wet = 0.2 s: M = 0.6 s, S = 0.4 s.
    const auto ir = impulses (2, { 1.0f, 0.2f });
    const auto input = sine (2, 24000, 1000.0);
    const auto gains = [&] (float widthPercent) {
        auto parameters = wetOnly();
        parameters.stereoWidthPercent = widthPercent;
        const auto output = renderFresh (ir, input, parameters);
        // Signed gains against the input.
        double left = 0.0, right = 0.0, energy = 0.0;
        for (std::size_t i = 9600; i < input[0].size(); ++i)
        {
            left += static_cast<double> (output[0][i]) * input[0][i];
            right += static_cast<double> (output[1][i]) * input[0][i];
            energy += static_cast<double> (input[0][i]) * input[0][i];
        }
        return std::pair { left / energy, right / energy };
    };

    const auto [left100, right100] = gains (100.0f);
    CHECK (std::abs (left100 - 1.0) < 0.01);
    CHECK (std::abs (right100 - 0.2) < 0.01);
    const auto [left0, right0] = gains (0.0f);
    CHECK (std::abs (left0 - 0.6) < 0.01);
    CHECK (std::abs (right0 - 0.6) < 0.01);
    const auto [left200, right200] = gains (200.0f);
    CHECK (std::abs (left200 - 1.4) < 0.01);
    CHECK (std::abs (right200 + 0.2) < 0.01);
}

TEST_CASE ("Wet processor: Bypass cross-fades over 20 ms to the unchanged input", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 30, { 0.2f, 0.3f }, 600);
    const auto input = noise (2, 12000);
    Fixture fixture (ir, 2, 2, wetOnly());
    const auto output = fixture.render (input, wetOnly(), { blockSize }, [] (int position, WetParameters& parameters) {
        parameters.bypass = position >= 2048;
    });

    // Before: Wet only (differs from the input). From 2048 + 960 samples
    // on (the ramp, rounded up to the block): the input, bit for bit.
    CHECK_FALSE (sameBits (output[0][1000], input[0][1000]));
    for (std::size_t channel = 0; channel < 2; ++channel)
        for (std::size_t i = 2048 + 1024; i < input[channel].size(); ++i)
            REQUIRE (sameBits (output[channel][i], input[channel][i]));
}

TEST_CASE ("Wet processor: a parameter moved every block makes no click", "[plugin][wet]")
{
    // Each parameter jumps between two far values every block (5.3 ms,
    // shorter than the 20 ms smoothing). A click would be a step between
    // samples far larger than the steady signal's steps at either value.
    const auto ir = impulses (2, { 0.8f, 0.6f }, 10, { 0.3f, 0.2f }, 700);
    const auto input = sine (2, 48000, 440.0);

    struct Case
    {
        const char* name;
        std::function<void (WetParameters&, bool)> set;
    };
    const std::vector<Case> cases {
        { "mix", [] (WetParameters& p, bool high) { p.mixPercent = high ? 100.0f : 0.0f; } },
        { "input_gain", [] (WetParameters& p, bool high) { p.inputGainDecibels = high ? 12.0f : -24.0f; } },
        { "output_gain", [] (WetParameters& p, bool high) { p.outputGainDecibels = high ? 12.0f : -24.0f; } },
        { "pre_delay", [] (WetParameters& p, bool high) { p.preDelayMilliseconds = high ? 500.0f : 0.0f; } },
        { "early_level", [] (WetParameters& p, bool high) { p.earlyLevelDecibels = high ? 12.0f : -60.0f; } },
        { "late_level", [] (WetParameters& p, bool high) { p.lateLevelDecibels = high ? 12.0f : -60.0f; } },
        { "low_cut", [] (WetParameters& p, bool high) { p.lowCutHz = high ? 1000.0f : 20.0f; } },
        { "high_cut", [] (WetParameters& p, bool high) { p.highCutHz = high ? 20000.0f : 1000.0f; } },
        { "stereo_width", [] (WetParameters& p, bool high) { p.stereoWidthPercent = high ? 200.0f : 0.0f; } },
        { "bypass", [] (WetParameters& p, bool high) { p.bypass = high; } },
        { "wet_solo", [] (WetParameters& p, bool high) { p.wetSolo = high; } },
    };

    const auto largestStep = [] (const Channels& output, std::size_t from) {
        auto largest = 0.0f;
        for (const auto& channel : output)
            for (auto i = std::max<std::size_t> (from, 1); i < channel.size(); ++i)
                largest = std::max (largest, std::abs (channel[i] - channel[i - 1]));
        return largest;
    };

    for (const auto& item : cases)
    {
        CAPTURE (item.name);
        WetParameters low, high;
        low.mixPercent = high.mixPercent = 50.0f;
        item.set (low, false);
        item.set (high, true);
        // The steady steps at either value, after 0.6 s (Pre-Delay 500 ms
        // plus the late impulse).
        constexpr std::size_t steadyFrom = 28800;
        const auto steady = std::max (largestStep (renderFresh (ir, input, low), steadyFrom), largestStep (renderFresh (ir, input, high), steadyFrom));
        REQUIRE (steady > 0.0f);

        Fixture fixture (ir, 2, 2, low);
        const auto moved = fixture.render (input, low, { blockSize }, [&] (int position, WetParameters& parameters) {
            parameters = (position / blockSize) % 2 == 0 ? low : high;
        });
        const auto step = largestStep (moved, 0);
        CAPTURE (step, steady);
        CHECK (step < 1.5f * steady);
    }
}

TEST_CASE ("Wet processor: blocks of any length, 0 and above the maximum included, give the same output", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 30, { 0.2f, 0.3f }, 3000);
    const auto input = noise (2, 20000);
    auto parameters = wetOnly();
    parameters.mixPercent = 60.0f;
    parameters.preDelayMilliseconds = 7.0f;
    parameters.lowCutHz = 200.0f;
    parameters.highCutHz = 8000.0f;
    parameters.stereoWidthPercent = 140.0f;

    Fixture fixed (ir, 2, 2, parameters);
    const auto reference = fixed.render (input, parameters);
    Fixture varied (ir, 2, 2, parameters);
    const auto output = varied.render (input, parameters, { 1, 0, 255, 256, 700, 3, 0, 1000, 64 });
    for (std::size_t channel = 0; channel < 2; ++channel)
        CHECK (errorDb (output[channel], scaled (reference[channel], 1.0)) < -90.0);
}

TEST_CASE ("Wet processor: the three channel layouts", "[plugin][wet]")
{
    const auto input = noise (2, 9600);

    SECTION ("mono in, mono out: the mono IR")
    {
        const auto ir = impulses (1, { 0.5f }, 40);
        const auto output = renderFresh (ir, { input[0] }, wetOnly(), 1);
        REQUIRE (output.size() == 1);
        CHECK (rms (output[0], 4800) > 0.1 * rms (input[0]));
    }

    SECTION ("mono in, stereo out: the input feeds both IRs, the Dry signal is on both channels")
    {
        const auto ir = impulses (2, { 0.5f, -0.5f }, 40);
        WetParameters dryOnly;
        dryOnly.mixPercent = 0.0f;
        const auto dry = renderFresh (ir, { input[0] }, dryOnly, 2);
        CHECK (dry[0] == input[0]);
        CHECK (dry[1] == input[0]);

        const auto wet = renderFresh (ir, { input[0] }, wetOnly(), 2);
        for (std::size_t i = 0; i < wet[0].size(); ++i)
            REQUIRE (std::abs (wet[0][i] + wet[1][i]) < 1e-6f);
        CHECK (rms (wet[0], 4800) > 0.1 * rms (input[0]));
    }

    SECTION ("stereo in, stereo out: left goes through the left IR only (parallel stereo)")
    {
        const auto ir = impulses (2, { 0.5f, 0.5f }, 40);
        Channels leftOnly = input;
        std::fill (leftOnly[1].begin(), leftOnly[1].end(), 0.0f);
        const auto output = renderFresh (ir, leftOnly, wetOnly(), 2);
        CHECK (rms (output[0], 4800) > 0.1 * rms (input[0]));
        CHECK (isSilent (output[1]));
    }
}

TEST_CASE ("Wet processor: NaN or Inf in the output silences the block and clears every state", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 30, { 0.2f, 0.3f }, 600);
    Fixture fixture (ir, 2, 2, WetParameters {});
    fixture.processor.setAssertOnNonFiniteOutput (false);

    auto input = noise (2, 4096);
    input[0][1000] = std::numeric_limits<float>::quiet_NaN();
    input[1][3000] = std::numeric_limits<float>::infinity();
    const auto output = fixture.render (input, WetParameters {});

    CHECK (fixture.processor.nonFiniteBlockCount() == 2);
    // The blocks with the bad samples are silent; every sample is finite.
    for (std::size_t i = 768; i < 1024; ++i)
        REQUIRE (sameBits (output[0][i], 0.0f));
    for (const auto& channel : output)
        for (const auto sample : channel)
            REQUIRE (std::isfinite (sample));

    // Afterwards the processor works again: silence gives silence, a signal
    // gives a finite, non-silent output.
    const auto after = fixture.render (noise (2, 4096), WetParameters {});
    CHECK (rms (after[0]) > 0.0);
    CHECK (fixture.processor.nonFiniteBlockCount() == 2);
}

TEST_CASE ("Wet processor: silence in gives exact silence out, and the latency is 0", "[plugin][wet]")
{
    const auto ir = impulses (2, { 0.7f, 0.4f }, 30, { 0.2f, 0.3f }, 600);
    Fixture fixture (ir, 2, 2, WetParameters {});
    const auto output = fixture.render (Channels (2, std::vector<float> (48000, 0.0f)), WetParameters {});
    for (const auto& channel : output)
        CHECK (isSilent (channel));
    CHECK (fixture.processor.latencySamples() == 0);
}
