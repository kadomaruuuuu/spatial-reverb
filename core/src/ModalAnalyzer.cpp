#include "spatial/ModalAnalyzer.h"

#include "spatial/Fft.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <queue>

namespace spatial
{
namespace
{
std::array<double, fdtdAxisCount> axisLengthsM (const RoomDimensions& room) noexcept
{
    return { room.widthM, room.depthM, room.heightM };
}

std::vector<double> hannWindowed (std::span<const double> signal)
{
    const auto size = signal.size();
    std::vector<double> windowed (size);
    const auto denominator = static_cast<double> (size - 1);
    for (std::size_t n = 0; n < size; ++n)
        windowed[n] = signal[n] * (0.5 - 0.5 * std::cos (2.0 * std::numbers::pi * static_cast<double> (n) / denominator));
    return windowed;
}

double dtftPower (const std::vector<double>& windowed, double sampleRateHz, double frequencyHz) noexcept
{
    const auto step = 2.0 * std::numbers::pi * frequencyHz / sampleRateHz;
    double real = 0.0;
    double imaginary = 0.0;
    for (std::size_t n = 0; n < windowed.size(); ++n)
    {
        const auto angle = step * static_cast<double> (n);
        real += windowed[n] * std::cos (angle);
        imaginary -= windowed[n] * std::sin (angle);
    }
    return real * real + imaginary * imaginary;
}
} // namespace

double continuousModeFrequencyHz (const RoomDimensions& room, double speedOfSoundMetresPerSecond, const ModeOrder& order) noexcept
{
    const auto lengths = axisLengthsM (room);
    double sum = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        const auto ratio = static_cast<double> (order[axis]) / lengths[axis];
        sum += ratio * ratio;
    }
    return 0.5 * speedOfSoundMetresPerSecond * std::sqrt (sum);
}

double discreteModeFrequencyHz (const FdtdGrid& grid, const ModeOrder& order) noexcept
{
    double sum = 0.0;
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        if (order[axis] >= grid.cellCount (axis))
            return std::numeric_limits<double>::quiet_NaN();
        const auto s = std::sin (static_cast<double> (order[axis]) * std::numbers::pi / (2.0 * static_cast<double> (grid.cellCount (axis))));
        sum += grid.courantSquared (axis) * s * s;
    }
    if (sum > 1.0)
        return std::numeric_limits<double>::quiet_NaN();
    return std::asin (std::sqrt (sum)) / (std::numbers::pi * grid.timeStepSeconds());
}

std::vector<RoomMode> rigidRoomModes (const FdtdGrid& grid, double maximumFrequencyHz)
{
    std::vector<RoomMode> modes;
    if (! (maximumFrequencyHz > 0.0))
        return modes;

    const auto& room = grid.dimensions();
    const auto c = grid.speedOfSound();
    const auto lengths = axisLengthsM (room);
    std::array<std::size_t, fdtdAxisCount> limits {};
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
    {
        // f >= (c / 2) m_a / L_a, so m_a <= 2 f L_a / c.
        const auto highest = std::floor (2.0 * maximumFrequencyHz * lengths[axis] / c);
        limits[axis] = std::min (static_cast<std::size_t> (highest), grid.cellCount (axis) - 1);
    }

    for (std::size_t mx = 0; mx <= limits[0]; ++mx)
        for (std::size_t my = 0; my <= limits[1]; ++my)
            for (std::size_t mz = 0; mz <= limits[2]; ++mz)
            {
                if (mx == 0 && my == 0 && mz == 0)
                    continue;
                const ModeOrder order { mx, my, mz };
                const auto continuous = continuousModeFrequencyHz (room, c, order);
                if (continuous > maximumFrequencyHz)
                    continue;
                modes.push_back ({ order, continuous, discreteModeFrequencyHz (grid, order) });
            }

    std::sort (modes.begin(), modes.end(), [] (const RoomMode& a, const RoomMode& b)
    {
        if (a.continuousFrequencyHz != b.continuousFrequencyHz)
            return a.continuousFrequencyHz < b.continuousFrequencyHz;
        return a.order < b.order;
    });
    return modes;
}

double windowedSpectrumPower (std::span<const double> signal, double sampleRateHz, double frequencyHz)
{
    if (signal.size() < 2)
        return std::numeric_limits<double>::quiet_NaN();
    return dtftPower (hannWindowed (signal), sampleRateHz, frequencyHz);
}

double findSpectralPeakHz (std::span<const double> signal, double sampleRateHz, double lowHz, double highHz)
{
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    if (signal.size() < 2 || ! std::isfinite (sampleRateHz) || sampleRateHz <= 0.0 || ! (lowHz >= 0.0) || ! (highHz > lowHz)
        || highHz > 0.5 * sampleRateHz)
        return nan;

    const auto windowed = hannWindowed (signal);

    // Coarse search on a zero-padded FFT.
    const auto size = std::min (nextPowerOfTwo (8 * signal.size()), std::size_t { 1 } << Fft::maxOrder);
    const Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    std::vector<std::complex<double>> spectrum (fft.size());
    for (std::size_t n = 0; n < windowed.size() && n < spectrum.size(); ++n)
        spectrum[n] = windowed[n];
    fft.forward (spectrum);

    const auto binWidthHz = sampleRateHz / static_cast<double> (fft.size());
    const auto firstBin = static_cast<std::size_t> (std::ceil (lowHz / binWidthHz));
    const auto lastBin = std::min (static_cast<std::size_t> (std::floor (highHz / binWidthHz)), fft.size() / 2);
    auto centreHz = 0.5 * (lowHz + highHz);
    if (firstBin <= lastBin)
    {
        auto best = firstBin;
        for (auto bin = firstBin; bin <= lastBin; ++bin)
            if (std::norm (spectrum[bin]) > std::norm (spectrum[best]))
                best = bin;
        centreHz = static_cast<double> (best) * binWidthHz;
    }

    // Golden-section search for the maximum of the DTFT within one bin.
    auto a = std::max (lowHz, centreHz - binWidthHz);
    auto b = std::min (highHz, centreHz + binWidthHz);
    const auto ratio = 0.5 * (std::sqrt (5.0) - 1.0);
    auto c = b - ratio * (b - a);
    auto d = a + ratio * (b - a);
    auto powerC = dtftPower (windowed, sampleRateHz, c);
    auto powerD = dtftPower (windowed, sampleRateHz, d);
    for (int iteration = 0; iteration < 200 && b - a > 1e-12 * sampleRateHz; ++iteration)
    {
        if (powerC > powerD)
        {
            b = d;
            d = c;
            powerD = powerC;
            c = b - ratio * (b - a);
            powerC = dtftPower (windowed, sampleRateHz, c);
        }
        else
        {
            a = c;
            c = d;
            powerC = powerD;
            d = a + ratio * (b - a);
            powerD = dtftPower (windowed, sampleRateHz, d);
        }
    }
    return 0.5 * (a + b);
}

RoomModeKind roomModeKind (const ModeOrder& order) noexcept
{
    const auto nonZero = static_cast<int> (order[0] > 0) + static_cast<int> (order[1] > 0) + static_cast<int> (order[2] > 0);
    if (nonZero >= 3)
        return RoomModeKind::oblique;
    if (nonZero == 2)
        return RoomModeKind::tangential;
    return RoomModeKind::axial;
}

RoomModeList continuousRoomModes (const RoomDimensions& room, double speedOfSoundMetresPerSecond, double maximumFrequencyHz, std::size_t maxCount)
{
    RoomModeList list;
    const auto lengths = axisLengthsM (room);
    const auto valid = [] (double value) { return std::isfinite (value) && value > 0.0; };
    if (! valid (speedOfSoundMetresPerSecond) || ! valid (maximumFrequencyHz) || ! valid (lengths[0]) || ! valid (lengths[1]) || ! valid (lengths[2]))
        return list;

    std::array<std::size_t, fdtdAxisCount> limits {};
    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        // f >= (c / 2) m_a / L_a, so m_a <= 2 f L_a / c.
        limits[axis] = static_cast<std::size_t> (std::floor (2.0 * maximumFrequencyHz * lengths[axis] / speedOfSoundMetresPerSecond));

    // The order of rigidRoomModes: by the frequency, then by the numbers.
    const auto lower = [] (const RoomMode& a, const RoomMode& b) {
        if (a.continuousFrequencyHz != b.continuousFrequencyHz)
            return a.continuousFrequencyHz < b.continuousFrequencyHz;
        return a.order < b.order;
    };
    // The lowest maxCount so far, the highest of them on top.
    std::priority_queue<RoomMode, std::vector<RoomMode>, decltype (lower)> lowest (lower);
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (std::size_t mx = 0; mx <= limits[0]; ++mx)
        for (std::size_t my = 0; my <= limits[1]; ++my)
            for (std::size_t mz = 0; mz <= limits[2]; ++mz)
            {
                if (mx == 0 && my == 0 && mz == 0)
                    continue;
                const ModeOrder order { mx, my, mz };
                const RoomMode mode { order, continuousModeFrequencyHz (room, speedOfSoundMetresPerSecond, order), nan };
                if (mode.continuousFrequencyHz > maximumFrequencyHz)
                    continue;
                ++list.totalCount;
                if (maxCount == 0)
                    continue;
                if (lowest.size() < maxCount)
                    lowest.push (mode);
                else if (lower (mode, lowest.top()))
                {
                    lowest.pop();
                    lowest.push (mode);
                }
            }

    list.modes.resize (lowest.size());
    for (auto index = list.modes.size(); index-- > 0;)
    {
        list.modes[index] = lowest.top();
        lowest.pop();
    }
    return list;
}

LevelSpectrum levelSpectrum (std::span<const float> signal, double sampleRateHz, double maximumHz)
{
    LevelSpectrum result;
    if (signal.empty() || ! std::isfinite (sampleRateHz) || ! (sampleRateHz > 0.0) || ! (maximumHz >= 0.0))
        return result;

    const auto wanted = std::max (signal.size(), static_cast<std::size_t> (std::ceil (sampleRateHz)));
    const auto size = nextPowerOfTwo (wanted);
    if (size < wanted || size > (std::size_t { 1 } << Fft::maxOrder))
        return result;
    const Fft fft (static_cast<unsigned> (std::countr_zero (size)));
    std::vector<std::complex<double>> spectrum (size);
    for (std::size_t n = 0; n < signal.size(); ++n)
        spectrum[n] = static_cast<double> (signal[n]);
    fft.forward (spectrum);

    result.binHz = sampleRateHz / static_cast<double> (size);
    // The bins below fs / 2: 0 .. size / 2 - 1.
    const auto belowNyquist = size / 2;
    const auto byFrequency = std::floor (maximumHz / result.binHz);
    const auto count = byFrequency >= static_cast<double> (belowNyquist) ? belowNyquist : static_cast<std::size_t> (byFrequency) + 1;
    result.levelsDb.resize (count);
    for (std::size_t bin = 0; bin < count; ++bin)
    {
        const auto magnitude = std::abs (spectrum[bin]);
        result.levelsDb[bin] = magnitude > 0.0 ? std::max (spectrumFloorDb, 20.0 * std::log10 (magnitude)) : spectrumFloorDb;
    }
    return result;
}

std::vector<SpectralPeak> findProminentPeaks (const LevelSpectrum& spectrum, double lowHz, double highHz, double minProminenceDb)
{
    std::vector<SpectralPeak> peaks;
    const auto& levels = spectrum.levelsDb;
    if (levels.size() < 3 || ! (spectrum.binHz > 0.0) || ! (highHz >= lowHz) || ! std::isfinite (lowHz) || ! std::isfinite (highHz))
        return peaks;

    const auto first = static_cast<std::size_t> (std::ceil (std::max (lowHz, 0.0) / spectrum.binHz));
    const auto lastWanted = std::floor (highHz / spectrum.binHz);
    if (lastWanted < 0.0)
        return peaks;
    const auto last = std::min (levels.size() - 1, static_cast<std::size_t> (lastWanted));
    if (last < first + 2)
        return peaks;

    for (auto bin = first + 1; bin < last; ++bin)
    {
        const auto level = levels[bin];
        if (! (level > levels[bin - 1]) || level < levels[bin + 1])
            continue;

        // The lowest level on each side, up to the nearest higher bin or the
        // end of the range.
        auto leftBase = level;
        for (auto index = bin; index-- > first;)
        {
            if (levels[index] > level)
                break;
            leftBase = std::min (leftBase, levels[index]);
        }
        auto rightBase = level;
        for (auto index = bin + 1; index <= last; ++index)
        {
            if (levels[index] > level)
                break;
            rightBase = std::min (rightBase, levels[index]);
        }
        const auto prominence = level - std::max (leftBase, rightBase);
        if (prominence < minProminenceDb)
            continue;

        // The vertex of the parabola through the three levels.
        const auto before = levels[bin - 1];
        const auto after = levels[bin + 1];
        const auto curvature = before - 2.0 * level + after;
        auto offset = 0.0;
        if (curvature < 0.0)
            offset = std::clamp (0.5 * (before - after) / curvature, -0.5, 0.5);
        const auto vertex = level - 0.25 * (before - after) * offset;
        peaks.push_back ({ (static_cast<double> (bin) + offset) * spectrum.binHz, vertex, prominence });
    }
    return peaks;
}

} // namespace spatial
