#pragma once

#include "spatial/Vec3.h"

#include <optional>

namespace spatial
{

// A half-line: origin + t * direction for t >= 0. The direction must have
// length 1, so that t is a distance in metres.
struct Ray
{
    Vec3 origin;
    Vec3 direction;
};

// The plane dot(normal, p) = offset. The normal must have length 1.
struct Plane
{
    Vec3 normal;
    double offset = 0.0;
};

// Distance along the ray to the plane, in metres. Empty when the ray is
// parallel to the plane, the plane lies behind the origin (t < 0), or an
// input is NaN. A ray that starts on the plane gives 0.
[[nodiscard]] std::optional<double> intersectRayPlane (const Ray& ray, const Plane& plane) noexcept;

// Mirror reflection of the direction d at a surface with unit normal n:
// r = d - 2 (d . n) n (docs/acoustic-model.md 4.1). The length of d is kept.
// The side n points to does not matter.
[[nodiscard]] constexpr Vec3 reflectDirection (const Vec3& d, const Vec3& n) noexcept
{
    return d - 2.0 * dot (d, n) * n;
}

} // namespace spatial
