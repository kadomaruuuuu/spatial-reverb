#pragma once

// The convolution of the Wet signal with the IR, and the IR switch
// (docs/dsp-design.md 3.4, docs/threading-model.md 3 and 4).
//
// A slot holds the convolutions of one IR (early part and late part) and the
// generation of the request that made it. The management thread builds a slot
// completely (makeConvolutionSlot) and offers it; the audio thread takes it at
// the start of a block, checks its generation and switches to it with a
// cross-fade on the input side: the new slot's input fades in over 30 ms
// while the old slot's input fades out, and the old slot keeps running on
// silence until its reverberation has died away. Used slots go back to the
// management thread through a lock-free queue and are destroyed there: the
// audio thread never allocates or frees.
//
// The public interface has no JUCE types (docs/architecture.md 6, 3.): the
// convolutions inside could be replaced by an engine of our own.

#include "RealtimeUtilities.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace spatial::plugin
{

// The Wet IR of one slot: per channel of the Wet signal (1 or 2), the early
// part (direct sound excluded) and the late part, at the slot's sample rate.
// Channel c of the Wet output is channel c of the Wet input convolved with
// channel c of the IR (docs/dsp-design.md 2, "並列ステレオ").
struct WetImpulseResponse
{
    std::vector<std::vector<float>> early;
    std::vector<std::vector<float>> late;
};

// True when every sample is finite (docs/dsp-design.md 6).
[[nodiscard]] bool isFinite (const WetImpulseResponse& ir) noexcept;

struct SlotSpec
{
    double sampleRateHz = 48000.0;
    int maximumBlockSize = 512;
    // 1 or 2.
    int numChannels = 2;
};

// The head size of the non-uniform partition (docs/dsp-design.md 3.1): at
// least 1024 samples, and at least the block size. Measured in Step 6
// (docs/performance.md 11.1): 1024 gave a lower p99.9 process() time than
// 2048 in every 48 kHz case and 4096 was higher still; a head shorter than
// the block makes the tail run in every block and costs several times more
// on average.
[[nodiscard]] int convolutionHeadSize (int maximumBlockSize) noexcept;

class ConvolutionSlot;

struct ConvolutionSlotDeleter
{
    void operator() (ConvolutionSlot* slot) const noexcept;
};

using ConvolutionSlotPtr = std::unique_ptr<ConvolutionSlot, ConvolutionSlotDeleter>;

// Builds and prepares a slot on the calling thread (the management thread):
// both convolutions have their engines when this returns. heartbeat, if
// given, is called before and after each preparation, which cannot report
// progress itself. Trailing samples that are exactly 0 are dropped from each
// part (no other trimming, no normalisation: docs/dsp-design.md 3.2). Each
// part must have spec.numChannels channels.
[[nodiscard]] ConvolutionSlotPtr makeConvolutionSlot (const WetImpulseResponse& ir, const SlotSpec& spec, std::uint64_t generation,
                                                      const std::function<void()>& heartbeat = {});

[[nodiscard]] std::uint64_t generationOf (const ConvolutionSlot& slot) noexcept;

// The number of samples after the end of its input for which a slot still
// sounds (the longer part).
[[nodiscard]] int impulseResponseLengthOf (const ConvolutionSlot& slot) noexcept;

class ConvolutionEngine
{
public:
    // The input cross-fade of a switch.
    static constexpr double crossfadeSeconds = 0.030;
    // The fade-out of a slot that is still ringing out when the next switch
    // must start (docs/dsp-design.md 3.4, "連続した更新").
    static constexpr double fadeOutSeconds = 0.100;
    // The smoothing of the early and late levels.
    static constexpr double levelSmoothingSeconds = 0.020;
    // Slots that may run at once: the current one and one ringing out
    // (docs/dsp-design.md 3.4).
    static constexpr std::size_t maxRunningSlots = 2;
    static constexpr std::size_t returnQueueCapacity = 8;
    static constexpr std::size_t pendingReturnCapacity = 4;

    ConvolutionEngine();
    // Destroys every slot the engine still holds (offered, running, waiting
    // to be returned, in the return queue). Audio processing and the
    // management thread must have stopped.
    ~ConvolutionEngine();

    ConvolutionEngine (const ConvolutionEngine&) = delete;
    ConvolutionEngine& operator= (const ConvolutionEngine&) = delete;

    // ---- The management thread ----

    // Offers a slot to the audio thread. Returns the slot that was offered
    // before and not taken, for the caller to destroy (null if none).
    [[nodiscard]] ConvolutionSlotPtr offer (ConvolutionSlotPtr slot) noexcept;
    // Takes back the offered slot if the audio thread has not taken it.
    [[nodiscard]] ConvolutionSlotPtr withdrawOffer() noexcept;
    [[nodiscard]] bool hasOffer() const noexcept;
    // One slot that the audio thread has returned (finished, or not
    // adopted), or null.
    [[nodiscard]] ConvolutionSlotPtr takeReturned() noexcept;

    // ---- The audio side (the audio thread; prepare only while audio is stopped) ----

    // Allocates the work buffers for blocks of any length (processed in
    // pieces of at most maximumBlockSize samples). With other audio settings
    // than before it returns every running slot (they were made for the old
    // settings); with the same settings it keeps the current slot, clears its
    // history and returns the slot ringing out. Not real-time safe.
    // numChannels is 1 or 2.
    void prepare (double sampleRateHz, int maximumBlockSize, int numChannels);

    // Convolves numSamples samples (0 or more) of the Wet input with the
    // running slots and writes the Wet output: early part times earlyGain
    // plus late part times lateGain, both gains smoothed over 20 ms. input and
    // output have the prepared number of channels and must not overlap.
    // Before any slot has been adopted the output is silence.
    //
    // At the start of the call an offered slot is taken when no slot is
    // ringing out. It is adopted when its generation is newer than the
    // adopted one and not below minValidGeneration, and when it was made for
    // the prepared sample rate and channels; otherwise it is returned unused
    // (docs/threading-model.md 3). While a slot rings out, the offer waits:
    // the ringing slot fades out over 100 ms first (so switches are at
    // least 100 ms apart while slots ring out).
    void process (const float* const* input, float* const* output, int numSamples, float earlyGain, float lateGain,
                  std::uint64_t minValidGeneration) noexcept;

    // Takes the offered slot as process would, without processing audio
    // (the offline wait, docs/threading-model.md 5). One difference: when
    // no slot is running, the new slot's input starts at full gain instead
    // of fading in, because the wait ends before the block, so the IR is
    // there from the block's first sample (an impulse at the first sample
    // of an offline render has its whole Wet output). With a running slot it
    // is the usual switch.
    void adoptOffer (std::uint64_t minValidGeneration) noexcept;

    // The generation of the last adopted slot (0: none yet).
    [[nodiscard]] std::uint64_t adoptedGeneration() const noexcept { return adopted.load (std::memory_order_relaxed); }
    // True when the last look at the offer left it there because a slot was
    // still ringing out (it is taken once that slot has faded out).
    [[nodiscard]] bool offerWaitsForRoom() const noexcept { return waitsForRoom; }
    [[nodiscard]] int runningSlotCount() const noexcept;
    // For the status display (any thread): true while a switch runs (the
    // offer waits for a ringing slot to fade out, a slot fades out, or the
    // input cross-fade runs), as of the end of the last process or
    // adoptOffer. A slot that only rings out does not count.
    [[nodiscard]] bool isSwitching() const noexcept { return switching.load (std::memory_order_relaxed); }
    // True when a slot is running (the Wet output can sound).
    [[nodiscard]] bool hasRunningSlot() const noexcept { return runningSlotCount() > 0; }

    // Clears the history of every running slot (after NaN or Inf in the
    // output, docs/dsp-design.md 6). Real-time safe.
    void reset() noexcept;

private:
    enum class Role
    {
        current,   // the slot of the adopted IR
        ringing,   // input faded out, rings out on silence
        fadingOut  // ringing, and its output fades out to make room
    };

    struct Running
    {
        ConvolutionSlot* slot = nullptr;
        Role role = Role::current;
        // Input gain: a straight line from inputFrom to inputTo over
        // inputLength samples, then inputTo.
        float inputFrom = 1.0f, inputTo = 1.0f;
        int inputPosition = 0, inputLength = 1;
        // Output gain, the same way (the 100 ms fade-out).
        float outputFrom = 1.0f, outputTo = 1.0f;
        int outputPosition = 0, outputLength = 1;
        // Samples until a ringing slot is silent.
        std::int64_t ringRemaining = 0;
    };

    // How the input of a slot that is adopted while no slot runs starts.
    enum class FirstInput
    {
        fadeIn,   // over the cross-fade, as in real time
        fullGain  // at once (the offline wait)
    };

    void adopt (std::uint64_t minValidGeneration, FirstInput firstInput) noexcept;
    // Puts a slot on the way back to the management thread. False only when
    // the queue and the pending array are both full (by the slot limit this
    // cannot happen).
    bool retire (ConvolutionSlot* slot) noexcept;
    void flushPendingReturns() noexcept;
    void startFadeOut (Running& running) noexcept;
    void updateSwitchingState() noexcept;
    void processPiece (const float* const* input, float* const* output, int offset, int numSamples) noexcept;

    std::atomic<ConvolutionSlot*> offered { nullptr };
    SpscPointerQueue<ConvolutionSlot, returnQueueCapacity> returned;

    // Audio side.
    std::array<Running, maxRunningSlots> running {};
    std::array<ConvolutionSlot*, pendingReturnCapacity> pendingReturns {};
    std::atomic<std::uint64_t> adopted { 0 };
    std::atomic<bool> switching { false };
    bool waitsForRoom = false;
    bool levelsSet = false;
    double sampleRate = 48000.0;
    int maximumPiece = 0;
    int channels = 0;
    int crossfadeSamples = 1;
    int fadeOutSamples = 1;
    LinearRamp earlyLevel, lateLevel;
    // Work buffers: [channel][sample] for one piece.
    std::vector<std::vector<float>> slotInput, slotEarly, slotLate, sumEarly, sumLate;
    std::vector<float*> slotInputPointers, slotEarlyPointers, slotLatePointers;
};

} // namespace spatial::plugin
