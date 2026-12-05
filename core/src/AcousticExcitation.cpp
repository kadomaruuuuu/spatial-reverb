#include "spatial/AcousticExcitation.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace spatial
{
namespace
{
// Modified Bessel function of the first kind, order 0, by its power series.
double besselI0 (double x) noexcept
{
    const auto half = 0.5 * x;
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 500; ++k)
    {
        const auto factor = half / static_cast<double> (k);
        term *= factor * factor;
        sum += term;
        if (term < 1e-17 * sum)
            break;
    }
    return sum;
}

double sinc (double x) noexcept
{
    if (x == 0.0)
        return 1.0;
    const auto px = std::numbers::pi * x;
    return std::sin (px) / px;
}
} // namespace

double pointSourceGain (const FdtdGrid& grid) noexcept
{
    const auto c = grid.speedOfSound();
    const auto dt = grid.timeStepSeconds();
    return 4.0 * std::numbers::pi * c * c * dt * dt / grid.cellVolumeM3();
}

std::vector<double> lowPassPulse (double sampleRateHz, double cutoffHz)
{
    if (! std::isfinite (sampleRateHz) || ! std::isfinite (cutoffHz) || sampleRateHz <= 0.0 || cutoffHz <= 0.0
        || cutoffHz >= 0.5 * sampleRateHz)
        return {};

    // Check the half length as a double before it becomes an integer: the
    // ratio of two finite values can exceed any integer (or be infinite).
    const auto halfSamples = std::ceil (LowPassPulseShape::halfWidthPeriods * sampleRateHz / cutoffHz);
    if (! (halfSamples <= static_cast<double> (LowPassPulseShape::maxHalfWidthSamples)))
        return {};
    const auto half = static_cast<std::size_t> (halfSamples);
    const auto length = 2 * half + 1;
    const auto normalisedCutoff = 2.0 * cutoffHz / sampleRateHz;
    const auto windowScale = 1.0 / besselI0 (LowPassPulseShape::kaiserBeta);

    std::vector<double> pulse (length);
    double sum = 0.0;
    for (std::size_t n = 0; n < length; ++n)
    {
        const auto offset = static_cast<double> (n) - static_cast<double> (half);
        const auto ratio = offset / static_cast<double> (half);
        const auto window = besselI0 (LowPassPulseShape::kaiserBeta * std::sqrt (std::max (0.0, 1.0 - ratio * ratio))) * windowScale;
        pulse[n] = normalisedCutoff * sinc (normalisedCutoff * offset) * window;
        sum += pulse[n];
    }
    for (auto& value : pulse)
        value /= sum;
    return pulse;
}

std::vector<double> differencedLowPassPulse (double sampleRateHz, double cutoffHz)
{
    const auto pulse = lowPassPulse (sampleRateHz, cutoffHz);
    if (pulse.empty())
        return {};

    std::vector<double> differenced (pulse.size() + 2, 0.0);
    for (std::size_t n = 0; n < differenced.size(); ++n)
    {
        const auto at = [&pulse] (std::size_t index, std::size_t back) noexcept
        {
            return index >= back && index - back < pulse.size() ? pulse[index - back] : 0.0;
        };
        differenced[n] = at (n, 0) - 2.0 * at (n, 1) + at (n, 2);
    }
    return differenced;
}

AcousticExcitation::AcousticExcitation (const FdtdGrid& grid, const Vec3& positionM, std::vector<double> signalPaM)
    : position (positionM),
      cellWeights (grid.pointWeights (positionM)),
      sourceGain (pointSourceGain (grid)),
      samples (std::move (signalPaM))
{
}

} // namespace spatial
