#include "DisplayAnalysis.h"

#include <algorithm>
#include <chrono>

namespace spatial::plugin
{

WaveformEnvelope makeWaveformEnvelope (std::span<const float> samples, std::size_t totalSamples, std::size_t columns)
{
    WaveformEnvelope envelope;
    const auto count = std::min (columns, totalSamples);
    if (count == 0)
        return envelope;

    envelope.minimum.resize (count);
    envelope.maximum.resize (count);
    for (std::size_t column = 0; column < count; ++column)
    {
        const auto begin = column * totalSamples / count;
        const auto end = (column + 1) * totalSamples / count;
        auto low = 0.0f;
        auto high = 0.0f;
        auto first = true;
        for (auto index = begin; index < end; ++index)
        {
            const auto value = index < samples.size() ? samples[index] : 0.0f;
            low = first ? value : std::min (low, value);
            high = first ? value : std::max (high, value);
            first = false;
        }
        envelope.minimum[column] = low;
        envelope.maximum[column] = high;
    }
    return envelope;
}

DisplayAnalysis makeDisplayAnalysis (const ImpulseResponse& response, const SimulationSettings& settings, int numChannels,
                                     std::uint64_t generation, std::size_t columns)
{
    return *makeDisplayAnalysis (response, settings, numChannels, generation, {}, columns);
}

std::optional<DisplayAnalysis> makeDisplayAnalysis (const ImpulseResponse& response, const SimulationSettings& settings, int numChannels,
                                                    std::uint64_t generation, const AnalysisStopCheck& shouldStop, std::size_t columns)
{
    const auto start = std::chrono::steady_clock::now();
    const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };

    DisplayAnalysis result (settings);
    result.generation = generation;
    result.sampleRateHz = response.sampleRateHz;
    result.numChannels = numChannels == 1 ? 1 : 2;
    result.rayCounts = effectiveRayCounts (settings);

    // The channels of the Wet output (docs/dsp-design.md 2), as
    // makeWetImpulseResponse in SimulationManager.cpp.
    const auto channels = result.numChannels == 1 ? std::vector<IrChannel> { IrChannel::mono }
                                                  : std::vector<IrChannel> { IrChannel::left, IrChannel::right };

    // One time axis for every part: the longest of them.
    std::size_t length = 0;
    for (const auto channel : channels)
    {
        length = std::max (length, response.early[channelIndex (channel)].size());
        length = std::max (length, response.late[channelIndex (channel)].size());
    }
    result.lengthSamples = length;

    for (const auto channel : channels)
    {
        if (stopped())
            return std::nullopt;
        result.early.push_back (makeWaveformEnvelope (response.early[channelIndex (channel)], length, columns));
        result.late.push_back (makeWaveformEnvelope (response.late[channelIndex (channel)], length, columns));
    }

    auto acoustic = analyzeImpulseResponse (response, IrChannel::mono, shouldStop);
    if (! acoustic)
        return std::nullopt;
    result.acoustic = std::move (*acoustic);
    result.sabineSeconds = sabineReverberationTimeSeconds (settings.scene.room, settings.scene.medium);
    result.eyringSeconds = eyringReverberationTimeSeconds (settings.scene.room, settings.scene.medium);

    result.analysisSeconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
    return result;
}

} // namespace spatial::plugin
