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

} // namespace spatial
