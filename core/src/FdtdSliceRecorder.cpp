#include "spatial/FdtdSliceRecorder.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <utility>

namespace spatial
{
namespace
{
// The planes, their normals and their axes (WaveFieldSlice).
struct PlaneAxes
{
    WaveFieldSlicePlane plane;
    std::size_t normal;
    std::array<std::size_t, 2> axes;
};
constexpr std::array<PlaneAxes, waveFieldSliceCount> planeAxes { { { WaveFieldSlicePlane::xy, 2, { 0, 1 } },
                                                                   { WaveFieldSlicePlane::xz, 1, { 0, 2 } },
                                                                   { WaveFieldSlicePlane::yz, 0, { 1, 2 } } } };

// A block is near the source when one of its cells is within this many
// cells of the source's cell along every axis.
constexpr std::size_t nearSourceCells = 2;

std::size_t ceilDivide (std::size_t value, std::size_t divisor) noexcept
{
    return value / divisor + (value % divisor != 0 ? 1 : 0);
}

// The cell containing a coordinate along an axis.
std::size_t cellAlong (double positionM, double spacingM, std::size_t count) noexcept
{
    const auto cell = std::floor (positionM / spacingM);
    if (! (cell >= 0.0))
        return 0;
    return std::min (count - 1, cell < static_cast<double> (count) ? static_cast<std::size_t> (cell) : count);
}

// Blocks of size n over the three planes.
std::size_t blocksOf (const std::array<std::size_t, 3>& counts, std::size_t n) noexcept
{
    std::size_t total = 0;
    for (const auto& entry : planeAxes)
        total += ceilDivide (counts[entry.axes[0]], n) * ceilDivide (counts[entry.axes[1]], n);
    return total;
}

// The smallest block size from `from` whose `bytesPerBlock` times the
// blocks is within `limit`; none when even blocks as large as the grid are
// not.
std::optional<std::size_t> fittingBlock (const std::array<std::size_t, 3>& counts, std::size_t from, std::size_t bytesPerBlock, std::size_t limit)
{
    const auto largest = std::max ({ counts[0], counts[1], counts[2] });
    for (auto n = std::min (from, largest); n <= largest; ++n)
    {
        const auto blocks = static_cast<double> (blocksOf (counts, n));
        if (blocks * static_cast<double> (bytesPerBlock) <= static_cast<double> (limit))
            return n;
    }
    return std::nullopt;
}

// [thread B / T, (thread + 1) B / T).
std::pair<std::size_t, std::size_t> shareOf (std::size_t blocks, std::size_t thread, std::size_t threadCount) noexcept
{
    return { thread * blocks / threadCount, (thread + 1) * blocks / threadCount };
}
} // namespace

std::optional<FdtdSlicePlan> planFdtdSlices (const FdtdGrid& grid, const WaveFieldSliceRequest& request, const Vec3& sourcePositionM,
                                             std::size_t excitationSize, std::size_t sampleCount, double maximumFrequencyHz)
{
    const auto finite = [] (const Vec3& v) { return std::isfinite (v.x) && std::isfinite (v.y) && std::isfinite (v.z); };
    if (! finite (request.throughM) || ! finite (sourcePositionM) || excitationSize == 0)
        return std::nullopt;
    if (request.frequencies.size() > WaveFieldSliceRequest::maxFrequencyCount)
        return std::nullopt;
    double highestHz = 0.0;
    for (const auto& entry : request.frequencies)
    {
        if (! std::isfinite (entry.frequencyHz) || ! (entry.frequencyHz > 0.0) || ! (entry.frequencyHz <= maximumFrequencyHz))
            return std::nullopt;
        highestHz = std::max (highestHz, entry.frequencyHz);
    }
    if (! std::isfinite (request.frameIntervalSeconds) || ! (request.frameIntervalSeconds > 0.0) || ! std::isfinite (request.frameEndSeconds)
        || ! (request.frameEndSeconds >= 0.0) || ! (request.frameEndSeconds <= WaveFieldRequest::maxDurationSeconds))
        return std::nullopt;
    // Frames at f dt_frame < end: ceil(end / dt_frame), the quotient made a
    // hair smaller so that 0.2 / 0.001 gives 200.
    const auto frameCount = std::ceil (request.frameEndSeconds / request.frameIntervalSeconds * (1.0 - 1e-12));
    if (! (frameCount <= static_cast<double> (WaveFieldSliceRequest::maxFrameCount)))
        return std::nullopt;

    FdtdSlicePlan plan;
    plan.request = request;
    const auto& counts = grid.cellCounts();
    const auto position = [] (const Vec3& v, std::size_t axis) { return axis == 0 ? v.x : (axis == 1 ? v.y : v.z); };
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        plan.throughCell[axis] = cellAlong (position (request.throughM, axis), grid.spacingM (axis), counts[axis]);
        plan.sourceCell[axis] = cellAlong (position (sourcePositionM, axis), grid.spacingM (axis), counts[axis]);
    }

    const auto fs = grid.sampleRateHz();
    plan.centreStep = (excitationSize - 1) / 2;
    for (std::size_t f = 0; f < static_cast<std::size_t> (frameCount); ++f)
    {
        const auto step = plan.centreStep + static_cast<std::size_t> (std::llround (static_cast<double> (f) * request.frameIntervalSeconds * fs));
        if (step >= sampleCount)
            break;
        plan.frameSteps.push_back (step);
    }

    const auto frames = plan.frameSteps.size();
    const auto frequencies = request.frequencies.size();
    const auto frameBlock = frames == 0 ? std::optional<std::size_t> { 1 } : fittingBlock (counts, 1, frames, request.maxFrameBytes);
    if (! frameBlock)
        return std::nullopt;
    plan.frameBlock = *frameBlock;

    // The maps: blocks within 1/8 of the shortest wavelength at least.
    std::size_t levelFrom = 1;
    if (frequencies > 0)
    {
        const auto widest = std::max ({ grid.spacingM (0), grid.spacingM (1), grid.spacingM (2) });
        const auto cells = std::floor (grid.speedOfSound() / (8.0 * highestHz * widest));
        const auto largest = std::max ({ counts[0], counts[1], counts[2] });
        levelFrom = cells >= static_cast<double> (largest) ? largest : std::max<std::size_t> (1, static_cast<std::size_t> (std::max (cells, 1.0)));
    }
    const auto levelBlock = frequencies == 0 ? std::optional<std::size_t> { levelFrom }
                                             : fittingBlock (counts, levelFrom, frequencies * sizeof (float), request.maxLevelBytes);
    if (! levelBlock)
        return std::nullopt;
    plan.levelBlock = *levelBlock;

    for (std::size_t s = 0; s < waveFieldSliceCount; ++s)
    {
        const auto& entry = planeAxes[s];
        auto& slice = plan.slices[s];
        slice.plane = entry.plane;
        slice.normalAxis = entry.normal;
        slice.axes = entry.axes;
        slice.layer = plan.throughCell[entry.normal];
        for (std::size_t side = 0; side < 2; ++side)
        {
            slice.frameCounts[side] = ceilDivide (counts[entry.axes[side]], plan.frameBlock);
            slice.levelCounts[side] = ceilDivide (counts[entry.axes[side]], plan.levelBlock);
        }
    }
    plan.frameBlocks = blocksOf (counts, plan.frameBlock);
    plan.levelBlocks = blocksOf (counts, plan.levelBlock);

    // The sums every D steps: what folds onto a frequency f from above
    // comes from fs / D - f and higher, which must be at or above the
    // field's band.
    if (frequencies > 0)
    {
        const auto interval = std::floor (fs / (FdtdSlicePlan::fieldBandRatio * maximumFrequencyHz + highestHz));
        plan.sumInterval = interval >= 1.0 ? static_cast<std::size_t> (interval) : 1;
    }

    plan.runSteps = sampleCount;
    plan.fadeSteps = std::max<std::size_t> (1, sampleCount / FdtdSlicePlan::fadeDivisor);

    // The frames as floats, the sums, and the pending means (the threads'
    // angles, under 64 KiB with 8 threads and 256 frequencies, are not
    // counted).
    plan.recordingBytes = frames * plan.frameBlocks * sizeof (float) + plan.levelBlocks * frequencies * 2 * sizeof (double)
                        + (frequencies > 0 ? FdtdSlicePlan::pendingSums * plan.levelBlocks * sizeof (double) : 0);
    plan.resultBytes = frames * plan.frameBlocks * sizeof (std::int8_t) + plan.levelBlocks * frequencies * sizeof (float)
                     + frames * (sizeof (double) + sizeof (float)) + frequencies * sizeof (float);
    return plan;
}

FdtdSliceRecorder::FdtdSliceRecorder (const FdtdGrid& gridIn, FdtdSlicePlan planIn, std::size_t threadCount)
    : grid (gridIn), plan (std::move (planIn))
{
    const auto frameCount = plan.frameSteps.size();
    if (frameCount > 0)
    {
        frameAtStep.assign (plan.frameSteps.back() + 1, -1);
        for (std::size_t f = frameCount; f-- > 0;)
            frameAtStep[plan.frameSteps[f]] = static_cast<std::int32_t> (f);
    }
    frames.assign (frameCount * plan.frameBlocks, 0.0f);
    const auto frequencies = plan.request.frequencies.size();
    sums.assign (plan.levelBlocks * frequencies * 2, 0.0);
    if (frequencies > 0)
        pending.assign (FdtdSlicePlan::pendingSums * plan.levelBlocks, 0.0);
    turns.assign (std::max<std::size_t> (threadCount, 1), std::vector<double> (FdtdSlicePlan::pendingSums * 2 * frequencies, 0.0));
}

FdtdSliceRecorder::Block FdtdSliceRecorder::block (std::size_t blockIndex, bool levels) const noexcept
{
    const auto& counts = grid.cellCounts();
    const std::array<std::size_t, 3> strides { 1, counts[0], counts[0] * counts[1] };
    const auto n = levels ? plan.levelBlock : plan.frameBlock;
    for (const auto& slice : plan.slices)
    {
        const auto& sides = levels ? slice.levelCounts : slice.frameCounts;
        const auto total = sides[0] * sides[1];
        if (blockIndex >= total)
        {
            blockIndex -= total;
            continue;
        }
        const auto a = blockIndex % sides[0];
        const auto b = blockIndex / sides[0];
        Block result;
        result.strideA = strides[slice.axes[0]];
        result.strideB = strides[slice.axes[1]];
        result.first = slice.layer * strides[slice.normalAxis] + a * n * result.strideA + b * n * result.strideB;
        result.countA = std::min (n, counts[slice.axes[0]] - a * n);
        result.countB = std::min (n, counts[slice.axes[1]] - b * n);
        return result;
    }
    return {};
}

bool FdtdSliceRecorder::nearSource (std::size_t blockIndex, bool levels) const noexcept
{
    const auto n = levels ? plan.levelBlock : plan.frameBlock;
    const auto within = [] (std::size_t from, std::size_t count, std::size_t centre) noexcept {
        // [from, from + count) meets [centre - 2, centre + 2].
        const auto low = centre >= nearSourceCells ? centre - nearSourceCells : 0;
        return from <= centre + nearSourceCells && from + count > low;
    };
    for (const auto& slice : plan.slices)
    {
        const auto& sides = levels ? slice.levelCounts : slice.frameCounts;
        const auto total = sides[0] * sides[1];
        if (blockIndex >= total)
        {
            blockIndex -= total;
            continue;
        }
        const auto a = blockIndex % sides[0];
        const auto b = blockIndex / sides[0];
        const auto& counts = grid.cellCounts();
        return within (slice.layer, 1, plan.sourceCell[slice.normalAxis])
            && within (a * n, std::min (n, counts[slice.axes[0]] - a * n), plan.sourceCell[slice.axes[0]])
            && within (b * n, std::min (n, counts[slice.axes[1]] - b * n), plan.sourceCell[slice.axes[1]]);
    }
    return false;
}

double FdtdSliceRecorder::fadeWeight (std::size_t step) const noexcept
{
    // 1 up to the fade; then (1 - cos(pi m / F)) / 2 with m the steps left
    // after this one, 0 on the last step.
    if (step >= plan.runSteps)
        return 0.0;
    const auto left = plan.runSteps - 1 - step;
    if (left >= plan.fadeSteps)
        return 1.0;
    return 0.5 * (1.0 - std::cos (std::numbers::pi * static_cast<double> (left) / static_cast<double> (plan.fadeSteps)));
}

double FdtdSliceRecorder::mean (const Block& block, const double* field) noexcept
{
    if (block.countA == 1 && block.countB == 1)
        return field[block.first];
    double sum = 0.0;
    for (std::size_t b = 0; b < block.countB; ++b)
    {
        const double* const row = field + block.first + b * block.strideB;
        for (std::size_t a = 0; a < block.countA; ++a)
            sum += row[a * block.strideA];
    }
    return sum / static_cast<double> (block.countA * block.countB);
}

template <typename Visit>
void FdtdSliceRecorder::visitShare (bool levels, std::size_t thread, std::size_t threadCount, Visit&& visit) const noexcept
{
    const auto& counts = grid.cellCounts();
    const std::array<std::size_t, 3> strides { 1, counts[0], counts[0] * counts[1] };
    const auto n = levels ? plan.levelBlock : plan.frameBlock;
    std::size_t first = 0;
    for (const auto& slice : plan.slices)
    {
        const auto& sides = levels ? slice.levelCounts : slice.frameCounts;
        const auto total = sides[0] * sides[1];
        const auto [begin, end] = shareOf (total, thread, threadCount);
        Block block;
        block.strideA = strides[slice.axes[0]];
        block.strideB = strides[slice.axes[1]];
        const auto base = slice.layer * strides[slice.normalAxis];
        const auto extentA = counts[slice.axes[0]];
        const auto extentB = counts[slice.axes[1]];
        auto a = sides[0] > 0 ? begin % sides[0] : 0;
        auto b = sides[0] > 0 ? begin / sides[0] : 0;
        for (auto o = begin; o < end; ++o)
        {
            block.first = base + a * n * block.strideA + b * n * block.strideB;
            block.countA = std::min (n, extentA - a * n);
            block.countB = std::min (n, extentB - b * n);
            visit (first + o, block);
            if (++a == sides[0])
            {
                a = 0;
                ++b;
            }
        }
        first += total;
    }
}

void FdtdSliceRecorder::addPending (std::size_t rows, std::size_t thread, std::size_t threadCount) noexcept
{
    const auto width = 2 * plan.request.frequencies.size();
    const double* const weights = turns[thread].data();
    const double* const means = pending.data();
    const auto blocks = plan.levelBlocks;
    visitShare (true, thread, threadCount, [&] (std::size_t o, const Block&) {
        double* const sum = sums.data() + o * width;
        for (std::size_t m = 0; m < rows; ++m)
        {
            const auto value = means[m * blocks + o];
            const double* const weight = weights + m * width;
            for (std::size_t j = 0; j < width; ++j)
                sum[j] += value * weight[j];
        }
    });
}

void FdtdSliceRecorder::observe (std::size_t step, std::span<const double> field, std::size_t thread, std::size_t threadCount) noexcept
{
    if (threadCount == 0 || thread >= threadCount || thread >= turns.size() || field.size() != grid.cellCount())
        return;
    const double* const values = field.data();

    if (step < frameAtStep.size() && frameAtStep[step] >= 0)
    {
        float* const frame = frames.data() + static_cast<std::size_t> (frameAtStep[step]) * plan.frameBlocks;
        visitShare (false, thread, threadCount, [&] (std::size_t o, const Block& block) { frame[o] = static_cast<float> (mean (block, values)); });
    }

    const auto frequencies = plan.request.frequencies.size();
    if (frequencies == 0)
        return;
    const auto last = step + 1 == plan.runSteps;
    // The sum's place in its group of pendingSums.
    const auto row = (step / plan.sumInterval) % FdtdSlicePlan::pendingSums;
    if (step % plan.sumInterval != 0)
    {
        // The last step adds the group of the last sum, unless that sum
        // ended its group.
        if (last && row + 1 != FdtdSlicePlan::pendingSums)
            addPending (row + 1, thread, threadCount);
        return;
    }
    // w_n e^{-i 2 pi f n dt} of each frequency, the angle reduced to one
    // turn first, w_n the fade at the end of the run.
    const auto width = 2 * frequencies;
    double* const turn = turns[thread].data() + row * width;
    const auto weight = fadeWeight (step);
    const auto seconds = static_cast<double> (step) * grid.timeStepSeconds();
    for (std::size_t q = 0; q < frequencies; ++q)
    {
        const auto cycles = plan.request.frequencies[q].frequencyHz * seconds;
        const auto angle = 2.0 * std::numbers::pi * (cycles - std::floor (cycles));
        turn[2 * q] = weight * std::cos (angle);
        turn[2 * q + 1] = -weight * std::sin (angle);
    }
    double* const means = pending.data() + row * plan.levelBlocks;
    visitShare (true, thread, threadCount, [&] (std::size_t o, const Block& block) { means[o] = mean (block, values); });
    if (row + 1 == FdtdSlicePlan::pendingSums || last)
        addPending (row + 1, thread, threadCount);
}

WaveFieldSlices FdtdSliceRecorder::finish (std::span<const double> excitation)
{
    WaveFieldSlices result;
    result.request = plan.request;
    result.cellCounts = grid.cellCounts();
    result.spacingM = grid.spacingsM();
    result.throughCell = plan.throughCell;
    result.sourceCell = plan.sourceCell;
    result.frameBlock = plan.frameBlock;
    result.levelBlock = plan.levelBlock;
    result.sumInterval = plan.sumInterval;
    for (std::size_t s = 0; s < waveFieldSliceCount; ++s)
    {
        const auto& from = plan.slices[s];
        auto& slice = result.slices[s];
        slice.plane = from.plane;
        slice.normalAxis = from.normalAxis;
        slice.axes = from.axes;
        slice.layer = from.layer;
        slice.positionM = (static_cast<double> (from.layer) + 0.5) * grid.spacingM (from.normalAxis);
        slice.frameCounts = from.frameCounts;
        slice.levelCounts = from.levelCounts;
    }

    // The frames: a frame that shares its step with an earlier one is a
    // copy of it; then the peaks and the codes.
    const auto frameCount = plan.frameSteps.size();
    const auto dt = grid.timeStepSeconds();
    auto& values = frames;
    result.frameTimesSeconds.resize (frameCount);
    result.framePeaksPa.resize (frameCount);
    std::vector<bool> nearFrameBlock (plan.frameBlocks);
    for (std::size_t o = 0; o < plan.frameBlocks; ++o)
        nearFrameBlock[o] = nearSource (o, false);
    const auto anyFarFrameBlock = std::find (nearFrameBlock.begin(), nearFrameBlock.end(), false) != nearFrameBlock.end();
    double displayPeak = 0.0;
    for (std::size_t f = 0; f < frameCount; ++f)
    {
        const auto step = plan.frameSteps[f];
        result.frameTimesSeconds[f] = (static_cast<double> (step) - static_cast<double> (plan.centreStep)) * dt;
        const auto first = static_cast<std::size_t> (frameAtStep[step]);
        float* const frame = values.data() + f * plan.frameBlocks;
        if (first != f)
            std::copy_n (values.data() + first * plan.frameBlocks, plan.frameBlocks, frame);
        float peak = 0.0f;
        for (std::size_t o = 0; o < plan.frameBlocks; ++o)
        {
            const auto magnitude = std::abs (frame[o]);
            peak = std::max (peak, magnitude);
            if (! anyFarFrameBlock || ! nearFrameBlock[o])
                displayPeak = std::max (displayPeak, static_cast<double> (magnitude));
        }
        result.framePeaksPa[f] = peak;
    }
    result.frameDisplayPeakPa = displayPeak;

    std::size_t offset = 0;
    for (auto& slice : result.slices)
    {
        const auto cells = slice.frameCounts[0] * slice.frameCounts[1];
        slice.frames.resize (frameCount * cells);
        for (std::size_t f = 0; f < frameCount; ++f)
        {
            encodeWaveFieldFrames (std::span<const float> (values.data() + f * plan.frameBlocks + offset, cells), static_cast<double> (result.framePeaksPa[f]),
                                   std::span<std::int8_t> (slice.frames.data() + f * cells, cells));
        }
        offset += cells;
    }

    // The maps: the transform of the field over that of the excitation.
    const auto frequencyCount = plan.request.frequencies.size();
    result.levelPeaksDb.assign (frequencyCount, lowestWaveFieldLevelDb);
    if (frequencyCount == 0)
        return result;
    std::vector<double> excitationMagnitude (frequencyCount, 0.0);
    for (std::size_t q = 0; q < frequencyCount; ++q)
    {
        std::complex<double> sum;
        for (std::size_t n = 0; n < excitation.size(); ++n)
        {
            const auto cycles = plan.request.frequencies[q].frequencyHz * static_cast<double> (n) * dt;
            sum += excitation[n] * std::polar (1.0, -2.0 * std::numbers::pi * (cycles - std::floor (cycles)));
        }
        excitationMagnitude[q] = std::abs (sum);
    }
    std::vector<bool> nearLevelBlock (plan.levelBlocks);
    for (std::size_t o = 0; o < plan.levelBlocks; ++o)
        nearLevelBlock[o] = nearSource (o, true);
    const auto anyFarLevelBlock = std::find (nearLevelBlock.begin(), nearLevelBlock.end(), false) != nearLevelBlock.end();
    const auto interval = static_cast<double> (plan.sumInterval);
    offset = 0;
    for (auto& slice : result.slices)
    {
        const auto cells = slice.levelCounts[0] * slice.levelCounts[1];
        slice.levelsDb.resize (frequencyCount * cells);
        for (std::size_t o = 0; o < cells; ++o)
        {
            const double* const sum = sums.data() + (offset + o) * 2 * frequencyCount;
            const auto counted = ! anyFarLevelBlock || ! nearLevelBlock[offset + o];
            for (std::size_t q = 0; q < frequencyCount; ++q)
            {
                const auto magnitude = interval * std::hypot (sum[2 * q], sum[2 * q + 1]);
                auto level = lowestWaveFieldLevelDb;
                if (magnitude > 0.0 && excitationMagnitude[q] > 0.0)
                    level = static_cast<float> (std::max (20.0 * std::log10 (magnitude / excitationMagnitude[q]), static_cast<double> (lowestWaveFieldLevelDb)));
                slice.levelsDb[q * cells + o] = level;
                if (counted)
                    result.levelPeaksDb[q] = std::max (result.levelPeaksDb[q], level);
            }
        }
        offset += cells;
    }
    return result;
}

} // namespace spatial
