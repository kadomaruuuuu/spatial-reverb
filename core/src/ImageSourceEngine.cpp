#include "spatial/ImageSourceEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <tuple>
#include <utility>

namespace spatial
{

namespace
{
int clampOrder (int order) noexcept
{
    return std::clamp (order, ImageSourceSettings::minOrder, ImageSourceSettings::maxOrderLimit);
}

// The (n, q) pairs whose reflection count |n - q| + |n| on one axis is
// `count`: (0, 0) for 0; (m, 0) and (-m, 0) for 2m; (m, 1) and (1 - m, 1)
// for 2m - 1.
std::vector<std::pair<int, int>> axisCells (int count)
{
    if (count == 0)
        return { { 0, 0 } };

    if (count % 2 == 0)
        return { { count / 2, 0 }, { -count / 2, 0 } };

    const auto m = (count + 1) / 2;
    return { { m, 1 }, { 1 - m, 1 } };
}

double coordinate (const Vec3& v, std::size_t axis) noexcept
{
    return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

// Folds a coordinate of the unfolded space back into [0, extent].
double fold (double value, double extentM) noexcept
{
    const auto period = 2.0 * extentM;
    const auto r = value - period * std::floor (value / period);
    return r <= extentM ? r : period - r;
}

constexpr std::array<Face, 3> lowFaces { Face::left, Face::front, Face::floor };
constexpr std::array<Face, 3> highFaces { Face::right, Face::back, Face::ceiling };
} // namespace

std::size_t imageSourceCount (int maxOrder) noexcept
{
    const auto n = static_cast<std::size_t> (clampOrder (maxOrder));
    return (4 * n * n * n + 6 * n * n + 8 * n + 3) / 3;
}

std::vector<ImageSource> computeImageSources (const SimulationScene& scene, const ImageSourceSettings& settings)
{
    std::vector<ImageSource> images;
    if (! satisfiesPositionConstraints (scene))
        return images;

    const auto maxOrder = clampOrder (settings.maxOrder);
    const auto& size = scene.room.dimensions();
    const std::array<double, 3> extentM { size.widthM, size.depthM, size.heightM };
    const std::array<double, 3> sourceM { scene.source.positionM.x, scene.source.positionM.y, scene.source.positionM.z };
    const auto& listenerM = scene.listener.positionM;
    const auto speedOfSound = scene.medium.speedOfSound();

    // Energy factor of one mirror reflection on each face: (1 - alpha_b)(1 - s).
    std::array<SimulationBands, faceCount> specularEnergy {};
    for (const auto face : allFaces)
    {
        const auto& material = scene.room.material (face);
        auto factors = material.simulationAbsorption();
        for (auto& value : factors)
            value = (1.0 - value) * (1.0 - material.scattering);
        specularEnergy[faceIndex (face)] = factors;
    }

    images.reserve (imageSourceCount (maxOrder));

    for (int countX = 0; countX <= maxOrder; ++countX)
        for (int countY = 0; countX + countY <= maxOrder; ++countY)
            for (int countZ = 0; countX + countY + countZ <= maxOrder; ++countZ)
                for (const auto& [nx, qx] : axisCells (countX))
                    for (const auto& [ny, qy] : axisCells (countY))
                        for (const auto& [nz, qz] : axisCells (countZ))
                        {
                            ImageSource image;
                            image.cell = { nx, ny, nz };
                            image.mirrored = { qx, qy, qz };
                            image.order = countX + countY + countZ;

                            std::array<double, 3> positionM {};
                            for (std::size_t axis = 0; axis < 3; ++axis)
                            {
                                const auto n = image.cell[axis];
                                const auto q = image.mirrored[axis];
                                positionM[axis] = 2.0 * n * extentM[axis] + (1 - 2 * q) * sourceM[axis];
                                image.reflectionsPerFace[faceIndex (lowFaces[axis])] = std::abs (n - q);
                                image.reflectionsPerFace[faceIndex (highFaces[axis])] = std::abs (n);
                            }
                            image.positionM = { positionM[0], positionM[1], positionM[2] };

                            const auto toImage = image.positionM - listenerM;
                            image.pathLengthM = length (toImage);
                            if (! (image.pathLengthM <= settings.maxPathLengthM))
                                continue;

                            image.arrivalTimeSeconds = image.pathLengthM / speedOfSound;
                            image.arrivalDirection = toImage / image.pathLengthM;

                            SimulationBands energy {};
                            energy.fill (1.0);
                            for (std::size_t face = 0; face < faceCount; ++face)
                                for (int reflection = 0; reflection < image.reflectionsPerFace[face]; ++reflection)
                                    for (std::size_t band = 0; band < simulationBandCount; ++band)
                                        energy[band] *= specularEnergy[face][band];

                            const auto air = scene.medium.airEnergyFactors (image.pathLengthM);
                            for (std::size_t band = 0; band < simulationBandCount; ++band)
                                image.amplitude[band] = std::sqrt (energy[band] * air[band]) / image.pathLengthM;

                            images.push_back (image);
                        }

    std::sort (images.begin(), images.end(), [] (const ImageSource& a, const ImageSource& b)
    {
        return std::tie (a.pathLengthM, a.order, a.cell, a.mirrored) < std::tie (b.pathLengthM, b.order, b.cell, b.mirrored);
    });

    return images;
}

ReflectionPath reflectionPath (const RoomDimensions& size, const ImageSource& image, const Vec3& listenerM)
{
    const std::array<double, 3> extentM { size.widthM, size.depthM, size.heightM };
    const auto& start = image.positionM;
    const auto step = listenerM - start;

    // Where the line from the image (t = 0) to the listener (t = 1) crosses
    // a plane k * extent. Even k is the face at 0, odd k the face at extent.
    struct Crossing
    {
        double t;
        std::size_t axis;
        bool high;
    };
    std::vector<Crossing> crossings;

    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        const auto from = coordinate (start, axis);
        const auto to = coordinate (listenerM, axis);
        const auto extent = extentM[axis];
        const auto low = std::min (from, to);
        const auto high = std::max (from, to);

        for (auto k = std::floor (low / extent) + 1.0; k * extent < high; k += 1.0)
        {
            if (! (k * extent > low))
                continue;
            const auto even = std::fmod (std::abs (k), 2.0) == 0.0;
            crossings.push_back ({ (k * extent - from) / (to - from), axis, ! even });
        }
    }

    std::sort (crossings.begin(), crossings.end(), [] (const Crossing& a, const Crossing& b)
    {
        return std::tie (a.t, a.axis) < std::tie (b.t, b.axis);
    });

    ReflectionPath path;
    path.pointsM.reserve (crossings.size() + 2);
    path.faces.reserve (crossings.size());

    path.pointsM.push_back ({ fold (start.x, extentM[0]), fold (start.y, extentM[1]), fold (start.z, extentM[2]) });

    for (const auto& crossing : crossings)
    {
        const auto unfolded = start + crossing.t * step;
        std::array<double, 3> pointM { fold (unfolded.x, extentM[0]), fold (unfolded.y, extentM[1]), fold (unfolded.z, extentM[2]) };
        pointM[crossing.axis] = crossing.high ? extentM[crossing.axis] : 0.0;
        path.pointsM.push_back ({ pointM[0], pointM[1], pointM[2] });
        path.faces.push_back (crossing.high ? highFaces[crossing.axis] : lowFaces[crossing.axis]);
    }

    path.pointsM.push_back (listenerM);
    return path;
}

} // namespace spatial
