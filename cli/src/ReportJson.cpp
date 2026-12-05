#include "ReportJson.h"

#include <spatial/AcousticAnalyzer.h>
#include <spatial/FrequencyBands.h>
#include <spatial/Version.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string_view>

namespace spatial::cli
{

namespace
{
class JsonWriter
{
public:
    void number (double value)
    {
        separate();
        if (! std::isfinite (value))
        {
            text += "null";
            return;
        }
        char buffer[40];
        std::snprintf (buffer, sizeof buffer, "%.17g", value);
        text += buffer;
    }

    void number (const std::optional<double>& value)
    {
        if (value)
            number (*value);
        else
        {
            separate();
            text += "null";
        }
    }

    void string (std::string_view value)
    {
        separate();
        text += '"';
        for (const auto c : value)
        {
            if (c == '"' || c == '\\')
            {
                text += '\\';
                text += c;
            }
            else if (static_cast<unsigned char> (c) < 0x20)
            {
                char buffer[8];
                std::snprintf (buffer, sizeof buffer, "\\u%04x", static_cast<unsigned> (static_cast<unsigned char> (c)));
                text += buffer;
            }
            else
                text += c;
        }
        text += '"';
    }

    void key (std::string_view name)
    {
        string (name);
        text += ": ";
        pendingValue = true;
    }

    void beginObject() { open ('{'); }
    void endObject() { close ('}'); }
    void beginArray() { open ('['); }
    void endArray() { close (']'); }

    template <typename Values>
    void numbers (const Values& values)
    {
        beginArray();
        for (const auto value : values)
            number (static_cast<double> (value));
        endArray();
    }

    std::string take()
    {
        text += '\n';
        return std::move (text);
    }

private:
    void separate()
    {
        if (pendingValue)
        {
            pendingValue = false;
            return;
        }
        if (needsComma)
            text += ", ";
        needsComma = true;
    }

    void open (char bracket)
    {
        separate();
        text += bracket;
        needsComma = false;
    }

    void close (char bracket)
    {
        text += bracket;
        needsComma = true;
    }

    std::string text;
    bool needsComma = false;
    bool pendingValue = false;
};

constexpr std::array<std::string_view, faceCount> faceNames { "left", "right", "front", "back", "floor", "ceiling" };
} // namespace

std::string reportJson (const SimulationScene& scene, const RayTracingSettings& settings, double receiverRadiusM, const ImpulseResponse& response)
{
    JsonWriter json;
    json.beginObject();
    json.key ("format");
    json.string ("spatial_cli report 1");
    json.key ("version");
    json.string (libraryVersionString());
    json.key ("bandsHz");
    json.numbers (nominalBandFrequenciesHz);

    const auto& size = scene.room.dimensions();
    json.key ("room");
    json.beginObject();
    json.key ("sizeM");
    json.numbers (std::array { size.widthM, size.depthM, size.heightM });
    json.key ("volumeM3");
    json.number (scene.room.volume());
    json.key ("surfaceM2");
    json.number (scene.room.surfaceArea());
    json.key ("faces");
    json.beginArray();
    for (const auto face : allFaces)
    {
        const auto& material = scene.room.material (face);
        json.beginObject();
        json.key ("face");
        json.string (faceNames[faceIndex (face)]);
        json.key ("material");
        json.string (material.id);
        json.key ("absorption");
        json.numbers (material.simulationAbsorption());
        json.key ("scattering");
        json.number (material.scattering);
        json.endObject();
    }
    json.endArray();
    json.endObject();

    const auto position = [&] (const Vec3& p) { json.numbers (std::array { p.x, p.y, p.z }); };
    json.key ("sourceM");
    position (scene.source.positionM);
    json.key ("listenerM");
    position (scene.listener.positionM);

    json.key ("medium");
    json.beginObject();
    json.key ("temperatureC");
    json.number (scene.medium.temperatureC());
    json.key ("relativeHumidityPercent");
    json.number (scene.medium.relativeHumidityPercent());
    json.key ("speedOfSoundMetresPerSecond");
    json.number (scene.medium.speedOfSound());
    json.key ("airAbsorptionDecibelsPerMetre");
    json.numbers (scene.medium.airAbsorptionDecibelsPerMetre());
    json.endObject();

    json.key ("simulation");
    json.beginObject();
    json.key ("sampleRateHz");
    json.number (response.sampleRateHz);
    json.key ("irLengthSeconds");
    json.number (response.timeFrame.lengthSeconds);
    json.key ("originSeconds");
    json.number (response.timeFrame.originSeconds);
    json.key ("imageSourceOrder");
    json.number (static_cast<double> (settings.imageSourceOrder));
    json.key ("rays");
    json.number (static_cast<double> (settings.rayCount));
    json.key ("maxReflections");
    json.number (static_cast<double> (settings.maxReflections));
    json.key ("receiverRadiusM");
    json.number (receiverRadiusM);
    json.key ("seed");
    json.number (static_cast<double> (settings.seed));
    json.endObject();

    json.key ("imageSources");
    json.beginArray();
    for (const auto& image : response.imageSources)
    {
        json.beginObject();
        json.key ("order");
        json.number (static_cast<double> (image.order));
        json.key ("reflections");
        json.numbers (image.reflectionsPerFace);
        json.key ("positionM");
        position (image.positionM);
        json.key ("pathLengthM");
        json.number (image.pathLengthM);
        json.key ("arrivalSeconds");
        json.number (image.arrivalTimeSeconds);
        json.key ("amplitude");
        json.numbers (image.amplitude);
        SimulationBands air = scene.medium.airEnergyFactors (image.pathLengthM);
        for (auto& factor : air)
            factor = std::sqrt (factor);
        json.key ("airFactor");
        json.numbers (air);
        json.endObject();
    }
    json.endArray();

    const auto analysis = analyzeImpulseResponse (response, IrChannel::mono);
    const auto sabine = sabineReverberationTimeSeconds (scene.room, scene.medium);
    const auto eyring = eyringReverberationTimeSeconds (scene.room, scene.medium);
    json.key ("analysis");
    json.beginObject();
    json.key ("firstReflectionSeconds");
    json.number (analysis.firstReflectionSeconds);
    json.key ("c80Db");
    json.number (analysis.c80Db);
    json.key ("bands");
    json.beginArray();
    for (std::size_t band = 0; band < simulationBandCount; ++band)
    {
        const auto& decay = analysis.decay.bands[band];
        json.beginObject();
        json.key ("t30Seconds");
        json.number (decay.t30Seconds);
        json.key ("t20Seconds");
        json.number (decay.t20Seconds);
        json.key ("edtSeconds");
        json.number (decay.edtSeconds);
        json.key ("c80Db");
        json.number (decay.c80Db);
        json.key ("decayRangeDb");
        json.number (decay.decayRangeDb);
        json.key ("sabineSeconds");
        json.number (sabine[band]);
        json.key ("eyringSeconds");
        json.number (eyring[band]);
        json.endObject();
    }
    json.endArray();
    json.endObject();

    json.endObject();
    return json.take();
}

} // namespace spatial::cli
