#include "spatial/WaveField.h"

#include "spatial/AcousticExcitation.h"
#include "spatial/AcousticReceiver.h"
#include "spatial/FdtdGrid.h"
#include "spatial/FdtdParallelSolver.h"
#include "spatial/FdtdSliceRecorder.h"
#include "spatial/Fft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <utility>

namespace spatial
{
namespace
{
static_assert (WaveFieldRequest::defaultPointsPerWavelength == FdtdGridSettings::defaultPointsPerWavelength);

// Cutoff of the excitation, relative to the maximum frequency (the same as
// the LF-Step 0 probe, fdtd-numerical-scheme.md 6.4 and 11; kept in LF-Step 3).
constexpr double excitationCutoffRatio = 1.2;

bool insideRoom (const Vec3& point, const RoomDimensions& room) noexcept
{
    const auto within = [] (double value, double upper) noexcept { return std::isfinite (value) && value >= 0.0 && value <= upper; };
    return within (point.x, room.widthM) && within (point.y, room.depthM) && within (point.z, room.heightM);
}

double component (const Vec3& v, std::size_t axis) noexcept
{
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

// The top of the excitation (WaveFieldResult::freeFieldTopFrequencyHz): the
// spectrum on a grid of at most fs / 16384 Hz from 0 to fs / 2, and the bin
// after the last one at or above freeFieldTopLevel of the largest value.
double excitationTopFrequencyHz (const std::vector<double>& pulse, double sampleRateHz)
{
    const auto size = nextPowerOfTwo (std::max<std::size_t> (16384, 16 * pulse.size()));
    unsigned order = 0;
    while ((std::size_t { 1 } << order) < size)
        ++order;
    const Fft fft (order);
    std::vector<std::complex<double>> spectrum (fft.size());
    std::copy (pulse.begin(), pulse.end(), spectrum.begin());
    fft.forward (spectrum);

    const auto half = fft.size() / 2;
    double largest = 0.0;
    for (std::size_t k = 0; k <= half; ++k)
        largest = std::max (largest, std::abs (spectrum[k]));
    std::size_t last = 0;
    for (std::size_t k = 0; k <= half; ++k)
        if (std::abs (spectrum[k]) >= freeFieldTopLevel * largest)
            last = k;
    return static_cast<double> (std::min (last + 1, half)) * sampleRateHz / static_cast<double> (fft.size());
}

// The reference box, in cells of the room's grid: [lower, lower + count)
// along each axis (hybrid-ir-design.md 4.2).
struct ReferenceBox
{
    std::array<std::int64_t, fdtdAxisCount> lower {};
    std::array<std::size_t, fdtdAxisCount> counts {};
};

std::optional<ReferenceBox> referenceBox (const FdtdGrid& grid, const Vec3& source, const std::vector<Vec3>& receivers, double majorAxisM)
{
    std::array<double, fdtdAxisCount> lowest {};
    std::array<double, fdtdAxisCount> highest {};
    lowest.fill (std::numeric_limits<double>::infinity());
    highest.fill (-std::numeric_limits<double>::infinity());

    for (const auto& receiver : receivers)
    {
        // The prolate spheroid with foci source and receiver: every point
        // on it is majorAxisM away from the two together. Its extent along
        // an axis e is sqrt(a^2 u_e^2 + b^2 (1 - u_e^2)) around the centre.
        const auto a = 0.5 * majorAxisM;
        const auto separation = distance (receiver, source);
        const auto focal = 0.5 * separation;
        const auto b = std::sqrt (std::max (0.0, a * a - focal * focal));
        const auto axisDirection = separation > 0.0 ? (receiver - source) * (1.0 / separation) : Vec3 { 1.0, 0.0, 0.0 };
        const auto centre = (receiver + source) * 0.5;
        for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        {
            const auto u = component (axisDirection, axis);
            const auto halfExtent = std::sqrt (a * a * u * u + b * b * (1.0 - u * u));
            lowest[axis] = std::min (lowest[axis], component (centre, axis) - halfExtent);
            highest[axis] = std::max (highest[axis], component (centre, axis) + halfExtent);
        }
    }

    ReferenceBox box;
    double cells = 1.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto spacing = grid.spacingM (axis);
        const auto margin = static_cast<double> (freeFieldMarginCells);
        const auto lower = std::floor (lowest[axis] / spacing) - margin;
        const auto upper = std::ceil (highest[axis] / spacing) + margin;
        const auto count = upper - lower;
        // Checked as doubles before any conversion to an integer.
        if (! std::isfinite (count) || ! (count >= 1.0) || ! (count <= static_cast<double> (FdtdGridSettings::maxCellCount))
            || ! (std::abs (lower) <= static_cast<double> (FdtdGridSettings::maxCellCount)))
            return std::nullopt;
        cells *= count;
        box.lower[axis] = static_cast<std::int64_t> (lower);
        box.counts[axis] = static_cast<std::size_t> (count);
    }
    if (! (cells <= static_cast<double> (FdtdGridSettings::maxCellCount)))
        return std::nullopt;
    return box;
}

// A position of the room in the reference box: the same place inside its
// cell, moved by a whole number of cells.
Vec3 inReferenceBox (const Vec3& position, const ReferenceBox& box, const FdtdGrid& grid) noexcept
{
    return { position.x - static_cast<double> (box.lower[0]) * grid.spacingM (0),
             position.y - static_cast<double> (box.lower[1]) * grid.spacingM (1),
             position.z - static_cast<double> (box.lower[2]) * grid.spacingM (2) };
}

WaveFieldGridSummary summary (const FdtdGrid& grid)
{
    return { grid.cellCounts(), grid.spacingsM(), grid.cellCount(), grid.pressureMemoryBytes() };
}

// What a request runs, decided before anything large is allocated: the
// grids, the excitation and the lengths. estimateWaveField and
// simulateWaveField both start here, so the estimate counts the cells and
// the steps the run takes.
struct RunPlan
{
    FdtdGrid grid;
    std::vector<double> pulse;
    std::size_t sampleCount = 0;
    std::optional<FdtdGrid> referenceGrid;
    ReferenceBox box;
    double topFrequencyHz = 0.0;
    double slowestVelocity = 0.0;
    double baseSeconds = 0.0;
    double tailSeconds = 0.0;
    double referenceSeconds = 0.0;
    std::size_t referenceSamples = 0;
    // The slices to record (LF-Step 7c).
    std::optional<FdtdSlicePlan> slices;
};

bool validAbsorption (const AcousticMaterial& material) noexcept
{
    return std::all_of (material.absorption.begin(), material.absorption.end(), [] (double value) { return std::isfinite (value) && value >= 0.0; });
}

std::optional<RunPlan> planRun (const WaveFieldRequest& request)
{
    if (request.receiverPositionsM.empty() || ! std::isfinite (request.durationSeconds) || request.durationSeconds <= 0.0
        || request.durationSeconds > WaveFieldRequest::maxDurationSeconds)
        return std::nullopt;
    if (request.threadCount < 1 || request.threadCount > FdtdParallelSolver::maxThreadCount)
        return std::nullopt;
    if (request.freeFieldReference
        && ! (request.freeFieldTailMultiple >= WaveFieldRequest::minFreeFieldTailMultiple
              && request.freeFieldTailMultiple <= WaveFieldRequest::maxFreeFieldTailMultiple))
        return std::nullopt;
    // fitBoundaryAdmittance refuses these; checked here so that the
    // estimate refuses what the simulation refuses.
    if (! std::all_of (request.materials.begin(), request.materials.end(), validAbsorption))
        return std::nullopt;

    auto grid = FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond, { request.maximumFrequencyHz, request.pointsPerWavelength });
    if (! grid)
        return std::nullopt;

    if (! insideRoom (request.sourcePositionM, request.room))
        return std::nullopt;
    for (const auto& position : request.receiverPositionsM)
        if (! insideRoom (position, request.room))
            return std::nullopt;

    RunPlan plan { std::move (*grid), {}, 0, std::nullopt, {}, 0.0, 0.0, 0.0, 0.0, 0.0, 0, std::nullopt };
    plan.pulse = differencedLowPassPulse (plan.grid.sampleRateHz(), excitationCutoffRatio * request.maximumFrequencyHz);
    if (plan.pulse.empty())
        return std::nullopt;

    // The length of the run (docs/wave-acoustics-design.md 6.1): the whole
    // excitation, the direct path to the farthest receiver, then the
    // requested duration. Checked as a double before it becomes an integer.
    double farthestM = 0.0;
    for (const auto& position : request.receiverPositionsM)
        farthestM = std::max (farthestM, distance (position, request.sourcePositionM));
    const auto afterExcitationSamples =
        std::ceil ((request.durationSeconds + farthestM / request.speedOfSoundMetresPerSecond) * plan.grid.sampleRateHz());
    const auto samplesLeft = static_cast<double> (WaveFieldRequest::maxSampleCount) - static_cast<double> (plan.pulse.size());
    if (! (afterExcitationSamples <= samplesLeft))
        return std::nullopt;
    plan.sampleCount = plan.pulse.size() + static_cast<std::size_t> (afterExcitationSamples);

    if (request.slices)
    {
        if (! insideRoom (request.slices->throughM, request.room))
            return std::nullopt;
        plan.slices = planFdtdSlices (plan.grid, *request.slices, request.sourcePositionM, plan.pulse.size(), plan.sampleCount,
                                      request.maximumFrequencyHz);
        if (! plan.slices)
            return std::nullopt;
    }

    // The free-field reference (hybrid-ir-design.md 4.2, 4.3): its length
    // and its box.
    if (request.freeFieldReference)
    {
        const auto c = request.speedOfSoundMetresPerSecond;
        const auto fs = plan.grid.sampleRateHz();
        plan.topFrequencyHz = excitationTopFrequencyHz (plan.pulse, fs);
        plan.slowestVelocity = plan.grid.slowestAxialGroupVelocity (plan.topFrequencyHz);
        if (! (plan.slowestVelocity > 0.0) || ! (plan.slowestVelocity <= c))
            return std::nullopt;
        plan.baseSeconds = farthestM / c + static_cast<double> (plan.pulse.size()) / fs;
        plan.tailSeconds = farthestM * (1.0 / plan.slowestVelocity - 1.0 / c) + freeFieldFadeSeconds + freeFieldMarginSeconds;
        plan.referenceSeconds = plan.baseSeconds + request.freeFieldTailMultiple * plan.tailSeconds;
        const auto samples = std::ceil (plan.referenceSeconds * fs);
        if (! (samples <= static_cast<double> (WaveFieldRequest::maxSampleCount)))
            return std::nullopt;
        plan.referenceSamples = static_cast<std::size_t> (samples);

        const auto found = referenceBox (plan.grid, request.sourcePositionM, request.receiverPositionsM, c * plan.referenceSeconds);
        if (! found)
            return std::nullopt;
        plan.box = *found;
        plan.referenceGrid = plan.grid.withCellCounts (plan.box.counts);
        if (! plan.referenceGrid)
            return std::nullopt;
    }
    return plan;
}

// The cells next to an absorbing face and those faces' cell faces. Along an
// axis the cells that touch none of its absorbing faces are counted;
// a cell is a wall cell unless it is such a cell along every axis.
void countWallCells (const FdtdGrid& grid, const std::array<AcousticMaterial, faceCount>& materials, WaveFieldEstimate& estimate) noexcept
{
    const auto absorbs = [&materials] (Face face) {
        const auto& absorption = materials[faceIndex (face)].absorption;
        return std::any_of (absorption.begin(), absorption.end(), [] (double value) { return value > 0.0; });
    };
    constexpr std::array<std::array<Face, 2>, fdtdAxisCount> faces { { { Face::left, Face::right },
                                                                       { Face::front, Face::back },
                                                                       { Face::floor, Face::ceiling } } };
    std::array<std::size_t, fdtdAxisCount> clear {};
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto n = grid.cellCount (axis);
        const auto lower = absorbs (faces[axis][0]);
        const auto upper = absorbs (faces[axis][1]);
        // With one cell along the axis both faces are on it.
        const auto excluded = n == 1 ? ((lower || upper) ? std::size_t { 1 } : std::size_t { 0 })
                                     : (lower ? std::size_t { 1 } : std::size_t { 0 }) + (upper ? std::size_t { 1 } : std::size_t { 0 });
        clear[axis] = n - excluded;
    }
    estimate.wallCellCount = grid.cellCount() - clear[0] * clear[1] * clear[2];
    std::size_t wallFaces = 0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto across = grid.cellCount ((axis + 1) % fdtdAxisCount) * grid.cellCount ((axis + 2) % fdtdAxisCount);
        for (const auto face : faces[axis])
            if (absorbs (face))
                wallFaces += across;
    }
    estimate.wallFaceCount = wallFaces;
}

WaveFieldEstimate estimatePlan (const WaveFieldRequest& request, const RunPlan& plan)
{
    WaveFieldEstimate estimate;
    estimate.grid = summary (plan.grid);
    estimate.sampleRateHz = plan.grid.sampleRateHz();
    estimate.steps = plan.sampleCount;
    countWallCells (plan.grid, request.materials, estimate);

    const auto receivers = request.receiverPositionsM.size();
    constexpr std::size_t doubleBytes = sizeof (double);
    const auto roomSignals = receivers * plan.sampleCount * doubleBytes;
    const auto wallCells = estimate.wallCellCount * 3 * sizeof (std::size_t);
    const auto wallState = estimate.wallFaceCount * BoundaryFit::maxBranches * 3 * doubleBytes;
    if (plan.slices)
    {
        estimate.sliceRecordingBytes = plan.slices->recordingBytes;
        estimate.sliceResultBytes = plan.slices->resultBytes;
    }
    const auto roomPhase =
        plan.grid.pressureMemoryBytes() + wallCells + wallState + roomSignals + estimate.sliceRecordingBytes + estimate.sliceResultBytes;
    estimate.cellUpdates = static_cast<std::uint64_t> (plan.grid.cellCount()) * static_cast<std::uint64_t> (plan.sampleCount);
    estimate.memoryBytes = roomPhase;

    if (plan.referenceGrid)
    {
        estimate.referenceGrid = summary (*plan.referenceGrid);
        estimate.referenceSteps = plan.referenceSamples;
        estimate.cellUpdates += static_cast<std::uint64_t> (plan.referenceGrid->cellCount()) * static_cast<std::uint64_t> (plan.referenceSamples);
        const auto referencePhase = plan.referenceGrid->pressureMemoryBytes() + roomSignals + receivers * plan.referenceSamples * doubleBytes
                                  + estimate.sliceResultBytes;
        estimate.memoryBytes = std::max (roomPhase, referencePhase);
    }

    if (estimate.memoryBytes > request.budget.maxMemoryBytes)
        estimate.budgetCheck = WaveFieldBudgetCheck::overMemory;
    else if (estimate.cellUpdates > request.budget.maxCellUpdates)
        estimate.budgetCheck = WaveFieldBudgetCheck::overCellUpdates;
    return estimate;
}
} // namespace

std::vector<double> closeFreeFieldReference (std::span<const double> open, double sampleRateHz, double endSeconds)
{
    if (! std::isfinite (sampleRateHz) || ! (sampleRateHz > 0.0) || ! std::isfinite (endSeconds) || ! (endSeconds > 0.0))
        return {};
    const auto endSamples = std::ceil (endSeconds * sampleRateHz);
    const auto kept = endSamples < static_cast<double> (open.size()) ? static_cast<std::size_t> (endSamples) : open.size();
    std::vector<double> closed (open.begin(), open.begin() + static_cast<std::ptrdiff_t> (kept));
    const auto fade = std::min (kept, static_cast<std::size_t> (std::max (1.0, std::round (freeFieldFadeSeconds * sampleRateHz))));
    for (std::size_t i = 0; i < fade; ++i)
    {
        const auto weight = 0.5 * (1.0 + std::cos (std::numbers::pi * static_cast<double> (i + 1) / static_cast<double> (fade)));
        closed[kept - fade + i] *= weight;
    }
    return closed;
}

std::optional<WaveFieldEstimate> estimateWaveField (const WaveFieldRequest& request)
{
    const auto plan = planRun (request);
    if (! plan)
        return std::nullopt;
    return estimatePlan (request, *plan);
}

std::optional<WaveFieldResult> simulateWaveField (const WaveFieldRequest& request, const std::function<bool()>& keepGoing,
                                                  const std::function<void (double)>& progress)
{
    auto plan = planRun (request);
    if (! plan || estimatePlan (request, *plan).budgetCheck != WaveFieldBudgetCheck::withinBudget)
        return std::nullopt;

    const auto& grid = plan->grid;
    auto& pulse = plan->pulse;
    const auto sampleCount = plan->sampleCount;
    const auto& referenceGrid = plan->referenceGrid;
    const auto& box = plan->box;
    const auto referenceSamples = plan->referenceSamples;
    const auto fs = grid.sampleRateHz();

    // The walls, after the cheap checks: a fit took up to about 0.1 s for
    // the shipped materials and does not ask keepGoing. A material that
    // appears on several faces is fitted once. The fit does not depend on
    // the grid (LF-Step 2b).
    std::array<WaveFieldWall, faceCount> walls;
    FdtdWalls admittances;
    for (std::size_t face = 0; face < faceCount; ++face)
    {
        const auto& material = request.materials[face];
        std::optional<BoundaryFit> fit;
        for (std::size_t earlier = 0; earlier < face && ! fit; ++earlier)
            if (request.materials[earlier].absorption == material.absorption)
                fit = walls[earlier].fit;
        if (! fit)
            fit = fitBoundaryAdmittance (material.absorption);
        if (! fit)
            return std::nullopt;
        walls[face] = { material.id, std::move (*fit) };
        admittances[face] = walls[face].fit.admittance;
    }

    const AcousticExcitation source (grid, request.sourcePositionM, request.freeFieldReference ? pulse : std::move (pulse));
    std::vector<AcousticReceiver> receivers;
    receivers.reserve (request.receiverPositionsM.size());
    for (const auto& position : request.receiverPositionsM)
        receivers.emplace_back (grid, position);

    // Progress over the two runs, weighted by their updates.
    double roomShare = 1.0;
    if (referenceGrid)
    {
        const auto roomUpdates = static_cast<double> (grid.cellCount()) * static_cast<double> (sampleCount);
        const auto referenceUpdates = static_cast<double> (referenceGrid->cellCount()) * static_cast<double> (referenceSamples);
        roomShare = roomUpdates / (roomUpdates + referenceUpdates);
    }
    std::function<void (double)> roomProgress;
    if (progress)
    {
        if (referenceGrid)
            roomProgress = [&progress, roomShare] (double fraction) { progress (roomShare * fraction); };
        else
            roomProgress = progress;
    }

    // The slices are recorded during the room's run only; their recording
    // is freed before the reference's.
    std::optional<FdtdSliceRecorder> recorder;
    if (plan->slices)
        recorder.emplace (grid, std::move (*plan->slices), request.threadCount);
    auto run = runFdtdParallel (grid, admittances, source, receivers, sampleCount, request.threadCount, keepGoing, roomProgress,
                                recorder ? &*recorder : nullptr);
    std::shared_ptr<const WaveFieldSlices> slices;
    if (recorder && run.completed)
        slices = std::make_shared<const WaveFieldSlices> (recorder->finish (source.signal()));
    recorder.reset();

    WaveFieldResult result;
    result.receiverSignals = std::move (run.receiverSignals);
    result.sampleRateHz = fs;
    result.validBandUpperHz = request.maximumFrequencyHz;
    result.timeOriginSeconds = 0.0;
    result.excitation = source.signal();
    result.grid = summary (grid);
    result.walls = std::move (walls);
    result.slices = std::move (slices);
    result.completed = run.completed;
    result.solverVersion = waveFieldSolverVersion;

    if (referenceGrid)
    {
        result.freeFieldBaseSeconds = plan->baseSeconds;
        result.freeFieldTailSeconds = plan->tailSeconds;
        result.freeFieldReferenceSeconds = plan->referenceSeconds;
        result.freeFieldTopFrequencyHz = plan->topFrequencyHz;
        result.freeFieldSlowestGroupVelocity = plan->slowestVelocity;
        result.freeFieldGrid = summary (*referenceGrid);
        result.freeFieldSamples = referenceSamples;
        if (run.completed)
        {
            const AcousticExcitation referenceSource (*referenceGrid, inReferenceBox (request.sourcePositionM, box, grid), std::move (pulse));
            std::vector<AcousticReceiver> referenceReceivers;
            referenceReceivers.reserve (request.receiverPositionsM.size());
            for (const auto& position : request.receiverPositionsM)
                referenceReceivers.emplace_back (*referenceGrid, inReferenceBox (position, box, grid));

            std::function<void (double)> referenceProgress;
            if (progress)
                referenceProgress = [&progress, roomShare] (double fraction) { progress (roomShare + (1.0 - roomShare) * fraction); };
            auto reference = runFdtdParallel (*referenceGrid, FdtdWalls {}, referenceSource, referenceReceivers, referenceSamples, request.threadCount,
                                              keepGoing, referenceProgress);
            result.freeFieldSignals = std::move (reference.receiverSignals);
            result.completed = reference.completed;
        }
    }
    return result;
}

} // namespace spatial
