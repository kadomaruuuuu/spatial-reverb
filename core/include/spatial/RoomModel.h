#pragma once

#include "spatial/AcousticMaterial.h"
#include "spatial/Geometry.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <optional>

namespace spatial
{

// The six faces of the box room 0 <= x <= W, 0 <= y <= D, 0 <= z <= H
// (docs/acoustic-model.md 1). The order is fixed: it is used as an index.
enum class Face
{
    left,    // x = 0
    right,   // x = W
    front,   // y = 0
    back,    // y = D
    floor,   // z = 0
    ceiling  // z = H
};

inline constexpr std::size_t faceCount = 6;
inline constexpr std::array<Face, faceCount> allFaces { Face::left, Face::right, Face::front, Face::back, Face::floor, Face::ceiling };

[[nodiscard]] constexpr std::size_t faceIndex (Face face) noexcept { return static_cast<std::size_t> (face); }

// Unit normal of a face, pointing into the room.
[[nodiscard]] Vec3 inwardNormal (Face face) noexcept;

struct RoomDimensions
{
    double widthM = 0.0;  // x
    double depthM = 0.0;  // y
    double heightM = 0.0; // z

    friend constexpr bool operator== (const RoomDimensions&, const RoomDimensions&) = default;
};

// The nearest face a ray hits.
struct RoomHit
{
    Vec3 pointM;      // on the face (the face's coordinate is set exactly)
    double distanceM; // along the ray from its origin
    Face face;
    Vec3 normal;      // unit, pointing into the room
};

// A box-shaped room with one material per face.
class RoomModel
{
public:
    // Allowed sizes (requirements.md 4.1). Out-of-range sizes are clamped
    // (NaN becomes the minimum).
    static constexpr double minWidthM = 1.0;
    static constexpr double maxWidthM = 100.0;
    static constexpr double minDepthM = 1.0;
    static constexpr double maxDepthM = 100.0;
    static constexpr double minHeightM = 1.0;
    static constexpr double maxHeightM = 50.0;

    // A ray may start this far outside the room (rounding after a
    // reflection) and still be traced.
    static constexpr double originToleranceM = 1e-9;

    RoomModel (RoomDimensions dimensions, std::array<AcousticMaterial, faceCount> materials);

    [[nodiscard]] const RoomDimensions& dimensions() const noexcept { return size; }
    [[nodiscard]] const AcousticMaterial& material (Face face) const noexcept { return faceMaterials[faceIndex (face)]; }
    void setMaterial (Face face, AcousticMaterial material);

    [[nodiscard]] double volume() const noexcept;
    [[nodiscard]] double surfaceArea() const noexcept;
    [[nodiscard]] double faceArea (Face face) const noexcept;

    // The plane of a face, with the normal pointing into the room.
    [[nodiscard]] Plane facePlane (Face face) const noexcept;

    // True when the point is at least marginM inside every face. A negative
    // margin allows points slightly outside.
    [[nodiscard]] bool contains (const Vec3& pointM, double marginM = 0.0) const noexcept;

    // The nearest face the ray hits. The result is empty when the origin is
    // outside the room (by more than originToleranceM) or contains NaN, or
    // when the direction is zero or has a NaN or infinite component. The direction should have length 1, so that distanceM is
    // in metres. A ray that starts on a face and points into the room does
    // not hit that face again. When the hit point lies on an edge or a
    // corner, the first of the faces in the order of Face wins.
    [[nodiscard]] std::optional<RoomHit> intersect (const Ray& ray) const noexcept;

private:
    RoomDimensions size;
    std::array<AcousticMaterial, faceCount> faceMaterials;
};

} // namespace spatial
