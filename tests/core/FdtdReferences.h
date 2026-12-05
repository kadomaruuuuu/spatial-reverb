#pragma once

// Implementations used only by the tests of the low-frequency wave
// simulation (docs/wave-acoustics-validation.md 2 and 3). They compute the
// same discrete system as spatial::FdtdSolver in a different way, so the
// solver can be compared with them sample by sample.

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdGrid.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace spatial::test
{

// The staggered grid (pressure at the cell centres, particle velocity on the
// inner faces, Yee's arrangement): validation 2, item 15. Rigid walls keep the
// velocity on the wall faces at 0. With the volume velocity of the source
// q^{n+1/2} = (4 pi dt / rho) sum_{k <= n} s^k, eliminating the velocity gives
// exactly the pressure-only update of FdtdSolver, so the two agree to
// rounding. rho cancels; any positive value gives the same pressure.
class StaggeredFdtd
{
public:
    explicit StaggeredFdtd (const FdtdGrid& grid, double densityKgPerM3 = 1.2)
        : cells (grid), rho (densityKgPerM3), pressure (grid.cellCount(), 0.0)
    {
        for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
            velocity[axis].assign (grid.cellCount(), 0.0); // entry of face (cell, cell + 1 along axis)
    }

    // One step: v^{n+1/2} from p^n, then p^{n+1} with the source's
    // cumulative volume velocity.
    void advance (const FdtdPointWeights& weights, double sourceValuePaM)
    {
        const auto dt = cells.timeStepSeconds();
        const auto c = cells.speedOfSound();
        const auto nx = cells.cellCount (0);
        const auto ny = cells.cellCount (1);
        const auto nz = cells.cellCount (2);
        const std::array<std::size_t, fdtdAxisCount> strides { 1, nx, nx * ny };

        for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
        {
            const auto factor = dt / (rho * cells.spacingM (axis));
            for (std::size_t k = 0; k < nz; ++k)
                for (std::size_t j = 0; j < ny; ++j)
                    for (std::size_t i = 0; i < nx; ++i)
                    {
                        const std::array<std::size_t, fdtdAxisCount> position { i, j, k };
                        if (position[axis] + 1 >= cells.cellCount (axis))
                            continue; // wall face: v = 0
                        const auto here = cells.cellIndex (i, j, k);
                        velocity[axis][here] -= factor * (pressure[here + strides[axis]] - pressure[here]);
                    }
        }

        cumulativeSource += sourceValuePaM;
        const auto volumeVelocity = 4.0 * std::numbers::pi * dt / rho * cumulativeSource;

        for (std::size_t k = 0; k < nz; ++k)
            for (std::size_t j = 0; j < ny; ++j)
                for (std::size_t i = 0; i < nx; ++i)
                {
                    const auto here = cells.cellIndex (i, j, k);
                    const std::array<std::size_t, fdtdAxisCount> position { i, j, k };
                    double divergence = 0.0;
                    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
                    {
                        const auto upper = position[axis] + 1 < cells.cellCount (axis) ? velocity[axis][here] : 0.0;
                        const auto lower = position[axis] > 0 ? velocity[axis][here - strides[axis]] : 0.0;
                        divergence += (upper - lower) / cells.spacingM (axis);
                    }
                    pressure[here] -= rho * c * c * dt * divergence;
                }

        for (const auto& [cell, weight] : weights)
            pressure[cell] += rho * c * c * dt * weight * volumeVelocity / cells.cellVolumeM3();
    }

    [[nodiscard]] std::span<const double> current() const noexcept { return pressure; }

private:
    FdtdGrid cells;
    double rho;
    std::vector<double> pressure;
    std::array<std::vector<double>, fdtdAxisCount> velocity;
    double cumulativeSource = 0.0;
};

// Receiver signals of the staggered grid, recorded like spatial::runFdtd
// (sample n is p^n, p^0 = 0).
inline std::vector<std::vector<double>> runStaggered (const FdtdGrid& grid, const AcousticExcitation& source,
                                                      std::span<const AcousticReceiver> receivers, std::size_t sampleCount)
{
    std::vector<std::vector<double>> signals (receivers.size(), std::vector<double> (sampleCount, 0.0));
    StaggeredFdtd solver (grid);
    for (std::size_t n = 0; n < sampleCount; ++n)
    {
        if (n > 0)
            solver.advance (source.weights(), source.value (n - 1));
        for (std::size_t r = 0; r < receivers.size(); ++r)
            signals[r][n] = receivers[r].read (solver.current());
    }
    return signals;
}

// The discrete system solved mode by mode: validation 3, item 6. On the
// cell-centred grid with rigid walls the eigenvectors of the update are the
// DCT-II basis vectors
//   phi_m(i, j, k) = cos(pi m_x (i + 1/2) / N_x) cos(pi m_y (j + 1/2) / N_y) cos(pi m_z (k + 1/2) / N_z),
// with |phi_m|^2 = prod_a (N_a if m_a = 0, else N_a / 2). Each mode follows
//   a^{n+1} = (2 - 4 sum_a lambda_a^2 sin^2(pi m_a / (2 N_a))) a^n - a^{n-1} + gain (w . phi_m) s^n / |phi_m|^2
// and the receiver reads sum_m (u . phi_m) a^n_m. This is exact for the
// discrete system and shares no code with FdtdSolver.
inline std::vector<std::vector<double>> runModalSum (const FdtdGrid& grid, const AcousticExcitation& source,
                                                     std::span<const AcousticReceiver> receivers, std::size_t sampleCount)
{
    const auto nx = grid.cellCount (0);
    const auto ny = grid.cellCount (1);
    const auto nz = grid.cellCount (2);
    const std::array<std::size_t, fdtdAxisCount> counts { nx, ny, nz };

    // Cell (i, j, k) of a flat index.
    const auto coordinates = [nx, ny] (std::size_t index)
    {
        return std::array<std::size_t, fdtdAxisCount> { index % nx, (index / nx) % ny, index / (nx * ny) };
    };

    std::vector<std::vector<double>> signals (receivers.size(), std::vector<double> (sampleCount, 0.0));
    std::vector<double> receiverProjection (receivers.size());

    for (std::size_t mz = 0; mz < nz; ++mz)
        for (std::size_t my = 0; my < ny; ++my)
            for (std::size_t mx = 0; mx < nx; ++mx)
            {
                const std::array<std::size_t, fdtdAxisCount> order { mx, my, mz };
                const auto basis = [&] (std::size_t index)
                {
                    const auto cell = coordinates (index);
                    double value = 1.0;
                    for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
                        value *= std::cos (std::numbers::pi * static_cast<double> (order[axis]) * (static_cast<double> (cell[axis]) + 0.5)
                                           / static_cast<double> (counts[axis]));
                    return value;
                };

                double norm = 1.0;
                double stiffness = 0.0;
                for (std::size_t axis = 0; axis < fdtdAxisCount; ++axis)
                {
                    norm *= order[axis] == 0 ? static_cast<double> (counts[axis]) : 0.5 * static_cast<double> (counts[axis]);
                    const auto s = std::sin (std::numbers::pi * static_cast<double> (order[axis]) / (2.0 * static_cast<double> (counts[axis])));
                    stiffness += grid.courantSquared (axis) * s * s;
                }
                const auto factor = 2.0 - 4.0 * stiffness;

                double sourceProjection = 0.0;
                for (const auto& [cell, weight] : source.weights())
                    sourceProjection += weight * basis (cell);
                for (std::size_t r = 0; r < receivers.size(); ++r)
                {
                    receiverProjection[r] = 0.0;
                    for (const auto& [cell, weight] : receivers[r].weights())
                        receiverProjection[r] += weight * basis (cell);
                }
                const auto drive = source.gain() * sourceProjection / norm;

                double previous = 0.0; // a^{n-1}
                double current = 0.0;  // a^n
                for (std::size_t n = 0; n < sampleCount; ++n)
                {
                    if (n > 0)
                    {
                        const auto next = factor * current - previous + drive * source.value (n - 1);
                        previous = current;
                        current = next;
                    }
                    for (std::size_t r = 0; r < receivers.size(); ++r)
                        signals[r][n] += receiverProjection[r] * current;
                }
            }
    return signals;
}

// Largest absolute value over all signals.
inline double peakMagnitude (const std::vector<std::vector<double>>& signals)
{
    double peak = 0.0;
    for (const auto& signal : signals)
        for (const auto value : signal)
            peak = std::max (peak, std::abs (value));
    return peak;
}

// Largest absolute difference between two sets of signals of the same shape.
inline double largestDifference (const std::vector<std::vector<double>>& a, const std::vector<std::vector<double>>& b)
{
    double largest = 0.0;
    for (std::size_t r = 0; r < a.size() && r < b.size(); ++r)
        for (std::size_t n = 0; n < a[r].size() && n < b[r].size(); ++n)
            largest = std::max (largest, std::abs (a[r][n] - b[r][n]));
    return largest;
}

// The discrete-time Fourier transform sum_n x[n] exp(-j 2 pi f n / fs),
// evaluated directly.
inline std::complex<double> dtft (std::span<const double> signal, double sampleRateHz, double frequencyHz)
{
    std::complex<double> sum {};
    const auto step = 2.0 * std::numbers::pi * frequencyHz / sampleRateHz;
    for (std::size_t n = 0; n < signal.size(); ++n)
    {
        const auto angle = step * static_cast<double> (n);
        sum += signal[n] * std::complex<double> { std::cos (angle), -std::sin (angle) };
    }
    return sum;
}

} // namespace spatial::test
