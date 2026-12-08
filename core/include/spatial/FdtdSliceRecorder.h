#pragma once

#include "spatial/FdtdGrid.h"
#include "spatial/Vec3.h"
#include "spatial/WaveField.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace spatial
{

// The recording of the slices of the field during the room's run (LF-Step
// 7c; WaveFieldSliceRequest, docs/wave-acoustics-design.md 9.1).

// What a slice request records on a grid, decided before the run (the
// estimate counts its memory).
struct FdtdSlicePlan
{
    // The band the field holds: the excitation is at least 146 dB below its
    // largest value from 2.2 f_max to fs / 2 (acoustic-model.md 8.3). The
    // transform sums every D steps with D the largest whose folding keeps
    // that band away from the frequencies (acoustic-model.md 8.15).
    static constexpr double fieldBandRatio = 2.2;
    // The transform fades the last tenth of the run (at least one step) by
    // a half cosine: the cut at the end of a response that has not died
    // away spreads over every frequency, and the sums every D steps fold
    // that spread back (measured in LF-Step 7c with D = 6 in a rigid room:
    // 17 to 30 dB without the fade, 0.15 dB at most with it;
    // acoustic-model.md 8.15).
    static constexpr std::size_t fadeDivisor = 10;
    // The transform keeps the block means of up to this many sums and adds
    // them to the sums together: the sums, K complex numbers per block, are
    // read and written once per 8 sums instead of at each (the same
    // additions in the same order). Measured in LF-Step 7c
    // (wave-acoustics-benchmark.md 16).
    static constexpr std::size_t pendingSums = 8;

    struct Slice
    {
        WaveFieldSlicePlane plane = WaveFieldSlicePlane::xy;
        std::size_t normalAxis = 2;
        std::array<std::size_t, 2> axes {};
        std::size_t layer = 0;
        std::array<std::size_t, 2> frameCounts {};
        std::array<std::size_t, 2> levelCounts {};
    };

    WaveFieldSliceRequest request;
    std::array<std::size_t, 3> throughCell {};
    std::array<std::size_t, 3> sourceCell {};
    std::array<Slice, waveFieldSliceCount> slices;
    std::size_t frameBlock = 1;
    std::size_t levelBlock = 1;
    // The step of the excitation's centre and of each frame (several frames
    // share a step when the interval is shorter than the time step).
    std::size_t centreStep = 0;
    std::vector<std::size_t> frameSteps;
    std::size_t sumInterval = 1;
    // The steps of the run and of the fade at its end.
    std::size_t runSteps = 0;
    std::size_t fadeSteps = 1;
    // Blocks of one frame and of one frequency's map, over the three planes.
    std::size_t frameBlocks = 0;
    std::size_t levelBlocks = 0;
    // WaveFieldEstimate::sliceRecordingBytes and sliceResultBytes.
    std::size_t recordingBytes = 0;
    std::size_t resultBytes = 0;
};

// The plan of a slice request for a run of sampleCount steps on the grid
// with this excitation (its centre is sample (size - 1) / 2). Empty for the
// requests simulateWaveField refuses for their slices (WaveField.h).
[[nodiscard]] std::optional<FdtdSlicePlan> planFdtdSlices (const FdtdGrid& grid, const WaveFieldSliceRequest& request, const Vec3& sourcePositionM,
                                                           std::size_t excitationSize, std::size_t sampleCount, double maximumFrequencyHz);

// Records the slices of a plan from the fields of a run. The solver
// (FdtdParallelSolver) calls observe on each of its threads at the start of
// each step, with p^n, which no thread writes during that step; each thread
// computes its share of the blocks and writes only its own. Reading the
// field changes nothing of the run.
class FdtdSliceRecorder
{
public:
    // Allocates the recording (FdtdSlicePlan::recordingBytes) for up to
    // threadCount threads.
    FdtdSliceRecorder (const FdtdGrid& grid, FdtdSlicePlan plan, std::size_t threadCount);

    // Records p^step (the whole field) if a frame or a sum falls on that
    // step: the blocks [thread B_p / threadCount, (thread + 1) B_p /
    // threadCount) of each plane p, B_p its blocks. thread < the
    // constructor's threadCount. Every step of the run is observed once, in
    // order, the steps of a group of pendingSums sums with the same thread
    // count, apart from the last step's, which adds what is pending of every
    // block when it is observed by one thread (runFdtdParallel).
    void observe (std::size_t step, std::span<const double> field, std::size_t thread, std::size_t threadCount) noexcept;

    // The slices, after every step of the run was observed: the levels
    // relative to the excitation (the source strength, Pa m, at the grid's
    // rate) and the frames' codes.
    // Called once: it encodes the recorded frames in place.
    [[nodiscard]] WaveFieldSlices finish (std::span<const double> excitation);

private:
    // The first cell, the strides and the extents of a block.
    struct Block
    {
        std::size_t first = 0;
        std::size_t strideA = 0;
        std::size_t strideB = 0;
        std::size_t countA = 0;
        std::size_t countB = 0;
    };
    [[nodiscard]] Block block (std::size_t blockIndex, bool levels) const noexcept;
    // The blocks of a thread's share of each plane, as observe divides
    // them: visit(o, block) in the order of o.
    template <typename Visit>
    void visitShare (bool levels, std::size_t thread, std::size_t threadCount, Visit&& visit) const noexcept;
    // Adds the means of the first `rows` pending sums of a thread's share to
    // its sums.
    void addPending (std::size_t rows, std::size_t thread, std::size_t threadCount) noexcept;
    [[nodiscard]] bool nearSource (std::size_t blockIndex, bool levels) const noexcept;
    [[nodiscard]] static double mean (const Block& block, const double* field) noexcept;
    // The fade of the transform at a step (FdtdSlicePlan::fadeDivisor).
    [[nodiscard]] double fadeWeight (std::size_t step) const noexcept;

    FdtdGrid grid;
    FdtdSlicePlan plan;
    // The first frame of each step up to the last frame's, or -1.
    std::vector<std::int32_t> frameAtStep;
    // frames[f frameBlocks + o] as floats until finish encodes them.
    std::vector<float> frames;
    // The sums of the transform: sums[2 (o K + q)] real, + 1 imaginary.
    std::vector<double> sums;
    // The block means of the sums not yet added: pending[m levelBlocks + o]
    // for the m-th sum of the group.
    std::vector<double> pending;
    // Per thread: w_n cos and -w_n sin of each frequency's angle at the
    // m-th sum of the group, turns[thread][2 (m K + q)] (+ 1).
    std::vector<std::vector<double>> turns;
};

} // namespace spatial
