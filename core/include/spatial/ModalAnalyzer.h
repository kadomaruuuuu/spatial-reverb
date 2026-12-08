#pragma once

#include "spatial/FdtdGrid.h"
#include "spatial/RoomModel.h"

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace spatial
{

// Room modes of the rigid box and spectral peaks (docs/acoustic-model.md 8.5,
// docs/fdtd-numerical-scheme.md 5.3).

// Mode numbers (m_x, m_y, m_z).
using ModeOrder = std::array<std::size_t, fdtdAxisCount>;

struct RoomMode
{
    ModeOrder order {};
    double continuousFrequencyHz = 0.0;
    double discreteFrequencyHz = 0.0;
};

// The mode of the continuous rigid box (R26 eq. (2.41)):
//   f = (c / 2) sqrt((m_x / L_x)^2 + (m_y / L_y)^2 + (m_z / L_z)^2).
[[nodiscard]] double continuousModeFrequencyHz (const RoomDimensions& room, double speedOfSoundMetresPerSecond, const ModeOrder& order) noexcept;

// The eigenfrequency of the same mode on the grid with rigid walls
// (fdtd-numerical-scheme.md 5.3):
//   f = (1 / (pi dt)) arcsin(sqrt(sum_a lambda_a^2 sin^2(m_a pi / (2 N_a)))).
// NaN when m_a >= N_a on an axis or the argument of arcsin exceeds 1.
[[nodiscard]] double discreteModeFrequencyHz (const FdtdGrid& grid, const ModeOrder& order) noexcept;

// Every mode except (0, 0, 0) whose continuous frequency is at most
// maximumFrequencyHz and whose numbers fit the grid (m_a < N_a), with both
// frequencies, sorted by the continuous frequency (then by the numbers).
[[nodiscard]] std::vector<RoomMode> rigidRoomModes (const FdtdGrid& grid, double maximumFrequencyHz);

// The frequency of the largest magnitude of the Hann-windowed signal's
// spectrum within [lowHz, highHz]. A zero-padded FFT (at least 8 times the
// signal length) finds the largest bin; the discrete-time Fourier transform,
// evaluated directly, is then maximised within one bin of it by
// golden-section search. NaN when the signal has fewer than 2 samples or the
// range is empty or outside 0 .. fs / 2.
[[nodiscard]] double findSpectralPeakHz (std::span<const double> signal, double sampleRateHz, double lowHz, double highHz);

// |DTFT|^2 of the Hann-windowed signal at frequencyHz (the quantity
// findSpectralPeakHz maximises).
[[nodiscard]] double windowedSpectrumPower (std::span<const double> signal, double sampleRateHz, double frequencyHz);

// ---- The mode list of the low band's display (LF-Step 7) ----

// A mode by how many of its numbers are not 0: axial (one), tangential (two)
// or oblique (three) (R26 2.4).
enum class RoomModeKind
{
    axial,
    tangential,
    oblique
};

// The kind of (m_x, m_y, m_z); axial for (0, 0, 0).
[[nodiscard]] RoomModeKind roomModeKind (const ModeOrder& order) noexcept;

struct RoomModeList
{
    // The lowest modes, sorted as rigidRoomModes sorts them. Their
    // discreteFrequencyHz is NaN: there is no grid.
    std::vector<RoomMode> modes;
    // Every mode up to the frequency (also those not in `modes`).
    std::size_t totalCount = 0;
};

// The modes of the continuous rigid box (continuousModeFrequencyHz), without a
// grid: every mode except (0, 0, 0) whose frequency is at most
// maximumFrequencyHz. `modes` holds the lowest maxCount of them. Empty when
// the speed of sound or a length of the room is not positive and finite, or
// maximumFrequencyHz is not positive.
[[nodiscard]] RoomModeList continuousRoomModes (const RoomDimensions& room, double speedOfSoundMetresPerSecond, double maximumFrequencyHz,
                                                std::size_t maxCount);

// The level of a spectrum bin whose magnitude is 0.
inline constexpr double spectrumFloorDb = -300.0;

// The level spectrum of a signal: its discrete Fourier transform, without a
// window, zero-padded to the smallest power of two that is at least the
// signal's length and the sample rate (so the bins are at most 1 Hz apart),
// as 20 log10 |X[k]| dB for the bins k = 0, 1, ... with k binHz at most
// maximumHz (and below fs / 2). No scale is applied: a unit impulse is 0 dB at
// every frequency, so an IR whose direct sound at 1 m is a unit impulse has
// the level of the 1 m free field at 0 dB. A magnitude of 0 gives
// spectrumFloorDb. Empty when the signal is empty, the rate is not positive
// and finite, maximumHz is negative, or the transform would exceed
// Fft::maxOrder.
struct LevelSpectrum
{
    double binHz = 0.0;
    std::vector<double> levelsDb;
};

[[nodiscard]] LevelSpectrum levelSpectrum (std::span<const float> signal, double sampleRateHz, double maximumHz);

// A peak of a level spectrum.
struct SpectralPeak
{
    double frequencyHz = 0.0;
    double levelDb = 0.0;
    double prominenceDb = 0.0;
};

// The prominence a peak of the mode list needs (owner's decision, 2026-12-07,
// LF-Step 7).
inline constexpr double modalPeakProminenceDb = 3.0;

// The peaks of the spectrum between lowHz and highHz (docs/acoustic-model.md
// 8.13): the bins in the range whose level is above that of the bin before
// and not below that of the bin after, both also in the range, and whose
// prominence is at least minProminenceDb. The prominence of a peak is its
// level minus the higher of the two lowest levels between it and the nearest
// bin of a higher level on either side, or the end of the range when there is
// none (the topographic prominence, as SciPy's peak_prominences with the
// range as the window; R39). frequencyHz and levelDb are the vertex of the
// parabola through the levels of the peak's bin and its two neighbours. Sorted
// by frequency.
[[nodiscard]] std::vector<SpectralPeak> findProminentPeaks (const LevelSpectrum& spectrum, double lowHz, double highHz,
                                                            double minProminenceDb = modalPeakProminenceDb);

} // namespace spatial
