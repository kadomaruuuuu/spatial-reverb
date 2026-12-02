#pragma once

#include "spatial/AcousticMaterial.h"
#include "spatial/FrequencyBands.h"
#include "spatial/Vec3.h"

namespace spatial
{

// How the energy E arriving at a face divides (docs/acoustic-model.md 4.1):
// absorbed alpha*E, mirror-reflected (1-alpha)(1-s)*E, and scattered
// (1-alpha)*s*E, where alpha is the absorption and s the scattering
// coefficient. The three parts add up to E.
struct ReflectedEnergy
{
    double absorbed = 0.0;
    double specular = 0.0;
    double diffuse = 0.0;
};

[[nodiscard]] constexpr ReflectedEnergy splitReflectedEnergy (double incident, double absorption, double scattering) noexcept
{
    const auto reflected = (1.0 - absorption) * incident;
    const auto diffuse = scattering * reflected;
    return { absorption * incident, reflected - diffuse, diffuse };
}

// Factor (1 - alpha_b) on the energy of each simulation band after one
// reflection on the material.
[[nodiscard]] SimulationBands reflectionEnergyFactors (const AcousticMaterial& material) noexcept;

// A direction uniformly distributed over the sphere, from two uniform
// numbers in [0, 1): z = 1 - 2 u1 and azimuth 2 pi u2 (the projection of the
// sphere onto its axis is uniform, Archimedes' hat-box theorem).
[[nodiscard]] Vec3 uniformSphereDirection (double u1, double u2) noexcept;

// A diffuse reflection direction after Lambert's cosine law, in the
// hemisphere of the unit normal n, from two uniform numbers in [0, 1).
// The density over solid angle is cos(theta) / pi; inverting its
// distribution function gives sin(theta) = sqrt(u1) and azimuth 2 pi u2.
[[nodiscard]] Vec3 lambertDirection (const Vec3& normal, double u1, double u2) noexcept;

} // namespace spatial
