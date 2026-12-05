// Checks of juce::dsp::Convolution itself, made before the plug-in's
// convolution engine is built on it (docs/dsp-design.md 3.4, "確認が必要な点").
//
// The engine prepares every convolution on a worker thread and then hands it
// to the audio thread, which only processes it. These tests check that this
// use is correct and real-time safe:
//   - a convolution prepared on one thread processes correctly on another
//     (run under ThreadSanitizer in the tsan preset),
//   - processing and reset() after the hand-over do not allocate or lock
//     (RealtimeSanitizer in the rtsan preset),
//   - blocks shorter than the prepared maximum block size, of any length
//     from 1, give the same output as full blocks (a block of 0 samples
//     raises a JUCE assertion in AudioBlock::getChannelPointer, so the
//     engine must not pass one),
//   - each convolution with its own queue runs exactly one JUCE background
//     thread (docs/threading-model.md 4).

#include "AudioThread.h"

#include <juce_dsp/juce_dsp.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if JUCE_LINUX
 #include <unistd.h>
#endif

namespace
{

using juce::dsp::Convolution;

constexpr double sampleRateHz = 48000.0;

// Exponentially decaying noise, the rough shape of a reverb IR.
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

juce::AudioBuffer<float> makeNoise (int numChannels, int lengthSamples, std::uint32_t seed)
{
    juce::AudioBuffer<float> buffer (numChannels, lengthSamples);
    std::mt19937 random (seed);
    std::uniform_real_distribution<float> noise (-1.0f, 1.0f);

    for (int channel = 0; channel < numChannels; ++channel)
        for (int sample = 0; sample < lengthSamples; ++sample)
            buffer.setSample (channel, sample, noise (random));

    return buffer;
}

// The convolution of each channel of the input with the same channel of the
// IR, in double precision, cut to the input's length.
std::vector<std::vector<double>> directConvolution (const juce::AudioBuffer<float>& input,
                                                    const juce::AudioBuffer<float>& ir)
{
    const auto length = input.getNumSamples();
    std::vector<std::vector<double>> result (static_cast<std::size_t> (input.getNumChannels()),
                                             std::vector<double> (static_cast<std::size_t> (length), 0.0));

    for (int channel = 0; channel < input.getNumChannels(); ++channel)
    {
        const auto* x = input.getReadPointer (channel);
        const auto* h = ir.getReadPointer (juce::jmin (channel, ir.getNumChannels() - 1));
        auto& y = result[static_cast<std::size_t> (channel)];

        for (int n = 0; n < length; ++n)
        {
            const auto taps = juce::jmin (n + 1, ir.getNumSamples());
            auto sum = 0.0;
            for (int k = 0; k < taps; ++k)
                sum += static_cast<double> (h[k]) * static_cast<double> (x[n - k]);
            y[static_cast<std::size_t> (n)] = sum;
        }
    }

    return result;
}

// The largest difference between the two signals relative to the reference's
// peak, in dB.
double relativeErrorDb (const juce::AudioBuffer<float>& output, const std::vector<std::vector<double>>& reference)
{
    auto peak = 0.0;
    auto error = 0.0;

    for (std::size_t channel = 0; channel < reference.size(); ++channel)
    {
        const auto* y = output.getReadPointer (static_cast<int> (channel));
        for (std::size_t n = 0; n < reference[channel].size(); ++n)
        {
            peak = std::max (peak, std::abs (reference[channel][n]));
            error = std::max (error, std::abs (static_cast<double> (y[n]) - reference[channel][n]));
        }
    }

    return 20.0 * std::log10 (std::max (error, 1.0e-30) / peak);
}

double relativeErrorDb (const juce::AudioBuffer<float>& output, const juce::AudioBuffer<float>& reference)
{
    std::vector<std::vector<double>> asDouble;
    for (int channel = 0; channel < reference.getNumChannels(); ++channel)
    {
        const auto* x = reference.getReadPointer (channel);
        asDouble.emplace_back (x, x + reference.getNumSamples());
    }
    return relativeErrorDb (output, asDouble);
}

// Prepares a convolution the way the plug-in's worker does: prepare() first,
// so that the IR's engine is built once for the real specification (with the
// default specification, the first build would resample the IR to 44.1 kHz),
// then load the IR and prepare() again, which builds the engine on this
// thread and installs it before returning (docs/dsp-design.md 3.2).
std::unique_ptr<Convolution> makePreparedConvolution (const juce::AudioBuffer<float>& ir,
                                                      int maximumBlockSize,
                                                      int headSizeSamples)
{
    auto convolution = std::make_unique<Convolution> (Convolution::NonUniform { headSizeSamples });
    const juce::dsp::ProcessSpec spec { sampleRateHz,
                                        static_cast<juce::uint32> (maximumBlockSize),
                                        static_cast<juce::uint32> (ir.getNumChannels()) };
    convolution->prepare (spec);

    auto copy = ir;
    convolution->loadImpulseResponse (std::move (copy),
                                      sampleRateHz,
                                      ir.getNumChannels() == 2 ? Convolution::Stereo::yes : Convolution::Stereo::no,
                                      Convolution::Trim::no,
                                      Convolution::Normalise::no);
    convolution->prepare (spec);
    return convolution;
}

// Processes the whole buffer in place, in blocks of the given lengths
// (repeated), each block as one audio-thread call.
void processInBlocks (Convolution& convolution, juce::AudioBuffer<float>& buffer, const std::vector<int>& blockLengths)
{
    juce::dsp::AudioBlock<float> whole (buffer);
    auto position = 0;
    std::size_t next = 0;

    while (position < buffer.getNumSamples())
    {
        const auto length = juce::jmin (blockLengths[next], buffer.getNumSamples() - position);
        next = (next + 1) % blockLengths.size();

        auto block = whole.getSubBlock (static_cast<std::size_t> (position), static_cast<std::size_t> (length));
        spatial::test::runAsAudioThread ([&] {
            convolution.process (juce::dsp::ProcessContextReplacing<float> (block));
        });
        position += length;
    }
}

#if JUCE_LINUX
// The number of threads of this process. JUCE's background loader threads
// cannot be told apart by name: their name ("JUCE v9.0.6: Convolution
// background loader") is longer than the 15 characters Linux keeps, and
// glibc's pthread_setname_np refuses it instead of shortening it.
int countThreads()
{
    auto count = 0;
    for ([[maybe_unused]] const auto& task : std::filesystem::directory_iterator ("/proc/self/task"))
        ++count;
    return count;
}

// Waits up to a second for the count to reach the expected value.
int waitForThreadCount (int expected)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (1);
    auto count = countThreads();
    while (count != expected && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
        count = countThreads();
    }
    return count;
}

// Starts a thread, joins it and waits up to a second until its task has left
// /proc/self/task. join returns once the thread has finished, but the kernel
// can still list its task for a moment: counted then, the joined thread made
// the count one too high when tests ran in parallel.
void startAndJoinOneThread()
{
    pid_t id = 0;
    std::thread ([&id] { id = gettid(); }).join();
    const auto task = std::filesystem::path ("/proc/self/task") / std::to_string (id);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (1);
    while (std::filesystem::exists (task) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    REQUIRE_FALSE (std::filesystem::exists (task));
}
#endif

} // namespace

TEST_CASE ("JUCE convolution: prepared on a worker thread, it runs correctly on another thread", "[dsp][juce-convolution]")
{
    // 6000 taps with a head of 256: both the head and the tail engine run.
    constexpr int irLength = 6000;
    constexpr int maximumBlockSize = 128;
    const auto ir = makeImpulseResponse (2, irLength, 1);
    const auto input = makeNoise (2, 12000, 2);
    const auto expected = directConvolution (input, ir);

    std::atomic<Convolution*> handedOver { nullptr };
    std::atomic<Convolution*> handedBack { nullptr };
    std::atomic<int> irSize { -1 };
    std::atomic<int> latency { -1 };

    // The worker prepares the convolution, hands it over through an atomic
    // pointer (as the plug-in does), waits for it to come back and destroys it.
    std::thread worker ([&] {
        auto convolution = makePreparedConvolution (ir, maximumBlockSize, 256);
        irSize = convolution->getCurrentIRSize();
        latency = convolution->getLatency();
        handedOver.store (convolution.release(), std::memory_order_release);

        Convolution* returned = nullptr;
        while ((returned = handedBack.load (std::memory_order_acquire)) == nullptr)
            std::this_thread::yield();
        delete returned;
    });

    auto output = input;
    std::thread audio ([&] {
        Convolution* convolution = nullptr;
        while ((convolution = handedOver.load (std::memory_order_acquire)) == nullptr)
            std::this_thread::yield();

        processInBlocks (*convolution, output, { maximumBlockSize });
        handedBack.store (convolution, std::memory_order_release);
    });

    audio.join();
    worker.join();

    CHECK (irSize == irLength);
    CHECK (latency == 0);
    CHECK (relativeErrorDb (output, expected) < -90.0);
}

TEST_CASE ("JUCE convolution: shorter blocks of any length give the same output as full blocks", "[dsp][juce-convolution]")
{
    constexpr int maximumBlockSize = 256;
    const auto ir = makeImpulseResponse (2, 20000, 3);
    const auto input = makeNoise (2, 30000, 4);

    auto fullBlocks = input;
    auto fixed = makePreparedConvolution (ir, maximumBlockSize, 512);
    processInBlocks (*fixed, fullBlocks, { maximumBlockSize });

    // Lengths from 1 to the maximum in an irregular order.
    std::mt19937 random (5);
    std::uniform_int_distribution<int> lengthDistribution (1, maximumBlockSize);
    std::vector<int> lengths { 1, maximumBlockSize, 1 };
    for (int i = 0; i < 400; ++i)
        lengths.push_back (lengthDistribution (random));

    auto irregularBlocks = input;
    auto irregular = makePreparedConvolution (ir, maximumBlockSize, 512);
    processInBlocks (*irregular, irregularBlocks, lengths);

    CHECK (relativeErrorDb (irregularBlocks, fullBlocks) < -90.0);

    // reset() clears the history without allocating: the next block sounds
    // as if the convolution had just been prepared.
    spatial::test::runAsAudioThread ([&] { irregular->reset(); });
    auto afterReset = input;
    processInBlocks (*irregular, afterReset, { maximumBlockSize });
    CHECK (relativeErrorDb (afterReset, fullBlocks) < -90.0);
}

#if JUCE_LINUX
TEST_CASE ("JUCE convolution: each convolution with its own queue runs one background thread", "[dsp][juce-convolution]")
{
    // Nothing else in the test program starts or stops threads meanwhile.
    // ThreadSanitizer starts a thread of its own at the first thread
    // creation of the process (ctest runs this test in a process of its
    // own), so one thread is started and joined before counting.
    startAndJoinOneThread();
    const auto before = countThreads();

    {
        Convolution first (Convolution::NonUniform { 256 });
        Convolution second (Convolution::NonUniform { 256 });
        CHECK (waitForThreadCount (before + 2) == before + 2);
    }

    // Destroying a convolution waits until its thread has finished (JUCE's
    // stopThread), but JUCE starts the thread detached, so its task can stay
    // listed for a moment after the destructor returns (up to 1.3 ms in 200
    // runs under AddressSanitizer). A thread that kept running would not
    // leave within the second.
    CHECK (waitForThreadCount (before) == before);
}
#endif
