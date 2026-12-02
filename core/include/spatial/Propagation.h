#pragma once

namespace spatial
{

// Free-field propagation from a point source. Energies are relative to the
// squared sound pressure 1 m from the source (docs/acoustic-model.md 1).

// Travel time over distanceM at the given speed of sound.
[[nodiscard]] constexpr double propagationDelaySeconds (double distanceM, double speedOfSoundMetresPerSecond) noexcept
{
    return distanceM / speedOfSoundMetresPerSecond;
}

// Spherical spreading of the sound pressure: 1 / r.
[[nodiscard]] constexpr double distanceAmplitudeFactor (double distanceM) noexcept
{
    return 1.0 / distanceM;
}

// Spherical spreading of the energy (squared pressure): 1 / r^2.
[[nodiscard]] constexpr double distanceEnergyFactor (double distanceM) noexcept
{
    return 1.0 / (distanceM * distanceM);
}

} // namespace spatial
