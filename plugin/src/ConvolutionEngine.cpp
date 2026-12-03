#include "ConvolutionEngine.h"

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cmath>

namespace spatial::plugin
{

namespace
{
bool isZero (float value) noexcept { return ! (std::abs (value) > 0.0f); }
bool isOne (float value) noexcept { return ! (std::abs (value - 1.0f) > 0.0f); }

// The gain of a straight line from `from` to `to` over `length` samples, at
// `position` samples from its start.
float rampGain (float from, float to, int position, int length) noexcept
{
    if (position >= length)
        return to;
    return from + (to - from) * static_cast<float> (position) / static_cast<float> (length);
}
} // namespace

// One IR, ready to convolve: the early and the late part, each a
// juce::dsp::Convolution with its own background queue (docs/dsp-design.md
// 3.4: the queues are not shared, so that only one thread ever adds to each).
class ConvolutionSlot
{
public:
    ConvolutionSlot (const WetImpulseResponse& ir, const SlotSpec& spec, std::uint64_t generationIn, const std::function<void()>& heartbeat)
        : generation (generationIn),
          slotSpec (spec),
          early (juce::dsp::Convolution::NonUniform { convolutionHeadSize (spec.maximumBlockSize) }),
          late (juce::dsp::Convolution::NonUniform { convolutionHeadSize (spec.maximumBlockSize) })
    {
        const auto earlyLength = load (early, ir.early, heartbeat);
        const auto lateLength = load (late, ir.late, heartbeat);
        irLengthSamples = std::max (earlyLength, lateLength);
    }

    void process (const float* const* input, float* const* earlyOut, float* const* lateOut, int numSamples) noexcept
    {
        const auto numChannels = static_cast<std::size_t> (slotSpec.numChannels);
        const auto length = static_cast<std::size_t> (numSamples);
        const juce::dsp::AudioBlock<const float> inputBlock (input, numChannels, length);
        juce::dsp::AudioBlock<float> earlyBlock (earlyOut, numChannels, length);
        juce::dsp::AudioBlock<float> lateBlock (lateOut, numChannels, length);
        early.process (juce::dsp::ProcessContextNonReplacing<float> (inputBlock, earlyBlock));
        late.process (juce::dsp::ProcessContextNonReplacing<float> (inputBlock, lateBlock));
    }

    void reset() noexcept
    {
        early.reset();
        late.reset();
    }

    const std::uint64_t generation;
    const SlotSpec slotSpec;
    int irLengthSamples = 0;

private:
    // Prepares one convolution with the part and returns its length. The
    // order prepare, load, prepare builds the IR's engine for this spec only
    // (a load before the first prepare would first build it for JUCE's
    // default spec, resampling the IR to 44.1 kHz); the second prepare builds
    // it on this thread and installs it before returning.
    int load (juce::dsp::Convolution& convolution, const std::vector<std::vector<float>>& part, const std::function<void()>& heartbeat)
    {
        const auto numChannels = slotSpec.numChannels;

        // Drop trailing exact zeros: they change nothing but the cost. An IR
        // without any sample keeps one zero sample: JUCE would replace an
        // empty IR with a unit impulse, which would pass the input through.
        std::size_t length = 1;
        for (const auto& channel : part)
        {
            auto end = channel.size();
            while (end > 0 && isZero (channel[end - 1]))
                --end;
            length = std::max (length, end);
        }

        juce::AudioBuffer<float> buffer (numChannels, static_cast<int> (length));
        buffer.clear();
        for (int channel = 0; channel < numChannels && static_cast<std::size_t> (channel) < part.size(); ++channel)
        {
            const auto& samples = part[static_cast<std::size_t> (channel)];
            const auto count = std::min (samples.size(), length);
            if (count > 0)
                buffer.copyFrom (channel, 0, samples.data(), static_cast<int> (count));
        }

        const juce::dsp::ProcessSpec spec { slotSpec.sampleRateHz,
                                            static_cast<juce::uint32> (slotSpec.maximumBlockSize),
                                            static_cast<juce::uint32> (numChannels) };
        if (heartbeat)
            heartbeat();
        convolution.prepare (spec);
        convolution.loadImpulseResponse (std::move (buffer),
                                         slotSpec.sampleRateHz,
                                         numChannels == 2 ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no,
                                         juce::dsp::Convolution::Trim::no,
                                         juce::dsp::Convolution::Normalise::no);
        convolution.prepare (spec);
        if (heartbeat)
            heartbeat();
        return static_cast<int> (length);
    }

    juce::dsp::Convolution early;
    juce::dsp::Convolution late;
};

void ConvolutionSlotDeleter::operator() (ConvolutionSlot* slot) const noexcept
{
    delete slot;
}

int convolutionHeadSize (int maximumBlockSize) noexcept
{
    return std::max (1024, juce::nextPowerOfTwo (std::max (1, maximumBlockSize)));
}

bool isFinite (const WetImpulseResponse& ir) noexcept
{
    for (const auto* part : { &ir.early, &ir.late })
        for (const auto& channel : *part)
            for (const auto sample : channel)
                if (! std::isfinite (sample))
                    return false;
    return true;
}

ConvolutionSlotPtr makeConvolutionSlot (const WetImpulseResponse& ir, const SlotSpec& spec, std::uint64_t generation,
                                        const std::function<void()>& heartbeat)
{
    auto checked = spec;
    checked.numChannels = std::clamp (spec.numChannels, 1, 2);
    checked.maximumBlockSize = std::max (1, spec.maximumBlockSize);
    return ConvolutionSlotPtr (new ConvolutionSlot (ir, checked, generation, heartbeat));
}

std::uint64_t generationOf (const ConvolutionSlot& slot) noexcept
{
    return slot.generation;
}

int impulseResponseLengthOf (const ConvolutionSlot& slot) noexcept
{
    return slot.irLengthSamples;
}

//==============================================================================
ConvolutionEngine::ConvolutionEngine() = default;

ConvolutionEngine::~ConvolutionEngine()
{
    delete offered.exchange (nullptr);
    for (auto& entry : running)
    {
        delete entry.slot;
        entry.slot = nullptr;
    }
    for (auto*& slot : pendingReturns)
    {
        delete slot;
        slot = nullptr;
    }
    while (auto* slot = returned.pop())
        delete slot;
}

ConvolutionSlotPtr ConvolutionEngine::offer (ConvolutionSlotPtr slot) noexcept
{
    return ConvolutionSlotPtr (offered.exchange (slot.release(), std::memory_order_acq_rel));
}

ConvolutionSlotPtr ConvolutionEngine::withdrawOffer() noexcept
{
    return ConvolutionSlotPtr (offered.exchange (nullptr, std::memory_order_acq_rel));
}

bool ConvolutionEngine::hasOffer() const noexcept
{
    return offered.load (std::memory_order_acquire) != nullptr;
}

ConvolutionSlotPtr ConvolutionEngine::takeReturned() noexcept
{
    return ConvolutionSlotPtr (returned.pop());
}

void ConvolutionEngine::prepare (double sampleRateHz, int maximumBlockSize, int numChannels)
{
    const auto newChannels = std::clamp (numChannels, 1, 2);
    const auto sameSettings = ! (std::abs (sampleRateHz - sampleRate) > 0.0) && newChannels == channels && maximumBlockSize == maximumPiece;

    sampleRate = sampleRateHz;
    channels = newChannels;
    maximumPiece = std::max (1, maximumBlockSize);
    crossfadeSamples = std::max (1, static_cast<int> (std::lround (crossfadeSeconds * sampleRateHz)));
    fadeOutSamples = std::max (1, static_cast<int> (std::lround (fadeOutSeconds * sampleRateHz)));
    const auto levelSamples = std::max (1, static_cast<int> (std::lround (levelSmoothingSeconds * sampleRateHz)));
    earlyLevel.reset (levelSamples, earlyLevel.targetValue());
    lateLevel.reset (levelSamples, lateLevel.targetValue());
    levelsSet = false;

    const auto numChannelsSize = static_cast<std::size_t> (channels);
    const auto pieceSize = static_cast<std::size_t> (maximumPiece);
    for (auto* buffers : { &slotInput, &slotEarly, &slotLate, &sumEarly, &sumLate })
        buffers->assign (numChannelsSize, std::vector<float> (pieceSize, 0.0f));
    slotInputPointers.resize (numChannelsSize);
    slotEarlyPointers.resize (numChannelsSize);
    slotLatePointers.resize (numChannelsSize);
    for (std::size_t channel = 0; channel < numChannelsSize; ++channel)
    {
        slotInputPointers[channel] = slotInput[channel].data();
        slotEarlyPointers[channel] = slotEarly[channel].data();
        slotLatePointers[channel] = slotLate[channel].data();
    }

    flushPendingReturns();
    for (auto& entry : running)
    {
        if (entry.slot == nullptr)
            continue;
        if (sameSettings && entry.role == Role::current)
        {
            // Keep the IR; start from silence, as after a reset.
            entry.slot->reset();
            entry.inputFrom = entry.inputTo = 1.0f;
            entry.inputPosition = entry.inputLength = 1;
            continue;
        }
        if (retire (entry.slot))
            entry = Running {};
    }
    waitsForRoom = false;
    updateSwitchingState();
}

int ConvolutionEngine::runningSlotCount() const noexcept
{
    return static_cast<int> (std::count_if (running.begin(), running.end(), [] (const Running& entry) { return entry.slot != nullptr; }));
}

bool ConvolutionEngine::retire (ConvolutionSlot* slot) noexcept
{
    if (returned.push (slot))
        return true;

    // The queue is full: keep the slot until a later block
    // (docs/threading-model.md 4). By the slot limit this does not happen.
    for (auto*& pending : pendingReturns)
    {
        if (pending == nullptr)
        {
            pending = slot;
            return true;
        }
    }

    jassertfalse;
    return false;
}

void ConvolutionEngine::flushPendingReturns() noexcept
{
    for (auto*& pending : pendingReturns)
        if (pending != nullptr && returned.push (pending))
            pending = nullptr;
}

void ConvolutionEngine::startFadeOut (Running& entry) noexcept
{
    entry.outputFrom = rampGain (entry.outputFrom, entry.outputTo, entry.outputPosition, entry.outputLength);
    entry.outputTo = 0.0f;
    entry.outputPosition = 0;
    entry.outputLength = fadeOutSamples;
    entry.role = Role::fadingOut;
}

void ConvolutionEngine::adoptOffer (std::uint64_t minValidGeneration) noexcept
{
    flushPendingReturns();
    adopt (minValidGeneration, FirstInput::fullGain);
    updateSwitchingState();
}

void ConvolutionEngine::adopt (std::uint64_t minValidGeneration, FirstInput firstInput) noexcept
{
    waitsForRoom = false;
    if (maximumPiece == 0 || offered.load (std::memory_order_acquire) == nullptr)
        return;

    // A slot that ends up unused needs a place on the way back; without one
    // the offer stays where it is (docs/threading-model.md 4).
    if (std::none_of (pendingReturns.begin(), pendingReturns.end(), [] (ConvolutionSlot* slot) { return slot == nullptr; }))
    {
        waitsForRoom = true;
        return;
    }

    // Room for the new slot: a slot that is still ringing out fades out
    // first.
    for (auto& entry : running)
    {
        if (entry.slot == nullptr || entry.role == Role::current)
            continue;
        if (entry.role == Role::ringing)
            startFadeOut (entry);
        waitsForRoom = true;
    }
    if (waitsForRoom)
        return;

    auto* slot = offered.exchange (nullptr, std::memory_order_acq_rel);
    if (slot == nullptr)
        return;

    const auto generation = generationOf (*slot);
    const auto matches = slot->slotSpec.numChannels == channels && ! (std::abs (slot->slotSpec.sampleRateHz - sampleRate) > 0.0);
    if (! (generation > adopted.load (std::memory_order_relaxed) && generation >= minValidGeneration) || ! matches)
    {
        retire (slot);
        return;
    }

    adopted.store (generation, std::memory_order_relaxed);

    // The input cross-fade: the current slot's input goes to 0 while the new
    // one's goes to 1 over the same samples, so the two gains add up to 1.
    Running* freeEntry = nullptr;
    auto replacesSlot = false;
    for (auto& entry : running)
    {
        if (entry.slot == nullptr)
        {
            freeEntry = &entry;
            continue;
        }
        replacesSlot = true;
        entry.inputFrom = rampGain (entry.inputFrom, entry.inputTo, entry.inputPosition, entry.inputLength);
        entry.inputTo = 0.0f;
        entry.inputPosition = 0;
        entry.inputLength = crossfadeSamples;
        entry.ringRemaining = static_cast<std::int64_t> (crossfadeSamples) + impulseResponseLengthOf (*entry.slot);
        entry.role = Role::ringing;
    }

    // There is always a free entry: at most one slot runs here (the current
    // one), and maxRunningSlots is 2.
    *freeEntry = Running {};
    freeEntry->slot = slot;
    freeEntry->role = Role::current;
    freeEntry->inputTo = 1.0f;
    if (! replacesSlot && firstInput == FirstInput::fullGain)
    {
        // The first IR of the offline wait: full gain from the first sample.
        freeEntry->inputFrom = 1.0f;
        freeEntry->inputPosition = freeEntry->inputLength = 1;
        return;
    }
    freeEntry->inputFrom = 0.0f;
    freeEntry->inputPosition = 0;
    freeEntry->inputLength = crossfadeSamples;
}

void ConvolutionEngine::process (const float* const* input, float* const* output, int numSamples, float earlyGain, float lateGain,
                                 std::uint64_t minValidGeneration) noexcept
{
    jassert (maximumPiece > 0);
    if (numSamples <= 0 || maximumPiece == 0)
        return;

    flushPendingReturns();
    adopt (minValidGeneration, FirstInput::fadeIn);

    if (! levelsSet)
    {
        earlyLevel.reset (earlyLevel.rampLength(), earlyGain);
        lateLevel.reset (lateLevel.rampLength(), lateGain);
        levelsSet = true;
    }
    earlyLevel.setTarget (earlyGain);
    lateLevel.setTarget (lateGain);

    auto piece = maximumPiece;
    for (const auto& entry : running)
        if (entry.slot != nullptr)
            piece = std::min (piece, entry.slot->slotSpec.maximumBlockSize);

    for (int offset = 0; offset < numSamples; offset += piece)
        processPiece (input, output, offset, std::min (piece, numSamples - offset));

    updateSwitchingState();
}

void ConvolutionEngine::updateSwitchingState() noexcept
{
    // A switch: the offer waits for a slot to fade out, a slot fades out,
    // or the input cross-fade of the current slot runs. A slot that only
    // rings out after a finished switch does not count.
    auto active = waitsForRoom;
    for (const auto& entry : running)
    {
        if (entry.slot == nullptr)
            continue;
        if (entry.role == Role::fadingOut || (entry.role == Role::current && entry.inputPosition < entry.inputLength))
            active = true;
    }
    switching.store (active, std::memory_order_relaxed);
}

void ConvolutionEngine::processPiece (const float* const* input, float* const* output, int offset, int numSamples) noexcept
{
    const auto length = static_cast<std::size_t> (numSamples);

    for (int channel = 0; channel < channels; ++channel)
    {
        std::fill_n (sumEarly[static_cast<std::size_t> (channel)].begin(), length, 0.0f);
        std::fill_n (sumLate[static_cast<std::size_t> (channel)].begin(), length, 0.0f);
    }

    for (auto& entry : running)
    {
        if (entry.slot == nullptr)
            continue;

        // The slot's input: the Wet input times its input gain.
        const auto constantInput = entry.inputPosition >= entry.inputLength;
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* source = input[channel] + offset;
            auto* destination = slotInputPointers[static_cast<std::size_t> (channel)];
            if (constantInput)
            {
                if (isZero (entry.inputTo))
                    std::fill_n (destination, numSamples, 0.0f);
                else if (isOne (entry.inputTo))
                    std::copy_n (source, numSamples, destination);
                else
                    for (int i = 0; i < numSamples; ++i)
                        destination[i] = source[i] * entry.inputTo;
            }
            else
            {
                for (int i = 0; i < numSamples; ++i)
                    destination[i] = source[i] * rampGain (entry.inputFrom, entry.inputTo, entry.inputPosition + i, entry.inputLength);
            }
        }
        entry.inputPosition = std::min (entry.inputLength, entry.inputPosition + numSamples);

        entry.slot->process (slotInputPointers.data(), slotEarlyPointers.data(), slotLatePointers.data(), numSamples);

        // Its output times its output gain, added to the sums.
        const auto constantOutput = entry.outputPosition >= entry.outputLength;
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto index = static_cast<std::size_t> (channel);
            const auto* early = slotEarlyPointers[index];
            const auto* late = slotLatePointers[index];
            auto* toEarly = sumEarly[index].data();
            auto* toLate = sumLate[index].data();
            for (int i = 0; i < numSamples; ++i)
            {
                const auto gain = constantOutput ? entry.outputTo
                                                 : rampGain (entry.outputFrom, entry.outputTo, entry.outputPosition + i, entry.outputLength);
                toEarly[i] += early[i] * gain;
                toLate[i] += late[i] * gain;
            }
        }
        entry.outputPosition = std::min (entry.outputLength, entry.outputPosition + numSamples);

        if (entry.role != Role::current)
            entry.ringRemaining -= numSamples;

        const auto fadedOut = entry.role == Role::fadingOut && entry.outputPosition >= entry.outputLength;
        const auto rangOut = entry.role != Role::current && entry.ringRemaining <= 0;
        if ((fadedOut || rangOut) && retire (entry.slot))
            entry = Running {};
    }

    for (int i = 0; i < numSamples; ++i)
    {
        const auto early = earlyLevel.next();
        const auto late = lateLevel.next();
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto index = static_cast<std::size_t> (channel);
            output[channel][offset + i] = sumEarly[index][static_cast<std::size_t> (i)] * early + sumLate[index][static_cast<std::size_t> (i)] * late;
        }
    }
}

void ConvolutionEngine::reset() noexcept
{
    for (auto& entry : running)
        if (entry.slot != nullptr)
            entry.slot->reset();
}

} // namespace spatial::plugin
