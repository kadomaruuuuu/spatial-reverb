// Tests of ConvolutionEngine (docs/dsp-design.md 3.4, docs/threading-model.md
// 3 and 4): the input-side cross-fade, the ring-out of the old IR, the
// fade-out of continuous switches, the generation checks and the return of
// the slots. Every call on the audio side runs inside runAsAudioThread, so
// the rtsan build checks it for allocations and locks.
//
// The engine runs at 8 kHz here so that the direct convolutions of the
// reference stay small: the cross-fade is 240 samples, the fade-out 800.

#include "AudioThread.h"
#include "ConvolutionEngine.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <random>
#include <vector>

using spatial::plugin::ConvolutionEngine;
using spatial::plugin::ConvolutionSlotPtr;
using spatial::plugin::SlotSpec;
using spatial::plugin::WetImpulseResponse;

namespace
{

constexpr double rateHz = 8000.0;
constexpr int blockSize = 64;
constexpr int crossfadeSamples = 240; // 30 ms
constexpr int fadeOutSamples = 800;   // 100 ms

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

std::vector<float> decayingNoise (std::size_t length, std::uint32_t seed, double timeConstantSamples)
{
    std::mt19937 random (seed);
    std::normal_distribution<float> normal (0.0f, 0.3f);
    std::vector<float> samples (length);
    for (std::size_t i = 0; i < length; ++i)
        samples[i] = normal (random) * static_cast<float> (std::exp (-static_cast<double> (i) / timeConstantSamples));
    return samples;
}

// Early: 200 samples; late: 1500 samples. Both channels differ.
WetImpulseResponse makeIr (std::uint32_t seed, int numChannels = 2)
{
    WetImpulseResponse ir;
    for (int channel = 0; channel < numChannels; ++channel)
    {
        const auto channelSeed = seed * 10u + static_cast<std::uint32_t> (channel);
        ir.early.push_back (decayingNoise (200, channelSeed, 80.0));
        ir.late.push_back (decayingNoise (1500, channelSeed + 5u, 400.0));
    }
    return ir;
}

ConvolutionSlotPtr makeSlot (const WetImpulseResponse& ir, std::uint64_t generation, int numChannels = 2, double sampleRateHz = rateHz)
{
    return spatial::plugin::makeConvolutionSlot (ir, SlotSpec { sampleRateHz, blockSize, numChannels }, generation);
}

std::vector<std::vector<float>> makeInput (int numChannels, int numSamples, std::uint32_t seed)
{
    std::mt19937 random (seed);
    std::uniform_real_distribution<float> uniform (-0.5f, 0.5f);
    std::vector<std::vector<float>> input (static_cast<std::size_t> (numChannels), std::vector<float> (static_cast<std::size_t> (numSamples)));
    for (auto& channel : input)
        for (auto& sample : channel)
            sample = uniform (random);
    return input;
}

// A linear ramp from `from` to `to` over `length` samples starting at `start`.
double ramp (int n, int start, int length, double from, double to)
{
    if (n < start)
        return from;
    if (n >= start + length)
        return to;
    return from + (to - from) * static_cast<double> (n - start) / static_cast<double> (length);
}

// One slot of the reference: the IR (early + late), its input gain and its
// output gain as functions of the sample index.
struct ReferenceSlot
{
    const WetImpulseResponse* ir = nullptr;
    std::function<double (int)> inputGain;
    std::function<double (int)> outputGain = [] (int) { return 1.0; };
};

std::vector<double> referenceOutput (const std::vector<std::vector<float>>& input, int channel, const std::vector<ReferenceSlot>& slots)
{
    const auto numSamples = static_cast<int> (input[static_cast<std::size_t> (channel)].size());
    std::vector<double> output (static_cast<std::size_t> (numSamples), 0.0);
    for (const auto& slot : slots)
    {
        const auto& early = slot.ir->early[static_cast<std::size_t> (channel)];
        const auto& late = slot.ir->late[static_cast<std::size_t> (channel)];
        std::vector<double> ir (std::max (early.size(), late.size()), 0.0);
        for (std::size_t k = 0; k < early.size(); ++k)
            ir[k] += early[k];
        for (std::size_t k = 0; k < late.size(); ++k)
            ir[k] += late[k];

        std::vector<double> gained (static_cast<std::size_t> (numSamples));
        for (int n = 0; n < numSamples; ++n)
            gained[static_cast<std::size_t> (n)] = input[static_cast<std::size_t> (channel)][static_cast<std::size_t> (n)] * slot.inputGain (n);

        for (int n = 0; n < numSamples; ++n)
        {
            double sum = 0.0;
            const auto taps = std::min<int> (static_cast<int> (ir.size()), n + 1);
            for (int k = 0; k < taps; ++k)
                sum += ir[static_cast<std::size_t> (k)] * gained[static_cast<std::size_t> (n - k)];
            output[static_cast<std::size_t> (n)] += sum * slot.outputGain (n);
        }
    }
    return output;
}

double relativeErrorDb (const std::vector<float>& actual, const std::vector<double>& expected)
{
    double error = 0.0, energy = 0.0;
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto difference = static_cast<double> (actual[i]) - expected[i];
        error += difference * difference;
        energy += expected[i] * expected[i];
    }
    return 10.0 * std::log10 (std::max (error, 1e-300) / std::max (energy, 1e-300));
}

// Runs blocks through the engine. Before the block that starts at sample
// `start`, beforeBlock(start) may offer slots. Records the running slot count
// after every block and the start of the block in which each generation was
// adopted.
struct Run
{
    std::vector<std::vector<float>> output;
    std::vector<int> runningCounts;
    std::vector<std::pair<std::uint64_t, int>> adoptions; // generation, block start
};

Run runEngine (ConvolutionEngine& engine, const std::vector<std::vector<float>>& input, const std::vector<int>& lengths,
               const std::function<void (int)>& beforeBlock = {}, std::uint64_t minValid = 0, float earlyGain = 1.0f, float lateGain = 1.0f)
{
    const auto numChannels = input.size();
    const auto numSamples = static_cast<int> (input[0].size());
    Run run;
    run.output.assign (numChannels, std::vector<float> (static_cast<std::size_t> (numSamples), 0.0f));

    std::vector<const float*> in (numChannels);
    std::vector<float*> out (numChannels);
    auto position = 0;
    auto index = 0u;
    auto adopted = engine.adoptedGeneration();
    while (position < numSamples)
    {
        const auto length = std::min (lengths[index++ % lengths.size()], numSamples - position);
        if (beforeBlock)
            beforeBlock (position);
        for (std::size_t channel = 0; channel < numChannels; ++channel)
        {
            in[channel] = input[channel].data() + position;
            out[channel] = run.output[channel].data() + position;
        }
        spatial::test::runAsAudioThread ([&] { engine.process (in.data(), out.data(), length, earlyGain, lateGain, minValid); });
        run.runningCounts.push_back (engine.runningSlotCount());
        if (engine.adoptedGeneration() != adopted)
        {
            adopted = engine.adoptedGeneration();
            run.adoptions.emplace_back (adopted, position);
        }
        position += length;
    }
    return run;
}

// Destroys every returned slot and counts them.
int drainReturned (ConvolutionEngine& engine)
{
    auto count = 0;
    while (auto slot = engine.takeReturned())
        ++count;
    return count;
}

} // namespace

TEST_CASE ("Convolution engine: no IR yet gives silence, and the first IR fades in over 30 ms", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto input = makeInput (2, 3000, 1);

    // Nothing offered: exact silence.
    const auto silent = runEngine (engine, input, { blockSize });
    for (const auto& channel : silent.output)
        CHECK (isSilent (channel));
    CHECK (engine.adoptedGeneration() == 0);

    // The first IR: its input fades in from the first block.
    const auto irA = makeIr (1);
    CHECK (engine.offer (makeSlot (irA, 1)) == nullptr);
    const auto run = runEngine (engine, input, { blockSize });
    REQUIRE (engine.adoptedGeneration() == 1);
    REQUIRE (run.adoptions.size() == 1);
    CHECK (run.adoptions[0].second == 0);

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto expected = referenceOutput (input, channel, { { &irA, [] (int n) { return ramp (n, 0, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (run.output[static_cast<std::size_t> (channel)], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: the offline wait's first IR starts at full gain, and its later switches still cross-fade", "[plugin][convolution-engine]")
{
    // adoptOffer is the offline wait's adoption (docs/threading-model.md 5):
    // the IR is there before the block, so an impulse at the first sample has
    // its whole Wet output (a fade-in would drop it).
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto irA = makeIr (1);
    const auto irB = makeIr (2);
    auto input = makeInput (2, 4000, 4);
    for (auto& channel : input)
        channel[0] = 1.0f;

    constexpr int switchAt = 1024;
    REQUIRE (engine.offer (makeSlot (irA, 1)) == nullptr);
    spatial::test::runAsAudioThread ([&] { engine.adoptOffer (0); });
    REQUIRE (engine.adoptedGeneration() == 1);
    CHECK (engine.runningSlotCount() == 1);

    const auto run = runEngine (engine, input, { blockSize }, [&] (int position) {
        if (position == switchAt)
        {
            REQUIRE (engine.offer (makeSlot (irB, 2)) == nullptr);
            spatial::test::runAsAudioThread ([&] { engine.adoptOffer (0); });
            REQUIRE (engine.adoptedGeneration() == 2);
        }
    });
    CHECK (*std::max_element (run.runningCounts.begin(), run.runningCounts.end()) == 2);

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto& output = run.output[static_cast<std::size_t> (channel)];
        const auto expected = referenceOutput (input, channel,
                                               { { &irA, [] (int n) { return n < switchAt ? 1.0 : ramp (n, switchAt, crossfadeSamples, 1.0, 0.0); } },
                                                 { &irB, [] (int n) { return ramp (n, switchAt, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (output, expected) < -90.0);
        // The first sample is the impulse times the IR's first sample.
        const auto first = static_cast<double> (irA.early[static_cast<std::size_t> (channel)][0] + irA.late[static_cast<std::size_t> (channel)][0]);
        REQUIRE (std::abs (first) > 1e-3);
        CHECK (std::abs (static_cast<double> (output[0]) - first) < 1e-6);
    }
}

TEST_CASE ("Convolution engine: a single switch cross-fades the input and lets the old IR ring out", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto irA = makeIr (1);
    const auto irB = makeIr (2);
    const auto input = makeInput (2, 4000, 2);

    constexpr int switchAt = 1024;
    REQUIRE (engine.offer (makeSlot (irA, 1)) == nullptr);
    const auto run = runEngine (engine, input, { blockSize }, [&] (int position) {
        if (position == switchAt)
            REQUIRE (engine.offer (makeSlot (irB, 2)) == nullptr);
    });

    REQUIRE (run.adoptions.size() == 2);
    CHECK (run.adoptions[1] == std::pair<std::uint64_t, int> { 2, switchAt });
    CHECK (*std::max_element (run.runningCounts.begin(), run.runningCounts.end()) == 2);
    // A rings for the cross-fade plus its IR length, then goes back.
    CHECK (engine.runningSlotCount() == 1);
    CHECK (drainReturned (engine) == 1);

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto expected = referenceOutput (input, channel,
                                               { { &irA, [] (int n) { return n < switchAt ? ramp (n, 0, crossfadeSamples, 0.0, 1.0) : ramp (n, switchAt, crossfadeSamples, 1.0, 0.0); } },
                                                 { &irB, [] (int n) { return ramp (n, switchAt, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (run.output[static_cast<std::size_t> (channel)], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: switching to the same IR leaves the output unchanged", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto irA = makeIr (3);
    const auto input = makeInput (2, 5000, 3);

    // Two single switches: the second comes after the first has rung out
    // (1024 + 240 + 1500 samples), so no tail is cut. With a tail cut short
    // (continuous switches) the output differs by that tail, as designed.
    REQUIRE (engine.offer (makeSlot (irA, 1)) == nullptr);
    std::vector<int> runningAtSecond;
    const auto run = runEngine (engine, input, { blockSize }, [&] (int position) {
        if (position == 1024 || position == 2816)
            REQUIRE (engine.offer (makeSlot (irA, position == 1024 ? 2u : 3u)) == nullptr);
        if (position == 2816)
            runningAtSecond.push_back (engine.runningSlotCount());
    });
    REQUIRE (engine.adoptedGeneration() == 3);
    REQUIRE (runningAtSecond == std::vector<int> { 1 });

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto expected = referenceOutput (input, channel, { { &irA, [] (int n) { return ramp (n, 0, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (run.output[static_cast<std::size_t> (channel)], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: continuous switches fade the ringing IR out over 100 ms, with at most 2 slots", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto irA = makeIr (4);
    const auto irB = makeIr (5);
    const auto irC = makeIr (6);
    const auto input = makeInput (2, 5000, 4);

    constexpr int offerB = 1024;
    constexpr int offerC = 1280; // A still rings out
    auto cWaited = false;
    REQUIRE (engine.offer (makeSlot (irA, 1)) == nullptr);
    const auto run = runEngine (engine, input, { blockSize }, [&] (int position) {
        if (position == offerB)
            REQUIRE (engine.offer (makeSlot (irB, 2)) == nullptr);
        if (position == offerC)
            REQUIRE (engine.offer (makeSlot (irC, 3)) == nullptr);
        if (position == offerC + blockSize)
            cWaited = engine.offerWaitsForRoom() && engine.hasOffer();
    });

    CHECK (cWaited);
    CHECK (*std::max_element (run.runningCounts.begin(), run.runningCounts.end()) == 2);
    REQUIRE (run.adoptions.size() == 3);
    CHECK (run.adoptions[1] == std::pair<std::uint64_t, int> { 2, offerB });
    // C waits until A has faded out: the first block that starts at or after
    // offerC + 800 samples (A is returned at the end of the block in which
    // the fade ends).
    const auto adoptC = run.adoptions[2].second;
    CHECK (adoptC >= offerC + fadeOutSamples);
    CHECK (adoptC < offerC + fadeOutSamples + blockSize);

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto expected = referenceOutput (
            input, channel,
            { { &irA, [] (int n) { return n < offerB ? ramp (n, 0, crossfadeSamples, 0.0, 1.0) : ramp (n, offerB, crossfadeSamples, 1.0, 0.0); },
                [] (int n) { return ramp (n, offerC, fadeOutSamples, 1.0, 0.0); } },
              { &irB, [=] (int n) { return n < adoptC ? ramp (n, offerB, crossfadeSamples, 0.0, 1.0) : ramp (n, adoptC, crossfadeSamples, 1.0, 0.0); } },
              { &irC, [=] (int n) { return ramp (n, adoptC, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (run.output[static_cast<std::size_t> (channel)], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: slots of old generations and other audio settings are returned unused", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto ir = makeIr (7);
    const auto input = makeInput (2, 2048, 5);

    SECTION ("below minValid")
    {
        REQUIRE (engine.offer (makeSlot (ir, 5)) == nullptr);
        runEngine (engine, input, { blockSize }, {}, 6);
        CHECK (engine.adoptedGeneration() == 0);
        CHECK_FALSE (engine.hasOffer());
        CHECK (drainReturned (engine) == 1);
    }

    SECTION ("in reverse order")
    {
        REQUIRE (engine.offer (makeSlot (ir, 4)) == nullptr);
        runEngine (engine, input, { blockSize });
        REQUIRE (engine.adoptedGeneration() == 4);
        REQUIRE (engine.offer (makeSlot (ir, 3)) == nullptr);
        runEngine (engine, input, { blockSize });
        CHECK (engine.adoptedGeneration() == 4);
        CHECK (drainReturned (engine) == 1);
        CHECK (engine.runningSlotCount() == 1);
    }

    SECTION ("made for another sample rate or channel count")
    {
        REQUIRE (engine.offer (makeSlot (ir, 1, 2, 44100.0)) == nullptr);
        runEngine (engine, input, { blockSize });
        CHECK (engine.adoptedGeneration() == 0);
        CHECK (drainReturned (engine) == 1);

        REQUIRE (engine.offer (makeSlot (makeIr (7, 1), 2, 1)) == nullptr);
        runEngine (engine, input, { blockSize });
        CHECK (engine.adoptedGeneration() == 0);
        CHECK (drainReturned (engine) == 1);
    }

    SECTION ("an offer not yet taken is handed back when the next one is offered")
    {
        REQUIRE (engine.offer (makeSlot (ir, 1)) == nullptr);
        const auto previous = engine.offer (makeSlot (ir, 2));
        REQUIRE (previous != nullptr);
        CHECK (spatial::plugin::generationOf (*previous) == 1);
        auto withdrawn = engine.withdrawOffer();
        REQUIRE (withdrawn != nullptr);
        CHECK (spatial::plugin::generationOf (*withdrawn) == 2);
        CHECK_FALSE (engine.hasOffer());
    }
}

TEST_CASE ("Convolution engine: with the return queue full, slots wait in the pending array and the next offer waits", "[plugin][convolution-engine]")
{
    // The manager does not take returned slots back for a while (it is busy
    // tracing): 8 stale slots fill the queue, 4 more wait in the pending
    // array, all on the audio thread without freeing anything (rtsan).
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto ir = makeIr (8);
    const auto input = makeInput (2, blockSize, 6);
    constexpr std::uint64_t minValid = 100;
    constexpr auto full = ConvolutionEngine::returnQueueCapacity + ConvolutionEngine::pendingReturnCapacity;

    for (std::uint64_t generation = 1; generation <= full; ++generation)
    {
        REQUIRE (engine.offer (makeSlot (ir, generation)) == nullptr);
        runEngine (engine, input, { blockSize }, {}, minValid);
        REQUIRE_FALSE (engine.hasOffer());
    }

    // No room left to hand an unused slot back: the next offer is not taken,
    // even though it is valid.
    REQUIRE (engine.offer (makeSlot (ir, 200)) == nullptr);
    runEngine (engine, input, { blockSize }, {}, minValid);
    CHECK (engine.hasOffer());
    CHECK (engine.offerWaitsForRoom());
    CHECK (engine.adoptedGeneration() == 0);

    // The manager empties the queue. The next block moves the 4 pending
    // slots into it and adopts the waiting offer.
    CHECK (drainReturned (engine) == static_cast<int> (ConvolutionEngine::returnQueueCapacity));
    runEngine (engine, input, { blockSize }, {}, minValid);
    CHECK (engine.adoptedGeneration() == 200);
    CHECK_FALSE (engine.hasOffer());
    CHECK (drainReturned (engine) == static_cast<int> (ConvolutionEngine::pendingReturnCapacity));
}

TEST_CASE ("Convolution engine: blocks of any length, 0 and above the maximum included, give the same output", "[plugin][convolution-engine]")
{
    const auto ir = makeIr (8);
    const auto input = makeInput (2, 4000, 6);

    ConvolutionEngine fixed;
    fixed.prepare (rateHz, blockSize, 2);
    REQUIRE (fixed.offer (makeSlot (ir, 1)) == nullptr);
    const auto reference = runEngine (fixed, input, { blockSize });

    ConvolutionEngine varied;
    varied.prepare (rateHz, blockSize, 2);
    REQUIRE (varied.offer (makeSlot (ir, 1)) == nullptr);
    const auto run = runEngine (varied, input, { 1, 0, 7, 64, 100, 3, 0, 500, 63, 2 });

    for (std::size_t channel = 0; channel < 2; ++channel)
    {
        std::vector<double> expected (reference.output[channel].begin(), reference.output[channel].end());
        CHECK (relativeErrorDb (run.output[channel], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: Early and Late Level scale their parts", "[plugin][convolution-engine]")
{
    const auto ir = makeIr (9);
    const auto input = makeInput (2, 3000, 7);

    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    REQUIRE (engine.offer (makeSlot (ir, 1)) == nullptr);
    // The levels start at their first values (no ramp before the first
    // block).
    const auto run = runEngine (engine, input, { blockSize }, {}, 0, 0.0f, 0.5f);

    WetImpulseResponse lateOnly = ir;
    for (auto& channel : lateOnly.early)
        std::fill (channel.begin(), channel.end(), 0.0f);
    for (auto& channel : lateOnly.late)
        for (auto& sample : channel)
            sample *= 0.5f;

    for (int channel = 0; channel < 2; ++channel)
    {
        const auto expected = referenceOutput (input, channel, { { &lateOnly, [] (int n) { return ramp (n, 0, crossfadeSamples, 0.0, 1.0); } } });
        CHECK (relativeErrorDb (run.output[static_cast<std::size_t> (channel)], expected) < -90.0);
    }
}

TEST_CASE ("Convolution engine: prepare keeps the IR for the same settings and returns it for others", "[plugin][convolution-engine]")
{
    ConvolutionEngine engine;
    engine.prepare (rateHz, blockSize, 2);
    const auto input = makeInput (2, 1024, 8);
    REQUIRE (engine.offer (makeSlot (makeIr (10), 1)) == nullptr);
    runEngine (engine, input, { blockSize });
    REQUIRE (engine.runningSlotCount() == 1);

    engine.prepare (rateHz, blockSize, 2);
    CHECK (engine.runningSlotCount() == 1);
    CHECK (drainReturned (engine) == 0);

    engine.prepare (rateHz * 2.0, blockSize, 2);
    CHECK (engine.runningSlotCount() == 0);
    CHECK (drainReturned (engine) == 1);
}

TEST_CASE ("Convolution engine: an IR with NaN or Inf is recognised, so that no slot is made of it", "[plugin][convolution-engine]")
{
    // The management thread checks every IR with isFinite before it makes a
    // slot (docs/dsp-design.md 6).
    auto ir = makeIr (9);
    CHECK (spatial::plugin::isFinite (ir));
    for (const auto bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity() })
    {
        auto early = ir;
        early.early[1][17] = bad;
        CHECK_FALSE (spatial::plugin::isFinite (early));
        auto late = ir;
        late.late[0].back() = bad;
        CHECK_FALSE (spatial::plugin::isFinite (late));
    }
}

TEST_CASE ("Convolution engine: the head size is at least 1024 and at least the block size", "[plugin][convolution-engine]")
{
    CHECK (spatial::plugin::convolutionHeadSize (32) == 1024);
    CHECK (spatial::plugin::convolutionHeadSize (1024) == 1024);
    CHECK (spatial::plugin::convolutionHeadSize (1500) == 2048);
    CHECK (spatial::plugin::convolutionHeadSize (4096) == 4096);
}
