#include "spatial/Reflection.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace spatial
{

namespace
{
// Two unit vectors that form a right-handed orthonormal basis with n.
// T. Duff et al., "Building an Orthonormal Basis, Revisited", Journal of
// Computer Graphics Techniques 6(1), 2017, listing 3.
void orthonormalBasis (const Vec3& n, Vec3& b1, Vec3& b2) noexcept
{
    const auto sign = std::copysign (1.0, n.z);
    const auto a = -1.0 / (sign + n.z);
    const auto b = n.x * n.y * a;
    b1 = { 1.0 + sign * n.x * n.x * a, sign * b, -sign * n.x };
    b2 = { b, sign + n.y * n.y * a, -n.y };
}
} // namespace

SimulationBands reflectionEnergyFactors (const AcousticMaterial& material) noexcept
{
    auto factors = material.simulationAbsorption();
    for (auto& value : factors)
        value = 1.0 - value;
    return factors;
}

Vec3 uniformSphereDirection (double u1, double u2) noexcept
{
    const auto z = 1.0 - 2.0 * u1;
    const auto radius = std::sqrt (std::max (0.0, 1.0 - z * z));
    const auto azimuth = 2.0 * std::numbers::pi * u2;
    return { radius * std::cos (azimuth), radius * std::sin (azimuth), z };
}

Vec3 lambertDirection (const Vec3& normal, double u1, double u2) noexcept
{
    const auto sinTheta = std::sqrt (u1);
    const auto cosTheta = std::sqrt (std::max (0.0, 1.0 - u1));
    const auto azimuth = 2.0 * std::numbers::pi * u2;

    Vec3 b1;
    Vec3 b2;
    orthonormalBasis (normal, b1, b2);
    return sinTheta * std::cos (azimuth) * b1 + sinTheta * std::sin (azimuth) * b2 + cosTheta * normal;
}

} // namespace spatial
