#pragma once

#include "spatial/FrequencyBands.h"
#include "spatial/RoomModel.h"
#include "spatial/SimulationScene.h"
#include "spatial/Vec3.h"

#include <array>
#include <cstddef>
#include <limits>
#include <vector>

namespace spatial
{

// Image source method for the box room (docs/acoustic-model.md 4.2,
// Allen and Berkley [R1]).
struct ImageSourceSettings
{
    // Allowed and default order N_ism (acoustic-model.md 4).
    static constexpr int minOrder = 0;
    static constexpr int maxOrderLimit = 6;
    static constexpr int defaultOrder = 3;

    // Highest number of reflections. Clamped into minOrder..maxOrderLimit.
    int maxOrder = defaultOrder;

    // L_max (acoustic-model.md 5.1): images farther from the listener are
    // left out. NaN and negative values leave out every image.
    double maxPathLengthM = std::numeric_limits<double>::infinity();
};

// One image source: a mirror-only path from the source to the listener.
// Order 0 is the direct sound.
struct ImageSource
{
    // Position in the unfolded space. Per axis (x shown, W the width):
    //   x_img = 2 n W + (1 - 2 q) x_source
    // with the cell index n (any integer) and q = 1 if the source is
    // mirrored, else 0.
    Vec3 positionM;
    std::array<int, 3> cell {};
    std::array<int, 3> mirrored {};

    // Reflections on each face, indexed by faceIndex(): |n - q| on the face
    // at 0 (left, front, floor) and |n| on the face at W, D or H (right,
    // back, ceiling).
    std::array<int, faceCount> reflectionsPerFace {};
    int order = 0;

    double pathLengthM = 0.0;        // d = |image - listener|
    double arrivalTimeSeconds = 0.0; // t_emit = d / c
    Vec3 arrivalDirection;           // unit vector from the listener towards the image

    // Pressure amplitude a_b relative to the free field 1 m from the source:
    //   a_b = (1 / d) * prod_faces ((1 - alpha_b)(1 - s))^(count / 2)
    //         * sqrt(10^(-alpha_air,b * d / 10))
    SimulationBands amplitude {};
};

// Number of images of order <= maxOrder: (4N^3 + 6N^2 + 8N + 3) / 3.
// maxOrder is clamped like ImageSourceSettings::maxOrder.
[[nodiscard]] std::size_t imageSourceCount (int maxOrder) noexcept;

// All images up to the order and path length in the settings, sorted by
// path length (ties by order, then cell and mirroring). The box is convex,
// so every image is seen from the listener: there is no visibility test.
// The result is empty when the scene does not satisfy the position
// constraints (SimulationScene.h).
[[nodiscard]] std::vector<ImageSource> computeImageSources (const SimulationScene& scene, const ImageSourceSettings& settings);

// The path of an image for drawing (acoustic-model.md 4.2): the straight
// line from the image to the listener, folded back into the room at every
// face it crosses.
struct ReflectionPath
{
    std::vector<Vec3> pointsM; // the source, each reflection point in order, the listener
    std::vector<Face> faces;   // the face of each reflection point
};

[[nodiscard]] ReflectionPath reflectionPath (const RoomDimensions& size, const ImageSource& image, const Vec3& listenerM);

} // namespace spatial
