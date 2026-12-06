#include "spatial/WaveField.h"

#include "spatial/AcousticExcitation.h"
#include "spatial/AcousticReceiver.h"
#include "spatial/FdtdGrid.h"
#include "spatial/FdtdSolver.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace spatial
{
namespace
{
static_assert (WaveFieldRequest::defaultPointsPerWavelength == FdtdGridSettings::defaultPointsPerWavelength);

// Cutoff of the provisional excitation, relative to the maximum frequency
// (the same as the LF-Step 0 probe, fdtd-numerical-scheme.md 11).
constexpr double excitationCutoffRatio = 1.2;

bool insideRoom (const Vec3& point, const RoomDimensions& room) noexcept
{
    const auto within = [] (double value, double upper) noexcept { return std::isfinite (value) && value >= 0.0 && value <= upper; };
    return within (point.x, room.widthM) && within (point.y, room.depthM) && within (point.z, room.heightM);
}
} // namespace

std::optional<WaveFieldResult> simulateWaveField (const WaveFieldRequest& request, const std::function<bool()>& keepGoing,
                                                  const std::function<void (double)>& progress)
{
    if (request.receiverPositionsM.empty() || ! std::isfinite (request.durationSeconds) || request.durationSeconds <= 0.0
        || request.durationSeconds > WaveFieldRequest::maxDurationSeconds)
        return std::nullopt;

    const auto grid = FdtdGrid::create (request.room, request.speedOfSoundMetresPerSecond,
                                        { request.maximumFrequencyHz, request.pointsPerWavelength });
    if (! grid)
        return std::nullopt;

    if (! insideRoom (request.sourcePositionM, request.room))
        return std::nullopt;
    for (const auto& position : request.receiverPositionsM)
        if (! insideRoom (position, request.room))
            return std::nullopt;

    auto pulse = differencedLowPassPulse (grid->sampleRateHz(), excitationCutoffRatio * request.maximumFrequencyHz);
    if (pulse.empty())
        return std::nullopt;

    // The length of the run (docs/wave-acoustics-design.md 6.1): the whole
    // excitation, the direct path to the farthest receiver, then the
    // requested duration. Checked as a double before it becomes an integer.
    double farthestM = 0.0;
    for (const auto& position : request.receiverPositionsM)
        farthestM = std::max (farthestM, distance (position, request.sourcePositionM));
    const auto afterExcitationSamples =
        std::ceil ((request.durationSeconds + farthestM / request.speedOfSoundMetresPerSecond) * grid->sampleRateHz());
    const auto samplesLeft = static_cast<double> (WaveFieldRequest::maxSampleCount) - static_cast<double> (pulse.size());
    if (! (afterExcitationSamples <= samplesLeft))
        return std::nullopt;
    const auto sampleCount = pulse.size() + static_cast<std::size_t> (afterExcitationSamples);

    // The walls, after the cheap checks: a fit took up to about 0.1 s for
    // the shipped materials and does not ask keepGoing. A material that
    // appears on several faces is fitted once.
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
            fit = fitBoundaryAdmittance (material.absorption, request.maximumFrequencyHz, grid->timeStepSeconds());
        if (! fit)
            return std::nullopt;
        walls[face] = { material.id, std::move (*fit) };
        admittances[face] = walls[face].fit.admittance;
    }

    const AcousticExcitation source (*grid, request.sourcePositionM, std::move (pulse));
    std::vector<AcousticReceiver> receivers;
    receivers.reserve (request.receiverPositionsM.size());
    for (const auto& position : request.receiverPositionsM)
        receivers.emplace_back (*grid, position);

    auto run = runFdtd (*grid, admittances, source, receivers, sampleCount, keepGoing, progress);

    WaveFieldResult result;
    result.receiverSignals = std::move (run.receiverSignals);
    result.sampleRateHz = grid->sampleRateHz();
    result.validBandUpperHz = request.maximumFrequencyHz;
    result.timeOriginSeconds = 0.0;
    result.excitation = source.signal();
    result.grid = { grid->cellCounts(), grid->spacingsM(), grid->cellCount(), grid->pressureMemoryBytes() };
    result.walls = std::move (walls);
    result.completed = run.completed;
    return result;
}

} // namespace spatial
