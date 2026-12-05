#pragma once

#include "spatial/AcousticImpedanceModel.h"
#include "spatial/AcousticMaterial.h"
#include "spatial/RoomModel.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace spatial
{

// The entry of the low-frequency wave simulation: the fourth extension point
// of docs/architecture.md 6. Callers see only the request and the result;
// neither names the numerical method. There is one method (FDTD,
// docs/acoustic-model.md 8) and no interface to choose between methods; a
// second method would keep these two types and split the entry then.
//
// The walls are locally reacting, with impedances fitted to the materials'
// absorption coefficients (docs/acoustic-model.md 8.10); the assumptions of
// that conversion come back in the result.

struct WaveFieldRequest
{
    // The same as the grid's default (8; docs/fdtd-numerical-scheme.md 5.4).
    static constexpr double defaultPointsPerWavelength = 8.0;
    // Longest duration accepted (the longest IR is 10 s).
    static constexpr double maxDurationSeconds = 60.0;
    // Longest run accepted, in samples of the simulation's own rate (2^24,
    // 128 MiB per receiver signal). A guard against requests whose grid has
    // a very high sample rate (a room of millimetres) or whose excitation is
    // very long (a maximum frequency far below the room's lowest mode); a
    // 10 s IR at 1 kHz and the default 8 points per wavelength needs about
    // 1.5 * 10^5.
    // The real budget is set in LF-Step 5.
    static constexpr std::size_t maxSampleCount = std::size_t { 1 } << 24;

    RoomDimensions room;
    // One material per face, in the order of Face. Only the absorption
    // coefficients are used (not the scattering). The default material
    // absorbs nothing: a rigid wall.
    std::array<AcousticMaterial, faceCount> materials {};
    double speedOfSoundMetresPerSecond = 0.0;
    Vec3 sourcePositionM;
    std::vector<Vec3> receiverPositionsM;
    // Upper edge of the band the simulation is accurate in.
    double maximumFrequencyHz = 200.0;
    // Grid points per wavelength at maximumFrequencyHz.
    double pointsPerWavelength = defaultPointsPerWavelength;
    // Length of the response wanted after the excitation and the direct path
    // (T). The run lasts the whole excitation (L samples), the travel time to
    // the farthest receiver and then T: L + ceil((T + d_max / c) fs) samples
    // (docs/wave-acoustics-design.md 6.1). The excitation is never cut off,
    // however short T is.
    double durationSeconds = 1.0;
};

// How a face's material became a wall (the assumptions, for display).
struct WaveFieldWall
{
    std::string materialId;
    // The fitted admittance, the octave bands used with their target and
    // fitted absorption, the clamped bands, the extrapolation below 125 Hz,
    // the fit error and whether it is within the tolerance.
    BoundaryFit fit;
};

// What the simulation grid was, for display and budgets.
struct WaveFieldGridSummary
{
    std::array<std::size_t, 3> cellCounts {};
    std::array<double, 3> spacingM {};
    std::size_t cellCount = 0;
    std::size_t memoryBytes = 0;
};

struct WaveFieldResult
{
    // receiverSignals[r][n]: the pressure (Pa) at receiver r at time
    // timeOriginSeconds + n / sampleRateHz, in response to `excitation`.
    // Each has the length of the run (see WaveFieldRequest::durationSeconds);
    // shorter when the run was stopped.
    std::vector<std::vector<double>> receiverSignals;
    // The simulation's own sample rate (not the host's).
    double sampleRateHz = 0.0;
    // Upper edge of the valid band (the request's maximum frequency).
    double validBandUpperHz = 0.0;
    // Time of sample 0, counted from the moment sample 0 of the excitation is
    // emitted. Dividing the spectra of a receiver signal and of `excitation`,
    // both counted from sample 0, gives the impulse response from that moment
    // (docs/fdtd-numerical-scheme.md 6.5).
    double timeOriginSeconds = 0.0;
    // The source strength s^n (Pa m) that was emitted, at sampleRateHz. In
    // free field the pressure at distance r is s(t - r/c) / r.
    std::vector<double> excitation;
    WaveFieldGridSummary grid;
    // The six walls, in the order of Face.
    std::array<WaveFieldWall, faceCount> walls;
    bool completed = false;
};

// Simulates the request on the calling thread. keepGoing, if given, is asked
// before each time step and stops the run when it returns false (the result
// then has completed = false); progress, if given, receives the fraction
// done. Empty when the request is not valid: a grid cannot be made for it
// (see FdtdGrid::create), there is no receiver, a position is outside the
// room or not finite, the duration is not positive or above
// maxDurationSeconds, the excitation cannot be made for the grid's sample
// rate (see lowPassPulse), the run would be longer than maxSampleCount
// samples, or a material's absorption coefficient is not finite or is
// negative. These checks come before any large allocation.
[[nodiscard]] std::optional<WaveFieldResult> simulateWaveField (const WaveFieldRequest& request, const std::function<bool()>& keepGoing = {},
                                                                const std::function<void (double)>& progress = {});

} // namespace spatial
