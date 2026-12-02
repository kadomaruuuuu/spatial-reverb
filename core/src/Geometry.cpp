#include "spatial/Geometry.h"

namespace spatial
{

std::optional<double> intersectRayPlane (const Ray& ray, const Plane& plane) noexcept
{
    const auto denominator = dot (plane.normal, ray.direction);
    if (denominator == 0.0)
        return std::nullopt; // parallel: no single crossing point

    const auto t = (plane.offset - dot (plane.normal, ray.origin)) / denominator;
    if (! (t >= 0.0))
        return std::nullopt; // behind the origin, or NaN in the input

    return t;
}

} // namespace spatial
