// The space presets (Step 9, docs/test-strategy.md): the JSON of a preset
// and of the space settings, the factory presets and the user's presets.

#include "PresetManager.h"
#include "SpaceState.h"

#include "CliOptions.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/IrTimeFrame.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace spatial;
using namespace spatial::plugin;

namespace
{

juce::String utf8 (const char* text)
{
    return juce::String::fromUTF8 (text);
}

bool sameBits (double a, double b)
{
    return std::bit_cast<std::uint64_t> (a) == std::bit_cast<std::uint64_t> (b);
}

// Every number of the preset's part, bit for bit, and the materials'
// identifiers and names.
void checkSameScene (const SimulationScene& a, const SimulationScene& b)
{
    const auto dimensionsA = a.room.dimensions();
    const auto dimensionsB = b.room.dimensions();
    CHECK (sameBits (dimensionsA.widthM, dimensionsB.widthM));
    CHECK (sameBits (dimensionsA.depthM, dimensionsB.depthM));
    CHECK (sameBits (dimensionsA.heightM, dimensionsB.heightM));
    for (const auto face : allFaces)
    {
        const auto& materialA = a.room.material (face);
        const auto& materialB = b.room.material (face);
        CHECK (materialA.id == materialB.id);
        CHECK (materialA.name == materialB.name);
        for (std::size_t band = 0; band < materialBandCount; ++band)
            CHECK (sameBits (materialA.absorption[band], materialB.absorption[band]));
        CHECK (sameBits (materialA.scattering, materialB.scattering));
    }
    CHECK (sameBits (a.source.positionM.x, b.source.positionM.x));
    CHECK (sameBits (a.source.positionM.y, b.source.positionM.y));
    CHECK (sameBits (a.source.positionM.z, b.source.positionM.z));
    CHECK (sameBits (a.source.orientation.yawDegrees, b.source.orientation.yawDegrees));
    CHECK (sameBits (a.source.orientation.pitchDegrees, b.source.orientation.pitchDegrees));
    CHECK (sameBits (a.listener.positionM.x, b.listener.positionM.x));
    CHECK (sameBits (a.listener.positionM.y, b.listener.positionM.y));
    CHECK (sameBits (a.listener.positionM.z, b.listener.positionM.z));
    CHECK (sameBits (a.listener.orientation.yawDegrees, b.listener.orientation.yawDegrees));
    CHECK (sameBits (a.listener.orientation.pitchDegrees, b.listener.orientation.pitchDegrees));
    CHECK (sameBits (a.medium.temperatureC(), b.medium.temperatureC()));
    CHECK (sameBits (a.medium.relativeHumidityPercent(), b.medium.relativeHumidityPercent()));
}

// ---- The listening rooms of scripts/render-listening-irs.sh ----

struct ListeningRoom
{
    std::string fileName;
    std::vector<std::string> arguments;
};

// The render lines of rooms 01-09 (continuation lines joined).
std::vector<ListeningRoom> listeningRooms()
{
    std::ifstream script (SPATIAL_SOURCE_DIR "/scripts/render-listening-irs.sh");
    REQUIRE (script.good());
    std::vector<std::string> lines;
    std::string line;
    std::string joined;
    while (std::getline (script, line))
    {
        if (! line.empty() && line.back() == '\\')
        {
            joined += line.substr (0, line.size() - 1);
            continue;
        }
        lines.push_back (joined + line);
        joined.clear();
    }

    std::vector<ListeningRoom> rooms;
    for (const auto& text : lines)
    {
        if (! text.starts_with ("render 0"))
            continue;
        std::istringstream words (text);
        std::string word;
        words >> word; // render
        ListeningRoom room;
        words >> room.fileName;
        while (words >> word)
            room.arguments.push_back (word);
        rooms.push_back (room);
    }
    return rooms;
}

// The owner's decision in Step 9 (development-plan.md 3.10).
constexpr std::array<const char*, 9> factoryNames { "Vocal Booth",  "Living Room",  "Studio Live Room", "Classroom",  "Concrete Garage",
                                                    "Chamber Hall", "Concert Hall", "Stone Church",     "Gymnasium" };

// The preset of a listening room: its scene as the CLI builds it, and its IR
// length (room 03 is the plug-in's default room, whose IR is 2 s; the
// listening WAV of room 03 used 1.5 s).
SpacePreset presetOfListeningRoom (const ListeningRoom& room, const char* name)
{
    std::vector<std::string_view> arguments (room.arguments.begin(), room.arguments.end());
    arguments.emplace_back ("--output");
    arguments.emplace_back ("unused.wav");
    const auto parsed = cli::parseArguments (arguments);
    INFO (room.fileName << ": " << parsed.error);
    REQUIRE (parsed.error.empty());
    const auto scene = cli::makeScene (parsed.options);
    REQUIRE (scene.scene.has_value());
    REQUIRE_FALSE (scene.positionsMoved);
    const auto lengthSeconds = room.fileName == "03-studio-live-room" ? 2.0 : parsed.options.lengthSeconds;
    return { utf8 (name), *scene.scene, lengthSeconds };
}

// A space with a number that has no short decimal form in every item.
SimulationSettings unusualSettings()
{
    auto settings = defaultSimulationSettings();
    std::array<AcousticMaterial, faceCount> materials;
    for (const auto face : allFaces)
    {
        MaterialBands absorption {};
        for (std::size_t band = 0; band < materialBandCount; ++band)
            absorption[band] = (0.1 + 0.2) / static_cast<double> (band + 2 + faceIndex (face));
        materials[faceIndex (face)] = makeCustomMaterial ("Custom \"" + std::to_string (faceIndex (face)) + "\"", absorption, 1.0 / 3.0);
    }
    materials[faceIndex (Face::floor)] = *findPresetMaterial ("carpet");
    settings.scene.room = RoomModel ({ 7.123456789012345, 6.0 / 7.0 * 10.0, 3.3000000000000003 }, materials);
    settings.scene.source.positionM = { 1.0 / 3.0, 2.0 / 3.0, 1.1 };
    settings.scene.listener.positionM = { 5.0 + 1e-15, 4.2, 1.7 };
    settings.scene.listener.orientation = { -123.45678901234567, 12.3456789 };
    settings.scene.medium = Medium (21.7, 63.3);
    settings.scene = applyPositionConstraints (settings.scene);
    settings.irLengthSeconds = 2.0 / 3.0 * 10.0;
    settings.quality = SimulationQuality::ultra;
    settings.customRayCount = 123457;
    settings.customMaxReflections = 321;
    settings.receiverRadiusM = 0.123456789;
    settings.energyThreshold = 3.3e-9;
    settings.seed = maxSeed;
    settings.imageSourceOrder = 5;
    settings.playback = PlaybackMode::headphones;
    settings.stereoSeparation = 0.1 + 0.2;
    return settings;
}

// A folder for the user's presets that is removed again.
struct TemporaryFolder
{
    juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("spatial-preset-test", "", false);
    ~TemporaryFolder() { folder.deleteRecursively(); }
};

} // namespace

// Writes presets/*.json from the listening rooms. Not run by ctest: run
//   SPATIAL_PRESET_OUTPUT=<folder> spatial_plugin_tests "[generate-presets]"
TEST_CASE ("Write the factory presets from the listening rooms", "[.][generate-presets]")
{
    const auto output = juce::SystemStats::getEnvironmentVariable ("SPATIAL_PRESET_OUTPUT", {});
    REQUIRE (output.isNotEmpty());
    const auto rooms = listeningRooms();
    REQUIRE (rooms.size() == factoryNames.size());
    for (std::size_t index = 0; index < rooms.size(); ++index)
    {
        const auto file = juce::File (output).getChildFile (rooms[index].fileName + ".json");
        REQUIRE (file.replaceWithText (writePresetJson (presetOfListeningRoom (rooms[index], factoryNames[index]))));
    }
}

TEST_CASE ("The factory presets are the listening rooms 01-09", "[plugin][preset]")
{
    const auto rooms = listeningRooms();
    const auto& presets = PresetManager::factoryPresets();
    REQUIRE (rooms.size() == factoryNames.size());
    REQUIRE (presets.size() == factoryNames.size());
    for (std::size_t index = 0; index < presets.size(); ++index)
    {
        INFO (rooms[index].fileName);
        const auto expected = presetOfListeningRoom (rooms[index], factoryNames[index]);
        CHECK (presets[index].name == expected.name);
        checkSameScene (presets[index].scene, expected.scene);
        CHECK (sameBits (presets[index].irLengthSeconds, expected.irLengthSeconds));
    }
}

TEST_CASE ("Factory preset 03 is the space a new instance starts with", "[plugin][preset]")
{
    const auto& preset = PresetManager::factoryPresets().at (2);
    CHECK (preset.name == juce::String (defaultSpacePresetName));
    const auto defaults = defaultSimulationSettings();
    checkSameScene (preset.scene, defaults.scene);
    CHECK (sameBits (preset.irLengthSeconds, defaults.irLengthSeconds));
    CHECK (samePresetContents (applyPreset (defaults, preset), defaults));
}

TEST_CASE ("Faces whose scattering a factory preset overrides are custom materials", "[plugin][preset]")
{
    const auto& presets = PresetManager::factoryPresets();
    REQUIRE (presets.size() == 9);
    for (std::size_t index = 0; index < presets.size(); ++index)
        for (const auto face : allFaces)
        {
            const auto& material = presets[index].scene.room.material (face);
            INFO (factoryNames[index] << ", face " << faceIndex (face));
            if (index < 2)
            {
                // 01 and 02 keep the materials' own scattering.
                const auto* preset = findPresetMaterial (material.id);
                REQUIRE (preset != nullptr);
                CHECK (material.name == preset->name);
                CHECK (material.absorptionSource == preset->absorptionSource);
            }
            else
            {
                CHECK (material.id == customMaterialId);
                // Named after the preset material it came from.
                const auto& table = presetMaterials();
                CHECK (std::any_of (table.begin(), table.end(), [&] (const AcousticMaterial& candidate) { return candidate.name == material.name; }));
            }
        }
}

TEST_CASE ("A preset written as JSON reads back to the same doubles", "[plugin][preset][state]")
{
    auto presets = PresetManager::factoryPresets();
    presets.push_back (presetOf (unusualSettings(), utf8 ("名前 \"引用\" \\ と\n改行\tとタブ")));
    for (const auto& preset : presets)
    {
        INFO (preset.name);
        const auto read = readPresetJson (writePresetJson (preset));
        REQUIRE (read.error.isEmpty());
        REQUIRE (read.preset.has_value());
        CHECK (read.preset->name == preset.name.trim());
        checkSameScene (read.preset->scene, preset.scene);
        CHECK (sameBits (read.preset->irLengthSeconds, preset.irLengthSeconds));
    }
}

TEST_CASE ("The space settings written as JSON read back to the same settings", "[plugin][state]")
{
    const auto unusual = GENERATE (true, false);
    const auto settings = unusual ? unusualSettings() : defaultSimulationSettings();
    const auto read = readSettingsJson (writeSettingsJson (settings), defaultSimulationSettings());
    REQUIRE (read.error.isEmpty());
    REQUIRE (read.settings.has_value());
    const auto& loaded = *read.settings;
    checkSameScene (loaded.scene, settings.scene);
    CHECK (sameBits (loaded.irLengthSeconds, settings.irLengthSeconds));
    CHECK (loaded.quality == settings.quality);
    CHECK (loaded.customRayCount == settings.customRayCount);
    CHECK (loaded.customMaxReflections == settings.customMaxReflections);
    CHECK (sameBits (loaded.receiverRadiusM, settings.receiverRadiusM));
    CHECK (sameBits (loaded.energyThreshold, settings.energyThreshold));
    CHECK (loaded.seed == settings.seed);
    CHECK (loaded.imageSourceOrder == settings.imageSourceOrder);
    CHECK (loaded.playback == settings.playback);
    CHECK (sameBits (loaded.stereoSeparation, settings.stereoSeparation));
    CHECK (sameRayTracingInputs (loaded, settings));
    CHECK (sameImpulseResponseInputs (loaded, settings));
}

TEST_CASE ("Values out of range are put inside the editor's ranges when read", "[plugin][state]")
{
    const auto text = juce::String (R"({
  "format": "spatial-reverb-space-settings",
  "version": 1,
  "room": {"widthM": 500, "depthM": 0.2, "heightM": 99},
  "materials": {
    "left": {"id": "custom", "name": "Over", "absorption": [1.5, -0.2, 0.5, 2, 0.1, 0.1, 0.1], "scattering": 3}
  },
  "source": {"positionM": [-5, 1, 1], "yawDegrees": 400, "pitchDegrees": -100},
  "listener": {"positionM": [1000, 1000, 1000], "yawDegrees": -400, "pitchDegrees": 100},
  "air": {"temperatureC": 80, "humidityPercent": -5},
  "irLengthSeconds": 30,
  "quality": "draft",
  "customRayCount": 1e12,
  "customMaxReflections": -5,
  "receiverRadiusM": 5,
  "energyThreshold": 1e-20,
  "seed": -1,
  "imageSourceOrder": 9,
  "playback": "headphones",
  "stereoSeparation": 2
})");
    const auto read = readSettingsJson (text, defaultSimulationSettings());
    REQUIRE (read.settings.has_value());
    const auto& settings = *read.settings;
    const auto dimensions = settings.scene.room.dimensions();
    CHECK (sameBits (dimensions.widthM, RoomModel::maxWidthM));
    CHECK (sameBits (dimensions.depthM, RoomModel::minDepthM));
    CHECK (sameBits (dimensions.heightM, RoomModel::maxHeightM));
    const auto& left = settings.scene.room.material (Face::left);
    CHECK (sameBits (left.absorption[0], 1.0));
    CHECK (sameBits (left.absorption[1], 0.0));
    CHECK (sameBits (left.absorption[3], 1.0));
    CHECK (sameBits (left.scattering, 1.0));
    CHECK (sameBits (settings.scene.source.orientation.yawDegrees, 180.0));
    CHECK (sameBits (settings.scene.source.orientation.pitchDegrees, -90.0));
    CHECK (sameBits (settings.scene.listener.orientation.yawDegrees, -180.0));
    CHECK (sameBits (settings.scene.listener.orientation.pitchDegrees, 90.0));
    // Inside the room, as an edit would leave them.
    CHECK (samePresetContents (settings, applyPreset (settings, { "", applyPositionConstraints (settings.scene), settings.irLengthSeconds })));
    CHECK (sameBits (settings.scene.medium.temperatureC(), Medium::maxTemperatureC));
    CHECK (sameBits (settings.scene.medium.relativeHumidityPercent(), Medium::minRelativeHumidityPercent));
    CHECK (sameBits (settings.irLengthSeconds, IrTimeFrame::maxLengthSeconds));
    CHECK (settings.quality == SimulationQuality::draft);
    CHECK (settings.customRayCount == RayTracingSettings::maxRayCount);
    CHECK (settings.customMaxReflections == RayTracingSettings::minMaxReflections);
    CHECK (sameBits (settings.receiverRadiusM, RayTracingSettings::maxReceiverRadiusM));
    CHECK (sameBits (settings.energyThreshold, minEnergyThreshold));
    CHECK (settings.seed == 0);
    CHECK (settings.imageSourceOrder == ImageSourceSettings::maxOrderLimit);
    CHECK (settings.playback == PlaybackMode::headphones);
    CHECK (sameBits (settings.stereoSeparation, 1.0));
}

TEST_CASE ("Missing or unreadable items keep the fallback, and unknown items are ignored", "[plugin][state]")
{
    // A newer version with an item this version does not know, a string where
    // a number belongs and an unknown quality and playback mode.
    const auto text = juce::String (R"({
  "format": "spatial-reverb-space-settings",
  "version": 7,
  "futureItem": {"anything": [1, 2, 3]},
  "room": {"widthM": "wide", "depthM": 9},
  "materials": {"floor": {"id": "wood"}, "ceiling": {"id": "no_such_material"}},
  "source": {"positionM": [1, 2]},
  "quality": "extreme",
  "playback": "surround",
  "seed": true
})");
    const auto fallback = unusualSettings();
    const auto read = readSettingsJson (text, fallback);
    REQUIRE (read.settings.has_value());
    const auto& settings = *read.settings;
    CHECK (sameBits (settings.scene.room.dimensions().widthM, fallback.scene.room.dimensions().widthM));
    CHECK (sameBits (settings.scene.room.dimensions().depthM, 9.0));
    // A preset material named without numbers is that material.
    CHECK (settings.scene.room.material (Face::floor).id == "wood");
    CHECK (settings.scene.room.material (Face::floor).name == findPresetMaterial ("wood")->name);
    // An unknown identifier without numbers keeps the fallback.
    CHECK (settings.scene.room.material (Face::ceiling).name == fallback.scene.room.material (Face::ceiling).name);
    CHECK (settings.scene.room.material (Face::left).name == fallback.scene.room.material (Face::left).name);
    CHECK (settings.quality == fallback.quality);
    CHECK (settings.playback == fallback.playback);
    CHECK (settings.seed == fallback.seed);
    // Without customRayCount the quality preset's count is used.
    CHECK_FALSE (settings.customRayCount.has_value());
    CHECK (sameBits (settings.irLengthSeconds, fallback.irLengthSeconds));
}

TEST_CASE ("A preset material keeps its identifier only while its numbers are the table's", "[plugin][preset]")
{
    const auto* wood = findPresetMaterial ("wood");
    REQUIRE (wood != nullptr);
    auto settings = defaultSimulationSettings();
    std::array<AcousticMaterial, faceCount> materials;
    materials.fill (*wood);
    settings.scene.room = RoomModel (settings.scene.room.dimensions(), materials);
    auto text = writePresetJson (presetOf (settings, "Woods"));

    SECTION ("The same numbers: the preset material, with its sources")
    {
        const auto read = readPresetJson (text);
        REQUIRE (read.preset.has_value());
        const auto& material = read.preset->scene.room.material (Face::left);
        CHECK (material.id == "wood");
        CHECK (material.absorptionSource == wood->absorptionSource);
        CHECK (material.absorptionBasis == wood->absorptionBasis);
    }

    SECTION ("Other numbers (the table changed after saving): a custom material with the saved numbers")
    {
        // The left face's 125 Hz coefficient is written as 0.15.
        const auto first = text.indexOf ("\"absorption\": [0.15,");
        REQUIRE (first >= 0);
        text = text.replaceSection (first, juce::String ("\"absorption\": [0.15,").length(), "\"absorption\": [0.25,");
        const auto read = readPresetJson (text);
        REQUIRE (read.preset.has_value());
        const auto& material = read.preset->scene.room.material (Face::left);
        CHECK (material.id == customMaterialId);
        CHECK (juce::String::fromUTF8 (material.name.c_str()) == juce::String (wood->name) + utf8 (savedValuesSuffix));
        CHECK (sameBits (material.absorption[0], 0.25));
        for (std::size_t band = 1; band < materialBandCount; ++band)
            CHECK (sameBits (material.absorption[band], wood->absorption[band]));
        // The other faces are still wood.
        CHECK (read.preset->scene.room.material (Face::right).id == "wood");
    }
}

TEST_CASE ("Text that is not a space preset is refused with the reason", "[plugin][preset]")
{
    const auto [text, reason] = GENERATE (table<const char*, const char*> ({
        { "", "JSON" },
        { "{\"format\": ", "JSON" },
        { "[1, 2]", "オブジェクト" },
        { "{\"format\": \"something-else\", \"version\": 1, \"name\": \"x\"}", "空間プリセットではありません" },
        { "{\"format\": \"spatial-reverb-space-settings\", \"version\": 1, \"name\": \"x\"}", "空間プリセットではありません" },
        { "{\"format\": \"spatial-reverb-space-preset\", \"name\": \"x\"}", "版" },
        { "{\"format\": \"spatial-reverb-space-preset\", \"version\": 1}", "名前" },
        { "{\"format\": \"spatial-reverb-space-preset\", \"version\": 1, \"name\": \"  \"}", "名前" },
        { "{\"format\": \"spatial-reverb-space-preset\", \"version\": 1, \"name\": 5}", "名前" },
    }));
    INFO (text);
    const auto read = readPresetJson (utf8 (text));
    CHECK_FALSE (read.preset.has_value());
    CHECK (read.error.contains (utf8 (reason)));
}

TEST_CASE ("User presets are saved, listed, overwritten, exported, imported and deleted", "[plugin][preset]")
{
    TemporaryFolder temporary;
    const auto folder = temporary.folder.getChildFile ("SpatialReverb").getChildFile ("presets");
    PresetManager manager (folder);
    CHECK (manager.userPresets().empty());
    // The folder is made by the first save only.
    CHECK_FALSE (folder.exists());

    auto settings = unusualSettings();
    const auto name = utf8 ("私の部屋");
    CHECK (manager.save (presetOf (settings, name)).isEmpty());
    CHECK (folder.isDirectory());
    CHECK (manager.userPresetExists (name));
    auto presets = manager.userPresets();
    REQUIRE (presets.size() == 1);
    CHECK (presets[0].preset.name == name);
    checkSameScene (presets[0].preset.scene, settings.scene);

    // Overwritten by a save with the same name.
    settings.irLengthSeconds = 1.25;
    CHECK (manager.save (presetOf (settings, name)).isEmpty());
    presets = manager.userPresets();
    REQUIRE (presets.size() == 1);
    CHECK (sameBits (presets[0].preset.irLengthSeconds, 1.25));

    // Sorted by name, numbers by value; files that are not space presets
    // are left out.
    CHECK (manager.save (presetOf (defaultSimulationSettings(), "Room 10")).isEmpty());
    CHECK (manager.save (presetOf (defaultSimulationSettings(), "Room 2")).isEmpty());
    CHECK (folder.getChildFile ("broken.json").replaceWithText ("{ not json"));
    CHECK (folder.getChildFile ("other.json").replaceWithText ("{\"format\": \"other\", \"version\": 1}"));
    presets = manager.userPresets();
    REQUIRE (presets.size() == 3);
    const auto position = [&] (const juce::String& wanted) {
        return std::find_if (presets.begin(), presets.end(), [&] (const PresetManager::UserPreset& preset) { return preset.preset.name == wanted; })
             - presets.begin();
    };
    CHECK (position ("Room 2") < position ("Room 10"));
    REQUIRE (position (name) < 3);
    const auto& mine = presets[static_cast<std::size_t> (position (name))];
    CHECK (mine.file == manager.fileFor (name));

    // Export and import read and write the same JSON.
    const auto exported = temporary.folder.getChildFile ("exported.json");
    CHECK (PresetManager::exportTo (exported, mine.preset).isEmpty());
    const auto imported = PresetManager::read (exported);
    REQUIRE (imported.preset.has_value());
    CHECK (imported.preset->name == name);
    checkSameScene (imported.preset->scene, settings.scene);

    const auto broken = PresetManager::read (folder.getChildFile ("broken.json"));
    CHECK_FALSE (broken.preset.has_value());
    CHECK (broken.error.contains ("JSON"));
    CHECK_FALSE (PresetManager::read (temporary.folder.getChildFile ("missing.json")).preset.has_value());

    const auto file = manager.fileFor (name);
    CHECK (manager.remove (file).isEmpty());
    CHECK_FALSE (manager.userPresetExists (name));
    CHECK (manager.userPresets().size() == 2);
    CHECK (manager.remove (file).isNotEmpty());
    // Only files in the user's folder.
    CHECK (manager.remove (exported).isNotEmpty());
    CHECK (exported.existsAsFile());
}

TEST_CASE ("A preset's file name holds only what file names can hold", "[plugin][preset]")
{
    TemporaryFolder temporary;
    PresetManager manager (temporary.folder);
    const auto [name, fileName] = GENERATE (table<const char*, const char*> ({
        { "Hall", "Hall.json" },
        { "  Hall  ", "Hall.json" },
        { "a/b\\c:d*e?f\"g<h>i|j", "abcdefghij.json" },
        { "../../etc/passwd", "etcpasswd.json" },
        { ".hidden", "hidden.json" },
        { "///", "preset.json" },
        { "ホール 1", "ホール 1.json" },
    }));
    const auto file = manager.fileFor (utf8 (name));
    CHECK (file.getParentDirectory() == temporary.folder);
    CHECK (file.getFileName() == utf8 (fileName));

    const auto longName = juce::String::repeatedString (utf8 ("長"), 200);
    CHECK (manager.fileFor (longName).getFileNameWithoutExtension().length() == PresetManager::maxFileNameLength);
}

TEST_CASE ("The user's preset folder is the application data folder's SpatialReverb/presets", "[plugin][preset]")
{
    const auto folder = PresetManager::defaultUserDirectory();
    CHECK (folder.getFileName() == "presets");
    CHECK (folder.getParentDirectory().getFileName() == "SpatialReverb");
    CHECK (folder.getParentDirectory().getParentDirectory() == juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory));
}
