#include <spatial/AcousticMaterial.h>
#include <spatial/Geometry.h>
#include <spatial/ImageSourceEngine.h>
#include <spatial/IrTimeFrame.h>
#include <spatial/RandomStream.h>
#include <spatial/Reflection.h>
#include <spatial/SimulationScene.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <string_view>
#include <vector>

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using spatial::Face;
using spatial::ImageSource;
using spatial::ImageSourceSettings;
using spatial::SimulationScene;
using spatial::Vec3;

namespace
{
const spatial::AcousticMaterial& preset (std::string_view id)
{
    const auto* material = spatial::findPresetMaterial (id);
    REQUIRE (material != nullptr);
    return *material;
}

// A different material on every face, so that a mix-up of faces shows.
std::array<spatial::AcousticMaterial, spatial::faceCount> mixedMaterials()
{
    return { preset ("concrete"), preset ("brick"), preset ("marble"), preset ("wood"), preset ("carpet"), preset ("plasterboard") };
}

SimulationScene makeScene (const spatial::RoomDimensions& size, const Vec3& sourceM, const Vec3& listenerM)
{
    return { spatial::RoomModel (size, mixedMaterials()), { sourceM, {} }, { listenerM, {} }, spatial::Medium() };
}

SimulationScene randomScene (spatial::RandomStream& random)
{
    const auto uniform = [&random] (double low, double high) { return low + (high - low) * random.nextDouble(); };
    const spatial::RoomDimensions size { uniform (1.0, 20.0), uniform (1.0, 20.0), uniform (1.0, 10.0) };
    const auto point = [&] { return Vec3 { uniform (0.1, size.widthM - 0.1), uniform (0.1, size.depthM - 0.1), uniform (0.1, size.heightM - 0.1) }; };
    return spatial::applyPositionConstraints (makeScene (size, point(), point()));
}

// The amplitude from the definition (acoustic-model.md 4.2), for one image.
spatial::SimulationBands expectedAmplitude (const SimulationScene& scene, const ImageSource& image)
{
    const auto air = scene.medium.airEnergyFactors (image.pathLengthM);
    spatial::SimulationBands amplitude {};
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
    {
        auto energy = air[band];
        for (const auto face : spatial::allFaces)
        {
            const auto& material = scene.room.material (face);
            const auto perReflection = (1.0 - material.simulationAbsorption()[band]) * (1.0 - material.scattering);
            energy *= std::pow (perReflection, image.reflectionsPerFace[spatial::faceIndex (face)]);
        }
        amplitude[band] = std::sqrt (energy) / image.pathLengthM;
    }
    return amplitude;
}

void checkVec (const Vec3& actual, const Vec3& expected, double tolerance)
{
    CHECK_THAT (actual.x, WithinAbs (expected.x, tolerance));
    CHECK_THAT (actual.y, WithinAbs (expected.y, tolerance));
    CHECK_THAT (actual.z, WithinAbs (expected.z, tolerance));
}

const ImageSource* findImage (const std::vector<ImageSource>& images, const Vec3& positionM)
{
    for (const auto& image : images)
        if (spatial::distance (image.positionM, positionM) < 1e-9)
            return &image;
    return nullptr;
}

ImageSourceSettings orderOnly (int maxOrder)
{
    ImageSourceSettings settings;
    settings.maxOrder = maxOrder;
    return settings;
}
} // namespace

TEST_CASE ("The image count of each order follows the closed form", "[core][ism]")
{
    const std::array<std::size_t, 7> expected { 1, 7, 25, 63, 129, 231, 377 };
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 3.0, 1.5 }, { 7.0, 5.0, 1.2 });

    for (int order = 0; order <= 6; ++order)
    {
        CAPTURE (order);
        CHECK (spatial::imageSourceCount (order) == expected[static_cast<std::size_t> (order)]);

        const auto images = spatial::computeImageSources (scene, orderOnly (order));
        CHECK (images.size() == expected[static_cast<std::size_t> (order)]);

        // Every (cell, mirroring) appears once, and the order is the sum of
        // the reflection counts.
        for (std::size_t i = 0; i < images.size(); ++i)
        {
            auto sum = 0;
            for (const auto count : images[i].reflectionsPerFace)
                sum += count;
            CHECK (sum == images[i].order);
            CHECK (images[i].order <= order);
            for (std::size_t j = i + 1; j < images.size(); ++j)
                CHECK_FALSE ((images[i].cell == images[j].cell && images[i].mirrored == images[j].mirrored));
        }
    }

    CHECK (spatial::imageSourceCount (-1) == 1);
    CHECK (spatial::imageSourceCount (9) == 377);
    CHECK (spatial::computeImageSources (scene, orderOnly (-3)).size() == 1);
    CHECK (spatial::computeImageSources (scene, orderOnly (12)).size() == 377);
}

TEST_CASE ("The direct sound is the image of order 0", "[core][ism]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 3.0, 1.5 }, { 7.0, 5.0, 1.2 });
    const auto images = spatial::computeImageSources (scene, orderOnly (3));
    REQUIRE_FALSE (images.empty());

    const auto& direct = images.front();
    CHECK (direct.order == 0);
    CHECK (direct.positionM == scene.source.positionM);
    const auto d = std::sqrt (25.0 + 4.0 + 0.09);
    CHECK_THAT (direct.pathLengthM, WithinRel (d, 1e-15));
    CHECK_THAT (direct.arrivalTimeSeconds, WithinRel (d / scene.medium.speedOfSound(), 1e-15));
    checkVec (direct.arrivalDirection, Vec3 { -5.0, -2.0, 0.3 } / d, 1e-15);

    const auto air = scene.medium.airEnergyFactors (d);
    for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        CHECK_THAT (direct.amplitude[band], WithinRel (std::sqrt (air[band]) / d, 1e-14));
}

TEST_CASE ("The six first-order images match a hand calculation", "[core][ism]")
{
    // Room 10 x 8 x 4 m, source (2, 3, 1.5), listener (7, 5, 1.2).
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 3.0, 1.5 }, { 7.0, 5.0, 1.2 });
    const auto images = spatial::computeImageSources (scene, orderOnly (1));
    REQUIRE (images.size() == 7);

    struct Expected
    {
        Face face;
        Vec3 positionM;
    };
    const std::array<Expected, 6> expected { {
        { Face::left, { -2.0, 3.0, 1.5 } },
        { Face::right, { 18.0, 3.0, 1.5 } },  // 2 * 10 - 2
        { Face::front, { 2.0, -3.0, 1.5 } },
        { Face::back, { 2.0, 13.0, 1.5 } },   // 2 * 8 - 3
        { Face::floor, { 2.0, 3.0, -1.5 } },
        { Face::ceiling, { 2.0, 3.0, 6.5 } }, // 2 * 4 - 1.5
    } };

    for (const auto& [face, positionM] : expected)
    {
        CAPTURE (spatial::faceIndex (face));
        const auto* image = findImage (images, positionM);
        REQUIRE (image != nullptr);
        CHECK (image->order == 1);
        CHECK (image->reflectionsPerFace[spatial::faceIndex (face)] == 1);

        const auto toImage = positionM - scene.listener.positionM;
        const auto d = spatial::length (toImage);
        CHECK_THAT (image->pathLengthM, WithinRel (d, 1e-14));
        CHECK_THAT (image->arrivalTimeSeconds, WithinRel (d / scene.medium.speedOfSound(), 1e-14));
        checkVec (image->arrivalDirection, toImage / d, 1e-14);

        // One reflection on this face's material.
        const auto& material = scene.room.material (face);
        const auto air = scene.medium.airEnergyFactors (d);
        for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
        {
            const auto expectedAmplitude = std::sqrt ((1.0 - material.simulationAbsorption()[band]) * (1.0 - material.scattering) * air[band]) / d;
            CHECK_THAT (image->amplitude[band], WithinRel (expectedAmplitude, 1e-14));
        }
    }
}

TEST_CASE ("Images agree with mirroring the source face by face", "[core][ism]")
{
    // An independent construction: on each axis, mirror the source across
    // the two faces in turn (x -> -x at the face at 0, x -> 2W - x at the
    // face at W), starting with either face. Mirrors on different axes
    // commute, so the images are the combinations of the axes.
    struct AxisImage
    {
        double coordinateM;
        int lowCount;
        int highCount;
    };
    const auto axisImages = [] (double sourceM, double extentM, int count)
    {
        std::vector<AxisImage> result;
        if (count == 0)
            return std::vector<AxisImage> { { sourceM, 0, 0 } };

        for (const auto startHigh : { false, true })
        {
            AxisImage image { sourceM, 0, 0 };
            auto high = startHigh;
            for (int reflection = 0; reflection < count; ++reflection)
            {
                image.coordinateM = high ? 2.0 * extentM - image.coordinateM : -image.coordinateM;
                (high ? image.highCount : image.lowCount) += 1;
                high = ! high;
            }
            result.push_back (image);
        }
        return result;
    };

    spatial::RandomStream random (11, 0);
    for (int trial = 0; trial < 20; ++trial)
    {
        const auto scene = randomScene (random);
        const auto& size = scene.room.dimensions();
        const auto& s = scene.source.positionM;
        const auto images = spatial::computeImageSources (scene, orderOnly (6));

        std::size_t matched = 0;
        for (int cx = 0; cx <= 6; ++cx)
            for (int cy = 0; cx + cy <= 6; ++cy)
                for (int cz = 0; cx + cy + cz <= 6; ++cz)
                    for (const auto& ix : axisImages (s.x, size.widthM, cx))
                        for (const auto& iy : axisImages (s.y, size.depthM, cy))
                            for (const auto& iz : axisImages (s.z, size.heightM, cz))
                            {
                                const auto* image = findImage (images, { ix.coordinateM, iy.coordinateM, iz.coordinateM });
                                REQUIRE (image != nullptr);
                                const std::array<int, spatial::faceCount> counts { ix.lowCount, ix.highCount, iy.lowCount,
                                                                                   iy.highCount, iz.lowCount, iz.highCount };
                                CHECK (image->reflectionsPerFace == counts);
                                ++matched;
                            }

        CHECK (matched == images.size());

        for (const auto& image : images)
        {
            const auto expected = expectedAmplitude (scene, image);
            for (std::size_t band = 0; band < spatial::simulationBandCount; ++band)
                CHECK_THAT (image.amplitude[band], WithinRel (expected[band], 1e-12));
        }
    }
}

TEST_CASE ("Every folded path has the image's length and mirror reflections", "[core][ism]")
{
    spatial::RandomStream random (12, 0);
    for (int trial = 0; trial < 50; ++trial)
    {
        const auto scene = randomScene (random);
        const auto& size = scene.room.dimensions();
        const std::array<double, 3> extentM { size.widthM, size.depthM, size.heightM };

        for (const auto& image : spatial::computeImageSources (scene, orderOnly (6)))
        {
            CAPTURE (trial, image.cell, image.mirrored);
            const auto path = spatial::reflectionPath (size, image, scene.listener.positionM);
            REQUIRE (path.faces.size() == static_cast<std::size_t> (image.order));
            REQUIRE (path.pointsM.size() == path.faces.size() + 2);
            checkVec (path.pointsM.front(), scene.source.positionM, 1e-9);
            CHECK (path.pointsM.back() == scene.listener.positionM);

            // The folded path is as long as the straight line to the image.
            auto lengthM = 0.0;
            for (std::size_t i = 1; i < path.pointsM.size(); ++i)
                lengthM += spatial::distance (path.pointsM[i - 1], path.pointsM[i]);
            CHECK_THAT (lengthM, WithinAbs (image.pathLengthM, 1e-9));

            std::array<int, spatial::faceCount> counts {};
            for (std::size_t i = 0; i < path.faces.size(); ++i)
            {
                const auto face = path.faces[i];
                ++counts[spatial::faceIndex (face)];

                // The reflection point is on its face and inside the room.
                const auto& point = path.pointsM[i + 1];
                const std::array<double, 3> c { point.x, point.y, point.z };
                const auto axis = spatial::faceIndex (face) / 2;
                const auto high = spatial::faceIndex (face) % 2 == 1;
                CHECK (c[axis] == (high ? extentM[axis] : 0.0));
                for (std::size_t a = 0; a < 3; ++a)
                {
                    CHECK (c[a] >= -1e-9);
                    CHECK (c[a] <= extentM[a] + 1e-9);
                }

                // Mirror reflection: the outgoing direction is the incoming
                // one reflected about the face (angle of incidence equals
                // angle of reflection).
                const auto incoming = spatial::normalized (point - path.pointsM[i]);
                const auto outgoing = spatial::normalized (path.pointsM[i + 2] - point);
                checkVec (outgoing, spatial::reflectDirection (incoming, spatial::inwardNormal (face)), 1e-9);
            }
            CHECK (counts == image.reflectionsPerFace);
        }
    }
}

TEST_CASE ("Images are sorted by path length and cut at L_max", "[core][ism]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 3.0, 1.5 }, { 7.0, 5.0, 1.2 });
    const auto all = spatial::computeImageSources (scene, orderOnly (6));
    for (std::size_t i = 1; i < all.size(); ++i)
        CHECK (all[i - 1].pathLengthM <= all[i].pathLengthM);

    auto settings = orderOnly (6);
    settings.maxPathLengthM = 20.0;
    const auto cut = spatial::computeImageSources (scene, settings);
    std::size_t expectedCount = 0;
    for (const auto& image : all)
        expectedCount += image.pathLengthM <= 20.0 ? 1 : 0;
    CHECK (cut.size() == expectedCount);
    CHECK (cut.size() < all.size());
    for (const auto& image : cut)
        CHECK (image.pathLengthM <= 20.0);

    // The Wet IR of 0.1 s reaches paths up to c (0.1 s + d_direct / c).
    const auto frame = spatial::wetTimeFrame (scene, 0.1);
    settings.maxPathLengthM = frame.maxPathLengthM (scene.medium.speedOfSound());
    CHECK_THAT (settings.maxPathLengthM, WithinRel (0.1 * scene.medium.speedOfSound() + all.front().pathLengthM, 1e-14));
    for (const auto& image : spatial::computeImageSources (scene, settings))
        CHECK (image.arrivalTimeSeconds - frame.originSeconds <= 0.1 + 1e-12);

    settings.maxPathLengthM = std::numeric_limits<double>::quiet_NaN();
    CHECK (spatial::computeImageSources (scene, settings).empty());
    settings.maxPathLengthM = -1.0;
    CHECK (spatial::computeImageSources (scene, settings).empty());
}

TEST_CASE ("Fully absorbing walls leave only the direct sound", "[core][ism]")
{
    spatial::MaterialBands all {};
    all.fill (1.0);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (spatial::makeCustomMaterial ("anechoic", all, 0.0));
    const SimulationScene scene { spatial::RoomModel ({ 6.0, 5.0, 3.0 }, materials), { { 1.0, 1.0, 1.0 }, {} }, { { 4.0, 3.0, 2.0 }, {} }, {} };

    for (const auto& image : spatial::computeImageSources (scene, orderOnly (3)))
        for (const auto amplitude : image.amplitude)
            CHECK ((image.order == 0 ? amplitude > 0.0 : amplitude == 0.0));
}

TEST_CASE ("Scattering takes its share out of the mirror reflection", "[core][ism]")
{
    // A wall with scattering s mirrors (1 - alpha)(1 - s) of the energy
    // (acoustic-model.md 4.1); the rest goes to the ray tracing.
    spatial::MaterialBands absorption {};
    absorption.fill (0.2);
    std::array<spatial::AcousticMaterial, spatial::faceCount> materials;
    materials.fill (spatial::makeCustomMaterial ("scattering", absorption, 0.5));
    const SimulationScene scene { spatial::RoomModel ({ 6.0, 5.0, 3.0 }, materials), { { 1.0, 1.0, 1.0 }, {} }, { { 4.0, 3.0, 2.0 }, {} }, {} };

    for (const auto& image : spatial::computeImageSources (scene, orderOnly (2)))
    {
        const auto air = scene.medium.airEnergyFactors (image.pathLengthM);
        const auto expected = std::sqrt (std::pow (0.8 * 0.5, image.order) * air[3]) / image.pathLengthM;
        CHECK_THAT (image.amplitude[3], WithinRel (expected, 1e-14));
    }
}

TEST_CASE ("A scene that breaks the position constraints gives no images", "[core][ism]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 5.0, 4.0, 1.2 }, { 5.1, 4.0, 1.2 });
    REQUIRE_FALSE (spatial::satisfiesPositionConstraints (scene));
    CHECK (spatial::computeImageSources (scene, orderOnly (3)).empty());

    const auto outside = makeScene ({ 10.0, 8.0, 4.0 }, { -1.0, 4.0, 1.2 }, { 5.0, 4.0, 1.2 });
    CHECK (spatial::computeImageSources (outside, orderOnly (3)).empty());
}

TEST_CASE ("The Wet time frame starts at the direct sound", "[core][ism]")
{
    const auto scene = makeScene ({ 10.0, 8.0, 4.0 }, { 2.0, 3.0, 1.5 }, { 7.0, 5.0, 1.2 });
    const auto frame = spatial::wetTimeFrame (scene, 2.0);
    CHECK_THAT (frame.originSeconds, WithinRel (std::sqrt (29.09) / scene.medium.speedOfSound(), 1e-15));
    CHECK (frame.lengthSeconds == 2.0);

    CHECK (spatial::wetTimeFrame (scene, 0.01).lengthSeconds == spatial::IrTimeFrame::minLengthSeconds);
    CHECK (spatial::wetTimeFrame (scene, 60.0).lengthSeconds == spatial::IrTimeFrame::maxLengthSeconds);
    CHECK (spatial::wetTimeFrame (scene, std::numeric_limits<double>::quiet_NaN()).lengthSeconds == spatial::IrTimeFrame::minLengthSeconds);
}
