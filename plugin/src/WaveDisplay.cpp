#include "WaveDisplay.h"

#include <spatial/AcousticImpedanceModel.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <span>

namespace spatial::plugin
{

namespace
{
double powerOf (double levelDb) noexcept
{
    return levelDb <= spectrumFloorDb ? 0.0 : std::pow (10.0, 0.1 * levelDb);
}

double levelOf (double power) noexcept
{
    return power > 0.0 ? std::max (spectrumFloorDb, 10.0 * std::log10 (power)) : spectrumFloorDb;
}

std::vector<double> displayLevels (std::span<const float> signal, double sampleRateHz, const std::vector<double>& frequenciesHz)
{
    if (frequenciesHz.empty())
        return {};
    return levelsAtFrequencies (levelSpectrum (signal, sampleRateHz, frequenciesHz.back() * 1.1), frequenciesHz);
}
} // namespace

std::vector<double> logFrequencies (double lowHz, double highHz, std::size_t count)
{
    std::vector<double> frequencies;
    if (! (lowHz > 0.0) || ! (highHz > lowHz) || ! std::isfinite (highHz) || count < 2)
        return frequencies;
    frequencies.resize (count);
    const auto ratio = std::log (highHz / lowHz);
    for (std::size_t index = 0; index < count; ++index)
        frequencies[index] = lowHz * std::exp (ratio * static_cast<double> (index) / static_cast<double> (count - 1));
    frequencies.back() = highHz;
    return frequencies;
}

std::vector<double> levelsAtFrequencies (const LevelSpectrum& spectrum, const std::vector<double>& frequenciesHz)
{
    std::vector<double> levels;
    const auto& bins = spectrum.levelsDb;
    if (bins.empty() || ! (spectrum.binHz > 0.0))
        return levels;
    levels.reserve (frequenciesHz.size());
    const auto lastBin = static_cast<double> (bins.size() - 1);
    for (std::size_t index = 0; index < frequenciesHz.size(); ++index)
    {
        const auto frequency = frequenciesHz[index];
        const auto lower = index > 0 ? std::sqrt (frequenciesHz[index - 1] * frequency) : frequency;
        const auto upper = index + 1 < frequenciesHz.size() ? std::sqrt (frequency * frequenciesHz[index + 1]) : frequency;
        const auto first = std::ceil (lower / spectrum.binHz);
        // Exclusive, except at the last point.
        const auto end = index + 1 < frequenciesHz.size() ? std::ceil (upper / spectrum.binHz) : std::floor (upper / spectrum.binHz) + 1.0;
        double sum = 0.0;
        std::size_t count = 0;
        for (auto bin = first; bin < end && bin <= lastBin; bin += 1.0)
        {
            sum += powerOf (bins[static_cast<std::size_t> (bin)]);
            ++count;
        }
        if (count > 0)
            levels.push_back (levelOf (sum / static_cast<double> (count)));
        else
            levels.push_back (bins[static_cast<std::size_t> (std::clamp (std::round (frequency / spectrum.binHz), 0.0, lastBin))]);
    }
    return levels;
}

bool waveLeftOut (const WaveAcousticsReport& report) noexcept
{
    return report.outcome == WaveAcousticsOutcome::hybridFailed || report.outcome == WaveAcousticsOutcome::notFinite;
}

std::optional<WaveDisplay> makeWaveDisplay (const SimulationSettings& settings, std::uint64_t generation, const WaveDisplayInputs& inputs,
                                            const ImpulseResponse& offered, int numChannels, const AnalysisStopCheck& shouldStop)
{
    const auto start = std::chrono::steady_clock::now();
    const auto stopped = [&shouldStop] { return shouldStop && shouldStop(); };

    WaveDisplay display (settings);
    display.generation = generation;
    display.report = inputs.report;
    display.sampleRateHz = offered.sampleRateHz;
    display.numChannels = numChannels == 1 ? 1 : 2;
    display.waitingSeconds = inputs.waitingSeconds;
    display.simulationSeconds = inputs.simulationSeconds;
    display.audition = inputs.audition;

    const auto& report = inputs.report;
    const auto crossoverHz = report.crossoverHz > 0.0 ? report.crossoverHz : clampCrossoverFrequency (settings.waveAcoustics.crossoverHz);
    display.highHz = report.maximumFrequencyHz > 0.0 ? report.maximumFrequencyHz : defaultWaveMaximumFrequency (crossoverHz);
    display.frequenciesHz = logFrequencies (waveDisplayLowHz, display.highHz, waveSpectrumPointCount);

    // The spectra and the decays of the mono Wet IRs (docs/dsp-design.md 2:
    // no direct sound).
    const auto rate = offered.sampleRateHz;
    const auto lengthSeconds = offered.timeFrame.lengthSeconds;
    display.decayBandCount = lowDecayBandCountBelow (crossoverHz);
    if (inputs.geometric != nullptr)
    {
        const auto mono = combineParts (*inputs.geometric, IrChannel::mono, false);
        display.geometricDb = displayLevels (mono, rate, display.frequenciesHz);
        if (stopped())
            return std::nullopt;
        auto decay = analyzeLowDecay (mono, rate, lengthSeconds, display.decayBandCount, shouldStop);
        if (! decay)
            return std::nullopt;
        display.geometricDecay = std::move (*decay);
    }
    if (stopped())
        return std::nullopt;
    if (report.outcome == WaveAcousticsOutcome::combined && inputs.hybrid != nullptr)
    {
        const auto mono = combineParts (*inputs.hybrid, IrChannel::mono, false);
        display.hybridDb = displayLevels (mono, rate, display.frequenciesHz);
        if (stopped())
            return std::nullopt;
        display.hybridDecay = analyzeLowDecay (mono, rate, lengthSeconds, display.decayBandCount, shouldStop);
        if (! display.hybridDecay)
            return std::nullopt;
    }
    if (stopped())
        return std::nullopt;

    // The mode list up to f_c.
    display.modeListHighHz = crossoverHz;
    display.theory = continuousRoomModes (settings.scene.room.dimensions(), settings.scene.medium.speedOfSound(), crossoverHz, maxModeRows);

    // Only a low band that is in the IR offered (docs/gui-design.md 12.4).
    const auto* wave = report.outcome == WaveAcousticsOutcome::combined ? inputs.wave.get() : nullptr;
    if (wave != nullptr && wave->accepted)
    {
        display.hasWave = true;
        const auto& mono = wave->channels[channelIndex (IrChannel::mono)];
        display.waveDb = displayLevels (mono, wave->sampleRateHz, display.frequenciesHz);
        if (stopped())
            return std::nullopt;
        display.waveDecay = analyzeLowDecay (mono, wave->sampleRateHz, lengthSeconds, display.decayBandCount, shouldStop);
        if (! display.waveDecay)
            return std::nullopt;

        auto peaks = findProminentPeaks (levelSpectrum (mono, wave->sampleRateHz, crossoverHz * 1.1), waveDisplayLowHz, crossoverHz);
        display.hasPeaks = true;
        display.peakCount = peaks.size();
        if (peaks.size() > maxModeRows)
            peaks.resize (maxModeRows);
        display.peaks = std::move (peaks);

        display.band = wave->band;
        display.internalSampleRateHz = wave->internalSampleRateHz;
        display.referenceGrid = wave->referenceGrid;
        display.lengthTooShort = wave->lengthTooShort;
        display.tailDecayDb = wave->tailDecayDb;
        const auto channels = display.numChannels == 1 ? std::vector<IrChannel> { IrChannel::mono }
                                                       : std::vector<IrChannel> { IrChannel::left, IrChannel::right };
        for (const auto channel : channels)
            display.waveChannels.push_back (wave->channels[channelIndex (channel)]);
        display.slices = wave->slices;
    }
    if (stopped())
        return std::nullopt;

    // The bands the wall fit limits (fitBoundaryAdmittance: a coefficient
    // above absorptionLimit is fitted as absorptionLimit), of the bands it
    // fits.
    for (std::size_t face = 0; face < faceCount; ++face)
    {
        const auto& material = settings.scene.room.material (static_cast<Face> (face));
        for (std::size_t band = 0; band < BoundaryFit::bandCount && band < material.absorption.size(); ++band)
            if (material.absorption[band] > absorptionLimit)
                display.limitedBandsHz[face].push_back (125.0 * std::pow (2.0, static_cast<double> (band)));
    }

    display.analysisSeconds = std::chrono::duration<double> (std::chrono::steady_clock::now() - start).count();
    return display;
}

} // namespace spatial::plugin
