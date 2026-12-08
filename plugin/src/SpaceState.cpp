#include "SpaceState.h"

#include <spatial/AcousticMaterial.h>
#include <spatial/IrTimeFrame.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace spatial::plugin
{

namespace
{

// Text in this file is UTF-8 (juce::String's const char* constructor takes
// ASCII only).
juce::String utf8 (const char* text)
{
    return juce::String::fromUTF8 (text);
}

// ---- Writing ----

// The shortest text that reads back to the same double (std::to_chars).
// A whole number gets ".0": juce::JSON reads a number without '.' or 'e' as
// an integer, which would lose the sign of -0.0.
void appendNumber (std::string& out, double value)
{
    std::array<char, 32> buffer {};
    const auto result = std::to_chars (buffer.data(), buffer.data() + buffer.size(), value);
    const std::string_view text (buffer.data(), static_cast<std::size_t> (result.ptr - buffer.data()));
    out += text;
    if (text.find_first_not_of ("-0123456789") == std::string_view::npos)
        out += ".0";
}

void appendString (std::string& out, const juce::String& text)
{
    out += '"';
    for (const auto c : text.toStdString())
    {
        const auto byte = static_cast<unsigned char> (c);
        if (c == '"')
            out += "\\\"";
        else if (c == '\\')
            out += "\\\\";
        else if (c == '\n')
            out += "\\n";
        else if (c == '\t')
            out += "\\t";
        else if (byte < 0x20)
        {
            std::array<char, 8> escaped {};
            std::snprintf (escaped.data(), escaped.size(), "\\u%04x", static_cast<unsigned int> (byte));
            out += escaped.data();
        }
        else
            out += c;
    }
    out += '"';
}

void appendIndent (std::string& out, int depth)
{
    out.append (static_cast<std::size_t> (depth) * 2, ' ');
}

// JSON of a var made of objects, arrays, strings, booleans and numbers.
// Arrays are written on one line (they hold numbers here).
void appendValue (std::string& out, const juce::var& value, int depth)
{
    if (const auto* object = value.getDynamicObject())
    {
        const auto& properties = object->getProperties();
        out += "{\n";
        for (auto index = 0; index < properties.size(); ++index)
        {
            appendIndent (out, depth + 1);
            appendString (out, properties.getName (index).toString());
            out += ": ";
            appendValue (out, properties.getValueAt (index), depth + 1);
            if (index + 1 < properties.size())
                out += ',';
            out += '\n';
        }
        appendIndent (out, depth);
        out += '}';
    }
    else if (const auto* array = value.getArray())
    {
        out += '[';
        for (auto index = 0; index < array->size(); ++index)
        {
            if (index > 0)
                out += ", ";
            appendValue (out, array->getReference (index), depth + 1);
        }
        out += ']';
    }
    else if (value.isString())
        appendString (out, value.toString());
    else if (value.isBool())
        out += static_cast<bool> (value) ? "true" : "false";
    else if (value.isInt() || value.isInt64())
        out += std::to_string (static_cast<juce::int64> (value));
    else if (value.isDouble())
        appendNumber (out, static_cast<double> (value));
    else
        out += "null";
}

juce::String toJson (const juce::var& value)
{
    std::string out;
    appendValue (out, value, 0);
    out += '\n';
    return juce::String::fromUTF8 (out.data(), static_cast<int> (out.size()));
}

constexpr std::array<const char*, faceCount> faceNames { "left", "right", "front", "back", "floor", "ceiling" };

juce::var numberArray (std::initializer_list<double> values)
{
    juce::Array<juce::var> array;
    for (const auto value : values)
        array.add (value);
    return array;
}

juce::var materialObject (const AcousticMaterial& material)
{
    auto object = std::make_unique<juce::DynamicObject>();
    // The identifier and the numbers both (the owner's decision in Step 9).
    object->setProperty ("id", juce::String (material.id));
    object->setProperty ("name", juce::String::fromUTF8 (material.name.c_str()));
    juce::Array<juce::var> absorption;
    for (const auto coefficient : material.absorption)
        absorption.add (coefficient);
    object->setProperty ("absorption", absorption);
    object->setProperty ("scattering", material.scattering);
    return object.release();
}

juce::var pointObject (const Vec3& positionM, const Orientation& orientation)
{
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty ("positionM", numberArray ({ positionM.x, positionM.y, positionM.z }));
    object->setProperty ("yawDegrees", orientation.yawDegrees);
    object->setProperty ("pitchDegrees", orientation.pitchDegrees);
    return object.release();
}

// The preset's part, added to `object` after its header.
void addScene (juce::DynamicObject& object, const SimulationScene& scene, double irLengthSeconds)
{
    const auto dimensions = scene.room.dimensions();
    auto room = std::make_unique<juce::DynamicObject>();
    room->setProperty ("widthM", dimensions.widthM);
    room->setProperty ("depthM", dimensions.depthM);
    room->setProperty ("heightM", dimensions.heightM);
    object.setProperty ("room", room.release());

    auto materials = std::make_unique<juce::DynamicObject>();
    for (const auto face : allFaces)
        materials->setProperty (faceNames[faceIndex (face)], materialObject (scene.room.material (face)));
    object.setProperty ("materials", materials.release());

    object.setProperty ("source", pointObject (scene.source.positionM, scene.source.orientation));
    object.setProperty ("listener", pointObject (scene.listener.positionM, scene.listener.orientation));

    auto air = std::make_unique<juce::DynamicObject>();
    air->setProperty ("temperatureC", scene.medium.temperatureC());
    air->setProperty ("humidityPercent", scene.medium.relativeHumidityPercent());
    object.setProperty ("air", air.release());

    object.setProperty ("irLengthSeconds", irLengthSeconds);
}

std::unique_ptr<juce::DynamicObject> header (const char* format)
{
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty ("format", format);
    object->setProperty ("version", spaceFormatVersion);
    return object;
}

const char* qualityName (SimulationQuality quality) noexcept
{
    switch (quality)
    {
        case SimulationQuality::draft:
            return "draft";
        case SimulationQuality::normal:
            return "normal";
        case SimulationQuality::high:
            return "high";
        case SimulationQuality::ultra:
            return "ultra";
    }
    return "normal";
}

const char* playbackName (PlaybackMode mode) noexcept
{
    return mode == PlaybackMode::headphones ? "headphones" : "speakers";
}

const char* crossoverModeName (CrossoverMode mode) noexcept
{
    return mode == CrossoverMode::automatic ? "auto" : "manual";
}

// The low-frequency settings (LF-Step 6; owner's decisions 2026-12-07):
// enabled, the crossover mode, Manual's f_c and (LF-Step 7) whether the
// limit of the cell updates is lifted. Version 1 of the format stays:
// v1.0.0 skips items it does not know.
juce::var waveAcousticsObject (const WaveAcousticsSettings& settings)
{
    auto object = std::make_unique<juce::DynamicObject>();
    object->setProperty ("enabled", settings.enabled);
    object->setProperty ("crossover", crossoverModeName (settings.crossoverMode));
    object->setProperty ("crossoverHz", settings.crossoverHz);
    object->setProperty ("allowOverBudget", settings.allowOverBudget);
    return object.release();
}

// ---- Reading ----

// A finite number, or nothing (missing, a string, a boolean, ...).
std::optional<double> numberOf (const juce::var& value)
{
    if (! (value.isInt() || value.isInt64() || value.isDouble()))
        return std::nullopt;
    const auto number = static_cast<double> (value);
    if (! std::isfinite (number))
        return std::nullopt;
    return number;
}

double numberOr (const juce::var& object, const char* name, double fallback, double low, double high)
{
    const auto number = numberOf (object.getProperty (name, {}));
    return number ? std::clamp (*number, low, high) : fallback;
}

bool sameNumber (double a, double b) noexcept
{
    return ! (a < b) && ! (b < a);
}

// The low-frequency settings of a state. A state without them (v1.0.0, or
// a version before LF-Step 6) has the low band off; so does anything but
// true for "enabled". An unknown crossover mode is Manual; f_c is clamped
// into [80, 500] Hz (200 Hz when it is missing). The limit of the cell
// updates is lifted only for true (missing in the states of LF-Step 6).
WaveAcousticsSettings waveAcousticsOf (const juce::var& value)
{
    WaveAcousticsSettings settings;
    if (value.getDynamicObject() == nullptr)
        return settings;
    const auto enabled = value.getProperty ("enabled", {});
    settings.enabled = enabled.isBool() && static_cast<bool> (enabled);
    if (value.getProperty ("crossover", {}).toString() == crossoverModeName (CrossoverMode::automatic))
        settings.crossoverMode = CrossoverMode::automatic;
    settings.crossoverHz = numberOr (value, "crossoverHz", WaveAcousticsSettings::defaultCrossoverHz, CrossoverSettings::minFrequencyHz,
                                     CrossoverSettings::maxFrequencyHz);
    const auto overBudget = value.getProperty ("allowOverBudget", {});
    settings.allowOverBudget = overBudget.isBool() && static_cast<bool> (overBudget);
    return settings;
}

std::optional<Vec3> pointOf (const juce::var& value)
{
    const auto* array = value.getArray();
    if (array == nullptr || array->size() != 3)
        return std::nullopt;
    const auto x = numberOf ((*array)[0]);
    const auto y = numberOf ((*array)[1]);
    const auto z = numberOf ((*array)[2]);
    if (! x || ! y || ! z)
        return std::nullopt;
    return Vec3 { *x, *y, *z };
}

// A material: a preset material when the identifier names one and the
// coefficients are the table's; else a custom material with the saved
// coefficients. Without readable coefficients, the fallback stays.
AcousticMaterial materialOf (const juce::var& value, const AcousticMaterial& fallback)
{
    if (value.getDynamicObject() == nullptr)
        return fallback;
    const auto id = value.getProperty ("id", {}).toString().toStdString();
    const auto name = value.getProperty ("name", {}).toString();
    const auto* preset = findPresetMaterial (id);

    MaterialBands absorption {};
    const auto* bands = value.getProperty ("absorption", {}).getArray();
    const auto scattering = numberOf (value.getProperty ("scattering", {}));
    auto readable = bands != nullptr && bands->size() == static_cast<int> (materialBandCount) && scattering.has_value();
    if (readable)
        for (std::size_t band = 0; band < materialBandCount; ++band)
        {
            const auto coefficient = numberOf ((*bands)[static_cast<int> (band)]);
            if (! coefficient)
            {
                readable = false;
                break;
            }
            absorption[band] = std::clamp (*coefficient, 0.0, 1.0);
        }

    if (! readable)
        // A preset material named without numbers is still that material.
        return preset != nullptr ? *preset : fallback;

    const auto clampedScattering = std::clamp (*scattering, 0.0, 1.0);
    if (preset != nullptr)
    {
        auto same = sameNumber (preset->scattering, clampedScattering);
        for (std::size_t band = 0; band < materialBandCount; ++band)
            same = same && sameNumber (preset->absorption[band], absorption[band]);
        if (same)
            return *preset;
        return makeCustomMaterial (preset->name + savedValuesSuffix, absorption, clampedScattering);
    }
    // A custom material, or an identifier this version does not know.
    const auto customName = name.isNotEmpty() || id == customMaterialId ? name : juce::String (id);
    return makeCustomMaterial (customName.toStdString(), absorption, clampedScattering);
}

Orientation orientationOf (const juce::var& object, Orientation orientation)
{
    orientation.yawDegrees = numberOr (object, "yawDegrees", orientation.yawDegrees, -180.0, 180.0);
    orientation.pitchDegrees = numberOr (object, "pitchDegrees", orientation.pitchDegrees, -90.0, 90.0);
    return orientation;
}

// The preset's part of `root` over `scene` and `irLengthSeconds`.
void readScene (const juce::var& root, SimulationScene& scene, double& irLengthSeconds)
{
    auto dimensions = scene.room.dimensions();
    const auto room = root.getProperty ("room", {});
    dimensions.widthM = numberOr (room, "widthM", dimensions.widthM, RoomModel::minWidthM, RoomModel::maxWidthM);
    dimensions.depthM = numberOr (room, "depthM", dimensions.depthM, RoomModel::minDepthM, RoomModel::maxDepthM);
    dimensions.heightM = numberOr (room, "heightM", dimensions.heightM, RoomModel::minHeightM, RoomModel::maxHeightM);

    std::array<AcousticMaterial, faceCount> materials;
    const auto savedMaterials = root.getProperty ("materials", {});
    for (const auto face : allFaces)
    {
        const auto index = faceIndex (face);
        materials[index] = materialOf (savedMaterials.getProperty (faceNames[index], {}), scene.room.material (face));
    }
    scene.room = RoomModel (dimensions, materials);

    const auto source = root.getProperty ("source", {});
    if (const auto position = pointOf (source.getProperty ("positionM", {})))
        scene.source.positionM = *position;
    scene.source.orientation = orientationOf (source, scene.source.orientation);

    const auto listener = root.getProperty ("listener", {});
    if (const auto position = pointOf (listener.getProperty ("positionM", {})))
        scene.listener.positionM = *position;
    scene.listener.orientation = orientationOf (listener, scene.listener.orientation);

    const auto air = root.getProperty ("air", {});
    scene.medium = Medium (numberOr (air, "temperatureC", scene.medium.temperatureC(), Medium::minTemperatureC, Medium::maxTemperatureC),
                           numberOr (air, "humidityPercent", scene.medium.relativeHumidityPercent(), Medium::minRelativeHumidityPercent,
                                     Medium::maxRelativeHumidityPercent));

    irLengthSeconds = numberOr (root, "irLengthSeconds", irLengthSeconds, IrTimeFrame::minLengthSeconds, IrTimeFrame::maxLengthSeconds);

    // Positions outside the room (or too close) are moved inside, as an
    // edit would (acoustic-model.md 1.1).
    scene = applyPositionConstraints (scene);
}

// The parsed root object of the format, or why not.
juce::String parseRoot (const juce::String& text, const char* format, juce::var& root)
{
    const auto parsed = juce::JSON::parse (text, root);
    if (parsed.failed())
        return utf8 ("JSON として読めません（") + parsed.getErrorMessage() + utf8 ("）");
    // (var::isObject is also true for an array.)
    if (root.getDynamicObject() == nullptr)
        return utf8 ("JSON のオブジェクトではありません");
    if (root.getProperty ("format", {}).toString() != juce::String (format))
        return juce::String (format) == juce::String (spacePresetFormat) ? utf8 ("Spatial Reverb の空間プリセットではありません")
                                                                           : utf8 ("Spatial Reverb の空間の設定ではありません");
    const auto version = numberOf (root.getProperty ("version", {}));
    if (! version || *version < 1.0)
        return utf8 ("版の番号がありません");
    return {};
}

} // namespace

SpacePreset presetOf (const SimulationSettings& settings, const juce::String& name)
{
    return { name, settings.scene, settings.irLengthSeconds };
}

SimulationSettings applyPreset (const SimulationSettings& settings, const SpacePreset& preset)
{
    auto result = settings;
    result.scene = preset.scene;
    result.irLengthSeconds = preset.irLengthSeconds;
    return result;
}

bool samePresetContents (const SimulationSettings& a, const SimulationSettings& b) noexcept
{
    return sameScene (a.scene, b.scene) && sameNumber (a.irLengthSeconds, b.irLengthSeconds);
}

juce::String writePresetJson (const SpacePreset& preset)
{
    auto object = header (spacePresetFormat);
    object->setProperty ("name", preset.name);
    addScene (*object, preset.scene, preset.irLengthSeconds);
    return toJson (object.release());
}

PresetReadResult readPresetJson (const juce::String& text)
{
    juce::var root;
    if (auto error = parseRoot (text, spacePresetFormat, root); error.isNotEmpty())
        return { std::nullopt, error };
    const auto name = root.getProperty ("name", {}).toString().trim();
    if (! root.getProperty ("name", {}).isString() || name.isEmpty())
        return { std::nullopt, utf8 ("プリセットの名前がありません") };

    auto defaults = defaultSimulationSettings();
    readScene (root, defaults.scene, defaults.irLengthSeconds);
    return { SpacePreset { name, defaults.scene, defaults.irLengthSeconds }, {} };
}

juce::String writeSettingsJson (const SimulationSettings& settings)
{
    auto object = header (spaceSettingsFormat);
    addScene (*object, settings.scene, settings.irLengthSeconds);
    object->setProperty ("quality", qualityName (settings.quality));
    if (settings.customRayCount)
        object->setProperty ("customRayCount", static_cast<juce::int64> (*settings.customRayCount));
    if (settings.customMaxReflections)
        object->setProperty ("customMaxReflections", *settings.customMaxReflections);
    object->setProperty ("receiverRadiusM", settings.receiverRadiusM);
    object->setProperty ("energyThreshold", settings.energyThreshold);
    object->setProperty ("seed", static_cast<juce::int64> (settings.seed));
    object->setProperty ("imageSourceOrder", settings.imageSourceOrder);
    object->setProperty ("playback", playbackName (settings.playback));
    object->setProperty ("stereoSeparation", settings.stereoSeparation);
    object->setProperty ("waveAcoustics", waveAcousticsObject (settings.waveAcoustics));
    return toJson (object.release());
}

SettingsReadResult readSettingsJson (const juce::String& text, const SimulationSettings& fallback)
{
    juce::var root;
    if (auto error = parseRoot (text, spaceSettingsFormat, root); error.isNotEmpty())
        return { std::nullopt, error };

    auto settings = fallback;
    readScene (root, settings.scene, settings.irLengthSeconds);

    const auto quality = root.getProperty ("quality", {}).toString();
    for (const auto candidate : { SimulationQuality::draft, SimulationQuality::normal, SimulationQuality::high, SimulationQuality::ultra })
        if (quality == qualityName (candidate))
            settings.quality = candidate;

    // A custom count is kept only when it is there (null or missing: the
    // quality preset's).
    settings.customRayCount.reset();
    if (const auto rays = numberOf (root.getProperty ("customRayCount", {})))
        settings.customRayCount = static_cast<std::uint64_t> (
            std::llround (std::clamp (*rays, static_cast<double> (RayTracingSettings::minRayCount), static_cast<double> (RayTracingSettings::maxRayCount))));
    settings.customMaxReflections.reset();
    if (const auto reflections = numberOf (root.getProperty ("customMaxReflections", {})))
        settings.customMaxReflections = static_cast<int> (std::lround (std::clamp (*reflections, static_cast<double> (RayTracingSettings::minMaxReflections),
                                                                                   static_cast<double> (RayTracingSettings::maxMaxReflections))));

    settings.receiverRadiusM = numberOr (root, "receiverRadiusM", settings.receiverRadiusM, RayTracingSettings::minReceiverRadiusM,
                                         RayTracingSettings::maxReceiverRadiusM);
    settings.energyThreshold = numberOr (root, "energyThreshold", settings.energyThreshold, minEnergyThreshold, maxEnergyThreshold);
    if (const auto seed = numberOf (root.getProperty ("seed", {})))
        settings.seed = static_cast<std::uint64_t> (std::llround (std::clamp (*seed, 0.0, static_cast<double> (maxSeed))));
    settings.imageSourceOrder = static_cast<int> (std::lround (numberOr (root, "imageSourceOrder", settings.imageSourceOrder,
                                                                         ImageSourceSettings::minOrder, ImageSourceSettings::maxOrderLimit)));

    const auto playback = root.getProperty ("playback", {}).toString();
    if (playback == playbackName (PlaybackMode::headphones))
        settings.playback = PlaybackMode::headphones;
    else if (playback == playbackName (PlaybackMode::speakers))
        settings.playback = PlaybackMode::speakers;

    settings.stereoSeparation = numberOr (root, "stereoSeparation", settings.stereoSeparation, 0.0, 1.0);
    settings.waveAcoustics = waveAcousticsOf (root.getProperty ("waveAcoustics", {}));
    // The audition is never saved: settings read play the hybrid IR
    // (LF-Step 7b, owner's decision 2026-12-08).
    settings.audition = WaveAudition::hybrid;
    return { settings, {} };
}

} // namespace spatial::plugin
