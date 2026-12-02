#pragma once

namespace spatial::detail
{

// Clamps value into [low, high]. NaN becomes low, so that a broken input
// cannot reach the simulation.
[[nodiscard]] constexpr double clampOrLow (double value, double low, double high) noexcept
{
    if (value >= low)
        return value <= high ? value : high;
    return low; // below the range, or NaN
}

} // namespace spatial::detail
